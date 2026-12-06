#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/random/random.hpp>
#include <core/systems/systems.hpp>
#include <core/rendering/rendering.hpp>
#include <core/settings.hpp>
#include <core/features/features.hpp>
#include <core/features/esp/indicator_layout.hpp>
#include <core/features/misc/flash_guard.hpp>
#include <protection/game_addresses.hpp>
#include <core/rendering/hud_fonts.hpp>

namespace features::misc {

	namespace {

		using clock = std::chrono::steady_clock;

		constexpr auto k_pi{ std::numbers::pi_v<float> };
		constexpr auto k_deg{ 180.0f / std::numbers::pi_v<float> };
		constexpr auto k_rad{ std::numbers::pi_v<float> / 180.0f };

		constexpr auto k_max_distance{ 3000.0f };      // alem disso a flash nao cega nada
		constexpr auto k_full_radius{ 2200.0f };       // queda da intensidade com a distancia
		constexpr auto k_probe_offset{ 50.0f };        // pontos extras do PercentageOfFlashForPlayer
		constexpr auto k_probe_weight{ 0.167f };
		constexpr auto k_user_busy_speed{ 90.0f };     // graus/s de mouse do jogador = "mexendo forte"
		constexpr auto k_user_frame_override{ 1.5f };  // graus num quadro so = tomou o controle
		constexpr auto k_reach_epsilon{ 0.15f };
		constexpr auto k_start_margin{ 0.07f };        // s de folga alem do tempo de virar
		constexpr auto k_pop_grace{ 0.05f };           // s alem do previsto antes de considerar estourada
		constexpr auto k_pitch_cost{ 3.0f };           // virar pra baixo/cima "custa" 3x o yaw: gente vira de lado

		// CCSGOInput: view angles do jogador (mesmos offsets do legit_input)
		constexpr std::uintptr_t k_va_pitch{ 1672 };
		constexpr std::uintptr_t k_va_yaw{ 1676 };

		[[nodiscard]] bool finite( const math::vector3& v )
		{
			return std::isfinite( v.x ) && std::isfinite( v.y ) && std::isfinite( v.z );
		}

		[[nodiscard]] float wrap( float deg )
		{
			return std::isfinite( deg ) ? std::remainder( deg, 360.0f ) : 0.0f;
		}

		[[nodiscard]] math::vector3 forward_of( float pitch, float yaw )
		{
			const auto p = pitch * k_rad, y = yaw * k_rad;
			return { std::cos( p ) * std::cos( y ), std::cos( p ) * std::sin( y ), -std::sin( p ) };
		}

		[[nodiscard]] math::vector3 cross( const math::vector3& a, const math::vector3& b )
		{
			return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
		}

		[[nodiscard]] float current_time( )
		{
			const auto globals = memory::safe_read<std::uintptr_t>( addresses::globals::global_vars ).value_or( 0 );
			return globals ? memory::safe_read<float>( globals + 0x30 ).value_or( -1.0f ) : -1.0f;
		}

