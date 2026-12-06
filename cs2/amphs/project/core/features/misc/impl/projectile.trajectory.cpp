#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/logging/logging.hpp>
#include <core/systems/systems.hpp>
#include <core/settings.hpp>
#include <core/features/features.hpp>
#include <core/features/esp/smoke_volume.hpp>

#include <optional>
#include <utility>
#include <protection/game_addresses.hpp>

namespace features::misc {

	namespace {

		// Hull sim mask used before, merged with solids mask from visibility traces so thin breakables (e.g. glass) collide.
		constexpr std::uint32_t grenade_collision_mask_v = static_cast<std::uint32_t>( 0x2000c3001u | 0x001c3003u );

		// Penetration fudge after a pawn hit so the next trace does not re-penetrate the same hull.
		constexpr float k_pass_player_nudge{ 3.5f };

		[[nodiscard]] bool grenade_passes_through_hit_entity( std::uintptr_t entity )
		{
			if ( !entity )
			{
				return false;
			}

			const auto* name = systems::g_entities.get_schema_name( entity );
			if ( !name )
			{
				return false;
			}

			// CS grenade simulation does not collide with player pawns; traces that stop on them fake bounces.
			return fnv1a::runtime_hash( name ) == "C_CSPlayerPawn"_hash;
		}

		[[nodiscard]] systems::tracing::filter make_grenade_hull_filter( std::uintptr_t thrower_pawn, int sim_tick )
		{
			const auto skip_thrower = thrower_pawn && sim_tick < projectile_trajectory::k_thrower_collision_skip_ticks;
			return systems::g_tracing.make_filter( skip_thrower ? thrower_pawn : 0, grenade_collision_mask_v, 4 );
		}

		// Segment trace: advance through player hulls to match in-game grenades, stop on world/geo.
		[[nodiscard]] std::pair<math::vector3, std::optional<systems::tracing::result>> grenade_trace_hull_segment(
			const math::vector3& from,
			const math::vector3& to,
			const math::vector3& hull_mins,
			const math::vector3& hull_maxs,
			std::uintptr_t thrower_pawn,
			int sim_tick )
		{
			auto cursor = from;

			for ( auto pass = 0; pass < 16; ++pass )
			{
				const auto remainder = to - cursor;
				const auto remainder_len_sq = remainder.length_sqr( );
				if ( remainder_len_sq < 1.0e-10f )
				{
					return { to, std::nullopt };
				}

				const auto filter = make_grenade_hull_filter( thrower_pawn, sim_tick );
				const auto trace = systems::g_tracing.trace_hull( cursor, to, hull_mins, hull_maxs, filter );

				if ( trace.fraction >= 1.0f )
				{
					return { to, std::nullopt };
				}

				if ( grenade_passes_through_hit_entity( trace.hit_entity ) )
				{
					const auto rem_len = std::sqrt( remainder_len_sq );
					const auto nd = remainder * ( 1.0f / rem_len );
					cursor = trace.end_pos + nd * k_pass_player_nudge;
					continue;
				}

				return { trace.end_pos, trace };
			}

			return { cursor, std::nullopt };
		}

		// ── material da linha (render_trajectory) ──
		// Trecho continuo da linha na tela (ponto fora da tela quebra o trecho),
		// reamostrado a passo fixo: tracejado/pontos/gradiente andam igual em qualquer
		// distancia. s = comprimento acumulado em pixels.
		struct screen_run
		{
			std::vector<float> pts{};
			std::vector<xdraw::color> cols{};
			std::vector<float> s{};

			[[nodiscard]] std::size_t size( ) const { return cols.size( ); }
			void push( float x, float y, xdraw::color c, float len )
			{
				pts.push_back( x );
				pts.push_back( y );
				cols.push_back( c );
				s.push_back( len );
			}
		};

		constexpr float k_run_step{ 4.0f };
		constexpr std::size_t k_run_max_points{ 2048 };

		[[nodiscard]] xdraw::color lerp_color( xdraw::color a, xdraw::color b, float t )
		{
			const auto l = [ t ]( std::uint8_t x, std::uint8_t y )
				{ return static_cast< std::uint8_t >( std::clamp( x + ( static_cast< float >( y ) - x ) * t, 0.0f, 255.0f ) ); };
			return { l( a.r, b.r ), l( a.g, b.g ), l( a.b, b.b ), l( a.a, b.a ) };
		}

		// mistura com branco (0..1) e escala o alpha
		[[nodiscard]] xdraw::color shade( xdraw::color c, float whiten, float alpha_mul )
		{
			auto out = lerp_color( c, { 255, 255, 255, c.a }, std::clamp( whiten, 0.0f, 1.0f ) );
			out.a = static_cast< std::uint8_t >( std::clamp( c.a * alpha_mul, 0.0f, 255.0f ) );
			return out;
		}

		[[nodiscard]] xdraw::color darken( xdraw::color c, float k )
		{
			return { static_cast< std::uint8_t >( c.r * k ), static_cast< std::uint8_t >( c.g * k ), static_cast< std::uint8_t >( c.b * k ), c.a };
		}

		[[nodiscard]] screen_run resample( const screen_run& raw )
		{
			screen_run out{};
			const auto n = raw.size( );
			if ( n < 2 )
				return out;

			auto total = 0.0f;
			for ( auto i = 1ull; i < n; ++i )
				total += std::hypot( raw.pts[ i * 2 ] - raw.pts[ i * 2 - 2 ], raw.pts[ i * 2 + 1 ] - raw.pts[ i * 2 - 1 ] );
			if ( !std::isfinite( total ) )
				return out;

			// linha gigante (ponto quase na camera): passo cresce, nunca passa do teto
			const auto step = std::max( k_run_step, total / static_cast< float >( k_run_max_points ) );

			out.push( raw.pts[ 0 ], raw.pts[ 1 ], raw.cols[ 0 ], 0.0f );
			auto walked = 0.0f;
			auto next = step;
			for ( auto i = 1ull; i < n; ++i )
			{
				const auto x0 = raw.pts[ i * 2 - 2 ], y0 = raw.pts[ i * 2 - 1 ];
				const auto x1 = raw.pts[ i * 2 ], y1 = raw.pts[ i * 2 + 1 ];
				const auto len = std::hypot( x1 - x0, y1 - y0 );
				if ( len <= 0.0f )
					continue;

				while ( next <= walked + len )
				{
					const auto t = ( next - walked ) / len;
					out.push( x0 + ( x1 - x0 ) * t, y0 + ( y1 - y0 ) * t, lerp_color( raw.cols[ i - 1 ], raw.cols[ i ], t ), next );
					next += step;
				}
				walked += len;
			}

			if ( walked > out.s.back( ) + 0.5f )
				out.push( raw.pts[ n * 2 - 2 ], raw.pts[ n * 2 - 1 ], raw.cols[ n - 1 ], walked );
			return out;
		}

		// fase animada que cresce com s (o efeito anda em direcao ao ponto de queda)
		[[nodiscard]] float flow_phase( float s, float time, float speed, float period )
		{
			const auto p = std::fmod( s - time * speed, period );
			return p < 0.0f ? p + period : p;
		}

	} // namespace

	void projectile_trajectory::on_render( xdraw::draw_list& draw_list )
	{
		std::scoped_lock flight_lock( this->m_flight_mutex );
		const auto local = systems::g_local.get( );
		if ( !settings::g_misc.m_projectile_trajectory.enabled.value || systems::g_local.is_in_cinematic( ) || !local.is_alive || !local.controller )
		{
			return;
		}

		const auto now = std::chrono::steady_clock::now( );
		const auto local_pawn_handle = memory::read<std::uint32_t>( local.controller + SCHEMA( "CBasePlayerController", "m_hPawn"_hash ) );

		if ( !local_pawn_handle )
		{
			return;
		}

		const auto show_enemies = settings::g_misc.m_projectile_trajectory.show_enemies.value;
		const auto keep_thrown = settings::g_misc.m_projectile_trajectory.keep_thrown.value;
		const auto thrown = settings::g_misc.m_projectile_trajectory.thrown.value;

		for ( auto& gren : this->m_in_flight )
		{
			if ( !gren.traj.valid )
			{
				continue;
			}

			const auto is_local_thrower = gren.thrower_handle == local_pawn_handle;

			// "thrown grenades" = toda granada em voo. Sem ela: a sua so com "keep
			// line after throw" (senao o grenade trail mostra o caminho); inimigas
			// seguem "show enemies"
			if ( !thrown && ( is_local_thrower ? !keep_thrown : !( show_enemies && gren.is_enemy ) ) )
			{
				continue;
			}

			// Predicted end time is not an observed detonation. update_in_flight
			// owns this transition using entity effect ticks / disappearance.

			auto alpha{ 1.0f };

			if ( gren.detonated )
			{
				const auto elapsed = std::chrono::duration<float>( now - gren.detonate_time ).count( );
				alpha = std::clamp( 1.0f - elapsed / k_fade_duration, 0.0f, 1.0f );
			}

			if ( alpha > 0.0f )
			{
				this->render_trajectory( draw_list, gren.traj, alpha, true, local, is_local_thrower, gren.is_enemy );
			}
		}

		this->render_preview( draw_list, local );
	}

