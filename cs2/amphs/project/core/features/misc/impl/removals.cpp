#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/logging/logging.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/addresses/interfaces.hpp>
#include <core/systems/systems.hpp>
#include <core/settings.hpp>
#include <protection/game_addresses.hpp>
#include <core/hooks/hooks.hpp>

#include "../misc.hpp"
#include "../performance.hpp"
#include "../viewmodel_removal.hpp"

namespace features::misc {

	void removals::on_prepare_scene_material( std::uintptr_t material ) const
	{
		if ( !settings::g_misc.m_removals.skybox_fog.value )
		{
			return;
		}

		// Roda em hook de render, por material, por frame. Antes: `parameters`,
		// `count` e `name_ptr` todos lidos crus. O `count` era std::uint32_t sem
		// teto — material reciclado dava ate 4 bilhoes de iteracoes derefando
		// lixo, e o runtime_hash ainda percorria `name_ptr` sem validar.
		int count{};
		std::uintptr_t parameters{};
		if ( !systems::materials::read_kv_table( material, count, parameters ) )
		{
			return;
		}

		for ( auto i = 0; i < count; ++i )
		{
			const auto parameter = parameters + ( static_cast< std::size_t >( i ) * 0x40 );

			char name[ 256 ]{};
			if ( !systems::materials::read_kv_name( parameter, name, sizeof( name ) ) )
			{
				continue;
			}

			const auto param_hash = fnv1a::runtime_hash( name );
			if ( param_hash == "g_flBrightnessExposureBias"_hash || param_hash == "g_flRenderOnlyExposureBias"_hash )
			{
				(void) memory::safe_write<float>( parameter, -6.0f );
			}
		}
	}

	namespace {

		// True if haystack contains needle (case-insensitive). Both are treated as
		// bounded C-strings; safe against arbitrary convar names walked from engine
		// memory because `try_probe_name` upstream already validated the pointer.
		[[nodiscard]] bool name_contains_ci( const char* haystack, const char* needle ) noexcept
		{
			if ( !haystack || !needle )
			{
				return false;
			}
			for ( std::size_t i = 0; haystack[ i ]; ++i )
			{
				std::size_t j = 0;
				while ( needle[ j ] && haystack[ i + j ]
					&& std::tolower( static_cast<unsigned char>( haystack[ i + j ] ) )
					   == std::tolower( static_cast<unsigned char>( needle[ j ] ) ) )
				{
					++j;
				}
				if ( !needle[ j ] )
				{
					return true;
				}
			}
			return false;
		}

		// Nomes que casam "shadow"/"csm"/"ssao"/"occlusion"/"lightmap" mas NÃO têm a
		// ver com iluminação do mundo (log 10/08 mostrou vazamento: UI text-shadow,
		// áudio occlusion, flashlight, HUD highlights). Ficar de fora do walker
		// libera slots do cap pra hits reais e evita side-effects em UI/áudio.
		[[nodiscard]] bool is_shadow_convar_blocklist( const char* name ) noexcept
		{
			if ( !name )
			{
				return true;
			}
			for ( std::size_t i = 0; name[ i ]; ++i )
			{
				// prefixos ruins conhecidos
				if ( ( i == 0 ) && (
					std::strncmp( name + i, "panorama_", 9 ) == 0
					|| std::strncmp( name + i, "snd_", 4 ) == 0
					|| std::strncmp( name + i, "phys_", 5 ) == 0
					|| std::strncmp( name + i, "demo_", 5 ) == 0 ) )
				{
					return true;
				}
			}
			// substrings ruins em qualquer posição
			for ( const char* bad : { "flashlight", "highlight", "muzzle", "flicker",
				"lightmap_size", "lightmap_set", "lightmap_bicubic", "debug", "visualize",
				// 11/08: matavam a luz do viewmodel (arma/faca preta):
				"viewmodel", "microshadow", "videocfg", "pushback",
				"cameraoverride", "globallight", "icon_csm", "smoke_shadow" } )
			{
				if ( name_contains_ci( name, bad ) )
				{
					return true;
				}
			}
			return false;
		}

	} // namespace

