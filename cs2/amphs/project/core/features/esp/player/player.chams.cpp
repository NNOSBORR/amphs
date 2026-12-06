#include <pch/pch.hpp>
#include <core/player_list.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/logging/logging.hpp>
#include <core/systems/systems.hpp>
#include <core/settings.hpp>
#include <core/features/features.hpp>
#include <core/features/preview/preview.hpp>
#include <core/features/preview/comparison.hpp>
#include <protection/game_addresses.hpp>
#include <protection/patterns.hpp>
#include "../primitive_buffer.hpp"
#include "../viewmodel_passes.hpp"
#include "../glove_passes.hpp"

namespace features::esp::player {

	namespace {
		// -1 = preview desligado. Escrito pelo menu (thread de render), lido no
		// generate_primitives (thread de render tambem), mas atomico por higiene.
		std::atomic_int g_preview_subtab{ -1 };
		// -1 = desligado. Escrito pelo editor de presets (visuals > materials).
		std::atomic_int g_preview_material{ -1 };
		std::atomic_uint32_t g_preview_color{ 0xFFFFFFFFu };
        std::mutex g_viewmodel_mutex;
        detail::viewmodel_prepass g_viewmodel_prepass;

        // Escopo de namespace, nao static de funcao: o build usa
        // /Zc:threadSafeInit- e generate_primitives roda em varias worker threads
        // do render, entao um static de funcao com init dinamico podia ser
        // construido duas vezes.
        std::mutex g_glove_log_mutex;
        std::unordered_set<std::uint32_t> g_glove_log_seen;
        std::atomic_bool g_glove_addon_logged{ false };

        // Conferencia da classificacao com skin de luva equipada: loga cada nome de
        // material novo UMA vez (cap de 64) pro amphs_init.log. Sem isto a unica
        // forma de saber por que a luva nao pintou e adivinhar.
        void log_glove_material_once(const char* name, bool glove) {
            const auto hash = fnv1a::runtime_hash(name);
            {
                std::lock_guard lock{g_glove_log_mutex};
                if (g_glove_log_seen.size() >= 64 || !g_glove_log_seen.insert(hash).second) return;
            }

            if (glove) logging::console::print(xs("[glove chams] {} -> luva"), name);
            else logging::console::print(xs("[glove chams] {} -> manga"), name);
        }

        bool read_material_name(std::uintptr_t material, char* out, std::size_t size) noexcept {
            __try {
                const auto source = memory::call_vfunc<const char*>(material, 0);
                return memory::safe_string(source, out, size);
            } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }

        bool is_glove_material(std::uintptr_t material) noexcept {
            if (!material) return false;
            char name[512]{};
            // Nome ilegivel conta como luva, pela mesma logica da allowlist: manga e
            // pele sao vmat de arquivo com nome legivel; quem escapa disso e o
            // material montado da skin.
            if (!read_material_name(material, name, sizeof(name))) return true;
            for (auto& c : name) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
            const auto glove = detail::glove_material_name(name);
            log_glove_material_once(name, glove);
            return glove;
        }

        // ── chams do charm (settings::g_changer.charm_chams) ─────────────────
        // RE neverwin (sub_1803C1070, classificador do chams dele): charm em 1a
        // pessoa = C_CS2HudModelAddon pendurado no C_CS2HudModelWeapon com modelo
        // "keychain" / "/kc_" (StatTrak e nametag sao addons do mesmo tipo na mesma
        // arma); 3a pessoa / painel de preview = entidade C_KeychainModule filha da
        // arma. A arma do HUD aponta pra arma do mundo no handle +0x520 (mesmo offset
        // do cosmetics::invalidate_hud_keychain e do skin_glow).
        constexpr std::ptrdiff_t k_hud_world_weapon{ 0x520 };
        std::atomic_uint g_charm_logged{ 0 };

        // primeiro ancestral com entidade (os nos de bone-merge no meio nao tem owner)
        std::uintptr_t charm_parent(std::uintptr_t entity, std::uint32_t& hash) {
            hash = 0;
            auto node = memory::safe_read<std::uintptr_t>(entity + SCHEMA("C_BaseEntity", "m_pGameSceneNode"_hash)).value_or(0);
            for (int guard = 0; node && guard < 8; ++guard) {
                node = memory::safe_read<std::uintptr_t>(node + SCHEMA("CGameSceneNode", "m_pParent"_hash)).value_or(0);
                if (!node) return 0;
                const auto owner = memory::safe_read<std::uintptr_t>(node + SCHEMA("CGameSceneNode", "m_pOwner"_hash)).value_or(0);
                if (!owner || owner < 0x10000 || owner == entity) continue;
                char name[128]{};
                if (!memory::safe_string(systems::g_entities.get_schema_name(owner), name, sizeof(name))) return 0;
                hash = fnv1a::runtime_hash(name);
                return owner;
            }
            return 0;
        }

        bool is_keychain_model(std::uintptr_t entity) {
            const auto node = memory::safe_read<std::uintptr_t>(entity + SCHEMA("C_BaseEntity", "m_pGameSceneNode"_hash)).value_or(0);
            if (!node) return false;
            const auto model = memory::safe_read<std::uintptr_t>(node + SCHEMA("CSkeletonInstance", "m_modelState"_hash)
                + SCHEMA("CModelState", "m_ModelName"_hash)).value_or(0);
            char name[260]{};
            if (!model || !memory::safe_string(reinterpret_cast<const char*>(model), name, sizeof(name))) return false;
            const std::string_view path{name};
            return path.find("keychain") != std::string_view::npos || path.find("/kc_") != std::string_view::npos;
        }

        // def da arma que carrega o charm; 0 = nao e charm ou nao e nosso (so a arma
        // do local e a do painel de preview do menu levam o chams do inventario)
        std::int16_t charm_weapon_def(std::uintptr_t entity, std::uint32_t hash, unsigned& kind) {
            std::uint32_t parent_hash{};
            const auto parent = charm_parent(entity, parent_hash);
            if (!parent) return 0;
            std::uintptr_t weapon{};
            if (hash == "C_CS2HudModelAddon"_hash) {
                if (parent_hash != "C_CS2HudModelWeapon"_hash || !is_keychain_model(entity)) return 0;
                const auto handle = memory::safe_read<std::uint32_t>(parent + k_hud_world_weapon).value_or(0xFFFFFFFFu);
                if (handle == 0xFFFFFFFFu) return 0;
                weapon = systems::g_entities.lookup(handle);
                kind = 1;
            } else {
                weapon = parent;
                kind = 2;
            }
            if (!weapon) return 0;
            if (weapon == features::preview::preview_weapon_entity()) {
                kind = 4;
            } else {
                const auto local = systems::g_local.get();
                const auto owner = memory::safe_read<std::uint32_t>(weapon + SCHEMA("C_BaseEntity", "m_hOwnerEntity"_hash)).value_or(0xFFFFFFFFu);
                if (!local.pawn || owner == 0xFFFFFFFFu || systems::g_entities.lookup(owner) != local.pawn) return 0;
            }
            const auto view = weapon + SCHEMA("C_EconEntity", "m_AttributeManager"_hash) + SCHEMA("C_AttributeContainer", "m_Item"_hash);
            return static_cast<std::int16_t>(memory::safe_read<std::uint16_t>(view + SCHEMA("C_EconItemView", "m_iItemDefinitionIndex"_hash)).value_or(0));
        }
	}

    void chams::clear_viewmodel_state() {
        std::lock_guard lock{g_viewmodel_mutex};g_viewmodel_prepass.clear();
    }

	void chams::set_preview_subtab( int subtab )
	{
		g_preview_subtab.store( subtab, std::memory_order_release );
	}

	void chams::set_preview_material( int cham_id, std::uint32_t rgba )
	{
		g_preview_color.store( rgba, std::memory_order_release );
		g_preview_material.store( cham_id, std::memory_order_release );
	}


