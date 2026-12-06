#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/logging/logging.hpp>
#include <core/systems/systems.hpp>
#include <core/features/features.hpp>
#include <core/settings.hpp>
#include <protection/game_addresses.hpp>
#include "../mesh_spots.hpp"
#include "../contact_probe.hpp"

namespace features::movement {

	namespace {

		constexpr auto k_rad2deg = 180.0f / std::numbers::pi_v<float>;
		constexpr auto k_deg2rad = std::numbers::pi_v<float> / 180.0f;

		// Engine valida <= 32 subtick moves por usercmd (ProcessUsercmds no
		// client.dll); passar disso derruba a lista INTEIRA, inclusive os passos
		// das outras features. 28 deixa folga pro par do pulo do bhop / trigger.
		constexpr auto k_subtick_budget = 28;

		// Saida do strafer da NL num passo: yaw em MUNDO + forward/left no frame
		// desse yaw (left positivo = esquerda, igual ao leftmove do CS2).
		struct strafe_move
		{
			float yaw{};
			float forward{};
			float left{};
		};

		// Port de neverwin.dll 0x1801F7FA0.
		//  - stop: yaw na velocidade e fmove para tras dosado para zerar a
		//    velocidade num passo (accel escala com |fmove|).
		//  - strafe: dois angulos de wish em relacao a velocidade (asin, nao acos):
		//    `gain` = ganho maximo de velocidade, `turn` = giro maximo sem perder
		//    velocidade. Longe do alvo (|delta| > 2x o maior) mistura os dois pelo
		//    turn speed (0% = gira, 100% = ganha); perto, so ganho. O lado sai do
		//    sinal do delta, o que ja alterna sozinho quando o rumo esta alinhado.
		[[nodiscard]] strafe_move nl_strafe_step( const math::vector3& velocity, float target_yaw, float accel, float wish_cap, bool stop, float turn_speed )
		{
			const auto speed = std::sqrtf( velocity.x * velocity.x + velocity.y * velocity.y );
			const auto velocity_yaw = std::atan2f( velocity.y, velocity.x ) * k_rad2deg;

			if ( stop )
			{
				const auto fraction = accel > 0.0f ? speed / accel : 1.0f;
				return { velocity_yaw, -std::fminf( fraction, 1.0f ), 0.0f };
			}

			if ( speed < 1.0f )
			{
				return { target_yaw, 1.0f, 0.0f };
			}

			const auto delta = std::remainderf( target_yaw - velocity_yaw, 360.0f );

			const auto gain_arg = std::fmaxf( 0.0f, wish_cap - accel ) / speed;
			const auto gain = std::fabsf( gain_arg ) <= 1.0f ? std::asinf( gain_arg ) * k_rad2deg : 0.0f;

			const auto turn_arg = -std::fminf( wish_cap * 2.0f, accel ) / ( speed * 2.0f );
			const auto turn = std::fabsf( turn_arg ) <= 1.0f ? std::asinf( turn_arg ) * k_rad2deg : 0.0f;

			const auto band = 2.0f * std::fmaxf( std::fabsf( gain ), std::fabsf( turn ) );
			const auto angle = std::fabsf( delta ) > band ? turn + ( gain - turn ) * turn_speed : gain;

			const auto side = ( std::fabsf( delta ) <= 170.0f && delta <= band && ( delta < -band || delta <= 0.0f ) ) ? -1.0f : 1.0f;
			return { velocity_yaw - side * angle, 0.0f, side };
		}

