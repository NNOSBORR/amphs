#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/logging/logging.hpp>
#include <core/systems/systems.hpp>
#include <core/rendering/rendering.hpp>
#include <core/settings.hpp>
#include <core/features/features.hpp>
#include <protection/game_addresses.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <cmath>
#include <numbers>
#include <utility>
#include <core/rendering/hud_fonts.hpp>

// Grenade aim — ver grenade_aim.hpp.
//
// Solver: a fisica e a do projectile trajectory (simulate( ) do proprio
// projectile_trajectory, com colisao/quique/fuse), chamada com o angulo
// candidato. Busca em tres fases, sempre com orcamento de tempo por tick
// (steady_clock): varredura grossa de pitch (sementes balisticas + grade) ->
// compass search em pitch/yaw com passo caindo pela metade -> rastreio (passo
// pequeno a cada tick, pra acompanhar o alvo andando). HE minimiza -dano
// estimado (mesma formula do "HE damage before throw", na posicao PREVISTA do
// alvo e com linha de visao do ponto de explosao); molotov/smoke minimizam a
// distancia do ponto de parada ao pe do alvo; flash, a distancia a cabeca.

namespace features::misc {

	namespace {

		// mesma mascara do projectile.trajectory.cpp (grenade_collision_mask_v)
		constexpr std::uint32_t k_grenade_mask = static_cast< std::uint32_t >( 0x2000c3001u | 0x001c3003u );

		constexpr float k_rad = std::numbers::pi_v<float> / 180.0f;
		constexpr float k_deg = 180.0f / std::numbers::pi_v<float>;

		// m_fThrowTime = soltura + 0.1 s: a granada sai (e o fuse comeca) ai.
		constexpr float k_throw_delay = 0.1f;

		// previsao: o blockbot preve bem ate 0.5 s; dali pra frente o resto da
		// velocidade conta pela metade (ninguem anda 1.5 s reto sem reagir).
		constexpr float k_prediction_horizon = 0.5f;
		constexpr float k_far_scale = 0.5f;

		// HE (compute_damage_at_endpoint)
		constexpr float k_he_base = 99.0f;
		constexpr float k_he_radius = 350.0f;
		constexpr float k_he_sigma = 116.6f;
		constexpr int k_he_min_damage = 25;

		// orcamento por tick
		constexpr auto k_budget_aim = std::chrono::microseconds( 2000 );
		constexpr auto k_budget_release = std::chrono::microseconds( 3000 );
		constexpr int k_max_sims_aim = 40;
		constexpr int k_max_sims_release = 60;

		constexpr float k_min_step = 0.05f;
		constexpr int k_resweep_ticks = 48;
		constexpr float k_bad_cost = 1.0e9f;

		[[nodiscard]] float normalize_yaw( float yaw )
		{
			return std::isfinite( yaw ) ? std::remainder( yaw, 360.0f ) : 0.0f;
		}

		// angulo do comando -> pitch de saida (setup_throw: p -= (90-|p|)*10/90)
		[[nodiscard]] float launch_from_view( float p )
		{
			p = std::clamp( p, -89.0f, 89.0f );
			return p - ( 90.0f - std::abs( p ) ) * 10.0f / 90.0f;
		}

		// inverso exato (contínuo em p = 0 -> L = -10)
		[[nodiscard]] float view_from_launch( float l )
		{
			const auto p = l >= -10.0f ? ( 9.0f * l + 90.0f ) / 10.0f : ( 9.0f * l + 90.0f ) / 8.0f;
			return std::clamp( p, -89.0f, 89.0f );
		}

		[[nodiscard]] math::vector3 forward_from( float pitch, float yaw )
		{
			const auto p = pitch * k_rad;
			const auto y = yaw * k_rad;
			return { std::cos( p ) * std::cos( y ), std::cos( p ) * std::sin( y ), -std::sin( p ) };
		}

		[[nodiscard]] bool finite3( const math::vector3& v )
		{
			return std::isfinite( v.x ) && std::isfinite( v.y ) && std::isfinite( v.z );
		}

		// carga como o setup_throw (perto de 0.5 = meio exato)
		[[nodiscard]] float quantize_strength( float s )
		{
			s = std::isfinite( s ) ? std::clamp( s, 0.0f, 1.0f ) : 1.0f;
			return std::abs( s - 0.5f ) <= 0.1f ? 0.5f : s;
		}

	} // namespace

	// ======================================================================== state

	void grenade_aim::reset( )
	{
		this->m_stage = stage::idle;
		this->m_has_target = false;
		this->m_target = {};
		this->m_history.reset( );
		this->m_weapon_vdata = 0;
		this->m_weapon_hash = 0;
		this->m_kind = nade_kind::none;
		this->m_phase = search_phase::sweep;
		this->m_sweep.clear( );
		this->m_sweep_index = 0;
		this->m_best = {};
		this->m_prev_attack = false;
		this->m_refined_exact = false;
		this->m_release_ticks = 0;
		this->m_locked_weapon = 0;
		this->m_owns_input.store( false );
		this->publish( false );
	}

