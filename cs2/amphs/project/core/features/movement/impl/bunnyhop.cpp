#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/random/random.hpp>
#include <core/systems/systems.hpp>
#include <core/features/features.hpp>
#include <core/settings.hpp>

#include "../movement.hpp"
#include "../mesh_spots.hpp"
#include <protection/game_addresses.hpp>

namespace features::movement {

	namespace {

		[[nodiscard]] std::optional<float> predict_landing_fraction(
			std::uintptr_t local_pawn,
			std::uintptr_t movement_services,
			const systems::prediction::state& prestate,
			bool holding_duck )
		{
			if ( prestate.networked_velocity.z > 0.0f )
			{
				return std::nullopt;
			}

			const auto duck_amount = memory::read<float>( movement_services + SCHEMA( "CCSPlayer_MovementServices", "m_flDuckAmount"_hash ) );
			const auto mins = memory::read<math::vector3>( local_pawn + SCHEMA( "C_BaseModelEntity", "m_Collision"_hash ) + SCHEMA( "CCollisionProperty", "m_vecMins"_hash ) );
			auto maxs = memory::read<math::vector3>( local_pawn + SCHEMA( "C_BaseModelEntity", "m_Collision"_hash ) + SCHEMA( "CCollisionProperty", "m_vecMaxs"_hash ) );

			auto trace_origin = prestate.networked_origin;
			if ( holding_duck && duck_amount > 0.0f )
			{
				const auto standing_height{ 72.0f };
				const auto duck_hull_diff = standing_height - maxs.z;
				trace_origin.z -= duck_hull_diff * 0.5f;
				maxs.z = standing_height;
			}

			auto trace_mask{ 0ull };
			{
				const auto pawn_ptr = memory::read<std::uintptr_t>( movement_services + 56 );
				trace_mask = memory::read<std::uintptr_t>( pawn_ptr + 0xd50 );

				if ( !pawn_ptr || ( memory::read<std::uint32_t>( pawn_ptr + 0x3f8 ) & 0x10 ) )
				{
					trace_mask |= 0x20;
				}
			}

			const auto filter = systems::g_tracing.make_player_movement_filter( local_pawn, trace_mask, 11 );
			const auto sv_gravity = CONVAR ("sv_gravity")->get<float>( );
			const auto sv_standable_normal = CONVAR ("sv_standable_normal")->get<float>( );
			const auto gravity_scale = memory::read<float>( local_pawn + SCHEMA( "C_BaseEntity", "m_flGravityScale"_hash ) );

			auto velocity = prestate.networked_velocity;
			velocity.z -= ( gravity_scale * sv_gravity * cstypes::tick_interval ) * 0.5f;

			const math::vector3 trace_start = trace_origin;
			math::vector3 trace_end{};

			trace_end.x = trace_origin.x + velocity.x * cstypes::tick_interval;
			trace_end.y = trace_origin.y + velocity.y * cstypes::tick_interval;
			trace_end.z = trace_origin.z + velocity.z * cstypes::tick_interval;
			trace_end.z -= 2.0f;

			const auto result = systems::g_tracing.trace_player_bbox( trace_start, trace_end, { mins, maxs }, filter, movement_services );
			if ( result.fraction <= 0.0f || result.fraction >= 1.0f || result.normal.z < sv_standable_normal )
			{
				return std::nullopt;
			}

			return std::clamp( std::round( result.fraction * 64.0f ) / 64.0f, 1.0f / 64.0f, 63.0f / 64.0f );
		}

		void apply_landing_jump( proto::base_usercmd_pb* base, float when )
		{
			const auto subtick_moves = base->mutable_subtick_moves( );
			const auto release_when = std::clamp( when - 1.0f / 64.0f, 1.0f / 64.0f, 63.0f / 64.0f );

			if ( release_when < when )
			{
				if ( const auto jump_up = systems::g_input.acquire_subtick_step( subtick_moves ) )
				{
					jump_up->set_button( cstypes::command_buttons::in_jump );
					jump_up->set_pressed( false );
					jump_up->set_when( release_when );
					jump_up->set_analog_forward_delta( 0.0f );
					jump_up->set_analog_left_delta( 0.0f );
				}
			}

			if ( const auto jump_down = systems::g_input.acquire_subtick_step( subtick_moves ) )
			{
				jump_down->set_button( cstypes::command_buttons::in_jump );
				jump_down->set_pressed( true );
				jump_down->set_when( when );
				jump_down->set_analog_forward_delta( 0.0f );
				jump_down->set_analog_left_delta( 0.0f );
			}
		}

		// Miss do bhop: ticks de chao que ainda ficam sem pulo. So pular o tick do
		// pouso nao era miss nenhum: o recovery tap do chao (e o proprio in_jump
		// segurado) pulava no tick seguinte em 2/64, sem perder velocidade.
		int g_miss_ground_ticks{ 0 };

	} // namespace