	bool chams::on_generate_primitives( std::uintptr_t owner_entity, std::uint32_t owner_hash, std::uintptr_t scene_object, std::uintptr_t primitive_buffer, void( __fastcall* original_fn )( std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t ), std::uintptr_t a1, std::uintptr_t scene_view )
	{
		const auto is_player = owner_hash == "C_CSPlayerPawn"_hash;
		const auto is_arms = owner_hash == "C_CS2HudModelArms"_hash;
		const auto is_weapon = owner_hash == "C_CS2HudModelWeapon"_hash;
        // material glow da skin (changer/skin_glow): cada passe = a malha de novo com o material
        // do glow; draw-last com ordem fixa (blend escuro antes dos aditivos), igual o dissolve
        const auto emit_skin_glow = [&] {
            using glow_t=features::changer::skin_glow;
            glow_t::draw_pass passes[glow_t::k_max_passes]{};
            const auto count=features::changer::g_skin_glow.passes(owner_entity,passes,glow_t::k_max_passes);
            for(int i=0;i<count;++i) {
                const auto before=detail::read_primitive_buffer(primitive_buffer);
                if(!before)break;
                const auto start=before->count();
                original_fn(a1,scene_object,scene_view,primitive_buffer);
                const auto after=detail::read_primitive_buffer(primitive_buffer);
                if(!after || after->count()<=start)break;
                for(int p=start;p<after->count();++p)detail::replace_primitive(after->at(p),passes[i].material,passes[i].color);
                detail::prioritize_primitive_range(*after,start,true,passes[i].order);
            }
        };
        const auto apply_viewmodel = [&](const settings::esp::chams_config& cfg,bool arms) {
            const auto& gloves=settings::g_esp.m_viewmodel.gloves;
            const auto& gloves_overlay=settings::g_esp.m_viewmodel.gloves_overlay;
            // material glow da skin (changer/skin_glow): passes extras so na arma do HUD do local
            const bool skin_glow=!arms && is_weapon && features::changer::g_skin_glow.wants(owner_entity);
            const bool active=detail::viewmodel_active(cfg,(arms && (gloves.enabled.value || gloves_overlay.enabled.value)) || skin_glow);
            if(auto flags=memory::safe_read<std::uint8_t>(scene_object+0x78)) {
                if(auto owner=memory::safe_read<std::uint32_t>(scene_object+0xc0)) {
                    std::lock_guard lock{g_viewmodel_mutex};
                    const auto updated=g_viewmodel_prepass.update(scene_object,*owner,*flags,active);
                    if(updated!=*flags)(void)memory::safe_write(scene_object+0x78,updated);
                }
            }
            if(!active)return false;
            if(arms) {
                detail::glove_passes(primitive_buffer,cfg,gloves,gloves_overlay,
                    [&]{original_fn(a1,scene_object,scene_view,primitive_buffer);},
                    is_glove_material,[&](auto material,const auto& color,unsigned channel){return systems::materials::find_colored(material,color,scene_object,channel);});
                return true;
            }
            detail::viewmodel_passes(cfg,nullptr,
                [&](const auto& color,auto material){this->apply_layer(primitive_buffer,original_fn,a1,scene_object,scene_view,color,material);},
                [&](const auto& color,auto material){this->apply_overlay(primitive_buffer,original_fn,a1,scene_object,scene_view,color,material);},
                [&]{original_fn(a1,scene_object,scene_view,primitive_buffer);});
            if(skin_glow)emit_skin_glow();
            return true;
        };

		const auto is_local_attachment = [ & ]( std::uintptr_t view_pawn ) -> bool
			{
				const auto game_scene_node = memory::read<std::uintptr_t>( owner_entity + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );
				if ( !game_scene_node )
				{
					return false;
				}

				const auto parent_node = memory::read<std::uintptr_t>( game_scene_node + SCHEMA( "CGameSceneNode", "m_pParent"_hash ) );
				if ( !parent_node )
				{
					return false;
				}

				const auto parent_owner = memory::read<std::uintptr_t>( parent_node + SCHEMA( "CGameSceneNode", "m_pOwner"_hash ) );
				return parent_owner == view_pawn;
			};

		// A luva com item equipado pode nao ser mesh do modelo de arms: vem como
		// C_CS2HudModelAddon bone-merged no no de arms. Sobe a cadeia de parents e
		// deixa o primeiro ancestral com entidade decidir — o charm/keychain e o
		// mesmo tipo, mas pendura no no da ARMA (que por sua vez pendura em arms),
		// entao quem aparecer primeiro manda. Os nos intermediarios de bone-merge
		// nao tem owner, por isso o loop em vez de um unico parent.
		const auto is_glove_addon = [ & ]( ) -> bool
			{
				// safe_read na cadeia toda: sao ate 8 saltos por nos de bone-merge que
				// podem estar sendo recompostos noutra thread.
				auto node = memory::safe_read<std::uintptr_t>( owner_entity + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) ).value_or( 0 );

				for ( auto guard = 0; node && guard < 8; ++guard )
				{
					node = memory::safe_read<std::uintptr_t>( node + SCHEMA( "CGameSceneNode", "m_pParent"_hash ) ).value_or( 0 );
					if ( !node )
					{
						return false;
					}

					const auto node_owner = memory::safe_read<std::uintptr_t>( node + SCHEMA( "CGameSceneNode", "m_pOwner"_hash ) ).value_or( 0 );
					if ( !node_owner || node_owner < 0x10000 )
					{
						continue;
					}

					const auto hash = fnv1a::runtime_hash( systems::g_entities.get_schema_name( node_owner ) );

					if ( hash == "C_CS2HudModelWeapon"_hash )
					{
						return false;
					}

					if ( hash == "C_CS2HudModelArms"_hash )
					{
						return true;
					}
				}

				return false;
			};

		bool drew_backtrack = false;
		// Thermal "hot players": a camada primaria vira branca (luma 1 = quente no postfx).
		const bool thermal_hot = settings::g_world.m_scene.thermal.value && settings::g_world.m_scene.thermal_hot_players.value;
		const auto apply_config = [ & ]( const settings::esp::chams_config& cfg, std::uintptr_t target_scene_obj, bool draw_original = true, bool historical = false )
			{
				const bool foreground = drew_backtrack && target_scene_obj == scene_object && draw_original;
				const bool restore_visible = draw_original && !cfg.primary.enabled.value && cfg.secondary.enabled.value;
                const bool visible_wire = cfg.primary.enabled.value && settings::esp::to_visible_cham(cfg.primary.material.value) == settings::esp::cham_ids::wireframe;
                const bool ordered = restore_visible || visible_wire || (cfg.primary.enabled.value && cfg.secondary.enabled.value);
                const auto config_start = restore_visible ? detail::read_primitive_buffer(primitive_buffer) : std::nullopt;
                const auto restore_original_only = [&] {
                    if (config_start) {
                        (void)memory::safe_write(primitive_buffer + offsetof(detail::primitive_output_buffer,fixed_count),config_start->fixed_count);
                        (void)memory::safe_write(primitive_buffer + offsetof(detail::primitive_output_buffer,overflow_count),config_start->overflow_count);
                        original_fn(a1,target_scene_obj,scene_view,primitive_buffer);
                    }
                };
				const auto append = [&](auto emit, int layer) {
					const auto before = (foreground || historical || ordered) ? detail::read_primitive_buffer(primitive_buffer) : std::nullopt;
					emit();
					if(before) if(const auto after=detail::read_primitive_buffer(primitive_buffer))
						detail::prioritize_primitive_range(*after,before->count(),foreground || (ordered && !historical),(foreground?3:0)+layer);
				};
				if ( cfg.secondary.enabled.value )
				{
					append([&]{this->apply_layer( primitive_buffer, original_fn, a1, target_scene_obj, scene_view, cfg.secondary.color, settings::esp::to_occluded_cham( cfg.secondary.material.value ), historical );},0);
				}

				if ( cfg.primary.enabled.value )
				{
                    // Wireframe is the selected surface, not an overlay on a
                    // skin clone. Its triangle interiors must show the scene.
					append([&]{this->apply_layer( primitive_buffer, original_fn, a1, target_scene_obj, scene_view, thermal_hot ? xdraw::color{ 255, 255, 255, cfg.primary.color.value.a } : cfg.primary.color.value, settings::esp::to_visible_cham( cfg.primary.material.value ), historical );},1);
				}
				else if ( restore_visible )
				{
					// Ignore-Z covers the whole mesh. Re-cover only depth-visible pixels
					// with the original appearance. Queue the clone in the translucent
					// pass too: an ordinary opaque original would render BEFORE ignore-Z.
					// Keep depth testing against the world; do not restore the player prepass.
					bool restored = false;
                    append([&]{restored = this->apply_clone( primitive_buffer, original_fn, a1, target_scene_obj, scene_view, systems::materials::clone_type::translucent );},1);
                    // A failed restoration must not leave an exposed ignore-Z model.
                    if (!restored && config_start) {
                        restore_original_only();
                        return;
                    }
				}

				if ( draw_original && !cfg.primary.enabled.value && !cfg.secondary.enabled.value && cfg.overlay.enabled.value )
				{
					append([&]{original_fn( a1, target_scene_obj, scene_view, primitive_buffer );},1);
				}

				if ( cfg.overlay.enabled.value )
				{
					append([&]{this->apply_overlay( primitive_buffer, original_fn, a1, target_scene_obj, scene_view, cfg.overlay.color, settings::esp::to_visible_cham( cfg.overlay.material.value ), historical );},2);
				}
			};