	void removals::apply_fullbright( bool want )
	{
		if ( want == this->m_fullbright_active )
		{
			return;
		}

		if ( want )
		{
			// Walk the entire engine convar container and grab everything whose name
			// contains "csm" or "shadow" — the curated list missed several on this
			// build, and names shift between updates. Same iteration shape as
			// engine_cvar.cpp::unlock_all so validated safe.
			const auto engine_cvar = addresses::globals::cvar;
			if ( !engine_cvar )
			{
				logging::console::print( xs( "[fullbright] convar interface null" ) );
				return;
			}

			this->m_shadow_saved_count = 0;
			int scanned = 0;
			int matched = 0;

			constexpr std::uint16_t invalid_index = static_cast<std::uint16_t>( -1 );
			constexpr std::uint16_t capacity_mask = 0x7FFF;
			const auto capacity = static_cast<std::uint16_t>(
				engine_cvar->m_allocation_count & capacity_mask );

			if ( engine_cvar->m_container && capacity > 0 )
			{
				auto current = engine_cvar->m_head;
				for ( std::size_t visited = 0; current != invalid_index && visited < capacity; ++visited )
				{
					if ( current >= capacity )
					{
						break;
					}

					const auto entry = memory::safe_read<interfaces::c_engine_cvar::cvar_container_t>(
						reinterpret_cast<std::uintptr_t>( engine_cvar->m_container )
						+ current * sizeof( interfaces::c_engine_cvar::cvar_container_t ) );
					if ( !entry )
					{
						break;
					}

					if ( entry->m_cvar )
					{
						++scanned;
						const auto name_ptr = memory::safe_read<const char*>(
							reinterpret_cast<std::uintptr_t>( entry->m_cvar )
							+ offsetof( c_convar, m_name ) );
						const auto name = name_ptr ? *name_ptr : nullptr;

						if ( !name )
						{
							current = entry->m_next_index;
							continue;
						}

						// Diag desativado — pesquisou os candidatos no log 10/08 e ja
						// promoveu os bons pra k_explicit_targets. Reativar caso Valve
						// renomeie convars: descomentar o if abaixo e ligar fullbright
						// uma vez pra dumpar tudo com "light"/"bright" no nome.
						//
						// if ( name_contains_ci( name, "light" ) || name_contains_ci( name, "bright" ) )
						// {
						//     logging::console::print(
						//         xs( "[fullbright/diag] candidate {} = {}" ),
						//         name, entry->m_cvar->m_value.i32 );
						// }

						if ( ( name_contains_ci( name, "csm" )
							|| name_contains_ci( name, "shadow" )
							|| name_contains_ci( name, "ssao" )
							|| name_contains_ci( name, "occlusion" )
							|| name_contains_ci( name, "lightmap" ) )
							&& !is_shadow_convar_blocklist( name )
							&& this->m_shadow_saved_count < k_max_shadow_cvars )
						{
							auto& saved = this->m_shadow_saved[ this->m_shadow_saved_count++ ];
							saved.cvar = entry->m_cvar;
							saved.original = entry->m_cvar->m_value.i32;
							// Bools alias i32 low byte via cvvalue_t union.
							entry->m_cvar->m_value.i32 = 0;
							++matched;

							logging::console::print( xs( "[fullbright] zeroed {} (was {})" ), name, saved.original );
						}
					}

					current = entry->m_next_index;
				}
			}

			// Post-walker: convars que precisam de valor NÃO-zero pra ativar
			// fullbright de verdade (baked lightmap + normal maps + specular).
			// Se resolverem, salva original e força valor alvo. Se não estiverem
			// nessa build de CS2, silenciosamente pula.
			struct explicit_set
			{
				const char* name;
				int target;
			};
			static constexpr explicit_set k_explicit_targets[] = {
				// ⭐ confirmados EXISTIREM na build 10/08 pelo log — MANTIDOS:
				{ "sc_disable_baked_lighting", 1 },   // MATA baked lightmap (o principal)
				{ "sc_disable_spotlight_shadows", 1 },
				{ "r_grass_vertex_lighting", 0 },
				// NOTA 11/08: vis_sunlight_enable, lb_enable_sunlight,
				// lb_enable_stationary_lights REMOVIDOS — deixavam a faca/arma
				// PRETAS porque o viewmodel é iluminado pelo sol direto.
				// sc_disable_baked_lighting sozinho já mata a sombra assada no chão
				// (que é o que o user quer) sem tocar no sol.
				// candidatos legacy (podem não existir; skip silencioso)
				{ "mat_fullbright", 1 },
				{ "r_fullbright", 1 },
				{ "mat_force_fullbright", 1 },
				{ "sv_fullbright", 1 },
				{ "mat_normalmaps", 0 },
				{ "mat_specular", 0 },
				{ "r_drawspecular", 0 },
				{ "r_shadowmaps", 0 },
				{ "mat_disable_lightmaps", 1 },
				{ "r_lightmap", 0 },
				{ "r_drawlightmaps", 0 },
			};

			int forced = 0;
			for ( const auto& target : k_explicit_targets )
			{
				if ( this->m_shadow_saved_count >= k_max_shadow_cvars )
				{
					break;
				}
				const auto cvar = engine_cvar->find( fnv1a::runtime_hash( target.name ) );
				if ( !cvar )
				{
					continue;
				}
				// Skip se já salvamos essa cvar no walker (evita restaurar 2x com valor errado).
				bool already = false;
				for ( std::size_t i = 0; i < this->m_shadow_saved_count; ++i )
				{
					if ( this->m_shadow_saved[ i ].cvar == cvar )
					{
						already = true;
						break;
					}
				}
				if ( already )
				{
					continue;
				}

				auto& saved = this->m_shadow_saved[ this->m_shadow_saved_count++ ];
				saved.cvar = cvar;
				saved.original = cvar->m_value.i32;
				cvar->m_value.i32 = target.target;
				++forced;
				logging::console::print(
					xs( "[fullbright] forced {}={} (was {})" ),
					target.name, target.target, saved.original );
			}

			logging::console::print(
				xs( "[fullbright] active; scanned={} matched={} forced={} saved={}" ),
				scanned, matched, forced, this->m_shadow_saved_count );

			// Baked lightmap não sai por convar — lava visualmente forçando
			// world_color branco + lighting max + gamma alto. Salva o que já estava
			// pra restaurar quando desligar.
			auto& scn = settings::g_world.m_scene;
			if ( !this->m_scene_boost_saved.taken )
			{
				this->m_scene_boost_saved.world_setting = scn.world_setting.value;
				this->m_scene_boost_saved.world_color = scn.world_color.value.val;
				this->m_scene_boost_saved.lighting = scn.lighting.value;
				this->m_scene_boost_saved.lighting_color = scn.lighting_color.value.val;
				this->m_scene_boost_saved.lighting_intensity = scn.lighting_intensity.value;
				this->m_scene_boost_saved.gamma = scn.gamma.value;
				this->m_scene_boost_saved.gamma_value = scn.gamma_value.value;
				this->m_scene_boost_saved.taken = true;
			}

			scn.world_setting.value = true;
			scn.world_color.value = xdraw::color{ 255, 255, 255, 255 };
			scn.lighting.value = true;
			scn.lighting_color.value = xdraw::color{ 255, 255, 255, 255 };
			scn.lighting_intensity.value = 2.0f;
			scn.gamma.value = true;
			scn.gamma_value.value = 2.5f;

			logging::console::print( xs( "[fullbright] ambient boost applied (world+lighting+gamma)" ) );
			this->m_fullbright_active = true;
		}
		else
		{
			for ( std::size_t i = 0; i < this->m_shadow_saved_count; ++i )
			{
				auto& saved = this->m_shadow_saved[ i ];
				if ( saved.cvar )
				{
					saved.cvar->m_value.i32 = saved.original;
				}
				saved = {};
			}
			this->m_shadow_saved_count = 0;

			// Devolve os toggles de cena que tomamos emprestado.
			if ( this->m_scene_boost_saved.taken )
			{
				auto& scn = settings::g_world.m_scene;
				scn.world_setting.value = this->m_scene_boost_saved.world_setting;
				scn.world_color.value = xdraw::color{ this->m_scene_boost_saved.world_color };
				scn.lighting.value = this->m_scene_boost_saved.lighting;
				scn.lighting_color.value = xdraw::color{ this->m_scene_boost_saved.lighting_color };
				scn.lighting_intensity.value = this->m_scene_boost_saved.lighting_intensity;
				scn.gamma.value = this->m_scene_boost_saved.gamma;
				scn.gamma_value.value = this->m_scene_boost_saved.gamma_value;
				this->m_scene_boost_saved = {};
			}

			this->m_fullbright_active = false;
			logging::console::print( xs( "[fullbright] restored" ) );
		}
	}