	void projectile_trajectory::on_create_move( systems::input::usercmd* cmd )
	{
		std::scoped_lock flight_lock( this->m_flight_mutex );
		this->m_should_preview = false;
		this->m_needs_air_stop = false;

		const auto& indicators = settings::g_esp.m_projectile.m_overlay.m_indicator.groups;
		// flash warning/dodge (flash_guard.cpp) tambem le o in_flight
		const auto& flash_guard = settings::g_misc.m_flash_guard;
		const auto tracking = std::ranges::any_of( indicators, []( const auto& g ) { return g.enabled.value; } )
			|| settings::g_esp.m_projectile.m_overlay.m_projectile_inferno.enabled.value
			|| flash_guard.warning.value || flash_guard.dodge.value || flash_guard.dodge.bind.key != 0;
		const auto super_toss = settings::g_misc.m_projectile_trajectory.straight_throw.value;
		if ( ( !settings::g_misc.m_projectile_trajectory.enabled.value && !super_toss && !tracking ) || systems::g_local.is_in_cinematic( ) )
		{
			this->m_in_flight.clear( );
			this->m_delay_release = false;
			this->m_delay_ticks = 0;
			return;
		}

		const auto local = systems::g_local.get( );
		if ( !local.pawn || !local.is_alive )
		{
			this->m_delay_release = false;
			this->m_delay_ticks = 0;
			return;
		}

		this->m_sv_gravity = CONVAR ("sv_gravity")->get<float>( );
		this->m_molotov_max_slope_z = std::cos(CONVAR ("weapon_molotov_maxdetonateslope")->get<float>( ) * std::numbers::pi_v<float> / 180.0f );

		this->update_in_flight( local );

		// Observing grenade indicators must not enable throw assistance.
		// Super toss sozinho (linha desligada) ainda precisa do caminho abaixo.
		if ( !settings::g_misc.m_projectile_trajectory.enabled.value && !super_toss )
		{
			this->m_delay_release = false;
			this->m_delay_ticks = 0;
			return;
		}

		const auto& ctx = combat::g_shared.ctx( );
		if ( ctx.weapon_type != cstypes::weapon_type::grenade )
		{
			this->m_delay_release = false;
			this->m_delay_ticks = 0;
			return;
		}

		// Auto throw do grenade helper e dono dos botoes e da mira: o straight throw
		// seguraria o ataque e reescreveria os angulos do lineup.
		// Grenade aim idem: com solucao ele escolhe o angulo; a linha da mira do
		// jogador some quando a linha da solucao esta sendo desenhada no lugar.
		const auto aim_owns = g_grenade_aim.owns_input( );
		if ( g_grenade_helper.owns_input( ) || aim_owns )
		{
			this->m_delay_release = false;
			this->m_delay_ticks = 0;
			this->update_weapon_properties( ctx.weapon, ctx.weapon_vdata );
			this->m_should_preview = !( aim_owns && settings::g_misc.m_grenade_aim.show_solution.value );
			return;
		}

		this->update_weapon_properties( ctx.weapon, ctx.weapon_vdata );

		const auto pin_pulled = memory::read<bool>( ctx.weapon + SCHEMA( "C_BaseCSGrenade", "m_bPinPulled"_hash ) );
		const auto throw_time = memory::read<float>( ctx.weapon + SCHEMA( "C_BaseCSGrenade", "m_fThrowTime"_hash ) );
		const auto attacking = ( cmd->buttons.value & cstypes::command_buttons::in_attack ) != 0;
		const auto attacking2 = ( cmd->buttons.value & cstypes::command_buttons::in_second_attack ) != 0;
		const auto holding_attack = attacking || attacking2;

		if ( throw_time > 0.0f )
		{
			this->m_delay_release = false;
			this->m_delay_ticks = 0;
			this->m_throw_stopping = true;

			if ( settings::g_misc.m_projectile_trajectory.straight_throw.value )
			{
				this->m_needs_air_stop = !this->m_was_forward_only;
				this->correct_throw_angles( cmd, local, ctx.weapon );
			}

			return;
		}
		else
		{
			if ( this->m_throw_stopping )
			{
				this->m_last_throw_time = std::chrono::steady_clock::now( );
			}

			this->m_throw_stopping = false;
		}

		if ( holding_attack && pin_pulled )
		{
			this->m_delay_release = false;
			this->m_delay_ticks = 0;

			const auto has_forward = ( cmd->buttons.value & cstypes::command_buttons::in_forward ) != 0;
			const auto has_back = ( cmd->buttons.value & cstypes::command_buttons::in_back ) != 0;
			const auto has_left = ( cmd->buttons.value & cstypes::command_buttons::in_moveleft ) != 0;
			const auto has_right = ( cmd->buttons.value & cstypes::command_buttons::in_moveright ) != 0;

			this->m_was_forward_only = has_forward && !has_back && !has_left && !has_right;
		}
		else if ( pin_pulled && !holding_attack && settings::g_misc.m_projectile_trajectory.straight_throw.value )
		{
			if ( !this->m_delay_release )
			{
				this->m_delay_release = true;
				this->m_delay_ticks = 0;
				this->m_delayed_strength = std::clamp( memory::read<float>( ctx.weapon + SCHEMA( "C_BaseCSGrenade", "m_flThrowStrength"_hash ) ), 0.0f, 1.0f );
				this->m_delayed_attack2 = !attacking && attacking2;
			}

			auto predicted_velocity = systems::g_prediction.pre( ).networked_velocity;
			systems::g_prediction.simulate( cmd, local, [ & ]( ) { predicted_velocity = memory::read<math::vector3>( local.pawn + SCHEMA( "C_BaseEntity", "m_vecVelocity"_hash ) ); } );

			const auto vel_contribution = predicted_velocity * k_velocity_inherit;
			const auto throw_vel = std::clamp( this->m_throw_velocity * 0.9f, 15.0f, 750.0f );
			const auto throw_speed = ( this->m_delayed_strength * 0.7f + 0.3f ) * throw_vel;

			math::vector3 desired_forward{};
			this->compute_desired_direction( desired_forward );

			const auto vel_along = desired_forward * vel_contribution.dot( desired_forward );
			const auto vel_perp = vel_contribution - vel_along;
			const auto perp_len = std::sqrt( vel_perp.length_sqr( ) );
			const auto can_compensate = perp_len < throw_speed;

			if ( can_compensate || this->m_was_forward_only || this->m_delay_ticks >= k_max_delay_ticks )
			{
				this->m_delay_release = false;
				this->m_delay_ticks = 0;
				this->m_needs_air_stop = !this->m_was_forward_only;
			}
			else
			{
				if ( this->m_delayed_attack2 )
				{
					cmd->buttons.value |= cstypes::command_buttons::in_second_attack;
					cmd->buttons.value_changed |= cstypes::command_buttons::in_second_attack;
				}
				else
				{
					cmd->buttons.value |= cstypes::command_buttons::in_attack;
					cmd->buttons.value_changed |= cstypes::command_buttons::in_attack;
				}

				this->m_needs_air_stop = true;
				++this->m_delay_ticks;
				this->m_should_preview = true;
				return;
			}
		}

		this->m_was_holding = pin_pulled;

		if ( !pin_pulled )
		{
			const auto since_throw = std::chrono::duration<float>( std::chrono::steady_clock::now( ) - this->m_last_throw_time ).count( );
			if ( since_throw < k_throw_cooldown )
			{
				return;
			}
		}

		this->m_should_preview = true;
	}