		// ── modelo do preview do menu ────────────────────────────────────────
		// Ramo ADITIVO: sai daqui sem encostar em nenhum caminho de jogo. Casa por
		// ponteiro com o preview player que NOS criamos — o CS2 usa a mesma classe
		// no personagem do menu principal dele, e pintar aquele apareceria na tela.
		if ( owner_hash == "C_CSGO_PreviewPlayer"_hash )
		{
			// Diag (2026-11-02): o ramo do preview roda? Se esta linha NUNCA sai com
			// o preview de comparacao aberto = generate_primitives nao pega o preview
			// player animado (ver cs2-update). Throttle 500 ms, thread-safe.
			{
				static std::atomic<std::chrono::steady_clock::rep> last_branch_log{};
				const auto nb = std::chrono::steady_clock::now( );
				const auto pb = last_branch_log.load( std::memory_order_relaxed );
				if ( pb == 0 || nb - std::chrono::steady_clock::time_point{ std::chrono::steady_clock::duration{ pb } } > std::chrono::milliseconds{ 500 } )
				{
					last_branch_log.store( nb.time_since_epoch( ).count( ), std::memory_order_relaxed );
					logging::console::print( xs( "[preview] chams branch entity={:#x} subtab={} material={} side={}" ),
						owner_entity, g_preview_subtab.load( std::memory_order_acquire ),
						g_preview_material.load( std::memory_order_acquire ),
						features::preview::comparison_side( owner_entity ) );
				}
			}

			// Editor de presets: o preview mostra SO o preset selecionado, visivel
			// de um lado e o gemeo ignorez do outro (mesmo painel duplo do ESP).
			const auto preview_material = g_preview_material.load( std::memory_order_acquire );
			if ( preview_material >= 0 || preview_material == chams::k_preview_plain )
			{
				const auto comparison = features::preview::comparison_side( owner_entity );
				if ( comparison < 0 )
				{
					return false;
				}
				const auto model = features::preview::comparison_scene_object( owner_entity, scene_object );
				if ( !model )
				{
					return true;
				}
				if ( preview_material == chams::k_preview_plain )
				{
					original_fn( a1, model, scene_view, primitive_buffer );
					return true;
				}
				const auto id = static_cast< settings::esp::cham_ids >( preview_material );
				const auto color = xdraw::color{ g_preview_color.load( std::memory_order_acquire ) };
				this->apply_layer( primitive_buffer, original_fn, a1, model, scene_view, color,
					comparison == 0 ? settings::esp::to_occluded_cham( id ) : settings::esp::to_visible_cham( id ) );
				return true;
			}

			const auto subtab = g_preview_subtab.load( std::memory_order_acquire );
			if ( subtab < 0 )
			{
				return false;
			}

			const auto comparison = features::preview::comparison_side( owner_entity );
			if ( comparison < 0 && owner_entity != features::preview::preview_player_entity( ) )
			{
				return false;
			}

			const auto& cfg = ( subtab == 0 )
				? settings::g_esp.m_player.m_chams.enemy
				: settings::g_esp.m_player.m_chams.team;

			if ( comparison >= 0 )
			{
				// Generate BOTH sides from the same animated native render object.
				// The hidden panel supplies only its view/RT, never its own pose.
				const auto model = features::preview::comparison_scene_object(owner_entity, scene_object);
				if (!model) return true; // Pair is still warming up; never show mismatched poses.
				features::preview::comparison_passes( comparison, cfg,
					[&](const auto& layer, bool hidden) {
						this->apply_layer(primitive_buffer, original_fn, a1, model, scene_view,
							layer.color, hidden ? settings::esp::to_occluded_cham(layer.material.value)
							: settings::esp::to_visible_cham(layer.material.value));
					},
					[&](const auto& layer) { this->apply_overlay(primitive_buffer, original_fn, a1,
						model, scene_view, layer.color, settings::esp::to_visible_cham(layer.material.value)); },
					[&] { original_fn(a1, model, scene_view, primitive_buffer); });
				return true;
			}

			if ( !cfg.any( ) )
			{
				return false;
			}

			apply_config( cfg, scene_object );
			return true;
		}

		// Chams do charm (popup "Charm" do inventario): por arma, so no charm da arma
		// do local (1a e 3a pessoa) e no do painel de preview. Antes da luva: o addon
		// do charm nunca e luva, e sem material configurado o caminho cai pra baixo.
		if ( ( owner_hash == "C_CS2HudModelAddon"_hash || owner_hash == "C_KeychainModule"_hash ) && settings::g_changer.charm_chams.any( ) )
		{
			unsigned kind{};
			if ( const auto def = charm_weapon_def( owner_entity, owner_hash, kind ); def > 0 )
			{
				const auto charm = settings::g_changer.charm_chams.get( def );
				if ( charm.active( ) )
				{
					if ( !( g_charm_logged.fetch_or( kind, std::memory_order_acq_rel ) & kind ) )
					{
						logging::console::print( xs( "[charm chams] {} def={} model={} overlay={}" ),
							kind == 1 ? "hud" : kind == 2 ? "world" : "preview", def, charm.model, charm.overlay );
					}

					using cham = settings::esp::cham_ids;
					if ( charm.model != settings::changer::charm_cham::k_off )
					{
						this->apply_layer( primitive_buffer, original_fn, a1, scene_object, scene_view,
							xdraw::color{ charm.model_color }, settings::esp::to_visible_cham( static_cast< cham >( charm.model ) ) );
					}
					else
					{
						original_fn( a1, scene_object, scene_view, primitive_buffer );
					}

					if ( charm.overlay != settings::changer::charm_cham::k_off )
					{
						this->apply_overlay( primitive_buffer, original_fn, a1, scene_object, scene_view,
							xdraw::color{ charm.overlay_color }, settings::esp::to_visible_cham( static_cast< cham >( charm.overlay ) ) );
					}

					return true;
				}
			}
		}

		if ( owner_hash == "C_CS2HudModelAddon"_hash )
		{
			const auto& gloves = settings::g_esp.m_viewmodel.gloves;
			const auto& gloves_overlay = settings::g_esp.m_viewmodel.gloves_overlay;

			if ( ( !gloves.enabled.value && !gloves_overlay.enabled.value ) || !is_glove_addon( ) )
			{
				return false;
			}

			if ( !g_glove_addon_logged.exchange( true, std::memory_order_acq_rel ) )
			{
				logging::console::print( xs( "[glove chams] luva como addon proprio (entidade separada do modelo de arms)" ) );
			}

			// Aqui o objeto inteiro e luva — nao tem manga pra separar, entao as duas
			// layers vao direto.
			//
			// NAO montar uma settings::esp::chams_config local pra reusar o
			// apply_config: o ctor de xui::setting chama binds::register_setting(this)
			// e NADA desregistra (nao existe ~setting). Uma config temporaria registra
			// 4 ponteiros de stack no registry global e some — o binds::process
			// seguinte anda em memoria morta. Foi o crash de 2026-09-17 20:59.
			if ( gloves.enabled.value )
			{
				this->apply_layer( primitive_buffer, original_fn, a1, scene_object, scene_view,
					gloves.color, settings::esp::to_visible_cham( gloves.material.value ) );
			}
			else
			{
				original_fn( a1, scene_object, scene_view, primitive_buffer );
			}

			if ( gloves_overlay.enabled.value )
			{
				this->apply_overlay( primitive_buffer, original_fn, a1, scene_object, scene_view,
					gloves_overlay.color, settings::esp::to_visible_cham( gloves_overlay.material.value ) );
			}

			return true;
		}

		// material glow no painel de preview do menu (editor de skin): a entidade e a arma do
		// painel (classe real da arma), casada por ponteiro em skin_glow
		if ( !is_player && !is_arms && !is_weapon && features::changer::g_skin_glow.wants( owner_entity ) )
		{
			original_fn( a1, scene_object, scene_view, primitive_buffer );
			emit_skin_glow( );
			return true;
		}

		if ( !is_player && !is_arms && !is_weapon )
		{
			if ( !settings::g_misc.m_camera.external_view( ) || !is_local_attachment( systems::g_local.get( ).view_pawn( ) ) )
			{
				return false;
			}

            return apply_viewmodel(settings::g_esp.m_viewmodel.weapon,false);
		}