	void grenade_aim::publish( bool active )
	{
		std::scoped_lock lock( this->m_view_mutex );
		auto& v = this->m_view;
		v.active = active;
		v.has_target = active && this->m_has_target;
		v.good = v.has_target && this->m_best.valid && this->m_best.good;
		v.locked = this->m_stage == stage::released;
		v.damage = this->m_best.damage;
		v.lethal = this->m_kind == nade_kind::he && this->m_target.health > 0 && this->m_best.damage >= this->m_target.health;
		v.kind = this->m_kind;
		v.weapon_hash = this->m_weapon_hash;
		v.target_pos = this->m_best.valid ? this->m_best.aim_point : this->m_target.origin;
		if ( v.has_target && this->m_best.valid )
		{
			v.traj = this->m_best.traj;
		}
		else
		{
			v.traj.valid = false;
			v.traj.points.clear( );
			v.traj.bounces.clear( );
		}
		std::memcpy( v.name, this->m_target.name, sizeof( v.name ) );
		v.name[ sizeof( v.name ) - 1 ] = '\0';
	}

	// ======================================================================== target

	bool grenade_aim::pick_target( const systems::local::snapshot& local, const math::vector3& eye, float view_pitch, float view_yaw, target_info& out )
	{
		const auto& cfg = settings::g_misc.m_grenade_aim;
		const auto max_fov = std::clamp( cfg.fov.value, 1.0f, 180.0f );
		const auto max_dist = std::clamp( cfg.max_distance.value, 100.0f, 5000.0f );
		const auto fwd = forward_from( view_pitch, view_yaw );

		auto best_score = std::numeric_limits<float>::max( );
		auto found{ false };
		auto checked{ 0 };

		for ( const auto& player : systems::g_entities.get_by_type( systems::entities::type::player ) )
		{
			if ( ++checked > 64 )
			{
				break;
			}

			const auto controller = player.ptr;
			if ( !controller || controller == local.controller )
			{
				continue;
			}
			if ( !memory::safe_read<bool>( controller + SCHEMA( "CCSPlayerController", "m_bPawnIsAlive"_hash ) ).value_or( false ) )
			{
				continue;
			}

			const auto handle = memory::safe_read<std::uint32_t>( controller + SCHEMA( "CBasePlayerController", "m_hPawn"_hash ) ).value_or( 0u );
			if ( !handle || handle == 0xffffffffu )
			{
				continue;
			}
			const auto pawn = systems::g_entities.lookup( handle );
			if ( !pawn || pawn == local.pawn )
			{
				continue;
			}

			const auto health = memory::safe_read<int>( pawn + SCHEMA( "C_BaseEntity", "m_iHealth"_hash ) ).value_or( 0 );
			if ( health <= 0 )
			{
				continue;
			}
			const auto team = memory::safe_read<int>( pawn + SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) ).value_or( 0 );
			if ( ( team != 2 && team != 3 ) || !local.is_this_other_team( team ) )
			{
				continue;
			}

			const auto node = memory::safe_read<std::uintptr_t>( pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) ).value_or( 0 );
			if ( !node )
			{
				continue;
			}
			// mesmo teste de dormencia do compute_damage_at_endpoint (posicao velha
			// de jogador dormente = granada no lugar errado)
			if ( memory::safe_read<bool>( node + SCHEMA( "CGameSceneNode", "m_bDormant"_hash ) ).value_or( true ) )
			{
				continue;
			}

