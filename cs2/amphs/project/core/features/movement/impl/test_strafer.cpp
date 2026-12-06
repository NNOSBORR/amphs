#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/logging/logging.hpp>
#include <core/systems/systems.hpp>
#include <core/features/features.hpp>
#include <core/settings.hpp>
#include <protection/game_addresses.hpp>
#include "../contact_probe.hpp"
#include "../subtick_schedule.hpp"
#include "../mesh_spots.hpp"

namespace features::movement {

	namespace {

		constexpr auto k_min_strafe_speed{ 5.0f };

		[[nodiscard]] float get_max_subtick_when( proto::base_usercmd_pb* base )
		{
			auto max_when{ 0.0f };

			const auto count = base->subtick_moves_size( );
			if ( count < 0 || count > 32 )
				return 1.0f;
			for ( auto i = 0; i < count; ++i )
			{
				if ( const auto step = base->mutable_subtick_moves( i ) )
				{
					if ( !std::isfinite( step->when( ) ) || step->when( ) < 0.0f || step->when( ) >= 1.0f
						|| step->analog_forward_delta( ) != 0.0f || step->analog_left_delta( ) != 0.0f
						|| step->yaw_delta( ) != 0.0f )
						return 1.0f;
					max_when = std::fmaxf( max_when, step->when( ) );
				}
			}

			return max_when;
		}

		[[nodiscard]] float ref_ideal_angle( float speed, float dt, float wishspeed, float air_accel, float air_max_wishspeed, float friction )
		{
			if ( speed < 1.0f )
			{
				return 15.0f;
			}

			const auto accel_speed = wishspeed * air_accel * dt * friction;
			float cos_theta{};

			if ( accel_speed >= air_max_wishspeed )
			{
				cos_theta = air_max_wishspeed / ( 2.0f * speed );
			}
			else
			{
				cos_theta = ( air_max_wishspeed - accel_speed ) / speed;
			}

			cos_theta = std::clamp( cos_theta, -1.0f, 1.0f );
			return std::fmaxf( std::acosf( cos_theta ) * ( 180.0f / std::numbers::pi_v<float> ), 1.0f );
		}

		[[nodiscard]] float ref_air_strafer( float vel_x, float vel_y, float target_yaw, float dt, bool side_switch, float wishspeed, float air_accel, float air_max_wishspeed, float friction )
		{
			const auto speed = std::sqrtf( vel_x * vel_x + vel_y * vel_y );
			const auto theta = ref_ideal_angle( speed, dt, wishspeed, air_accel, air_max_wishspeed, friction );

			if ( speed < 15.0f )
			{
				return target_yaw;
			}

			const auto vel_angle = std::atan2f( vel_y, vel_x ) * ( 180.0f / std::numbers::pi_v<float> );
			auto vel_delta = target_yaw - vel_angle;
			math::helpers::normalize_angle( vel_delta );

			if ( std::fabsf( vel_delta ) > 2.0f )
			{
				if ( vel_delta > 0.0f )
				{
					auto yaw = vel_angle + theta;
					math::helpers::normalize_angle( yaw );
					return yaw;
				}

				auto yaw = vel_angle - theta;
				math::helpers::normalize_angle( yaw );
				return yaw;
			}

			if ( side_switch )
			{
				auto yaw = vel_angle + theta;
				math::helpers::normalize_angle( yaw );
				return yaw;
			}

			auto yaw = vel_angle - theta;
			math::helpers::normalize_angle( yaw );
			return yaw;
		}

		void ref_air_accel_sim( float& vel_x, float& vel_y, float wishdir_yaw, float frame_time, float friction, float wishspeed, float air_accel, float air_max_wishspeed )
		{
			const auto yaw_rad = wishdir_yaw * ( std::numbers::pi_v<float> / 180.0f );
			const auto wish_dir_x = std::cosf( yaw_rad );
			const auto wish_dir_y = std::sinf( yaw_rad );

			const auto capped = std::fminf( wishspeed, air_max_wishspeed );
			const auto dot = vel_x * wish_dir_x + vel_y * wish_dir_y;
			const auto add_speed = capped - dot;

			if ( add_speed <= 0.0f )
			{
				return;
			}

			const auto accel_speed = wishspeed * air_accel * friction * frame_time;
			const auto step = std::fminf( accel_speed, add_speed );

			vel_x += wish_dir_x * step;
			vel_y += wish_dir_y * step;
		}

	} // namespace