		if ( is_arms || is_weapon )
		{
			const auto& cfg = is_arms ? settings::g_esp.m_viewmodel.arms : settings::g_esp.m_viewmodel.weapon;
            return apply_viewmodel(cfg,is_arms);
		}

		const auto local = systems::g_local.get( );
		if(player_list::hidden_pawn(owner_entity)) return false;
		const auto& chams_cfg = settings::g_esp.m_player.m_chams;

		const auto team = memory::read<int>( owner_entity + SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) );
		const auto health = memory::read<int>( owner_entity + SCHEMA( "C_BaseEntity", "m_iHealth"_hash ) );

		const auto is_other_team = local.is_this_other_team( team );
		const auto is_local = owner_entity == local.view_pawn( );
		const auto is_dead = health <= 0;

		if ( is_player && is_other_team && !is_dead && chams_cfg.backtrack.any( ) )
		{
			if ( const auto* poses = this->m_backtrack.get_objects( owner_entity ) )
			{
				for ( std::size_t i = 0; i < poses->size( ); ++i )
				{
					const auto& pose = ( *poses )[ i ];
					if ( !pose.scene_object || !pose.active )
						continue;
					auto faded_cfg = chams_cfg.backtrack;
					if ( chams_cfg.backtrack_trail.value && chams_cfg.backtrack_trail_fade.value )
					{
						const auto alpha = 1.0f - 0.8f * static_cast<float>( i ) / std::max( 1.0f, static_cast<float>( poses->size( ) - 1 ) );
						for ( auto* layer : { &faded_cfg.primary, &faded_cfg.secondary, &faded_cfg.overlay } )
							layer->color.value.a = static_cast<std::uint8_t>( layer->color.value.a * alpha );
					}
					const auto before = detail::read_primitive_buffer( primitive_buffer );
					const auto prev_count = before ? before->count() : -1;
					apply_config( faded_cfg, pose.scene_object, false, true );
					const auto after = detail::read_primitive_buffer( primitive_buffer );
					const auto new_count = after ? after->count() : -1;
					if ( after && prev_count >= 0 && new_count > prev_count ) {
						detail::prioritize_primitive_range(*after,prev_count,false);
						drew_backtrack = true;
					}
				}
			}
		}
		if (is_player && is_other_team && chams_cfg.onshot.any ()) {
			if (this->m_onshot.has_active (owner_entity)) {
				const auto os_obj = this->m_onshot.get_scene_object (owner_entity);
				if (os_obj) {
					const auto& ocfg = chams_cfg.onshot;

					const auto alpha = this->m_onshot.get_alpha (owner_entity);
					const auto fade = [alpha] (xdraw::color c) -> xdraw::color {
						c.a = static_cast<std::uint8_t>(c.a * alpha);
						return c;
					};

					auto faded_cfg = ocfg;

					if (faded_cfg.primary.enabled.value)
						faded_cfg.primary.color.value = fade (faded_cfg.primary.color.value);

					if (faded_cfg.secondary.enabled.value)
						faded_cfg.secondary.color.value = fade (faded_cfg.secondary.color.value);

					if (faded_cfg.overlay.enabled.value)
						faded_cfg.overlay.color.value = fade (faded_cfg.overlay.color.value);

					const auto before = detail::read_primitive_buffer( primitive_buffer );
					const auto prev_count = before ? before->count() : -1;

					apply_config (faded_cfg, os_obj, false);

					const auto after = detail::read_primitive_buffer( primitive_buffer );
					const auto new_count = after ? after->count() : -1;
					if ( after && prev_count >= 0 && new_count > prev_count ) {
						for (auto i = prev_count; i < new_count; ++i)
							detail::mark_primitive_last( after->at( i ) );
					}
				}
			}
		}

		const settings::esp::chams_config* target{ nullptr };

		if ( is_dead )
		{
			if ( is_local )
			{
				target = &chams_cfg.local_ragdoll;
			}
			else if ( is_other_team )
			{
				target = &chams_cfg.enemy_ragdoll;
			}
			else
			{
				target = &chams_cfg.team_ragdoll;
			}
		}
		else
		{
			if ( is_local )
			{
				target = &chams_cfg.local;
			}
			else if ( is_other_team )
			{
				target = &chams_cfg.enemy;
			}
			else
			{
				target = &chams_cfg.team;
			}
		}

		// Bit 3 of the scene-object layer mask keys the depth-prepass/shadow views; clearing
		// it while chams are active is what makes the translucent visible layer per-pixel.
		// Restore it when chams turn off so the prepass/shadow come back without waiting
		// for the scene object to be recreated.
		const auto set_prepass_bit = [ & ]( bool enable )
			{
				const auto flags = memory::safe_read<std::uint8_t>( scene_object + 0x78 );
				if ( !flags )
				{
					return;
				}

				const auto updated = enable
					? static_cast<std::uint8_t>( *flags | ( 1u << 3 ) )
					: static_cast<std::uint8_t>( *flags & ~( 1u << 3 ) );

				if ( updated != *flags )
				{
					(void) memory::safe_write<std::uint8_t>( scene_object + 0x78, updated );
				}
			};

		// ── dissolve on death ────────────────────────────────────────────────
		// Enquanto dura, substitui o ragdoll chams inteiro (as layers do ragdoll
		// nao desenham). Terminado: some (hide) ou volta pro caminho normal.
		if ( is_player && !is_dead )
		{
			if ( !this->m_dissolve.empty( ) )
			{
				this->m_dissolve.forget( owner_entity );
			}
		}
		else if ( is_player && is_dead )
		{
			const auto& ds_cfg = is_local ? chams_cfg.local_dissolve : ( is_other_team ? chams_cfg.enemy_dissolve : chams_cfg.team_dissolve );
			if ( ds_cfg.enabled.value )
			{
				const auto duration = std::clamp( chams_cfg.dissolve_duration.value, 0.5f, 5.0f );
				const auto t = this->m_dissolve.progress( owner_entity, duration );
				if ( t >= 1.0f )
				{
					if ( chams_cfg.dissolve_hide.value )
					{
						// queimou tudo: nenhuma primitiva (nem sombra/prepass)
						set_prepass_bit( false );
						return true;
					}
				}
				else
				{
					const auto edge_width = std::clamp( chams_cfg.dissolve_edge.value, 0.01f, 0.3f );
					const auto noise_scale = std::clamp( chams_cfg.dissolve_scale.value, 0.5f, 8.0f );
					// sem primary layer no ragdoll: corpo na cor do dissolve,
					// escurecida (carvao), em vez de branco/prateado. As cores vao
					// gravadas no material (pool por alvo); a cor por-primitiva
					// fica branca — o csgo_complex nao a consome.
					const auto& burn = ds_cfg.color.value;
					const auto body_color = ( target && target->primary.enabled.value )
						? target->primary.color.value
						: xdraw::color{ static_cast< std::uint8_t >( burn.r * 0.55f ), static_cast< std::uint8_t >( burn.g * 0.55f ), static_cast< std::uint8_t >( burn.b * 0.55f ), 255 };
					const auto ds_slot = is_local ? 2 : ( is_other_team ? 0 : 1 );
					const auto body = systems::materials::find_dissolve( ds_slot, false, t, noise_scale, body_color, burn );
					const auto edge = systems::materials::find_dissolve( ds_slot, true, std::max( t - edge_width, 0.0f ), noise_scale, body_color, burn );
					if ( body && edge )
					{
						// prepass fora: a depth do prepass (mesh inteiro) deixaria buraco
						// preto onde o alpha test descarta
						set_prepass_bit( false );
						constexpr xdraw::color white{ 255, 255, 255, 255 };
						this->apply_dissolve_pass( primitive_buffer, original_fn, a1, scene_object, scene_view, white, edge, 0 );
						this->apply_dissolve_pass( primitive_buffer, original_fn, a1, scene_object, scene_view, white, body, 1 );
						return true;
					}
					// textura/pool indisponivel: ragdoll chams normal
				}
			}
		}

		if ( !target )
		{
			set_prepass_bit( true );
			return false;
		}

		if ( !target->primary.enabled.value && !target->secondary.enabled.value && !target->overlay.enabled.value )
		{
			set_prepass_bit( true );
			return false;
		}

		set_prepass_bit( false );

		// Render through walls: grava o scene object REAL deste pawn — valida a
		// navegacao do render component do force_pvs_render e e' o fallback dela.
		if ( is_player && !is_local && !is_dead &&
			( is_other_team ? chams_cfg.enemy_through_walls.value : chams_cfg.team_through_walls.value ) )
			this->record_pvs( owner_entity, scene_object );

		if ( is_local )
		{
			if ( misc::g_other.is_alpha_changed( ) )
			{
				this->apply_clone( primitive_buffer, original_fn, a1, scene_object, scene_view, systems::materials::clone_type::translucent );

				if ( target->overlay.enabled.value )
				{
					this->apply_overlay( primitive_buffer, original_fn, a1, scene_object, scene_view, target->overlay.color, target->overlay.material );
				}
			}
			else
			{
				apply_config( *target, scene_object );
			}

			return true;
		}

		apply_config( *target, scene_object );
		return true;
	}

	void chams::on_sort_primitives( std::uintptr_t entries, std::uint32_t count )
	{
		if ( !count || !entries || count > ( 1u << 20 ) )
		{
			return;
		}

		const auto total = static_cast< int >( count );
		if ( total <= 1 )
		{
			return;
		}

        bool saw_overlay=false,needs_sort=false;
        std::int32_t previous_order=INT32_MIN;
        for(int i=0;i<total;++i) {
            const auto address=entries+static_cast<std::size_t>(i)*detail::primitive_size;
            const auto flags=memory::safe_read<std::uint16_t>(address+detail::primitive_flags_offset);
            if(!flags)return;
            if(*flags&detail::primitive_draw_last) {
                const auto order=memory::safe_read<std::int32_t>(address+detail::primitive_draw_order_offset);
                if(!order)return;
                if(saw_overlay && *order<previous_order){needs_sort=true;break;}
                saw_overlay=true;previous_order=*order;
            } else if(saw_overlay){needs_sort=true;break;}
        }
        if(!needs_sort)return;

		std::vector<detail::mesh_primitive> sorted;
		sorted.reserve( total );

		for ( auto i = 0; i < total; ++i )
		{
			const auto primitive = memory::safe_read<detail::mesh_primitive>(
				entries + static_cast<std::size_t>( i ) * detail::primitive_size );
			if ( !primitive ) {
				return;
			}

			sorted.push_back( *primitive );
		}

		const auto overlay_begin = std::stable_partition(
			sorted.begin(), sorted.end(), []( const auto& primitive ) {
                // Ordering belongs to this pass, not every past use of its material.
				return (primitive.flags & detail::primitive_draw_last) == 0;
			} );
        // The opaque native comparator considers two draw-last entries equal;
        // the transparent comparator considers draw_order first. Repair both
        // results, even when EVERY primitive is draw-last. A partition alone
        // leaves camera-dependent material/bot order inside this group.
        std::stable_sort(overlay_begin,sorted.end(),[](const auto& a,const auto& b){
            return a.draw_order<b.draw_order;
        });

		for ( auto i = 0; i < total; ++i )
		{
			if ( !memory::safe_write<detail::mesh_primitive>(
					entries + static_cast<std::size_t>( i ) * detail::primitive_size,
					sorted[ i ] ) ) {
				return;
			}
		}
	}

	void chams::record_pvs( std::uintptr_t pawn, std::uintptr_t scene_object )
	{
		if ( !pawn || !scene_object )
			return;
		std::lock_guard lock{ this->m_pvs_mtx };
		this->m_pvs_objects[ pawn ] = scene_object;
	}

	void chams::clear_pvs( )
	{
		std::lock_guard lock{ this->m_pvs_mtx };
		this->m_pvs_objects.clear( );
	}

	namespace pvs_detail
	{
		constexpr std::uintptr_t k_flags_offset = 0x78;
		constexpr std::uint8_t k_cull_bit = 1u << 3;
		constexpr int k_max_scene_objects = 16;
		constexpr std::uint32_t k_identity_dormant = 0x80;

		// Navegacao do render component: 0 = ainda nao conferida contra um scene
		// object real do generate_primitives, 1 = conferida (vale pra todo pawn,
		// inclusive nunca visto), -1 = nunca bateu (layout mudou) -> so fallback.
		int g_nav_state = 0;
		int g_nav_checks = 0;
		bool g_logged_offsets = false;

		[[nodiscard]] bool canonical( std::uintptr_t p )
		{
			return p - 0x10000ull <= 0x7FFFFFFEFFFEull;
		}

		// neverwin sub_1803C2230: pawn -> m_pRenderComponent -> CUtlVector 24 bytes
		// antes de CRenderComponent::m_bIsRenderingWithViewModels (count +0,
		// data +8) -> data[i] -> +32 = scene object.
		int collect( std::uintptr_t pawn, std::array<std::uintptr_t, k_max_scene_objects>& out )
		{
			const auto rc_off = SCHEMA( "C_BaseEntity", "m_pRenderComponent"_hash );
			const auto rwv_off = SCHEMA( "CRenderComponent", "m_bIsRenderingWithViewModels"_hash );
			if ( rc_off <= 0 || rwv_off <= 24 )
				return 0;

			const auto rc = memory::safe_read<std::uintptr_t>( pawn + rc_off ).value_or( 0 );
			if ( !canonical( rc ) )
				return 0;

			const auto vec = rc + static_cast<std::uintptr_t>( rwv_off - 24 );
			const auto count = memory::safe_read<int>( vec ).value_or( 0 );
			const auto data = memory::safe_read<std::uintptr_t>( vec + 8 ).value_or( 0 );
			if ( count <= 0 || count > 256 || !canonical( data ) )
				return 0;

			int n = 0;
			for ( int i = 0; i < std::min( count, k_max_scene_objects ); ++i )
			{
				const auto entry = memory::safe_read<std::uintptr_t>( data + static_cast<std::uintptr_t>( i ) * 8 ).value_or( 0 );
				if ( !canonical( entry ) )
					continue;
				const auto scene_object = memory::safe_read<std::uintptr_t>( entry + 32 ).value_or( 0 );
				if ( canonical( scene_object ) )
					out[ n++ ] = scene_object;
			}
			return n;
		}

		[[nodiscard]] bool is_dormant( std::uintptr_t pawn )
		{
			const auto flags_off = SCHEMA( "CEntityIdentity", "m_flags"_hash );
			const auto identity = memory::safe_read<std::uintptr_t>( pawn + 0x10 ).value_or( 0 );
			if ( flags_off <= 0 || !canonical( identity ) )
				return false;
			return ( memory::safe_read<std::uint32_t>( identity + flags_off ).value_or( 0 ) & k_identity_dormant ) != 0;
		}

		void clear_cull( std::uintptr_t scene_object, std::uint8_t flags )
		{
			if ( flags & k_cull_bit )
				(void) memory::safe_write<std::uint8_t>( scene_object + k_flags_offset, static_cast<std::uint8_t>( flags & ~k_cull_bit ) );
		}
	}

	// Porte do sub_1803C2230 da neverwin: todo frame (FSN stage 7 e 12, depois do
	// original, antes das views) limpa o PVS cull nos scene objects do render
	// component de cada pawn vivo/nao dormente do lado ligado. O motor passa a
	// submeter o pawn mesmo oculto e o ignorez do chams desenha no mapa todo.
	// Sem draw extra: 1 byte por scene object por frame.
	void chams::force_pvs_render( )
	{
		const auto& cfg = settings::g_esp.m_player.m_chams;
		const bool enemies = cfg.enemy_through_walls.value && cfg.enemy.any( );
		const bool team = cfg.team_through_walls.value && cfg.team.any( );
		if ( !enemies && !team )
		{
			this->clear_pvs( );
			return;
		}

		const auto local = systems::g_local.get( );
		if ( !local.is_valid( ) )
		{
			this->clear_pvs( );
			return;
		}

		if ( !pvs_detail::g_logged_offsets )
		{
			pvs_detail::g_logged_offsets = true;
			logging::console::print( xs( "[chams] through walls | render component 0x{:x}, scene objects 0x{:x}, identity flags 0x{:x}" ),
				SCHEMA( "C_BaseEntity", "m_pRenderComponent"_hash ),
				SCHEMA( "CRenderComponent", "m_bIsRenderingWithViewModels"_hash ) - 24,
				SCHEMA( "CEntityIdentity", "m_flags"_hash ) );
		}

		std::vector<std::uintptr_t> pawns;
		for ( const auto& p : systems::g_entities.get_by_type( systems::entities::type::player ) )
		{
			if ( !p.ptr || p.ptr == local.controller ||
				!memory::read<bool>( p.ptr + SCHEMA( "CCSPlayerController", "m_bPawnIsAlive"_hash ) ) )
				continue;
			const auto handle = memory::read<std::uint32_t>( p.ptr + SCHEMA( "CBasePlayerController", "m_hPawn"_hash ) );
			const auto pawn = systems::g_entities.lookup( handle );
			if ( !pawn || pawn == local.pawn ||
				memory::read<int>( pawn + SCHEMA( "C_BaseEntity", "m_iHealth"_hash ) ) <= 0 )
				continue;
			const bool other = local.is_this_other_team( memory::read<int>( pawn + SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) ) );
			if ( other ? !enemies : !team )
				continue;
			if ( pvs_detail::is_dormant( pawn ) )
				continue;
			pawns.push_back( pawn );
		}

		std::lock_guard lock{ this->m_pvs_mtx };
		std::erase_if( this->m_pvs_objects, [ & ]( const auto& kv ) { return std::ranges::find( pawns, kv.first ) == pawns.end( ); } );

		for ( const auto pawn : pawns )
		{
			std::array<std::uintptr_t, pvs_detail::k_max_scene_objects> objects{};
			const auto count = pvs_detail::g_nav_state >= 0 ? pvs_detail::collect( pawn, objects ) : 0;
			const auto recorded_it = this->m_pvs_objects.find( pawn );
			const auto recorded = recorded_it != this->m_pvs_objects.end( ) ? recorded_it->second : 0;

			// Confere a navegacao UMA vez contra o ponteiro real do generate_primitives
			// antes de escrever por ela (layout errado = escrita em memoria alheia).
			if ( pvs_detail::g_nav_state == 0 && count > 0 && recorded )
			{
				if ( std::find( objects.begin( ), objects.begin( ) + count, recorded ) != objects.begin( ) + count )
				{
					pvs_detail::g_nav_state = 1;
					logging::console::print( xs( "[chams] through walls | render component nav ok ({} scene objects)" ), count );
				}
				else if ( ++pvs_detail::g_nav_checks >= 600 )
				{
					pvs_detail::g_nav_state = -1;
					logging::console::print( xs( "[error] chams | through walls nav nunca bateu com o generate_primitives, so fallback" ) );
				}
			}

			if ( pvs_detail::g_nav_state == 1 && count > 0 )
			{
				for ( int i = 0; i < count; ++i )
				{
					if ( const auto flags = memory::safe_read<std::uint8_t>( objects[ i ] + pvs_detail::k_flags_offset ) )
						pvs_detail::clear_cull( objects[ i ], *flags );
				}
				continue;
			}

			// Fallback (nav nao conferida/quebrada): scene object visto no generate_primitives.
			if ( !recorded )
				continue;
			const auto flags = memory::safe_read<std::uint8_t>( recorded + pvs_detail::k_flags_offset );
			// Ponteiro ruim/liberado (scene object recriado): sai da tabela, sem write.
			// O byte de flags e um bitfield pequeno — valor grande = ponteiro errado.
			if ( !flags || *flags >= 0x80u )
			{
				this->m_pvs_objects.erase( recorded_it );
				continue;
			}
			pvs_detail::clear_cull( recorded, *flags );
		}
	}

	void chams::backtrack::update( )
	{
		const auto& cfg = settings::g_esp.m_player.m_chams;
		const auto local = systems::g_local.get( );
		if ( !local.is_alive || !cfg.backtrack.any( ) )
		{
			this->shutdown( );
			return;
		}

		std::unordered_set<std::uintptr_t> active;
		const auto count = cfg.backtrack_trail.value ? std::clamp( cfg.backtrack_trail_count.value, 2, 16 ) : 1;
		for ( const auto& p : systems::g_entities.get_by_type( systems::entities::type::player ) )
		{
			if ( !p.ptr || p.ptr == local.controller ||
				!memory::read<bool>( p.ptr + SCHEMA( "CCSPlayerController", "m_bPawnIsAlive"_hash ) ) )
				continue;
			const auto handle = memory::read<std::uint32_t>( p.ptr + SCHEMA( "CBasePlayerController", "m_hPawn"_hash ) );
			const auto pawn = systems::g_entities.lookup( handle );
			if ( !pawn || pawn == local.pawn ||
				!local.is_this_other_team( memory::read<int>( pawn + SCHEMA( "C_BaseEntity", "m_iTeamNum"_hash ) ) ) ||
				memory::read<int>( pawn + SCHEMA( "C_BaseEntity", "m_iHealth"_hash ) ) <= 0 )
				continue;

			auto records = combat::g_shared.lc( ).get_chams_records( pawn, count );
			const auto node = memory::read<std::uintptr_t>( pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );
			if ( !node || records.empty( ) )
				continue;
			const auto origin = memory::read<math::vector3>( node + SCHEMA( "CGameSceneNode", "m_vecAbsOrigin"_hash ) );
			// Avoid stacking identical poses while standing still.
			std::erase_if( records, [&]( const auto& rec ) { return rec.origin.distance( origin ) < 0.25f; } );
			if ( records.empty( ) )
				continue;

			active.insert( pawn );
			auto& poses = this->m_objects[ pawn ];
			for ( auto i = records.size( ); i < poses.size( ); ++i )
				poses[ i ].destroy( );
			poses.resize( records.size( ) );
			for ( std::size_t i = 0; i < records.size( ); ++i )
			{
				auto& obj = poses[ i ];
				if ( !obj.scene_object )
					obj.create( pawn );
				obj.active = obj.scene_object != 0;
				if ( obj.active )
					obj.setup_bones( records[ i ].bones.data( ), records[ i ].bone_count );
			}
		}

		for ( auto it = this->m_objects.begin( ); it != this->m_objects.end( ); )
		{
			if ( !active.contains( it->first ) )
			{
				for ( auto& obj : it->second )
					obj.destroy( );
				it = this->m_objects.erase( it );
			}
			else
				++it;
		}
	}

	void chams::backtrack::shutdown( )
	{
		for ( auto& [pawn, poses] : this->m_objects )
			for ( auto& obj : poses )
				obj.destroy( );
		this->m_objects.clear( );
	}

	bool chams::backtrack::is_active( std::uintptr_t scene_object ) const
	{
		for ( const auto& [pawn, poses] : this->m_objects )
			for ( const auto& obj : poses )
				if ( obj.scene_object == scene_object && obj.active )
					return true;
		return false;
	}

	const std::vector<chams::backtrack::object>* chams::backtrack::get_objects( std::uintptr_t pawn ) const
	{
		const auto it = this->m_objects.find( pawn );
		return it == this->m_objects.end( ) ? nullptr : &it->second;
	}

	void chams::backtrack::object::create( std::uintptr_t target_pawn, const math::vector3* origin )
	{
		this->pawn = target_pawn;
		this->scene_object = 0;

		const auto game_scene_node = memory::read<std::uintptr_t>( target_pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );
		if ( !game_scene_node )
		{
			return;
		}

		auto temp{ 0 };

		const auto world_group_id = memory::call<int*>( PATTERN( patterns::get_world_group_id ), game_scene_node, &temp );
		if ( !world_group_id )
		{
			return;
		}

		const auto render_game_system = memory::read<std::uintptr_t>( addresses::globals::render_game_system_storage );
		if ( !render_game_system )
		{
			return;
		}

		const auto world_group_handle = memory::call<std::uintptr_t>( PATTERN( patterns::get_world_group_handle ), render_game_system, *world_group_id );
		if ( !world_group_handle )
		{
			return;
		}

		// Historical scene objects must never join the depth prepass.
        const auto flags = 0x2000000000ll;
		const auto model_handle = memory::read<std::uintptr_t>( game_scene_node + SCHEMA( "CSkeletonInstance", "m_modelState"_hash ) + SCHEMA( "CModelState", "m_hModel"_hash ) );
		const auto node_to_world = game_scene_node + SCHEMA( "CGameSceneNode", "m_nodeToWorld"_hash );

		__m128 copy[ 2 ]{};
		copy[ 0 ] = *reinterpret_cast< __m128* >( node_to_world );
		copy[ 1 ] = *reinterpret_cast< __m128* >( node_to_world + 16 );
		// CTransform: position (xyz + scale) then rotation. The object's culling
		// bounds follow this transform, not the bones written later.
		if ( origin )
		{
			auto* position = reinterpret_cast< float* >( &copy[ 0 ] );
			position[ 0 ] = origin->x;
			position[ 1 ] = origin->y;
			position[ 2 ] = origin->z;
		}

		this->scene_object = memory::call_vfunc<std::uintptr_t>( addresses::globals::mesh_system, 20, model_handle, &copy, "AnimatableSceneObjectDesc", flags, 0x4100000001ll, world_group_handle );
		if ( !this->scene_object )
		{
			return;
		}

		memory::write<std::uintptr_t>( this->scene_object + 0x110, game_scene_node );
		memory::write<int>( this->scene_object + 0xc0, -1 );

		const auto model_data = memory::read<std::uintptr_t>( model_handle );
		if ( model_data )
		{
			const auto has_force_lod = ( memory::read<std::uint32_t>( model_data + 16 ) & 0x400 ) != 0 || ( memory::read<std::uint32_t>( model_data + 20 ) & 0x400 ) != 0;
			auto lod = memory::read<std::uint8_t>( this->scene_object + 0x9a );
			lod = has_force_lod ? ( lod | 0x10 ) : ( lod & 0xef );
			memory::write( this->scene_object + 0x9a, lod );
		}
	}

	void chams::backtrack::object::destroy( )
	{
		if ( !this->scene_object )
		{
			return;
		}

		// 2026-08-05 — SEH wrapper + safe_read: quando o level shutdown roda, o
		// engine pode ter deletado NOSSO scene_object antes de a gente chegar aqui
		// (memoria dangling → memory::read retornaria lixo → cai no vfunc = double
		// delete = assert `!pObj->IsDeleted()` fatal do engine). safe_read devolve
		// nullopt na falha; SEH engole qualquer AV que sobre. Mesma abordagem do
		// amphs (chams.cpp DestroyNow com __try/__except + check da flag).
		__try
		{
			const auto flags = memory::safe_read<std::uint64_t>( this->scene_object + 128 );
			if ( !flags || ( *flags & 0x4000000000000000ull ) )
			{
				this->scene_object = 0;
				return;
			}

			memory::call_vfunc<void>( addresses::globals::scene_system, 16, this->scene_object );
		}
		__except ( EXCEPTION_EXECUTE_HANDLER )
		{
			// swallow — o engine ja tinha destruido; so limpar nosso ptr.
		}
		this->scene_object = 0;
	}

	void chams::backtrack::object::setup_bones( systems::bones::data* bones, int count ) const
	{
		if ( !this->scene_object )
		{
			return;
		}

		const auto obj_bone_count = memory::read<int>( this->scene_object + 0xd0 );
		const auto render_bones = memory::read<std::uintptr_t>( this->scene_object + 0xd8 );

		if ( !render_bones || obj_bone_count <= 0 )
		{
			return;
		}

		const auto write_count = std::min( count, obj_bone_count );

		for ( auto i = 0; i < write_count; i++ )
		{
			const auto& b = bones[ i ];
			const auto dst = render_bones + ( static_cast< std::size_t >( i ) * 48 );

			const auto bxx = b.rotation.x * b.rotation.x;
			const auto byy = b.rotation.y * b.rotation.y;
			const auto bzz = b.rotation.z * b.rotation.z;
			const auto bxy = b.rotation.x * b.rotation.y;
			const auto bxz = b.rotation.x * b.rotation.z;
			const auto byz = b.rotation.y * b.rotation.z;
			const auto bwx = b.rotation.w * b.rotation.x;
			const auto bwy = b.rotation.w * b.rotation.y;
			const auto bwz = b.rotation.w * b.rotation.z;

			memory::write<float>( dst + 0, 1.0f - 2.0f * ( byy + bzz ) );
			memory::write<float>( dst + 4, 2.0f * ( bxy - bwz ) );
			memory::write<float>( dst + 8, 2.0f * ( bxz + bwy ) );
			memory::write<float>( dst + 12, b.position.x );
			memory::write<float>( dst + 16, 2.0f * ( bxy + bwz ) );
			memory::write<float>( dst + 20, 1.0f - 2.0f * ( bxx + bzz ) );
			memory::write<float>( dst + 24, 2.0f * ( byz - bwx ) );
			memory::write<float>( dst + 28, b.position.y );
			memory::write<float>( dst + 32, 2.0f * ( bxz - bwy ) );
			memory::write<float>( dst + 36, 2.0f * ( byz + bwx ) );
			memory::write<float>( dst + 40, 1.0f - 2.0f * ( bxx + byy ) );
			memory::write<float>( dst + 44, b.position.z );
		}
	}

	void chams::onshot::push (std::uintptr_t pawn) {
		const auto& cfg = settings::g_esp.m_player.m_chams;
		if (!cfg.onshot.any ())
			return;

		pending_entry captured{};
		const auto records = combat::g_shared.lc( ).get_chams_records( pawn, 16 );
		if ( !records.empty( ) )
		{
			captured.bone_count = records.front( ).bone_count;
			std::copy_n( records.front( ).bones.begin( ), captured.bone_count, captured.bones.begin( ) );
		}
		else
		{
			// Death may already have removed lag history. Copy the evaluated pose
			// without invoking skeleton evaluation from the event callback.
			if ( !pawn )
				return;
			const auto node = memory::safe_read<std::uintptr_t>( pawn + SCHEMA( "C_BaseEntity", "m_pGameSceneNode"_hash ) );
			if ( !node || !*node )
				return;
			const auto state = *node + SCHEMA( "CSkeletonInstance", "m_modelState"_hash );
			const auto buffer = memory::safe_read<std::uintptr_t>( state + 0x80 );
			const auto count = memory::safe_read<int>( state + 0x8c );
			if ( !buffer || !*buffer || !count || *count <= 0 || *count > 4096 )
				return;
			captured.bone_count = std::min( *count, 128 );
			for ( int i = 0; i < captured.bone_count; ++i )
			{
				const auto bone = memory::safe_read<systems::bones::data>( *buffer + i * sizeof( systems::bones::data ) );
				if ( !bone )
					return;
				captured.bones[ i ] = *bone;
			}
		}
		std::unique_lock lock( this->m_pending_mtx );
		this->m_pending[ pawn ] = captured;
	}

	void chams::onshot::update () {
		const auto& cfg = settings::g_esp.m_player.m_chams;

		if (!cfg.onshot.any ()) {
			for (auto& [pawn, e] : this->m_entries)
				e.destroy ();
			this->m_entries.clear ();

			std::unique_lock lock (this->m_pending_mtx);
			this->m_pending.clear ();
			return;
		}

		std::unordered_map<std::uintptr_t, pending_entry> pending_snapshot;
		{
			std::unique_lock lock (this->m_pending_mtx);
			pending_snapshot.swap (this->m_pending);
		}

		const auto global_vars = memory::read<std::uintptr_t> (addresses::globals::global_vars);
		const auto current_time = memory::read<float> (global_vars + 0x30);

		// Creating mesh scene objects from CreateMove can race the scene graph and
		// fault inside client.dll. Materialize queued shots at frame stage instead.
		for (auto& [pawn, pending] : pending_snapshot) {
			auto& e = this->m_entries [pawn];
			// Refresh an existing frozen mesh in place, including on a fatal hit.
			if (!e.scene_object)
				e.create (pawn);
			if (!e.scene_object) {
				this->m_entries.erase (pawn);
				continue;
			}

			e.pawn = pawn;
			e.spawn_time = current_time;
			e.active = true;
			e.setup_bones (pending.bones.data (), pending.bone_count);
		}

		const auto fade_time = cfg.onshot_fade_time.value;

		for (auto it = this->m_entries.begin (); it != this->m_entries.end (); ) {
			if (current_time - it->second.spawn_time >= fade_time) {
				it->second.destroy ();
				it = this->m_entries.erase (it);
			} else {
				++it;
			}
		}
	}

	void chams::onshot::shutdown () {
		for (auto& [pawn, e] : this->m_entries)
			e.destroy ();
		this->m_entries.clear ();

		std::unique_lock lock (this->m_pending_mtx);
		this->m_pending.clear ();
	}

	bool chams::onshot::has_active (std::uintptr_t pawn) const {
		auto it = this->m_entries.find (pawn);
		return it != this->m_entries.end () && it->second.scene_object;
	}

	bool chams::onshot::is_active (std::uintptr_t scene_object) const {
		for (const auto& [pawn, e] : this->m_entries)
			if (e.scene_object == scene_object)
				return true;
		return false;
	}

	std::uintptr_t chams::onshot::get_scene_object (std::uintptr_t pawn) const {
		auto it = this->m_entries.find (pawn);
		if (it != this->m_entries.end ())
			return it->second.scene_object;
		return 0;
	}

	float chams::onshot::get_alpha (std::uintptr_t pawn) const {
		auto it = this->m_entries.find (pawn);
		if (it == this->m_entries.end () || !it->second.scene_object)
			return 0.0f;

		const auto global_vars = memory::read<std::uintptr_t> (addresses::globals::global_vars);
		const auto current_time = memory::read<float> (global_vars + 0x30);
		const auto fade_time = settings::g_esp.m_player.m_chams.onshot_fade_time.value;

		if (fade_time <= 0.0f)
			return 0.0f;

		const auto elapsed = current_time - it->second.spawn_time;
		return std::clamp (1.0f - (elapsed / fade_time), 0.0f, 1.0f);
	}

	void chams::apply_layer( std::uintptr_t primitive_buffer, void( __fastcall* original_fn )( std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t ), std::uintptr_t a1, std::uintptr_t scene_object, std::uintptr_t scene_view, const xdraw::color& color, settings::esp::cham_ids material_id, bool historical )
	{
        if(historical && !systems::materials::find_history(material_id)) return;
		const auto before = detail::read_primitive_buffer( primitive_buffer );
		const auto prev_count = before ? before->count() : -1;

		original_fn( a1, scene_object, scene_view, primitive_buffer );

		const auto after = detail::read_primitive_buffer( primitive_buffer );
		const auto new_count = after ? after->count() : -1;
		if ( !after || prev_count < 0 || prev_count >= new_count )
		{
			return;
		}

		const auto material = systems::materials::find_colored(material_id, color, scene_object, 0, historical);
		if ( !material )
		{
			return;
		}

		for ( auto i = prev_count; i < new_count; ++i )
		{
			detail::replace_primitive( after->at( i ), material, color );
		}
	}

	void chams::apply_overlay( std::uintptr_t primitive_buffer, void( __fastcall* original_fn )( std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t ), std::uintptr_t a1, std::uintptr_t scene_object, std::uintptr_t scene_view, const xdraw::color& color, settings::esp::cham_ids material_id, bool historical )
	{
		const auto material = systems::materials::find_colored(material_id, color, scene_object, 1, historical);
		if ( !material )
		{
			return;
		}

		const auto before = detail::read_primitive_buffer( primitive_buffer );
		const auto prev_count = before ? before->count() : -1;

		original_fn( a1, scene_object, scene_view, primitive_buffer );

		const auto after = detail::read_primitive_buffer( primitive_buffer );
		const auto new_count = after ? after->count() : -1;
		if ( !after || prev_count < 0 || prev_count >= new_count )
		{
			return;
		}

		for ( auto i = prev_count; i < new_count; ++i )
		{
			detail::replace_primitive( after->at( i ), material, color );
            detail::mark_primitive_last(after->at(i));
		}
	}

	void chams::apply_dissolve_pass( std::uintptr_t primitive_buffer, void( __fastcall* original_fn )( std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t ), std::uintptr_t a1, std::uintptr_t scene_object, std::uintptr_t scene_view, const xdraw::color& color, std::uintptr_t material, int priority )
	{
		if ( !material )
		{
			return;
		}

		const auto before = detail::read_primitive_buffer( primitive_buffer );
		const auto prev_count = before ? before->count( ) : -1;

		original_fn( a1, scene_object, scene_view, primitive_buffer );

		const auto after = detail::read_primitive_buffer( primitive_buffer );
		const auto new_count = after ? after->count( ) : -1;
		if ( !after || prev_count < 0 || prev_count >= new_count )
		{
			return;
		}

		for ( auto i = prev_count; i < new_count; ++i )
		{
			detail::replace_primitive( after->at( i ), material, color );
		}

		// Borda (0) antes do corpo (1): draw-last + draw_order fixo, que o
		// on_sort_primitives repara tambem no passe opaco. Os dois passes sao o
		// mesmo mesh com o mesmo shader → depth igual → o corpo cobre a borda
		// onde ainda existe e sobra so o anel entre (t - largura) e t.
		detail::prioritize_primitive_range( *after, prev_count, true, priority );
	}

	// ── dissolve on death: tabela de ragdolls ────────────────────────────────

	chams::dissolve::entry* chams::dissolve::find_or_add( std::uintptr_t pawn, clock::time_point now, bool add )
	{
		entry* free_slot = nullptr;
		entry* oldest = nullptr;
		for ( auto& e : this->m_entries )
		{
			if ( e.pawn == pawn )
			{
				return &e;
			}
			if ( !e.pawn )
			{
				if ( !free_slot )
					free_slot = &e;
				continue;
			}
			// ragdoll que o render nao ve ha 10 s: removido pelo servidor/round
			if ( now - e.seen > std::chrono::seconds( 10 ) )
			{
				e = {};
				this->m_count.fetch_sub( 1, std::memory_order_acq_rel );
				if ( !free_slot )
					free_slot = &e;
				continue;
			}
			if ( !oldest || e.start < oldest->start )
				oldest = &e;
		}

		if ( !add )
		{
			return nullptr;
		}

		auto* slot = free_slot;
		if ( slot )
		{
			this->m_count.fetch_add( 1, std::memory_order_acq_rel );
		}
		else
		{
			// tabela cheia: recicla a morte mais antiga (ja terminou de queimar)
			slot = oldest;
		}
		if ( !slot )
		{
			return nullptr;
		}
		*slot = entry{ pawn, now, now };
		return slot;
	}

	void chams::dissolve::on_death( std::uintptr_t event )
	{
		const auto getter = PATTERN( patterns::game_event_get_pawn );
		if ( !event || !getter )
			return;
		const cstypes::event_hash key{ 0, "userid" };
		const auto pawn = memory::call<std::uintptr_t>( getter, event, &key );
		if ( !pawn )
			return;

		const auto now = clock::now( );
		const std::scoped_lock lock( this->m_mutex );
		if ( auto* e = this->find_or_add( pawn, now, true ) )
		{
			// morte nova do mesmo pawn (respawn fora da tela nao passou pelo
			// forget): recomeca do zero no instante exato
			e->start = now;
			e->seen = now;
		}
	}

	float chams::dissolve::progress( std::uintptr_t pawn, float duration )
	{
		const auto now = clock::now( );
		const std::scoped_lock lock( this->m_mutex );
		auto* e = this->find_or_add( pawn, now, true );
		if ( !e )
		{
			return 1.0f;
		}
		e->seen = now;
		const auto elapsed = std::chrono::duration<float>( now - e->start ).count( );
		return duration > 0.0f ? std::clamp( elapsed / duration, 0.0f, 1.0f ) : 1.0f;
	}

	void chams::dissolve::forget( std::uintptr_t pawn )
	{
		const std::scoped_lock lock( this->m_mutex );
		for ( auto& e : this->m_entries )
		{
			if ( e.pawn == pawn )
			{
				e = {};
				this->m_count.fetch_sub( 1, std::memory_order_acq_rel );
				return;
			}
		}
	}

	void chams::dissolve::clear( )
	{
		const std::scoped_lock lock( this->m_mutex );
		for ( auto& e : this->m_entries )
			e = {};
		this->m_count.store( 0, std::memory_order_release );
	}

	bool chams::apply_clone( std::uintptr_t primitive_buffer, void( __fastcall* original_fn )( std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t ), std::uintptr_t a1, std::uintptr_t scene_object, std::uintptr_t scene_view, systems::materials::clone_type type )
	{
		const auto before = detail::read_primitive_buffer( primitive_buffer );
		const auto prev_count = before ? before->count() : -1;

		original_fn( a1, scene_object, scene_view, primitive_buffer );

		const auto after = detail::read_primitive_buffer( primitive_buffer );
		const auto new_count = after ? after->count() : -1;
		if ( !after || prev_count < 0 || prev_count >= new_count )
		{
			return false;
		}

		bool complete = true;
		for ( auto i = prev_count; i < new_count; ++i )
		{
			const auto primitive = after->at( i );
			const auto orig_mat = memory::safe_read<std::uintptr_t>(
				primitive + detail::primitive_material_offset );

			if ( !orig_mat || !*orig_mat )
			{
				complete = false;
				continue;
			}

			const auto clone = systems::materials::get_or_create_clone( *orig_mat, type );
			if ( !clone )
			{
				complete = false;
				continue;
			}

			complete &= memory::safe_write<std::uintptr_t>(primitive + detail::primitive_material_offset, clone);
            complete &= memory::safe_write<std::uintptr_t>(primitive + detail::primitive_material_copy_offset, clone);
		}
		return complete;
	}

} // namespace features::esp::player