	void projectile_trajectory::setup_throw( std::uintptr_t local_pawn, std::uintptr_t weapon, math::vector3& origin, math::vector3& velocity )
	{
		auto strength{ 1.0f };

		const auto pin_pulled = memory::read<bool>( weapon + SCHEMA( "C_BaseCSGrenade", "m_bPinPulled"_hash ) );
		const auto throw_time = memory::read<float>( weapon + SCHEMA( "C_BaseCSGrenade", "m_fThrowTime"_hash ) );

		if ( pin_pulled || throw_time > 0.0f )
		{
			strength = std::clamp( memory::read<float>( weapon + SCHEMA( "C_BaseCSGrenade", "m_flThrowStrength"_hash ) ), 0.0f, 1.0f );

			if ( std::abs( strength - 0.5f ) <= 0.1f )
			{
				strength = 0.5f;
			}
		}

		auto angles = systems::g_input.get_view_angles( );
		math::helpers::normalize_angle( angles.x );
		angles.x -= ( 90.0f - std::abs( angles.x ) ) * 10.0f / 90.0f;

		auto eye_pos = systems::g_frame_data.origin( ) + memory::read<math::vector3>( local_pawn + SCHEMA( "C_BaseModelEntity", "m_vecViewOffset"_hash ) );
		eye_pos.z += strength * 12.0f - 12.0f;

		math::vector3 forward{};
		{
			const auto pitch = angles.x * ( std::numbers::pi_v<float> / 180.0f );
			const auto yaw = angles.y * ( std::numbers::pi_v<float> / 180.0f );

			forward =
			{
				std::cos( pitch ) * std::cos( yaw ),
				std::cos( pitch ) * std::sin( yaw ),
				-std::sin( pitch )
			};
		}

		const auto hull_mins = math::vector3{ -k_hull_size, -k_hull_size, -k_hull_size };
		const auto hull_maxs = math::vector3{ k_hull_size, k_hull_size, k_hull_size };
		const auto trace = systems::g_tracing.trace_hull( eye_pos, eye_pos + forward * k_forward_offset, hull_mins, hull_maxs, local_pawn, grenade_collision_mask_v );
		origin = trace.end_pos - forward * k_pull_back;

		const auto throw_velocity = std::clamp( this->m_throw_velocity * 0.9f, 15.0f, 750.0f );
		const auto throw_speed = ( strength * 0.7f + 0.3f ) * throw_velocity;
		velocity = forward * throw_speed + systems::g_prediction.pre( ).networked_velocity * k_velocity_inherit;
	}

	void projectile_trajectory::simulate( const math::vector3& start, const math::vector3& velocity, std::uintptr_t thrower_pawn, trajectory& out )
	{
		out.points.clear( );
		out.points.reserve( k_max_ticks / k_ticks_per_point );
		out.bounces.clear( );
		out.valid = false;
		out.end_tick = -1;
		out.on_surface = false;
		out.extinguished = false;
		out.end_velocity = velocity;

		auto pos = start;
		auto vel = velocity;
		auto bounce_count{ 0 };
		auto tick_timer{ 0 };
		const auto is_smoke = this->m_weapon_hash == "weapon_smokegrenade"_hash;
		const auto is_molotov = this->m_weapon_hash == "weapon_molotov"_hash || this->m_weapon_hash == "weapon_incgrenade"_hash;

		for ( auto tick = 0; tick < k_max_ticks; ++tick )
		{
			if ( tick_timer == 0 )
			{
				out.points.push_back( { pos } );
			}

			auto hit{ false };
			auto impact_detonate{ false };
			this->step_simulation( pos, vel, thrower_pawn, tick, hit, impact_detonate );

			if ( hit )
			{
				++bounce_count;
				out.bounces.push_back( pos );
				out.end_velocity = this->m_hit_velocity;
			}

			const auto velocity_stopped = std::abs( vel.x ) < 20.0f && std::abs( vel.y ) < 20.0f && vel.length_sqr( ) < k_stop_speed_sq;
			// precise: smoke que encosta em chama acesa estoura ali mesmo
			const auto smoke_in_fire = this->m_precise && is_smoke && this->touches_fire( pos );

			if ( impact_detonate || smoke_in_fire || this->should_detonate( vel, tick ) || bounce_count > k_max_bounces || velocity_stopped )
			{
				out.end_tick = tick;
				out.end_pos = pos;
				out.duration = static_cast< float >( tick ) * cstypes::tick_interval;
				out.on_surface = impact_detonate || ( hit && is_molotov );
				out.extinguished = this->m_precise && is_molotov && this->inside_smoke( pos );
				break;
			}

			if ( hit || ++tick_timer >= k_ticks_per_point )
			{
				tick_timer = 0;
			}
		}

		if ( !out.points.empty( ) && out.end_tick >= 0 )
		{
			if ( out.points.back( ).distance_sqr( out.end_pos ) > 1.0f )
			{
				out.points.push_back( { out.end_pos } );
			}
		}

		out.valid = out.end_tick >= 0;
	}

	void projectile_trajectory::step_simulation( math::vector3& pos, math::vector3& vel, std::uintptr_t thrower_pawn, int sim_tick, bool& hit, bool& detonated )
	{
		detonated = false;

		const auto gravity = this->m_sv_gravity * k_gravity_scale;
		const auto new_vel_z = vel.z - gravity * cstypes::tick_interval;

		const math::vector3 move
		{
			vel.x * cstypes::tick_interval,
			vel.y * cstypes::tick_interval,
			( vel.z + new_vel_z ) * 0.5f * cstypes::tick_interval
		};

		vel.z = new_vel_z;

		const auto hull_mins = math::vector3{ -k_hull_size, -k_hull_size, -k_hull_size };
		const auto hull_maxs = math::vector3{ k_hull_size, k_hull_size, k_hull_size };
		const auto move_dest = pos + move;

		const auto [travel_end, world_hit_trace] = grenade_trace_hull_segment(
			pos, move_dest, hull_mins, hull_maxs, thrower_pawn, sim_tick );

		pos = travel_end;

		if ( world_hit_trace.has_value( ) )
		{
			hit = true;
			this->m_hit_velocity = vel;
			this->resolve_collision( *world_hit_trace, pos, vel, thrower_pawn, sim_tick, detonated );
		}
		else
		{
			hit = false;
		}
	}

	void projectile_trajectory::resolve_collision( const systems::tracing::result& trace, math::vector3& pos, math::vector3& vel, std::uintptr_t thrower_pawn, int sim_tick, bool& detonated ) const
	{
		detonated = false;

		if ( this->m_weapon_hash == "weapon_molotov"_hash || this->m_weapon_hash == "weapon_incgrenade"_hash )
		{
			if ( trace.normal.z >= this->m_molotov_max_slope_z || vel.length_sqr( ) < k_stop_speed_sq )
			{
				detonated = true;
				vel = {};
				return;
			}
		}

		auto new_vel = clip_velocity( vel, trace.normal, 2.0f );

		new_vel.x *= k_elasticity;
		new_vel.y *= k_elasticity;
		new_vel.z *= k_elasticity;

		if ( trace.hit_entity )
		{
			if ( !grenade_passes_through_hit_entity( trace.hit_entity ) )
			{
				const auto health = memory::read<int>( trace.hit_entity + SCHEMA( "C_BaseEntity", "m_iHealth"_hash ) );
				if ( health > 0 && health <= 100 )
				{
					if ( trace.fraction > k_player_hit_fraction_threshold )
					{
						const auto speed_sq = new_vel.length_sqr( );

						if ( speed_sq > k_steep_bounce_speed_sq )
						{
							const auto dot = new_vel.normalized( ).dot( trace.normal );

							if ( dot > k_player_dampen_dot_threshold )
							{
								const auto dampen = ( 1.0f - dot ) + 0.5f;
								new_vel.x *= dampen;
								new_vel.y *= dampen;
								new_vel.z *= dampen;
							}
						}
					}
				}
			}
		}

		if ( trace.normal.z > k_steep_bounce_normal_z )
		{
			const auto speed_sq = new_vel.length_sqr( );

			if ( speed_sq > k_steep_bounce_speed_sq )
			{
				const auto dot = new_vel.normalized( ).dot( trace.normal );
				if ( dot > 0.5f )
				{
					const auto dampen = 1.5f - dot;
					new_vel.x *= dampen;
					new_vel.y *= dampen;
					new_vel.z *= dampen;
				}
			}
		}

		if ( new_vel.length_sqr( ) < k_stop_speed_sq )
		{
			vel = {};
			return;
		}

		vel = new_vel;

		const auto remaining = 1.0f - trace.fraction;
		if ( remaining > 0.0f )
		{
			const auto hull_mins = math::vector3{ -k_hull_size, -k_hull_size, -k_hull_size };
			const auto hull_maxs = math::vector3{ k_hull_size, k_hull_size, k_hull_size };
			const auto slide_goal = pos + new_vel * ( remaining * cstypes::tick_interval );

			const auto [slide_end, slide_hit] = grenade_trace_hull_segment(
				pos, slide_goal, hull_mins, hull_maxs, thrower_pawn, sim_tick );

			( void ) slide_hit;

			pos = slide_end;
		}
	}

