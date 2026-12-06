#include <pch/pch.hpp>
#include <utilities/diag.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>

#include "../../interfaces.hpp"

namespace interfaces {

	namespace {

		constexpr std::uint16_t invalid_index = static_cast<std::uint16_t>( -1 );
		constexpr std::uint16_t capacity_mask = 0x7FFF;

		[[nodiscard]] bool try_hash_name_impl(
			const char* name,
			std::uint32_t& hash )
		{
			if ( !name )
				return false;

			__try
			{
				hash = fnv1a::runtime_hash( name );
				return true;
			}
			__except ( EXCEPTION_EXECUTE_HANDLER )
			{
				return false;
			}
		}

		[[nodiscard]] bool try_hash_name( const char* name, std::uint32_t& hash )
		{
			diag::probe_scope probe;
			return try_hash_name_impl( name, hash );
		}

	} // namespace

	c_convar* c_engine_cvar::find(std::uint32_t name_hash)
	{
		const auto capacity = static_cast<std::uint16_t>( m_allocation_count & capacity_mask );
		if ( m_head != invalid_index && ( !m_container || capacity == 0 ) )
			return 0;

		auto current = m_head;
		for ( std::size_t visited = 0; current != invalid_index && visited < capacity; ++visited )
		{
			if ( current >= capacity )
				return 0;

			const auto entry = memory::safe_read<cvar_container_t>(
				reinterpret_cast<std::uintptr_t>( m_container ) +
				current * sizeof( cvar_container_t ) );
			if ( !entry )
				return 0;

			if ( entry->m_cvar )
			{
				const auto name = memory::safe_read<const char*>(
					reinterpret_cast<std::uintptr_t>( entry->m_cvar ) +
						offsetof( c_convar, m_name ) );
				std::uint32_t hash{};
				if ( name && try_hash_name( *name, hash ) && hash == name_hash )
					return entry->m_cvar;
			}

			current = entry->m_next_index;
		}

		return 0;
	}

	bool c_engine_cvar::unlock_all()
	{
		constexpr std::uint64_t FCVAR_DEVELOPMENTONLY = 1ull << 1;
		constexpr std::uint64_t FCVAR_HIDDEN = 1ull << 4;
		constexpr std::uint64_t FCVAR_REGISTRY_RESTRICTED = 1ull << 10;
		constexpr auto restriction_mask =
			FCVAR_DEVELOPMENTONLY | FCVAR_HIDDEN | FCVAR_REGISTRY_RESTRICTED;

		// Antes esta funcao iterava TODO o container de convars e apagava os 3
		// bits de restricao em cada um — fingerprint VAC trivial: basta checar os
		// flags de 1 convar que a Valve sabe ser hidden/dev-only e ver que a
		// gente apagou. Agora so toca os nomes que o cheat de fato usa (CONVAR(),
		// find() direto em outros .cpp). Writes diretos em m_value nao exigem
		// unlock de flags, entao a lista nao precisa incluir cvars cujos valores
		// apenas lemos; so os que podem ir pelo caminho "set via console/API"
		// ou cujo find() do engine ignora dev-only em alguma build.
		//
		// Grep de origem (mantido em sincronia com o resto do projeto):
		//   - project/core/features/combat/            CONVAR("sv_*", "sensitivity", ...)
		//   - project/core/features/movement/          CONVAR("sv_*")
		//   - project/core/features/misc/              CONVAR + find("name"/"viewmodel_*"/"ragdoll_*")
		//   - project/core/features/misc/impl/removals.cpp  find("sc_*"/"mat_*"/"r_csgo_render_decals*"/...)
		//   - project/core/features/misc/impl/economy.cpp   16 cash_*/mp_* economy convars
		//   - project/core/features/misc/impl/performance.cpp 8 render perf convars
		//   - project/core/hooks/impl/cheat.cpp:2361  find("name")
		static constexpr const char* k_whitelist[] = {
			// movement physics
			"sv_jump_impulse", "sv_friction", "sv_stopspeed", "sv_accelerate",
			"sv_gravity", "sv_airaccelerate", "sv_air_max_wishspeed",
			"sv_quantize_movement_input", "sv_standable_normal",
			"sv_turning_inaccuracy_enabled", "sv_strafing_inaccuracy_enabled",

			// misc gameplay
			"sensitivity", "r_drawchickens", "mp_forcecamera",
			"weapon_molotov_maxdetonateslope", "ragdoll_gravity_scale",
			"mp_td_dmgtokick", "mp_td_dmgtowarn", "mp_td_spawndmgthreshold",
			"mp_spawnprotectiontime",

			// viewmodel adjust
			"viewmodel_offset_x", "viewmodel_offset_y", "viewmodel_offset_z",
			"viewmodel_fov",

			// name changer (cheat.cpp set_info já reescreve os flags em cada
			// rename; manter aqui tambem garante unlock no boot caso o rename
			// path mude).
			"name",

			// fullbright explicit targets
			"sc_disable_baked_lighting", "sc_disable_spotlight_shadows",
			"r_grass_vertex_lighting", "mat_fullbright", "r_fullbright",
			"mat_force_fullbright", "sv_fullbright", "mat_normalmaps",
			"mat_specular", "r_drawspecular", "r_shadowmaps",
			"mat_disable_lightmaps", "r_lightmap", "r_drawlightmaps",

			// decal removals
			"r_csgo_render_decals", "r_csgo_render_decals_on_translucent",

			// economy
			"mp_startmoney", "mp_maxmoney", "mp_buytime", "mp_maxrounds",
			"mp_overtime_startmoney", "mp_overtime_maxrounds",
			"cash_team_loser_bonus", "cash_team_loser_bonus_consecutive_rounds",
			"cash_team_elimination_bomb_map", "cash_team_elimination_hostage_map_t",
			"cash_team_elimination_hostage_map_ct", "cash_team_terrorist_win_bomb",
			"cash_team_win_by_defusing_bomb", "cash_team_win_by_time_running_out_bomb",
			"cash_team_win_by_hostage_rescue", "cash_team_planted_bomb_but_defused",

			// performance (removals runtime scan + explicit slots)
			"r_draw3dskybox", "csm_max_shadow_dist_override", "r_particle_shadows",
			"r_shadows", "r_particle_max_detail_level", "cl_ragdoll_limit",
			"r_drawropes", "r_ssao",
		};

		for ( const auto* name : k_whitelist )
		{
			auto* cvar = this->find( fnv1a::runtime_hash( name ) );
			if ( !cvar )
				continue;

			const auto flags_address =
				reinterpret_cast<std::uintptr_t>( cvar ) +
				offsetof( c_convar, m_flags );
			const auto flags = memory::safe_read<std::uint64_t>( flags_address );
			if ( !flags )
				continue;

			( void )memory::safe_write( flags_address, *flags & ~restriction_mask );
		}

		// A assinatura antiga retornava false se o walker encontrasse estado
		// invalido do container. Como nao percorremos mais tudo, so devolvemos
		// true quando temos um container plausivel pra achar os nomes acima; se
		// o container estiver zerado, as `find()` ja devolveram nullptr e nao
		// quebramos nada.
		return true;
	}

} // namespace interfaces