		// Port de neverwin.dll 0x1801F95C0 (+ sonda 0x1801F9C90). Hull da direcao
		// desejada ate (vel + 300) * 1.7 ticks a frente; parede (normal nao
		// pisavel) que nao da pra passar por cima vira deslize: sonda os dois
		// lados ao longo da parede ate `corner` unidades e 32 u para frente. Um
		// lado aberto = vira pro canto; senao desliza pela tangente mais proxima
		// se a parede estiver a menos de `wall_slide` graus do rumo.
		[[nodiscard]] float avoid_collisions( float target_yaw, const systems::prediction::state& pre, std::uintptr_t pawn )
		{
			const auto probe = detail::make_contact_probe( pawn );
			if ( !probe )
			{
				return target_yaw;
			}

			const math::vector3 dir{ std::cosf( target_yaw * k_deg2rad ), std::sinf( target_yaw * k_deg2rad ), 0.0f };
			const auto& origin = pre.networked_origin;
			const auto speed = pre.networked_velocity.length_2d( );
			const auto reach = ( speed + 300.0f ) * 1.7f * cstypes::tick_interval;

			const auto wall = probe->trace( origin, origin + dir * reach );
			if ( wall.all_solid || !std::isfinite( wall.fraction ) || wall.fraction >= 1.0f
				|| std::fabsf( wall.normal.z ) >= probe->standable )
			{
				return target_yaw;
			}

			if ( speed < 200.0f )
			{
				// Altura do apice (+9 do duck no ar se ainda em pe). A NL usa vz^2
				// mesmo caindo; aqui so subida conta.
				const auto rise = std::fmaxf( pre.networked_velocity.z, 0.0f );
				auto lifted = origin;
				lifted.z += rise * rise / ( probe->gravity * 2.0f );
				if ( !( pre.flags & cstypes::entity_flags::ducking ) )
				{
					lifted.z += 9.0f;
				}

				const auto over = probe->trace( lifted, lifted + dir * reach );
				if ( !over.all_solid && over.fraction > wall.fraction )
				{
					if ( over.fraction >= 1.0f )
					{
						return target_yaw;
					}

					const auto ledge = lifted + dir * std::fmaxf( 0.0f, over.fraction * reach - 0.25f );
					const auto floor = probe->trace( ledge, ledge - math::vector3{ 0.0f, 0.0f, 200.0f } );
					if ( floor.fraction < 1.0f && std::fabsf( floor.normal.z ) >= probe->standable )
					{
						return target_yaw;
					}
				}
			}

			const auto corner = std::clamp( settings::g_movement.airstrafe_corner_distance.value, 0, 201 );
			const auto hit = origin + dir * std::fmaxf( 0.0f, wall.fraction * reach - 0.25f );

			const auto open_ahead = [ & ]( float ax, float ay )
			{
				const math::vector3 along{ ax, ay, 0.0f };
				const auto side = probe->trace( hit, hit + along * static_cast< float >( corner ) );
				const auto at = hit + along * std::fmaxf( 0.0f, side.fraction * static_cast< float >( corner ) - 0.25f );
				return probe->trace( at, at + dir * 32.0f ).fraction;
			};

			// Tangentes da parede: A = normal girada +90, B = -A.
			const auto ax = -wall.normal.y;
			const auto ay = wall.normal.x;
			const auto open_a = std::fmaxf( open_ahead( ax, ay ), open_ahead( ax * 0.5f, ay * 0.5f ) );
			const auto open_b = std::fmaxf( open_ahead( -ax, -ay ), open_ahead( -ax * 0.5f, -ay * 0.5f ) );

			const auto a_better = open_a > open_b;
			const auto best_x = a_better ? ax : -ax;
			const auto best_y = a_better ? ay : -ay;
			const auto a_clear = open_a == 1.0f;
			const auto b_clear = open_b == 1.0f;

			if ( a_clear != b_clear )
			{
				return std::atan2f( best_y, best_x ) * k_rad2deg;
			}

			const auto slide = static_cast< float >( std::clamp( settings::g_movement.airstrafe_wall_slide.value, 0, 90 ) ) * k_deg2rad;
			if ( !( a_clear && b_clear ) && corner < 200
				&& std::cosf( slide ) >= std::fabsf( best_x * dir.x + best_y * dir.y ) )
			{
				return target_yaw;
			}

			return ( ax * dir.x + ay * dir.y > 0.0f )
				? std::atan2f( ay, ax ) * k_rad2deg
				: std::atan2f( -ay, -ax ) * k_rad2deg;
		}

	} // namespace