	void projectile_trajectory::set_simulation_params( std::uintptr_t weapon_hash )
	{
		switch ( weapon_hash )
		{
		case "weapon_molotov"_hash:
		case "weapon_incgrenade"_hash:
			this->m_detonate_time = 2.0f;
			this->m_velocity_threshold = 0.0f;
			break;
		case "weapon_decoy"_hash:
			this->m_detonate_time = 2.0f;
			this->m_velocity_threshold = 0.2f;
			break;
		default:
			this->m_detonate_time = 1.5f;
			this->m_velocity_threshold = 0.1f;
			break;
		}
	}

	bool projectile_trajectory::should_detonate( const math::vector3& vel, int tick ) const
	{
		switch ( this->m_weapon_hash )
		{
		case "weapon_smokegrenade"_hash:
		case "weapon_decoy"_hash:
		{
			const auto speed_2d = std::sqrt( vel.x * vel.x + vel.y * vel.y );
			const auto check_ticks = static_cast< int >( 0.2f / cstypes::tick_interval );
			return speed_2d < this->m_velocity_threshold && ( tick % check_ticks ) == 0;
		}
		case "weapon_molotov"_hash:
		case "weapon_incgrenade"_hash:
			return static_cast< float >( tick ) * cstypes::tick_interval > this->m_detonate_time;
		case "weapon_flashbang"_hash:
		case "weapon_hegrenade"_hash:
			return static_cast< float >( tick - 8 ) * cstypes::tick_interval > this->m_detonate_time;
		default:
			return false;
		}
	}

	math::vector3 projectile_trajectory::clip_velocity( const math::vector3& velocity, const math::vector3& normal, float overbounce )
	{
		const auto backoff = velocity.dot( normal ) * overbounce;

		math::vector3 out
		{
			velocity.x - normal.x * backoff,
			velocity.y - normal.y * backoff,
			velocity.z - normal.z * backoff
		};

		if ( std::abs( out.x ) < 0.1f ) out.x = 0.0f;
		if ( std::abs( out.y ) < 0.1f ) out.y = 0.0f;
		if ( std::abs( out.z ) < 0.1f ) out.z = 0.0f;

		return out;
	}

	void projectile_trajectory::update_weapon_properties( std::uintptr_t weapon, std::uintptr_t weapon_vdata )
	{
		if ( !weapon_vdata || weapon_vdata == this->m_weapon_vdata )
		{
			return;
		}

		this->m_weapon_vdata = weapon_vdata;
		this->m_throw_velocity = std::clamp( memory::read<float>( weapon_vdata + SCHEMA( "CCSWeaponBaseVData", "m_flThrowVelocity"_hash ) ), 1.0f, 10000.0f );

		const auto name_ptr = memory::read<std::uintptr_t>( weapon_vdata + SCHEMA( "CCSWeaponBaseVData", "m_szName"_hash ) );
		if ( !name_ptr )
		{
			this->m_weapon_hash = 0;
			this->m_detonate_time = 1.5f;
			this->m_velocity_threshold = 0.1f;
			return;
		}

		const auto name = memory::read_string( name_ptr, 64 );
		this->m_weapon_hash = fnv1a::runtime_hash( name.c_str( ) );

		switch ( this->m_weapon_hash )
		{
		case "weapon_molotov"_hash:
		case "weapon_incgrenade"_hash:
			this->m_detonate_time = 2.0f;
			this->m_velocity_threshold = 0.0f;
			break;
		case "weapon_decoy"_hash:
			this->m_detonate_time = 2.0f;
			this->m_velocity_threshold = 0.2f;
			break;
		default:
			this->m_detonate_time = 1.5f;
			this->m_velocity_threshold = 0.1f;
			break;
		}
	}

	void projectile_trajectory::update_in_flight( const systems::local::snapshot& local )
	{
		this->m_sv_gravity = CONVAR ("sv_gravity")->get<float>( );
		this->m_molotov_max_slope_z = std::cos(CONVAR ("weapon_molotov_maxdetonateslope")->get<float>( ) * std::numbers::pi_v<float> / 180.0f );

		const auto local_pawn_handle = memory::read<std::uint32_t>( local.controller + SCHEMA( "CBasePlayerController", "m_hPawn"_hash ) );
		const auto local_team = memory::read<std::int32_t>( local.pawn + SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) );
		const auto now = std::chrono::steady_clock::now( );
		const auto projectiles = systems::g_entities.get_by_type( systems::entities::type::projectile );

		// granada em voo sempre com o fim exato do servidor (como o neverwin)
		this->collect_precise_context( );
		this->m_precise = true;
		struct precise_off { bool& flag; ~precise_off( ) { flag = false; } } precise_guard{ this->m_precise };

		std::unordered_set<std::uintptr_t> alive{};

		for ( const auto& entry : projectiles )
		{
			if ( !entry.ptr )
			{
				continue;
			}

			const auto wh = this->get_other_name( entry.schema_hash );
			if ( !wh )
			{
				continue;
			}

			const auto thrower_handle = memory::read<std::uint32_t>( entry.ptr + SCHEMA( "C_BaseGrenade", "m_hThrower"_hash ) );
			auto is_enemy{ true };

			if ( thrower_handle == local_pawn_handle )
			{
				is_enemy = false;
			}
			else if ( thrower_handle && thrower_handle != 0xffffffff )
			{
				const auto thrower = systems::g_entities.lookup( thrower_handle );
				if ( thrower )
				{
					const auto thrower_team = memory::read<std::int32_t>( thrower + SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) );
					is_enemy = thrower_team != local_team;
				}
			}

			alive.insert( entry.ptr );

			in_flight_grenade* existing{ nullptr };

			for ( auto& gren : this->m_in_flight )
			{
				if ( gren.entity == entry.ptr )
				{
					existing = &gren;
					break;
				}
			}

			if ( existing )
			{
				existing->last_seen = now;

				if ( !existing->corrected )
				{
					const auto initial_pos = memory::read<math::vector3>( entry.ptr + SCHEMA( "C_BaseCSGrenadeProjectile", "m_vInitialPosition"_hash ) );
					const auto initial_vel = memory::read<math::vector3>( entry.ptr + SCHEMA( "C_BaseCSGrenadeProjectile", "m_vInitialVelocity"_hash ) );

					if ( initial_vel.length_sqr( ) >= 1.0f )
					{
						const auto saved_hash = this->m_weapon_hash;
						const auto saved_detonate = this->m_detonate_time;
						const auto saved_threshold = this->m_velocity_threshold;

						this->m_weapon_hash = existing->weapon_hash;
						this->set_simulation_params( existing->weapon_hash );

						const auto ignore = existing->thrower_handle ? systems::g_entities.lookup( existing->thrower_handle ) : local.pawn;
						this->simulate( initial_pos, initial_vel, ignore ? ignore : local.pawn, existing->traj );

						this->m_weapon_hash = saved_hash;
						this->m_detonate_time = saved_detonate;
						this->m_velocity_threshold = saved_threshold;

						existing->corrected = true;
					}
				}

				if ( !existing->detonated )
				{
					auto effect_started{ false };

					switch ( wh )
					{
					case "weapon_hegrenade"_hash:
					case "weapon_flashbang"_hash:
						effect_started = memory::read<std::int32_t>( entry.ptr + SCHEMA( "C_BaseCSGrenadeProjectile", "m_nExplodeEffectTickBegin"_hash ) ) > 0;
						break;
					case "weapon_smokegrenade"_hash:
						effect_started = memory::read<std::int32_t>( entry.ptr + SCHEMA( "C_SmokeGrenadeProjectile", "m_nSmokeEffectTickBegin"_hash ) ) > 0;
						break;
					case "weapon_decoy"_hash:
						effect_started = memory::read<std::int32_t>( entry.ptr + SCHEMA( "C_DecoyProjectile", "m_nDecoyShotTick"_hash ) ) > 0;
						break;
					default:
						break;
					}

					if ( effect_started )
					{
						existing->detonated = true;
						existing->detonate_time = now;
					}
				}

				continue;
			}

