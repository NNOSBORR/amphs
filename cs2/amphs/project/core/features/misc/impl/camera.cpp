#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/logging/logging.hpp>
#include <core/systems/systems.hpp>
#include <core/settings.hpp>

#include "../misc.hpp"
#include <protection/game_addresses.hpp>
#include <core/hooks/hooks.hpp>
#include <core/rendering/rendering.hpp>

namespace features::misc {
	namespace {
		constexpr std::ptrdiff_t k_width_offset{ 0x430 };
		constexpr std::ptrdiff_t k_height_offset{ 0x438 };
		constexpr std::ptrdiff_t k_fov_offset{ 0x498 };
		constexpr std::ptrdiff_t k_viewmodel_fov_offset{ 0x49c };
		constexpr std::ptrdiff_t k_aspect_ratio_offset{ 0x4d4 };
		constexpr std::ptrdiff_t k_view_flags_offset{ 0x551 };
		constexpr std::uint8_t k_explicit_aspect_ratio_flag{ 1u << 1 };

		[[nodiscard]] float scale_horizontal_fov( float fov, float aspect_ratio )
		{
			constexpr auto degrees_to_half_radians{ std::numbers::pi_v<float> / 360.0f };
			constexpr auto half_radians_to_degrees{ 360.0f / std::numbers::pi_v<float> };
			constexpr auto four_by_three_inverse{ 0.75f };

			return std::atan( std::tan( fov * degrees_to_half_radians ) * aspect_ratio * four_by_three_inverse ) * half_radians_to_degrees;
		}
	}

	void camera::on_override_view( std::uintptr_t view_setup )
	{
		const auto freecam = this->do_freecam( view_setup );

		const auto local = systems::g_local.get( );
		if ( local.is_alive && !systems::g_local.is_in_cinematic( ) && local.team >= 2 && local.pawn )
		{
			if ( !freecam )
			{
				this->do_thirdperson( view_setup, local.pawn );
			}
			this->do_fov_change( view_setup, local.pawn );
		}

		// Aspect conversion must run after the base FOV has been selected.
		this->do_aspect_ratio_change( view_setup );
	}

	void camera::update_fov_sensitivity( std::uintptr_t player_pawn ) const
	{
		if ( !settings::g_misc.m_camera.change_fov.value )
		{
			return;
		}

		const auto local = systems::g_local.get( );
		if ( !player_pawn || player_pawn != local.pawn || !local.is_alive )
		{
			return;
		}

		const auto& cfg = settings::g_misc.m_camera;
		// The engine can retire the pawn before the next local snapshot update.
		const auto scoped = memory::safe_read<bool>( player_pawn + SCHEMA( "C_CSPlayerPawn", "m_bIsScoped"_hash ) );
		if ( !scoped )
			return;
		const auto is_scoped = *scoped;
		// With no explicit zoom override, both scoped FOV levels and their
		// sensitivity belong to the engine (whose update hook runs first).
		if ( is_scoped && ( !cfg.scoped_fov_override.value || cfg.scoped_fov.value <= 0.5f ) )
			return;
		const auto target_fov = is_scoped ? cfg.scoped_fov.value : cfg.fov.value;
		if ( !std::isfinite( target_fov ) || target_fov <= 0.0f || target_fov >= 180.0f )
			return;

		if ( is_scoped == this->m_cached_scoped && target_fov == this->m_cached_target_fov && this->m_cached_fov_sensitivity >= 0.0f )
		{
			const auto current_adjust = memory::safe_read<float>( player_pawn + SCHEMA( "C_BasePlayerPawn", "m_flFOVSensitivityAdjust"_hash ) );
			if ( !current_adjust )
				return;
			if ( std::fabsf( *current_adjust - this->m_cached_fov_sensitivity ) < 0.0001f )
			{
				return;
			}
		}

		const auto ratio_var = addresses::globals::cvar ? CONVAR ("zoom_sensitivity_ratio") : nullptr;
		if ( !ratio_var )
			return;
		const auto ratio = memory::safe_read<float>( reinterpret_cast<std::uintptr_t>( ratio_var ) + offsetof( c_convar, m_value ) );
		if ( !ratio || !std::isfinite( *ratio ) || *ratio < 0.0f )
			return;
		const auto desired = *ratio * ( target_fov / 90.0f );
		if ( memory::safe_write<float>( player_pawn + SCHEMA( "C_BasePlayerPawn", "m_flFOVSensitivityAdjust"_hash ), desired ) )
		{
			this->m_cached_scoped = is_scoped;
			this->m_cached_target_fov = target_fov;
			this->m_cached_fov_sensitivity = desired;
		}
	}