	[[nodiscard]] bool test_strafer::is_active( ) const
	{
		if ( !settings::g_movement.m_test_strafer.enabled.value )
		{
			return false;
		}

		// Safe mode bloqueia: subtick strafe injeta yaw_delta subtick sem
		// mouse delta correspondente, padrao nao-humano no usercmd que VACNet
		// pega direto. Gate em is_active() faz o resto do fluxo (yield, hooks
		// de consumer) tambem enxergar inativo, sem duplicar check.
		if ( features::movement_safe_blocked( ) )
		{
			return false;
		}

		// 2026-10-21: o gate era sv_quantize_movement_input, mas quem decide se o
		// yaw_delta do step vira o frame da fatia e sv_subtick_movement_view_angles
		// (DoMovement 0x180A65940, vfunc42). Quantize so arredonda o analogico
		// para -1/0/1 por fatia; o strafer manda tecla cheia, entao funciona igual
		// com ele desligado (servidores HvH rodam quantize 0 e o strafer morria).
		// Convar ausente = default do engine (1).
		const auto view_angles = CONVAR ("sv_subtick_movement_view_angles");
		return !view_angles || view_angles->get<bool>( );
	}

	math::vector2 test_strafer::movement_from_buttons( std::uintptr_t pressed )
	{
		auto forward_move{ 0.0f };
		auto left_move{ 0.0f };

		if ( pressed & cstypes::command_buttons::in_forward )
		{
			forward_move = 1.0f;
		}
		else if ( pressed & cstypes::command_buttons::in_back )
		{
			forward_move = -1.0f;
		}

		if ( pressed & cstypes::command_buttons::in_moveleft )
		{
			left_move = -1.0f;
		}
		else if ( pressed & cstypes::command_buttons::in_moveright )
		{
			left_move = 1.0f;
		}

		return { forward_move, left_move };
	}

	void test_strafer::on_create_move( systems::input::usercmd* cmd )
	{
		this->m_handled_this_tick = false;
		this->m_yield_this_tick = false;
		if ( !cmd )
			return;
		// Track transitions even on ground / disabled ticks so no stale opposite
		// direction wins when strafing resumes.
		const auto buttons = cmd->buttons.value;
		this->check_button( buttons, cstypes::command_buttons::in_moveleft );
		this->check_button( buttons, cstypes::command_buttons::in_moveright );
		this->check_button( buttons, cstypes::command_buttons::in_forward );
		this->check_button( buttons, cstypes::command_buttons::in_back );
		this->m_last_buttons = buttons;

		if ( !this->is_active( ) )
		{
			// With sv_subtick_movement_view_angles off server-side the step yaw is
			// ignored — surface the dead gate once instead of silently doing nothing.
			if ( settings::g_movement.m_test_strafer.enabled.value && !features::movement_safe_blocked( ) )
			{
				static auto warned{ false };
				if ( !warned )
				{
					warned = true;
					logging::console::print( "subtick strafe inativo: sv_subtick_movement_view_angles = false neste servidor" );
				}
			}

			return;
		}

		if ( features::movement::g_jumpbug.active_this_tick( )
			|| features::movement::g_edgebug.active_this_tick( )
			|| features::movement::g_pixel_surf.active_this_tick( )
			|| features::movement::g_texture_bug.active_this_tick( )
			|| features::movement::mesh_spots::climb_active_this_tick( ) )
		{
			return;
		}

		const auto base = cmd->csgo_user_cmd.mutable_base( );
		if ( !base )
		{
			return;
		}

		const auto local = systems::g_local.get( );
		if ( !local.pawn )
		{
			return;
		}

		const auto move_type = memory::safe_read<std::uint8_t>( local.pawn + SCHEMA( "C_BaseEntity", "m_nActualMoveType"_hash ) );
		if ( !move_type || *move_type == cstypes::move_type::ladder || *move_type == cstypes::move_type::noclip )
		{
			return;
		}

		const auto& prestate = systems::g_prediction.pre( );
		if ( prestate.flags & cstypes::entity_flags::on_ground )
		{
			return;
		}

		if ( !detail::finite_vector( prestate.networked_origin ) || !detail::finite_vector( prestate.networked_velocity ) )
			return;
		if ( prestate.networked_velocity.z <= 0.0f )
		{
			const auto probe = detail::make_contact_probe( local.pawn );
			if ( !probe || probe->landing( prestate ) )
			{
				// Leave landing direction intact, including the normal-strafe fallback.
				this->m_yield_this_tick = true;
				return;
			}
		}
		this->quantized_path( cmd );
	}

