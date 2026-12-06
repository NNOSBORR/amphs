#include <pch/pch.hpp>
#include <core/player_list.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/logging/logging.hpp>
#include <utilities/diag.hpp>
#include <utilities/hooking/hooking.hpp>
#include <core/systems/systems.hpp>
#include <core/settings.hpp>
#include <core/features/features.hpp>
#include <protection/patterns.hpp>
#include <protection/game_addresses.hpp>

namespace features::esp::player {

	// ─── helpers compartilhados ─────────────────────────────────────────────
	// Classificador unico: enemy/team/local × vivo/ragdoll (6 alvos), gate do
	// local com thirdperson. Reusado por on_is_glowing, on_get_glow_color,
	// on_glow_pawn_think e on_near_draw pra manter comportamento identico.
	static const settings::esp::glow_target* pick_target( std::uintptr_t owner_entity )
	{
		if(player_list::hidden_pawn(owner_entity)) return nullptr;
		const auto& cfg = settings::g_esp.m_player.m_glow;
		if ( !cfg.enemy.enabled.value && !cfg.enemy_ragdoll.enabled.value
			&& !cfg.team.enabled.value && !cfg.team_ragdoll.enabled.value
			&& !cfg.local.enabled.value && !cfg.local_ragdoll.enabled.value )
		{
			return nullptr;
		}

		const auto local = systems::g_local.get( );
		const auto team = memory::read<int>( owner_entity + SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) );
		const auto health = memory::read<int>( owner_entity + SCHEMA( "C_BaseEntity", "m_iHealth"_hash ) );

		const auto is_other_team = local.is_this_other_team( team );
		const auto is_local = owner_entity == local.view_pawn( );
		const auto is_dead = health <= 0;

		if ( is_dead )
		{
			if ( is_local ) return &cfg.local_ragdoll;
			if ( is_other_team ) return &cfg.enemy_ragdoll;
			return &cfg.team_ragdoll;
		}

		if ( is_local )
		{
			if ( !settings::g_misc.m_camera.external_view( ) ) return nullptr;
			return &cfg.local;
		}