	void airstrafe::on_create_move( systems::input::usercmd* cmd )
	{
		// 10-10 noite: safe mode bloqueia (padrao subtick nao-humano).
		if ( features::movement_safe_blocked( ) )
			return;

		if ( features::movement::g_jumpbug.active_this_tick( )
			|| features::movement::g_edgebug.active_this_tick( )
			|| features::movement::g_pixel_surf.active_this_tick( )
			|| features::movement::g_texture_bug.active_this_tick( )
			|| features::movement::mesh_spots::climb_active_this_tick( )
			|| features::movement::g_test_strafer.yielding_this_tick( ) )
		{
			return;
		}

		const auto base = cmd->csgo_user_cmd.mutable_base( );
		if ( !base )
		{
			return;
		}

		const auto current_buttons = cmd->buttons.value;
		const bool shift_held = current_buttons & static_cast< std::uintptr_t >( cstypes::command_buttons::in_sprint );

		const auto& prestate = systems::g_prediction.pre( );
		const bool in_air = !( prestate.flags & cstypes::entity_flags::on_ground );

		// Freio no shift sem air strafe ligado. Com ele ligado quem decide o
		// shift e o "stop on shift key" do strafer.
		if ( shift_held && in_air && !settings::g_movement.airstrafe.value )
		{
			const auto& vel = prestate.networked_velocity;
			float forward_move = 0.0f;
			float left_move = 0.0f;

			if ( vel.length_2d( ) > 10.0f )
			{
				const auto vel_yaw = std::atan2f( vel.y, vel.x ) * k_rad2deg;

				const auto view_yaw = base->viewangles( )->y( );
				const auto relative_yaw = ( vel_yaw - view_yaw ) * k_deg2rad;

				const auto fwd_x = std::cosf( relative_yaw );
				const auto fwd_y = std::sinf( relative_yaw );

				forward_move = std::clamp( -fwd_x, -1.0f, 1.0f );
				left_move = std::clamp( -fwd_y, -1.0f, 1.0f ); // negated
			}

			base->set_forwardmove( forward_move );
			base->set_leftmove( left_move );

			// write subtick entries so the engine respects the input precisely
			const auto subtick_moves = base->mutable_subtick_moves( );
			if ( subtick_moves )
			{
				const auto step = systems::g_input.acquire_subtick_step( subtick_moves );
				if ( step )
				{
					step->set_button( 0 );
					step->set_pressed( false );
					step->set_when( 0.0f );
					step->set_analog_forward_delta( forward_move - prestate.last_movement_impulses.x );
					step->set_analog_left_delta( left_move - prestate.last_movement_impulses.y );
				}
			}
			return;
		}

		// Never feed the trigger autostop flag into air-stop: it is set on the
		// ground and stays true into the next air tick — that used to call
		// rotate_to_stop mid-hop and made bhop subtick landings miss.
		// Projectile stop still applies in air when needed.
		const auto holding_jump = ( current_buttons & static_cast< std::uintptr_t >( cstypes::command_buttons::in_jump ) ) != 0;
		const auto bhopping = settings::g_movement.bhop.value && holding_jump;
		const auto wants_stop = !bhopping && features::misc::g_projectile_trajectory.should_stop( );

		if ( !wants_stop && !settings::g_movement.airstrafe.value )
		{
			return;
		}

		const auto local = systems::g_local.get( );
		if ( !local.pawn )
		{
			return;
		}

		const auto move_type = memory::read<std::uint8_t>( local.pawn + SCHEMA( "CBaseEntity", "m_nActualMoveType"_hash ) );
		if ( move_type == cstypes::move_type::ladder || move_type == cstypes::move_type::noclip )
		{
			return;
		}

		if ( settings::g_movement.m_test_strafer.enabled.value && features::movement::g_test_strafer.handled_this_tick( ) )
		{
			return;
		}

		if ( prestate.flags & cstypes::entity_flags::on_ground )
		{
			return;
		}

		if ( !wants_stop )
		{
			this->nl_strafe( cmd, base, local.pawn );
			return;
		}

		if ( shift_held )
		{
			return;
		}

		const auto subtick_moves = base->mutable_subtick_moves( );
		if ( !subtick_moves )
		{
			return;
		}

		const auto movement_services = memory::read<std::uintptr_t>( local.pawn + SCHEMA( "C_BasePlayerPawn", "m_pMovementServices"_hash ) );
		if ( !movement_services )
		{
			return;
		}

		const auto sv_airaccelerate = CONVAR ("sv_airaccelerate")->get<float>( );
		const auto sv_air_max_wishspeed = CONVAR ("sv_air_max_wishspeed")->get<float>( );
		const auto sv_gravity = CONVAR ("sv_gravity")->get<float>( );
		const auto sv_staminarecoveryrate = CONVAR ("sv_staminarecoveryrate")->get<float>( );

		const auto cmd_move_backup = math::vector3{ base->forwardmove( ), base->leftmove( ), 0.0f };
		const auto effective_maxspeed = memory::read<float>( movement_services + SCHEMA( "CPlayer_MovementServices", "m_flMaxspeed"_hash ) );

		const auto existing_count = base->subtick_moves_size( );
		if ( existing_count < 0 || existing_count >= k_subtick_budget )
		{
			return;
		}
		const auto subtick_count = k_subtick_budget - existing_count;
		const auto frame_time = cstypes::tick_interval / static_cast< float >( subtick_count );

		auto velocity = prestate.networked_velocity;
		// Dois papeis diferentes para o mesmo numero, e misturar os dois era o bug:
		//  - `last_impulses` e o ACUMULADOR analogico do engine. Os
		//    analog_*_delta dos subticks sao aritmetica crua em cima dele, entao
		//    tem que ficar exatamente como veio do movement services.
		//  - `sim_impulses` e um VETOR (forward, left) num frame de yaw. A
		//    simulacao de velocidade la embaixo combina ele com o yaw DESTE tick,
		//    mas ele foi escrito no frame do tick ANTERIOR. Se o yaw andou entre
		//    os dois (o jogador mexendo o mouse),
		//    o wishdir simulado aponta para outro lado que o aplicado.
		// Por isso o vetor e reexpresso no yaw deste tick antes de ser usado.
		auto last_impulses = prestate.last_movement_impulses;
		auto sim_impulses = last_impulses;

		if ( systems::g_prediction.has_last_applied_yaw( ) )
		{
			const auto prev_yaw = systems::g_prediction.last_applied_yaw( );
			const auto cur_yaw = base->viewangles( )->y( );

			auto yaw_drift = cur_yaw - prev_yaw;
			math::helpers::normalize_angle( yaw_drift );

			if ( std::fabsf( yaw_drift ) > 0.01f )
			{
				math::vector3 prev_fwd{}, prev_right{};
				math::vector3 cur_fwd{}, cur_right{};
				math::helpers::angle_vectors_2d( prev_yaw, prev_fwd, prev_right );
				math::helpers::angle_vectors_2d( cur_yaw, cur_fwd, cur_right );

				// Reconstroi a direcao em mundo e reprojeta na base nova. Passar
				// pelo mundo evita depender da convencao de mao dos vetores.
				const auto world = prev_fwd * last_impulses.x + prev_right * last_impulses.y;
				sim_impulses.x = world.dot( cur_fwd );
				sim_impulses.y = world.dot( cur_right );
			}
		}

		auto stamina = prestate.stamina;
		const auto surface_friction = prestate.surface_friction;

		if ( velocity.length_2d( ) <= 10.0f )
		{
			this->rotate_to_stop( base, velocity );
			return;
		}

		for ( auto i = 0; i < subtick_count; ++i )
		{
			base->set_forwardmove( cmd_move_backup.x );
			base->set_leftmove( cmd_move_backup.y );

			auto speed_2d = std::sqrtf( velocity.x * velocity.x + velocity.y * velocity.y );

			if ( stamina > 0.0f )
			{
				const auto speed_scale = std::clamp( 1.0f - ( stamina / 100.0f ), 0.0f, 1.0f );
				speed_2d *= speed_scale * speed_scale;
				stamina = std::fmaxf( stamina - ( frame_time * sv_staminarecoveryrate ), 0.0f );
			}

			velocity.z -= ( sv_gravity * frame_time );

			if ( speed_2d > 0.0001f )
			{
				math::vector3 forward_dir{}, right_dir{};
				math::helpers::angle_vectors_2d( base->viewangles( )->y( ), forward_dir, right_dir );

				// sim_impulses (nao last_impulses): ja esta no frame deste yaw.
				math::vector3 wish_dir
				{
					( forward_dir.x * sim_impulses.x * effective_maxspeed ) + ( right_dir.x * sim_impulses.y * effective_maxspeed ),
					( forward_dir.y * sim_impulses.x * effective_maxspeed ) + ( right_dir.y * sim_impulses.y * effective_maxspeed ),
					0.0f
				};

				auto wish_speed = std::sqrtf( wish_dir.x * wish_dir.x + wish_dir.y * wish_dir.y );
				if ( wish_speed > 0.0001f )
				{
					wish_dir.x /= wish_speed;
					wish_dir.y /= wish_speed;
					wish_dir.z = 0.0f;
				}

				wish_speed = std::fminf( wish_speed, effective_maxspeed );

				const auto capped_wish = std::fminf( wish_speed, sv_air_max_wishspeed );
				const auto current_speed = velocity.x * wish_dir.x + velocity.y * wish_dir.y;
				const auto add_speed = capped_wish - current_speed;

				if ( add_speed > 0.0f )
				{
					const auto accel_speed = sv_airaccelerate * effective_maxspeed * frame_time * surface_friction;
					const auto half_accel = accel_speed * 0.5f;
					const auto gain = std::fminf( half_accel, add_speed );

					velocity.x += wish_dir.x * gain;
					velocity.y += wish_dir.y * gain;
				}
			}

			velocity.z += ( sv_gravity * frame_time ) * 0.5f;
			speed_2d = std::sqrtf( velocity.x * velocity.x + velocity.y * velocity.y );

			if ( speed_2d >= 10.0f )
			{
				this->rotate_to_stop( base, velocity );
			}

			const auto step = systems::g_input.acquire_subtick_step( subtick_moves );
			if ( !step )
			{
				continue;
			}

			step->set_button( 0 );
			step->set_pressed( false );
			step->set_when( static_cast< float >( i ) / static_cast< float >( subtick_count ) );
			// Delta contra o acumulador cru — nunca contra o vetor reexpresso.
			step->set_analog_forward_delta( base->forwardmove( ) - last_impulses.x );
			step->set_analog_left_delta( base->leftmove( ) - last_impulses.y );

			last_impulses.x += base->forwardmove( ) - last_impulses.x;
			last_impulses.y += base->leftmove( ) - last_impulses.y;

			// A partir daqui os dois coincidem: o que o base carrega ja foi
			// escrito no frame deste tick pelo rotate_to_stop.
			sim_impulses.x = last_impulses.x;
			sim_impulses.y = last_impulses.y;
		}
	}