	bool test_strafer::apply_yaw_subtick( proto::base_usercmd_pb* base, float when, float yaw_delta ) const
	{
		math::helpers::normalize_angle( yaw_delta );

		const auto subtick_moves = base->mutable_subtick_moves( );
		if ( !subtick_moves )
		{
			return false;
		}

		const auto step = systems::g_input.acquire_subtick_step( subtick_moves );
		if ( !step )
		{
			return false;
		}

		step->set_when( when );
		step->set_button( 0 );
		step->set_pressed( false );
		step->set_analog_forward_delta( 0.0f );
		step->set_analog_left_delta( 0.0f );
		step->set_yaw_delta( yaw_delta );
		step->set_pitch_delta( 0.0f );
		return true;
	}

	void test_strafer::quantized_path( systems::input::usercmd* cmd )
	{
		const auto current_buttons = cmd->buttons.value;
		if ( current_buttons & static_cast< std::uintptr_t >( cstypes::command_buttons::in_sprint ) )
		{
			return;
		}

		const auto base = cmd->csgo_user_cmd.mutable_base( );
		if ( !base )
		{
			return;
		}


		const auto& prestate = systems::g_prediction.pre( );
		const auto velocity = prestate.networked_velocity;
		const auto speed_2d = velocity.length_2d( );
		if ( !base->viewangles( ) || !std::isfinite( base->viewangles( )->y( ) )
			|| !std::isfinite( base->forwardmove( ) ) || !std::isfinite( base->leftmove( ) ) )
			return;
		const auto command_yaw = base->viewangles( )->y( );

		const auto player_move = movement_from_buttons( this->m_last_pressed );
		if ( player_move.x == 0.0f && player_move.y == 0.0f )
		{
			return;
		}

		if ( speed_2d < k_min_strafe_speed )
		{
			return;
		}

		const auto start_when = get_max_subtick_when( base );
		const auto schedule = detail::make_subtick_schedule( start_when, base->subtick_moves_size( ) );
		if ( schedule.count == 0 )
		{
			return;
		}

		const auto air_accel_var = CONVAR ("sv_airaccelerate");
		const auto air_wish_var = CONVAR ("sv_air_max_wishspeed");
		const auto maxspeed_var = CONVAR ("sv_maxspeed");
		if ( !air_accel_var || !air_wish_var || !maxspeed_var )
			return;
		const auto sv_airaccelerate = air_accel_var->get<float>( );
		const auto sv_air_max_wishspeed = air_wish_var->get<float>( );
		const auto surface_friction = prestate.surface_friction;

		// The engine feeds AirAccelerate the pawn's weapon-modified maxspeed, not the
		// sv_maxspeed convar — using the convar overshoots wishspeed and skews theta.
		auto wishspeed = maxspeed_var->get<float>( );
		{
			const auto local = systems::g_local.get( );
			const auto movement_services = local.pawn ? memory::safe_read<std::uintptr_t>( local.pawn + SCHEMA( "C_BasePlayerPawn", "m_pMovementServices"_hash ) ).value_or( 0 ) : 0;
			if ( movement_services )
			{
				wishspeed = memory::safe_read<float>( movement_services + SCHEMA( "CPlayer_MovementServices", "m_flMaxspeed"_hash ) ).value_or( wishspeed );
			}
		}

		if ( !std::isfinite( wishspeed ) || wishspeed <= 0.0f || wishspeed > 10000.0f
			|| !std::isfinite( surface_friction ) || surface_friction <= 0.0f || surface_friction > 10.0f
			|| !std::isfinite( sv_airaccelerate ) || sv_airaccelerate <= 0.0f || sv_airaccelerate > 10000.0f
			|| !std::isfinite( sv_air_max_wishspeed ) || sv_air_max_wishspeed <= 0.0f || sv_air_max_wishspeed > 10000.0f )
			return;

		const auto base_yaw_offset = std::atan2f( -player_move.y, player_move.x ) * ( 180.0f / std::numbers::pi_v<float> );
		auto target_yaw = command_yaw + base_yaw_offset;
		math::helpers::normalize_angle( target_yaw );

		// Schedule on the same 1/64 lattice as the engine.
		//
		// 2026-10-21 (RE ida_work/cs2_20261007/subtick_angles_re.md, DoMovement
		// 0x180A65940): the segment (w[k-1], w[k]] runs with the CUMULATIVE yaw of
		// step k — the step that ENDS it — and the last segment (w_last, 1] ends at
		// the engine sentinel with the base yaw. The old loop wrote the yaw for
		// [w_i, w_i+1] on step w_i, so every segment steered with the yaw planned
		// for the next one (one slice early, planned from the wrong velocity) and
		// the tail of the tick never strafed. On HvH (high sv_airaccelerate, the
		// ideal angle is narrow) that turned gain into loss.
		// Now: segment k = (e[k-1], e[k]], e[0] = start, e[1..count] = schedule,
		// e[count+1] = 1.0; its yaw goes on the step at e[k]. The step at 1.0 is
		// valid (the validator only rejects when > 1 or out of order) and the
		// sentinel after it simulates nothing. The span [0, start] belongs to the
		// steps already in the command (base yaw).
		auto acc_yaw = command_yaw;
		auto sim_vx = velocity.x;
		auto sim_vy = velocity.y;
		auto injected = 0;

		const auto start_frac = static_cast< float >( schedule.start ) / static_cast< float >( detail::time_quanta );
		if ( start_frac > 0.0f )
		{
			ref_air_accel_sim( sim_vx, sim_vy, target_yaw, start_frac * cstypes::tick_interval,
				surface_friction, wishspeed, sv_airaccelerate, sv_air_max_wishspeed );
		}

		auto segment_begin = start_frac;
		for ( auto i = 1; i <= schedule.count + 1; ++i )
		{
			const auto segment_end = i <= schedule.count ? schedule.when( i ) : 1.0f;
			const auto sub_frame = ( segment_end - segment_begin ) * cstypes::tick_interval;
			segment_begin = segment_end;
			if ( sub_frame <= 0.0f )
			{
				continue;
			}

			const auto entry_side = ( ( this->m_substep_counter + i ) % 2 ) == 0;
			const auto wishdir_yaw = ref_air_strafer( sim_vx, sim_vy, target_yaw, sub_frame, entry_side, wishspeed, sv_airaccelerate, sv_air_max_wishspeed, surface_friction );

			auto target_view_yaw = wishdir_yaw - base_yaw_offset;
			math::helpers::normalize_angle( target_view_yaw );

			auto yaw_delta = target_view_yaw - acc_yaw;
			math::helpers::normalize_angle( yaw_delta );

			// Every segment gets its own step, even with a ~0 delta: skipping one
			// merges two segments and the merged one would run with the NEXT step's
			// yaw. The engine builder already drops an input-less step whose angles
			// equal the next step's, so a zero step costs nothing on the server.
			if ( !this->apply_yaw_subtick( base, segment_end, yaw_delta ) )
			{
				break;
			}

			acc_yaw = target_view_yaw;
			if ( std::fabsf( yaw_delta ) > 0.01f )
			{
				++injected;
			}

			ref_air_accel_sim( sim_vx, sim_vy, acc_yaw + base_yaw_offset, sub_frame, surface_friction, wishspeed, sv_airaccelerate, sv_air_max_wishspeed );
		}

		if ( injected > 0 )
		{
			this->m_handled_this_tick = true;
			++this->m_substep_counter;
		}
	}