	void bhop::on_create_move( systems::input::usercmd* cmd ) const
	{
		if ( !settings::g_movement.bhop.value )
		{
			g_miss_ground_ticks = 0;
			return;
		}

		// 10-12 tarde: bhop LIBERADO do safe mode (observacao em jogo:
		// VACLive carimba por kill, nao por padrao de movimento). O
		// miss_chance (abaixo) continua ativo pelo slider sem gate, user
		// decide a cadencia. Movement_safe_blocked() hoje retorna false
		// pra todas as features de movimento.

		if (CONVAR ("sv_autobunnyhopping")->get<bool>( ) )
		{
			return;
		}

		if ( !( cmd->buttons.value & cstypes::command_buttons::in_jump ) )
		{
			g_miss_ground_ticks = 0;
			return;
		}

		// Pixel Surf v23 wall jump assist steers grounded commands: the on-ground
		// recovery tap below must still run there (it IS the jump the assist
		// releases on contact). Only the airborne surf/entry owns the command.
		if ( features::movement::g_jumpbug.active_this_tick( )
			|| features::movement::mesh_spots::climb_active_this_tick( )
			|| ( features::movement::g_pixel_surf.active_this_tick( )
				&& !features::movement::g_pixel_surf.ground_assist_this_tick( ) ) )
		{
			return;
		}

		const auto local = systems::g_local.get( );
		if ( !local.pawn )
		{
			return;
		}

		const auto move_type = memory::read<std::uint8_t>( local.pawn + SCHEMA( "C_BaseEntity", "m_nActualMoveType"_hash ) );
		if ( move_type == cstypes::move_type::ladder || move_type == cstypes::move_type::noclip )
		{
			return;
		}

		const auto& prestate = systems::g_prediction.pre( );
		if ( prestate.flags & cstypes::entity_flags::on_ground )
		{
			// Miss em curso: fica no chao com o pulo solto (atrito de verdade).
			// O strip mantem a borda de press pro recovery tap quando a janela acaba.
			if ( g_miss_ground_ticks > 0 )
			{
				--g_miss_ground_ticks;
				cmd->buttons.value &= ~cstypes::command_buttons::in_jump;
				return;
			}

			// Recovery tap. After a missed hop the server-side button mask can be
			// stuck on jump-held while grounded (we strip in_jump every air tick and
			// the landing press can fire while still airborne), so no press edge ever
			// happens again and the chain dead-stops until the user re-presses jump.
			// An explicit release@1/64 + press@2/64 recreates the edge regardless of
			// what state the mask was left in.
			if ( const auto base = cmd->csgo_user_cmd.mutable_base( ) )
			{
				apply_landing_jump( base, 2.0f / 64.0f );
			}

			return;
		}

		cmd->buttons.value &= ~cstypes::command_buttons::in_jump;

		// Edgebug wins the tick (same as jumpbug already does at the top). This must
		// stay AFTER the strip: the pb has to go out with jump released so the next
		// tick still gets a press edge when the edgebug attempt fails and we land.
		if ( features::movement::g_edgebug.active_this_tick( ) )
		{
			return;
		}

		// Pixel Surf v24: the landing is next to a hover wall the hull is not
		// touching. No hop here (jump stays stripped, so the next command still
		// gets a press edge): the grounded command that follows is the wall
		// jump assist's, and its contact release is tapped by the branch above.
		if ( features::movement::g_pixel_surf.defer_hop_this_tick( ) )
		{
			return;
		}

		const auto movement_services = memory::read<std::uintptr_t>( local.pawn + SCHEMA( "C_BasePlayerPawn", "m_pMovementServices"_hash ) );
		if ( !movement_services )
		{
			return;
		}

		const auto holding_duck = ( cmd->buttons.value & cstypes::command_buttons::in_duck ) != 0;
		const auto landing = predict_landing_fraction( local.pawn, movement_services, prestate, holding_duck );
		if ( !landing )
		{
			return;
		}

		// Miss chance: dropa um salto a cada N p/ nao parecer autobhop perfeito.
		// Humano erra 15-30% dos hops; zero no slider = bhop perfeito. Teto 50%.
		// O miss segura 2-5 ticks de chao (pulo atrasado de humano) antes do
		// recovery tap; sem isso o chao pulava no tick seguinte e nada mudava.
		if ( g_miss_ground_ticks > 0 )
		{
			return;
		}
		{
			const auto miss = std::clamp( settings::g_movement.bhop_miss_chance.value, 0, 50 );
			if ( miss > 0 && random::integer( 1, 100 ) <= miss )
			{
				g_miss_ground_ticks = random::integer( 2, 5 );
				return;
			}
		}

		const auto base = cmd->csgo_user_cmd.mutable_base( );
		if ( !base )
		{
			return;
		}

		apply_landing_jump( base, *landing );
	}

} // namespace features::movement