	bool camera::do_freecam( std::uintptr_t view_setup )
	{
		const auto& cfg = settings::g_misc.m_camera;
		const auto local = systems::g_local.get( );
		if ( !cfg.freecam.value || !view_setup || !local.controller || systems::g_local.is_in_cinematic( ) )
		{
			this->stop_freecam( );
			return false;
		}

		const auto now = std::chrono::steady_clock::now( );
		if ( !this->m_freecam_active )
		{
			// comeca no olho (o original ja montou a view) e guarda o angulo do
			// corpo: o mouse passa a girar so a camera
			const auto origin = memory::safe_read<math::vector3>( view_setup + 0x4a0 );
			const auto view = memory::safe_read<math::vector3>( view_setup + 0x4b8 );
			if ( !origin || !view )
			{
				return false;
			}

			this->m_freecam_active = true;
			this->m_freecam_origin = *origin;
			this->m_freecam_body_angles = systems::g_input.get_view_angles( );
			// parte da view que esta na tela (morto = a do alvo espectado)
			this->m_freecam_angles = { std::clamp( view->x, -89.0f, 89.0f ), std::remainderf( view->y, 360.0f ), 0.0f };
			this->m_freecam_pinned = false;
			this->m_freecam_last = now;
			settings::g_misc.m_camera.freecam_live = true;
		}

		// relogio de parede por frame (GetTickCount64 tem 15,6 ms); teto de
		// 0,1 s para um engasgo nao teleportar a camera
		const auto dt = std::clamp( std::chrono::duration<float>( now - this->m_freecam_last ).count( ), 0.0f, 0.1f );
		this->m_freecam_last = now;

		// teclas so com o CS2 em foco e o menu fechado
		if ( GetForegroundWindow( ) == rendering::g_context.get_window( ) && !rendering::g_menu.is_open( ) )
		{
			const auto down = [ ]( int vk ) { return ( GetAsyncKeyState( vk ) & 0x8000 ) != 0; };

			// o "left" do angle_vectors_left aponta para a DIREITA (e o right do
			// Source: yaw 0 -> (0,-1,0)), por isso D soma e A subtrai. Direcao pelo
			// angulo da PROPRIA camera: morto, o da input/view e o do alvo espectado
			math::vector3 forward{}, right{};
			math::helpers::angle_vectors_left( this->m_freecam_angles, &forward, &right );

			math::vector3 wish{};
			if ( down( 'W' ) ) wish = wish + forward;
			if ( down( 'S' ) ) wish = wish - forward;
			if ( down( 'D' ) ) wish = wish + right;
			if ( down( 'A' ) ) wish = wish - right;
			if ( down( VK_SPACE ) ) wish.z += 1.0f;
			if ( down( VK_CONTROL ) ) wish.z -= 1.0f;

			if ( wish.length_sqr( ) > 0.0001f )
			{
				const auto speed = std::clamp( cfg.freecam_speed.value, 50.0f, 3000.0f ) * ( down( VK_SHIFT ) ? 3.0f : 1.0f );
				this->m_freecam_origin = this->m_freecam_origin + wish.normalized( ) * ( speed * dt );
			}
		}

		memory::write<math::vector3>( view_setup + 0x4a0, this->m_freecam_origin );
		memory::write<math::vector3>( view_setup + 0x4b8, this->m_freecam_angles );
		return true;
	}

	void camera::freecam_input_pre( std::uintptr_t csgo_input )
	{
		if ( !this->m_freecam_active )
		{
			return;
		}

		// referencia com pitch 0: com o corpo olhando pro chao (89) o clamp do
		// engine comeria o delta pra baixo
		const auto yaw = this->m_freecam_body_angles.y;
		systems::g_input.set_view_angles( { 0.0f, yaw, 0.0f } );
		if ( csgo_input )
		{
			*reinterpret_cast< float* >( csgo_input + 1672 ) = 0.0f;
			*reinterpret_cast< float* >( csgo_input + 1676 ) = yaw;
		}
		this->m_freecam_pinned = true;
	}

	void camera::freecam_input_post( std::uintptr_t csgo_input )
	{
		if ( !this->m_freecam_pinned )
		{
			return;
		}
		this->m_freecam_pinned = false;

		const auto& body = this->m_freecam_body_angles;
		const auto current = systems::g_input.get_view_angles( );
		auto dpitch = current.x;
		auto dyaw = std::remainderf( current.y - body.y, 360.0f );

		// mesmo fallback do mouse override do AA: as vezes o mouse do quadro so
		// aparece na copia do CCSGOInput
		if ( csgo_input && std::fabsf( dyaw ) < 0.0001f && std::fabsf( dpitch ) < 0.0001f )
		{
			dpitch = *reinterpret_cast< const float* >( csgo_input + 1672 );
			dyaw = std::remainderf( *reinterpret_cast< const float* >( csgo_input + 1676 ) - body.y, 360.0f );
		}

		if ( std::isfinite( dpitch ) && std::isfinite( dyaw ) )
		{
			this->m_freecam_angles.x = std::clamp( this->m_freecam_angles.x + dpitch, -89.0f, 89.0f );
			this->m_freecam_angles.y = std::remainderf( this->m_freecam_angles.y + dyaw, 360.0f );
			this->m_freecam_angles.z = 0.0f;
		}

		// mira do corpo continua parada
		systems::g_input.set_view_angles( body );
		if ( csgo_input )
		{
			*reinterpret_cast< float* >( csgo_input + 1672 ) = body.x;
			*reinterpret_cast< float* >( csgo_input + 1676 ) = body.y;
		}
	}