		[[nodiscard]] bool entity_origin( std::uintptr_t entity, math::vector3& out )
		{
			const auto node = memory::safe_read<std::uintptr_t>( entity + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) ).value_or( 0 );
			if ( !node )
			{
				return false;
			}
			const auto p = memory::safe_read<math::vector3>( node + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) );
			if ( !p || !finite( *p ) )
			{
				return false;
			}
			out = *p;
			return true;
		}

		// Trace "limpo" de a ate b: jogador no meio nao conta (o servidor ignora
		// corpos no teste de visao da flash; o trace do projeto pega hitbox).
		[[nodiscard]] bool clear_line( const math::vector3& a, const math::vector3& b, std::uintptr_t skip )
		{
			auto tr = systems::g_tracing.trace( a, b, skip );
			if ( tr.fraction >= 0.99f )
			{
				return true;
			}
			if ( tr.hit_entity )
			{
				const auto health = memory::safe_read<int>( tr.hit_entity + SCHEMA( "C_BaseEntity", "m_iHealth"_hash ) ).value_or( 0 );
				if ( health > 0 && health <= 100 && finite( tr.end_pos ) )
				{
					const auto dir = ( b - a ).normalized( );
					tr = systems::g_tracing.trace( tr.end_pos + dir * 2.0f, b, tr.hit_entity );
					return tr.fraction >= 0.99f;
				}
			}
			return false;
		}

		// PercentageOfFlashForPlayer: visao direta = 1; senao, 1/6 por ponto a 50u
		// em volta da flash (cima/baixo/lados) que enxerga o olho.
		[[nodiscard]] float visibility( const math::vector3& flash, const math::vector3& eye, std::uintptr_t local_pawn )
		{
			if ( clear_line( flash, eye, local_pawn ) )
			{
				return 1.0f;
			}

			const auto los = ( eye - flash ).normalized( );
			auto right = cross( los, math::vector3{ 0.0f, 0.0f, 1.0f } );
			if ( right.length_sqr( ) < 1e-4f )
			{
				right = { 1.0f, 0.0f, 0.0f };
			}
			right = right.normalized( );
			const auto up = cross( right, los ).normalized( );

			auto sum{ 0.0f };
			for ( const auto& offset : { up, up * -1.0f, right, right * -1.0f } )
			{
				const auto tr = systems::g_tracing.trace( flash, flash + offset * k_probe_offset, local_pawn );
				if ( !finite( tr.end_pos ) )
				{
					continue;
				}
				const auto probe = tr.end_pos - offset * 1.0f;
				if ( clear_line( probe, eye, local_pawn ) )
				{
					sum += k_probe_weight;
				}
			}
			return std::clamp( sum, 0.0f, 1.0f );
		}

		// Copia de impacts::play_engine_path (privado la): "playvol <som> <vol>".
		void play_engine_sound( const char* sound_path, float volume )
		{
			struct
			{
				char padding[ 1080 ];
				int argc;
				const char** argv;
			} args{};

			char volume_str[ 16 ];
			std::snprintf( volume_str, sizeof( volume_str ), "%.2f", std::clamp( volume, 1.0f, 100.0f ) / 100.0f );

			const char* sound_args[ ]{ "playvol", sound_path, volume_str };
			args.argc = 3;
			args.argv = sound_args;

			const auto fn = PATTERN( patterns::play_sound );
			if ( fn )
			{
				memory::call<void>( fn, 0.0f, &args );
			}
		}

		[[nodiscard]] xdraw::color with_alpha( xdraw::color c, float a )
		{
			c.a = static_cast< std::uint8_t >( std::clamp( static_cast< float >( c.a ) * a, 0.0f, 255.0f ) );
			return c;
		}

	} // namespace

	// ------------------------------------------------------------------ puras

	float flash_guard::facing_factor( float dot )
	{
		// RadiusFlash em degraus (dot >= 0.6 cheio, >= 0.3, >= -0.2, resto) com
		// rampa entre eles: a cegueira cai rapido ao passar de ~100 graus.
		if ( !std::isfinite( dot ) ) return 1.0f;
		dot = std::clamp( dot, -1.0f, 1.0f );
		if ( dot >= 0.6f ) return 1.0f;
		if ( dot >= 0.3f ) return 0.7f + ( dot - 0.3f ) / 0.3f * 0.3f;
		if ( dot >= -0.2f ) return 0.4f + ( dot + 0.2f ) / 0.5f * 0.3f;
		if ( dot >= -0.3f ) return 0.25f + ( dot + 0.3f ) / 0.1f * 0.15f;
		return 0.12f + ( dot + 1.0f ) / 0.7f * 0.13f;
	}

	float flash_guard::distance_factor( float distance )
	{
		if ( !std::isfinite( distance ) || distance >= k_max_distance ) return 0.0f;
		const auto t = std::max( distance, 0.0f ) / k_full_radius;
		return std::clamp( 1.0f - t * t, 0.0f, 1.0f );
	}

	bool flash_guard::away_angles( const math::vector3& view, const math::vector3& dir, float away_deg, int side_hint, math::vector3& out, int& out_side )
	{
		if ( !finite( view ) || !finite( dir ) || dir.length_sqr( ) < 1e-6f )
		{
			return false;
		}

		const auto d = dir.normalized( );
		// angulos da flash na convencao do Source (pitch positivo = pra baixo)
		const auto flash_pitch = -std::asin( std::clamp( d.z, -1.0f, 1.0f ) ) * k_deg;
		const auto flash_yaw = std::atan2( d.y, d.x ) * k_deg;
		const auto sp_f = std::sin( flash_pitch * k_rad ), cp_f = std::cos( flash_pitch * k_rad );
		const auto k = std::cos( std::clamp( away_deg, 60.0f, 175.0f ) * k_rad );

		auto best_cost{ std::numeric_limits<float>::max( ) };
		auto found{ false };

		// pitch atual primeiro; se nem girando o yaw da (ou se mexer um pouco o
		// pitch sai bem mais barato), procura o pitch mais proximo que resolve
		for ( int i = 0; i <= 120; ++i )
		{
			const auto offset = ( i == 0 ) ? 0.0f : static_cast< float >( ( i + 1 ) / 2 ) * 1.5f * ( ( i & 1 ) ? 1.0f : -1.0f );
			const auto pitch = view.x + offset;
			if ( i != 0 && ( pitch < -70.0f || pitch > 70.0f ) ) // olhar pro chao/teto nao e virada humana
			{
				continue;
			}
			const auto sp = std::sin( pitch * k_rad ), cp = std::cos( pitch * k_rad );
			const auto denom = cp * cp_f;

			float yaw{};
			int side{};
			if ( std::abs( denom ) < 1e-4f )
			{
				if ( sp * sp_f > k ) continue;
				yaw = view.y;
			}
			else
			{
				const auto c = ( k - sp * sp_f ) / denom;
				if ( c < -1.0f ) continue;
				if ( c >= 1.0f )
				{
					yaw = view.y;
				}
				else
				{
					const auto half = std::acos( c ) * k_deg; // |yaw - flash_yaw| >= half
					const auto rel = wrap( view.y - flash_yaw );
					if ( std::abs( rel ) >= half )
					{
						yaw = view.y;
						side = rel >= 0.0f ? 1 : -1;
					}
					else
					{
						const auto pos = flash_yaw + half, neg = flash_yaw - half;
						const auto cost_pos = std::abs( wrap( pos - view.y ) ) + ( side_hint < 0 ? 40.0f : 0.0f );
						const auto cost_neg = std::abs( wrap( neg - view.y ) ) + ( side_hint > 0 ? 40.0f : 0.0f );
						side = cost_pos <= cost_neg ? 1 : -1;
						yaw = side > 0 ? pos : neg;
					}
				}
			}

			const auto cost = k_pitch_cost * std::abs( offset ) + std::abs( wrap( yaw - view.y ) );
			if ( cost < best_cost )
			{
				best_cost = cost;
				out = { pitch, wrap( yaw ), 0.0f };
				out_side = side;
				found = true;
			}
			// distancia de pitch ja passou do melhor custo: nada melhor adiante
			if ( found && k_pitch_cost * std::abs( offset ) > best_cost )
			{
				break;
			}
		}

		return found;
	}

	// ------------------------------------------------------------------ estado

	void flash_guard::reset( )
	{
		std::scoped_lock lock( this->m_mtx );
		this->m_threats.clear( );
		this->m_sounded.fill( 0 );
		this->m_phase = phase::idle;
		this->m_dodge_entity = 0;
		this->m_blocked_entity = 0;
		this->m_have_prev = false;
		this->m_user_speed = 0.0f;
		this->m_remainder_pitch = this->m_remainder_yaw = 0.0f;
	}

	void flash_guard::set_phase( phase p )
	{
		this->m_phase = p;
		if ( p == phase::idle )
		{
			this->m_dodge_entity = 0;
			this->m_remainder_pitch = this->m_remainder_yaw = 0.0f;
		}
	}

	bool flash_guard::dodge_allowed( ) const
	{
		const auto& cfg = settings::g_misc.m_flash_guard;
		if ( !cfg.dodge.value )
		{
			return false;
		}
		// quem ja e dono da mira: o auto grenade
		if ( g_grenade_helper.owns_input( ) || g_grenade_aim.owns_input( ) )
		{
			return false;
		}
		return true;
	}

	// ------------------------------------------------------------------ create_move

	void flash_guard::on_create_move( systems::input::usercmd* cmd )
	{
		const auto& cfg = settings::g_misc.m_flash_guard;
		const auto want = cfg.warning.value || cfg.dodge.value;
		const auto local = systems::g_local.get( );

		if ( !cmd || !want || !local.pawn || !local.controller || !local.is_alive || systems::g_local.is_in_cinematic( ) )
		{
			std::scoped_lock lock( this->m_mtx );
			this->m_threats.clear( );
			this->set_phase( phase::idle );
			return;
		}

		const auto now_game = current_time( );
		const auto now = clock::now( );

		math::vector3 origin{};
		if ( !entity_origin( local.pawn, origin ) )
		{
			return;
		}
		const auto view_offset = memory::safe_read<math::vector3>( local.pawn + SCHEMA( "C_BaseModelEntity", "m_vecViewOffset"_hash ) ).value_or( math::vector3{ 0.0f, 0.0f, 64.0f } );
		auto velocity = memory::safe_read<math::vector3>( local.pawn + SCHEMA( "C_BaseEntity", "m_vecAbsVelocity"_hash ) ).value_or( math::vector3{} );
		if ( !finite( velocity ) || velocity.length_sqr( ) > 4000.0f * 4000.0f )
		{
			velocity = {};
		}
		const auto eye = origin + ( finite( view_offset ) ? view_offset : math::vector3{ 0.0f, 0.0f, 64.0f } );
		const auto view = systems::g_input.get_view_angles( );
		const auto fwd = forward_of( view.x, view.y );

		const auto local_handle = memory::safe_read<std::uint32_t>( local.controller + SCHEMA( "CBasePlayerController", "m_hPawn"_hash ) ).value_or( 0 );
		const auto spawn_off = SCHEMA( "C_BaseCSGrenadeProjectile", "m_flSpawnTime"_hash );
		const auto detonate_off = SCHEMA( "C_BaseGrenade", "m_flDetonateTime"_hash );
		const auto explode_off = SCHEMA( "C_BaseCSGrenadeProjectile", "m_nExplodeEffectTickBegin"_hash );

		std::vector<threat> threats{};
		for ( const auto& gren : g_projectile_trajectory.in_flight( ) )
		{
			if ( gren.weapon_hash != "weapon_flashbang"_hash || gren.detonated || !gren.traj.valid || !gren.entity )
			{
				continue;
			}
			// m_nExplodeEffectTickBegin chegou: ja estourou (o in_flight so ve no proximo tick)
			if ( explode_off > 0 && memory::safe_read<std::int32_t>( gren.entity + explode_off ).value_or( 0 ) > 0 )
			{
				continue;
			}

			const auto own = gren.thrower_handle == local_handle;
			if ( cfg.ignore_team.value && !own && !gren.is_enemy )
			{
				continue;
			}

			// Instante: m_flSpawnTime (engine) + duracao do pavio. A duracao vem do
			// simulador (inclui a granularidade do think, ~1.5 s + 8 ticks); se o
			// cliente tiver o m_flDetonateTime valido, ele manda no pavio.
			auto time_left{ -1.0f };
			const auto spawn = spawn_off > 0 ? memory::safe_read<float>( gren.entity + spawn_off ).value_or( 0.0f ) : 0.0f;
			const auto spawn_ok = std::isfinite( spawn ) && spawn > 0.0f && std::isfinite( now_game ) && now_game - spawn > -0.5f && now_game - spawn < 6.0f;
			const auto think_slack = std::clamp( gren.traj.duration - 1.5f, 0.0f, 0.25f );
			if ( spawn_ok )
			{
				const auto detonate = detonate_off > 0 ? memory::safe_read<float>( gren.entity + detonate_off ).value_or( 0.0f ) : 0.0f;
				if ( std::isfinite( detonate ) && detonate > spawn + 0.5f && detonate < spawn + 4.0f )
				{
					time_left = detonate + think_slack - now_game;
				}
				else
				{
					time_left = spawn + gren.traj.duration - now_game;
				}
			}
			else
			{
				time_left = gren.traj.duration - std::chrono::duration<float>( now - gren.throw_time ).count( );
			}
			if ( !std::isfinite( time_left ) || time_left < -0.3f )
			{
				continue;
			}

			// ponto: fim da trajetoria simulada; perto do estouro, se a granada real
			// estiver longe do previsto (quicou em alguem), confia nela
			auto position = gren.traj.end_pos;
			math::vector3 actual{};
			if ( entity_origin( gren.entity, actual ) && time_left < 0.3f && actual.distance( position ) > 200.0f )
			{
				position = actual;
			}
			if ( !finite( position ) )
			{
				continue;
			}

			const auto eye_then = eye + velocity * std::clamp( time_left, 0.0f, 0.5f );
			const auto to_flash = position - eye_then;
			const auto distance = to_flash.length( );
			if ( distance > k_max_distance || distance < 1.0f )
			{
				continue;
			}

			threat t{};
			t.entity = gren.entity;
			t.position = position;
			t.direction = to_flash * ( 1.0f / distance );
			t.time_left = time_left;
			t.own = own;
			t.facing = fwd.dot( t.direction );
			const auto exposure = distance_factor( distance );
			t.exposure = exposure > 0.0f ? exposure * visibility( position, eye_then, local.pawn ) : 0.0f;
			t.risk = t.exposure * facing_factor( t.facing );
			threats.push_back( t );
		}

		std::ranges::sort( threats, [ ]( const threat& a, const threat& b ) { return a.risk > b.risk; } );

		const auto attacking = ( cmd->buttons.value & cstypes::command_buttons::in_attack ) != 0;

		// sensibilidade pra quantizar a virada em "contagens" de mouse (igual legit)
		{
			const auto sensitivity = CONVAR( "sensitivity" )->get<float>( );
			const auto fov_adjust = memory::safe_read<float>( local.pawn + SCHEMA( "C_BasePlayerPawn", "m_flFOVSensitivityAdjust"_hash ) ).value_or( 1.0f );
			const auto dpc = sensitivity * 0.022f * fov_adjust;
			std::scoped_lock lock( this->m_mtx );
			this->m_deg_per_count = std::isfinite( dpc ) && dpc > 1e-5f && dpc < 5.0f ? dpc : 0.0f;
		}

		std::scoped_lock lock( this->m_mtx );
		this->m_threats = threats;
		this->m_stamp = now;
		this->m_attacking = attacking;

		// som curto: uma vez por flash quando passa do limiar do aviso
		if ( cfg.warning.value && cfg.warning_sound.value )
		{
			const auto limit = std::clamp( cfg.warning_min_risk.value, 0.0f, 100.0f ) / 100.0f;
			for ( const auto& t : threats )
			{
				if ( t.risk < limit || t.time_left < 0.0f ) continue;
				if ( std::ranges::find( this->m_sounded, t.entity ) != this->m_sounded.end( ) ) continue;
				std::ranges::rotate( this->m_sounded, this->m_sounded.end( ) - 1 );
				this->m_sounded[ 0 ] = t.entity;
				play_engine_sound( "sounds/weapons/c4/key_press7", cfg.sound_volume.value );
			}
		}

		// ------------------------------------------------ dodge
		const auto allowed = this->dodge_allowed( );
		if ( !allowed )
		{
			this->set_phase( phase::idle );
			return;
		}

		const auto speed = std::clamp( cfg.dodge_speed.value, 60.0f, 2000.0f );
		const auto min_risk = std::clamp( cfg.dodge_min_risk.value, 0.0f, 100.0f ) / 100.0f;
		const auto find = [ & ]( std::uintptr_t entity ) -> const threat*
			{
				for ( const auto& t : threats )
				{
					if ( t.entity == entity ) return &t;
				}
				return nullptr;
			};

		// a flash em que o jogador assumiu o mouse ja estourou: libera o endereco
		if ( this->m_blocked_entity && !find( this->m_blocked_entity ) )
		{
			this->m_blocked_entity = 0;
		}

		const auto try_start = [ & ]( bool keep_origin ) -> bool
			{
				if ( attacking || this->m_user_speed > k_user_busy_speed )
				{
					return false;
				}
				for ( const auto& t : threats )
				{
					if ( t.risk < min_risk || t.time_left <= 0.02f || t.entity == this->m_blocked_entity ) continue;
					const auto jitter = keep_origin ? this->m_angle_jitter : random::floating( 0.0f, 5.0f );
					math::vector3 target{};
					int side{};
					if ( !away_angles( view, t.direction, cfg.dodge_angle.value + jitter, 0, target, side ) )
					{
						continue;
					}
					const auto needed = std::hypot( target.x - view.x, wrap( target.y - view.y ) );
					if ( needed < 0.5f ) continue;
					// tempo de virar com o perfil (media ~0.69 do pico) + folga + reacao
					const auto lead = needed / ( speed * 0.69f ) + k_start_margin + this->m_start_jitter;
					if ( t.time_left > lead ) continue;

					if ( !keep_origin )
					{
						this->m_origin_view = view;
						this->m_angle_jitter = jitter;
					}
					this->m_dodge_entity = t.entity;
					this->m_target = target;
					this->m_side = side;
					this->m_total = needed;
					this->m_curve_side = random::floating( 0.0f, 1.0f ) < 0.5f ? -1.0f : 1.0f;
					this->m_start_jitter = random::floating( 0.0f, 0.06f );
					this->m_remainder_pitch = this->m_remainder_yaw = 0.0f;
					this->m_phase = phase::turning;
					return true;
				}
				return false;
			};

		switch ( this->m_phase )
		{
		case phase::idle:
			try_start( false );
			break;

		case phase::turning:
		case phase::holding:
		{
			const auto t = find( this->m_dodge_entity );
			if ( t && t->time_left > -k_pop_grace )
			{
				// flash e olho andam: refaz o alvo mantendo o lado da virada
				math::vector3 target{};
				int side{};
				if ( away_angles( view, t->direction, cfg.dodge_angle.value + this->m_angle_jitter, this->m_side, target, side ) )
				{
					const auto moved = std::hypot( target.x - this->m_target.x, wrap( target.y - this->m_target.y ) );
					this->m_target = target;
					if ( side != 0 ) this->m_side = side;
					// ja segurando e o alvo saiu do lugar: volta a girar
					if ( this->m_phase == phase::holding && moved > 1.0f )
					{
						this->m_total = std::max( this->m_total, std::hypot( target.x - view.x, wrap( target.y - view.y ) ) );
						this->m_phase = phase::turning;
					}
				}
				break;
			}
			// estourou (ou sumiu): segura um instante e volta, se pedido
			if ( cfg.return_to_aim.value )
			{
				this->m_phase = phase::waiting_return;
				this->m_return_at = now + std::chrono::milliseconds( static_cast< int >( random::floating( 120.0f, 260.0f ) ) );
			}
			else
			{
				this->set_phase( phase::idle );
			}
			break;
		}

		case phase::waiting_return:
		case phase::returning:
			// outra flash no meio da volta: desvia de novo sem perder a mira original
			if ( try_start( true ) )
			{
				break;
			}
			if ( this->m_phase == phase::waiting_return && now >= this->m_return_at )
			{
				this->m_target = this->m_origin_view;
				this->m_total = std::hypot( this->m_origin_view.x - view.x, wrap( this->m_origin_view.y - view.y ) );
				this->m_curve_side = -this->m_curve_side;
				this->m_remainder_pitch = this->m_remainder_yaw = 0.0f;
				this->m_phase = phase::returning;
			}
			break;
		}
	}

	// ------------------------------------------------------------------ input (por quadro)

	void flash_guard::on_process_input( std::uintptr_t csgo_input, int slot )
	{
		if ( slot != 0 || !csgo_input )
		{
			return;
		}

		const auto pitch = memory::safe_read<float>( csgo_input + k_va_pitch );
		const auto yaw = memory::safe_read<float>( csgo_input + k_va_yaw );
		if ( !pitch || !yaw || !std::isfinite( *pitch ) || !std::isfinite( *yaw ) )
		{
			return;
		}

		std::scoped_lock lock( this->m_mtx );
		const auto now = clock::now( );
		const auto dt = this->m_have_prev ? std::clamp( std::chrono::duration<float>( now - this->m_last_input ).count( ), 0.0f, 0.1f ) : 0.0f;

		// Mouse do jogador desde o quadro anterior = mudanca da mira menos o que foi
		// injetado (nosso + legit) e aplicado naquele quadro.
		auto user_frame{ 0.0f };
		if ( this->m_have_prev && dt > 0.0f )
		{
			const auto dp = *pitch - ( this->m_prev_pitch + this->m_prev_inject_pitch );
			const auto dy = wrap( *yaw - ( this->m_prev_yaw + this->m_prev_inject_yaw ) );
			// pitch batendo no clamp de +-89 nao e mouse
			const auto clamped = std::abs( *pitch ) >= 88.9f;
			user_frame = clamped ? std::abs( dy ) : std::hypot( dp, dy );
			const auto rate = user_frame / dt;
			const auto k = std::clamp( dt / 0.06f, 0.0f, 1.0f );
			this->m_user_speed += ( rate - this->m_user_speed ) * k;
		}

		const auto& cfg = settings::g_misc.m_flash_guard;
		const auto steering = this->m_phase == phase::turning || this->m_phase == phase::returning;
		const auto owns_view = steering || this->m_phase == phase::holding;

		// jogador pegou o mouse: a mira e dele (cancela virada, espera e volta)
		if ( owns_view || this->m_phase == phase::waiting_return )
		{
			if ( user_frame > k_user_frame_override || this->m_user_speed > k_user_busy_speed )
			{
				if ( owns_view )
				{
					this->m_blocked_entity = this->m_dodge_entity;
				}
				this->set_phase( phase::idle );
			}
		}

		if ( ( this->m_phase == phase::turning || this->m_phase == phase::returning ) && !this->m_attacking && dt > 0.0f && this->dodge_allowed( ) )
		{
			// onde a mira vai estar depois do delta do legit que ja esta na fila
			const auto cur_pitch = *pitch + systems::g_legit_input.pending_pitch( );
			const auto cur_yaw = *yaw + systems::g_legit_input.pending_yaw( );
			const auto dx = this->m_target.x - cur_pitch;
			const auto dy = wrap( this->m_target.y - cur_yaw );
			const auto dist = std::hypot( dx, dy );

			if ( dist < k_reach_epsilon )
			{
				if ( this->m_phase == phase::turning )
				{
					this->m_phase = phase::holding;
				}
				else
				{
					this->set_phase( phase::idle );
				}
			}
			else
			{
				if ( now >= this->m_jitter_at )
				{
					this->m_speed_jitter = random::normal_clamped( 1.0f, 0.07f, 0.82f, 1.18f );
					this->m_jitter_at = now + std::chrono::milliseconds( static_cast< int >( random::floating( 60.0f, 110.0f ) ) );
				}

				// perfil sino: arranca devagar, pico no meio, assenta no fim
				const auto total = std::max( this->m_total, dist );
				const auto progress = std::clamp( 1.0f - dist / total, 0.0f, 1.0f );
				const auto profile = 0.35f + 0.65f * std::sin( k_pi * progress );
				const auto speed = std::clamp( cfg.dodge_speed.value, 60.0f, 2000.0f ) * profile * this->m_speed_jitter;
				const auto step = std::min( dist, speed * dt );

				auto move_x = dx / dist * step;
				auto move_y = dy / dist * step;

				// curva lateral que some ao chegar (mesma ideia do aim_curve do legit)
				const auto curve_pct = static_cast< float >( std::clamp( cfg.dodge_curve.value, 0, 100 ) );
				if ( curve_pct > 0.0f )
				{
					const auto curve = curve_pct / 100.0f * 0.5f * ( 1.0f - progress ) * this->m_curve_side;
					const auto px = -move_y * curve;
					const auto py = move_x * curve;
					move_x += px;
					move_y += py;
				}

				// quantiza em contagens do mouse (resto acumula), como o legit
				auto want_x = move_x + this->m_remainder_pitch;
				auto want_y = move_y + this->m_remainder_yaw;
				if ( this->m_deg_per_count > 0.0f )
				{
					const auto cx = std::round( want_x / this->m_deg_per_count );
					const auto cy = std::round( want_y / this->m_deg_per_count );
					this->m_remainder_pitch = want_x - cx * this->m_deg_per_count;
					this->m_remainder_yaw = want_y - cy * this->m_deg_per_count;
					want_x = cx * this->m_deg_per_count;
					want_y = cy * this->m_deg_per_count;
				}
				else
				{
					this->m_remainder_pitch = this->m_remainder_yaw = 0.0f;
				}

				if ( std::isfinite( want_x ) && std::isfinite( want_y ) && ( want_x != 0.0f || want_y != 0.0f ) )
				{
					systems::g_legit_input.add_mouse_delta( want_x, want_y );
				}
			}
		}

		this->m_prev_pitch = *pitch;
		this->m_prev_yaw = *yaw;
		this->m_prev_inject_pitch = systems::g_legit_input.pending_pitch( );
		this->m_prev_inject_yaw = systems::g_legit_input.pending_yaw( );
		this->m_last_input = now;
		this->m_have_prev = true;
	}

	// ------------------------------------------------------------------ render

	void flash_guard::on_render( xdraw::draw_list& draw_list )
	{
		auto& cfg = settings::g_misc.m_flash_guard; // hud_drag grava pos_x/pos_y
		if ( !cfg.warning.value )
		{
			this->m_alpha = 0.0f;
			return;
		}

		const auto now = clock::now( );
		threat top{};
		auto have{ false };
		auto dodging{ false };
		{
			std::scoped_lock lock( this->m_mtx );
			const auto since = std::chrono::duration<float>( now - this->m_stamp ).count( );
			const auto limit = std::clamp( cfg.warning_min_risk.value, 0.0f, 100.0f ) / 100.0f;
			dodging = this->m_phase == phase::turning || this->m_phase == phase::holding;
			for ( const auto& t : this->m_threats )
			{
				const auto counts = t.risk >= limit || ( dodging && t.entity == this->m_dodge_entity );
				if ( !counts || t.time_left - since < -0.05f || since > 0.5f ) continue;
				if ( !have || t.time_left < top.time_left )
				{
					top = t;
					top.time_left -= since;
					have = true;
				}
			}
			dodging = dodging && have && top.entity == this->m_dodge_entity;
		}

		const auto menu_open = rendering::g_menu.is_open( );
		const auto dt = std::clamp( xdraw::delta_time( ), 0.0f, 0.1f );
		if ( have )
		{
			this->m_shown = top;
			this->m_shown_dodging = dodging;
			this->m_alpha = std::min( 1.0f, this->m_alpha + dt * 10.0f );
		}
		else
		{
			this->m_alpha = std::max( 0.0f, this->m_alpha - dt * 6.0f );
		}

		// menu aberto sem flash: amostra pra posicionar (arrastavel)
		const auto sample = !have && this->m_alpha <= 0.0f && menu_open;
		if ( this->m_alpha <= 0.0f && !sample )
		{
			return;
		}

		const auto alpha = sample ? 1.0f : this->m_alpha;
		auto shown = this->m_shown;
		auto shown_dodging = this->m_shown_dodging;
		auto arrow_angle{ 0.0f };
		auto has_arrow{ false };
		if ( sample )
		{
			shown.time_left = 1.2f;
			shown_dodging = false;
			arrow_angle = -k_pi * 0.5f - 0.6f;
			has_arrow = true;
		}
		else if ( systems::g_frame_data.valid( ) )
		{
			const auto delta = shown.position - systems::g_frame_data.origin( );
			if ( const auto b = features::esp::indicator_layout::bearing( delta.x, delta.y, systems::g_input.get_view_angles( ).y ) )
			{
				arrow_angle = *b;
				has_arrow = true;
			}
		}

		const auto size_idx = std::clamp( cfg.warning_size.value, 0, 2 );
		const auto font = rendering::g_hud_fonts.medium[ static_cast< rendering::fonts::size >( size_idx ) ];
		xdraw::push_font( font );

		const auto& st = xui::ctx( ).style;
		const auto hot = with_alpha( cfg.warning_color.value, alpha );
		const auto dim = with_alpha( st.text_dim, alpha );

		char secs[ 16 ]{};
		std::snprintf( secs, sizeof( secs ), "%.1fs", std::max( 0.0f, shown.time_left ) );

		struct span { const char* text; bool lit; };
		std::array<span, 4> spans{};
		if ( shown_dodging )
		{
			spans = { span{ "flash in ", false }, span{ secs, true }, span{ ", ", false }, span{ "turning", true } };
		}
		else
		{
			spans = { span{ "flash in ", false }, span{ secs, true }, span{ ", look ", false }, span{ "away", true } };
		}

		auto text_w{ 0.0f };
		auto text_h{ 0.0f };
		for ( const auto& sp : spans )
		{
			const auto [w, h] = xdraw::measure_text( sp.text );
			text_w += w;
			text_h = std::max( text_h, h );
		}

		const auto scale = size_idx == 0 ? 1.0f : size_idx == 1 ? 1.2f : 1.45f;
		const auto h = std::floor( std::max( 24.0f * scale, text_h + 10.0f ) );
		const auto pad_x = std::floor( 8.0f * scale );
		const auto cap_w = std::floor( 12.0f * scale ), cap_h = std::floor( 7.0f * scale ), cap_gap = std::floor( 5.0f * scale );
		const auto arrow_box = has_arrow ? std::floor( h * 0.62f ) : 0.0f;
		const auto arrow_gap = has_arrow ? std::floor( 6.0f * scale ) : 0.0f;
		const auto w = std::floor( pad_x + cap_w + cap_gap + text_w + arrow_gap + arrow_box + pad_x );

		const auto [screen_w, screen_h] = xdraw::viewport_size( );
		auto x{ 0.0f };
		auto y{ 0.0f };
		const auto grabbable = rendering::hud_drag( xui::fnv1a( "hud_flash_warning" ), w, h,
			std::floor( static_cast< float >( screen_w ) * 0.5f - w * 0.5f ), std::floor( static_cast< float >( screen_h ) * 0.5f + 96.0f ),
			cfg.pos_x.value, cfg.pos_y.value, x, y );
		x = std::floor( x );
		y = std::floor( y );

		if ( grabbable )
		{
			draw_list.rect( x - 4.0f, y - 4.0f, w + 8.0f, h + 8.0f, st.accent, xdraw::corner_radius{ 10.0f } );
		}

		// vidro do tema (raio 8) + campo de pilulas, igual os outros widgets
		draw_list.rect_filled_blurred( x, y, w, h, xdraw::corner_radius{ 8.0f }, xdraw::color{ 255, 255, 255, static_cast< std::uint8_t >( 255.0f * alpha ) } );
		{
			auto tint = st.window_bg;
			tint.a = static_cast< std::uint8_t >( static_cast< float >( tint.a ) * 0.7f * alpha );
			draw_list.rect_filled( x, y, w, h, tint, xdraw::corner_radius{ 8.0f } );
		}
		rendering::amphs_box_bg( draw_list, xui::fnv1a( "hud_flash_warning_bg" ), x, y, w, h, 0.8f * alpha );
		rendering::draw_capsule_icon( draw_list, std::floor( x + pad_x ), std::floor( y + ( h - cap_h ) * 0.5f ), cap_w, cap_h, with_alpha( st.accent, alpha ) );

		auto tx = x + pad_x + cap_w + cap_gap;
		const auto ty = std::floor( y + ( h - text_h ) * 0.5f + 0.5f );
		for ( const auto& sp : spans )
		{
			draw_list.text( tx, ty, sp.text, sp.lit ? hot : dim );
			tx += xdraw::measure_text( sp.text ).first;
		}

		// seta de onde vem a flash (vire pro lado oposto)
		if ( has_arrow )
		{
			const auto acx = std::floor( tx + arrow_gap + arrow_box * 0.5f ) + 0.5f;
			const auto acy = std::floor( y + h * 0.5f ) + 0.5f;
			const auto r = arrow_box * 0.5f;
			const auto c = std::cos( arrow_angle ), s = std::sin( arrow_angle );
			const auto pt = [ & ]( float fx, float fy ) { return std::pair{ acx + c * fx - s * fy, acy + s * fx + c * fy }; };
			const auto [tipx, tipy] = pt( r, 0.0f );
			const auto [lx, ly] = pt( -r * 0.7f, -r * 0.75f );
			const auto [mx, my] = pt( -r * 0.25f, 0.0f );
			const auto [rx, ry] = pt( -r * 0.7f, r * 0.75f );
			const std::array<float, 6> left{ tipx, tipy, lx, ly, mx, my };
			const std::array<float, 6> right{ tipx, tipy, mx, my, rx, ry };
			draw_list.convex_filled( left, hot );
			draw_list.convex_filled( right, hot );
		}

		xdraw::pop_font( );
		rendering::hud_occupy( xui::fnv1a( "hud_flash_warning" ), x, y, w, h );
	}

} // namespace features::misc