			{
				auto already_detonated{ false };

				switch ( wh )
				{
				case "weapon_hegrenade"_hash:
				case "weapon_flashbang"_hash:
					already_detonated = memory::read<std::int32_t>( entry.ptr + SCHEMA( "C_BaseCSGrenadeProjectile", "m_nExplodeEffectTickBegin"_hash ) ) > 0;
					break;
				case "weapon_smokegrenade"_hash:
					already_detonated = memory::read<std::int32_t>( entry.ptr + SCHEMA( "C_SmokeGrenadeProjectile", "m_nSmokeEffectTickBegin"_hash ) ) > 0;
					break;
				case "weapon_decoy"_hash:
					already_detonated = memory::read<std::int32_t>( entry.ptr + SCHEMA( "C_DecoyProjectile", "m_nDecoyShotTick"_hash ) ) > 0;
					break;
				default:
					break;
				}

				if ( already_detonated )
				{
					continue;
				}
			}

			const auto initial_pos = memory::read<math::vector3>( entry.ptr + SCHEMA( "C_BaseCSGrenadeProjectile", "m_vInitialPosition"_hash ) );
			const auto initial_vel = memory::read<math::vector3>( entry.ptr + SCHEMA( "C_BaseCSGrenadeProjectile", "m_vInitialVelocity"_hash ) );

			if ( initial_vel.length_sqr( ) < 1.0f )
			{
				continue;
			}

			const auto saved_hash = this->m_weapon_hash;
			const auto saved_detonate = this->m_detonate_time;
			const auto saved_threshold = this->m_velocity_threshold;

			this->m_weapon_hash = wh;
			this->set_simulation_params( wh );

			in_flight_grenade gren{};
			gren.entity = entry.ptr;
			gren.weapon_hash = wh;
			gren.thrower_handle = thrower_handle;
			gren.is_enemy = is_enemy;
			gren.throw_time = now;
			gren.last_seen = now;
			gren.corrected = true;

			const auto ignore = thrower_handle ? systems::g_entities.lookup( thrower_handle ) : local.pawn;
			this->simulate( initial_pos, initial_vel, ignore ? ignore : local.pawn, gren.traj );

			this->m_weapon_hash = saved_hash;
			this->m_detonate_time = saved_detonate;
			this->m_velocity_threshold = saved_threshold;