			const auto origin = memory::safe_read<math::vector3>( node + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) );
			const auto velocity = memory::safe_read<math::vector3>( pawn + SCHEMA( "C_BaseEntity", "m_vecVelocity"_hash ) );
			const auto flags = memory::safe_read<std::uint32_t>( pawn + SCHEMA( "C_BaseEntity", "m_fFlags"_hash ) );
			if ( !origin || !velocity || !flags || !finite3( *origin ) || !finite3( *velocity ) )
			{
				continue;
			}

			const auto center = *origin + math::vector3{ 0.0f, 0.0f, 36.0f };
			const auto delta = center - eye;
			const auto dist = delta.length( );
			if ( !std::isfinite( dist ) || dist < 32.0f || dist > max_dist )
			{
				continue;
			}

			const auto cos_angle = std::clamp( fwd.dot( delta * ( 1.0f / dist ) ), -1.0f, 1.0f );
			const auto angle = std::acos( cos_angle ) * k_deg;
			const auto sticky = this->m_has_target && handle == this->m_target.handle;
			if ( angle > ( sticky ? max_fov * 1.25f : max_fov ) )
			{
				continue;
			}

			// alvo atual ganha 2 graus: nao fica pulando entre dois quase empatados
			const auto score = angle - ( sticky ? 2.0f : 0.0f );
			if ( score >= best_score )
			{
				continue;
			}

			best_score = score;
			found = true;
			out = {};
			out.controller = controller;
			out.pawn = pawn;
			out.handle = handle;
			out.origin = *origin;
			out.velocity = *velocity;
			out.flags = *flags;
			out.simulation_time = memory::safe_read<float>( pawn + SCHEMA( "C_BaseEntity", "m_flSimulationTime"_hash ) ).value_or( 0.0f );
			out.health = health;
			out.armor = memory::safe_read<int>( pawn + SCHEMA( "C_CSPlayerPawn", "m_ArmorValue"_hash ) ).value_or( 0 );
		}

		if ( found )
		{
			char buffer[ 64 ]{};
			if ( memory::safe_string( reinterpret_cast< const char* >( out.controller + SCHEMA( "CBasePlayerController", "m_iszPlayerName"_hash ) ), buffer, sizeof( buffer ) ) && buffer[ 0 ] )
			{
				std::memcpy( out.name, buffer, sizeof( out.name ) );
				out.name[ sizeof( out.name ) - 1 ] = '\0';
			}
			else
			{
				std::snprintf( out.name, sizeof( out.name ), "enemy" );
			}
		}
		return found;
	}

	math::vector3 grenade_aim::predict_target( float seconds ) const
	{
		if ( !std::isfinite( seconds ) || seconds < 0.0f )
		{
			seconds = 0.0f;
		}

		const auto near_lead = std::min( seconds, k_prediction_horizon );
		auto pos = this->m_target.origin;
		auto vel = this->m_target.velocity;

		if ( this->m_history.latest( ) )
		{
			const auto pred = movement::detail::predict( this->m_history, near_lead, 250.0f );
			pos = pred.origin;
			vel = pred.velocity;
		}
		else
		{
			pos.x += vel.x * near_lead;
			pos.y += vel.y * near_lead;
		}

		if ( seconds > near_lead )
		{
			const auto rest = ( seconds - near_lead ) * k_far_scale;
			pos.x += vel.x * rest;
			pos.y += vel.y * rest;
		}

		return finite3( pos ) ? pos : this->m_target.origin;
	}

	// ======================================================================== solver

	bool grenade_aim::simulate( const throw_input& in, float pitch, float yaw, projectile_trajectory::trajectory& out ) const
	{
		using pt_t = projectile_trajectory;

		// = projectile_trajectory::setup_throw, com angulo/carga/olho dados
		const auto fwd = forward_from( launch_from_view( pitch ), yaw );
		auto eye = in.eye;
		eye.z += in.strength * 12.0f - 12.0f;

		const math::vector3 mins{ -pt_t::k_hull_size, -pt_t::k_hull_size, -pt_t::k_hull_size };
		const math::vector3 maxs{ pt_t::k_hull_size, pt_t::k_hull_size, pt_t::k_hull_size };
		const auto trace = systems::g_tracing.trace_hull( eye, eye + fwd * pt_t::k_forward_offset, mins, maxs, in.pawn, k_grenade_mask );
		if ( !finite3( trace.end_pos ) )
		{
			out.valid = false;
			return false;
		}
		const auto origin = trace.end_pos - fwd * pt_t::k_pull_back;

		const auto throw_vel = std::clamp( in.throw_velocity * 0.9f, 15.0f, 750.0f );
		const auto speed = ( in.strength * 0.7f + 0.3f ) * throw_vel;
		const auto velocity = fwd * speed + in.player_velocity * pt_t::k_velocity_inherit;

		// Os parametros da simulacao sao membros do projectile_trajectory (o render
		// dele le no meio do frame): troca e devolve sob o mesmo mutex dele.
		auto& pt = g_projectile_trajectory;
		std::scoped_lock lock( pt.m_flight_mutex );
		const auto saved_hash = pt.m_weapon_hash;
		const auto saved_detonate = pt.m_detonate_time;
		const auto saved_threshold = pt.m_velocity_threshold;
		const auto saved_gravity = pt.m_sv_gravity;
		const auto saved_slope = pt.m_molotov_max_slope_z;

		pt.m_weapon_hash = in.weapon_hash;
		pt.set_simulation_params( in.weapon_hash );
		pt.m_sv_gravity = in.gravity;
		pt.m_molotov_max_slope_z = in.molotov_slope_z;

		pt.simulate( origin, velocity, in.pawn, out );

		pt.m_weapon_hash = saved_hash;
		pt.m_detonate_time = saved_detonate;
		pt.m_velocity_threshold = saved_threshold;
		pt.m_sv_gravity = saved_gravity;
		pt.m_molotov_max_slope_z = saved_slope;

		return out.valid && finite3( out.end_pos );
	}

	void grenade_aim::evaluate( const throw_input& in, candidate& c )
	{
		c.pitch = std::clamp( c.pitch, -89.0f, 89.0f );
		c.yaw = normalize_yaw( c.yaw );
		c.damage = 0;
		c.good = false;
		c.valid = this->simulate( in, c.pitch, c.yaw, c.traj );
		if ( !c.valid || c.traj.end_tick < 0 )
		{
			c.valid = false;
			c.cost = k_bad_cost;
			return;
		}

		const auto& t = c.traj;
		const auto target = this->predict_target( this->m_time_offset + t.duration );
		c.aim_point = target;
		const auto bounces = static_cast< float >( t.bounces.size( ) );
		const auto dx = t.end_pos.x - target.x;
		const auto dy = t.end_pos.y - target.y;
		const auto dxy = std::sqrt( dx * dx + dy * dy );
		const auto dz = t.end_pos.z - target.z;

		const auto visible_from_end = [ & ]( const math::vector3& to )
			{
				const auto tr = systems::g_tracing.trace( t.end_pos + math::vector3{ 0.0f, 0.0f, 1.0f }, to, in.pawn );
				return tr.fraction >= 0.97f || ( tr.hit_entity && tr.hit_entity == this->m_target.pawn );
			};

		switch ( in.kind )
		{
		case nade_kind::molotov:
		{
			// Chegou no tempo do fuse sem encostar em chao valido = estoura no ar
			// (no CS2 o fogo nao sai): nunca e solucao.
			const auto airburst = t.duration >= in.detonate_time - cstypes::tick_interval * 0.5f;
			c.cost = dxy + std::max( 0.0f, std::abs( dz ) - 24.0f ) * 2.0f + bounces * 4.0f + ( airburst ? 600.0f : 0.0f );
			c.good = !airburst && dxy <= 72.0f && std::abs( dz ) <= 48.0f;
			break;
		}

		case nade_kind::he:
		{
			const auto center = target + math::vector3{ 0.0f, 0.0f, 36.0f };
			const auto dist = ( t.end_pos - center ).length( );
			auto damage{ 0.0f };
			if ( dist < k_he_radius && visible_from_end( center ) )
			{
				damage = k_he_base * std::exp( -( dist * dist ) / ( 2.0f * k_he_sigma * k_he_sigma ) );
				if ( this->m_target.armor > 0 )
				{
					constexpr auto armor_ratio{ 1.2f * 0.5f };
					const auto to_health = damage * armor_ratio;
					const auto to_armor = damage - to_health;
					damage = to_armor <= static_cast< float >( this->m_target.armor ) ? to_health : damage - static_cast< float >( this->m_target.armor );
				}
			}
			c.damage = std::max( 0, static_cast< int >( damage ) );
			// sem dano (longe/atras de parede) a distancia ainda guia a busca
			c.cost = c.damage > 0 ? -4.0f * damage + 0.05f * dist + 2.0f * bounces : 400.0f + dist;
			c.good = c.damage >= k_he_min_damage || ( this->m_target.health > 0 && c.damage >= this->m_target.health );
			break;
		}

		case nade_kind::flash:
		{
			const auto head = target + math::vector3{ 0.0f, 0.0f, 64.0f };
			const auto dist = ( t.end_pos - head ).length( );
			const auto visible = dist < 400.0f && visible_from_end( head );
			c.cost = visible ? dist + 2.0f * bounces : 400.0f + dist;
			c.good = visible && dist <= 160.0f;
			break;
		}

		default: // smoke / decoy: onde para
			c.cost = dxy + std::max( 0.0f, std::abs( dz ) - 32.0f ) * 2.0f + 2.0f * bounces;
			c.good = dxy <= 96.0f && std::abs( dz ) <= 64.0f;
			break;
		}

		if ( !std::isfinite( c.cost ) )
		{
			c.cost = k_bad_cost;
			c.good = false;
		}
	}

	void grenade_aim::seed_search( const throw_input& in )
	{
		this->m_sweep.clear( );
		this->m_sweep_index = 0;
		this->m_phase = search_phase::sweep;
		this->m_track_ticks = 0;
		this->m_seed_strength = in.strength;

		// alvo aproximado (1 s de voo) pra semear yaw e as duas parabolas
		auto target = this->predict_target( this->m_time_offset + 1.0f );
		target.z += in.kind == nade_kind::he ? 36.0f : in.kind == nade_kind::flash ? 64.0f : 8.0f;
		const auto d = target - in.eye;
		const auto horiz = std::sqrt( d.x * d.x + d.y * d.y );

		const auto throw_vel = std::clamp( in.throw_velocity * 0.9f, 15.0f, 750.0f );
		const auto speed = ( in.strength * 0.7f + 0.3f ) * throw_vel;
		const auto g = std::max( 1.0f, in.gravity * projectile_trajectory::k_gravity_scale );

		// Yaw: a granada herda 1.25x a velocidade do jogador; corta a parte lateral
		// dela (mesma conta do straight throw), com a componente horizontal de uma
		// parabola media (~30 graus).
		auto yaw = std::atan2( d.y, d.x ) * k_deg;
		if ( horiz > 1.0f )
		{
			const math::vector3 dir{ d.x / horiz, d.y / horiz, 0.0f };
			const math::vector3 inherit{ in.player_velocity.x * projectile_trajectory::k_velocity_inherit, in.player_velocity.y * projectile_trajectory::k_velocity_inherit, 0.0f };
			const auto along = inherit.dot( dir );
			const math::vector3 perp{ inherit.x - dir.x * along, inherit.y - dir.y * along, 0.0f };
			const auto perp_sq = perp.x * perp.x + perp.y * perp.y;
			const auto horiz_speed = speed * std::cos( 30.0f * k_rad );
			if ( perp_sq < horiz_speed * horiz_speed )
			{
				const auto fwd = std::sqrt( horiz_speed * horiz_speed - perp_sq );
				yaw = std::atan2( dir.y * fwd - perp.y, dir.x * fwd - perp.x ) * k_deg;
			}
		}
		this->m_yaw_seed = normalize_yaw( yaw );

		// parabolas sem colisao: tan(theta) = (v^2 -+ sqrt(v^4 - g(g x^2 + 2 y v^2))) / (g x)
		if ( horiz > 1.0f )
		{
			const auto v2 = speed * speed;
			const auto disc = v2 * v2 - g * ( g * horiz * horiz + 2.0f * d.z * v2 );
			if ( disc >= 0.0f )
			{
				const auto root = std::sqrt( disc );
				for ( const auto sign : { -1.0f, 1.0f } )
				{
					const auto theta = std::atan( ( v2 + sign * root ) / ( g * horiz ) ) * k_deg;
					if ( std::isfinite( theta ) )
					{
						this->m_sweep.push_back( view_from_launch( -theta ) );
					}
				}
			}
		}

		// grade grossa: quiques/paredes que a parabola nao ve
		for ( auto p = -80.0f; p <= 80.01f; p += 10.0f )
		{
			this->m_sweep.push_back( p );
		}
	}

	void grenade_aim::solve( const throw_input& in, std::chrono::steady_clock::time_point deadline, int max_sims )
	{
		auto sims{ 0 };
		const auto time_ok = [ & ]( ) { return sims < max_sims && std::chrono::steady_clock::now( ) < deadline; };

		// o alvo andou / a carga mudou: o melhor de antes vale o que vale agora
		if ( this->m_best.valid )
		{
			this->evaluate( in, this->m_best );
			++sims;
		}

		if ( this->m_phase == search_phase::track )
		{
			++this->m_track_ticks;
			const auto good = this->m_best.valid && this->m_best.good;
			if ( this->m_track_ticks >= k_resweep_ticks || !this->m_best.valid || ( !good && this->m_track_ticks >= 8 ) )
			{
				// de tempos em tempos (sem solucao: mais seguido) varre de novo; o
				// melhor atual fica e so perde pra um candidato melhor
				this->seed_search( in );
			}
			else
			{
				this->m_phase = search_phase::refine;
				this->m_step_pitch = 0.6f;
				this->m_step_yaw = 0.6f;
			}
		}

		while ( time_ok( ) )
		{
			if ( this->m_phase == search_phase::sweep )
			{
				if ( this->m_sweep_index >= this->m_sweep.size( ) )
				{
					if ( !this->m_best.valid )
					{
						// nada simulou (sem fisica?): tenta de novo no proximo tick
						this->seed_search( in );
						return;
					}
					this->m_phase = search_phase::refine;
					this->m_step_pitch = 4.0f;
					this->m_step_yaw = 3.0f;
					continue;
				}

				this->m_scratch.pitch = this->m_sweep[ this->m_sweep_index++ ];
				this->m_scratch.yaw = this->m_yaw_seed;
				this->evaluate( in, this->m_scratch );
				++sims;
				if ( this->m_scratch.valid && this->m_scratch.cost < this->m_best.cost )
				{
					std::swap( this->m_best, this->m_scratch );
				}
				continue;
			}

			// compass search: o primeiro vizinho que melhora vira o centro
			if ( !this->m_best.valid )
			{
				this->seed_search( in );
				continue;
			}

			auto improved{ false };
			const std::pair<float, float> moves[ 4 ]{
				{ this->m_step_pitch, 0.0f }, { -this->m_step_pitch, 0.0f }, { 0.0f, this->m_step_yaw }, { 0.0f, -this->m_step_yaw } };
			for ( const auto& [mp, my] : moves )
			{
				if ( !time_ok( ) )
				{
					return;
				}
				this->m_scratch.pitch = this->m_best.pitch + mp;
				this->m_scratch.yaw = this->m_best.yaw + my;
				this->evaluate( in, this->m_scratch );
				++sims;
				if ( this->m_scratch.valid && this->m_scratch.cost < this->m_best.cost - 1.0e-3f )
				{
					std::swap( this->m_best, this->m_scratch );
					improved = true;
					break;
				}
			}

			if ( !improved )
			{
				this->m_step_pitch *= 0.5f;
				this->m_step_yaw *= 0.5f;
				if ( this->m_step_pitch < k_min_step && this->m_step_yaw < k_min_step )
				{
					// convergiu: guarda o resto do orcamento
					this->m_phase = search_phase::track;
					return;
				}
			}
		}
	}

	// ======================================================================== input

	void grenade_aim::stamp_angles( systems::input::usercmd* cmd, float pitch, float yaw, bool silent ) const
	{
		pitch = std::clamp( pitch, -89.0f, 89.0f );
		yaw = normalize_yaw( yaw );

		if ( const auto base = cmd->csgo_user_cmd.mutable_base( ) )
		{
			if ( const auto angles = base->mutable_viewangles( ) )
			{
				angles->set_x( pitch );
				angles->set_y( yaw );
				angles->set_z( 0.0f );
			}
		}

		// Mesmo canal do apply_angles do grenade helper: o CS2 arremessa com
		// o angulo do input history (por subtick). So entrada que ja tem view_angles
		// (mutable_* em ponteiro nulo liga has-bits e pode quebrar o CRC).
		const auto history = cmd->csgo_user_cmd.input_history_size( );
		for ( auto i = 0; i < history; ++i )
		{
			const auto entry = cmd->csgo_user_cmd.mutable_input_history( i );
			if ( !entry || !entry->view_angles( ) )
			{
				continue;
			}
			if ( const auto angles = entry->mutable_view_angles( ) )
			{
				angles->set_x( pitch );
				angles->set_y( yaw );
			}
		}

		if ( !silent )
		{
			systems::g_input.set_view_angles( { pitch, yaw, 0.0f } );
		}
	}

	void grenade_aim::on_create_move( systems::input::usercmd* cmd )
	{
		const auto& cfg = settings::g_misc.m_grenade_aim;
		const auto local = systems::g_local.get( );
		const auto& ctx = combat::g_shared.ctx( );
		const auto base = cmd ? cmd->csgo_user_cmd.mutable_base( ) : nullptr;
		const auto alive_ok = cmd && base && local.pawn && local.is_alive && !systems::g_local.is_in_cinematic( );
		const auto holding_grenade = alive_ok && ctx.weapon_type == cstypes::weapon_type::grenade && ctx.weapon && ctx.weapon_vdata;

		const auto build_input = [ & ]( float strength, throw_input& in ) -> bool
			{
				const auto& pre = systems::g_prediction.pre( );
				const auto view_offset = memory::safe_read<math::vector3>( local.pawn + SCHEMA( "C_BaseModelEntity", "m_vecViewOffset"_hash ) );
				if ( !view_offset || !finite3( *view_offset ) || !finite3( pre.networked_origin ) || !finite3( pre.networked_velocity ) )
				{
					return false;
				}
				in.eye = pre.networked_origin + *view_offset;
				in.player_velocity = pre.networked_velocity;
				in.pawn = local.pawn;
				in.weapon_hash = this->m_weapon_hash;
				in.kind = this->m_kind;
				in.strength = strength;
				in.throw_velocity = this->m_throw_velocity;
				in.detonate_time = in.kind == nade_kind::molotov || in.kind == nade_kind::decoy ? 2.0f : 1.5f;
				const auto gravity = CONVAR( "sv_gravity" )->get<float>( );
				in.gravity = std::isfinite( gravity ) && gravity > 0.0f ? gravity : 800.0f;
				const auto slope = CONVAR( "weapon_molotov_maxdetonateslope" )->get<float>( );
				in.molotov_slope_z = std::cos( ( std::isfinite( slope ) ? slope : 30.0f ) * k_rad );
				return true;
			};

		// ---- soltou com solucao: segura o angulo ate a granada sair da mao ----
		if ( this->m_stage == stage::released )
		{
			++this->m_release_ticks;
			auto keep = holding_grenade && ctx.weapon == this->m_locked_weapon && !g_grenade_helper.owns_input( ) && this->m_release_ticks <= 48;
			if ( keep )
			{
				const auto pin = memory::safe_read<bool>( ctx.weapon + SCHEMA( "C_BaseCSGrenade", "m_bPinPulled"_hash ) ).value_or( false );
				const auto throw_time = memory::safe_read<float>( ctx.weapon + SCHEMA( "C_BaseCSGrenade", "m_fThrowTime"_hash ) ).value_or( 0.0f );
				if ( !pin && throw_time <= 0.0f && this->m_release_ticks >= 2 )
				{
					keep = false;
				}
				else
				{
					// Com m_fThrowTime armado a carga nao muda mais: refina uma vez
					// com a carga exata, partindo do angulo travado.
					throw_input in{};
					if ( throw_time > 0.0f && !this->m_refined_exact && this->m_has_target )
					{
						this->m_refined_exact = true;
						const auto strength = quantize_strength( memory::safe_read<float>( ctx.weapon + SCHEMA( "C_BaseCSGrenade", "m_flThrowStrength"_hash ) ).value_or( 1.0f ) );
						if ( build_input( strength, in ) )
						{
							this->m_time_offset = std::max( 0.0f, k_throw_delay - static_cast< float >( this->m_release_ticks ) * cstypes::tick_interval )
								+ movement::detail::blockbot_lead_time( );
							this->m_best.pitch = this->m_locked_pitch;
							this->m_best.yaw = this->m_locked_yaw;
							this->m_best.valid = true;
							this->m_phase = search_phase::refine;
							this->m_step_pitch = 1.0f;
							this->m_step_yaw = 1.0f;
							this->solve( in, std::chrono::steady_clock::now( ) + k_budget_release, k_max_sims_release );
							if ( this->m_best.valid && this->m_best.good )
							{
								this->m_locked_pitch = this->m_best.pitch;
								this->m_locked_yaw = this->m_best.yaw;
							}
						}
					}

					this->stamp_angles( cmd, this->m_locked_pitch, this->m_locked_yaw, cfg.silent.value );
					this->m_owns_input.store( true );
					this->publish( true );
					return;
				}
			}

			this->m_stage = stage::idle;
			this->m_prev_attack = false;
			this->m_owns_input.store( false );
			this->m_phase = search_phase::sweep;
			this->m_sweep.clear( );
			this->m_best = {};
			this->publish( false );
			return;
		}

		const auto go_idle = [ & ]( )
			{
				this->m_prev_attack = false;
				this->m_owns_input.store( false );
				if ( this->m_has_target || this->m_best.valid )
				{
					this->m_has_target = false;
					this->m_history.reset( );
					this->m_best = {};
					this->m_sweep.clear( );
					this->m_phase = search_phase::sweep;
				}
				this->publish( false );
			};

		if ( !cfg.enabled.value || !holding_grenade || g_grenade_helper.owns_input( ) )
		{
			go_idle( );
			return;
		}

		// ---- arma: hash/tipo/velocidade, so quando troca ----
		if ( ctx.weapon_vdata != this->m_weapon_vdata )
		{
			this->m_weapon_vdata = ctx.weapon_vdata;
			this->m_weapon_hash = 0;
			this->m_kind = nade_kind::none;
			this->m_best = {};
			this->m_sweep.clear( );
			this->m_phase = search_phase::sweep;

			char name[ 64 ]{};
			const auto name_ptr = memory::safe_read<std::uintptr_t>( ctx.weapon_vdata + SCHEMA( "CCSWeaponBaseVData", "m_szName"_hash ) ).value_or( 0 );
			if ( name_ptr && memory::safe_string( reinterpret_cast< const char* >( name_ptr ), name, sizeof( name ) ) )
			{
				this->m_weapon_hash = fnv1a::runtime_hash( name );
				switch ( this->m_weapon_hash )
				{
				case "weapon_hegrenade"_hash: this->m_kind = nade_kind::he; break;
				case "weapon_molotov"_hash:
				case "weapon_incgrenade"_hash: this->m_kind = nade_kind::molotov; break;
				case "weapon_flashbang"_hash: this->m_kind = nade_kind::flash; break;
				case "weapon_smokegrenade"_hash: this->m_kind = nade_kind::smoke; break;
				case "weapon_decoy"_hash: this->m_kind = nade_kind::decoy; break;
				default: break;
				}
			}
			const auto tv = memory::safe_read<float>( ctx.weapon_vdata + SCHEMA( "CCSWeaponBaseVData", "m_flThrowVelocity"_hash ) ).value_or( 750.0f );
			this->m_throw_velocity = std::isfinite( tv ) ? std::clamp( tv, 1.0f, 10000.0f ) : 750.0f;
		}

		// tipos: he, molotov, flash, smoke (nenhum marcado = he + molotov)
		{
			const auto& t = cfg.types.values;
			const auto any = t[ 0 ] || t[ 1 ] || t[ 2 ] || t[ 3 ];
			auto allowed{ false };
			switch ( this->m_kind )
			{
			case nade_kind::he: allowed = any ? t[ 0 ] : true; break;
			case nade_kind::molotov: allowed = any ? t[ 1 ] : true; break;
			case nade_kind::flash: allowed = t[ 2 ]; break;
			case nade_kind::smoke: allowed = t[ 3 ]; break;
			default: break;
			}
			if ( !allowed )
			{
				go_idle( );
				return;
			}
		}

		const auto pin = memory::safe_read<bool>( ctx.weapon + SCHEMA( "C_BaseCSGrenade", "m_bPinPulled"_hash ) ).value_or( false );
		const auto throw_time = memory::safe_read<float>( ctx.weapon + SCHEMA( "C_BaseCSGrenade", "m_fThrowTime"_hash ) ).value_or( 0.0f );
		if ( throw_time > 0.0f )
		{
			// soltou sem solucao (arremesso normal) - espera a granada sair
			go_idle( );
			return;
		}

		constexpr auto attack_mask = cstypes::command_buttons::in_attack | cstypes::command_buttons::in_second_attack;
		const auto attacking = ( cmd->buttons.value & attack_mask ) != 0;

		// mira real do jogador = o angulo do proprio comando (antes de qualquer carimbo nosso)
		auto view_pitch = 0.0f, view_yaw = 0.0f;
		if ( const auto angles = base->viewangles( ) )
		{
			view_pitch = angles->x( );
			view_yaw = angles->y( );
		}
		else
		{
			const auto v = systems::g_input.get_view_angles( );
			view_pitch = v.x;
			view_yaw = v.y;
		}

		const auto raw_strength = memory::safe_read<float>( ctx.weapon + SCHEMA( "C_BaseCSGrenade", "m_flThrowStrength"_hash ) ).value_or( 1.0f );
		// sem pino puxado ainda nao tem carga: mostra o arremesso forte (left click)
		const auto strength = pin ? quantize_strength( raw_strength ) : 1.0f;

		throw_input in{};
		if ( !build_input( strength, in ) )
		{
			go_idle( );
			return;
		}

		// ---- alvo ----
		target_info target{};
		if ( !this->pick_target( local, in.eye, view_pitch, view_yaw, target ) )
		{
			const auto was_attack = pin && attacking;
			go_idle( );
			this->m_prev_attack = was_attack;
			this->publish( true );
			return;
		}

		if ( !this->m_has_target || target.handle != this->m_target.handle )
		{
			this->m_history.reset( );
			this->m_best = {};
			this->m_sweep.clear( );
			this->m_phase = search_phase::sweep;
		}
		this->m_target = target;
		this->m_has_target = true;
		{
			const auto grounded = ( target.flags & cstypes::entity_flags::on_ground ) != 0;
			if ( std::isfinite( target.simulation_time ) && target.simulation_time > 0.0f )
			{
				this->m_history.push( { target.simulation_time, target.origin, target.velocity, grounded } );
			}
		}

		this->m_time_offset = k_throw_delay + movement::detail::blockbot_lead_time( );

		// sem varredura ainda, ou a carga andou (right click descendo de 1 a 0):
		// a solucao pode ter mudado de ramo (parabola baixa/alta), varre de novo
		if ( ( this->m_sweep.empty( ) && this->m_phase == search_phase::sweep ) || std::abs( strength - this->m_seed_strength ) > 0.1f )
		{
			this->seed_search( in );
		}

		this->solve( in, std::chrono::steady_clock::now( ) + k_budget_aim, k_max_sims_aim );

		const auto good = this->m_best.valid && this->m_best.good;
		const auto release = pin && !attacking && this->m_prev_attack;
		this->m_prev_attack = pin && attacking;

		if ( release && good )
		{
			this->m_stage = stage::released;
			this->m_release_ticks = 0;
			this->m_refined_exact = false;
			this->m_locked_pitch = this->m_best.pitch;
			this->m_locked_yaw = this->m_best.yaw;
			this->m_locked_weapon = ctx.weapon;
			this->stamp_angles( cmd, this->m_locked_pitch, this->m_locked_yaw, cfg.silent.value );
			this->m_owns_input.store( true );
			this->publish( true );
			return;
		}

		// sem solucao boa no tick da soltura: arremesso normal, nada mexido
		this->m_owns_input.store( good );
		this->publish( true );
	}

	// ======================================================================== render

	void grenade_aim::on_render( xdraw::draw_list& draw_list )
	{
		const auto& cfg = settings::g_misc.m_grenade_aim;
		if ( !systems::g_view.has_camera( ) || systems::g_local.is_in_cinematic( ) )
		{
			return;
		}

		view_state v{};
		{
			std::scoped_lock lock( this->m_view_mutex );
			if ( !this->m_view.active || !this->m_view.has_target )
			{
				return;
			}
			v = this->m_view;
		}

		const auto& st = xui::ctx( ).style;
		const xdraw::color k_ready{ 132, 235, 183, 255 };

		if ( cfg.show_solution.value && v.good && v.traj.valid && v.traj.points.size( ) >= 2 )
		{
			// a linha e a do projectile trajectory (material/largura/glow do usuario)
			const auto local = systems::g_local.get( );
			if ( local.pawn && local.is_alive )
			{
				auto& pt = g_projectile_trajectory;
				std::scoped_lock lock( pt.m_flight_mutex );
				const auto saved_hash = pt.m_weapon_hash;
				pt.m_weapon_hash = v.weapon_hash;
				pt.render_trajectory( draw_list, v.traj, 1.0f, false, local, true );
				pt.m_weapon_hash = saved_hash;
			}

			// anel no chao onde o alvo vai estar + fio ate o ponto de detonacao
			constexpr int k_segments = 28;
			const auto radius = v.kind == nade_kind::he ? 28.0f : 22.0f;
			std::vector<float> ring{};
			ring.reserve( k_segments * 2 );
			auto ring_ok{ true };
			for ( auto i = 0; i < k_segments && ring_ok; ++i )
			{
				const auto a = static_cast< float >( i ) / k_segments * 2.0f * std::numbers::pi_v<float>;
				const auto s = systems::g_view.project( v.target_pos + math::vector3{ std::cos( a ) * radius, std::sin( a ) * radius, 2.0f } );
				ring_ok = systems::g_view.projection_valid( s );
				ring.push_back( s.x );
				ring.push_back( s.y );
			}
			const auto ring_col = v.locked || v.lethal ? k_ready : st.accent;
			if ( ring_ok )
			{
				draw_list.polyline( ring, xdraw::color{ 0, 0, 0, 140 }, true, 3.0f );
				draw_list.polyline( ring, ring_col, true, 1.5f );
			}

			const auto end_s = systems::g_view.project( v.traj.end_pos );
			const auto foot_s = systems::g_view.project( v.target_pos + math::vector3{ 0.0f, 0.0f, 2.0f } );
			if ( systems::g_view.projection_valid( end_s ) )
			{
				if ( systems::g_view.projection_valid( foot_s ) )
				{
					auto faint = ring_col;
					faint.a = 110;
					draw_list.line( end_s.x, end_s.y, foot_s.x, foot_s.y, faint, 1.0f );
				}
				draw_list.circle_filled( end_s.x, end_s.y, 4.0f, { 0, 0, 0, 200 }, 16 );
				draw_list.circle_filled( end_s.x, end_s.y, 2.75f, ring_col, 16 );
			}
		}

		// Uma linha discreta embaixo da mira, no tom do HUD (vidro + capsula,
		// minusculas, so a palavra que importa acesa). Abaixo do cartao do grenade
		// helper (cy + 64) pra nunca encostar nele.
		if ( !v.good || cfg.show_solution.value )
		{
			struct span { std::string text{}; bool hot{}; };
			std::array<span, 4> spans{};
			const std::string who{ v.name[ 0 ] ? v.name : "enemy" };
			if ( !v.good )
			{
				spans = { span{ "no clean throw on ", false }, span{ who, true }, span{}, span{} };
			}
			else if ( v.kind == nade_kind::he )
			{
				spans = { span{ std::to_string( v.damage ), true }, span{ v.lethal ? " lethal on " : " dmg on ", false }, span{ who, true }, span{} };
			}
			else
			{
				spans = { span{ v.locked ? "thrown at " : "locked on ", false }, span{ who, true }, span{}, span{} };
			}

			xdraw::push_font( rendering::g_hud_fonts.medium[ rendering::fonts::size::petite ] );
			constexpr auto h = 22.0f, pad_x = 8.0f, cap_w = 12.0f, cap_h = 7.0f, cap_gap = 5.0f;
			auto text_w{ 0.0f };
			auto text_h{ 0.0f };
			for ( const auto& sp : spans )
			{
				if ( sp.text.empty( ) ) continue;
				const auto [w, th] = xdraw::measure_text( sp.text );
				text_w += w;
				text_h = std::max( text_h, th );
			}

			const auto [screen_w, screen_h] = xdraw::viewport_size( );
			const auto cx = static_cast< float >( screen_w ) * 0.5f;
			const auto cy = static_cast< float >( screen_h ) * 0.5f;
			const auto w = std::floorf( pad_x + cap_w + cap_gap + text_w + pad_x );
			const auto x = std::floorf( cx - w * 0.5f );
			const auto y = std::floorf( cy + 96.0f );
			// sem solucao fica mais apagado: e aviso, nao chamada
			const auto alpha = v.good ? 1.0f : 0.75f;

			draw_list.rect_filled_blurred( x, y, w, h, xdraw::corner_radius{ 8.0f }, xdraw::color{ 255, 255, 255, static_cast< std::uint8_t >( 255.0f * alpha ) } );
			auto tint = st.window_bg;
			tint.a = static_cast< std::uint8_t >( static_cast< float >( tint.a ) * 0.7f * alpha );
			draw_list.rect_filled( x, y, w, h, tint, xdraw::corner_radius{ 8.0f } );

			const auto with_alpha = [ & ]( xdraw::color c ) { c.a = static_cast< std::uint8_t >( std::clamp( static_cast< float >( c.a ) * alpha, 0.0f, 255.0f ) ); return c; };
			const auto hot = v.good ? ( v.locked || v.lethal ? k_ready : st.accent ) : st.text;
			rendering::draw_capsule_icon( draw_list, std::floorf( x + pad_x ), std::floorf( y + ( h - cap_h ) * 0.5f ), cap_w, cap_h, with_alpha( v.good ? hot : st.text_dim ) );

			auto tx = x + pad_x + cap_w + cap_gap;
			const auto ty = std::floorf( y + ( h - text_h ) * 0.5f + 0.5f );
			for ( const auto& sp : spans )
			{
				if ( sp.text.empty( ) ) continue;
				draw_list.text( tx, ty, sp.text, with_alpha( sp.hot ? hot : st.text_dim ) );
				tx += xdraw::measure_text( sp.text ).first;
			}
			xdraw::pop_font( );
		}
	}

} // namespace features::misc