	// Port do air strafe da NL (neverwin.dll 0x1801F8670). Opcoes:
	//  - view angles: alvo = yaw da camera (so sem A/D e sem S).
	//  - movement keys: alvo = direcao do WASD relativa a camera.
	//  - stop on key release (com movement keys): sem tecla = freia.
	//  - stop on shift / only while holding jump: shift / soltar o pulo = freia.
	//  - subticks: 0..100% de 32 passos por comando (0 = strafer de 1 passo).
	//  - turn speed: 0% gira na hora, 100% ganha velocidade girando devagar.
	//  - avoid collisions: corner distance / wall slide (avoid_collisions).
	void airstrafe::nl_strafe( systems::input::usercmd* cmd, proto::base_usercmd_pb* base, std::uintptr_t pawn )
	{
		const auto& mov = settings::g_movement;
		const auto& prestate = systems::g_prediction.pre( );
		const auto buttons = cmd->buttons.value;
		const auto held = [ buttons ]( auto button ) { return ( buttons & static_cast< std::uintptr_t >( button ) ) != 0; };

		const auto key_forward = ( held( cstypes::command_buttons::in_forward ) ? 1.0f : 0.0f ) - ( held( cstypes::command_buttons::in_back ) ? 1.0f : 0.0f );
		const auto key_left = ( held( cstypes::command_buttons::in_moveleft ) ? 1.0f : 0.0f ) - ( held( cstypes::command_buttons::in_moveright ) ? 1.0f : 0.0f );
		const auto keys_down = key_forward != 0.0f || key_left != 0.0f;

		const auto stop_on_release = mov.airstrafe_movement_keys.value && mov.airstrafe_stop_release.value;
		// Sem modo marcado = view angles (default da NL; xui::setting nasce false).
		const auto view_selected = mov.airstrafe_view_angles.value || !mov.airstrafe_movement_keys.value;
		const auto view_mode = view_selected && !stop_on_release;

		auto stop = ( mov.airstrafe_stop_shift.value && held( cstypes::command_buttons::in_sprint ) )
			|| ( mov.airstrafe_only_jump.value && !held( cstypes::command_buttons::in_jump ) )
			|| ( stop_on_release && !keys_down );

		const auto view_yaw = this->m_angles.y;
		auto target_yaw = view_yaw;
		auto has_target = false;

		if ( mov.airstrafe_movement_keys.value && keys_down )
		{
			target_yaw = view_yaw + std::atan2f( key_left, key_forward ) * k_rad2deg;
			has_target = true;
		}
		else if ( mov.airstrafe_movement_keys.value ? ( view_mode || stop_on_release )
			: ( view_mode && !held( cstypes::command_buttons::in_back ) && key_left == 0.0f ) )
		{
			has_target = true;
		}

		if ( !has_target && !stop )
		{
			return;
		}

		if ( has_target && mov.airstrafe_avoid_collisions.value )
		{
			target_yaw = avoid_collisions( target_yaw, prestate, pawn );
		}

		const auto movement_services = memory::read<std::uintptr_t>( pawn + SCHEMA( "C_BasePlayerPawn", "m_pMovementServices"_hash ) );
		const auto subtick_moves = base->mutable_subtick_moves( );
		if ( !movement_services || !subtick_moves )
		{
			return;
		}

		// Shift no ar so atrapalha (maxspeed menor = menos accel). A NL tira.
		constexpr auto k_sprint = static_cast< std::uint64_t >( cstypes::command_buttons::in_sprint );
		cmd->buttons.value &= ~k_sprint;
		cmd->buttons.value_scroll &= ~k_sprint;

		const auto sv_airaccelerate = CONVAR ("sv_airaccelerate")->get<float>( );
		const auto sv_air_max_wishspeed = CONVAR ("sv_air_max_wishspeed")->get<float>( );
		const auto sv_staminarecoveryrate = CONVAR ("sv_staminarecoveryrate")->get<float>( );
		const auto maxspeed = memory::read<float>( movement_services + SCHEMA( "CPlayer_MovementServices", "m_flMaxspeed"_hash ) );
		const auto surface_friction = prestate.surface_friction;
		const auto turn_speed = static_cast< float >( std::clamp( mov.airstrafe_turn_speed.value, 0, 100 ) ) / 100.0f;
		const auto base_yaw = base->viewangles( )->y( );

		auto velocity = prestate.networked_velocity;
		auto last_impulses = prestate.last_movement_impulses;
		auto stamina = prestate.stamina;

		const auto write_step = [ & ]( float when, float forward, float left )
		{
			base->set_forwardmove( forward );
			base->set_leftmove( left );

			if ( const auto step = systems::g_input.acquire_subtick_step( subtick_moves ) )
			{
				step->set_button( 0 );
				step->set_pressed( false );
				step->set_when( when );
				step->set_analog_forward_delta( forward - last_impulses.x );
				step->set_analog_left_delta( left - last_impulses.y );
			}

			last_impulses.x = forward;
			last_impulses.y = left;
		};

		if ( stop && velocity.x * velocity.x + velocity.y * velocity.y < 0.01f )
		{
			write_step( 0.0f, 0.0f, 0.0f );
			return;
		}

		const auto existing_count = base->subtick_moves_size( );
		if ( existing_count < 0 || existing_count >= k_subtick_budget )
		{
			return;
		}

		const auto wanted = static_cast< int >( static_cast< float >( std::clamp( mov.airstrafe_subticks.value, 0, 100 ) ) / 100.0f * 32.0f );
		const auto steps = std::max( 1, std::min( wanted, k_subtick_budget - existing_count ) );
		const auto frame_time = cstypes::tick_interval / static_cast< float >( steps );

		for ( auto i = 0; i < steps; ++i )
		{
			// Stamina corta o maxspeed (igual 0x1801F37A0 da NL).
			auto step_maxspeed = maxspeed;
			if ( stamina > 0.0f )
			{
				const auto scale = std::clamp( 1.0f - stamina / 100.0f, 0.0f, 1.0f );
				step_maxspeed *= scale * scale;
				stamina = std::fmaxf( stamina - frame_time * sv_staminarecoveryrate, 0.0f );
			}

			// Mesmo meio-accel da simulacao do airstrafe antigo (validado em jogo).
			const auto accel = sv_airaccelerate * step_maxspeed * frame_time * surface_friction * 0.5f;
			const auto wish_cap = std::fminf( sv_air_max_wishspeed, step_maxspeed );

			const auto move = nl_strafe_step( velocity, target_yaw, accel, wish_cap, stop, turn_speed );

			// Frame do yaw do strafe -> frame do yaw do comando.
			const auto relative = std::remainderf( move.yaw - base_yaw, 360.0f ) * k_deg2rad;
			const auto rel_cos = std::cosf( relative );
			const auto rel_sin = std::sinf( relative );
			const auto forward = std::clamp( rel_cos * move.forward - rel_sin * move.left, -1.0f, 1.0f );
			const auto left = std::clamp( rel_sin * move.forward + rel_cos * move.left, -1.0f, 1.0f );

			write_step( static_cast< float >( i ) / static_cast< float >( steps ), forward, left );

			// Avanca a velocidade simulada com o wish deste passo.
			const auto fmove = std::fminf( std::sqrtf( move.forward * move.forward + move.left * move.left ), 1.0f );
			if ( fmove > 0.0001f )
			{
				const auto wish_yaw = ( move.yaw * k_deg2rad ) + std::atan2f( move.left, move.forward );
				const auto wish_x = std::cosf( wish_yaw );
				const auto wish_y = std::sinf( wish_yaw );
				const auto add_speed = std::fminf( step_maxspeed * fmove, wish_cap ) - ( velocity.x * wish_x + velocity.y * wish_y );
				if ( add_speed > 0.0f )
				{
					const auto gain = std::fminf( accel * fmove, add_speed );
					velocity.x += wish_x * gain;
					velocity.y += wish_y * gain;
				}
			}

			if ( stop && velocity.x * velocity.x + velocity.y * velocity.y <= 0.01f )
			{
				if ( i + 1 < steps )
				{
					write_step( static_cast< float >( i + 1 ) / static_cast< float >( steps ), 0.0f, 0.0f );
				}
				break;
			}
		}
	}