	bool camera::freecam_owns_key( int vk ) const noexcept
	{
		if ( !this->m_freecam_active || rendering::g_menu.is_open( ) )
		{
			return false;
		}

		switch ( vk )
		{
		case 'W': case 'A': case 'S': case 'D':
		case VK_SPACE: case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL:
		case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT:
			return true;
		default:
			return false;
		}
	}

	void camera::stop_freecam( )
	{
		if ( !this->m_freecam_active )
		{
			return;
		}

		this->m_freecam_active = false;
		settings::g_misc.m_camera.freecam_live = false;

		// a mira volta para onde o corpo ficou
		if ( systems::g_local.get( ).controller )
		{
			systems::g_input.set_view_angles( this->m_freecam_body_angles );
		}
	}

	void camera::on_create_move( systems::input::usercmd* cmd ) const
	{
		if ( !this->m_freecam_active || !cmd )
		{
			return;
		}

		// WASD/espaco/ctrl/shift movem a camera, nao o player; tiro tambem fica
		// bloqueado (a mira do corpo nao e a da camera)
		constexpr auto k_blocked = cstypes::command_buttons::in_attack | cstypes::command_buttons::in_second_attack
			| cstypes::command_buttons::in_jump | cstypes::command_buttons::in_duck
			| cstypes::command_buttons::in_forward | cstypes::command_buttons::in_back
			| cstypes::command_buttons::in_moveleft | cstypes::command_buttons::in_moveright
			| cstypes::command_buttons::in_sprint | cstypes::command_buttons::in_use
			| cstypes::command_buttons::in_reload;
		cmd->buttons.value &= ~static_cast< std::uint64_t >( k_blocked );
		cmd->buttons.value_scroll &= ~static_cast< std::uint64_t >( k_blocked );

		const auto base = cmd->csgo_user_cmd.mutable_base( );
		if ( !base )
		{
			return;
		}

		systems::g_input.desubtick( cmd );
		base->set_forwardmove( 0.0f );
		base->set_leftmove( 0.0f );

		const auto& body = this->m_freecam_body_angles;
		if ( const auto angles = base->mutable_viewangles( ) )
		{
			angles->set_x( body.x );
			angles->set_y( body.y );
			angles->set_z( 0.0f );
		}

		// o servidor usa o angulo do history (por subtick); so mexe em entrada
		// que ja tem view_angles (mutable_* em ponteiro nulo liga has-bits)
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
				angles->set_x( body.x );
				angles->set_y( body.y );
			}
		}
	}

	void camera::do_thirdperson( std::uintptr_t view_setup, std::uintptr_t local_pawn ) const
	{
		const auto& cfg = settings::g_misc.m_camera;
		if ( !cfg.thirdperson.value )
		{
			return;
		}

		const auto game_scene_node = memory::safe_read<std::uintptr_t>( local_pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );
		if ( !game_scene_node || !*game_scene_node )
			return;
		const auto origin = memory::safe_read<math::vector3>( *game_scene_node + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) );
		const auto view_offset = memory::safe_read<math::vector3>( local_pawn + SCHEMA( "C_BaseModelEntity", "m_vecViewOffset"_hash ) );
		if ( !origin || !view_offset )
			return;
		const auto eye_position = *origin + *view_offset;
		const auto view_angles = systems::g_input.get_view_angles( );

		math::vector3 forward{};
		{
			math::helpers::angle_vectors_left( view_angles, &forward );
		}

		auto camera_position = eye_position - forward * cfg.thirdperson_distance;
		const auto hull = math::vector3{ -cfg.thirdperson_hull_size, -cfg.thirdperson_hull_size, -cfg.thirdperson_hull_size };
		const auto result = systems::g_tracing.trace_hull( eye_position, camera_position, hull, hull, local_pawn );

		if ( result.fraction < 1.0f )
		{
			const auto world = systems::g_entities.get_by_index( 0 );
			if ( result.hit_entity == world )
			{
				camera_position = eye_position + ( camera_position - eye_position ) * result.fraction;
			}
		}

		memory::write<math::vector3>( view_setup + 0x4a0, camera_position );
	}

	void camera::do_fov_change( std::uintptr_t view_setup, std::uintptr_t local_pawn ) const
	{
		const auto& cfg = settings::g_misc.m_camera;
		if ( !cfg.change_fov.value )
		{
			// desligou: o m_flFOVSensitivityAdjust que escrevemos ficaria ate o
			// engine recalcular (troca de zoom/respawn). Pede o recalculo nativo
			// pelo trampolim (PATTERN nao serve em funcao hookada).
			if ( this->m_fov_was_on )
			{
				this->m_fov_was_on = false;
				this->m_cached_fov_sensitivity = -1.0f;
				hooks::cheat::refresh_fov_sensitivity( local_pawn );
			}
			return;
		}
		this->m_fov_was_on = true;

		const auto scoped = memory::safe_read<bool>( local_pawn + SCHEMA( "C_CSPlayerPawn", "m_bIsScoped"_hash ) );
		if ( !scoped )
			return;
		const auto is_scoped = *scoped;
		// Preserve native zoom 1/2 unless Override Zoom is explicitly enabled.
		if ( is_scoped && ( !cfg.scoped_fov_override.value || cfg.scoped_fov.value <= 0.5f ) )
			return;
		const auto target_fov = is_scoped ? cfg.scoped_fov.value : cfg.fov.value;
		if ( !std::isfinite( target_fov ) || target_fov <= 0.0f || target_fov >= 180.0f )
			return;

		memory::safe_write<float>( view_setup + k_fov_offset, target_fov );

		this->update_fov_sensitivity( local_pawn );
	}

	void camera::do_aspect_ratio_change( std::uintptr_t view_setup )
	{
		auto& cfg = settings::g_misc.m_camera;

		const auto width = memory::read<std::int32_t>( view_setup + k_width_offset );
		const auto height = memory::read<std::int32_t>( view_setup + k_height_offset );
		const auto native = ( width > 0 && height > 0 ) ? static_cast< float >( width ) / static_cast< float >( height ) : 0.0f;

		// config antiga guardava o aspect absoluto (1.0 = off): vira % do nativo
		if ( native > 0.0f && std::fabsf( cfg.aspect_ratio.value - 1.0f ) >= 0.02f )
		{
			if ( cfg.change_aspect_ratio.value )
			{
				cfg.override_aspect.value = true;
				cfg.aspect_scaling.value = 0;
				cfg.aspect_value.value = std::clamp( static_cast< int >( std::lround( cfg.aspect_ratio.value / native * 100.0f ) ), 20, 250 );
			}
			cfg.aspect_ratio.value = 1.0f;
			cfg.change_aspect_ratio.value = false;
		}

		// Igual a neverwin (ClientModeCSNormal::OverrideView): aspect = nativo * valor%,
		// flag de aspect explicito e os dois FOVs (mundo 0x498, viewmodel 0x49C) saem
		// do 4:3 do jogo pro aspect novo. Vertical converte pelo nativo: o FOV
		// horizontal fica o da tela e a imagem estica na vertical.
		const auto active = cfg.override_aspect.value && native > 0.0f && cfg.aspect_value.value != 100;

		if ( active )
		{
			const auto aspect = native * static_cast< float >( std::clamp( cfg.aspect_value.value, 20, 250 ) ) / 100.0f;
			const auto fov_aspect = cfg.aspect_scaling.value == 1 ? native : aspect;
			const auto flags = memory::read<std::uint8_t>( view_setup + k_view_flags_offset );

			// Explicit aspect bypasses the game's native 4:3-based FOV conversion.
			const auto base_fov = memory::read<float>( view_setup + k_fov_offset );
			memory::write<float>( view_setup + k_fov_offset, scale_horizontal_fov( base_fov, fov_aspect ) );

			const auto viewmodel_fov = memory::read<float>( view_setup + k_viewmodel_fov_offset );
			if ( viewmodel_fov > 1.0f && viewmodel_fov < 179.0f )
			{
				memory::write<float>( view_setup + k_viewmodel_fov_offset, scale_horizontal_fov( viewmodel_fov, fov_aspect ) );
			}

			memory::write<float>( view_setup + k_aspect_ratio_offset, aspect );
			memory::write<std::uint8_t>( view_setup + k_view_flags_offset, flags | k_explicit_aspect_ratio_flag );
		}
		else
		{
			const auto flags = memory::read<std::uint8_t>( view_setup + k_view_flags_offset );
			memory::write<std::uint8_t>( view_setup + k_view_flags_offset,
				flags & static_cast<std::uint8_t>( ~k_explicit_aspect_ratio_flag ) );
		}
	}

} // namespace features::misc