		if ( is_other_team ) return &cfg.enemy;
		return &cfg.team;
	}

	// amphs glow port: while a pawn is glowing, force the outline params every query
	// (the game's glow think rewrites them). m_flGlowBackfaceMult is the weight of
	// the silhouette line; the screen-highlight (spectator xray HDR bloom fed by
	// m_fGlowColor/m_bEligibleForScreenHighlight) drowns the clean outline, so it
	// is suppressed while our glow owns the pawn.
	static void apply_glow_strength( std::uintptr_t owner_entity )
	{
		const auto& cfg = settings::g_esp.m_player.m_glow;

		const auto backface_offset = SCHEMA( "C_BaseModelEntity", "m_flGlowBackfaceMult"_hash );
		if ( backface_offset )
		{
			memory::write<float>( owner_entity + backface_offset, std::clamp( cfg.strength.value, 0.1f, 10.0f ) );
		}

		const auto glow_offset = SCHEMA( "C_BaseModelEntity", "m_Glow"_hash );
		if ( !glow_offset )
		{
			return;
		}

		const auto glow_property = owner_entity + glow_offset;

		const auto eligible_offset = SCHEMA( "CGlowProperty", "m_bEligibleForScreenHighlight"_hash );
		if ( eligible_offset )
		{
			memory::write<bool>( glow_property + eligible_offset, false );
		}

		const auto flashing_offset = SCHEMA( "CGlowProperty", "m_bFlashing"_hash );
		if ( flashing_offset )
		{
			memory::write<bool>( glow_property + flashing_offset, false );
		}

		const auto glow_color_offset = SCHEMA( "CGlowProperty", "m_fGlowColor"_hash );
		if ( glow_color_offset )
		{
			memory::write<float>( glow_property + glow_color_offset + 0, 0.0f );
			memory::write<float>( glow_property + glow_color_offset + 4, 0.0f );
			memory::write<float>( glow_property + glow_color_offset + 8, 0.0f );
		}
	}

	bool glow::on_is_glowing( std::uintptr_t owner_entity, std::uint32_t owner_hash ) const
	{
		if ( owner_hash != "C_CSPlayerPawn"_hash )
		{
			return false;
		}

		const auto target = pick_target( owner_entity );
		if ( !target || !target->enabled.value )
		{
			return false;
		}

		apply_glow_strength( owner_entity );
		return true;
	}

	bool glow::on_get_glow_color( std::uintptr_t owner_entity, std::uint32_t owner_hash, float* color ) const
	{
		if ( owner_hash != "C_CSPlayerPawn"_hash )
		{
			return false;
		}

		const auto target = pick_target( owner_entity );
		if ( !target || !target->enabled.value )
		{
			return false;
		}

		color[ 0 ] = target->color.value.r / 255.0f;
		color[ 1 ] = target->color.value.g / 255.0f;
		color[ 2 ] = target->color.value.b / 255.0f;
		color[ 3 ] = target->color.value.a / 255.0f;

		return true;
	}

	// ─── porte amphs 2026-08-05: 3 mecanismos game-thread ────────────────────
	// Sem estes o hook is_glowing/get_glow_color sozinho da "linha fina que some
	// de perto". Estes 3 sao o que da o visual grosso/visivel do amphs.

	// Resolvido em install_extras() a partir de patterns::glow_set_type. Chamado
	// do detour do pawn_think pra manter o glowProp REGISTRADO no manager (write
	// direto em m_iGlowType nao registra).
	using glow_set_type_fn = void( __fastcall* )( void* glow_property, int type, float time );
	static glow_set_type_fn g_glow_set_type = nullptr;

	// glow type: 1 = visible only. amphs tinha combo 1/2/3 (visible/xqz/both) mas
	// removeu da UI (menu.cpp: "Glow e sempre Visible Only; nao ha motivo pra
	// configurar"). Fixado em 1 aqui.
	static constexpr int k_glow_type_visible = 1;

	bool glow::on_glow_pawn_think( std::uintptr_t pawn ) const
	{
		if ( !g_glow_set_type )
		{
			return false;
		}

		const auto target = pick_target( pawn );
		if ( !target || !target->enabled.value )
		{
			return false;
		}

		const auto glow_offset = SCHEMA( "C_BaseModelEntity", "m_Glow"_hash );
		if ( !glow_offset )
		{
			return false;
		}

		// 0.f no time = mesmo valor que o jogo passa nas chamadas normais do
		// SetGlow (amphs visuals.cpp:1149 comentario).
		g_glow_set_type( reinterpret_cast<void*>( pawn + glow_offset ), k_glow_type_visible, 0.0f );
		return true;
	}

	bool glow::on_near_draw( std::uintptr_t pawn ) const
	{
		if ( !pawn )
		{
			return false;
		}

		// Nunca forcar pro local: o fade do local existe pra proteger a camera em
		// first-person (evita o modelo cobrir a tela).
		const auto local = systems::g_local.get( );
		if ( pawn == local.view_pawn( ) )
		{
			return false;
		}

		const auto target = pick_target( pawn );
		return target && target->enabled.value;
	}

	// NOPa 6 bytes do jnz dentro do glow builder (jnz salta pro CLEANUP quando
	// o pawn esta perto da camera -> glow "some de perto"). NOPar mantem glow
	// em qualquer range. Layout: 48 8B CB | E8 rel32 | 84 C0 | <jnz @ +0xA>.
	//
	// NOTA: 10-10 tentamos trocar por mid-hook (ZF=1 via mid_context) pra sumir
	// com os 6 NOP continuos em client.dll .text (fingerprint trivial pra VAC
	// code-scan). O mid-hook QUEBROU o glow em jogo (confirmado pelo user) —
	// provavelmente a relocacao do jnz rel32 pelo build_trampoline nao bateu
	// com o cleanup esperado. Rollback pro NOP ate termos o midhook debuggado.
	// Risco atual: 6 x 0x90 continuos em .text = assinavel. Nao e o problema do
	// VACNet (comportamental), e tolerado por enquanto. Ver [[amphs-vacnet-hardening-1010]].
	static void patch_glow_proximity_fade( )
	{
		const auto site = PATTERN( patterns::glow_suppress_jnz );
		if ( !site )
		{
			logging::console::print( xs( "[glow] proximity-fade sig NAO ENCONTRADA — fade continua" ) );
			return;
		}

		const auto jnz = reinterpret_cast<void*>( site + 0xA );
		constexpr SIZE_T patch_size = 6;

		DWORD old_protect{};
		if ( !VirtualProtect( jnz, patch_size, PAGE_EXECUTE_READWRITE, &old_protect ) )
		{
			logging::console::print( xs( "[glow] proximity-fade VirtualProtect falhou" ) );
			return;
		}

		std::memset( jnz, 0x90, patch_size );

		DWORD discard{};
		VirtualProtect( jnz, patch_size, old_protect, &discard );
	}

	void glow::install_extras( )
	{
		const auto set_type_addr = PATTERN( patterns::glow_set_type );
		if ( set_type_addr )
		{
			g_glow_set_type = reinterpret_cast<glow_set_type_fn>( set_type_addr );
		}
		else
		{
			logging::console::print( xs( "[glow] glow_set_type sig NAO ENCONTRADA" ) );
		}

		patch_glow_proximity_fade( );
	}

} // namespace features::esp::player