			this->m_in_flight.push_back( std::move( gren ) );
		}

		for ( auto& gren : this->m_in_flight )
		{
			if ( gren.detonated || alive.contains( gren.entity ) )
			{
				continue;
			}

			if ( std::chrono::duration<float>( now - gren.last_seen ).count( ) >= k_missing_grace )
			{
				gren.detonated = true;
				gren.detonate_time = now;
			}
		}

		std::erase_if( this->m_in_flight, [ &now, &alive ]( const in_flight_grenade& g )
			{
				if ( !g.detonated )
				{
					return false;
				}

				return std::chrono::duration<float>( now - g.detonate_time ).count( ) > k_fade_duration && !alive.contains( g.entity );
			} );
	}

	std::uintptr_t projectile_trajectory::get_other_name( std::uint32_t schema_hash )
	{
		switch ( schema_hash )
		{
		case "C_HEGrenadeProjectile"_hash:    return "weapon_hegrenade"_hash;
		case "C_FlashbangProjectile"_hash:    return "weapon_flashbang"_hash;
		case "C_SmokeGrenadeProjectile"_hash: return "weapon_smokegrenade"_hash;
		case "C_MolotovProjectile"_hash:      return "weapon_molotov"_hash;
		case "C_DecoyProjectile"_hash:        return "weapon_decoy"_hash;
		default:                              return 0;
		}
	}

	void projectile_trajectory::correct_throw_angles( systems::input::usercmd* cmd, const systems::local::snapshot& local, std::uintptr_t weapon )
	{
		const auto throw_time = memory::read<float>( weapon + SCHEMA( "C_BaseCSGrenade", "m_fThrowTime"_hash ) );
		if ( throw_time <= 0.0f )
		{
			return;
		}

		auto strength = std::clamp( memory::read<float>( weapon + SCHEMA( "C_BaseCSGrenade", "m_flThrowStrength"_hash ) ), 0.0f, 1.0f );
		if ( std::abs( strength - 0.5f ) <= 0.1f )
		{
			strength = 0.5f;
		}

		const auto throw_vel = std::clamp( this->m_throw_velocity * 0.9f, 15.0f, 750.0f );
		const auto throw_speed = ( strength * 0.7f + 0.3f ) * throw_vel;

		math::vector3 desired_forward{};
		this->compute_desired_direction( desired_forward );

		const auto base = cmd->csgo_user_cmd.mutable_base( );
		if ( !base )
		{
			return;
		}

		auto predicted_velocity = systems::g_prediction.pre( ).networked_velocity;
		systems::g_prediction.simulate( cmd, local, [ & ]( ) { predicted_velocity = memory::read<math::vector3>( local.pawn + SCHEMA( "C_BaseEntity", "m_vecVelocity"_hash ) ); } );

		if ( predicted_velocity.length_sqr( ) < 1.0f )
		{
			return;
		}

		const auto vel_contribution = predicted_velocity * k_velocity_inherit;
		const auto vel_along = desired_forward * vel_contribution.dot( desired_forward );
		const auto vel_perp = vel_contribution - vel_along;
		const auto perp_len_sq = vel_perp.length_sqr( );

		if ( perp_len_sq >= throw_speed * throw_speed )
		{
			return;
		}

		const auto forward_component = std::sqrt( throw_speed * throw_speed - perp_len_sq );
		const auto total_along_desired = vel_contribution.dot( desired_forward ) + forward_component;

		if ( total_along_desired <= 0.0f )
		{
			return;
		}

		auto corrected = ( desired_forward * total_along_desired - vel_contribution ) * ( 1.0f / throw_speed );
		auto len = corrected.length( );

		if ( len < 0.001f )
		{
			return;
		}

		corrected = corrected * ( 1.0f / len );

		auto corrected_pitch = -std::asin( std::clamp( corrected.z, -1.0f, 1.0f ) ) * ( 180.0f / std::numbers::pi_v<float> );
		auto corrected_yaw = std::atan2( corrected.y, corrected.x ) * ( 180.0f / std::numbers::pi_v<float> );
		auto input_pitch = corrected_pitch;

		for ( auto i = 0; i < 16; ++i )
		{
			const auto bias = ( 90.0f - std::abs( input_pitch ) ) * 10.0f / 90.0f;
			input_pitch = corrected_pitch + bias;
		}

		input_pitch = std::clamp( input_pitch, -89.0f, 89.0f );

		base->mutable_viewangles( )->set_x( input_pitch );
		base->mutable_viewangles( )->set_y( corrected_yaw );
	}

	void projectile_trajectory::compute_desired_direction( math::vector3& desired_forward ) const
	{
		auto angles = systems::g_input.get_view_angles( );

		if ( angles.x > 90.0f )
		{
			angles.x -= 360.0f;
		}
		else if ( angles.x < -90.0f )
		{
			angles.x += 360.0f;
		}

		angles.x -= ( 90.0f - std::abs( angles.x ) ) * 10.0f / 90.0f;

		const auto pitch = angles.x * ( std::numbers::pi_v<float> / 180.0f );
		const auto yaw = angles.y * ( std::numbers::pi_v<float> / 180.0f );

		desired_forward =
		{
			std::cos( pitch ) * std::cos( yaw ),
			std::cos( pitch ) * std::sin( yaw ),
			-std::sin( pitch )
		};
	}


	std::vector<projectile_trajectory::damage_info> projectile_trajectory::estimate_he_damage( const math::vector3& endpoint ) const
	{
		std::vector<damage_info> result;
		const auto local = systems::g_local.get( );
		if ( !local.pawn || !local.controller || !local.is_alive ) return result;
		trajectory probe{};
		probe.valid = true; probe.end_tick = 0; probe.end_pos = endpoint;
		this->compute_damage_at_endpoint( probe, result, local, true );
		return result;
	}
	void projectile_trajectory::compute_damage_at_endpoint( const trajectory& traj, std::vector<damage_info>& damages, const systems::local::snapshot& local, bool include_self ) const
	{
		damages.clear( );

		if ( !traj.valid || traj.end_tick < 0 )
		{
			return;
		}

		if ( !include_self && this->m_weapon_hash != "weapon_hegrenade"_hash )
		{
			return;
		}

		constexpr auto base_damage{ 99.0f };
		constexpr auto damage_radius{ 350.0f };
		constexpr auto sigma{ 116.6f };

		const auto trace_start = traj.end_pos + math::vector3{ 0.0f, 0.0f, 1.0f };
		const auto players = systems::g_entities.get_by_type( systems::entities::type::player );

		int checked{};
		for ( const auto& player : players )
		{
			if ( ++checked > 64 ) break;
			if ( !player.ptr || ( !include_self && player.ptr == local.controller ) )
			{
				continue;
			}

			if ( !memory::safe_read<bool>( player.ptr + SCHEMA( "CCSPlayerController", "m_bPawnIsAlive"_hash ) ).value_or( bool{} ) )
			{
				continue;
			}

			const auto pawn_handle = memory::safe_read<std::uint32_t>( player.ptr + SCHEMA( "CBasePlayerController", "m_hPawn"_hash ) ).value_or( std::uint32_t{} );
			const auto pawn = systems::g_entities.lookup( pawn_handle );

			if ( !pawn || ( !include_self && pawn == local.pawn ) )
			{
				continue;
			}

			const auto team = memory::safe_read<std::int32_t>( pawn + SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) ).value_or( std::int32_t{} );
			if ( pawn != local.pawn && !local.is_this_other_team( team ) )
			{
				continue;
			}

			const auto health = memory::safe_read<std::int32_t>( pawn + SCHEMA( "C_BaseEntity", "m_iHealth"_hash ) ).value_or( std::int32_t{} );
			if ( health <= 0 )
			{
				continue;
			}

			const auto game_scene_node = memory::safe_read<std::uintptr_t>( pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) ).value_or( std::uintptr_t{} );
			if ( !game_scene_node )
			{
				continue;
			}

			if ( memory::safe_read<bool>( game_scene_node + SCHEMA( "CGameSceneNode", "m_bDormant"_hash ) ).value_or( bool{} ) )
			{
				continue;
			}

			const auto player_origin = memory::safe_read<math::vector3>( game_scene_node + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) ).value_or( math::vector3{} );
			const auto center = player_origin + math::vector3{ 0.0f, 0.0f, 36.0f };
			const auto delta = center - traj.end_pos;
			const auto distance = std::sqrt( delta.length_sqr( ) );

			if ( distance > damage_radius )
			{
				continue;
			}

			const auto trace = systems::g_tracing.trace( trace_start, center, pawn == local.pawn ? 0 : local.pawn );
			const auto visible = trace.fraction >= 0.97f || trace.hit_entity == pawn;

			if ( !visible )
			{
				continue;
			}

			const auto falloff = std::exp( -( distance * distance ) / ( 2.0f * sigma * sigma ) );
			auto adjusted_damage = base_damage * falloff;
			const auto armor = memory::safe_read<std::int32_t>( pawn + SCHEMA( "C_CSPlayerPawn", "m_ArmorValue"_hash ) ).value_or( std::int32_t{} );

			if ( armor > 0 )
			{
				constexpr auto armor_ratio{ 1.2f * 0.5f };
				const auto damage_to_health = adjusted_damage * armor_ratio;
				const auto damage_to_armor = ( adjusted_damage - damage_to_health );

				if ( damage_to_armor <= static_cast< float >( armor ) )
				{
					adjusted_damage = damage_to_health;
				}
				else
				{
					adjusted_damage = adjusted_damage - static_cast< float >( armor );
				}
			}

			const auto final_damage = static_cast< int >( adjusted_damage );
			if ( final_damage <= 0 )
			{
				continue;
			}

			damages.push_back( { final_damage, final_damage >= health, center, pawn == local.pawn } );
		}
	}

	void projectile_trajectory::render_preview( xdraw::draw_list& draw_list, const systems::local::snapshot& local )
	{
		if ( !this->m_should_preview || !systems::g_frame_data.valid( ) )
		{
			return;
		}

		const auto weapon_services = memory::read<std::uintptr_t>( local.pawn + SCHEMA( "C_BasePlayerPawn", "m_pWeaponServices"_hash ) );
		if ( !weapon_services )
		{
			return;
		}

		const auto weapon_handle = memory::read<std::uint32_t>( weapon_services + SCHEMA( "CPlayer_WeaponServices", "m_hActiveWeapon"_hash ) );
		if ( !weapon_handle || weapon_handle == 0xffffffff )
		{
			return;
		}

		const auto weapon = systems::g_entities.lookup( weapon_handle );
		if ( !weapon )
		{
			return;
		}

		const auto& cfg = settings::g_misc.m_projectile_trajectory;
		if ( cfg.pin_pulled_only.value && !memory::read<bool>( weapon + SCHEMA( "C_BaseCSGrenade", "m_bPinPulled"_hash ) ) )
		{
			return;
		}

		math::vector3 origin{}, velocity{};
		this->setup_throw( local.pawn, weapon, origin, velocity );

		if ( settings::g_misc.m_projectile_trajectory.straight_throw.value )
		{
			const auto player_velocity = systems::g_prediction.pre( ).networked_velocity;
			if ( player_velocity.length_sqr( ) >= 1.0f )
			{
				velocity = velocity - player_velocity * k_velocity_inherit;

				const auto dir = velocity.normalized( );
				const auto vel_along = dir * ( player_velocity * k_velocity_inherit ).dot( dir );
				velocity = velocity + vel_along;
			}
		}

		trajectory frame_traj{};
		this->m_precise = cfg.precise.value;
		if ( this->m_precise )
			this->collect_precise_context( );
		this->simulate( origin, velocity, local.pawn, frame_traj );
		this->m_precise = false;

		if ( frame_traj.valid )
		{
			this->m_held = { frame_traj, this->m_weapon_hash };
			this->m_held_time = std::chrono::steady_clock::now( );
			this->render_trajectory( draw_list, frame_traj, 1.0f, false, local );
		}
	}

	void projectile_trajectory::collect_precise_context( )
	{
		this->m_precise_fires.clear( );
		this->m_precise_smokes.clear( );
		const int count_offset = SCHEMA( "C_Inferno", "m_fireCount"_hash );
		const int positions_offset = SCHEMA( "C_Inferno", "m_firePositions"_hash );
		const int burning_offset = SCHEMA( "C_Inferno", "m_bFireIsBurning"_hash );
		const int smoke_tick_offset = SCHEMA( "C_SmokeGrenadeProjectile", "m_nSmokeEffectTickBegin"_hash );
		for ( const auto& e : systems::g_entities.get_by_type( systems::entities::type::projectile ) )
		{
			if ( e.schema_hash == "C_Inferno"_hash && count_offset > 0 && positions_offset > 0 && burning_offset > 0 )
			{
				const auto count = std::clamp( memory::safe_read<int>( e.ptr + count_offset ).value_or( 0 ), 0, 64 );
				for ( auto i = 0; i < count; ++i )
				{
					if ( !memory::safe_read<bool>( e.ptr + burning_offset + i ).value_or( false ) )
						continue;
					const auto p = memory::safe_read<math::vector3>( e.ptr + positions_offset + i * sizeof( math::vector3 ) );
					if ( p && std::isfinite( p->x ) && std::isfinite( p->z ) )
						this->m_precise_fires.push_back( *p );
				}
			}
			else if ( e.schema_hash == "C_SmokeGrenadeProjectile"_hash && smoke_tick_offset > 0 &&
				memory::safe_read<int>( e.ptr + smoke_tick_offset ).value_or( 0 ) > 0 )
			{
				this->m_precise_smokes.push_back( e.ptr );
			}
		}
	}

	bool projectile_trajectory::touches_fire( const math::vector3& pos ) const
	{
		// raio de uma chama (m_maxFireHalfWidth ~30) + casco da granada
		for ( const auto& f : this->m_precise_fires )
		{
			const auto d = pos - f;
			if ( d.x * d.x + d.y * d.y < 34.0f * 34.0f && d.z > -8.0f && d.z < 56.0f )
				return true;
		}
		return false;
	}

	bool projectile_trajectory::inside_smoke( const math::vector3& pos ) const
	{
		for ( const auto smoke : this->m_precise_smokes )
			if ( features::esp::smoke_volume::contains( smoke, pos ) )
				return true;
		return false;
	}

	bool projectile_trajectory::hits_teammate( const math::vector3& endpoint, const systems::local::snapshot& local ) const
	{
		constexpr auto damage_radius{ 350.0f };
		const auto trace_start = endpoint + math::vector3{ 0.0f, 0.0f, 1.0f };
		int checked{};
		for ( const auto& player : systems::g_entities.get_by_type( systems::entities::type::player ) )
		{
			if ( ++checked > 64 ) break;
			if ( !player.ptr || player.ptr == local.controller )
				continue;
			if ( !memory::safe_read<bool>( player.ptr + SCHEMA( "CCSPlayerController", "m_bPawnIsAlive"_hash ) ).value_or( false ) )
				continue;
			const auto pawn = systems::g_entities.lookup( memory::safe_read<std::uint32_t>( player.ptr + SCHEMA( "CBasePlayerController", "m_hPawn"_hash ) ).value_or( 0 ) );
			if ( !pawn || pawn == local.pawn )
				continue;
			const auto team = memory::safe_read<std::int32_t>( pawn + SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) ).value_or( 0 );
			if ( local.is_this_other_team( team ) )
				continue;
			const auto node = memory::safe_read<std::uintptr_t>( pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) ).value_or( 0 );
			if ( !node || memory::safe_read<bool>( node + SCHEMA( "CGameSceneNode", "m_bDormant"_hash ) ).value_or( true ) )
				continue;
			const auto center = memory::safe_read<math::vector3>( node + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) ).value_or( math::vector3{} ) + math::vector3{ 0.0f, 0.0f, 36.0f };
			const auto delta = center - endpoint;
			if ( delta.length_sqr( ) > damage_radius * damage_radius )
				continue;
			const auto trace = systems::g_tracing.trace( trace_start, center, local.pawn );
			if ( trace.fraction >= 0.97f || trace.hit_entity == pawn )
				return true;
		}
		return false;
	}

	void projectile_trajectory::render_trajectory( xdraw::draw_list& draw_list, const trajectory& traj, float alpha, bool is_thrown, const systems::local::snapshot& local, bool is_local_thrower, bool is_enemy ) const
	{
		if ( !traj.valid || traj.points.size( ) < 2 )
		{
			return;
		}

		const auto& cfg = settings::g_misc.m_projectile_trajectory;
		const auto& points = traj.points;
		const auto count = points.size( );

		std::vector<damage_info> damages{};
		if ( is_local_thrower )
		{
			const bool preview_self=!is_thrown && cfg.preview_damage.value && cfg.preview_self_damage.value && m_weapon_hash=="weapon_hegrenade"_hash;
			this->compute_damage_at_endpoint( traj, damages, local, preview_self );
		}

		const auto has_damage = !damages.empty( );
		// HE na mao que pega em alguem do time ganha a cor team damage
		const auto team_damage = is_local_thrower && !is_thrown && this->m_weapon_hash == "weapon_hegrenade"_hash && traj.end_tick >= 0 &&
			this->hits_teammate( traj.end_pos, local );
		const auto& color = team_damage ? cfg.team_damage_color : !is_local_thrower
			? ( is_enemy ? cfg.enemy_color : cfg.thrown_color )
			: ( is_thrown ? ( has_damage ? cfg.will_deal_damage_thrown_color : cfg.thrown_color ) : ( has_damage ? cfg.will_deal_damage_held_color : cfg.held_color ) );
		// curva do brilho ao longo da linha: 1 = queda linear de 60% ate a queda
		const auto exponent = std::clamp( cfg.exponent.value, 0.1f, 8.0f );

		std::vector<screen_run> runs{};
		{
			screen_run raw{};
			const auto close_run = [ & ]( )
				{
					if ( raw.size( ) >= 2 )
					{
						auto run = resample( raw );
						if ( run.size( ) >= 2 )
							runs.push_back( std::move( run ) );
					}
					raw = {};
				};

			for ( auto i = 0ull; i < count; ++i )
			{
				const auto screen = systems::g_view.project( points[ i ] );
				if ( !systems::g_view.projection_valid( screen ) )
				{
					close_run( );
					continue;
				}

				const auto t = static_cast< float >( i ) / static_cast< float >( count - 1 );
				const auto fade = alpha * ( 1.0f - std::pow( t, exponent ) * 0.6f );
				const auto a = static_cast< std::uint8_t >( static_cast< float >( color.value.a ) * fade );
				raw.push( screen.x, screen.y, { color.value.r, color.value.g, color.value.b, a }, 0.0f );
			}
			close_run( );
		}

		using material = settings::misc::projectile_trajectory::material_kind;
		const auto kind = std::clamp( cfg.material.value, 0, static_cast< int >( material::k_material_count ) - 1 );
		const auto w = std::clamp( cfg.width.value, 0.25f, 4.0f );
		const auto base = 1.5f * w;
		// relogio da animacao: fmod em double pra nao perder precisao com uptime alto
		const auto time = static_cast< float >( std::fmod( std::chrono::duration<double>( std::chrono::steady_clock::now( ).time_since_epoch( ) ).count( ), 3600.0 ) );

		std::vector<xdraw::color> tmp{};
		const auto recolor = [ & ]( const screen_run& r, auto&& fn ) -> const std::vector<xdraw::color>&
			{
				tmp.resize( r.size( ) );
				for ( auto i = 0ull; i < r.size( ); ++i )
					tmp[ i ] = fn( i, r.cols[ i ] );
				return tmp;
			};
		const auto stroke = [ ]( xdraw::draw_list& dl, const screen_run& r, const std::vector<xdraw::color>& cols, float th )
			{
				dl.polyline_gradient( r.pts, cols, false, th );
			};
		// pedacos continuos da run onde on( i ) vale (tracejado)
		const auto stroke_where = [ ]( xdraw::draw_list& dl, const screen_run& r, const std::vector<xdraw::color>& cols, float th, auto&& on )
			{
				const auto n = r.size( );
				auto i = 0ull;
				while ( i < n )
				{
					if ( !on( i ) ) { ++i; continue; }
					auto j = i;
					while ( j + 1 < n && on( j + 1 ) ) ++j;
					if ( j > i )
						dl.polyline_gradient( std::span<const float>( r.pts.data( ) + i * 2, ( j - i + 1 ) * 2 ),
							std::span<const xdraw::color>( cols.data( ) + i, j - i + 1 ), false, th );
					i = j + 1;
				}
			};

		// glow_pass: mesma forma, so o traco colorido (sem contorno/brilho interno),
		// alpha ja escalado pela forca do glow
		const auto paint = [ & ]( xdraw::draw_list& dl, const screen_run& r, float a_mul, bool glow_pass )
			{
				const auto scaled = [ & ]( float extra ) -> const std::vector<xdraw::color>&
					{ return recolor( r, [ & ]( std::size_t, xdraw::color c ) { return shade( c, 0.0f, a_mul * extra ); } ); };

				switch ( kind )
				{
				default:
				case material::solid:
					stroke( dl, r, scaled( 1.0f ), base );
					break;
				case material::outline:
					if ( !glow_pass )
						stroke( dl, r, recolor( r, [ & ]( std::size_t, xdraw::color c ) { return xdraw::color{ 0, 0, 0, static_cast< std::uint8_t >( c.a * a_mul * 0.85f ) }; } ), base + 2.0f );
					stroke( dl, r, scaled( 1.0f ), base );
					break;
				case material::neon:
					stroke( dl, r, scaled( 0.35f ), base * 3.0f );
					stroke( dl, r, scaled( 1.0f ), base * 1.4f );
					if ( !glow_pass )
						stroke( dl, r, recolor( r, [ & ]( std::size_t, xdraw::color c ) { return shade( c, 0.75f, a_mul ); } ), std::max( 1.0f, base * 0.6f ) );
					break;
				case material::tube:
					if ( !glow_pass )
						stroke( dl, r, recolor( r, [ & ]( std::size_t, xdraw::color c ) { return shade( darken( c, 0.45f ), 0.0f, a_mul ); } ), base * 2.4f );
					stroke( dl, r, scaled( 1.0f ), base * 1.6f );
					if ( !glow_pass )
						stroke( dl, r, recolor( r, [ & ]( std::size_t, xdraw::color c ) { return shade( c, 0.6f, a_mul * 0.9f ); } ), std::max( 1.0f, base * 0.55f ) );
					break;
				case material::dashed:
				{
					const auto on_len = 11.0f * w, period = 18.0f * w;
					const auto& cols = scaled( 1.0f );
					stroke_where( dl, r, cols, base * 1.2f, [ & ]( std::size_t i ) { return flow_phase( r.s[ i ], time, 45.0f, period ) < on_len; } );
					break;
				}
				case material::dotted:
				{
					const auto spacing = 9.0f * w;
					const auto radius = base * 0.95f + 0.4f;
					for ( auto i = 1ull; i < r.size( ); ++i )
					{
						// ponto onde a fase da volta (cruzou um multiplo do espacamento)
						if ( flow_phase( r.s[ i ], time, 30.0f, spacing ) >= flow_phase( r.s[ i - 1 ], time, 30.0f, spacing ) )
							continue;
						dl.circle_filled( r.pts[ i * 2 ], r.pts[ i * 2 + 1 ], radius, shade( r.cols[ i ], 0.0f, a_mul ), 12 );
					}
					break;
				}
				case material::arrows:
				{
					if ( !glow_pass )
						stroke( dl, r, scaled( 0.3f ), std::max( 1.0f, base * 0.7f ) );
					const auto spacing = 22.0f * w;
					const auto size = 4.5f * w + 1.5f;
					for ( auto i = 1ull; i + 1 < r.size( ); ++i )
					{
						if ( flow_phase( r.s[ i ], time, 35.0f, spacing ) >= flow_phase( r.s[ i - 1 ], time, 35.0f, spacing ) )
							continue;
						auto dx = r.pts[ i * 2 + 2 ] - r.pts[ i * 2 - 2 ];
						auto dy = r.pts[ i * 2 + 3 ] - r.pts[ i * 2 - 1 ];
						const auto len = std::hypot( dx, dy );
						if ( len < 0.001f )
							continue;
						dx /= len;
						dy /= len;
						const auto tx = r.pts[ i * 2 ], ty = r.pts[ i * 2 + 1 ];
						const auto bx = tx - dx * size, by = ty - dy * size;
						const auto c = shade( r.cols[ i ], 0.0f, a_mul );
						dl.line( tx, ty, bx - dy * size * 0.7f, by + dx * size * 0.7f, c, base );
						dl.line( tx, ty, bx + dy * size * 0.7f, by - dx * size * 0.7f, c, base );
					}
					break;
				}
				case material::rainbow:
					stroke( dl, r, recolor( r, [ & ]( std::size_t i, xdraw::color c )
						{
							const auto hue = std::fmod( std::fmod( r.s[ i ] * 0.6f - time * 120.0f, 360.0f ) + 360.0f, 360.0f );
							return xui::hsv_to_rgb( hue, 0.75f, 1.0f, std::clamp( c.a * a_mul / 255.0f, 0.0f, 1.0f ) );
						} ), base * 1.2f );
					break;
				case material::pulse:
					stroke( dl, r, scaled( 0.3f ), base );
					stroke( dl, r, recolor( r, [ & ]( std::size_t i, xdraw::color c )
						{
							// frente do pulso em k = 1, cauda pra tras
							const auto k = std::pow( flow_phase( r.s[ i ], time, 260.0f, 220.0f ) / 220.0f, 5.0f );
							return shade( c, 0.6f * k, a_mul * k );
						} ), base * 1.4f );
					break;
				}
			};

		const auto glow_on = cfg.glow.value || kind == material::neon;
		if ( glow_on && alpha > 0.0f )
		{
			auto& glow = xdraw::get_glow( xdraw::layer::middle );
			const auto strength = cfg.glow.value ? std::clamp( cfg.glow_strength.value, 0.0f, 1.0f ) : 0.8f;
			for ( const auto& r : runs )
				paint( glow, r, strength, true );
		}

		for ( const auto& r : runs )
			paint( draw_list, r, 1.0f, false );

		// shimmer: faixa clara correndo da mao ate a queda, por cima de qualquer material
		if ( cfg.shimmer.value && ( !cfg.shimmer_local_only.value || ( is_local_thrower && !is_thrown ) ) )
		{
			const auto strength = std::clamp( cfg.shimmer_strength.value, 0.05f, 1.0f );
			constexpr auto period{ 340.0f }, half_band{ 26.0f };
			for ( const auto& r : runs )
			{
				const auto& cols = recolor( r, [ & ]( std::size_t i, xdraw::color c )
					{
						const auto d = std::fabs( flow_phase( r.s[ i ], time, 300.0f, period ) - period * 0.5f );
						const auto k = std::clamp( 1.0f - d / half_band, 0.0f, 1.0f );
						return shade( c, 0.9f * k, k * strength );
					} );
				stroke( draw_list, r, cols, base * 1.15f );
				stroke( xdraw::get_glow( xdraw::layer::middle ), r, cols, base * 2.0f );
			}
		}

		// pontos de quique (0 = herda a largura da linha)
		{
			const auto radius = cfg.points_thickness.value > 0.0f ? std::clamp( cfg.points_thickness.value, 0.5f, 8.0f ) : base * 1.35f + 0.5f;
			for ( const auto& b : traj.bounces )
			{
				const auto screen = systems::g_view.project( b );
				if ( !systems::g_view.projection_valid( screen ) )
					continue;
				draw_list.circle_filled( screen.x, screen.y, radius + 1.0f, { 0, 0, 0, static_cast< std::uint8_t >( 160.0f * alpha ) }, 16 );
				draw_list.circle_filled( screen.x, screen.y, radius, { color.value.r, color.value.g, color.value.b, static_cast< std::uint8_t >( color.value.a * alpha ) }, 16 );
			}
		}

		if(!is_thrown && cfg.preview_damage.value && m_weapon_hash=="weapon_hegrenade"_hash && traj.end_tick>=0)
		{
			int enemy_damage=0, self_damage=cfg.preview_self_damage.value?0:-1;
			for(const auto& damage:damages)
				if(damage.is_self && self_damage>=0) self_damage=std::max(self_damage,damage.damage);
				else if(!damage.is_self) enemy_damage=std::max(enemy_damage,damage.damage);
			features::esp::projectile::g_overlay.draw_he_preview(draw_list,traj.end_pos,self_damage,enemy_damage);
			return;
		}

		if ( traj.end_tick >= 0 )
		{
			const auto screen = systems::g_view.project( traj.end_pos );
			if ( systems::g_view.projection_valid( screen ) )
			{
				const auto det_a = static_cast< std::uint8_t >( static_cast< float >( color.value.a ) * alpha );
				const auto outline_a = static_cast< std::uint8_t >( 200.0f * alpha );

				if ( traj.extinguished )
				{
					// molotov que cai na smoke: apaga, sem fogo
					const xdraw::color c{ color.value.r, color.value.g, color.value.b, det_a };
					for ( const auto s : { 1.0f, -1.0f } )
					{
						draw_list.line( screen.x - 4.0f, screen.y - 4.0f * s, screen.x + 4.0f, screen.y + 4.0f * s, { 0, 0, 0, outline_a }, 3.0f );
						draw_list.line( screen.x - 4.0f, screen.y - 4.0f * s, screen.x + 4.0f, screen.y + 4.0f * s, c, 1.5f );
					}
					return;
				}
				draw_list.circle_filled( screen.x, screen.y, 3.5f, { 0, 0, 0, outline_a }, 16 );
				draw_list.circle_filled( screen.x, screen.y, 2.5f, { color.value.r, color.value.g, color.value.b, det_a }, 16 );
			}
		}
	}

} // namespace features::misc