	void test_strafer::check_button( std::uintptr_t current_buttons, std::uintptr_t button )
	{
		constexpr auto moveleft = static_cast< std::uintptr_t >( cstypes::command_buttons::in_moveleft );
		constexpr auto moveright = static_cast< std::uintptr_t >( cstypes::command_buttons::in_moveright );
		constexpr auto forward = static_cast< std::uintptr_t >( cstypes::command_buttons::in_forward );
		constexpr auto back = static_cast< std::uintptr_t >( cstypes::command_buttons::in_back );

		if ( current_buttons & button && ( !( this->m_last_buttons & button ) || ( button & moveleft && !( this->m_last_pressed & moveright ) ) || ( button & moveright && !( this->m_last_pressed & moveleft ) ) || ( button & forward && !( this->m_last_pressed & back ) ) || ( button & back && !( this->m_last_pressed & forward ) ) ) )
		{
			if ( button & moveleft )
			{
				this->m_last_pressed &= ~moveright;
			}
			else if ( button & moveright )
			{
				this->m_last_pressed &= ~moveleft;
			}
			else if ( button & forward )
			{
				this->m_last_pressed &= ~back;
			}
			else if ( button & back )
			{
				this->m_last_pressed &= ~forward;
			}

			this->m_last_pressed |= button;
		}
		else if ( !( current_buttons & button ) )
		{
			this->m_last_pressed &= ~button;
		}
	}

} // namespace features::movement