    void removals::apply_decals(bool want)
    {
        static constexpr const char* names[]{"r_csgo_render_decals", "r_csgo_render_decals_on_translucent"};
        for (std::size_t i = 0; i < this->m_decal_saved.size(); ++i) {
            auto& saved = this->m_decal_saved[i];
            if (!want) {
                if (saved.cvar) saved.cvar->m_value.i1 = saved.original;
                saved = {};
                continue;
            }
            if (!saved.cvar && addresses::globals::cvar) {
                if (auto* cvar = addresses::globals::cvar->find(fnv1a::runtime_hash(names[i])))
                    saved = {cvar, cvar->m_value.i1};
            }
            // Keep native decal objects alive; only disable their draw controls.
            if (saved.cvar) saved.cvar->m_value.i1 = false;
        }
    }

    void removals::on_frame_stage_notify()
    {
        const auto& cfg = settings::g_misc.m_removals;
        // Fullbright de verdade = atributo da view (hooks::cheat::view_ambient_copy).
        // As cvars so entram se esse caminho nao instalou.
        this->apply_fullbright(cfg.fullbright.value && !hooks::cheat::fullbright_ready());
        // performance mode reusa este caminho: um dono so do save/restore.
        this->apply_decals(cfg.decals.value || performance::decals_disabled());
    }