	void airstrafe::store_angles( systems::input::usercmd* cmd )
	{
		// `m_angles.y` e a direcao em MUNDO para onde o strafe deve mirar (view
		// angles / movement keys). E o unico valor do airstrafe que nao esta no
		// frame do pb, entao ele precisa ser a mira real do jogador.
		//
		// Vinha de `get_view_angles()`, que le a view do cliente: uma global que
		// o engine reescreve depois do create_move (a view pode pular para o yaw
		// enviado no comando), e no tick seguinte o strafe mirava no lado errado.
		//
		// O viewangles do proprio comando nao tem esse problema: e por tick, e o
		// que o engine montou para ESTE usercmd, e este store roda antes de
		// qualquer produtor mexer nele no create_move. Cair na global so quando o
		// pb nao tiver angulos.
		if ( cmd )
		{
			if ( const auto base = cmd->csgo_user_cmd.mutable_base( ) )
			{
				if ( const auto angles = base->viewangles( ) )
				{
					this->m_angles = math::vector3{ angles->x( ), angles->y( ), angles->z( ) };
					return;
				}
			}
		}

		this->m_angles = systems::g_input.get_view_angles( );
	}

	void airstrafe::rotate_to_stop( proto::base_usercmd_pb* base, const math::vector3& velocity ) const
	{
		const auto speed = velocity.length_2d( );
		const auto wish_yaw = std::atan2f( velocity.y, velocity.x ) * k_rad2deg + 180.0f;

		{
			const auto& ctx = features::combat::g_shared.ctx( );
			const auto max_speed = ( ctx.valid && ctx.weapon_vdata ) ? memory::read<float>( ctx.weapon_vdata + SCHEMA( "CCSWeaponBaseVData", "m_flMaxSpeed"_hash ) ) : 250.0f;

			base->set_forwardmove( std::clamp( speed / max_speed, 0.0f, 1.0f ) );
			base->set_leftmove( 0.0f );
		}

		const auto rotation = ( base->viewangles( )->y( ) - wish_yaw ) * k_deg2rad;
		const auto fwd = base->forwardmove( );
		const auto side = base->leftmove( );

		base->set_forwardmove( std::clamp( std::cosf( rotation ) * fwd - std::sinf( rotation ) * side, -1.0f, 1.0f ) );
		base->set_leftmove( std::clamp( ( std::sinf( rotation ) * fwd + std::cosf( rotation ) * side ) * -1.0f, -1.0f, 1.0f ) );
	}

} // namespace features::movement