    bool removals::should_hide_viewmodel(std::uintptr_t entity, std::uint32_t type) const
    {
        const auto& cfg = settings::g_misc.m_removals;
        return detail::hide_viewmodel(entity, type, cfg.hands.value, cfg.weapon.value,
            [](std::uintptr_t child) -> std::pair<std::uintptr_t, std::uint32_t> {
                const auto node = memory::safe_read<std::uintptr_t>(child + SCHEMA("C_BaseEntity", "m_pGameSceneNode"_hash)).value_or(0);
                if (!node) return {};
                const auto parent = memory::safe_read<std::uintptr_t>(node + SCHEMA("CGameSceneNode", "m_pParent"_hash)).value_or(0);
                if (!parent) return {};
                const auto owner = memory::safe_read<std::uintptr_t>(parent + SCHEMA("CGameSceneNode", "m_pOwner"_hash)).value_or(0);
                if (!owner) return {};
                char name[128]{};
                if (!memory::safe_string(systems::g_entities.get_schema_name(owner), name, sizeof(name))) return {};
                return {owner, fnv1a::runtime_hash(name)};
            });
    }

	void removals::on_override_view( std::uintptr_t view_setup ) const
	{
		if ( !settings::g_misc.m_removals.recoil.value )
		{
			return;
		}

		const auto local = systems::g_local.get( );
		if ( !local.is_alive || systems::g_local.is_in_cinematic( ) || local.team < 2 )
		{
			return;
		}

		memory::write<math::vector3>( view_setup + 0x4b8, systems::g_input.get_view_angles( ) );
	}

} // namespace features::misc