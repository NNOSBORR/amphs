#include <pch/pch.hpp>
#include <core/rendering/inventory_popup.hpp>
#include <core/features/features.hpp>
#include <core/features/changer/player_model.hpp>
#include <core/features/changer/weapon_model.hpp>
#include <core/features/preview/preview.hpp>
#include <core/features/preview/attachment_drag.hpp>
#include "chams_material_list.hpp"
#include <core/features/changer/loadout.hpp>
#include <core/features/changer/equipment.hpp>
#include <core/features/changer/random_loadout.hpp>
#include <core/features/changer/bomb_code.hpp>
#include <core/features/changer/bomb_code_atlas.hpp>
#include <core/features/changer/sticker_images.hpp>
#include <core/features/changer/sticker_markup.hpp>
#include <core/features/world/shader_materials_table.hpp>
#include <core/systems/material_presets.hpp>
#include <core/settings.hpp>
#include <utilities/logging/logging.hpp>

#include "../../rendering.hpp"
#include "island_ui.hpp"
#include "paint_editor.hpp"

namespace rendering {

	namespace detail {

		[[nodiscard]] int active_loadout_team( );
		// Editor copies never reach the live changer; native Add item/equip is the commit.
		inline settings::changer::skin_map_field::map_type editor_skins{};
		inline bool editor_active{};
		inline int editor_team{};
		// estado do Customize (draw_skin_editor): 0 = aba Skin; 1..4 = aba Effects com o card aberto
		// (particles, trail, glow, shader); 5 = Effects com tudo fechado
		inline int editor_tab{};
		inline std::int16_t editor_agent{};
		inline static auto& skin_map( ) {
			return editor_active ? editor_skins : settings::g_changer.skins.for_team(active_loadout_team());
		}
		[[nodiscard]] static inline const settings::changer::applied_skin& skin_view(std::int16_t def);
		[[nodiscard]] static inline settings::changer::applied_skin& skin_edit(std::int16_t def);

		features::changer::loadout::snapshot game_loadout{};
		// So o espelho do loadout do jogo pra UI. Quem muda override por causa de
		// equip feito no inventario do jogo e o detour do equip nativo
		// (inventory_skins.cpp). Diffar este snapshot apagava a skin sempre que o
		// GC recarregava o inventario ou a validacao do jogo devolvia o slot pro
		// default: o "skin some do nada".
		void sync_game_loadout()
		{
			features::changer::loadout::touch();
			auto current = features::changer::loadout::get();
			if (!current.valid) { game_loadout.valid = false; return; }
			for (auto& team : current.teams) {
				for (auto& item : team) {
					settings::changer::applied_skin local_skin;
					if (features::changer::equipment::local_skin(item.id, local_skin)) {
						item.skin.custom_colors = local_skin.custom_colors;
						std::copy(std::begin(local_skin.colors),std::end(local_skin.colors),std::begin(item.skin.colors));
					}
				}
			}
			game_loadout = std::move(current);
		}

		enum class skins_page : int
		{
			grid,             // inventario (trilho + preview 3d + grade)
			browser,          // escolha de paint kit da arma selecionada
			sticker_browser,  // escolha de sticker do slot pendente
			keychain_browser, // escolha de chaveiro
			agent_picker,     // escolha de agente
			equipment_picker
		};

		struct skins_state
		{
			skins_page current{ skins_page::grid };
			skins_page target{ skins_page::grid };
			float fade{ 1.0f };

			std::int16_t browsing_def{};
			int browsing_agent_team{};  // 3 = CT, 2 = T, -1 = custom local, -2 = custom inimigos, -3 = custom aliados
			std::string search_buf{};

			// Modal de skin: false = grade de skins, true = tela de customizacao
			// (preview grande + painel de ajustes). Substitui o popup de config.
			bool customizing{};
			// Faca/luva: modelo filtrado na grade (0 = todos). Sem isso a grade
			// despejava mais de mil combinacoes modelo x skin de uma vez.
			std::int16_t model_filter{};
			// Modal de arma/faca: true = grade de custom models (.vmdl solto) no
			// lugar da grade de skins. Preview e barra continuam os mesmos.
			bool weapon_model_mode{};
			// Grade do modal: false = raridade (maior primeiro), true = nome.
			bool sort_by_name{};
		};

		skins_state skins_ui{};

		// Inspection is a draft: only the explicit Equip action changes live models.
		struct model_inspection_state
		{
			int target{}; // negative = player target, positive = weapon browser def
			std::int16_t def{};
			std::string path{}, name{}, image{};
		};
		model_inspection_state model_inspection{};
		std::string preview_model_identity{};
		std::uint64_t custom_preview_retry_revision{};
		static inline bool inspecting_weapon_model( )
		{
			return skins_ui.current == skins_page::browser && skins_ui.browsing_def != 0 &&
				skins_ui.weapon_model_mode && model_inspection.target > 0 && model_inspection.def != 0 &&
				(model_inspection.target == skins_ui.browsing_def || model_inspection.target == skins_ui.model_filter);
		}
		static inline bool inspecting_custom_model( )
		{
			return skins_ui.current == skins_page::browser && !model_inspection.path.empty( ) &&
				( ( skins_ui.browsing_def == 0 && skins_ui.browsing_agent_team == model_inspection.target && model_inspection.target < 0 ) ||
				  inspecting_weapon_model( ) );
		}
		features::changer::equipment::category equipment_category{};
		std::string equipment_selected{};
		std::string equipment_search{};

		// Modelo custom nao tem icone de inventario: o preview vem de um jpg/png que
		// o proprio pack traz junto do .vmdl. Carrega sob demanda e cacheia por path.
		struct custom_preview
		{
			Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv{};
			int width{};
			int height{};
			bool tried{};
		};

		inline std::unordered_map<std::string, custom_preview>& custom_preview_cache( )
		{
			static std::unordered_map<std::string, custom_preview> cache{};
			return cache;
		}

		static inline const custom_preview* get_custom_preview( const std::string& image_path )
		{
			if ( image_path.empty( ) )
			{
				return nullptr;
			}

			auto& slot = custom_preview_cache( )[ image_path ];

			if ( slot.tried )
			{
				return slot.srv ? &slot : nullptr;
			}

			slot.tried = true;

			std::ifstream file{ image_path, std::ios::binary };
			if ( !file.is_open( ) )
			{
				return nullptr;
			}

			const std::vector<char> bytes{ std::istreambuf_iterator<char>{ file }, std::istreambuf_iterator<char>{} };
			if ( bytes.empty( ) )
			{
				return nullptr;
			}

			slot.srv = xdraw::load_texture(
				std::span{ reinterpret_cast< const std::byte* >( bytes.data( ) ), bytes.size( ) },
				&slot.width, &slot.height );

			return slot.srv ? &slot : nullptr;
		}

		constexpr xdraw::color k_rarity_colors[ 8 ]
		{
			xdraw::color{ 235, 235, 235, 255 },
			xdraw::color{ 138, 173, 233, 255 },
			xdraw::color{  77, 116, 196, 255 },
			xdraw::color{ 138,  86, 207, 255 },
			xdraw::color{ 211,  44, 230, 255 },
			xdraw::color{ 235,  75,  75, 255 },
			xdraw::color{ 228, 174,  57, 255 },
			xdraw::color{ 255, 215,   0, 255 }
		};

		constexpr auto k_card_w_ref{ 118.0f };
		constexpr auto k_card_h_ref{ 100.0f };
		constexpr auto k_card_gap{ 8.0f };
		constexpr auto k_columns{ 5 };
		constexpr auto k_image_h_ratio{ 0.70f };
		constexpr auto k_rarity_bar_h{ 2.0f };

		static inline const char* wear_tier( float w )
		{
			if ( w <= 0.07f )
			{
				return "FN";
			}

			if ( w <= 0.15f )
			{
				return "MW";
			}

			if ( w <= 0.38f )
			{
				return "FT";
			}

			if ( w <= 0.45f )
			{
				return "WW";
			}

			return "BS";
		}

		static inline std::string format_wear( float w )
		{
			char buf[ 32 ]{};
			std::snprintf( buf, sizeof( buf ), "%.4f %s", w, wear_tier( w ) );
			return std::string{ buf };
		}

		static inline void request_page( skins_page p, std::int16_t def = 0 )
		{
			if ( skins_ui.current == p && skins_ui.target == p )
			{
				return;
			}

			skins_ui.target = p;
			skins_ui.fade = 1.0f;
			skins_ui.customizing = false;
			skins_ui.weapon_model_mode = false;
			model_inspection = {};

			if ( p == skins_page::browser )
			{
				skins_ui.browsing_def = def;
				// abre ja filtrado no modelo que o usuario clicou no loadout
				skins_ui.model_filter = def;
				// se o browser foi disparado de um card de arma (def != 0), garante
				// que estamos no modo "skins de arma" e nao no browser custom-model
				if ( def != 0 )
				{
					skins_ui.browsing_agent_team = 0;
				}
			}
			else
			{
				skins_ui.browsing_agent_team = 0;
			}
		}

		// subtab 0 = "skins" (guns + knives + gloves juntos como o vixy antigo)
		// subtab 1 = "agents"
		static inline std::vector<const features::changer::econ_item_system::item_def*> select_weapons( int subtab )
		{
			auto& econ = features::changer::g_econ_item_system;

			if ( subtab == 1 )
			{
				const auto& src = econ.agents( );
				return { src.begin( ), src.end( ) };
			}

			const auto& guns = econ.guns( );
			const auto& knives = econ.knives( );
			const auto& gloves = econ.gloves( );

			std::vector<const features::changer::econ_item_system::item_def*> out;
			out.reserve( guns.size( ) + knives.size( ) + gloves.size( ) );
			out.insert( out.end( ), guns.begin( ), guns.end( ) );
			out.insert( out.end( ), knives.begin( ), knives.end( ) );
			out.insert( out.end( ), gloves.begin( ), gloves.end( ) );
			return out;
		}

		class random_loadout_overlay : public xui::overlay
		{
		public:
			random_loadout_overlay( std::uintptr_t id, const xui::rect& anchor, std::uintptr_t parent = xui::null_id ) : overlay{ id, anchor }, m_parent{ parent } {}

			[[nodiscard]] bool hit_test( float x, float y ) const override
			{
				return this->get_popup( ).contains( x, y );
			}

			bool process_input( const xui::input_state& input ) override
			{
				if ( this->m_closing )
				{
					return false;
				}

                // xui::end processes newly-created overlays with the opener's
                // input. The footer gear lies outside this right-aligned panel.
                if (std::exchange(m_opening_input, false)) return true;
				const auto popup = this->get_popup( );
				if ( input.mouse_clicked && !popup.contains( input.mouse_x, input.mouse_y ) )
				{
					this->m_closing = true;
					return false;
				}

				return popup.contains( input.mouse_x, input.mouse_y );
			}

			void render( const xui::style& style, const xui::input_state& ) override
			{
				const auto dt = xdraw::delta_time( );
				const auto popup = this->get_popup( );

				const auto speed = this->m_closing ? 18.0f : 16.0f;
				const auto target = this->m_closing ? 0.0f : 1.0f;
				this->m_open_anim += ( target - this->m_open_anim ) * std::min( speed * dt, 1.0f );

				if ( this->m_open_anim < 0.01f && this->m_closing )
				{
					this->m_closed = true;
					return;
				}

				const auto et = xui::ease::out_cubic( this->m_open_anim );
				const auto alpha_mult = et;
				const auto animated_h = popup.h * et;
				const auto pr = style.popup_rounding;

				auto& dl = xdraw::get( xdraw::layer::top );

				auto bg = style.popup_bg;
				bg.a = static_cast< std::uint8_t >( bg.a * alpha_mult );
				auto border = xui::lighten( style.popup_border, 1.1f );
				border.a = static_cast< std::uint8_t >( border.a * alpha_mult );

				if ( !this->m_closing )
				{
					dl.rect_filled_blurred( popup.x, popup.y, popup.w, animated_h, xdraw::corner_radius{ pr } );
				}

				dl.rect_filled( popup.x, popup.y, popup.w, animated_h, bg, xdraw::corner_radius{ pr } );
				amphs_box_bg( dl, this->m_id, popup.x, popup.y, popup.w, animated_h, alpha_mult );
				dl.rect( popup.x, popup.y, popup.w, animated_h, border, xdraw::corner_radius{ pr } );

				if ( et < 0.2f )
				{
					return;
				}

				xui::draw::push_layer( xdraw::layer::top );
				dl.push_clip( popup.x, popup.y, popup.w, animated_h );

				xui::window_state ws{};
				ws.title = "##random_loadout";
				ws.bounds = popup;
				ws.cursor_x = style.window_pad_x;
				ws.cursor_y = style.window_pad_y;
				ws.is_child = true;

				auto& c = xui::ctx( );
				c.windows.push_back( std::move( ws ) );
				xui::push_id( this->m_id );

				const auto prev_inside = c.inside_overlay;
				c.inside_overlay = this->m_id;
				c.inside_overlay_parent = this->m_parent;

                auto& prefs = settings::g_changer.random_loadout;
                constexpr const char* teams[]{"Both teams", "CT", "T"};
                constexpr const char* rarities[]{"Any weapon rarity", "Consumer", "Industrial", "Mil-Spec", "Restricted", "Classified", "Covert"};
                constexpr const char* conditions[]{"Any condition", "Factory New", "Minimal Wear", "Field-Tested", "Well-Worn", "Battle-Scarred"};
                constexpr const char* themes[]{"Any name", "Red name tags", "Blue name tags"};
                dl.text(popup.x+12,popup.y+10,"Auto loadout",style.text);
                auto cursor = [](float x,float y){xui::layout::set_cursor(x,y);};
                cursor(12,34); xui::combo("Team",prefs.team.value,teams,3,156);
                cursor(184,34); xui::combo("Weapon rarity",prefs.rarity.value,rarities,7,156);
                cursor(12,84); xui::combo("Condition",prefs.wear.value,conditions,6,156);
                cursor(184,84); xui::combo("Theme",prefs.theme.value,themes,3,156);
                cursor(12,137); xui::text_input("##random_tag",prefs.tag.value,64,"Name contains...",328);
                const std::array<std::pair<const char*,xui::setting*>,8> categories{{
                    {"Weapons",&prefs.weapons},{"Knives",&prefs.knives},{"Gloves",&prefs.gloves},{"Agents",&prefs.agents},
                    {"Music kits",&prefs.music},{"Medals",&prefs.medals},{"Graffiti",&prefs.graffiti},{"Charms",&prefs.charms}}};
                for (std::size_t i=0;i<categories.size();++i) {
                    xui::window_state col{}; col.title="##random_category";
                    col.bounds={popup.x+12+(i%2)*172.f,popup.y+175+(i/2)*27.f,156.f,26.f}; col.is_child=true;
                    c.windows.push_back(std::move(col));
                    xui::checkbox(categories[i].first,*categories[i].second);
                    c.windows.pop_back();
                }
                cursor(12,292); xui::slider_int("Stickers per weapon",prefs.stickers.value,0,5);
                cursor(12,339); xui::checkbox("Each round (8 loadouts)",prefs.per_round);
                cursor(12,377);
                if (xui::button(features::changer::random_loadout::active() ? "Cancel" : "Randomize",328,27)) {
                    if (features::changer::random_loadout::active()) features::changer::random_loadout::cancel();
                    else features::changer::random_loadout::request();
                }
                const auto status = features::changer::random_loadout::status();
                if (!status.empty()) dl.text(popup.x+12,popup.y+416,xui::truncate(status,328),style.text_dim);

                // Inventario do changer: itens locais que o jogo mostra (selo New) e
                // que voltam sozinhos quando o GC recarrega o inventario/reinjeta.
                auto& inventory = settings::g_changer.inventory;
                const auto owned = features::changer::equipment::owned_count();
                const auto title = std::format("Changer inventory - {} item{} (saved with the config)", owned, owned == 1 ? "" : "s");
                dl.text(popup.x+12,popup.y+446,title.c_str(),style.text);
                cursor(12,470); xui::checkbox("Hide new item card",inventory.no_reveal);
                cursor(12,500); xui::checkbox("Do not restore items on reload",inventory.no_restore);
                cursor(12,532);
                if (xui::button("Clear changer collection",328,26)) features::changer::equipment::clear_owned();

				c.inside_overlay = prev_inside;
				c.inside_overlay_parent = xui::null_id;

				xui::pop_id( );
				c.windows.pop_back( );
				dl.pop_clip( );
				xui::draw::pop_layer( );
			}

		private:
			[[nodiscard]] xui::rect get_popup( ) const
			{
				return { this->m_anchor.x, this->m_anchor.y, 352.0f, 572.0f };
			}

			std::uintptr_t m_parent{};
			float m_open_anim{};
            bool m_opening_input{true};
		};

        enum class random_footer_action { none, randomize, preferences };
        inline random_footer_action random_footer_input(const xui::rect& dice, const xui::rect& gear) {
            auto& c=xui::ctx();
            constexpr auto id=xui::fnv1a("random_loadout_footer_capture");
            const auto& input=c.input;
            if (c.active_slider==id) {
                c.active_window=xui::null_id;
                if (!input.mouse_down) c.active_slider=xui::null_id;
            }
            if (c.overlay_blocking() || !input.mouse_clicked ||
                (c.active_slider!=xui::null_id && c.active_slider!=id)) return random_footer_action::none;
            const auto action=input.in_rect(dice) ? random_footer_action::randomize :
                input.in_rect(gear) ? random_footer_action::preferences : random_footer_action::none;
            if (action!=random_footer_action::none) {
                c.active_slider=id;
                c.active_window=xui::null_id;
            }
            return action;
        }

        // Every explicit apply control commits the inspected base and model together.
        // Browsing a knife starts at 42/59; the pack may require 507/508/etc.
        bool apply_inspected_weapon_model(bool both_teams = false) {
            using namespace features::changer;
            if (!inspecting_weapon_model()) return false;
            const auto def = model_inspection.def;
            const auto path = model_inspection.path;
            const auto* item = g_econ_item_system.find_def(def);
            using category = econ_item_system::item_category;
            if (!item || (item->category != category::gun && item->category != category::knife)) return false;
            if (!path.empty()) {
                // Do not commit an old/disappeared selection or apply another weapon's rig.
                std::lock_guard lock{weapon_model::g_models_mutex};
                const auto found = std::find_if(weapon_model::g_models.begin(),weapon_model::g_models.end(),
                    [&](const auto& model){return model.rel == path;});
                if (found == weapon_model::g_models.end() ||
                    !weapon_model::fits(*found,weapon_model::key_for(item->model_player))) return false;
                const auto root = player_model::csgo_root();
                std::error_code ec;
                if (root.empty() || !std::filesystem::is_regular_file(std::filesystem::path{root}/(path+"_c"),ec) ||
                    player_model::is_blacklisted(path)) return false;
            }
            auto skin = skin_view(def);
            if (skin.wear <= 0.f) skin.wear = .01f;
            const bool queued = both_teams ? random_loadout::equip_both(def,skin) :
                equipment::request_skin(def,skin,active_loadout_team());
            if (!queued) return false;
            auto& models = settings::g_changer.weapon_models;
            if (path.empty() && item->category == category::knife && (def == 42 || def == 59)) {
                models.erase_if([&](std::int16_t candidate){
                    const auto* base = g_econ_item_system.find_def(candidate);
                    return base && base->category == category::knife;
                });
            } else models.set(def,path);
            skins_ui.browsing_def = def;
            skins_ui.model_filter = def;
            model_inspection.target = def;
#ifndef AMPHS_PREVIEW
            logging::console::print(xs("[weapon-model menu] queued def={} team={} model={}\n"),
                def,both_teams ? 0 : active_loadout_team(),path.empty() ? "stock" : path);
#endif
            return true;
        }

        void draw_add_both(const xui::rect& area, std::int16_t def, const settings::changer::applied_skin& skin, bool model_selection = false) {
            using namespace features::changer;
            const auto* item = g_econ_item_system.find_def(def);
            const bool supported = item && !item->team() && def != 49 && item->category != econ_item_system::item_category::other;
            auto matches = [&](int team) {
                const auto* equipped = game_loadout.valid ? game_loadout.find(team,def) : nullptr;
                if (!equipped) return false;
                auto actual = equipped->skin;
                settings::changer::applied_skin local;
                if (equipment::local_skin(equipped->id,local)) actual = local;
                return actual == skin;
            };
            const bool model_matches = !model_selection || features::changer::weapon_models::desired_for(def) == model_inspection.path;
            const bool both = supported && model_matches && matches(3) && matches(2);
            auto& c=xui::ctx(); auto& dl=xui::draw::current();
            const bool hot=!c.overlay_blocking() && c.input.in_rect(area);
            const auto color=both ? xdraw::color{111,207,144,255} : supported ? c.style.text_dim : xdraw::color{75,80,91,255};
            if (hot) dl.rect_filled(area.x,area.y,area.w,area.h,c.style.button_hovered,xdraw::corner_radius{3.f});
            for (int i=0;i<2;++i) {
                const float x=area.x+5+i*10.f,y=area.y+area.h*.5f;
                dl.line(x,y,x+3,y+3,color); dl.line(x+3,y+3,x+9,y-4,color);
            }
            if (hot) {
                if (supported && c.input.mouse_clicked) {
                    if (model_selection) apply_inspected_weapon_model(true);
                    else random_loadout::equip_both(def,skin);
                }
                const std::string_view tip = supported ? "Add item to both teams" : "Available for one team only";
                const auto [tw,th]=xdraw::measure_text(tip);
                auto& top=xdraw::get(xdraw::layer::top);
                top.rect_filled(area.right()-tw-12,area.y-th-14,tw+12,th+10,c.style.popup_bg,xdraw::corner_radius{3.f});
                top.text(area.right()-tw-6,area.y-th-9,tip,c.style.text);
            }
        }

		class wear_sub_overlay : public xui::overlay
		{
		public:
			wear_sub_overlay( std::uintptr_t id, const xui::rect& anchor, std::int16_t def, std::uintptr_t parent ) : overlay{ id, anchor }, m_def{ def }, m_parent{ parent } {}

			[[nodiscard]] bool hit_test( float x, float y ) const override
			{
				return this->get_popup( ).contains( x, y );
			}

			bool process_input( const xui::input_state& input ) override
			{
				if ( this->m_closing )
				{
					return false;
				}

				const auto popup = this->get_popup( );
				if ( input.mouse_clicked && !popup.contains( input.mouse_x, input.mouse_y ) )
				{
					this->m_closing = true;
					return false;
				}

				return popup.contains( input.mouse_x, input.mouse_y );
			}

			void render( const xui::style& style, const xui::input_state& ) override
			{
				const auto dt = xdraw::delta_time( );
				const auto popup = this->get_popup( );

				const auto speed = this->m_closing ? 18.0f : 16.0f;
				const auto target = this->m_closing ? 0.0f : 1.0f;
				this->m_open_anim += ( target - this->m_open_anim ) * std::min( speed * dt, 1.0f );

				if ( this->m_open_anim < 0.01f && this->m_closing )
				{
					this->m_closed = true;
					return;
				}

				const auto et = xui::ease::out_cubic( this->m_open_anim );
				const auto alpha_mult = et;
				const auto animated_h = popup.h * et;
				const auto pr = style.popup_rounding;

				auto& dl = xdraw::get( xdraw::layer::top );

				auto bg = style.popup_bg;
				bg.a = static_cast< std::uint8_t >( bg.a * alpha_mult );
				auto border = xui::lighten( style.popup_border, 1.1f );
				border.a = static_cast< std::uint8_t >( border.a * alpha_mult );

				if ( !this->m_closing )
				{
					dl.rect_filled_blurred( popup.x, popup.y, popup.w, animated_h, xdraw::corner_radius{ pr } );
				}

				dl.rect_filled( popup.x, popup.y, popup.w, animated_h, bg, xdraw::corner_radius{ pr } );
				amphs_box_bg( dl, this->m_id, popup.x, popup.y, popup.w, animated_h, alpha_mult );
				dl.rect( popup.x, popup.y, popup.w, animated_h, border, xdraw::corner_radius{ pr } );

				if ( et < 0.2f )
				{
					return;
				}

				xui::draw::push_layer( xdraw::layer::top );
				dl.push_clip( popup.x, popup.y, popup.w, animated_h );

				xui::window_state ws{};
				ws.title = "##wear_sub";
				ws.bounds = popup;
				ws.cursor_x = style.window_pad_x;
				ws.cursor_y = style.window_pad_y;
				ws.is_child = true;

				auto& c = xui::ctx( );
				c.windows.push_back( std::move( ws ) );
				xui::push_id( this->m_id );

				const auto prev_inside = c.inside_overlay;
				c.inside_overlay = this->m_id;
				c.inside_overlay_parent = this->m_parent;

				const auto it = skin_map( ).find( this->m_def );
				if ( it != skin_map( ).end( ) )
				{
					xui::slider_float( "wear", it->second.wear, 0.0f, 1.0f, "%.4f" );
				}

				c.inside_overlay = prev_inside;
				c.inside_overlay_parent = xui::null_id;

				xui::pop_id( );
				c.windows.pop_back( );
				dl.pop_clip( );
				xui::draw::pop_layer( );
			}

		private:
			[[nodiscard]] xui::rect get_popup( ) const
			{
				return { this->m_anchor.x, this->m_anchor.y, 220.0f, 56.0f };
			}

			std::int16_t m_def{};
			std::uintptr_t m_parent{};
			float m_open_anim{};
		};

		class seed_sub_overlay : public xui::overlay
		{
		public:
			seed_sub_overlay( std::uintptr_t id, const xui::rect& anchor, std::int16_t def, std::uintptr_t parent ) : overlay{ id, anchor }, m_def{ def }, m_parent{ parent }
			{
				const auto it = skin_map( ).find( def );
				if ( it != skin_map( ).end( ) )
				{
					this->m_buf = std::to_string( it->second.seed );
				}
			}

			[[nodiscard]] bool hit_test( float x, float y ) const override
			{
				return this->get_popup( ).contains( x, y );
			}

			bool process_input( const xui::input_state& input ) override
			{
				if ( this->m_closing )
				{
					return false;
				}

				const auto popup = this->get_popup( );
				if ( input.mouse_clicked && !popup.contains( input.mouse_x, input.mouse_y ) )
				{
					this->m_closing = true;
					return false;
				}

				return popup.contains( input.mouse_x, input.mouse_y );
			}

			void render( const xui::style& style, const xui::input_state& ) override
			{
				const auto dt = xdraw::delta_time( );
				const auto popup = this->get_popup( );

				const auto speed = this->m_closing ? 18.0f : 16.0f;
				const auto target = this->m_closing ? 0.0f : 1.0f;
				this->m_open_anim += ( target - this->m_open_anim ) * std::min( speed * dt, 1.0f );

				if ( this->m_open_anim < 0.01f && this->m_closing )
				{
					this->m_closed = true;
					return;
				}

				const auto et = xui::ease::out_cubic( this->m_open_anim );
				const auto alpha_mult = et;
				const auto animated_h = popup.h * et;
				const auto pr = style.popup_rounding;

				auto& dl = xdraw::get( xdraw::layer::top );

				auto bg = style.popup_bg;
				bg.a = static_cast< std::uint8_t >( bg.a * alpha_mult );
				auto border = xui::lighten( style.popup_border, 1.1f );
				border.a = static_cast< std::uint8_t >( border.a * alpha_mult );

				if ( !this->m_closing )
				{
					dl.rect_filled_blurred( popup.x, popup.y, popup.w, animated_h, xdraw::corner_radius{ pr } );
				}

				dl.rect_filled( popup.x, popup.y, popup.w, animated_h, bg, xdraw::corner_radius{ pr } );
				amphs_box_bg( dl, this->m_id, popup.x, popup.y, popup.w, animated_h, alpha_mult );
				dl.rect( popup.x, popup.y, popup.w, animated_h, border, xdraw::corner_radius{ pr } );

				if ( et < 0.2f )
				{
					return;
				}

				xui::draw::push_layer( xdraw::layer::top );
				dl.push_clip( popup.x, popup.y, popup.w, animated_h );

				xui::window_state ws{};
				ws.title = "##seed_sub";
				ws.bounds = popup;
				ws.cursor_x = style.window_pad_x;
				ws.cursor_y = style.window_pad_y;
				ws.is_child = true;

				auto& c = xui::ctx( );
				c.windows.push_back( std::move( ws ) );
				xui::push_id( this->m_id );

				const auto prev_inside = c.inside_overlay;
				c.inside_overlay = this->m_id;
				c.inside_overlay_parent = this->m_parent;

				if ( xui::text_input( "##seed_input", this->m_buf, 4, "0-1000" ) )
				{
					const auto it = skin_map( ).find( this->m_def );
					if ( it != skin_map( ).end( ) )
					{
						const auto v = std::atoi( this->m_buf.c_str( ) );
						it->second.seed = std::clamp( v, 0, 1000 );
					}
				}

				c.inside_overlay = prev_inside;
				c.inside_overlay_parent = xui::null_id;

				xui::pop_id( );
				c.windows.pop_back( );
				dl.pop_clip( );
				xui::draw::pop_layer( );
			}

		private:
			[[nodiscard]] xui::rect get_popup( ) const
			{
				return { this->m_anchor.x, this->m_anchor.y, 180.0f, 50.0f };
			}

			std::int16_t m_def{};
			std::uintptr_t m_parent{};
			std::string m_buf{};
			float m_open_anim{};
		};

		class paintkit_sub_overlay : public xui::overlay
		{
		public:
			paintkit_sub_overlay( std::uintptr_t id, const xui::rect& anchor, std::int16_t def, std::uintptr_t parent ) : overlay{ id, anchor }, m_def{ def }, m_parent{ parent }
			{
				const auto it = skin_map( ).find( def );
				if ( it != skin_map( ).end( ) )
				{
					this->m_buf = std::to_string( it->second.paint_kit_id );
				}
			}

			[[nodiscard]] bool hit_test( float x, float y ) const override
			{
				return this->get_popup( ).contains( x, y );
			}

			bool process_input( const xui::input_state& input ) override
			{
				if ( this->m_closing )
				{
					return false;
				}

				const auto popup = this->get_popup( );
				if ( input.mouse_clicked && !popup.contains( input.mouse_x, input.mouse_y ) )
				{
					this->m_closing = true;
					return false;
				}

				return popup.contains( input.mouse_x, input.mouse_y );
			}

			void render( const xui::style& style, const xui::input_state& ) override
			{
				const auto dt = xdraw::delta_time( );
				const auto popup = this->get_popup( );

				const auto speed = this->m_closing ? 18.0f : 16.0f;
				const auto target = this->m_closing ? 0.0f : 1.0f;
				this->m_open_anim += ( target - this->m_open_anim ) * std::min( speed * dt, 1.0f );

				if ( this->m_open_anim < 0.01f && this->m_closing )
				{
					this->m_closed = true;
					return;
				}

				const auto et = xui::ease::out_cubic( this->m_open_anim );
				const auto alpha_mult = et;
				const auto animated_h = popup.h * et;
				const auto pr = style.popup_rounding;

				auto& dl = xdraw::get( xdraw::layer::top );

				auto bg = style.popup_bg;
				bg.a = static_cast< std::uint8_t >( bg.a * alpha_mult );
				auto border = xui::lighten( style.popup_border, 1.1f );
				border.a = static_cast< std::uint8_t >( border.a * alpha_mult );

				if ( !this->m_closing )
				{
					dl.rect_filled_blurred( popup.x, popup.y, popup.w, animated_h, xdraw::corner_radius{ pr } );
				}

				dl.rect_filled( popup.x, popup.y, popup.w, animated_h, bg, xdraw::corner_radius{ pr } );
				amphs_box_bg( dl, this->m_id, popup.x, popup.y, popup.w, animated_h, alpha_mult );
				dl.rect( popup.x, popup.y, popup.w, animated_h, border, xdraw::corner_radius{ pr } );

				if ( et < 0.2f )
				{
					return;
				}

				xui::draw::push_layer( xdraw::layer::top );
				dl.push_clip( popup.x, popup.y, popup.w, animated_h );

				xui::window_state ws{};
				ws.title = "##pk_sub";
				ws.bounds = popup;
				ws.cursor_x = style.window_pad_x;
				ws.cursor_y = style.window_pad_y;
				ws.is_child = true;

				auto& c = xui::ctx( );
				c.windows.push_back( std::move( ws ) );
				xui::push_id( this->m_id );

				const auto prev_inside = c.inside_overlay;
				c.inside_overlay = this->m_id;
				c.inside_overlay_parent = this->m_parent;

				if ( xui::text_input( "##pk_input", this->m_buf, 6, "paint kit id" ) )
				{
					const auto it = skin_map( ).find( this->m_def );
					if ( it != skin_map( ).end( ) )
					{
						// std::stoi joga com buffer vazio / nao-numerico
						const auto v = std::atoi( this->m_buf.c_str( ) );
						it->second.paint_kit_id = std::clamp( v, 0, 999999 );
					}
				}

				c.inside_overlay = prev_inside;
				c.inside_overlay_parent = xui::null_id;

				xui::pop_id( );
				c.windows.pop_back( );
				dl.pop_clip( );
				xui::draw::pop_layer( );
			}

		private:
			[[nodiscard]] xui::rect get_popup( ) const
			{
				return { this->m_anchor.x, this->m_anchor.y, 180.0f, 50.0f };
			}

			std::int16_t m_def{};
			std::uintptr_t m_parent{};
			std::string m_buf{};
			float m_open_anim{};
		};

		// ─── custom colors: uma cor por cor PROPRIA do skin ─────────────────
		// paintkit_colors::layout_for diz quantas e o que cada uma pinta (slot
		// g_vColorN, cluster da paleta do pattern ou canal de luva). Na primeira
		// vez que o skin aparece com custom colors as cores viram as ORIGINAIS do
		// kit (colors_kit marca isso). Config antiga (colors_kit 0) mantem o que
		// o usuario tinha nos slots c0..c3.
		[[nodiscard]] static inline bool needs_color_init( const settings::changer::applied_skin& skin, const features::changer::paintkit_colors::layout& l )
		{
			return skin.custom_colors && !l.pending && skin.paint_kit_id && skin.colors_kit != skin.paint_kit_id;
		}

		static inline void init_skin_colors( settings::changer::applied_skin& skin, const features::changer::paintkit_colors::layout& l )
		{
			using pk = features::changer::paintkit_colors;
			const auto legacy = skin.colors_kit == 0;
			std::uint32_t old[ settings::changer::applied_skin::k_max_colors ];
			std::copy( std::begin( skin.colors ), std::end( skin.colors ), std::begin( old ) );
			for ( auto i = 0; i < settings::changer::applied_skin::k_max_colors; ++i )
			{
				if ( i >= l.count )
				{
					skin.colors[ i ] = pk::k_unset;
					continue;
				}

				if ( legacy && l.kind[ i ] == pk::picker_kind::slot && l.index[ i ] < 4 && old[ l.index[ i ] ] != pk::k_unset )
				{
					skin.colors[ i ] = old[ l.index[ i ] ];
					continue;
				}

				skin.colors[ i ] = l.defaults[ i ];
			}

			skin.colors_kit = skin.paint_kit_id;
		}

		// picker -> config: branco puro opaco e o sentinela "cor original"
		[[nodiscard]] static inline std::uint32_t pack_skin_color( const xdraw::color& col )
		{
			const auto packed = ( static_cast< std::uint32_t >( col.a ) << 24 ) | ( static_cast< std::uint32_t >( col.b ) << 16 )
				| ( static_cast< std::uint32_t >( col.g ) << 8 ) | static_cast< std::uint32_t >( col.r );
			return packed == features::changer::paintkit_colors::k_unset ? 0xFFFFFFFEu : packed;
		}

		[[nodiscard]] static inline xdraw::color unpack_skin_color( std::uint32_t packed, std::uint32_t fallback )
		{
			if ( packed == features::changer::paintkit_colors::k_unset )
			{
				packed = fallback;
			}

			return xdraw::color{
				static_cast< std::uint8_t >( packed & 0xFF ),
				static_cast< std::uint8_t >( ( packed >> 8 ) & 0xFF ),
				static_cast< std::uint8_t >( ( packed >> 16 ) & 0xFF ),
				0xFF };
		}

		class colors_sub_overlay : public xui::overlay
		{
		public:
			colors_sub_overlay( std::uintptr_t id, const xui::rect& anchor, std::int16_t def, std::uintptr_t parent ) : overlay{ id, anchor }, m_def{ def }, m_parent{ parent }
			{
				const auto it = skin_map( ).find( def );
				if ( it != skin_map( ).end( ) )
				{
					this->m_buf = std::to_string( it->second.paint_kit_id );
				}
			}

			[[nodiscard]] bool hit_test( float x, float y ) const override
			{
				return this->get_popup( ).contains( x, y );
			}

			bool process_input( const xui::input_state& input ) override
			{
				if ( this->m_closing )
				{
					return false;
				}

				const auto popup = this->get_popup( );
				if ( input.mouse_clicked && !popup.contains( input.mouse_x, input.mouse_y ) )
				{
					this->m_closing = true;
					return false;
				}

				return popup.contains( input.mouse_x, input.mouse_y );
			}

			void render( const xui::style& style, const xui::input_state& ) override
			{
				const auto dt = xdraw::delta_time( );
				const auto popup = this->get_popup( );

				const auto speed = this->m_closing ? 18.0f : 16.0f;
				const auto target = this->m_closing ? 0.0f : 1.0f;
				this->m_open_anim += ( target - this->m_open_anim ) * std::min( speed * dt, 1.0f );

				if ( this->m_open_anim < 0.01f && this->m_closing )
				{
					this->m_closed = true;
					return;
				}

				const auto et = xui::ease::out_cubic( this->m_open_anim );
				const auto alpha_mult = et;
				const auto animated_h = popup.h * et;
				const auto pr = style.popup_rounding;

				auto& dl = xdraw::get( xdraw::layer::top );

				auto bg = style.popup_bg;
				bg.a = static_cast< std::uint8_t >( bg.a * alpha_mult );
				auto border = xui::lighten( style.popup_border, 1.1f );
				border.a = static_cast< std::uint8_t >( border.a * alpha_mult );

				if ( !this->m_closing )
				{
					dl.rect_filled_blurred( popup.x, popup.y, popup.w, animated_h, xdraw::corner_radius{ pr } );
				}

				dl.rect_filled( popup.x, popup.y, popup.w, animated_h, bg, xdraw::corner_radius{ pr } );
				amphs_box_bg( dl, this->m_id, popup.x, popup.y, popup.w, animated_h, alpha_mult );
				dl.rect( popup.x, popup.y, popup.w, animated_h, border, xdraw::corner_radius{ pr } );

				if ( et < 0.2f )
				{
					return;
				}

				xui::draw::push_layer( xdraw::layer::top );
				dl.push_clip( popup.x, popup.y, popup.w, animated_h );

				xui::window_state ws{};
				ws.title = "##cc_sub";
				ws.bounds = popup;
				ws.cursor_x = style.window_pad_x;
				ws.cursor_y = style.window_pad_y;
				ws.is_child = true;

				auto& c = xui::ctx( );
				c.windows.push_back( std::move( ws ) );
				xui::push_id( this->m_id );

				const auto prev_inside = c.inside_overlay;
				c.inside_overlay = this->m_id;
				c.inside_overlay_parent = this->m_parent;

				if ( const auto it = skin_map( ).find( this->m_def ); it != skin_map( ).end( ) )
				{
					// xui::checkbox exige um xui::setting (que se registra no sistema de
					// binds); a flag aqui e por-skin e vive no config, entao o toggle e
					// um botao simples que reflete o estado.
					if ( xui::button( it->second.custom_colors ? "custom colors: on" : "custom colors: off", 190.0f, 22.0f ) )
					{
						it->second.custom_colors = !it->second.custom_colors;
					}

					const auto l = features::changer::paintkit_colors::layout_for( this->m_def, it->second.paint_kit_id );
					if ( needs_color_init( it->second, l ) )
					{
						init_skin_colors( it->second, l );
						this->m_colors_initialized = false;
					}

					if ( it->second.custom_colors && l.pending )
					{
						xui::text( "reading skin colors...", tokens::col_text_dim );
					}
					else if ( it->second.custom_colors && !l.count )
					{
						xui::text( "no paint to recolor", tokens::col_text_dim );
					}

					// ⚠️ xui::color_picker GUARDA O ENDERECO da cor dentro do overlay e
					// escreve nele nos frames seguintes. Passar uma variavel local
					// deixava um ponteiro pendurado pra stack morta: os quadradinhos
					// nunca mudavam e a barra de alpha desenhava lixo (aparecia verde).
					// Por isso a cor vive num storage estavel, indexado por (def, i).
					static std::unordered_map<std::uint64_t, xdraw::color> storage{};

					// Color_t da Source 2: R no byte BAIXO, A no alto.
					for ( auto i = 0; it->second.custom_colors && i < l.count; ++i )
					{
						const auto key = (static_cast<std::uint64_t>(active_loadout_team()) << 32) | ( static_cast< std::uint64_t >( static_cast< std::uint16_t >( this->m_def ) ) << 8 ) | static_cast< std::uint64_t >( i );
						const auto packed = it->second.colors[ i ];

						auto [slot, inserted] = storage.try_emplace( key );
						if ( inserted || !this->m_colors_initialized )
						{
							slot->second = unpack_skin_color( packed, l.defaults[ i ] );
						}

						static constexpr const char* labels[ 8 ]{ "##cc0", "##cc1", "##cc2", "##cc3", "##cc4", "##cc5", "##cc6", "##cc7" };
						// Reset (clique direito) = cor original do paint kit
						xui::next_color_default( unpack_skin_color( features::changer::paintkit_colors::k_unset, l.defaults[ i ] ) );
						xui::color_picker( labels[ i ], slot->second );

						// o picker escreve direto no slot; espelha de volta no config
						// (so quando mudou: a cor original fica como esta)
						const auto now = pack_skin_color( slot->second );
						if ( now != pack_skin_color( unpack_skin_color( packed, l.defaults[ i ] ) ) )
						{
							it->second.colors[ i ] = now;
						}

						if ( i % 4 != 3 && i + 1 < l.count )
						{
							xui::layout::same_line( );
						}
					}
				}

				this->m_colors_initialized = true;

				c.inside_overlay = prev_inside;
				c.inside_overlay_parent = xui::null_id;

				xui::pop_id( );
				c.windows.pop_back( );
				dl.pop_clip( );
				xui::draw::pop_layer( );
			}

		private:
			bool m_colors_initialized{};

			[[nodiscard]] xui::rect get_popup( ) const
			{
				auto rows{ 1 };
				if ( const auto it = skin_map( ).find( this->m_def ); it != skin_map( ).end( ) && it->second.custom_colors )
				{
					const auto l = features::changer::paintkit_colors::layout_for( this->m_def, it->second.paint_kit_id );
					rows = l.count ? ( l.count + 3 ) / 4 : 1;
				}

				return { this->m_anchor.x, this->m_anchor.y, 210.0f, 56.0f + 22.0f * static_cast< float >( rows ) };
			}

			std::int16_t m_def{};
			std::uintptr_t m_parent{};
			std::string m_buf{};
			float m_open_anim{};
		};

		class skin_context_overlay : public xui::overlay
		{
		public:
			skin_context_overlay( std::uintptr_t id, const xui::rect& anchor, std::int16_t def, std::string weapon_name, std::string skin_name ) : overlay{ id, anchor }, m_def{ def }, m_weapon_name{ std::move( weapon_name ) }, m_skin_name{ std::move( skin_name ) }
			{
				this->m_hover_anims.fill( 0.0f );
				this->m_item_anims.fill( 0.0f );
			}

			[[nodiscard]] bool hit_test( float x, float y ) const override
			{
				return this->get_popup( ).contains( x, y );
			}

			bool process_input( const xui::input_state& input ) override
			{
				if ( this->m_closing )
				{
					return false;
				}

				if ( this->m_sub_id != xui::null_id )
				{
					if ( const auto sub = xui::overlays::find( this->m_sub_id ) )
					{
						if ( sub->hit_test( input.mouse_x, input.mouse_y ) )
						{
							return false;
						}
					}
					else
					{
						this->m_sub_id = xui::null_id;
					}
				}

				const auto popup = this->get_popup( );

				if ( ( input.mouse_clicked || input.rmb_clicked ) && !popup.contains( input.mouse_x, input.mouse_y ) )
				{
					this->m_closing = true;

					if ( this->m_sub_id != xui::null_id )
					{
						xui::overlays::close( this->m_sub_id );
					}

					return true;
				}

				if ( !input.mouse_clicked || !popup.contains( input.mouse_x, input.mouse_y ) )
				{
					return popup.contains( input.mouse_x, input.mouse_y );
				}

				for ( auto i = 1; i < k_item_count; ++i )
				{
					const auto ir = this->get_item_rect( popup, i );
					if ( !ir.contains( input.mouse_x, input.mouse_y ) )
					{
						continue;
					}

					if (i >= 1 && i <= 5) (void) skin_edit(this->m_def);
					const auto it = skin_map( ).find( this->m_def );
					if ( it == skin_map( ).end( ) )
					{
						return true;
					}

					if ( i == 1 )
					{
						it->second.stattrak = !it->second.stattrak;
					}
					else if ( i == 2 || i == 3 || i == 4 || i == 5 )
					{
						if ( this->m_sub_id != xui::null_id )
						{
							xui::overlays::close( this->m_sub_id );
						}

						const auto sub_anchor = xui::rect{ popup.right( ) + 4.0f, ir.y, 0.0f, 0.0f };
						this->m_sub_id = this->m_id ^ ( ( i == 2 ) ? 0x77711ull : ( i == 3 ) ? 0x77722ull : ( i == 4 ) ? 0x77733ull : 0x77744ull );

						if ( i == 2 )
						{
							xui::overlays::add( std::make_unique<wear_sub_overlay>( this->m_sub_id, sub_anchor, this->m_def, this->m_id ) );
						}
						else if ( i == 3 )
						{
							xui::overlays::add( std::make_unique<seed_sub_overlay>( this->m_sub_id, sub_anchor, this->m_def, this->m_id ) );
						}
						else if ( i == 4 )
						{
							xui::overlays::add( std::make_unique<paintkit_sub_overlay>( this->m_sub_id, sub_anchor, this->m_def, this->m_id ) );
						}
						else
						{
							xui::overlays::add( std::make_unique<colors_sub_overlay>( this->m_sub_id, sub_anchor, this->m_def, this->m_id ) );
						}
					}
					else if ( i == 6 )
					{
						skin_map( ).erase( this->m_def );

						this->m_closing = true;

						if ( this->m_sub_id != xui::null_id )
						{
							xui::overlays::close( this->m_sub_id );
						}
					}

					return true;
				}

				return true;
			}

			void render( const xui::style& style, const xui::input_state& input ) override
			{
				if ( this->m_sub_id != xui::null_id )
				{
					xui::overlays::touch( this->m_sub_id );
				}

				const auto dt = xdraw::delta_time( );
				const auto popup = this->get_popup( );
				auto& dl = xdraw::get( xdraw::layer::top );

				const auto speed = this->m_closing ? 18.0f : 16.0f;
				const auto target = this->m_closing ? 0.0f : 1.0f;
				this->m_open_anim += ( target - this->m_open_anim ) * std::min( speed * dt, 1.0f );

				if ( this->m_open_anim < 0.01f && this->m_closing )
				{
					this->m_closed = true;
					return;
				}

				const auto ease_t = xui::ease::out_cubic( this->m_open_anim );
				const auto alpha_mult = ease_t;
				const auto animated_h = popup.h * ease_t;
				const auto pr = style.popup_rounding;

				auto bg = style.popup_bg;
				bg.a = static_cast< std::uint8_t >( bg.a * alpha_mult );
				auto border = xui::lighten( style.popup_border, 1.1f );
				border.a = static_cast< std::uint8_t >( border.a * alpha_mult );

				if ( !this->m_closing )
				{
					dl.rect_filled_blurred( popup.x, popup.y, popup.w, animated_h, xdraw::corner_radius{ pr } );
				}

				dl.rect_filled( popup.x, popup.y, popup.w, animated_h, bg, xdraw::corner_radius{ pr } );
				amphs_box_bg( dl, this->m_id, popup.x, popup.y, popup.w, animated_h, alpha_mult );
				dl.rect( popup.x, popup.y, popup.w, animated_h, border, xdraw::corner_radius{ pr } );

				dl.push_clip( popup.x, popup.y, popup.w, animated_h );

				const auto& shown_skin = skin_view(this->m_def);

				for ( auto i = 0; i < k_item_count; ++i )
				{
					const auto ir = this->get_item_rect( popup, i );
					const auto item_delay = i * 0.04f;
					const auto item_progress = std::clamp( ( this->m_open_anim - item_delay ) / ( 1.0f - std::min( item_delay, 0.3f ) ), 0.0f, 1.0f );
					auto& ia = this->m_item_anims[ i ];
					ia = std::min( ia + 20.0f * dt, item_progress );

					const auto item_ease = xui::ease::out_cubic( ia );
					const auto item_alpha = item_ease * alpha_mult;
					const auto slide = ( 1.0f - item_ease ) * 6.0f;

					if ( i == 0 )
					{
						char header[ 128 ]{};
						if ( !this->m_skin_name.empty( ) )
						{
							std::snprintf( header, sizeof( header ), "%s | %s", this->m_weapon_name.c_str( ), this->m_skin_name.c_str( ) );
						}
						else
						{
							std::snprintf( header, sizeof( header ), "%s", this->m_weapon_name.c_str( ) );
						}

						auto col = style.text;
						col.a = static_cast< std::uint8_t >( col.a * item_alpha );

						const auto trunc = xui::truncate( header, ir.w - 16.0f );
						const auto [tw, th] = xdraw::measure_text( trunc );
						dl.text( ir.x + 8.0f, ir.y + ( k_item_h - th ) * 0.5f + slide, trunc, col );
						continue;
					}

					if ( i == k_item_count - 1 )
					{
						auto sep = style.separator;
						sep.a = static_cast< std::uint8_t >( sep.a * item_alpha );
						dl.line( ir.x + 6.0f, ir.y + slide, ir.right( ) - 6.0f, ir.y + slide, sep, 1.0f );
					}

					const auto is_hovered = !this->m_closing && ir.contains( input.mouse_x, input.mouse_y );
					auto& ha = this->m_hover_anims[ i ];
					ha += ( ( is_hovered ? 1.0f : 0.0f ) - ha ) * std::min( 18.0f * dt, 1.0f );

					if ( ha > 0.01f )
					{
						auto hov = style.combo_popup_item_hovered;
						hov.a = static_cast< std::uint8_t >( hov.a * item_alpha * ha );
						const auto first = ( i == 1 );
						const auto last = ( i == k_item_count - 1 );
						dl.rect_filled( ir.x, ir.y + slide, ir.w, ir.h, hov, xdraw::corner_radius{ first ? pr : 0.0f, first ? pr : 0.0f, last ? pr : 0.0f, last ? pr : 0.0f } );
					}

					if ( i == k_item_count - 1 )
					{
						auto col = xdraw::color{ 235, 75, 75, 230 };
						col = xui::lerp( col, xdraw::color{ 255, 100, 100, 255 }, ha );
						col.a = static_cast< std::uint8_t >( col.a * item_alpha );

						const auto [tw, th] = xdraw::measure_text( "remove skin" );
						dl.text( ir.x + 8.0f, ir.y + ( k_item_h - th ) * 0.5f + slide, "remove skin", col );
						continue;
					}

					static constexpr const char* labels[ ]{ "", "stattrak", "wear", "seed", "paint kit", "custom colors" };

					std::string value;
					if ( true )
					{
						if ( i == 1 )
						{
							value = shown_skin.stattrak ? "on" : "off";
						}
						else if ( i == 2 )
						{
							value = format_wear( shown_skin.wear );
						}
						else if ( i == 3 )
						{
							value = std::to_string( shown_skin.seed );
						}
						else if ( i == 4 )
						{
							value = std::to_string( shown_skin.paint_kit_id );
						}
						else if ( i == 5 )
						{
							value = shown_skin.custom_colors ? "on" : "off";
						}
					}
					else
					{
						value = "-";
					}

					auto label_col = style.text_dim;
					label_col.a = static_cast< std::uint8_t >( label_col.a * item_alpha );

					auto val_col = style.text;
					val_col = xui::lerp( val_col, xui::lighten( val_col, 1.3f ), ha );
					val_col.a = static_cast< std::uint8_t >( val_col.a * item_alpha );

					const auto [lw, lh] = xdraw::measure_text( labels[ i ] );
					dl.text( ir.x + 8.0f, ir.y + ( k_item_h - lh ) * 0.5f + slide, labels[ i ], label_col );

					const auto [vw, vh] = xdraw::measure_text( value );
					dl.text( ir.right( ) - vw - 8.0f, ir.y + ( k_item_h - vh ) * 0.5f + slide, value, val_col );
				}

				dl.pop_clip( );
			}

		private:
			// 0 titulo, 1 stattrak, 2 wear, 3 seed, 4 paint kit, 5 custom colors, 6 remove
			static constexpr auto k_item_count{ 7 };
			static constexpr auto k_item_h{ 24.0f };
			static constexpr auto k_pad{ 4.0f };
			static constexpr auto k_popup_w{ 200.0f };

			[[nodiscard]] xui::rect get_popup( ) const
			{
				const auto h = k_pad * 2.0f + k_item_h * static_cast< float >( k_item_count );
				return { this->m_anchor.x, this->m_anchor.y, k_popup_w, h };
			}

			[[nodiscard]] xui::rect get_item_rect( const xui::rect& popup, int index ) const
			{
				return { popup.x + k_pad, popup.y + k_pad + static_cast< float >( index ) * k_item_h, popup.w - k_pad * 2.0f, k_item_h };
			}

			std::int16_t m_def{};
			std::string m_weapon_name{};
			std::string m_skin_name{};
			std::uintptr_t m_sub_id{ xui::null_id };
			float m_open_anim{};
			std::array<float, 5> m_hover_anims{};
			std::array<float, 5> m_item_anims{};
		};

		// Popup de "remover" no mesmo estilo do popup de skin (titulo + item vermelho).
		// Usado no botao direito dos cards de agente e do custom player model.
		class remove_context_overlay : public xui::overlay
		{
		public:
			using action_t = void ( * )( );

			remove_context_overlay( std::uintptr_t id, const xui::rect& anchor, std::string title, const char* label, action_t action )
				: overlay{ id, anchor }, m_title{ std::move( title ) }, m_label{ label }, m_action{ action } {}

			[[nodiscard]] bool hit_test( float x, float y ) const override
			{
				return this->get_popup( ).contains( x, y );
			}

			bool process_input( const xui::input_state& input ) override
			{
				if ( this->m_closing )
				{
					return false;
				}

				const auto popup = this->get_popup( );
				const auto inside = popup.contains( input.mouse_x, input.mouse_y );

				if ( ( input.mouse_clicked || input.rmb_clicked ) && !inside )
				{
					this->m_closing = true;
					return true;
				}

				if ( input.mouse_clicked && inside && this->get_item_rect( popup, 1 ).contains( input.mouse_x, input.mouse_y ) )
				{
					if ( this->m_action )
					{
						this->m_action( );
					}

					this->m_closing = true;
					return true;
				}

				return inside;
			}

			void render( const xui::style& style, const xui::input_state& input ) override
			{
				const auto dt = xdraw::delta_time( );
				const auto popup = this->get_popup( );
				auto& dl = xdraw::get( xdraw::layer::top );

				const auto speed = this->m_closing ? 18.0f : 16.0f;
				const auto target = this->m_closing ? 0.0f : 1.0f;
				this->m_open_anim += ( target - this->m_open_anim ) * std::min( speed * dt, 1.0f );

				if ( this->m_open_anim < 0.01f && this->m_closing )
				{
					this->m_closed = true;
					return;
				}

				const auto et = xui::ease::out_cubic( this->m_open_anim );
				const auto animated_h = popup.h * et;
				const auto pr = style.popup_rounding;

				auto bg = style.popup_bg;
				bg.a = static_cast< std::uint8_t >( bg.a * et );

				if ( !this->m_closing )
				{
					dl.rect_filled_blurred( popup.x, popup.y, popup.w, animated_h, xdraw::corner_radius{ pr } );
				}

				dl.rect_filled( popup.x, popup.y, popup.w, animated_h, bg, xdraw::corner_radius{ pr } );
				amphs_box_bg( dl, this->m_id, popup.x, popup.y, popup.w, animated_h, et );
				dl.push_clip( popup.x, popup.y, popup.w, animated_h );

				{
					const auto ir = this->get_item_rect( popup, 0 );
					auto col = style.text;
					col.a = static_cast< std::uint8_t >( col.a * et );

					const auto trunc = xui::truncate( this->m_title, popup.w - 16.0f );
					const auto [tw, th] = xdraw::measure_text( trunc );
					dl.text( ir.x + 8.0f, ir.y + ( k_item_h - th ) * 0.5f, trunc, col );
				}

				{
					const auto ir = this->get_item_rect( popup, 1 );
					const auto hovered = !this->m_closing && ir.contains( input.mouse_x, input.mouse_y );
					this->m_hover += ( ( hovered ? 1.0f : 0.0f ) - this->m_hover ) * std::min( 18.0f * dt, 1.0f );

					auto col = xdraw::color{ 235, 75, 75, 230 };
					col = xui::lerp( col, xdraw::color{ 255, 100, 100, 255 }, this->m_hover );
					col.a = static_cast< std::uint8_t >( col.a * et );

					const auto [tw, th] = xdraw::measure_text( this->m_label );
					dl.text( ir.x + 8.0f, ir.y + ( k_item_h - th ) * 0.5f, this->m_label, col );
				}

				dl.pop_clip( );
			}

		private:
			static constexpr auto k_item_h{ 26.0f };
			static constexpr auto k_pad{ 4.0f };

			[[nodiscard]] xui::rect get_popup( ) const
			{
				return { this->m_anchor.x, this->m_anchor.y, 170.0f, k_pad * 2.0f + k_item_h * 2.0f };
			}

			[[nodiscard]] xui::rect get_item_rect( const xui::rect& popup, int index ) const
			{
				return { popup.x + k_pad, popup.y + k_pad + static_cast< float >( index ) * k_item_h, popup.w - k_pad * 2.0f, k_item_h };
			}

			std::string m_title{};
			const char* m_label{};
			action_t m_action{};
			float m_open_anim{};
			float m_hover{};
		};

		static inline void draw_agent_team_card( const xui::rect& card, int team, float fade_alpha )
		{
			auto& econ = features::changer::g_econ_item_system;
			auto& dl = xui::draw::current( );
			const auto& input = xui::ctx( ).input;

			const auto& sel = settings::g_changer.agents;
			const auto selected_def = ( team == 3 ) ? sel.ct_def : sel.t_def;
			const auto def = ( selected_def != 0 ) ? econ.find_def( selected_def ) : nullptr;

			const features::changer::econ_item_system::item_def* default_agent{ nullptr };

			for ( const auto a : econ.agents( ) )
			{
				const auto agent_team = a->team( );
				if ( agent_team == team || agent_team == 0 )
				{
					default_agent = a;
					break;
				}
			}

			const auto image_h = std::floor( card.h * k_image_h_ratio );
			const auto* clip_win = xui::layout::current_window( ); // so a parte visivel do card (ver draw_cosmetic_tile)
			const auto hovered = !xui::ctx( ).overlay_blocking( ) && input.in_rect( card ) && ( !clip_win || input.in_rect( clip_win->bounds ) );
			// hover sem fade: estado solido, liga/desliga direto
			const auto hover_anim = hovered ? 1.0f : 0.0f;

			auto card_bg = tokens::col_card;
			card_bg = xui::lerp( card_bg, xui::lighten( card_bg, 1.4f ), hover_anim * 0.5f );
			card_bg.a = static_cast< std::uint8_t >( card_bg.a * fade_alpha );
			dl.rect_filled( card.x, card.y, card.w, card.h, card_bg, xdraw::corner_radius{ tokens::btn_rounding } );

			if ( def )
			{
				auto bcol = tokens::col_accent;
				bcol.a = static_cast< std::uint8_t >( bcol.a * fade_alpha );
				dl.rect( card.x, card.y, card.w, card.h, bcol, xdraw::corner_radius{ tokens::btn_rounding }, 1.0f );
			}

			const auto img_source = def ? def : default_agent;
			if ( img_source )
			{
				const auto img = econ.get_skin_image( img_source->image_inventory );
				if ( img )
				{
					const auto target_h = image_h - 12.0f;
					const auto aspect = static_cast< float >( img->width ) / static_cast< float >( img->height );
					auto iw = target_h * aspect;
					auto ih = target_h;

					if ( iw > card.w - 12.0f )
					{
						iw = card.w - 12.0f;
						ih = iw / aspect;
					}

					const auto ix = std::floor( card.x + ( card.w - iw ) * 0.5f );
					const auto iy = std::floor( card.y + ( image_h - ih ) * 0.5f );
					const auto alpha = def ? 255.0f : 100.0f;
					const auto tint = xdraw::color{ 255, 255, 255, static_cast< std::uint8_t >( alpha * fade_alpha ) };

					dl.image( ix, iy, iw, ih, img->srv.Get( ), tint );
				}
			}

			const auto name_y = card.y + image_h + k_rarity_bar_h + 4.0f;
			const auto label = def ? def->localized_name : ( team == 3 ? "CT" : "T" );

			auto ncol = xui::lerp( tokens::col_text_dim, tokens::col_text, hover_anim );
			ncol.a = static_cast< std::uint8_t >( ncol.a * fade_alpha );

			const auto ntrunc = xui::truncate( label, card.w - 12.0f );
			const auto [nw, nh] = xdraw::measure_text( ntrunc );
			dl.text( std::floor( card.x + ( card.w - nw ) * 0.5f ), std::floor( name_y ), ntrunc, ncol );

			if ( def )
			{
				const auto team_label = ( team == 3 ) ? "CT" : "T";
				auto team_col = tokens::col_text_dim;
				team_col.a = static_cast< std::uint8_t >( 180.0f * fade_alpha );
				dl.text( card.x + 6.0f, card.y + 4.0f, team_label, team_col );
			}

			if ( hovered && input.mouse_clicked )
			{
				skins_ui.browsing_agent_team = team;
				request_page( skins_page::browser, 0 );
			}

			// botao direito no card do time = popup de remover o agente equipado
			if ( hovered && input.rmb_clicked && def )
			{
				const auto ctx_id = xui::fnv1a( "agent_ctx" ) ^ static_cast< std::uintptr_t >( team );

				if ( xui::overlays::is_open( ctx_id ) )
				{
					xui::overlays::close( ctx_id );
				}
				else
				{
					const auto action = ( team == 3 )
						? +[ ]( ) { settings::g_changer.agents.ct_def = 0; }
						: +[ ]( ) { settings::g_changer.agents.t_def = 0; };

					xui::overlays::add( std::make_unique<remove_context_overlay>(
						ctx_id, xui::rect{ input.mouse_x, input.mouse_y, 0.0f, 0.0f },
						def->localized_name, "remove agent", action ) );
				}
			}
		}

		// Alvos do browser de custom model. -1 = o proprio player (changer), -2/-3 =
		// modelos dos OUTROS pawns por relacao (inimigos/aliados — pedido do Discord:
		// team/enemy em vez de CT/T, pra sobreviver ao swap de lado). Os structs de
		// config sao tipos diferentes com os mesmos campos, dai a view por ponteiros.
		struct model_target
		{
			xui::setting* enabled{};
			config::str* path{};
			config::str* name{};
			const char* title{};
		};

		static inline model_target custom_model_target( int browsing )
		{
			auto& p = settings::g_esp.m_player;

			switch ( browsing )
			{
			case -2:
				return { &p.m_enemy_model.enabled, &p.m_enemy_model.path, &p.m_enemy_model.name, "Enemies" };
			case -3:
				return { &p.m_team_model.enabled, &p.m_team_model.path, &p.m_team_model.name, "Teammates" };
			default:
			{
				auto& c = settings::g_changer.player_model;
				return { &c.enabled, &c.path, &c.name, "Custom" };
			}
			}
		}

		// Quadradinhos da aba agents: custom player model (local, inimigos, aliados).
		// Mesmo formato dos cards de CT/T — preview em cima, nome embaixo, borda de
		// accent quando ativo. `target` e o browsing_agent_team correspondente.
		static inline void draw_custom_model_card( const xui::rect& card, float fade_alpha, int target )
		{
			auto& dl = xui::draw::current( );
			const auto& input = xui::ctx( ).input;

			const auto t = custom_model_target( target );
			auto& enabled = t.enabled->value;
			auto& path = t.path->value;
			auto& name = t.name->value;
			const auto active = enabled && !path.empty( );

			const auto image_h = std::floor( card.h * k_image_h_ratio );
			const auto* clip_win = xui::layout::current_window( ); // so a parte visivel do card (ver draw_cosmetic_tile)
			const auto hovered = !xui::ctx( ).overlay_blocking( ) && input.in_rect( card ) && ( !clip_win || input.in_rect( clip_win->bounds ) );
			const auto hover_anim = hovered ? 1.0f : 0.0f;

			auto card_bg = tokens::col_card;
			card_bg = xui::lerp( card_bg, xui::lighten( card_bg, 1.4f ), hover_anim * 0.5f );
			card_bg.a = static_cast< std::uint8_t >( card_bg.a * fade_alpha );
			dl.rect_filled( card.x, card.y, card.w, card.h, card_bg, xdraw::corner_radius{ tokens::btn_rounding } );

			if ( active )
			{
				auto bcol = tokens::col_accent;
				bcol.a = static_cast< std::uint8_t >( bcol.a * fade_alpha );
				dl.rect( card.x, card.y, card.w, card.h, bcol, xdraw::corner_radius{ tokens::btn_rounding }, 1.0f );
			}

			// preview do pack, se houver; senao um marcador discreto
			const custom_preview* img{ nullptr };
			if ( active )
			{
				std::lock_guard lock{ features::changer::player_model::g_models_mutex };
				for ( const auto& m : features::changer::player_model::g_models )
				{
					if ( m.rel == path )
					{
						img = get_custom_preview( m.preview );
						break;
					}
				}
			}

			if ( img )
			{
				const auto target_h = image_h - 12.0f;
				const auto aspect = static_cast< float >( img->width ) / static_cast< float >( img->height );
				auto iw = target_h * aspect;
				auto ih = target_h;

				if ( iw > card.w - 12.0f )
				{
					iw = card.w - 12.0f;
					ih = iw / aspect;
				}

				const auto ix = std::floor( card.x + ( card.w - iw ) * 0.5f );
				const auto iy = std::floor( card.y + ( image_h - ih ) * 0.5f );
				dl.image( ix, iy, iw, ih, img->srv.Get( ), xdraw::corner_radius{ 4.0f },
					xdraw::color{ 255, 255, 255, static_cast< std::uint8_t >( 255.0f * fade_alpha ) } );
			}
			// sem preview: card fica so com o nome embaixo, igual CT/T sem agente
			// (o marcador de boneco + tag "MODEL" sairam a pedido — 2026-08-29)

			const auto name_y = card.y + image_h + k_rarity_bar_h + 4.0f;
			const auto label = ( active && !name.empty( ) ) ? name : std::string{ t.title };

			auto ncol = xui::lerp( tokens::col_text_dim, tokens::col_text, hover_anim );
			ncol.a = static_cast< std::uint8_t >( ncol.a * fade_alpha );

			const auto ntrunc = xui::truncate( label, card.w - 12.0f );
			const auto [nw, nh] = xdraw::measure_text( ntrunc );
			dl.text( std::floor( card.x + ( card.w - nw ) * 0.5f ), std::floor( name_y ), ntrunc, ncol );

			if ( hovered && input.mouse_clicked )
			{
				features::changer::player_model::scan_once( );
				skins_ui.browsing_agent_team = target;
				request_page( skins_page::browser, 0 );
			}

			// botao direito no card = popup de remover (mesmo estilo do popup de skin)
			if ( hovered && input.rmb_clicked && active )
			{
				const auto ctx_id = xui::fnv1a( "pmodel_ctx" ) + static_cast< std::uintptr_t >( -target );

				if ( xui::overlays::is_open( ctx_id ) )
				{
					xui::overlays::close( ctx_id );
				}
				else
				{
					// action_t e ponteiro de funcao (sem captures) — uma por alvo
					const auto action = ( target == -2 )
						? +[ ]( )
						{
							auto& c = settings::g_esp.m_player.m_enemy_model;
							c.enabled.value = false;
							c.path.value.clear( );
							c.name.value.clear( );
						}
						: ( target == -3 )
						? +[ ]( )
						{
							auto& c = settings::g_esp.m_player.m_team_model;
							c.enabled.value = false;
							c.path.value.clear( );
							c.name.value.clear( );
						}
						: +[ ]( )
						{
							auto& c = settings::g_changer.player_model;
							c.enabled.value = false;
							c.path.value.clear( );
							c.name.value.clear( );
						};

					xui::overlays::add( std::make_unique<remove_context_overlay>(
						ctx_id, xui::rect{ input.mouse_x, input.mouse_y, 0.0f, 0.0f },
						name.empty( ) ? std::string{ "custom model" } : name,
						"remove model",
						action ) );
				}
			}
		}

		// Clicking a pack selects it for inspection; Equip commits it separately.
		static inline void draw_custom_model_tile( const xui::rect& card, const features::changer::player_model::entry& model, bool is_equipped, float fade_alpha, int target )
		{
			auto& dl = xui::draw::current( );
			const auto& input = xui::ctx( ).input;


			const auto image_h = std::floor( card.h * k_image_h_ratio );
			const auto* clip_win = xui::layout::current_window( ); // so a parte visivel do card (ver draw_cosmetic_tile)
			const auto hovered = !xui::ctx( ).overlay_blocking( ) && input.in_rect( card ) && ( !clip_win || input.in_rect( clip_win->bounds ) );
			const auto hover_anim = hovered ? 1.0f : 0.0f;

			auto card_bg = tokens::col_card;
			card_bg = xui::lerp( card_bg, xui::lighten( card_bg, 1.4f ), hover_anim * 0.5f );
			card_bg.a = static_cast< std::uint8_t >( card_bg.a * fade_alpha );
			dl.rect_filled( card.x, card.y, card.w, card.h, card_bg, xdraw::corner_radius{ tokens::btn_rounding } );

			if ( model_inspection.target == target && model_inspection.path == model.rel )
			{
				auto bcol = tokens::col_accent;
				bcol.a = static_cast< std::uint8_t >( bcol.a * fade_alpha );
				dl.rect( card.x, card.y, card.w, card.h, bcol, xdraw::corner_radius{ tokens::btn_rounding }, 1.0f );
			}

			if ( const auto img = get_custom_preview( model.preview ) )
			{
				const auto target_h = image_h - 12.0f;
				const auto aspect = static_cast< float >( img->width ) / static_cast< float >( img->height );
				auto iw = target_h * aspect;
				auto ih = target_h;

				if ( iw > card.w - 12.0f )
				{
					iw = card.w - 12.0f;
					ih = iw / aspect;
				}

				dl.image( std::floor( card.x + ( card.w - iw ) * 0.5f ), std::floor( card.y + ( image_h - ih ) * 0.5f ),
					iw, ih, img->srv.Get( ), xdraw::corner_radius{ 4.0f },
					xdraw::color{ 255, 255, 255, static_cast< std::uint8_t >( 255.0f * fade_alpha ) } );
			}
			else
			{
				// sem imagem no pack: iniciais do modelo como placeholder
				const auto initial = model.name.empty( ) ? std::string{ "?" } : model.name.substr( 0, 2 );
				auto col = tokens::col_text_dim;
				col.a = static_cast< std::uint8_t >( 150.0f * fade_alpha );

				const auto [tw, th] = xdraw::measure_text( initial );
				dl.text( std::floor( card.x + ( card.w - tw ) * 0.5f ), std::floor( card.y + ( image_h - th ) * 0.5f ), initial, col );
			}

			const auto name_y = card.y + image_h + k_rarity_bar_h + 4.0f;

			auto ncol = xui::lerp( tokens::col_text_dim, tokens::col_text, hover_anim );
			ncol.a = static_cast< std::uint8_t >( ncol.a * fade_alpha );

			const auto ntrunc = xui::truncate( model.name, card.w - 12.0f );
			const auto [nw, nh] = xdraw::measure_text( ntrunc );
			dl.text( std::floor( card.x + ( card.w - nw ) * 0.5f ), std::floor( name_y ), ntrunc, ncol );

			if ( is_equipped )
			{
				auto mark = tokens::col_accent;
				mark.a = static_cast<std::uint8_t>( 220.0f * fade_alpha );
				dl.circle_filled( card.right( ) - 8.0f, card.y + 8.0f, 2.5f, mark );
			}
			if ( hovered && input.mouse_clicked )
			{
				model_inspection.target = target;
				model_inspection.path = model.rel;
				model_inspection.name = model.name;
				model_inspection.image = model.preview;
			}
		}

		// Card da grade de custom weapon model (modal da arma). Devolve true no
		// clique. `clip` = janela com scroll: clique fora dela nao conta.
		static inline bool draw_weapon_model_tile( const xui::rect& card, const xui::rect& clip, std::string_view label,
			ID3D11ShaderResourceView* srv, int img_w, int img_h, std::string_view placeholder, bool equipped, bool fits, float fade_alpha,
			std::string_view sub = {} )
		{
			auto& dl = xui::draw::current( );
			const auto& input = xui::ctx( ).input;

			const auto image_h = std::floor( card.h * k_image_h_ratio );
			const auto hovered = !xui::ctx( ).overlay_blocking( ) && input.in_rect( card ) && input.in_rect( clip );
			const auto hover_anim = hovered ? 1.0f : 0.0f;

			auto card_bg = tokens::col_card;
			card_bg = xui::lerp( card_bg, xui::lighten( card_bg, 1.4f ), hover_anim * 0.5f );
			card_bg.a = static_cast< std::uint8_t >( card_bg.a * fade_alpha );
			dl.rect_filled( card.x, card.y, card.w, card.h, card_bg, xdraw::corner_radius{ tokens::btn_rounding } );

			if ( equipped )
			{
				auto bcol = tokens::col_accent;
				bcol.a = static_cast< std::uint8_t >( bcol.a * fade_alpha );
				dl.rect( card.x, card.y, card.w, card.h, bcol, xdraw::corner_radius{ tokens::btn_rounding }, 1.0f );
			}

			if ( srv && img_w > 0 && img_h > 0 )
			{
				const auto target_h = image_h - 12.0f;
				const auto aspect = static_cast< float >( img_w ) / static_cast< float >( img_h );
				auto iw = target_h * aspect;
				auto ih = target_h;

				if ( iw > card.w - 12.0f )
				{
					iw = card.w - 12.0f;
					ih = iw / aspect;
				}

				dl.image( std::floor( card.x + ( card.w - iw ) * 0.5f ), std::floor( card.y + ( image_h - ih ) * 0.5f ),
					iw, ih, srv, xdraw::corner_radius{ 4.0f },
					xdraw::color{ 255, 255, 255, static_cast< std::uint8_t >( 255.0f * fade_alpha ) } );
			}
			else
			{
				auto col = tokens::col_text_dim;
				col.a = static_cast< std::uint8_t >( 150.0f * fade_alpha );
				const auto [tw, th] = xdraw::measure_text( placeholder );
				dl.text( std::floor( card.x + ( card.w - tw ) * 0.5f ), std::floor( card.y + ( image_h - th ) * 0.5f ), placeholder, col );
			}

			// ponto de accent = o nome do arquivo bate com o modelo stock da arma
			// aberta (pack feito pra ela, rig certo)
			if ( fits )
			{
				auto dot = tokens::col_accent;
				dot.a = static_cast< std::uint8_t >( 220.0f * fade_alpha );
				dl.circle_filled( card.right( ) - 8.0f, card.y + 8.0f, 2.5f, dot );
			}

			const auto name_y = card.y + image_h + k_rarity_bar_h + 4.0f;

			auto ncol = xui::lerp( tokens::col_text_dim, tokens::col_text, hover_anim );
			ncol.a = static_cast< std::uint8_t >( ncol.a * fade_alpha );

			const auto ntrunc = xui::truncate( label, card.w - 12.0f );
			const auto [nw, nh] = xdraw::measure_text( ntrunc );
			dl.text( std::floor( card.x + ( card.w - nw ) * 0.5f ), std::floor( name_y ), ntrunc, ncol );

			// "bone · ak47": de onde veio e qual arquivo — dois "beast" de packs
			// diferentes nao parecem o mesmo card
			if ( !sub.empty( ) )
			{
				xdraw::push_font( rendering::g_fonts.inter_medium[ rendering::fonts::size::petite ] );
				const auto strunc = xui::truncate( sub, card.w - 12.0f );
				const auto [sw, sh] = xdraw::measure_text( strunc );
				auto scol = tokens::col_text_dim;
				scol.a = static_cast< std::uint8_t >( scol.a * 0.7f * fade_alpha );
				dl.text( std::floor( card.x + ( card.w - sw ) * 0.5f ), std::floor( name_y + nh + 1.0f ), strunc, scol );
				xdraw::pop_font( );
			}

			return hovered && input.mouse_clicked;
		}

		// Grade de modelos custom em secoes: cabecalho ("KARAMBIT  4") + cards.
		// Separada do draw_weapon_model_grid pra rodar no preview sem econ.
		struct model_section
		{
			std::string title{};
			std::vector<const features::changer::weapon_model::entry*> items{};
		};

		struct model_grid_result
		{
			const features::changer::weapon_model::entry* clicked{};
			int fixed_clicked{ -1 };
			float bottom{}; // y do fim do conteudo (pra mensagem de vazio)
		};

		static inline std::string model_card_subtitle( const features::changer::weapon_model::entry& m )
		{
			// ASCII: a fonte do menu nao tem "·"
			const auto pack_in_name = m.pack == m.name || m.name.find( " / " + m.pack ) != std::string::npos;
			return m.pack.empty( ) || pack_in_name ? m.file : m.pack + " - " + m.file;
		}

		// `fixed` = tiles da primeira linha (Stock/Rescan), desenhados por quem chama.
		template <class FixedFn, class StateFn>
		static inline model_grid_result draw_model_sections( float grid_w, const std::vector<model_section>& sections, int fixed,
			FixedFn&& draw_fixed, StateFn&& state, float fade_alpha )
		{
			model_grid_result out{};
			auto& dl = xui::draw::current( );
			const auto* grid_win = xui::layout::current_window( );

			const auto columns = std::max( 1, static_cast< int >( ( grid_w + k_card_gap ) / ( k_card_w_ref + k_card_gap ) ) );
			const auto card_w = std::floor( ( grid_w - ( columns - 1 ) * k_card_gap ) / static_cast< float >( columns ) );
			const auto card_h = std::floor( card_w * ( k_card_h_ref / k_card_w_ref ) );
			constexpr auto k_sub_h{ 13.0f };     // linha do subtitulo
			constexpr auto k_header_h{ 26.0f };  // cabecalho de secao
			const auto model_h = card_h + k_sub_h;

			const auto rows_of = [ & ]( int n ) { return ( n + columns - 1 ) / columns; };

			// altura total antes de desenhar (o layout precisa dela pro scroll)
			auto total_h = 0.0f;
			if ( fixed > 0 ) total_h += rows_of( fixed ) * ( card_h + k_card_gap );
			for ( const auto& s : sections )
			{
				if ( s.items.empty( ) ) continue;
				total_h += k_header_h + rows_of( static_cast< int >( s.items.size( ) ) ) * ( model_h + k_card_gap );
			}
			xui::layout::item( grid_w, std::max( 1.0f, total_h ) );

			const auto base_x = grid_win->bounds.x;
			auto y = grid_win->bounds.y - grid_win->scroll_y;
			const auto visible = [ & ]( float top, float h ) { return top + h >= grid_win->bounds.y && top <= grid_win->bounds.bottom( ); };

			for ( auto i = 0; i < fixed; ++i )
			{
				const auto card = xui::rect{ std::floor( base_x + ( i % columns ) * ( card_w + k_card_gap ) ),
					std::floor( y + ( i / columns ) * ( card_h + k_card_gap ) ), card_w, card_h };
				if ( visible( card.y, card.h ) && draw_fixed( i, card ) ) out.fixed_clicked = i;
			}
			if ( fixed > 0 ) y += rows_of( fixed ) * ( card_h + k_card_gap );

			for ( const auto& s : sections )
			{
				if ( s.items.empty( ) ) continue;

				if ( visible( y, k_header_h ) )
				{
					xdraw::push_font( rendering::g_fonts.menu_heading );
					std::string title{ s.title };
					for ( auto& c : title ) c = static_cast< char >( std::toupper( static_cast< unsigned char >( c ) ) );
					const auto count = std::to_string( s.items.size( ) );
					const auto [tw, th] = xdraw::measure_text( title );
					const auto [cw, ch] = xdraw::measure_text( count );
					const auto ty = std::floor( y + ( k_header_h - th ) * 0.5f + 1.0f );

					auto tc = tokens::col_text;
					tc.a = static_cast< std::uint8_t >( tc.a * fade_alpha );
					dl.text( base_x + 2.0f, ty, title, tc );

					auto cc = tokens::col_accent;
					cc.a = static_cast< std::uint8_t >( 210.0f * fade_alpha );
					dl.text( base_x + 2.0f + tw + 7.0f, ty, count, cc );

					// filete ate a borda, some no fim
					const auto lx = base_x + 2.0f + tw + 7.0f + cw + 10.0f;
					if ( lx < base_x + grid_w - 8.0f )
					{
						auto lc = tokens::col_text_dim;
						lc.a = static_cast< std::uint8_t >( 45.0f * fade_alpha );
						dl.rect_filled( lx, std::floor( y + k_header_h * 0.5f + 1.0f ), base_x + grid_w - lx, 1.0f, lc );
					}
					xdraw::pop_font( );
				}
				y += k_header_h;

				for ( std::size_t i = 0; i < s.items.size( ); ++i )
				{
					const auto& m = *s.items[ i ];
					const auto col = static_cast< int >( i ) % columns;
					const auto row = static_cast< int >( i ) / columns;
					const auto card = xui::rect{ std::floor( base_x + col * ( card_w + k_card_gap ) ),
						std::floor( y + row * ( model_h + k_card_gap ) ), card_w, model_h };
					if ( !visible( card.y, card.h ) ) continue;

					const auto [selected, equipped] = state( m );
					const auto* img = get_custom_preview( m.preview );
					auto initial = m.name.substr( 0, std::min<std::size_t>( 2, m.name.size( ) ) );
					if ( initial.empty( ) ) initial = "?";

					if ( draw_weapon_model_tile( card, grid_win->bounds, m.name, img ? img->srv.Get( ) : nullptr,
						img ? img->width : 0, img ? img->height : 0, initial, selected, equipped, fade_alpha, model_card_subtitle( m ) ) )
					{
						out.clicked = &m;
					}
				}
				y += rows_of( static_cast< int >( s.items.size( ) ) ) * ( model_h + k_card_gap );
			}

			out.bottom = y;
			return out;
		}

		// Grade do modo "model" do modal: Stock (tira o custom), Rescan, Show all
		// e os .vmdl_c achados em csgo/. Um custom por TIPO: `target_def` e a
		// arma aberta, ou o modelo de faca selecionado na coluna da esquerda.
		static inline void draw_weapon_model_grid( float grid_x, float grid_y, float grid_w, float grid_h, float win_x, float win_y,
			std::int16_t target_def, float fade_alpha )
		{
			namespace wm = features::changer::weapon_model;
			using category = features::changer::econ_item_system::item_category;
			auto& econ = features::changer::g_econ_item_system;
			auto& dl = xui::draw::current( );

			const auto* target = econ.find_def( target_def );
			if ( !target )
			{
				return;
			}

			wm::scan_once( );

			if ( model_inspection.target != target_def )
			{
				model_inspection = {};
				model_inspection.target = target_def;
				model_inspection.def = target_def;
				model_inspection.path = features::changer::weapon_models::desired_for( target_def );
				model_inspection.name = model_inspection.path.empty( ) ? "Stock" : model_inspection.path;
			}

			const auto needle = wm::lower( skins_ui.search_buf );
			const auto key = wm::key_for( target->model_player );
			const auto is_knife = target->category == category::knife;

			std::vector<wm::entry> models;
			{
				std::lock_guard lock{ wm::g_models_mutex };
				models = wm::g_models;
			}

			for ( const auto& m : models )
			{
				if ( m.rel != model_inspection.path ) continue;
				model_inspection.name = m.name;
				model_inspection.image = m.preview;
				break;
			}

			// Faca: o MODELO decide o tipo. A faca aberta costuma ser a default
			// (42/59, sem skin) — gravar o custom nela nao servia pra nada. Cada
			// modelo de faca vai pro def cujo modelo stock ele herda.
			std::vector<std::pair<std::int16_t, wm::weapon_key>> knife_keys{};
			if ( is_knife )
			{
				for ( const auto* d : econ.knives( ) )
				{
					const auto has_skins = std::any_of( econ.skins( ).begin( ), econ.skins( ).end( ),
						[ & ]( const auto& sk ) { return sk.def_index == d->def_index; } );
					if ( has_skins ) knife_keys.emplace_back( d->def_index, wm::key_for( d->model_player ) );
				}
			}

			const auto target_is_type = !is_knife || std::any_of( knife_keys.begin( ), knife_keys.end( ),
				[ & ]( const auto& k ) { return k.first == target_def; } );

			// def que recebe o custom deste modelo (0 = nenhum tipo reconhecido)
			std::unordered_map<std::string, std::int16_t> owner{};
			const auto owner_of = [ & ]( const wm::entry& m ) -> std::int16_t
			{
				if ( !is_knife ) return wm::fits( m, key ) ? target_def : std::int16_t{ 0 };
				for ( const auto& [def, k] : knife_keys )
				{
					if ( wm::fits( m, k ) ) return def;
				}
				return 0;
			};
			for ( const auto& m : models ) owner[ m.rel ] = owner_of( m );
			std::optional<wm::entry> inspected;
			for ( const auto& model : models )
			{
				if ( model.rel == model_inspection.path )
				{
					inspected = model;
					// A saved pack can belong to a different rig than the open knife tab.
					if ( const auto base = owner[model.rel]; base != 0 ) model_inspection.def = base;
					break;
				}
			}

			// So o que foi feito pra esta arma (esqueleto/modelo herdado dentro
			// do .vmdl_c). Faca: aba de um tipo = so aquele tipo; default/"All" =
			// todas, uma secao por tipo. O clique aplica no tipo do modelo e
			// equipa esse tipo sozinho.
			const auto total_models = models.size( );
			std::erase_if( models, [ & ]( const wm::entry& m )
				{
					const auto o = owner[ m.rel ];
					if ( o == 0 ) return true;
					if ( is_knife && target_is_type && o != target_def ) return true;
					return !needle.empty( ) && wm::lower( m.rel + " " + m.name ).find( needle ) == std::string::npos;
				} );

			// secoes: faca por tipo (nome do jogo, o da aba primeiro), arma por pack
			std::vector<model_section> sections{};
			{
				std::unordered_map<std::string, std::size_t> by_key{};
				for ( const auto& m : models )
				{
					std::string title{};
					if ( is_knife )
					{
						const auto* d = econ.find_def( owner[ m.rel ] );
						title = d ? d->localized_name : std::string{ "Knife" };
					}
					else
					{
						title = m.pack.empty( ) ? std::string{ "Custom" } : m.pack;
					}

					const auto [it, fresh] = by_key.try_emplace( wm::lower( title ), sections.size( ) );
					if ( fresh ) sections.push_back( { title, {} } );
					sections[ it->second ].items.push_back( &m );
				}

				std::stable_sort( sections.begin( ), sections.end( ), [ & ]( const model_section& a, const model_section& b )
					{
						if ( is_knife )
						{
							const auto ta = owner[ a.items.front( )->rel ] == target_def;
							const auto tb = owner[ b.items.front( )->rel ] == target_def;
							if ( ta != tb ) return ta;
						}
						return wm::lower( a.title ) < wm::lower( b.title );
					} );
				for ( auto& s : sections )
				{
					std::stable_sort( s.items.begin( ), s.items.end( ), [ ]( const wm::entry* a, const wm::entry* b )
						{ return wm::lower( a->name ) < wm::lower( b->name ); } );
				}
			}

			// "Stock" ligado = nenhum custom no tipo aberto (faca default: em nenhuma)
			auto current = features::changer::weapon_models::desired_for( target_def );
			auto stock_active = current.empty( );
			if ( is_knife && !target_is_type )
			{
				stock_active = std::none_of( knife_keys.begin( ), knife_keys.end( ),
					[ & ]( const auto& k ) { return !features::changer::weapon_models::desired_for( k.first ).empty( ); } );
			}

			const auto equipped_rel = [ & ]( const wm::entry& m )
			{
				const auto o = is_knife ? owner[ m.rel ] : target_def;
				return o != 0 && features::changer::weapon_models::desired_for( o ) == m.rel;
			};

			const auto restore_stock = [&]()
			{
				auto& field = settings::g_changer.weapon_models;
				if (is_knife && !target_is_type)
					field.erase_if([&](std::int16_t def){const auto* item=econ.find_def(def); return item && item->category==category::knife;});
				else field.set(target_def,{});
			};

			const bool stock_selected = model_inspection.path.empty( );
			const bool can_equip = stock_selected || inspected.has_value( );
			const bool selected_equipped = stock_selected ? stock_active :
				features::changer::weapon_models::desired_for( model_inspection.def ) == model_inspection.path &&
				game_loadout.valid && game_loadout.find(active_loadout_team(),model_inspection.def) != nullptr;
			xui::layout::set_cursor( grid_x - win_x, grid_y - win_y );
			if ( xui::button( selected_equipped ? "Equipped" : stock_selected ? "Use stock" : "Equip model", 108.0f, 24.0f ) && can_equip && !selected_equipped )
			{
				if (stock_selected) restore_stock();
				else apply_inspected_weapon_model();
			}
			const auto caption_text = model_inspection.name + "  |  Click a card to inspect";
			const auto caption = xui::truncate( caption_text, std::max( 20.0f, grid_w - 118.0f ) );
			dl.text( grid_x + 118.0f, grid_y + 5.0f, caption, tokens::col_text_dim );
			grid_y += 32.0f;
			grid_h = std::max( 24.0f, grid_h - 32.0f );

			xui::layout::set_cursor( grid_x - win_x, grid_y - win_y );

			if ( !xui::begin_column( "##weapon_model_grid", grid_w, grid_h ) )
			{
				return;
			}

			const auto grid_win = xui::layout::current_window( );
			const auto* stock_img = econ.get_skin_image( target->image_inventory );

			const auto result = draw_model_sections( grid_w, sections, 2,
				[ & ]( int i, const xui::rect& card )
				{
					if ( i == 0 )
					{
						return draw_weapon_model_tile( card, grid_win->bounds, "Stock", stock_img ? stock_img->srv.Get( ) : nullptr,
							stock_img ? stock_img->width : 0, stock_img ? stock_img->height : 0, "stock", stock_selected, stock_active, fade_alpha );
					}
					return draw_weapon_model_tile( card, grid_win->bounds, "Rescan folders", nullptr, 0, 0, "rescan", false, false, fade_alpha );
				},
				[ & ]( const wm::entry& m ) { return std::pair{ model_inspection.path == m.rel, equipped_rel( m ) }; },
				fade_alpha );

			if ( result.fixed_clicked == 0 )
			{
				model_inspection = { target_def, target_def, {}, "Stock", {} };
			}
			else if ( result.fixed_clicked == 1 )
			{
				wm::scan( );
				++custom_preview_retry_revision;
			}
			else if ( result.clicked )
			{
				// The base definition follows the pack rig, without equipping it.
				const auto& m = *result.clicked;
				model_inspection = { target_def, owner[ m.rel ], m.rel, m.name, m.preview };
			}

			if ( models.empty( ) )
			{
				auto col = tokens::col_text_dim;
				col.a = static_cast< std::uint8_t >( col.a * fade_alpha );
				const auto msg = !needle.empty( ) ? std::string{ "no models found" }
					: total_models == 0 ? std::string{ "no .vmdl_c in csgo/custom_weapons, weapons or models/weapons" }
					: "no models made for " + target->localized_name;
				dl.text( grid_win->bounds.x + 4.0f, result.bottom + 6.0f, msg, col );
			}

			xui::end_column( );
		}

		static inline void draw_weapon_card( const xui::rect& card, const features::changer::econ_item_system::item_def* def, float fade_alpha )
		{
			auto& econ = features::changer::g_econ_item_system;
			auto& dl = xui::draw::current( );
			const auto& input = xui::ctx( ).input;

			const auto applied_it = skin_map( ).find( def->def_index );
			const auto is_skinned = ( applied_it != skin_map( ).end( ) );

			const auto pk = ( is_skinned && applied_it->second.paint_kit_id != 0 ) ? econ.find_paint_kit( applied_it->second.paint_kit_id ) : nullptr;
			const auto rarity = pk ? econ.combined_rarity( def->def_index, applied_it->second.paint_kit_id ) : 0;
			const auto rarity_col = k_rarity_colors[ std::clamp( rarity, 0, 7 ) ];

			const auto image_h = std::floor( card.h * k_image_h_ratio );

			const auto* clip_win = xui::layout::current_window( ); // so a parte visivel do card (ver draw_cosmetic_tile)
			const auto hovered = !xui::ctx( ).overlay_blocking( ) && input.in_rect( card ) && ( !clip_win || input.in_rect( clip_win->bounds ) );
			const auto hover_anim = hovered ? 1.0f : 0.0f;

			auto card_bg = tokens::col_card;
			card_bg = xui::lerp( card_bg, xui::lighten( card_bg, 1.4f ), hover_anim * 0.5f );
			card_bg.a = static_cast< std::uint8_t >( card_bg.a * fade_alpha );
			dl.rect_filled( card.x, card.y, card.w, card.h, card_bg, xdraw::corner_radius{ tokens::btn_rounding } );

			if ( is_skinned )
			{
				if ( pk )
				{
					auto bcol = rarity_col;
					bcol.a = static_cast< std::uint8_t >( ( 100.0f + 80.0f * hover_anim ) * fade_alpha );
					dl.rect( card.x, card.y, card.w, card.h, bcol, xdraw::corner_radius{ tokens::btn_rounding }, 1.0f );
				}
				else
				{
					auto bcol = tokens::col_accent;
					bcol.a = static_cast< std::uint8_t >( bcol.a * fade_alpha );
					dl.rect( card.x, card.y, card.w, card.h, bcol, xdraw::corner_radius{ tokens::btn_rounding }, 1.0f );
				}
			}

			const auto img = ( is_skinned && pk ) ? econ.get_skin_image( def->def_index, applied_it->second.paint_kit_id ) : econ.get_skin_image( def->image_inventory );
			if ( img )
			{
				const auto target_h = image_h - 12.0f;
				const auto aspect = static_cast< float >( img->width ) / static_cast< float >( img->height );
				auto iw = target_h * aspect;
				auto ih = target_h;

				if ( iw > card.w - 12.0f )
				{
					iw = card.w - 12.0f;
					ih = iw / aspect;
				}

				const auto ix = std::floor( card.x + ( card.w - iw ) * 0.5f );
				const auto iy = std::floor( card.y + ( image_h - ih ) * 0.5f );
				const auto tint = xdraw::color{ 255, 255, 255, static_cast< std::uint8_t >( 255.0f * fade_alpha ) };

				dl.image( ix, iy, iw, ih, img->srv.Get( ), tint );
			}
			else if ( def->category == features::changer::econ_item_system::item_category::glove && !img )
			{
				for ( const auto& skin : econ.skins( ) )
				{
					if ( skin.def_index != def->def_index )
					{
						continue;
					}

					const auto fallback_img = econ.get_skin_image( def->def_index, skin.paint_kit_id );
					if ( fallback_img )
					{
						const auto target_h = image_h - 12.0f;
						const auto aspect = static_cast< float >( fallback_img->width ) / static_cast< float >( fallback_img->height );
						auto iw = target_h * aspect;
						auto ih = target_h;

						if ( iw > card.w - 12.0f )
						{
							iw = card.w - 12.0f;
							ih = iw / aspect;
						}

						const auto ix = std::floor( card.x + ( card.w - iw ) * 0.5f );
						const auto iy = std::floor( card.y + ( image_h - ih ) * 0.5f );
						const auto tint = xdraw::color{ 255, 255, 255, static_cast< std::uint8_t >( 150.0f * fade_alpha ) };

						dl.image( ix, iy, iw, ih, fallback_img->srv.Get( ), tint );
						break;
					}
				}
			}

			if ( pk )
			{
				auto bar = rarity_col;
				bar.a = static_cast< std::uint8_t >( bar.a * fade_alpha );
				dl.rect_filled( card.x + 6.0f, card.y + image_h, card.w - 12.0f, k_rarity_bar_h, bar );
			}

			const auto name_y = card.y + image_h + k_rarity_bar_h + 4.0f;

			if ( pk )
			{
				auto skin_col = rarity_col;
				skin_col.a = static_cast< std::uint8_t >( 200.0f * fade_alpha );

				const auto skin_trunc = xui::truncate( pk->localized_name, card.w - 12.0f );
				const auto [sw, sh] = xdraw::measure_text( skin_trunc );
				dl.text( std::floor( card.x + ( card.w - sw ) * 0.5f ), std::floor( name_y ), skin_trunc, skin_col );
			}
			else
			{
				auto ncol = xui::lerp( tokens::col_text_dim, tokens::col_text, hover_anim );
				ncol.a = static_cast< std::uint8_t >( ncol.a * fade_alpha );

				const auto ntrunc = xui::truncate( def->localized_name, card.w - 12.0f );
				const auto [nw2, nh2] = xdraw::measure_text( ntrunc );
				dl.text( std::floor( card.x + ( card.w - nw2 ) * 0.5f ), std::floor( name_y ), ntrunc, ncol );
			}

			if ( is_skinned && !pk )
			{
				constexpr auto badge{ 14.0f };
				const auto bx = card.right( ) - badge - 4.0f;
				const auto by = card.y + 4.0f;

				auto badge_bg = tokens::col_accent;
				badge_bg.a = static_cast< std::uint8_t >( badge_bg.a * fade_alpha );
				dl.rect_filled( bx, by, badge, badge, badge_bg, xdraw::corner_radius{ badge * 0.5f } );

				const auto cx = bx + badge * 0.5f;
				const auto cy = by + badge * 0.5f;
				const auto check = xdraw::color{ tokens::col_dark.r, tokens::col_dark.g, tokens::col_dark.b, static_cast< std::uint8_t >( 255.0f * fade_alpha ) };

				const std::array<float, 6> pts
				{
					cx - badge * 0.20f, cy,
					cx - badge * 0.05f, cy + badge * 0.18f,
					cx + badge * 0.25f, cy - badge * 0.18f
				};

				dl.polyline( pts, check, false, 1.5f );
			}

			if ( !hovered )
			{
				return;
			}

			if ( input.mouse_clicked )
			{
				if ( def->category == features::changer::econ_item_system::item_category::agent )
				{
					if ( is_skinned )
					{
						skin_map( ).erase( def->def_index );
					}
					else
					{
						for ( const auto* a : econ.agents( ) )
						{
							skin_map( ).erase( a->def_index );
						}

						auto& a = skin_map( )[ def->def_index ];
						a.paint_kit_id = 0;
						a.wear = 0.0f;
						a.seed = 0;
						a.stattrak = false;
					}
				}
				else
				{
					request_page( skins_page::browser, def->def_index );
				}

				return;
			}

			if ( input.rmb_clicked && is_skinned && pk )
			{
				const auto ctx_id = xui::fnv1a( "skin_ctx" ) ^ static_cast< std::uintptr_t >( def->def_index );

				if ( xui::overlays::is_open( ctx_id ) )
				{
					xui::overlays::close( ctx_id );
				}
				else
				{
					const auto anchor = xui::rect{ input.mouse_x, input.mouse_y, 0.0f, 0.0f };
					xui::overlays::add( std::make_unique<skin_context_overlay>( ctx_id, anchor, def->def_index, def->localized_name, pk->localized_name ) );
				}
			}
		}

		// Time do loadout (3 = CT, 2 = T). Declarado aqui porque o draw_agent_tile
		// vem antes do loadout_ui no arquivo; definido logo depois dele.
		[[nodiscard]] int active_loadout_team( );

		static inline void draw_agent_tile( const xui::rect& card, const features::changer::econ_item_system::item_def* def, bool is_equipped, float fade_alpha )
		{
			auto& econ = features::changer::g_econ_item_system;
			auto& dl = xui::draw::current( );
			const auto& input = xui::ctx( ).input;

			// estilo neverlose: caixa com o retrato + filete da raridade no pe, nome
			// embaixo da caixa a esquerda, anel no equipado
			const auto box = xui::rect{ card.x, card.y, card.w, std::floor( card.h - 20.0f ) };

			const auto* clip_win = xui::layout::current_window( ); // so a parte visivel do card (ver draw_cosmetic_tile)
			const auto hovered = !xui::ctx( ).overlay_blocking( ) && input.in_rect( card ) && ( !clip_win || input.in_rect( clip_win->bounds ) );
			const auto hover_t = xui::anim::lerp( xui::fnv1a( "agent_grid_tile" ) ^ static_cast< std::uintptr_t >( static_cast< std::uint16_t >( def->def_index ) ), hovered ? 1.0f : 0.0f, 16.0f );

			dl.rect_filled( box.x, box.y, box.w, box.h,
				tokens::col_text.alpha( static_cast< std::uint8_t >( ( 6.0f + 8.0f * hover_t ) * fade_alpha ) ), xdraw::corner_radius{ 6.0f } );

			if ( const auto img = econ.get_skin_image( def->image_inventory ) )
			{
				const auto aspect = static_cast< float >( img->width ) / static_cast< float >( img->height );
				auto ih = box.h - 8.0f;
				auto iw = ih * aspect;

				if ( iw > box.w - 8.0f )
				{
					iw = box.w - 8.0f;
					ih = iw / aspect;
				}

				// retrato encostado no filete, como no inventario do jogo
				dl.image( std::floor( box.x + ( box.w - iw ) * 0.5f ), std::floor( box.bottom( ) - 3.0f - ih ), iw, ih, img->srv.Get( ),
					xdraw::color{ 255, 255, 255, static_cast< std::uint8_t >( ( hovered ? 255.0f : 235.0f ) * fade_alpha ) } );
			}

			auto bar = k_rarity_colors[ std::clamp( static_cast< int >( def->rarity ), 0, 7 ) ];
			bar.a = static_cast< std::uint8_t >( 235.0f * fade_alpha );
			dl.rect_filled( box.x + 4.0f, box.bottom( ) - 3.0f, box.w - 8.0f, 2.0f, bar, xdraw::corner_radius{ 1.0f } );

			if ( is_equipped )
			{
				const auto mx = box.right( ) - 9.0f, my = box.y + 9.0f;
				dl.circle( mx, my, 4.5f, tokens::col_accent.alpha( static_cast< std::uint8_t >( 220.0f * fade_alpha ) ), 1.2f );
				dl.circle_filled( mx, my, 2.0f, tokens::col_accent.alpha( static_cast< std::uint8_t >( 255.0f * fade_alpha ) ) );
			}

			auto ncol = hovered ? tokens::col_text : xui::lerp( tokens::col_text_dim, tokens::col_text, 0.75f );
			ncol.a = static_cast< std::uint8_t >( ncol.a * fade_alpha );

			const auto ntrunc = xui::truncate( def->localized_name, card.w - 2.0f );
			const auto [nw, nh] = xdraw::measure_text( ntrunc );
			dl.text( card.x + 1.0f, std::floor( box.bottom( ) + ( card.h - box.h - nh ) * 0.5f ), ntrunc, ncol );

			if ( hovered && input.mouse_clicked )
			{
				if (editor_active) editor_agent = def->def_index;
			}
		}

		static inline void draw_skin_tile( const xui::rect& card, const features::changer::econ_item_system::paint_kit* pk, const features::changer::econ_item_system::item_def* weapon, int current_kit_id, float fade_alpha )
		{
			auto& econ = features::changer::g_econ_item_system;
			auto& dl = xui::draw::current( );
			const auto& input = xui::ctx( ).input;

			const auto rarity = weapon ? econ.combined_rarity( weapon->def_index, pk->id ) : pk->rarity;
			const auto rarity_col = k_rarity_colors[ std::clamp( rarity, 0, 7 ) ];

			const auto image_h = std::floor( card.h * k_image_h_ratio );

			const auto is_equipped = ( pk->id == current_kit_id );
			const auto* clip_win = xui::layout::current_window( ); // so a parte visivel do card (ver draw_cosmetic_tile)
			const auto hovered = !xui::ctx( ).overlay_blocking( ) && input.in_rect( card ) && ( !clip_win || input.in_rect( clip_win->bounds ) );
			const auto hover_anim = hovered ? 1.0f : 0.0f;

			auto card_bg = tokens::col_card;
			card_bg = xui::lerp( card_bg, xui::lighten( card_bg, 1.4f ), hover_anim * 0.5f );
			card_bg.a = static_cast< std::uint8_t >( card_bg.a * fade_alpha );
			dl.rect_filled( card.x, card.y, card.w, card.h, card_bg, xdraw::corner_radius{ tokens::btn_rounding } );

			if ( is_equipped )
			{
				auto bcol = tokens::col_accent;
				bcol.a = static_cast< std::uint8_t >( bcol.a * fade_alpha );
				dl.rect( card.x, card.y, card.w, card.h, bcol, xdraw::corner_radius{ tokens::btn_rounding }, 1.5f );
			}

			const auto img = weapon ? econ.get_skin_image( weapon->def_index, pk->id ) : nullptr;
			if ( img )
			{
				const auto target_h = image_h - 12.0f;
				const auto aspect = static_cast< float >( img->width ) / static_cast< float >( img->height );
				auto iw = target_h * aspect;
				auto ih = target_h;

				if ( iw > card.w - 12.0f )
				{
					iw = card.w - 12.0f;
					ih = iw / aspect;
				}

				const auto ix = std::floor( card.x + ( card.w - iw ) * 0.5f );
				const auto iy = std::floor( card.y + ( image_h - ih ) * 0.5f );
				const auto tint = xdraw::color{ 255, 255, 255, static_cast< std::uint8_t >( 255.0f * fade_alpha ) };

				dl.image( ix, iy, iw, ih, img->srv.Get( ), tint );
			}
			else
			{
				auto ph_col = xui::darken( tokens::col_card, 0.7f );
				ph_col.a = static_cast< std::uint8_t >( 100.0f * fade_alpha );
				dl.rect_filled( card.x + 6.0f, card.y + 6.0f, card.w - 12.0f, image_h - 12.0f, ph_col, xdraw::corner_radius{ 4.0f } );
			}

			auto bar = rarity_col;
			bar.a = static_cast< std::uint8_t >( bar.a * fade_alpha );
			dl.rect_filled( card.x + 6.0f, card.y + image_h, card.w - 12.0f, k_rarity_bar_h, bar );

			auto name_col = xui::lerp( tokens::col_text_dim, tokens::col_text, hover_anim );
			name_col.a = static_cast< std::uint8_t >( name_col.a * fade_alpha );

			const auto name_trunc = xui::truncate( pk->localized_name, card.w - 12.0f );
			const auto [nw, nh] = xdraw::measure_text( name_trunc );
			const auto name_y = card.y + image_h + k_rarity_bar_h + 4.0f;
			dl.text( std::floor( card.x + ( card.w - nw ) * 0.5f ), std::floor( name_y ), name_trunc, name_col );

			if ( is_equipped )
			{
				constexpr auto badge{ 14.0f };
				const auto bx = card.right( ) - badge - 4.0f;
				const auto by = card.y + 4.0f;

				auto badge_bg = tokens::col_accent;
				badge_bg.a = static_cast< std::uint8_t >( badge_bg.a * fade_alpha );
				dl.rect_filled( bx, by, badge, badge, badge_bg, xdraw::corner_radius{ badge * 0.5f } );

				const auto cx = bx + badge * 0.5f;
				const auto cy = by + badge * 0.5f;
				const auto check = xdraw::color{ tokens::col_dark.r, tokens::col_dark.g, tokens::col_dark.b, static_cast< std::uint8_t >( 255.0f * fade_alpha ) };

				const std::array<float, 6> pts
				{
					cx - badge * 0.20f, cy,
					cx - badge * 0.05f, cy + badge * 0.18f,
					cx + badge * 0.25f, cy - badge * 0.18f
				};

				dl.polyline( pts, check, false, 1.5f );
			}

			if ( hovered && input.mouse_clicked )
			{
				if ( is_equipped )
				{
					const auto browsing_def = econ.find_def( skins_ui.browsing_def );
					if ( !browsing_def || browsing_def->category != features::changer::econ_item_system::item_category::agent )
					{
						return;
					}

					skin_map( ).erase( skins_ui.browsing_def );
					// desequipou: fica no browser, usuario decide se sai via "back"
					return;
				}
				else
				{
					const auto browsing_def = econ.find_def( skins_ui.browsing_def );
					if ( browsing_def )
					{
						if ( browsing_def->category == features::changer::econ_item_system::item_category::knife )
						{
							for ( const auto* k : econ.knives( ) )
							{
								skin_map( ).erase( k->def_index );
							}
						}
						else if ( browsing_def->category == features::changer::econ_item_system::item_category::glove )
						{
							for ( const auto* g : econ.gloves( ) )
							{
								skin_map( ).erase( g->def_index );
							}
						}
					}

					auto& a = skin_map( )[ skins_ui.browsing_def ];
					a.paint_kit_id = pk->id;
					a.wear = 0.01f;
					a.seed = 0;
					a.stattrak = false;
				}
				// aplicou o skin mas fica no browser — usuario sai clicando em "back"
			}
		}

		// ─── layout inventario ───────────────────────────────────────────────
		// Formato do inventario do CS2 (mesmo desenho do vixy antigo): pill CT/T no
		// topo, slot alto a esquerda com o item em 3D, tres cards de faca/luva/agente
		// embaixo dele, e tres colunas de armas a direita — Pistols / Mid-Tier /
		// Rifles, as mesmas do buy menu, entao a arma esta onde o usuario procura.
		//
		// Diferenca pro vixy: o slot da esquerda mostra o MODELO 3D real (painel do
		// Panorama capturado), nao o retrato 2D do agente.

		struct loadout_column
		{
			const char* title{};
			const std::string_view* classes{};
			int count{};
		};

		constexpr std::string_view k_loadout_pistols[ ]
		{
			"weapon_deagle", "weapon_revolver", "weapon_glock", "weapon_usp_silencer",
			"weapon_hkp2000", "weapon_elite", "weapon_p250", "weapon_fiveseven",
			"weapon_cz75a", "weapon_tec9"
		};

		constexpr std::string_view k_loadout_midtier[ ]
		{
			"weapon_nova", "weapon_xm1014", "weapon_sawedoff", "weapon_mag7",
			"weapon_m249", "weapon_negev", "weapon_mac10", "weapon_mp9",
			"weapon_mp7", "weapon_mp5sd", "weapon_ump45", "weapon_p90", "weapon_bizon"
		};

		constexpr std::string_view k_loadout_rifles[ ]
		{
			"weapon_galilar", "weapon_famas", "weapon_ak47", "weapon_m4a1",
			"weapon_m4a1_silencer", "weapon_ssg08", "weapon_sg556", "weapon_aug",
			"weapon_awp", "weapon_g3sg1", "weapon_scar20"
		};

		constexpr loadout_column k_loadout_columns[ 3 ]
		{
			{ "Pistols",  k_loadout_pistols, static_cast< int >( std::size( k_loadout_pistols ) ) },
			{ "Mid-Tier", k_loadout_midtier, static_cast< int >( std::size( k_loadout_midtier ) ) },
			{ "Rifles",   k_loadout_rifles,  static_cast< int >( std::size( k_loadout_rifles ) ) }
		};

		[[nodiscard]] static inline const features::changer::econ_item_system::item_def* find_by_class( std::string_view item_class )
		{
			for ( const auto* def : features::changer::g_econ_item_system.guns( ) )
			{
				if ( def->item_class == item_class )
				{
					return def;
				}
			}

			return nullptr;
		}

		[[nodiscard]] static inline const features::changer::econ_item_system::item_def* find_any_by_class( std::string_view item_class )
		{
			for ( const auto& def : features::changer::g_econ_item_system.item_defs( ) )
			{
				if ( def.item_class == item_class )
				{
					return &def;
				}
			}

			return nullptr;
		}

		struct loadout_state
		{
			bool catalogue{};
			int team{ 3 };                    // 3 = CT, 2 = T (convencao do item_def::team)
			std::int16_t selected_def{};      // item mostrado no slot 3d

			int sticker_slot{};               // slot em edicao na pagina de sticker

			// camera do preview
			float rotation_x{};
			float rotation_y{};
			float zoom{ 1.0f };
			float center_u{ 0.5f };
			float center_v{ 0.5f };
			bool rotating{};
			bool panning{};
			std::uint32_t preview_identity{};

			std::string cosmetic_search{};
		};

		loadout_state loadout_ui{};

		int active_loadout_team( ) { return loadout_ui.team; }

		// ⚠️ LEITURA nunca pode usar skin_map( )[ def ]: operator[] INSERE uma
		// entrada default. Como o preview e os tiles leem a skin do item sob o
		// mouse todo frame, isso criava uma entrada "equipada" com paint kit 0 pra
		// cada arma que o usuario passasse o mouse — e o guns::on_frame_stage_notify
		// entao carimbava faux item id + fallback pk=0 na arma VIVA e remontava o
		// composite a cada 300 ms. Era isso o "gun drift pk=0 rebuild=true" que
		// enchia o log.
		[[nodiscard]] static inline const settings::changer::applied_skin& skin_view( std::int16_t def )
		{
			static const settings::changer::applied_skin k_empty{};

			const auto it = skin_map( ).find( def );
			if (it != skin_map().end()) return it->second;
			if (game_loadout.valid) {
				if (const auto* equipped = game_loadout.find(active_loadout_team(), def)) return equipped->skin;
			}
			return k_empty;
		}

		// Escrita: insere de proposito. So chamar quando o usuario realmente
		// equipou/editou alguma coisa.
		[[nodiscard]] static inline settings::changer::applied_skin& skin_edit( std::int16_t def )
		{
			return skin_map().try_emplace(def, skin_view(def)).first->second;
		}

		// Rect do slot no frame ANTERIOR + id da trava. O arm_skin_preview_capture
		// roda antes do begin_window e nao tem layout ainda, entao usa o rect do
		// frame passado — que e o mesmo, porque o layout so muda quando a janela
		// muda de tamanho.
		inline xui::rect preview_rect_cache{};
		inline bool preview_capture_active{};

		// >= 0 enquanto a pagina de sticker esta aberta: nesse modo arrastar no
		// modelo MOVE o adesivo em vez de girar a arma (girar passa a ser
		// shift+arrastar). E o jeito de posicionar olhando o resultado.
		inline int preview_sticker_drag_slot{ -1 };
		inline bool preview_charm_drag{};

		// Posicionamento NATIVO do adesivo (modo "aplicar adesivo" do proprio
		// CS2, ver preview.hpp). Sessao = slot aberto na tela do adesivo. A
		// request leva a posicao CONGELADA da abertura (anchor): o painel nativo
		// mostra o adesivo onde o mouse leva, sem remontar o item a cada pixel —
		// o draft recebe o resultado ao vivo e so vira request quando sai.
		inline int native_place_kind{};        // 0 nada, 1 adesivo, 2 chaveiro
		// So aceita o resultado do jogo depois de o usuario mexer NESTA sessao:
		// ao trocar de slot as globais do jogo ainda tem a posicao do adesivo
		// anterior por alguns frames, e ela era copiada pro novo (sumia/pulava).
		inline bool native_place_armed{};
		inline int native_place_slot{ -1 };
		inline std::int16_t native_place_def{};
		inline int native_place_team{};
		inline std::chrono::steady_clock::time_point native_place_heartbeat{};   // ultima vez que a tela do adesivo desenhou
		inline settings::changer::applied_sticker native_place_anchor{};
		inline settings::changer::applied_keychain native_place_anchor_kc{};
		// Modal da arma: slot selecionado na fita pra posicionar direto no preview
		// grande (0..4 adesivo, 5 chaveiro, -1 nenhum).
		inline int modal_place_slot{ -1 };
		inline std::int16_t modal_place_def{};
		inline bool native_place_dragging{};
		inline float native_place_last_x{}, native_place_last_y{};
		inline float native_place_seen[ 4 ]{};
        inline features::preview::attachment_drag::pointer_tracker placement_pointer{};
        inline float placement_aspect{1.f};
		inline features::preview::attachment_drag::draft<settings::changer::applied_skin> cosmetic_draft{};

		static inline void finish_cosmetic_edit( )
		{
			if (!cosmetic_draft.active) return;
			if (!editor_active || editor_team != cosmetic_draft.team) {
				cosmetic_draft.active = false;
				return;
			}
			auto& map = editor_skins;
			settings::changer::applied_skin current{};
			if (const auto it = map.find(cosmetic_draft.def); it != map.end()) current = it->second;
			else if (game_loadout.valid) {
				if (const auto* item = game_loadout.find(cosmetic_draft.team, cosmetic_draft.def)) current = item->skin;
			}
			if (cosmetic_draft.can_commit(current)) map.insert_or_assign(cosmetic_draft.def, cosmetic_draft.value);
			cosmetic_draft.active = false;
		}


		inline std::uintptr_t preview_capture_id( )
		{
			static const auto id = xui::fnv1a( "amphs_preview_drag" );
			return id;
		}

		// ─── envio do preview ────────────────────────────────────────────────
		// Roda TODO frame com a aba aberta: o painel Panorama se auto-destroi 5 s
		// depois da ultima request, e e assim que ele morre quando o menu fecha.
		//
		// O Panorama agrupa edicoes enquanto um candidato constroi. A UI envia
		// sempre o estado atual, inclusive durante o arraste, sem cancelar o frame em voo.
		static inline void submit_preview( )
		{
			auto& econ = features::changer::g_econ_item_system;
			const bool custom = inspecting_custom_model( );
			const auto selected_def = (custom || inspecting_weapon_model( )) ? model_inspection.def : loadout_ui.selected_def;

			if ( selected_def == 0 )
			{
				features::preview::close( );
				return;
			}

			const auto* def = econ.find_def( selected_def );
			if ( !def )
			{
				features::preview::close( );
				return;
			}

			const auto def_index = static_cast< std::uint16_t >( selected_def );

			auto request = ( def->category == features::changer::econ_item_system::item_category::agent )
				? features::preview::make_agent_request( def_index )
				: features::preview::make_weapon_request( def_index,
					cosmetic_draft.matches(selected_def, active_loadout_team())
					? cosmetic_draft.value : skin_view( selected_def ) );

			if ( custom )
			{
				request.model_path = model_inspection.path;
				request.custom_model = true;
				request.inventory_item_id = 0;
			}

			request.counter_terrorist = active_loadout_team() == 3;
			// por TEMPO: contar frames oscilava (submit e desenho nao andam 1:1) e o
			// painel entrava/saia do modo a cada 1-2 s, remontando sem parar
			if ( std::chrono::steady_clock::now( ) - native_place_heartbeat > std::chrono::milliseconds( 300 ) )
			{
				native_place_kind = 0;
				native_place_slot = -1;
			}
			if ( !custom && native_place_kind == 2 && native_place_def == selected_def && native_place_team == active_loadout_team( )
				&& request.mode == features::preview::presentation::weapon )
			{
				// chaveiro: posicao congelada so DURANTE o arrasto (o nativo volta
				// pro atributo ao soltar; o anchor vira o valor novo e remonta 1x)
				request.placement_mode = features::preview::placement::keychain;
				request.placement_slot = 0;
				request.keychain.offset_x = native_place_anchor_kc.offset_x;
				request.keychain.offset_y = native_place_anchor_kc.offset_y;
				request.keychain.offset_z = native_place_anchor_kc.offset_z;
			}
			if ( !custom && native_place_kind == 1 && native_place_slot >= 0 && native_place_def == selected_def && native_place_team == active_loadout_team( )
				&& request.mode == features::preview::presentation::weapon
				&& native_place_slot < static_cast< int >( request.stickers.size( ) ) )
			{
				request.placement_mode = features::preview::placement::sticker;
				request.placement_slot = native_place_slot;
				// referencia do offset: a marcacao do modelo que existe pra este slot
				// nesta arma/malha (o 5o slot nao tem a propria em metade das armas)
				request.placement_schema = features::changer::sticker_markup::reference_index(
					static_cast< std::int16_t >( selected_def ), request.paint_kit, native_place_slot );
				auto& frozen = request.stickers[ static_cast< std::size_t >( native_place_slot ) ];
				frozen.offset_x = native_place_anchor.offset_x;
				frozen.offset_y = native_place_anchor.offset_y;
				frozen.rotation = native_place_anchor.rotation;
			}
			if (!custom && game_loadout.valid) {
				if (const auto* equipped = game_loadout.find(active_loadout_team(), selected_def)) {
					const bool agent_override = request.mode == features::preview::presentation::player &&
						(active_loadout_team() == 3 ? settings::g_changer.agents.ct_def : settings::g_changer.agents.t_def) != 0;
					if (!skin_map().contains(selected_def) && !agent_override &&
						!cosmetic_draft.matches(selected_def, active_loadout_team()))
						request.inventory_item_id = equipped->id;
				}
			}
			request.loadout_player = !custom && request.mode == features::preview::presentation::player && skins_ui.current == skins_page::grid;
			request.loadout_revision = custom ? custom_preview_retry_revision : request.loadout_player ? game_loadout.revision : 0;

			// O painel do Panorama e criado com a proporcao do SLOT: sem isso o
			// recorte em UV corta o modelo (agente aparecia do peito pra cima,
			// faca com a ponta cortada). preview_rect_cache e o rect do slot
			// desenhado no frame anterior.
			if ( preview_rect_cache.w > 0.0f && preview_rect_cache.h > 0.0f )
			{
				// em pixels de TELA: o rect e logico e o menu pode estar escalado
				const auto ui_scale = std::clamp( settings::g_misc.menu_scale.value, 0.6f, 2.0f );
				request.viewport_w = static_cast< std::uint32_t >( preview_rect_cache.w * ui_scale );
				request.viewport_h = static_cast< std::uint32_t >( preview_rect_cache.h * ui_scale );
			}

			const auto identity = ( static_cast< std::uint32_t >( request.mode ) << 16 ) | (active_loadout_team() << 24) | def_index;

			const auto model_identity = custom ? model_inspection.path : std::string{};

			if ( loadout_ui.preview_identity != identity || preview_model_identity != model_identity )
			{
				loadout_ui.preview_identity = identity;
				preview_model_identity = model_identity;
				loadout_ui.rotation_x = 0.0f;
				loadout_ui.rotation_y = 0.0f;
				loadout_ui.zoom = 1.0f;
				loadout_ui.center_u = 0.5f;
				loadout_ui.center_v = 0.5f;
				loadout_ui.rotating = false;
				loadout_ui.panning = false;
				features::preview::set_rotation( 0.0f, 0.0f );
				features::preview::submit( request );
				return;
			}

			features::preview::submit( request );
		}

		// Sessao do posicionamento nativo. want_kind: 0 nada, 1 adesivo (slot),
		// 2 chaveiro. Abre/fecha com o que a tela pede e aplica o resultado do
		// jogo no draft — so quando o valor nativo MUDA (senao os sliders
		// ficariam presos no ultimo arrasto).
		static inline void native_place_session( int want_kind, int want_slot, settings::changer::applied_skin& skin )
		{
			if ( want_kind != native_place_kind || ( want_kind == 1 && want_slot != native_place_slot )
				|| native_place_def != loadout_ui.selected_def || native_place_team != active_loadout_team( ) )
			{
				native_place_kind = want_kind;
				native_place_slot = want_kind == 1 ? want_slot : want_kind == 2 ? 0 : -1;
				native_place_def = loadout_ui.selected_def;
				native_place_team = active_loadout_team( );
				native_place_seen[ 0 ] = native_place_seen[ 1 ] = native_place_seen[ 2 ] = native_place_seen[ 3 ] = std::numeric_limits<float>::quiet_NaN( );
				native_place_armed = false;
				if ( want_kind == 1 )
				{
					native_place_anchor = skin.stickers[ static_cast< std::size_t >( want_slot ) ];
					features::preview::set_placement_seed( native_place_anchor.offset_x, native_place_anchor.offset_y, native_place_anchor.rotation );
				}
				else if ( want_kind == 2 )
				{
					native_place_anchor_kc = skin.keychain;
				}
			}
			if ( want_kind == 0 )
			{
				features::preview::set_placement_pick( 0.0f, 0.0f, false );
				return;
			}
			native_place_heartbeat = std::chrono::steady_clock::now( );

			const auto placed = features::preview::get_placement( );
			const float now_values[ 4 ]{ placed.offset_x, placed.offset_y, placed.offset_z, placed.rotation };
			bool moved{};
			for ( int i = 0; i < 4; ++i )
			{
				moved |= now_values[ i ] != native_place_seen[ i ];
				native_place_seen[ i ] = now_values[ i ];
			}
			const bool finite = std::isfinite( placed.offset_x ) && std::isfinite( placed.offset_y )
				&& std::isfinite( placed.offset_z ) && std::isfinite( placed.rotation );

			if ( moved && finite && placed.active && placed.touched && native_place_armed )
			{
				if ( want_kind == 1 && placed.slot == want_slot )
				{
					auto& target = skin.stickers[ static_cast< std::size_t >( want_slot ) ];
					target.offset_x = std::clamp( placed.offset_x, -4.0f, 4.0f );
					target.offset_y = std::clamp( placed.offset_y, -4.0f, 4.0f );
					target.rotation = std::clamp( placed.rotation, -180.0f, 180.0f );
				}
				else if ( want_kind == 2 )
				{
					// Model-space pick coordinates are already checked for finiteness above.
					// Scope/barrel positions can exceed 10 units; retain the native point.
					skin.keychain.offset_x = placed.offset_x;
					skin.keychain.offset_y = placed.offset_y;
					skin.keychain.offset_z = placed.offset_z;
				}
			}

			if ( want_kind == 1 )
			{
				// O painel remonta no meio da sessao (wear, escala, skin trocada...). A
				// request segue com a ancora da ABERTURA; a semente guardada tem que
				// ser a posicao de AGORA, senao o adesivo volta pra onde a sessao
				// abriu e o que foi arrastado some da tela.
				const auto& now = skin.stickers[ static_cast< std::size_t >( want_slot ) ];
				features::preview::set_placement_seed( now.offset_x, now.offset_y, now.rotation, false );
			}

			if ( want_kind == 2 && !native_place_dragging )
				native_place_anchor_kc = skin.keychain;
		}

		// ─── painel do preview 3d ────────────────────────────────────────────
		// A textura vem do render target do painel Panorama, que tem proporcao
		// propria (1024x768). Em vez de desenhar um retangulo menor dentro do card,
		// recorta no espaco UV — assim o modelo ocupa o slot inteiro e o zoom/pan
		// trabalha com a area visivel toda.
		//
		// ⚠️ Arrastar aqui NAO pode mover a janela. O begin_window do xui reivindica
		// o arraste em QUALQUER clique dentro dela que nao seja de um widget, entao
		// girar o modelo arrastava o menu junto. A saida e usar o mesmo canal que
		// os sliders usam (active_slider): com ele setado, o begin_window nao
		// reivindica nem continua o drag.
		static inline void draw_preview_panel( const xui::rect& panel, float fade_alpha )
		{
			auto& dl = xui::draw::current( );
			auto& c = xui::ctx( );
			const auto& input = c.input;
			const auto& s = c.style;

			const auto k_preview_id = preview_capture_id( );
			preview_rect_cache = panel;

			// fundo quase invisivel: o modelo fica "solto" na pagina, como no neverlose
			dl.rect_filled( panel.x, panel.y, panel.w, panel.h,
				tokens::col_text.alpha( static_cast< std::uint8_t >( 4.0f * fade_alpha ) ), xdraw::corner_radius{ 8.0f } );

			auto frame = features::preview::get_frame( );
			// Selection can change before this frame submits its request. Never draw the old pack.
			if ( preview_model_identity != (inspecting_custom_model( ) ? model_inspection.path : std::string{}) ) frame.valid = false;
			const auto hovered = !c.overlay_blocking( ) && input.in_rect( panel );

			// ── captura do mouse ─────────────────────────────────────────────
			auto owns_mouse = ( c.active_slider == k_preview_id );
			const bool positioning = preview_sticker_drag_slot >= 0 || preview_charm_drag;
            if (!positioning || !cosmetic_draft.matches(loadout_ui.selected_def,active_loadout_team())) placement_pointer.active=false;
            if (positioning && hovered && input.mouse_clicked) placement_pointer.begin(input.mouse_x,input.mouse_y);
            if (frame.valid && frame.width && frame.height) placement_aspect=static_cast<float>(frame.width)/frame.height;


			// ⚠️ Duas portas de entrada. O arm_skin_preview_capture roda ANTES do
			// begin_window e ja pode ter tomado o active_slider — nesse caso o
			// clique aqui NAO entra no ramo de baixo, e era por isso que a rotacao
			// nao pegava: o dono do mouse era o preview, mas ninguem tinha ligado
			// o flag de "girando". Por isso o segundo if.
			if ( hovered && input.mouse_clicked && ( c.active_slider == xui::null_id || owns_mouse ) )
			{
				c.active_slider = k_preview_id;   // trava o drag da janela
				c.active_window = xui::null_id;   // e desfaz a reivindicacao deste frame
				preview_capture_active = true;
				owns_mouse = true;
				loadout_ui.panning = !positioning && input.shift_held( );
				loadout_ui.rotating = !loadout_ui.panning;
			}
			else if ( owns_mouse && input.mouse_down && !loadout_ui.rotating && !loadout_ui.panning )
			{
				loadout_ui.panning = !positioning && input.shift_held( );
				loadout_ui.rotating = !loadout_ui.panning;
			}

            const bool native_place = (native_place_kind == 1 && preview_sticker_drag_slot >= 0 && native_place_slot == preview_sticker_drag_slot)
                || (native_place_kind == 2 && preview_charm_drag);
            if (native_place) {
                // o painel nativo le o cursor REAL (delta desde o clique); o x/y
                // local vai so pro handler de move. Shift continua girando o modelo.
                // coordenada normalizada pela LARGURA do preview e pelo zoom: o
                // jogo usa delta em fracao da largura da tela (painel em tela cheia)
                const float norm = std::max(1.f, panel.w * std::max(1.f, loadout_ui.zoom));
                const float lx = (input.mouse_x - panel.x) / norm, ly = (input.mouse_y - panel.y) / norm;
                if (hovered && input.mouse_clicked && !input.shift_held() && !native_place_dragging) {
                    features::preview::placement_input(features::preview::pointer_event::down, lx, ly);
                    native_place_dragging = true;
                    native_place_armed = true;
                    native_place_last_x = lx; native_place_last_y = ly;
                }
                if (native_place_dragging) {
                    if (lx != native_place_last_x || ly != native_place_last_y) {
                        features::preview::placement_input(features::preview::pointer_event::move, lx, ly);
                        native_place_last_x = lx; native_place_last_y = ly;
                    }
                    if (!input.mouse_down) {
                        features::preview::placement_input(features::preview::pointer_event::up, lx, ly);
                        native_place_dragging = false;
                    }
                }
                placement_pointer.active = false;
            } else if (native_place_dragging) {
                features::preview::placement_input(features::preview::pointer_event::up, native_place_last_x, native_place_last_y);
                native_place_dragging = false;
            }
            if (!native_place && positioning && owns_mouse && placement_pointer.active && panel.w >= 8.f && panel.h >= 8.f) {
                const auto pixels=placement_pointer.consume(input.mouse_x,input.mouse_y);
                if (!input.shift_held() && cosmetic_draft.matches(loadout_ui.selected_def,active_loadout_team())) {
                    const float aspect=panel.w/panel.h;
                    const float u=std::min(1.f,aspect/placement_aspect)/loadout_ui.zoom;
                    const float v=std::min(1.f,placement_aspect/aspect)/loadout_ui.zoom;
                    auto motion=features::preview::attachment_drag::texture_delta(pixels.x,pixels.y,panel.w,panel.h,u,v);
                    if (!preview_charm_drag && input.ctrl_held()) { motion.x*=.2f; motion.y*=.2f; }
                    auto& skin=cosmetic_draft.value;
                    if (preview_charm_drag && skin.keychain.active()) {
                        const auto move=features::preview::attachment_drag::charm_delta(motion,loadout_ui.rotation_x,loadout_ui.rotation_y,input.ctrl_held());
                        skin.keychain.offset_x+=move.x;
                        skin.keychain.offset_y+=move.y;
                        skin.keychain.offset_z+=move.z;
                    } else if (preview_sticker_drag_slot>=0) {
                        auto& sticker=skin.stickers[static_cast<std::size_t>(preview_sticker_drag_slot)];
                        sticker.offset_x=std::clamp(sticker.offset_x+motion.x,-.5f,.5f);
                        sticker.offset_y=std::clamp(sticker.offset_y+motion.y,-.5f,.5f);
                    }
                }
                if (input.mouse_down && !input.shift_held()) {
                    auto& top=xdraw::get(xdraw::layer::top);
                    const auto target=xdraw::color{155,182,245,240};
                    const auto mx=std::clamp(input.mouse_x,panel.x+8,panel.right()-8),my=std::clamp(input.mouse_y,panel.y+8,panel.bottom()-8);
                    top.circle(mx,my,6.f,target);
                    top.line(mx-10,my,mx-3,my,target); top.line(mx+3,my,mx+10,my,target);
                    top.line(mx,my-10,mx,my-3,target); top.line(mx,my+3,mx,my+10,target);
                }
                if (!input.mouse_down) placement_pointer.active=false;
            }

			if ( owns_mouse )
			{
				// mantem a janela parada enquanto o botao estiver pressionado
				c.active_window = xui::null_id;

				if ( !input.mouse_down )
				{
					c.active_slider = xui::null_id;
					preview_capture_active = false;
					loadout_ui.rotating = false;
					loadout_ui.panning = false;
				}
			}

			// ── fallback 2d ──────────────────────────────────────────────────
			// Sem frame do Panorama (lobby onde a layer nao compos, assinatura
			// velha, painel ainda construindo) o slot mostra o ICONE do item no
			// tamanho grande. A pagina inteira continua util em qualquer lugar —
			// so perde a rotacao, que e o que depende do painel do jogo.
			if ( !frame.valid || panel.w < 8.0f || panel.h < 8.0f )
			{
				if ( inspecting_custom_model( ) )
				{
					if ( const auto* art = get_custom_preview( model_inspection.image ); art && art->width > 0 && art->height > 0 )
					{
						const float scale = std::min( panel.w / art->width, std::max( 1.0f, panel.h - 28.0f ) / art->height );
						const float w = art->width * scale, h = art->height * scale;
						dl.image( panel.x + (panel.w-w)*.5f, panel.y + (panel.h-h-24.f)*.5f, w, h, art->srv.Get( ),
							xdraw::corner_radius{ 4.0f }, xdraw::color{255,255,255,static_cast<std::uint8_t>(255.f*fade_alpha)} );
					}
					const auto state = features::preview::get_status( );
					const char* status_label = "Loading 3D preview...";
					if ( state == features::preview::status::invalid_custom_model ) status_label = features::preview::status_text( );
					else if ( state == features::preview::status::custom_model_unavailable ) status_label = features::preview::status_text( );
					else if ( state == features::preview::status::uninitialized || state == features::preview::status::missing_patterns ) status_label = "3D preview unavailable";
					if ( get_custom_preview( model_inspection.image ) ) dl.text( panel.x+6.f, panel.y+6.f, "Pack thumbnail", tokens::col_text_dim );
					const auto label = xui::truncate( status_label, panel.w-12.f );
					const auto [tw, th] = xdraw::measure_text( label );
					dl.text( panel.x + std::max(0.f,(panel.w-tw)*.5f), panel.bottom( ) - th - 4.f, label, tokens::col_text_dim );
					return;
				}
				auto& econ = features::changer::g_econ_item_system;

				const features::changer::econ_item_system::skin_image* img{};

				if ( const auto* def = econ.find_def( loadout_ui.selected_def ) )
				{
					const auto it = skin_map( ).find( loadout_ui.selected_def );

					img = ( it != skin_map( ).end( ) && it->second.paint_kit_id != 0 )
						? econ.get_skin_image( def->def_index, it->second.paint_kit_id )
						: econ.get_skin_image( def->image_inventory );

					// faca/luva sem icone proprio: 1a skin da familia
					if ( !img )
					{
						for ( const auto& entry : econ.skins( ) )
						{
							if ( entry.def_index != def->def_index )
							{
								continue;
							}

							img = econ.get_skin_image( def->def_index, entry.paint_kit_id );
							if ( img )
							{
								break;
							}
						}
					}
				}

				// Sem arte 2d e sem texto: so o spinner enquanto o 3d nao chega.
				// A arte 2d dava um "salta" feio quando a textura entrava, e o
				// texto de status era jargao interno vazando pra tela.
				( void ) img;
				menu::draw_loading_spinner( panel, fade_alpha );
				return;
			}

			const auto source_aspect = static_cast< float >( frame.width ) / static_cast< float >( frame.height );
			const auto panel_aspect = panel.w / panel.h;

			auto base_u{ 1.0f };
			auto base_v{ 1.0f };

			if ( panel_aspect > source_aspect )
			{
				base_v = source_aspect / panel_aspect;
			}
			else if ( panel_aspect < source_aspect )
			{
				base_u = panel_aspect / source_aspect;
			}

			const auto clamp_center = [ & ]( )
			{
				const auto half_u = ( base_u / loadout_ui.zoom ) * 0.5f;
				const auto half_v = ( base_v / loadout_ui.zoom ) * 0.5f;
				loadout_ui.center_u = std::clamp( loadout_ui.center_u, half_u, 1.0f - half_u );
				loadout_ui.center_v = std::clamp( loadout_ui.center_v, half_v, 1.0f - half_v );
			};

			clamp_center( );

			const auto visible_u = base_u / loadout_ui.zoom;
			const auto visible_v = base_v / loadout_ui.zoom;

			if ( hovered && input.scroll_delta != 0.0f && preview_sticker_drag_slot >= 0 && native_place_kind == 1
				&& native_place_slot == preview_sticker_drag_slot && !input.ctrl_held( ) )
			{
				// ~15 graus por "dente" (o handler nativo faz delta * 0.5 e acelera
				// quando a roda gira rapido)
				native_place_armed = true;
				features::preview::placement_input( features::preview::pointer_event::wheel,
					input.mouse_x - panel.x, input.mouse_y - panel.y,
					static_cast< int >( std::lround( input.scroll_delta * 30.0f ) ) );
			}
			else if ( hovered && input.scroll_delta != 0.0f )
			{
				// Ancora o zoom no cursor: sem isso, dar zoom perto da borda joga o
				// modelo pra fora do slot.
				const auto norm_x = std::clamp( ( input.mouse_x - panel.x ) / panel.w, 0.0f, 1.0f );
				const auto norm_y = std::clamp( ( input.mouse_y - panel.y ) / panel.h, 0.0f, 1.0f );

				const auto anchor_u = ( loadout_ui.center_u - visible_u * 0.5f ) + norm_x * visible_u;
				const auto anchor_v = ( loadout_ui.center_v - visible_v * 0.5f ) + norm_y * visible_v;

				loadout_ui.zoom = std::clamp( loadout_ui.zoom * std::pow( 1.15f, input.scroll_delta ), 1.0f, 3.0f );

				loadout_ui.center_u = anchor_u - ( norm_x - 0.5f ) * ( base_u / loadout_ui.zoom );
				loadout_ui.center_v = anchor_v - ( norm_y - 0.5f ) * ( base_v / loadout_ui.zoom );
				clamp_center( );
			}

			if ( owns_mouse && loadout_ui.panning )
			{
				loadout_ui.center_u -= ( input.mouse_delta_x( ) / panel.w ) * visible_u;
				loadout_ui.center_v -= ( input.mouse_delta_y( ) / panel.h ) * visible_v;
				clamp_center( );
			}
			else if ( owns_mouse && loadout_ui.rotating )
			{
                if (!positioning || input.shift_held())
                {
					loadout_ui.rotation_x += input.mouse_delta_x( ) * 0.55f;
					loadout_ui.rotation_y -= input.mouse_delta_y( ) * 0.45f;
					features::preview::set_rotation( loadout_ui.rotation_x, loadout_ui.rotation_y );
				}
			}

			if ( hovered && input.rmb_clicked )
			{
				loadout_ui.rotation_x = 0.0f;
				loadout_ui.rotation_y = 0.0f;
				loadout_ui.zoom = 1.0f;
				loadout_ui.center_u = 0.5f;
				loadout_ui.center_v = 0.5f;
				features::preview::set_rotation( 0.0f, 0.0f );
			}

			const auto final_u = base_u / loadout_ui.zoom;
			const auto final_v = base_v / loadout_ui.zoom;
			const auto u0 = loadout_ui.center_u - final_u * 0.5f;
			const auto v0 = loadout_ui.center_v - final_v * 0.5f;

			if ( native_place_kind == 2 && preview_charm_drag )
			{
				const auto nx = ( input.mouse_x - panel.x ) / std::max( 1.0f, panel.w );
				const auto ny = ( input.mouse_y - panel.y ) / std::max( 1.0f, panel.h );
				features::preview::set_placement_pick(
					( u0 + nx * final_u ) * static_cast< float >( frame.width ),
					( v0 + ny * final_v ) * static_cast< float >( frame.height ),
					hovered || native_place_dragging );
			}

			const auto tint = xdraw::color{ 255, 255, 255, static_cast< std::uint8_t >( 255.0f * fade_alpha ) };

			// A camera de inspect deixa folga grande acima da cabeca e abaixo dos
			// pes: o agente ocupa so ~20%..91% da altura da textura e ficava
			// pequeno e alto no slot. Amplia a imagem (nao o UV: o painel ja
			// renderiza no tamanho do slot) e ancora os pes perto do fundo; o clip
			// corta a sobra. Medido no print de 10-29.
			auto draw_x = panel.x, draw_y = panel.y, draw_w = panel.w, draw_h = panel.h;

			if ( const auto* def = features::changer::g_econ_item_system.find_def( loadout_ui.selected_def );
				def && def->category == features::changer::econ_item_system::item_category::agent )
			{
				constexpr auto k_agent_scale{ 1.3f };
				constexpr auto k_feet_in_texture{ 0.91f }; // pes do agente, fracao da altura da textura
				constexpr auto k_feet_in_slot{ 0.965f };   // onde os pes ficam no slot
				draw_w = panel.w * k_agent_scale;
				draw_h = panel.h * k_agent_scale;
				draw_x = panel.x - ( draw_w - panel.w ) * 0.5f;
				draw_y = panel.y + panel.h * k_feet_in_slot - draw_h * k_feet_in_texture;
			}

			dl.push_clip( panel.x, panel.y, panel.w, panel.h );
			dl.image_uv( draw_x, draw_y, draw_w, draw_h, frame.texture, u0, v0, u0 + final_u, v0 + final_v, tint );
			dl.pop_clip( );
		}

		// ─── card de arma da coluna ──────────────────────────────────────────
		// Formato do inventario do CS2: retangulo arredondado com a arma centrada
		// preenchendo o card. Sem texto — o desenho da arma ja identifica ela, e
		// nome embaixo so rouba altura da imagem.
		static inline void draw_weapon_tile( const xui::rect& card, const features::changer::econ_item_system::item_def* def, float fade_alpha )
		{
			auto& econ = features::changer::g_econ_item_system;
			auto& dl = xui::draw::current( );
			const auto& input = xui::ctx( ).input;

			const auto applied_it = skin_map( ).find( def->def_index );
			const auto& shown_skin = skin_view(def->def_index);
			const auto is_skinned = shown_skin.paint_kit_id != 0;
			const auto pk = is_skinned ? econ.find_paint_kit( shown_skin.paint_kit_id ) : nullptr;

			// card meio cortado na borda da grade: so a parte visivel recebe hover/
			// clique, senao clicar no "Add item" do rodape pegava o card escondido
			// embaixo dele.
			const auto* grid = xui::layout::current_window( );
			const auto hovered = !xui::ctx( ).overlay_blocking( ) && input.in_rect( card )
				&& ( !grid || input.in_rect( grid->bounds ) );

			// estilo neverlose: fundo quase invisivel, cantos arredondados e so o
			// filete da raridade embaixo; no hover acende o fundo e a borda
			const auto hover_t = xui::anim::lerp( xui::fnv1a( "inv_weapon_tile" ) + def->def_index, hovered ? 1.0f : 0.0f, 16.0f );
			dl.rect_filled( card.x, card.y, card.w, card.h,
				tokens::col_text.alpha( static_cast< std::uint8_t >( ( 6.0f + 8.0f * hover_t ) * fade_alpha ) ), xdraw::corner_radius{ 6.0f } );

			{
				const auto rarity = econ.combined_rarity( def->def_index, shown_skin.paint_kit_id );
				auto col = k_rarity_colors[ std::clamp( rarity, 0, 7 ) ];

				if ( hover_t > 0.01f )
				{
					auto border = col;
					border.a = static_cast< std::uint8_t >( 150.0f * hover_t * fade_alpha );
					dl.rect( card.x, card.y, card.w, card.h, border, xdraw::corner_radius{ 6.0f }, 1.0f );
				}

				auto bar = col;
				bar.a = static_cast< std::uint8_t >( 235.0f * fade_alpha );
				dl.rect_filled( card.x + 6.0f, card.bottom( ) - 3.0f, card.w - 12.0f, 2.0f, bar, xdraw::corner_radius{ 1.0f } );
			}

			const features::changer::econ_item_system::skin_image* img{};
			if (game_loadout.valid && !skin_map().contains(def->def_index)) {
				if (const auto* item = game_loadout.find(loadout_ui.team, def->def_index); item && !item->image.empty())
					img = econ.get_skin_image(item->image);
			}
			if (!img) img = pk ? econ.get_skin_image(def->def_index, shown_skin.paint_kit_id) : econ.get_skin_image(def->image_inventory);

			if ( img )
			{
				const auto pad{ 8.0f };
				const auto aspect = static_cast< float >( img->width ) / static_cast< float >( img->height );

				auto iw = card.w - pad * 2.0f;
				auto ih = iw / aspect;

				if ( ih > card.h - pad * 2.0f )
				{
					ih = card.h - pad * 2.0f;
					iw = ih * aspect;
				}

				dl.image(
					std::floor( card.x + ( card.w - iw ) * 0.5f ),
					std::floor( card.y + ( card.h - ih ) * 0.5f ),
					iw, ih, img->srv.Get( ),
					xdraw::color{ 255, 255, 255, static_cast< std::uint8_t >( ( hovered ? 255.0f : 232.0f ) * fade_alpha ) } );
			}
			else
			{
				auto col = tokens::col_text_dim;
				col.a = static_cast< std::uint8_t >( col.a * fade_alpha );

				const auto trunc = xui::truncate( def->localized_name, card.w - 12.0f );
				const auto [tw, th] = xdraw::measure_text( trunc );
				dl.text( std::floor( card.x + ( card.w - tw ) * 0.5f ), std::floor( card.y + ( card.h - th ) * 0.5f ), trunc, col );
			}

			// pontinhos de sticker + losango do chaveiro: da pra ver da lista o que
			// ja tem cosmetico sem abrir nada
			if ( applied_it != skin_map( ).end( ) )
			{
				const auto& skin = applied_it->second;
				auto dot_x = card.right( ) - 8.0f;

				if ( skin.keychain.active( ) )
				{
					dl.rect_filled( dot_x - 4.0f, card.y + 5.0f, 5.0f, 5.0f,
						xdraw::color{ 228, 174, 57, static_cast< std::uint8_t >( 220.0f * fade_alpha ) },
						xdraw::corner_radius{ 1.0f } );
					dot_x -= 8.0f;
				}

				for ( auto i = skin.active_sticker_count( ); i > 0; --i )
				{
					auto col = tokens::col_accent;
					col.a = static_cast< std::uint8_t >( 220.0f * fade_alpha );
					dl.rect_filled( dot_x - 3.0f, card.y + 6.0f, 3.0f, 3.0f, col, xdraw::corner_radius{ 1.5f } );
					dot_x -= 6.0f;
				}
			}

			if ( hovered && input.mouse_clicked )
			{
				request_page( skins_page::browser, def->def_index );
			}
		}

		// ─── itens equipados ─────────────────────────────────────────────────
		// Agente, luva, faca e o resto do equipamento. E o atalho pra trocar cada
		// um sem sair da pagina. columns == 1 = tira vertical; 3/4 = grade embaixo
		// do agente (ordem em k_grid_pos3/k_grid_pos4).
		static inline void draw_equipped_strip( const xui::rect& strip, float fade_alpha, int columns = 1 )
		{
			auto& econ = features::changer::g_econ_item_system;
			auto& dl = xui::draw::current( );
			const auto& input = xui::ctx( ).input;

			// 0 = agente, 1 = luva, 2 = faca
			const features::changer::econ_item_system::item_def* items[ 8 ]{};

			{
				const auto agent = ( loadout_ui.team == 3 ) ? settings::g_changer.agents.ct_def : settings::g_changer.agents.t_def;
				items[ 0 ] = agent ? econ.find_def( agent ) : (game_loadout.valid ? econ.find_def(game_loadout.for_team(loadout_ui.team)[15].def) : nullptr);

				if ( !items[ 0 ] )
				{
					for ( const auto* a : econ.agents( ) )
					{
						const auto team = a->team( );
						if ( ( team == loadout_ui.team || team == 0 ) && !a->image_inventory.empty( ) )
						{
							items[ 0 ] = a;
							break;
						}
					}
				}
			}

			for ( const auto* g : econ.gloves( ) )
			{
				if ( skin_map( ).contains( g->def_index ) )
				{
					items[ 1 ] = g;
					break;
				}
			}

			if (!items[1] && game_loadout.valid) items[1] = econ.find_def(game_loadout.for_team(loadout_ui.team)[16].def);
			if ( !items[ 1 ] && !econ.gloves( ).empty( ) )
			{
				items[ 1 ] = econ.gloves( ).front( );
			}

			for ( const auto* k : econ.knives( ) )
			{
				if ( skin_map( ).contains( k->def_index ) )
				{
					items[ 2 ] = k;
					break;
				}
			}

			if (!items[2] && game_loadout.valid) items[2] = econ.find_def(game_loadout.for_team(loadout_ui.team)[17].def);
			if ( !items[ 2 ] )
			{
				items[ 2 ] = find_any_by_class( loadout_ui.team == 3 ? "weapon_knife" : "weapon_knife_t" );
			}

			const auto rail_count = loadout_ui.team == 2 ? 8 : 7;
			for (int i = 3; i < rail_count; ++i) {
				const int slot = 15 + i + (loadout_ui.team == 3 && i >= 4 ? 1 : 0);
				if (game_loadout.valid) items[i] = econ.find_def(game_loadout.for_team(loadout_ui.team)[slot].def);
			}

			if (!items[3]) items[3] = find_any_by_class("weapon_taser");
			if (loadout_ui.team == 2 && !items[4]) items[4] = econ.find_def(49);

			// Tiles pequenos empilhados no TOPO, como na tira do inventario — nao
			// esticados pela altura toda da pagina.
			constexpr auto k_gap{ 6.0f };
			constexpr auto k_max_tile_h{ 54.0f };
			// posicao na grade por rotulo (Agent, Gloves, Knife, Zeus, C4, Music, Medal, Graffiti):
			// 4 colunas = agente/medalha/musica/grafite, faca/luva/zeus/C4 (ordem do neverwin
			// + a 4a coluna); 3 colunas = agente/musica/medalha, faca/luva/zeus, grafite/C4
			static constexpr int k_grid_pos4[ 8 ]{ 0, 5, 4, 6, 7, 2, 1, 3 };
			static constexpr int k_grid_pos3[ 8 ]{ 0, 4, 3, 5, 7, 1, 2, 6 };
			const auto* k_grid_pos = columns == 4 ? k_grid_pos4 : k_grid_pos3;
			const auto grid_rows = ( 8 + columns - 1 ) / columns;
			const auto tile_w = columns > 1 ? std::floor( ( strip.w - k_gap * ( columns - 1 ) ) / columns ) : strip.w;
			const auto tile_h = columns > 1
				? std::min( columns == 4 ? 60.0f : k_max_tile_h, std::floor( ( strip.h - k_gap * ( grid_rows - 1 ) ) / grid_rows ) )
				: std::min( k_max_tile_h, std::floor( ( strip.h - k_gap * (rail_count - 1) ) / rail_count ) );

			for ( auto i = 0; i < rail_count; ++i )
			{
				auto tile = xui::rect{ strip.x, std::floor( strip.y + i * ( tile_h + k_gap ) ), strip.w, tile_h };
				if ( columns > 1 )
				{
					const auto pos = k_grid_pos[ i + ( loadout_ui.team == 3 && i >= 4 ? 1 : 0 ) ];
					tile = xui::rect{ std::floor( strip.x + ( pos % columns ) * ( tile_w + k_gap ) ),
						std::floor( strip.y + ( pos / columns ) * ( tile_h + k_gap ) ), tile_w, tile_h };
				}
				const auto hovered = !xui::ctx( ).overlay_blocking( ) && input.in_rect( tile );

				// mesmo tile do neverlose: fundo sutil arredondado + filete embaixo
				const auto hover_t = xui::anim::lerp( xui::fnv1a( "inv_strip_tile" ) + i, hovered ? 1.0f : 0.0f, 16.0f );
				const auto bg = tokens::col_card;
				dl.rect_filled( tile.x, tile.y, tile.w, tile.h,
					tokens::col_text.alpha( static_cast< std::uint8_t >( ( 6.0f + 8.0f * hover_t ) * fade_alpha ) ), xdraw::corner_radius{ 6.0f } );

				const auto* def = items[ i ];
				const features::changer::econ_item_system::skin_image* img{};

				if ( def )
				{
					const auto& shown_skin = skin_view(def->def_index);

					img = shown_skin.paint_kit_id != 0
						? econ.get_skin_image( def->def_index, shown_skin.paint_kit_id )
						: econ.get_skin_image( def->image_inventory );

					if (game_loadout.valid && !skin_map().contains(def->def_index)) {
						if (const auto* item = game_loadout.find(loadout_ui.team, def->def_index); item && !item->image.empty())
							if (const auto* native_image = econ.get_skin_image(item->image)) img = native_image;
					}

					// faca/luva sem icone proprio: 1a skin da familia como preview
					if ( !img )
					{
						for ( const auto& entry : econ.skins( ) )
						{
							if ( entry.def_index != def->def_index )
							{
								continue;
							}

							img = econ.get_skin_image( def->def_index, entry.paint_kit_id );
							if ( img )
							{
								break;
							}
						}
					}
				}

                const int equipment_slot = 15 + i + (loadout_ui.team == 3 && i >= 4 ? 1 : 0);
                if (equipment_slot >= 20 && game_loadout.valid) {
                    const auto& native = game_loadout.for_team(loadout_ui.team)[equipment_slot];
                    if (!native.image.empty()) img = econ.get_skin_image(native.image);
                }

				if ( img )
				{
					const auto pad{ 5.0f };
					const auto aspect = static_cast< float >( img->width ) / static_cast< float >( img->height );

					auto iw = tile.w - pad * 2.0f;
					auto ih = iw / aspect;

					if ( ih > tile.h - pad * 2.0f )
					{
						ih = tile.h - pad * 2.0f;
						iw = ih * aspect;
					}

					dl.image(
						std::floor( tile.x + ( tile.w - iw ) * 0.5f ),
						std::floor( tile.y + ( tile.h - ih ) * 0.5f ),
						iw, ih, img->srv.Get( ),
						xdraw::color{ 255, 255, 255, static_cast< std::uint8_t >( 255.0f * fade_alpha ) } );
				}
				else
				{
					static constexpr const char* k_labels[ 8 ]{ "Agent", "Gloves", "Knife", "Zeus", "C4", "Music", "Medal", "Graffiti" };
					const int label_index = i + (loadout_ui.team == 3 && i >= 4 ? 1 : 0);
					auto col = tokens::col_text_dim;
					col.a = static_cast< std::uint8_t >( col.a * fade_alpha );

                    // grade (neverlose): so o icone, centrado; o tile e baixo
                    // demais pra icone + rotulo
                    const bool icon_only = columns > 1 && label_index >= 5;
                    if (label_index >= 5) {
                        const auto cx = tile.x + tile.w * 0.5f;
                        const auto cy = icon_only ? tile.y + tile.h * 0.5f - 2.0f : tile.y + tile.h * 0.39f;
                        if (label_index == 6) {
                            dl.circle_filled(cx, cy, 7.0f, col);
                            dl.circle_filled(cx, cy, 4.2f, bg);
                            dl.line(cx - 4, cy + 6, cx - 5, cy + 12, col, 2.0f);
                            dl.line(cx + 4, cy + 6, cx + 5, cy + 12, col, 2.0f);
                        } else if (label_index == 5) {
                            dl.circle_filled(cx - 5, cy + 5, 3.2f, col);
                            dl.line(cx - 2, cy + 5, cx - 2, cy - 8, col, 2.0f);
                            dl.line(cx - 2, cy - 8, cx + 6, cy - 6, col, 2.0f);
                        } else {
                            dl.rect_filled(cx - 5, cy - 5, 10, 15, col, xdraw::corner_radius{2});
                            dl.rect_filled(cx - 2, cy - 8, 4, 3, col);
                            dl.line(cx + 5, cy - 8, cx + 9, cy - 10, col, 1.0f);
                        }
                    }
                    // fonte pequena: "Gloves"/"Graffiti" cabem inteiros no tile estreito
                    if (!icon_only) {
                        xdraw::push_font(rendering::g_fonts.menu_heading);
                        const auto label = xui::truncate(k_labels[label_index], tile.w - 4.0f);
                        const auto [lw, lh] = xdraw::measure_text(label);
                        const auto ly = label_index >= 5 ? tile.bottom() - lh - 6.0f : tile.y + (tile.h - lh) * 0.5f;
                        dl.text(std::floor(tile.x + (tile.w - lw) * 0.5f), std::floor(ly), label, col);
                        xdraw::pop_font();
                    }
				}

				{
					// filete na cor da raridade do que esta equipado (cinza no agente / sem item)
					auto bar = tokens::col_text;
					if ( def && i > 0 )
						bar = k_rarity_colors[ std::clamp( econ.combined_rarity( def->def_index, skin_view( def->def_index ).paint_kit_id ), 0, 7 ) ];
					bar.a = static_cast< std::uint8_t >( ( def && i > 0 ? 230.0f : 50.0f ) * fade_alpha );
					dl.rect_filled( tile.x + 5.0f, tile.bottom( ) - 3.0f, tile.w - 10.0f, 2.0f, bar, xdraw::corner_radius{ 1.0f } );
				}
                if (!hovered || !input.mouse_clicked) continue;
                const int rail_slot = 15 + i + (loadout_ui.team == 3 && i >= 4 ? 1 : 0);
                if (rail_slot >= 20) {
                    equipment_category = static_cast<features::changer::equipment::category>(rail_slot - 20);
                    equipment_selected.clear();
                    equipment_search.clear();
                    auto& scroll = xui::ctx().child_scroll_cache[xui::make_id("##equipment_grid")];
                    scroll.scroll = scroll.scroll_target = 0.0f;
                    request_page(skins_page::equipment_picker);
                    continue;
                }
                if (!def && i != 0) continue;

				if ( i == 0 )
				{
					skins_ui.browsing_agent_team = 0;
					skins_ui.search_buf.clear( );
					request_page( skins_page::agent_picker );
				}
				else
				{
					request_page( skins_page::browser, def->def_index );
				}
			}
		}

		// ─── tile da grade de skins do modal ─────────────────────────────────
		// Caixa com a imagem e a faixa da raridade no pe, nome embaixo da caixa
		// (neverlose). Devolve true no clique.
		[[nodiscard]] static inline bool draw_skin_grid_tile(
			const xui::rect& card,
			const features::changer::econ_item_system::item_def* def,
			const features::changer::econ_item_system::paint_kit* pk,
			bool equipped,
			float fade_alpha )
		{
			auto& econ = features::changer::g_econ_item_system;
			auto& dl = xui::draw::current( );
			const auto& input = xui::ctx( ).input;

			if ( !def || !pk )
			{
				return false;
			}

			// card meio cortado na borda da grade: so a parte visivel recebe hover/
			// clique, senao clicar no "Add item" do rodape pegava o card escondido
			// embaixo dele.
			const auto* grid = xui::layout::current_window( );
			const auto hovered = !xui::ctx( ).overlay_blocking( ) && input.in_rect( card )
				&& ( !grid || input.in_rect( grid->bounds ) );

			// estilo neverlose: caixa so com a imagem e o filete da raridade no pe;
			// o nome fica FORA da caixa, embaixo, alinhado a esquerda
			const auto image_h = std::floor( card.h * k_image_h_ratio );
			const auto box = xui::rect{ card.x, card.y, card.w, image_h };
			const auto hover_t = xui::anim::lerp( xui::fnv1a( "skin_grid_tile" ) ^ ( static_cast< std::uintptr_t >( static_cast< std::uint16_t >( def->def_index ) ) << 16 ) ^ static_cast< std::uintptr_t >( pk->id ), hovered ? 1.0f : 0.0f, 16.0f );
			dl.rect_filled( box.x, box.y, box.w, box.h,
				tokens::col_text.alpha( static_cast< std::uint8_t >( ( 6.0f + 8.0f * hover_t ) * fade_alpha ) ), xdraw::corner_radius{ 6.0f } );

			const auto rarity = econ.combined_rarity( def->def_index, pk->id );
			const auto rarity_col = k_rarity_colors[ std::clamp( rarity, 0, 7 ) ];

			if ( const auto* img = econ.get_skin_image( def->def_index, pk->id ) )
			{
				const auto pad{ 8.0f };
				const auto aspect = static_cast< float >( img->width ) / static_cast< float >( img->height );

				auto iw = box.w - pad * 2.0f;
				auto ih = iw / aspect;

				if ( ih > box.h - pad * 2.0f )
				{
					ih = box.h - pad * 2.0f;
					iw = ih * aspect;
				}

				dl.image(
					std::floor( box.x + ( box.w - iw ) * 0.5f ),
					std::floor( box.y + ( box.h - ih ) * 0.5f ),
					iw, ih, img->srv.Get( ),
					xdraw::color{ 255, 255, 255, static_cast< std::uint8_t >( ( hovered ? 255.0f : 235.0f ) * fade_alpha ) } );
			}

			auto bar = rarity_col;
			bar.a = static_cast< std::uint8_t >( 235.0f * fade_alpha );
			dl.rect_filled( box.x + 4.0f, box.bottom( ) - 3.0f, box.w - 8.0f, 2.0f, bar, xdraw::corner_radius{ 1.0f } );

			if ( equipped )
			{
				// equipado: anel com ponto no canto (o "selecionado" do neverlose)
				const auto mx = box.right( ) - 9.0f, my = box.y + 9.0f;
				dl.circle( mx, my, 4.5f, tokens::col_accent.alpha( static_cast< std::uint8_t >( 220.0f * fade_alpha ) ), 1.2f );
				dl.circle_filled( mx, my, 2.0f, tokens::col_accent.alpha( static_cast< std::uint8_t >( 255.0f * fade_alpha ) ) );
			}

			auto text_col = hovered ? tokens::col_text : xui::lerp( tokens::col_text_dim, tokens::col_text, 0.75f );
			text_col.a = static_cast< std::uint8_t >( text_col.a * fade_alpha );

			const auto trunc = xui::truncate( pk->localized_name, card.w - 2.0f );
			const auto [tw, th] = xdraw::measure_text( trunc );
			dl.text( card.x + 1.0f, std::floor( box.bottom( ) + ( card.h - box.h - th ) * 0.5f ), trunc, text_col );

			return hovered && input.mouse_clicked;
		}

		// ─── fita de cosmeticos ──────────────────────────────────────────────
		// 5 slots de sticker + 1 de chaveiro, com a miniatura do que esta aplicado.
		// Clicar abre a escolha em popup (charm ja selecionado: popup "Charm" com
		// chams/template/acoes); botao direito limpa. So aparece pra ARMA DE FOGO:
		// faca, luva e agente nao tem esses slots no CS2.
		static inline void open_inventory_popup(bool customize, int slot, const xui::rect& anchor);
		static inline void open_charm_popup( const xui::rect& anchor );

		// sticker/chaveiro: armas de fogo + C4 (prefab "c4" = weapon_supports_stickers
		// + weapon_supports_keychains no items_game)
		[[nodiscard]] static inline bool supports_cosmetics( const features::changer::econ_item_system::item_def* def )
		{
			return def && ( def->category == features::changer::econ_item_system::item_category::gun || def->def_index == 49 );
		}

		static inline void draw_cosmetic_strip( const xui::rect& strip, float fade_alpha )
		{
			auto& econ = features::changer::g_econ_item_system;
			auto& dl = xui::draw::current( );
			const auto& input = xui::ctx( ).input;

			const auto* def = econ.find_def( loadout_ui.selected_def );
			if ( !supports_cosmetics( def ) )
			{
				return;
			}

			const auto& skin = skin_view( loadout_ui.selected_def );

			constexpr auto k_slots = static_cast< int >( settings::changer::k_sticker_slots ) + 1;
			const auto gap{ 4.0f };
			const auto slot_w = std::floor( ( strip.w - gap * ( k_slots - 1 ) ) / static_cast< float >( k_slots ) );

			for ( auto i = 0; i < k_slots; ++i )
			{
				const auto r = xui::rect{ std::floor( strip.x + i * ( slot_w + gap ) ), strip.y, slot_w, strip.h };
				const auto is_charm = ( i == k_slots - 1 );
				const auto hovered = !xui::ctx( ).overlay_blocking( ) && input.in_rect( r );

				auto bg = tokens::col_card;
				bg = xui::lerp( bg, xui::lighten( bg, 1.5f ), hovered ? 0.7f : 0.0f );
				bg.a = static_cast< std::uint8_t >( bg.a * fade_alpha );
				dl.rect_filled( r.x, r.y, r.w, r.h, bg, xdraw::corner_radius{ tokens::btn_rounding } );

				const std::string* image{};
				auto rarity{ 0 };

				if ( is_charm )
				{
					if ( const auto* chain = econ.find_keychain( skin.keychain.id ); chain && skin.keychain.active( ) )
					{
						image = &chain->image_inventory;
						rarity = chain->rarity;
					}
				}
				else if ( const auto& sticker = skin.stickers[ static_cast< std::size_t >( i ) ]; sticker.active( ) )
				{
					if ( const auto* kit = econ.find_sticker_kit( sticker.kit ) )
					{
						image = &kit->image_inventory;
						rarity = kit->rarity;
					}
				}

				if ( image )
				{
					if ( const auto* img = econ.get_skin_image( *image ) )
					{
						const auto pad{ 4.0f };
						const auto aspect = static_cast< float >( img->width ) / static_cast< float >( img->height );

						auto ih = r.h - pad * 2.0f;
						auto iw = ih * aspect;

						if ( iw > r.w - pad * 2.0f )
						{
							iw = r.w - pad * 2.0f;
							ih = iw / aspect;
						}

						dl.image(
							std::floor( r.x + ( r.w - iw ) * 0.5f ),
							std::floor( r.y + ( r.h - ih ) * 0.5f ),
							iw, ih, img->srv.Get( ),
							xdraw::color{ 255, 255, 255, static_cast< std::uint8_t >( 255.0f * fade_alpha ) } );
					}

					auto bcol = k_rarity_colors[ std::clamp( rarity, 0, 7 ) ];
					bcol.a = static_cast< std::uint8_t >( 160.0f * fade_alpha );
					dl.rect( r.x, r.y, r.w, r.h, bcol, xdraw::corner_radius{ tokens::btn_rounding }, 1.0f );
				}
				else
				{
					// slot vazio: "+" pro sticker, losango pro chaveiro
					auto col = tokens::col_text_dim;
					col.a = static_cast< std::uint8_t >( ( hovered ? 220.0f : 120.0f ) * fade_alpha );

					const auto cx = r.x + r.w * 0.5f;
					const auto cy = r.y + r.h * 0.5f;

					if ( is_charm )
					{
						dl.rect( cx - 4.0f, cy - 4.0f, 8.0f, 8.0f, col, xdraw::corner_radius{ 4.0f }, 1.2f );
					}
					else
					{
						dl.line( cx - 4.0f, cy, cx + 4.0f, cy, col, 1.2f );
						dl.line( cx, cy - 4.0f, cx, cy + 4.0f, col, 1.2f );
					}
				}

				if ( modal_place_slot == i )
				{
					auto sel = tokens::col_accent;
					sel.a = static_cast< std::uint8_t >( 255.0f * fade_alpha );
					dl.rect( r.x - 1.0f, r.y - 1.0f, r.w + 2.0f, r.h + 2.0f, sel, xdraw::corner_radius{ tokens::btn_rounding }, 2.0f );
				}

				if ( !hovered )
				{
					continue;
				}

				if ( input.mouse_clicked )
				{
					const bool filled = image != nullptr;
					if ( filled && modal_place_slot != i )
					{
						// 1o clique num slot com algo: seleciona pra posicionar no preview
						modal_place_slot = i;
						modal_place_def = loadout_ui.selected_def;
					}
					else if ( filled && is_charm )
					{
						open_charm_popup( r );
					}
					else
					{
						open_inventory_popup(false, i, r);
					}
				}

				// limpar o slot e ESCRITA: so aqui a entrada pode ser criada
				if ( input.rmb_clicked && skin_map( ).contains( loadout_ui.selected_def ) )
				{
					finish_cosmetic_edit();
                    native_place_kind=0;native_place_armed=false;
                    auto& editable = skin_edit( loadout_ui.selected_def );

					if ( is_charm )
					{
						editable.keychain = {};
					}
					else
					{
						editable.stickers[ static_cast< std::size_t >( i ) ] = {};
					}
				}
			}
		}

		// ─── pagina inicial: inventario ──────────────────────────────────────
		// Mesmo arranjo do inventario do CS2: toggle CT/T no topo, tira de itens
		// equipados, o personagem em 3d, e tres colunas de armas (Pistols /
		// Mid-Tier / Rifles) com cards. Clicar numa arma abre o modal de skins.
		static inline void draw_loadout_page( float content_x, float body_y, float content_w, float body_h, float wx, float wy, float fade_alpha )
		{
			auto& econ = features::changer::g_econ_item_system;
			auto& dl = xui::draw::current( );
			const auto& s = xui::ctx( ).style;
			const auto& input = xui::ctx( ).input;

			xui::layout::set_cursor( content_x - wx, body_y - wy );

			// direto na janela, sem o card de fundo (neverlose)
			xui::push_style_color( xui::style_col::child_bg, xdraw::color{ 0, 0, 0, 0 } );
			const auto opened = xui::begin_child( "##skins_loadout", content_w, body_h, false );
			xui::pop_style_color( );
			if ( !opened )
			{
				return;
			}

			const auto win = xui::layout::current_window( );
			const auto inner_x = win->bounds.x + s.window_pad_x;
			const auto inner_y = win->bounds.y + s.window_pad_y;
			const auto inner_w = win->bounds.w - s.window_pad_x * 2.0f;
			const auto inner_h = win->bounds.h - s.window_pad_y * 2.0f;

			constexpr auto k_header_h{ 24.0f };
			// neverwin: coluna do agente com 200px fixos (child "##inv_agent")
			// (+16: aqui o cabecalho tambem leva catalogo/dado/engrenagem a direita)
			const auto k_char_w = std::clamp( inner_w * .3f, 216.0f, 240.0f );

			const auto body_top = inner_y + k_header_h + 8.0f;
			const auto body_bottom = inner_y + inner_h;

			// Cabecalho do loadout (neverlose): pilula [* CT Loadout] e, ao lado,
			// a moeda do outro time pra trocar. O pontinho/moeda leva a cor do time.
			const auto team_tint = []( int team ) { return team == 3 ? xdraw::color{ 122, 177, 221, 255 } : xdraw::color{ 218, 181, 111, 255 }; };
			const auto accent = team_tint( loadout_ui.team );
			{
				const auto* label = loadout_ui.team == 3 ? "CT Loadout" : "T Loadout";
				const auto [lw, lh] = xdraw::measure_text( label );
				const auto pill = xui::rect{ inner_x, inner_y, std::floor( lw + 30.0f ), k_header_h };
				dl.rect_filled( pill.x, pill.y, pill.w, pill.h, tokens::col_text.alpha( static_cast<std::uint8_t>( 14.0f * fade_alpha ) ), xdraw::corner_radius{ pill.h * 0.5f } );
				dl.circle( pill.x + 12.0f, pill.y + pill.h * 0.5f, 5.0f, accent.alpha( static_cast<std::uint8_t>( 200.0f * fade_alpha ) ), 1.2f );
				dl.circle_filled( pill.x + 12.0f, pill.y + pill.h * 0.5f, 2.0f, accent.alpha( static_cast<std::uint8_t>( 255.0f * fade_alpha ) ) );
				dl.text( pill.x + 22.0f, pill.y + std::floor( ( pill.h - lh ) * 0.5f ), label, xui::lerp( tokens::col_text, accent, 0.35f ).alpha( static_cast<std::uint8_t>( 240.0f * fade_alpha ) ) );

				const int other = loadout_ui.team == 3 ? 2 : 3;
				const auto coin = xui::rect{ pill.right( ) + 6.0f, pill.y, pill.h, pill.h };
				const bool hovered = !xui::ctx( ).overlay_blocking( ) && input.in_rect( coin );
				if ( hovered && input.mouse_clicked ) loadout_ui.team = other;
				const auto hover_t = xui::anim::lerp( xui::fnv1a( "inv_team_coin" ), hovered ? 1.0f : 0.0f, 16.0f );
				const auto tint = team_tint( other );
				const auto ccx = coin.x + coin.w * 0.5f, ccy = coin.y + coin.h * 0.5f;
				dl.circle_filled( ccx, ccy, coin.w * 0.5f, tint.alpha( static_cast<std::uint8_t>( ( 90.0f + 90.0f * hover_t ) * fade_alpha ) ) );
				dl.circle( ccx, ccy, coin.w * 0.5f - 2.0f, xdraw::color{ 20, 20, 24, static_cast<std::uint8_t>( 90.0f * fade_alpha ) }, 1.0f );
				xdraw::push_font( rendering::g_fonts.menu_heading );
				const auto* letter = other == 3 ? "CT" : "T";
				const auto [cw, ch] = xdraw::measure_text( letter );
				dl.text( std::floor( ccx - cw * 0.5f ), std::floor( ccy - ch * 0.5f ), letter, xdraw::color{ 20, 20, 24, static_cast<std::uint8_t>( 230.0f * fade_alpha ) } );
				xdraw::pop_font( );
			}

			const auto char_x = inner_x;

			// O slot grande e o AGENTE do time atual, como na tela do jogo. A arma
			// tem a tela propria (o modal), entao aqui o 3d fica no personagem.
			{
				const auto agent = ( loadout_ui.team == 3 ) ? settings::g_changer.agents.ct_def : settings::g_changer.agents.t_def;
				auto agent_def = agent ? econ.find_def( agent ) : (game_loadout.valid ? econ.find_def(game_loadout.for_team(loadout_ui.team)[15].def) : nullptr);

				if ( !agent_def )
				{
					for ( const auto* a : econ.agents( ) )
					{
						const auto team = a->team( );
						if ( ( team == loadout_ui.team || team == 0 ) && !a->image_inventory.empty( ) )
						{
							agent_def = a;
							break;
						}
					}
				}

				loadout_ui.selected_def = agent_def ? agent_def->def_index : 0;
			}

			// Coluna da esquerda (neverwin sub_1802E2D40): agente ocupando tudo
			// menos os slots, e os slots 60x60 em 2 linhas embaixo (agente/medalha/
			// musica, faca/luva/zeus). Aqui a 4a coluna leva grafite e C4, que o
			// neverwin nao tem. Skin catalog, dado e engrenagem viram icones no
			// cabecalho da coluna.
			constexpr auto k_slot_gap{ 6.0f };
			const auto slot_w = std::floor( ( k_char_w - k_slot_gap * 3.0f ) / 4.0f );
			const auto slot_h = std::min( 60.0f, slot_w );
			const auto slots_h = slot_h * 2.0f + k_slot_gap;
			const auto slots_y = body_bottom - slots_h;

			draw_equipped_strip( xui::rect{ char_x, slots_y, k_char_w, slots_h }, fade_alpha, 4 );

			const auto char_rect = xui::rect{ char_x, body_top, k_char_w, slots_y - 8.0f - body_top };
			draw_preview_panel( char_rect, fade_alpha );

			constexpr auto k_icon{ 24.0f };
            const auto gear = xui::rect{char_x+k_char_w-k_icon,inner_y,k_icon,k_icon};
            const auto dice = xui::rect{gear.x-4.f-k_icon,inner_y,k_icon,k_icon};
			{
				// skin catalog: grade 2x2, accent quando a grade mostra o catalogo
				const auto cat = xui::rect{ dice.x - 4.0f - k_icon, inner_y, k_icon, k_icon };
				const bool hot = !xui::ctx( ).overlay_blocking( ) && input.in_rect( cat );
				if ( hot || loadout_ui.catalogue )
					dl.rect_filled( cat.x, cat.y, cat.w, cat.h, loadout_ui.catalogue ? tokens::col_accent.alpha( static_cast<std::uint8_t>( 60.0f * fade_alpha ) ) : s.button_hovered, xdraw::corner_radius{ 5.0f } );
				const auto ink = loadout_ui.catalogue || hot ? tokens::col_text : s.text_dim;
				for ( auto i = 0; i < 4; ++i )
					dl.rect( cat.x + 6.0f + ( i % 2 ) * 7.0f, cat.y + 6.0f + ( i / 2 ) * 7.0f, 5.0f, 5.0f, ink, xdraw::corner_radius{ 1.0f }, 1.2f );
				if ( hot && input.mouse_clicked )
					loadout_ui.catalogue = !loadout_ui.catalogue;
			}
            const auto random_id = xui::fnv1a("random_loadout_preferences");
            for (const auto& button : {dice,gear}) {
                const bool hot = !xui::ctx().overlay_blocking() && input.in_rect(button);
                if (hot) dl.rect_filled(button.x,button.y,button.w,button.h,s.button_hovered,xdraw::corner_radius{5.f});
            }
            const auto ink = features::changer::random_loadout::active() ? accent : s.text_dim;
            dl.rect(dice.x+4,dice.y+4,16,16,ink,xdraw::corner_radius{3.f});
            for (const auto dot : std::array<std::pair<float,float>,5>{{{11,8},{19,8},{15,12},{11,16},{19,16}}})
                dl.circle_filled(dice.x-3+dot.first,dice.y+dot.second,1.2f,ink);
            const auto gx=gear.x+12, gy=gear.y+12;
            dl.circle(gx,gy,5.f,s.text_dim);
            dl.circle(gx,gy,2.f,s.text_dim);
            for(int tooth=0;tooth<8;++tooth) {
                const float angle=tooth*0.785398163f;
                dl.line(gx+std::cos(angle)*5,gy+std::sin(angle)*5,gx+std::cos(angle)*8,gy+std::sin(angle)*8,s.text_dim);
            }
            const auto footer_action=random_footer_input(dice,gear);
            if (footer_action==random_footer_action::randomize) features::changer::random_loadout::request();
            if (footer_action==random_footer_action::preferences)
                xui::overlays::add(std::make_unique<random_loadout_overlay>(random_id,
                    xui::rect{inner_x+inner_w-352.f,std::max(8.f,body_bottom-572.f),352.f,572.f}));
            const auto random_status = features::changer::random_loadout::status();
            if (!random_status.empty() && input.in_rect(dice))
                dl.text(char_x,body_top+2.f,xui::truncate(random_status,k_char_w),s.text_dim);


			// Clicar no personagem abre a escolha de agente. So conta como clique
			// se o preview nao tomou o mouse — arrastar ali e girar o modelo, e
			// soltar o botao depois de girar nao pode abrir tela nenhuma.
			if ( !xui::ctx( ).overlay_blocking( )
				&& input.mouse_clicked
				&& input.in_rect( char_rect )
				&& !preview_capture_active )
			{
				skins_ui.browsing_agent_team = 0;
				skins_ui.search_buf.clear( );
				request_page( skins_page::agent_picker );
			}

			// ── colunas de armas ─────────────────────────────────────────────
			const auto cols_x = char_x + k_char_w + 18.0f;
			const auto cols_w = inner_w - k_char_w - 18.0f;
			constexpr auto col_gap{ 10.0f };
			const auto col_w = std::floor( ( cols_w - col_gap * 2.0f ) / 3.0f );

			std::vector<const features::changer::econ_item_system::item_def*> col_defs[ 3 ];

			for ( auto c = 0; c < 3; ++c )
			{
				if (!loadout_ui.catalogue) {
					for (int row = 0; row < 5; ++row)
						col_defs[c].push_back(game_loadout.valid ? econ.find_def(game_loadout.for_team(loadout_ui.team)[c*5+row].def) : nullptr);
					continue;
				}
				const auto& column = k_loadout_columns[ c ];

				for ( auto i = 0; i < column.count; ++i )
				{
					const auto* def = find_by_class( column.classes[ i ] );
					if ( !def )
					{
						continue;
					}

					const auto team = def->team( );
					if ( team != 0 && team != loadout_ui.team )
					{
						continue;
					}

					col_defs[ c ].push_back( def );
				}
			}

			// cabecalhos alinhados sobre cada coluna
			{
				// cabecalho das colunas claro, como "Pistols / Mid-Tier / Rifles" do neverlose
				auto col = xui::lerp( tokens::col_text_dim, tokens::col_text, 0.85f );
				col.a = static_cast< std::uint8_t >( col.a * fade_alpha );

				for ( auto c = 0; c < 3; ++c )
				{
					const char* titles[]{"Pistols", "Mid-Tier", "Rifles"};
					const auto title = xui::truncate(loadout_ui.catalogue ? k_loadout_columns[c].title : titles[c], col_w);
					const auto [tw, th] = xdraw::measure_text( title );
					dl.text(
						std::floor( cols_x + c * ( col_w + col_gap ) + ( col_w - tw ) * 0.5f ),
						inner_y + ( k_header_h - th ) * 0.5f,
						title, col );
				}
			}

			// Uma coluna rolavel por vez: as tres tem contagens diferentes e uma
			// rolagem unica faria a mais curta arrastar espaco vazio.
			const auto card_h = loadout_ui.catalogue ? std::floor(col_w*.62f) : std::floor((body_bottom-body_top-4*k_card_gap)/5.0f);

			for ( auto c = 0; c < 3; ++c )
			{
				const auto col_x = cols_x + c * ( col_w + col_gap );
				if (!loadout_ui.catalogue) {
					for (int row = 0; row < 5; ++row) {
						const float y = body_top + row*(card_h+k_card_gap);
						const auto card = xui::rect{col_x,y,col_w,card_h};
						if (const auto* def = col_defs[c][row]) draw_weapon_tile(card,def,fade_alpha);
						else {
							// slot vazio no mesmo tile, filete cinza
							dl.rect_filled(card.x,card.y,card.w,card.h,tokens::col_text.alpha(static_cast<std::uint8_t>(5*fade_alpha)),xdraw::corner_radius{6.0f});
							dl.rect_filled(card.x+6.0f,card.bottom()-3.0f,card.w-12.0f,2.0f,tokens::col_text.alpha(static_cast<std::uint8_t>(34*fade_alpha)),xdraw::corner_radius{1.0f});
						}
					}
					continue;
				}


				char id[ 32 ]{};
				std::snprintf( id, sizeof( id ), "##loadout_col_%d", c );

				xui::layout::set_cursor( col_x - win->bounds.x, body_top - win->bounds.y );

				if ( !xui::begin_column( id, col_w, body_bottom - body_top ) )
				{
					continue;
				}

				const auto col_win = xui::layout::current_window( );
				const auto count = static_cast< int >( col_defs[ c ].size( ) );
				const auto total_h = count * card_h + ( count > 0 ? ( count - 1 ) * k_card_gap : 0.0f );

				xui::layout::item( col_w, total_h );

				const auto base_y = col_win->bounds.y - col_win->scroll_y;

				for ( auto row = 0; row < count; ++row )
				{
					const auto cy = std::floor( base_y + row * ( card_h + k_card_gap ) );

					if ( cy + card_h < col_win->bounds.y || cy > col_win->bounds.bottom( ) )
					{
						continue;
					}

					draw_weapon_tile( xui::rect{ col_win->bounds.x, cy, col_w, card_h }, col_defs[ c ][ row ], fade_alpha );
				}

				xui::end_column( );
			}

			if (!game_loadout.valid && !loadout_ui.catalogue) {
				// aviso centrado na grade, apagado (some quando o jogo manda o loadout)
				const auto msg = xui::truncate("Waiting for game loadout...", cols_w);
				const auto [mw, mh] = xdraw::measure_text(msg);
				dl.text(std::floor(cols_x+(cols_w-mw)*.5f),std::floor(body_top+(body_bottom-body_top-mh)*.5f),msg,tokens::col_text_dim.alpha(static_cast<std::uint8_t>(230*fade_alpha)));
			}
			xui::layout::item( inner_w, inner_h );
			xui::end_child( );

			submit_preview( );
		}

		// ─── modal de skins ──────────────────────────────────────────────────
		// Tela de inspecao: titulo com sublinhado, X pra fechar, o item em 3d
		// grande no topo (arrastar gira) e a grade de skins embaixo.
		//
		// Luva e faca listam TODOS os modelos da categoria, nao so o clicado: no
		// CS2 escolher a skin da luva e escolher a luva. Arma de fogo lista os
		// paint kits dela.
		// ─── tela de customizacao da skin ────────────────────────────────────
		// Substitui o popup de config (stattrak/wear/seed/cores) e os 4 sub-popups
		// que ele abria. Preview grande a esquerda, painel de ajustes a direita e
		// um caminho clicavel no topo (inventory / knife / modelo / skin).
		//
		// Toda escrita passa por skin_edit( ) SO quando o valor muda: leitura usa
		// skin_view( ), que nao insere entrada (ver o aviso em skin_view).

		// Materiais da lista "Glow ›": estaticos, presets do usuario / pack animado
		// (visuals > materials) e os shaders do shader sky. id = cham_ids visivel.
		struct cham_material_entry { std::string name; int id; };
		[[nodiscard]] static inline std::vector<cham_material_entry> cham_material_entries( )
		{
			namespace sm = features::world::shader_materials;
			std::vector<cham_material_entry> out{};
			out.reserve( chams_list::k_count + sm::k_slot_count + 16 );
			for ( auto i = 0; i < chams_list::k_count; ++i )
				out.push_back( { chams_list::k_names[ i ], static_cast< int >( chams_list::k_ids[ i ] ) } );
			for ( const auto& e : systems::material_presets::combo_entries( ) )
				out.push_back( { e.label, static_cast< int >( settings::esp::to_visible_cham( e.id ) ) } );
			for ( auto i = 0; i < sm::k_slot_count; ++i )
				out.push_back( { std::string{ "shader: " } + sm::k_slots[ i ].label, static_cast< int >( settings::esp::make_shader_cham( i ) ) } );
			return out;
		}

		// nome do valor da linha (o chams_list::name_of so conhece os estaticos)
		[[nodiscard]] static inline std::string cham_material_name( int id )
		{
			const auto visible = static_cast< int >( settings::esp::to_visible_cham( static_cast< settings::esp::cham_ids >( id ) ) );
			for ( const auto& e : cham_material_entries( ) )
			{
				if ( e.id == visible ) return e.name;
			}
			return "Custom";
		}

		// Lista do valor "Glow ›" das linhas de chams do Options (neverlose) e do
		// popup do charm: "Disabled" (-1) desliga, o resto liga e troca o material.
		// Abre como popup filho do Options/Charm (o pai fica aberto enquanto ela
		// existir). current( ) = id visivel ou -1; pick recebe o mesmo.
		static inline void open_material_list( const xui::rect& anchor, std::function<int( )> current, std::function<void( int )> pick )
		{
			auto content = [ current = std::move( current ), pick = std::move( pick ) ]( const xui::rect& area ) -> bool
			{
				auto& dl = xui::draw::current( );
				const auto& input = xui::ctx( ).input;
				const auto origin = xui::layout::current_window( )->bounds;
				xui::layout::set_cursor( area.x - origin.x, area.y - origin.y );

				const auto entries = cham_material_entries( );
				auto picked{ false };
				if ( xui::begin_column( "##cham_material_menu", area.w, area.h ) )
				{
					const auto* list = xui::layout::current_window( );
					const auto b = list->bounds;
					constexpr auto k_row_h{ 24.0f };
					const auto count = static_cast< int >( entries.size( ) ) + 1;
					xui::layout::item( b.w, count * k_row_h );

					const auto value = current( );
					for ( auto i = 0; i < count; ++i )
					{
						const auto r = xui::rect{ b.x, std::floor( b.y - list->scroll_y + i * k_row_h ), b.w, k_row_h };
						if ( r.bottom( ) < b.y || r.y > b.bottom( ) )
						{
							continue;
						}

						const auto id = i == 0 ? -1 : entries[ i - 1 ].id;
						const auto selected = value == id;
						const auto hovered = input.in_rect( r ) && input.in_rect( b );
						if ( selected || hovered )
						{
							dl.rect_filled( r.x, r.y, r.w, r.h, selected ? tokens::col_accent.alpha( 40 ) : tokens::col_text.alpha( 14 ), xdraw::corner_radius{ 5.0f } );
						}

						const auto name = xui::truncate( xui::display_label( i == 0 ? std::string_view{ "Disabled" } : std::string_view{ entries[ i - 1 ].name } ), r.w - 12.0f );
						const auto [tw, th] = xdraw::measure_text( name );
						dl.text( r.x + 8.0f, std::floor( r.y + ( k_row_h - th ) * 0.5f ), name, ( selected || hovered ) ? tokens::col_text : tokens::col_text_dim );

						if ( hovered && input.mouse_clicked )
						{
							pick( id );
							picked = true;
						}
					}

					xui::end_column( );
				}

				return picked;
			};

			xui::overlays::add( std::make_unique<rendering::inventory_popup>( xui::fnv1a( "inventory_cham_material_menu" ), anchor,
				"Material", 210.0f, 340.0f, std::move( content ), [ ] { return xui::overlays::is_open( xui::fnv1a( "inventory_edit_popup" ) ); },
				settings::g_misc.menu_scale.value ) );
		}

		static inline void open_cham_material_menu( settings::esp::chams_layer* layer, const xui::rect& anchor )
		{
			open_material_list( anchor,
				[ layer ] { return layer->enabled.value ? static_cast< int >( settings::esp::to_visible_cham( layer->material.value ) ) : -1; },
				[ layer ]( int id )
				{
					const auto on = id >= 0;
					layer->enabled.value = layer->enabled.armed = on;
					if ( on )
					{
						layer->material.value = static_cast< settings::esp::cham_ids >( id );
					}
				} );
		}

		// ─── Customize (Island, 2026-11-11): abas Skin | Effects ──────────────
		// Mockups: tools/menu_shots/mockups/CustomizeSkin.dc.html e
		// CustomizeEffects.dc.html. Os campos e a logica sao os de antes; so o
		// desenho mudou (cards, chips, segmentados, rodape).

		// nome curto de uma cor (matiz/luminosidade) pras linhas do card Colors
		[[nodiscard]] static inline const char* editor_color_name( const xdraw::color& c )
		{
			const auto r = c.r / 255.0f, g = c.g / 255.0f, b = c.b / 255.0f;
			const auto mx = std::max( r, std::max( g, b ) ), mn = std::min( r, std::min( g, b ) );
			const auto l = ( mx + mn ) * 0.5f;
			const auto d = mx - mn;
			if ( l < 0.11f ) return "Black";
			const auto sat = d / ( 1.0f - std::abs( 2.0f * l - 1.0f ) + 0.0001f );
			if ( d < 0.06f || sat < 0.14f ) return l > 0.82f ? "White" : l < 0.24f ? "Black" : "Gray";
			if ( l > 0.94f ) return "White";
			auto h = mx == r ? std::fmod( ( g - b ) / d, 6.0f ) : mx == g ? ( b - r ) / d + 2.0f : ( r - g ) / d + 4.0f;
			h *= 60.0f;
			if ( h < 0.0f ) h += 360.0f;
			if ( h < 14.0f || h >= 345.0f ) return "Red";
			if ( h < 45.0f ) return l < 0.38f ? "Brown" : "Orange";
			if ( h < 68.0f ) return l < 0.30f ? "Brown" : "Yellow";
			if ( h < 160.0f ) return "Green";
			if ( h < 195.0f ) return "Teal";
			if ( h < 255.0f ) return "Blue";
			if ( h < 292.0f ) return "Purple";
			return "Pink";
		}

		// estado do "Both teams" do rodape (mesma regra do draw_add_both)
		struct editor_both_info { bool supported{}; bool both{}; };
		[[nodiscard]] static inline editor_both_info editor_both_state( std::int16_t def, const settings::changer::applied_skin& skin )
		{
			using namespace features::changer;
			const auto* item = g_econ_item_system.find_def( def );
			const bool supported = item && !item->team( ) && def != 49 && item->category != econ_item_system::item_category::other;
			auto matches = [ & ]( int team )
			{
				const auto* equipped = game_loadout.valid ? game_loadout.find( team, def ) : nullptr;
				if ( !equipped ) return false;
				auto actual = equipped->skin;
				settings::changer::applied_skin local;
				if ( equipment::local_skin( equipped->id, local ) ) actual = local;
				return actual == skin;
			};
			return { supported, supported && matches( 3 ) && matches( 2 ) };
		}

		// Lista de escolha do editor (estilos de particula / trail / glow): popup
		// filho do Customize (o pai fica aberto enquanto ela existir), 1 ou 2
		// colunas. current( ) = indice marcado; pick( i ) no clique.
		static inline void open_editor_choice_list( const xui::rect& anchor, std::string title, std::vector<std::string> names,
			std::function<int( )> current, std::function<void( int )> pick )
		{
			constexpr auto k_item_h{ 26.0f };
			const auto count = static_cast< int >( names.size( ) );
			const auto columns = count > 10 ? 2 : 1;
			const auto rows = ( count + columns - 1 ) / columns;
			const auto width = columns == 2 ? 264.0f : 172.0f;
			const auto height = 50.0f + rows * k_item_h + 2.0f;

			auto content = [ names = std::move( names ), current = std::move( current ), pick = std::move( pick ), columns, rows ]( const xui::rect& area ) -> bool
			{
				auto& dl = xui::draw::current( );
				const auto& c = xui::ctx( );
				const auto count = static_cast< int >( names.size( ) );
				const auto value = current( );
				constexpr auto k_col_gap{ 4.0f };
				const auto cw = std::floor( ( area.w - k_col_gap * ( columns - 1 ) ) / columns );

				auto picked{ false };
				for ( auto i = 0; i < count; ++i )
				{
					// coluna cheia primeiro: a ordem de leitura desce
					const auto col = i / rows, row = i % rows;
					const auto r = xui::rect{ area.x + col * ( cw + k_col_gap ), std::floor( area.y + row * k_item_h ), cw, k_item_h - 2.0f };
					const auto selected = i == value;
					const auto hovered = c.input.in_rect( r );
					if ( selected || hovered )
					{
						dl.rect_filled( r.x, r.y, r.w, r.h, selected ? c.style.control_on.alpha( 120 ) : tokens::col_text.alpha( 20 ), xdraw::corner_radius{ 8.0f } );
					}

					const std::string_view name = names[ i ];
					const auto shown = xui::truncate( name, r.w - 16.0f );
					const auto [tw, th] = xdraw::measure_text( shown );
					dl.text( r.x + 9.0f, std::floor( r.y + ( r.h - th ) * 0.5f ), shown, ( selected || hovered ) ? tokens::col_text : tokens::col_text_dim );

					if ( hovered && c.input.mouse_clicked )
					{
						pick( i );
						picked = true;
					}
				}

				return picked;
			};

			xui::overlays::add( std::make_unique<rendering::inventory_popup>( xui::fnv1a( "inventory_editor_choice_menu" ), anchor,
				std::move( title ), width, height, std::move( content ), [ ] { return xui::overlays::is_open( xui::fnv1a( "inventory_edit_popup" ) ); },
				settings::g_misc.menu_scale.value ) );
		}

		static inline void draw_skin_editor( const xui::rect& area, const features::changer::econ_item_system::item_def* browsing, float fade_alpha )
		{
			using item_category = features::changer::econ_item_system::item_category;

			auto& econ = features::changer::g_econ_item_system;
			auto& dl = xui::draw::current( );
			const auto& s = xui::ctx( ).style;
			const auto& input = xui::ctx( ).input;
			const auto blocking = xui::ctx( ).overlay_blocking( );

			const auto def_index = browsing->def_index;

#ifdef AMPHS_PREVIEW
			// teste: AMPHS_PREVIEW_SKIN_COLORS=1 liga custom colors com 6 cores falsas (uma
			// alterada). O preview nao tem econ: sem isto o card Colors nunca tem linhas.
			static const bool s_fake_colors = [ ]
			{
				char buf[ 8 ]{};
				return GetEnvironmentVariableA( "AMPHS_PREVIEW_SKIN_COLORS", buf, sizeof( buf ) ) > 0 && buf[ 0 ] == '1';
			}( );
			if ( s_fake_colors )
			{
				static bool s_seeded{};
				if ( !std::exchange( s_seeded, true ) )
				{
					auto& seeded = skin_edit( def_index );
					seeded.custom_colors = true;
					if ( seeded.paint_kit_id <= 0 ) seeded.paint_kit_id = 1; // o card Texture so existe com paint kit
					seeded.colors[ 1 ] = 0xFF000000u | ( 216u << 16 ) | ( 75u << 8 ) | 44u;
				}
			}
#endif

			// copia, nao referencia: skin_edit( ) pode rehashear o mapa no meio
			const auto view = skin_view( def_index );
			const auto* pk = view.paint_kit_id != 0 ? econ.find_paint_kit( view.paint_kit_id ) : nullptr;

			auto faded = [ & ]( xdraw::color col ) { col.a = static_cast< std::uint8_t >( col.a * fade_alpha ); return col; };

			auto* const bold = g_fonts.inter_bold[ fonts::size::petite ];
			auto* const tiny = g_fonts.menu_heading; // 11px (titulo de card, hex)

			constexpr auto k_row_h{ 26.0f };
			constexpr auto k_gap{ 8.0f };
			constexpr auto k_card_pad{ 10.0f };
			constexpr auto k_card_gap{ 8.0f };

			const auto has_effects = browsing->category == item_category::knife || browsing->category == item_category::gun;
			const auto is_knife = browsing->category == item_category::knife;

			// editor_tab: 0 = Skin; 1..4 = Effects com o card aberto (particles, trail, glow,
			// shader); 5 = Effects com tudo fechado. Card que nao existe no item cai no primeiro.
			enum editor_card : int { k_card_skin, k_card_particles, k_card_trail, k_card_glow, k_card_shader, k_card_closed };
			const auto efx_now = has_effects ? settings::g_changer.skin_effects.get( active_loadout_team( ), def_index ) : settings::changer::skin_effect{};
			const auto any_effect = has_effects && efx_now.any( );

			auto card_state = editor_tab;
			if ( !has_effects || card_state < k_card_skin || card_state > k_card_closed ) card_state = k_card_skin;
			if ( card_state == k_card_trail && !is_knife ) card_state = k_card_particles;
			const auto effects_tab = card_state != k_card_skin;

			static int s_last_card{};
			if ( effects_tab ) s_last_card = card_state;

			// nome do item ao lado do titulo do popup (o inventory_popup so desenha o titulo)
			const auto win = xui::layout::current_window( );
			if ( win && win->is_popup && !browsing->localized_name.empty( ) )
			{
				std::string subtitle = browsing->localized_name;
				if ( pk && !pk->localized_name.empty( ) ) subtitle += " | " + pk->localized_name;
				const auto title_w = xdraw::measure_text( "Customize" ).first;
				const auto sx = area.x + 6.0f + title_w + 10.0f;
				const auto max_w = area.x + area.w - 34.0f - sx;
				if ( max_w > 40.0f )
				{
					const auto shown = xui::truncate( subtitle, max_w );
					dl.text( std::floor( sx ), std::floor( area.y - 30.0f ), shown, faded( tokens::col_text_dim.alpha( 200 ) ) );
				}
			}

			// ── abas: pilula segmentada ──────────────────────────────────────
			auto content_y = area.y;
			if ( has_effects )
			{
				constexpr auto k_tabs_h{ 36.0f };
				const auto track = xui::rect{ area.x + s.window_pad_x, area.y, area.w - s.window_pad_x * 2.0f, k_tabs_h };
				dl.rect_filled( track.x, track.y, track.w, track.h, faded( tokens::col_text.alpha( 15 ) ), xdraw::corner_radius{ 12.0f } );

				struct tab_info { const char* name; const char* id; bool on; bool active; };
				const tab_info tabs[ 2 ]{
					{ "Skin", "skin_editor_tab_skin", view.custom_colors, !effects_tab },
					{ "Effects", "skin_editor_tab_fx", any_effect, effects_tab } };
				const auto bw = std::floor( ( track.w - 6.0f - 2.0f ) * 0.5f );
				for ( auto i = 0; i < 2; ++i )
				{
					const auto r = xui::rect{ track.x + 3.0f + static_cast< float >( i ) * ( bw + 2.0f ), track.y + 3.0f, bw, k_tabs_h - 6.0f };
					const auto hovered = !blocking && input.in_rect( r );
					const auto hv = xui::anim::lerp( xui::fnv1a( tabs[ i ].id ), hovered ? 1.0f : 0.0f, 16.0f );
					if ( tabs[ i ].active )
					{
						dl.rect_filled( r.x, r.y, r.w, r.h, faded( tokens::col_text.alpha( 43 ) ), xdraw::corner_radius{ 9.0f } );
					}
					else if ( hv > 0.01f )
					{
						dl.rect_filled( r.x, r.y, r.w, r.h, faded( tokens::col_text.alpha( static_cast< std::uint8_t >( 16.0f * hv ) ) ), xdraw::corner_radius{ 9.0f } );
					}

					auto* const f = tabs[ i ].active ? bold : nullptr;
					const auto [tw, th] = xdraw::measure_text( tabs[ i ].name, f );
					const auto dot = tabs[ i ].on ? 11.0f : 0.0f;
					const auto text_x = std::floor( r.x + ( r.w - tw - dot ) * 0.5f );
					dl.text( text_x, std::floor( r.y + ( r.h - th ) * 0.5f ), tabs[ i ].name, faded( tabs[ i ].active ? tokens::col_text : tokens::col_text_dim ), f );
					if ( tabs[ i ].on ) dl.circle_filled( text_x + tw + 8.0f, r.y + r.h * 0.5f + 0.5f, 2.5f, faded( tokens::col_accent ) );

					if ( hovered && input.mouse_clicked && !tabs[ i ].active )
					{
						if ( i == 0 )
						{
							editor_tab = k_card_skin;
						}
						else
						{
							auto card = s_last_card;
							if ( card <= k_card_skin || card > k_card_closed )
							{
								card = efx_now.active( ) ? k_card_particles : ( is_knife && efx_now.trail_active( ) ) ? k_card_trail
									: efx_now.glow_style >= 0 ? k_card_glow : efx_now.shader >= 0 ? k_card_shader : k_card_particles;
							}
							editor_tab = card;
						}
					}
				}
				content_y = area.y + k_tabs_h + 8.0f;
			}

			// rodape fixo (Add Item + Both teams + lixeira) embaixo; o child da aba fica entre as abas e ele
			constexpr auto k_footer_h{ 44.0f };
			const auto footer_y = area.y + area.h - k_footer_h;
			const auto body_y = content_y, body_h = std::max( 40.0f, footer_y - content_y ), panel_w = area.w;

			// ── painel de ajustes ────────────────────────────────────────────
			xui::layout::set_cursor( area.x - win->bounds.x, body_y - win->bounds.y );

			xui::push_style_color( xui::style_col::child_bg, xdraw::color{ 0, 0, 0, 0 } );
			const auto panel_open = xui::begin_child( "##skin_editor_panel", panel_w, body_h, true );
			xui::pop_style_color( );
			if ( !panel_open )
			{
				return;
			}

			const auto panel = xui::layout::current_window( );
			const auto px = panel->bounds.x + s.window_pad_x;
			const auto pw = panel->bounds.w - s.window_pad_x * 2.0f;
			const auto top_y = panel->bounds.y + 2.0f - panel->scroll_y;
			auto y = top_y;

			// conteudo dos cards: card de px a px+pw, miolo com k_card_pad de cada lado
			const auto cx0 = px + 12.0f;
			const auto cw = pw - 24.0f;
			const auto ctrl_r = cx0 + cw;
			auto& ctx = xui::ctx( );

			// texto centrado na vertical da linha; devolve a largura
			auto text_at = [ & ]( float x, float row_y, float row_h, std::string_view str, xdraw::color col, xdraw::font* f = nullptr ) -> float
			{
				const auto [tw, th] = xdraw::measure_text( str, f );
				dl.text( std::floor( x ), std::floor( row_y + ( row_h - th ) * 0.5f ), str, faded( col ), f );
				return tw;
			};

			// Cards atras de cada grupo de linhas. As linhas sao desenhadas na hora,
			// entao o fundo usa a altura medida no frame anterior (relativa ao topo:
			// segue o scroll). Um frame de atraso so quando um grupo cresce.
			struct section_span { float top{}, bottom{}; };
			static std::array<std::array<section_span, 8>, 2> s_sections{};
			static std::array<int, 2> s_section_count{};
			std::array<section_span, 8> sections_now{};
			auto section_count{ 0 };
			auto section_top{ 0.0f };
			const auto tab_slot = effects_tab ? 1 : 0;
			for ( auto i = 0; i < s_section_count[ tab_slot ]; ++i )
			{
				const auto& sec = s_sections[ tab_slot ][ i ];
				dl.rect_filled( px, top_y + sec.top, pw, sec.bottom - sec.top, faded( tokens::col_text.alpha( 14 ) ), xdraw::corner_radius{ 12.0f } );
			}
			auto section_begin = [ & ]( )
			{
				section_top = y;
				y += k_card_pad;
			};
			auto section_end = [ & ]( )
			{
				y += k_card_pad - k_gap;
				if ( section_count < static_cast< int >( sections_now.size( ) ) )
					sections_now[ section_count++ ] = { section_top - top_y, y - top_y };
				y += k_card_gap;
			};

			auto cursor_at = [ & ]( float abs_x, float abs_y )
			{
				xui::layout::set_cursor( abs_x - panel->bounds.x, abs_y - panel->bounds.y );
			};

			// titulo pequeno e apagado no topo do card
			auto card_title = [ & ]( std::string_view text )
			{
				text_at( cx0, y, 14.0f, text, s.label_dim, tiny );
				y += 14.0f + 6.0f;
			};

			// filete entre a linha de cima e a proxima (no meio do k_gap)
			auto row_sep = [ & ]( )
			{
				const auto ly = std::floor( y - k_gap * 0.5f );
				dl.line( cx0, ly, cx0 + cw, ly, faded( s.row_separator ), 1.0f );
			};

			// interruptor 36x20 (xui::checkbox exige um xui::setting; construir setting em
			// runtime registra no registry global = crash)
			auto toggle_at = [ & ]( std::uintptr_t id, const xui::rect& r, bool on ) -> bool
			{
				const auto hovered = !blocking && input.in_rect( r );
				const auto t = xui::anim::lerp( id, on ? 1.0f : 0.0f, 14.0f );
				auto track = xui::lerp( s.toggle_off, s.control_on, t );
				if ( hovered ) track = xui::lerp( track, xdraw::color{ 255, 255, 255, track.a }, 0.10f );
				dl.rect_filled( r.x, r.y, r.w, r.h, faded( track ), xdraw::corner_radius{ r.h * 0.5f } );
				const auto knob_r = r.h * 0.5f - 3.0f;
				const auto kx = r.x + 3.0f + knob_r + ( r.w - 6.0f - knob_r * 2.0f ) * t;
				dl.circle_filled( kx, r.y + r.h * 0.5f, knob_r, faded( xui::lerp( s.toggle_knob_off, xdraw::color{ 255, 255, 255, 255 }, t ) ) );
				return hovered && input.mouse_clicked;
			};

			auto toggle_row = [ & ]( std::string_view text, const char* id, bool on ) -> bool
			{
				text_at( cx0, y, k_row_h, text, tokens::col_text );
				const auto clicked = toggle_at( xui::fnv1a( id ), xui::rect{ ctrl_r - 36.0f, y + ( k_row_h - 20.0f ) * 0.5f, 36.0f, 20.0f }, on );
				y += k_row_h + k_gap;
				return clicked;
			};

			// Chip de cor: quadrado + hex. O quadrado E o xui::color_picker de sempre (mesmo
			// id, clique direito = Copy/Paste/Reset); clicar no resto do chip abre o mesmo
			// picker. ⚠️ o picker guarda o ENDERECO da cor: slot tem que ser storage estavel.
			auto color_chip = [ & ]( const xui::rect& chip, const char* picker_id, xdraw::color& slot, bool show_alpha, bool with_hex )
			{
				const auto swatch = xui::rect{ chip.x + 5.0f, std::floor( chip.y + ( chip.h - 18.0f ) * 0.5f ), 18.0f, 18.0f };
				xui::push_style_var( xui::style_var::swatch_w, 18.0f );
				xui::push_style_var( xui::style_var::swatch_h, 18.0f );
				xui::push_style_var( xui::style_var::color_swatch_rounding, 5.0f );
				cursor_at( swatch.x, swatch.y );
				xui::color_picker( picker_id, slot, 0.0f, show_alpha );
				xui::pop_style_var( 3 );

				if ( with_hex )
				{
					char hex[ 12 ]{};
					std::snprintf( hex, sizeof( hex ), "#%02X%02X%02X", slot.r, slot.g, slot.b );
					text_at( swatch.right( ) + 7.0f, chip.y, chip.h, hex, tokens::col_text, tiny );
				}

				const auto pid = xui::make_id( picker_id );
				if ( !blocking && input.mouse_clicked && input.in_rect( chip ) && !input.in_rect( swatch ) && !xui::overlays::is_open( pid ) )
				{
					xui::open_color_picker_overlay( pid, swatch, &slot, show_alpha );
				}
			};

			// linha "rotulo ......... [■ #HEX]"
			auto color_row = [ & ]( std::string_view text, const char* picker_id, xdraw::color& slot )
			{
				text_at( cx0, y, k_row_h, text, s.label_dim );
				const auto hex_w = xdraw::measure_text( "#DDDDDD", tiny ).first;
				const auto chip = xui::rect{ std::floor( ctrl_r - ( hex_w + 39.0f ) ), y, hex_w + 39.0f, k_row_h };
				const auto hovered = !blocking && input.in_rect( chip );
				dl.rect_filled( chip.x, chip.y, chip.w, chip.h, faded( tokens::col_text.alpha( hovered ? 40 : 26 ) ), xdraw::corner_radius{ 9.0f } );
				color_chip( chip, picker_id, slot, false, true );
				y += k_row_h + k_gap;
			};

			// rotulo (64px) + segmentado na largura que sobra; sem rotulo = largura toda.
			// Devolve o indice clicado ou -1.
			constexpr auto k_label_w{ 64.0f };
			auto seg_row = [ & ]( std::string_view text, const char* const* names, int count, int active ) -> int
			{
				constexpr auto k_seg_h{ 28.0f };
				const auto sx = text.empty( ) ? cx0 : cx0 + k_label_w + 8.0f;
				const auto track = xui::rect{ sx, y, ctrl_r - sx, k_seg_h };
				if ( !text.empty( ) ) text_at( cx0, y, k_seg_h, text, s.label_dim );
				dl.rect_filled( track.x, track.y, track.w, track.h, faded( tokens::col_text.alpha( 15 ) ), xdraw::corner_radius{ 9.0f } );

				const auto bw = std::floor( ( track.w - 4.0f - 2.0f * ( count - 1 ) ) / count );
				auto clicked{ -1 };
				for ( auto k = 0; k < count; ++k )
				{
					const auto bx = track.x + 2.0f + static_cast< float >( k ) * ( bw + 2.0f );
					const auto r = xui::rect{ bx, track.y + 2.0f, k == count - 1 ? track.right( ) - 2.0f - bx : bw, k_seg_h - 4.0f };
					const auto hovered = !blocking && input.in_rect( r );
					const auto on = k == active;
					if ( on || hovered )
					{
						dl.rect_filled( r.x, r.y, r.w, r.h, faded( tokens::col_text.alpha( on ? 43 : 16 ) ), xdraw::corner_radius{ 7.0f } );
					}

					auto* const f = on ? bold : nullptr;
					const auto [tw, th] = xdraw::measure_text( names[ k ], f );
					dl.text( std::floor( r.x + ( r.w - tw ) * 0.5f ), std::floor( r.y + ( r.h - th ) * 0.5f ), names[ k ], faded( on ? tokens::col_text : tokens::col_text_dim ), f );

					if ( hovered && input.mouse_clicked ) clicked = k;
				}

				y += k_seg_h + k_gap;
				return clicked;
			};

			// barra fina do Island (rotulo e valor dentro). Devolve t (0..1) enquanto arrasta.
			auto bar_row = [ & ]( std::string_view text, std::uintptr_t id, float t, std::string_view shown ) -> std::optional<float>
			{
				constexpr auto k_bar_h{ 24.0f };
				const auto bar = xui::rect{ cx0, y, cw, k_bar_h };
				std::optional<float> out{};
				if ( !blocking && input.mouse_clicked && input.in_rect( bar ) && ctx.active_slider == xui::null_id )
				{
					ctx.active_slider = id;
				}
				if ( ctx.active_slider == id )
				{
					ctx.active_window = xui::null_id; // arrastar aqui nao move o menu
					if ( input.mouse_down )
					{
						out = std::clamp( ( input.mouse_x - bar.x ) / bar.w, 0.0f, 1.0f );
					}
					else
					{
						ctx.active_slider = xui::null_id;
					}
				}

				const auto shown_t = std::clamp( out.value_or( t ), 0.0f, 1.0f );
				const auto hot = ctx.active_slider == id || ( !blocking && input.in_rect( bar ) );
				dl.rect_filled( bar.x, bar.y, bar.w, bar.h, faded( s.bar_bg ), xdraw::corner_radius{ s.bar_rounding } );
				if ( shown_t > 0.004f )
				{
					dl.push_clip( bar.x, bar.y, std::max( 2.0f, bar.w * shown_t ), bar.h );
					dl.rect_filled( bar.x, bar.y, bar.w, bar.h, faded( s.control_on.alpha( hot ? 205 : 178 ) ), xdraw::corner_radius{ s.bar_rounding } );
					dl.pop_clip( );
				}
				text_at( bar.x + 9.0f, bar.y, bar.h, text, tokens::col_text );
				const auto vw = xdraw::measure_text( shown ).first;
				text_at( bar.right( ) - 9.0f - vw, bar.y, bar.h, shown, tokens::col_text );

				y += k_bar_h + k_gap;
				return out;
			};

			// frase apagada dentro do card (estado vazio)
			auto hint_row = [ & ]( std::string_view text )
			{
				text_at( cx0, y, 18.0f, text, tokens::col_text_dim.alpha( 190 ) );
				y += 18.0f + k_gap;
			};

			if ( !effects_tab )
			{
				// ── card Finish: wear, seed, stattrak ──────────────────────────
				section_begin( );
				card_title( "Finish" );

				// "Wear  Factory New [0.0312]" + barra com as 5 faixas de condicao. Arrastar
				// na barra escolhe o float, preso ao min/max do paint kit (o fora da faixa
				// fica apagado). Clicar no numero edita.
				{
					struct tier { const char* name; float lo; float hi; xdraw::color col; };
					static constexpr tier k_tiers[ 5 ]{
						{ "Factory New", 0.0f, 0.07f, { 56, 160, 160, 255 } },
						{ "Minimal Wear", 0.07f, 0.15f, { 104, 170, 74, 255 } },
						{ "Field-Tested", 0.15f, 0.38f, { 228, 196, 62, 255 } },
						{ "Well-Worn", 0.38f, 0.45f, { 232, 140, 60, 255 } },
						{ "Battle-Scarred", 0.45f, 1.0f, { 226, 84, 64, 255 } } };

					auto lo_limit = 0.0f, hi_limit = 1.0f;
					if ( pk && pk->wear_max > pk->wear_min )
					{
						lo_limit = pk->wear_min;
						hi_limit = pk->wear_max;
					}

					text_at( cx0, y, k_row_h, "Wear", tokens::col_text );

					static bool editing{};
					static std::string edit_buf{};
					constexpr auto k_value_w{ 56.0f };
					const auto value_r = xui::rect{ ctrl_r - k_value_w, y + 2.0f, k_value_w, k_row_h - 4.0f };

					const auto* current_tier = &k_tiers[ 4 ];
					for ( const auto& t : k_tiers )
					{
						if ( view.wear < t.hi ) { current_tier = &t; break; }
					}

					if ( editing )
					{
						island::chip_style chip_look{ k_row_h - 4.0f };
						cursor_at( value_r.x, value_r.y );
						if ( xui::text_input( "##skin_editor_float_edit", edit_buf, 8, "0.0000", k_value_w ) )
						{
							char* end{};
							const auto parsed = std::strtof( edit_buf.c_str( ), &end );
							if ( end != edit_buf.c_str( ) && parsed >= 0.0f && parsed <= 1.0f && parsed != view.wear )
							{
								skin_edit( def_index ).wear = parsed;
							}
						}

						if ( ( input.mouse_clicked && !input.in_rect( value_r ) ) || std::ranges::find( input.key_presses( ), VK_RETURN ) != input.key_presses( ).end( ) )
						{
							editing = false;
						}
					}
					else
					{
						char value[ 16 ]{};
						std::snprintf( value, sizeof( value ), "%.4f", view.wear );
						const auto value_hovered = !blocking && input.in_rect( value_r );
						dl.rect_filled( value_r.x, value_r.y, value_r.w, value_r.h, faded( tokens::col_text.alpha( value_hovered ? 40 : 26 ) ), xdraw::corner_radius{ 8.0f } );
						const auto vw = xdraw::measure_text( value ).first;
						text_at( value_r.x + ( value_r.w - vw ) * 0.5f, value_r.y, value_r.h, value, tokens::col_text );

						if ( value_hovered && input.mouse_clicked && ctx.active_slider == xui::null_id )
						{
							editing = true;
							edit_buf = value;
						}
					}

					{
						const auto nw = xdraw::measure_text( current_tier->name ).first;
						text_at( value_r.x - 8.0f - nw, y, k_row_h, current_tier->name, xui::lerp( current_tier->col, xdraw::color{ 255, 255, 255, 255 }, 0.35f ) );
					}
					y += k_row_h;

					// barra: marcador (triangulo) em cima, faixas embaixo
					const auto bar = xui::rect{ cx0, std::floor( y + 9.0f ), cw, 6.0f };
					const auto hit = xui::rect{ cx0 - 4.0f, y, cw + 8.0f, 20.0f };
					const auto id = xui::fnv1a( "skin_editor_wear_bar" );
					if ( !blocking && !editing && input.mouse_clicked && input.in_rect( hit ) && ctx.active_slider == xui::null_id )
					{
						ctx.active_slider = id;
					}

					if ( ctx.active_slider == id )
					{
						ctx.active_window = xui::null_id; // arrastar aqui nao move o menu
						if ( input.mouse_down )
						{
							const auto t = std::clamp( ( input.mouse_x - bar.x ) / bar.w, lo_limit, hi_limit );
							const auto wear = std::round( t * 10000.0f ) / 10000.0f;
							if ( wear != view.wear )
							{
								skin_edit( def_index ).wear = wear;
							}
						}
						else
						{
							ctx.active_slider = xui::null_id;
						}
					}

					for ( auto k = 0; k < 5; ++k )
					{
						const auto& t = k_tiers[ k ];
						const auto x0 = bar.x + bar.w * t.lo;
						const auto x1 = bar.x + bar.w * t.hi;
						auto col = t.col;
						// faixa que o kit nao alcanca fica apagada
						const auto available = std::min( t.hi, hi_limit ) > std::max( t.lo, lo_limit );
						col.a = available ? 235 : 60;
						const auto first = k == 0, last = k == 4;
						dl.rect_filled( x0, bar.y, x1 - x0, bar.h, faded( col ),
							xdraw::corner_radius{ first ? 3.0f : 0.0f, last ? 3.0f : 0.0f, last ? 3.0f : 0.0f, first ? 3.0f : 0.0f } );
					}

					const auto mx = bar.x + bar.w * std::clamp( view.wear, 0.0f, 1.0f );
					const auto active = ctx.active_slider == id || ( !blocking && input.in_rect( hit ) );
					const auto tri = active ? 5.0f : 4.0f;
					dl.triangle_filled( mx - tri, bar.y - 2.0f - tri * 1.4f, mx + tri, bar.y - 2.0f - tri * 1.4f, mx, bar.y - 1.0f, faded( tokens::col_text ) );

					y += 20.0f + k_gap;
				}

				row_sep( );

				// pattern seed: [-] campo [+]
				{
					static std::string seed_buf{};
					static std::int16_t seed_def{ -1 };
					if ( seed_def != def_index || std::atoi( seed_buf.c_str( ) ) != view.seed )
					{
						seed_def = def_index;
						seed_buf = std::to_string( view.seed );
					}

					text_at( cx0, y, k_row_h, "Pattern Seed", tokens::col_text );

					constexpr auto k_step_w{ 26.0f };
					constexpr auto k_field_w{ 46.0f };
					const auto box = xui::rect{ ctrl_r - ( k_step_w * 2.0f + k_field_w ), y, k_step_w * 2.0f + k_field_w, k_row_h };
					dl.rect_filled( box.x, box.y, box.w, box.h, faded( tokens::col_text.alpha( 26 ) ), xdraw::corner_radius{ 9.0f } );

					auto step = [ & ]( const xui::rect& r, bool plus ) -> bool
					{
						const auto hovered = !blocking && input.in_rect( r );
						if ( hovered ) dl.rect_filled( r.x, r.y, r.w, r.h, faded( tokens::col_text.alpha( 22 ) ), xdraw::corner_radius{ 9.0f } );
						const auto col = faded( hovered ? tokens::col_text : tokens::col_text_dim );
						const auto mx = std::floor( r.x + r.w * 0.5f ), my = std::floor( r.y + r.h * 0.5f );
						dl.line( mx - 4.0f, my, mx + 4.0f, my, col, 1.5f );
						if ( plus ) dl.line( mx, my - 4.0f, mx, my + 4.0f, col, 1.5f );
						return hovered && input.mouse_clicked;
					};

					auto seed = view.seed;
					if ( step( xui::rect{ box.x, box.y, k_step_w, box.h }, false ) ) seed = std::max( 0, seed - 1 );
					if ( step( xui::rect{ box.right( ) - k_step_w, box.y, k_step_w, box.h }, true ) ) seed = std::min( 1000, seed + 1 );

					xui::push_style_color( xui::style_col::text_input_bg, xdraw::color{ 0, 0, 0, 0 } );
					xui::push_style_color( xui::style_col::text_input_border, xdraw::color{ 0, 0, 0, 0 } );
					xui::push_style_var( xui::style_var::text_input_h, k_row_h );
					cursor_at( box.x + k_step_w, y );
					if ( xui::text_input( "##skin_editor_seed", seed_buf, 4, "0", k_field_w ) )
					{
						seed = std::clamp( std::atoi( seed_buf.c_str( ) ), 0, 1000 );
					}
					xui::pop_style_var( );
					xui::pop_style_color( 2 );

					if ( seed != view.seed )
					{
						skin_edit( def_index ).seed = seed;
					}
					y += k_row_h + k_gap;
				}

				if ( browsing->category != item_category::glove )
				{
					row_sep( );
					if ( toggle_row( "StatTrak", "skin_editor_stattrak", view.stattrak ) )
					{
						skin_edit( def_index ).stattrak = !view.stattrak;
					}
				}
				section_end( );

				// ── card Chams da luva (neverlose: Overlay / Arms Glow) ─────────
				// Layers que ja existiam em Visuals > viewmodel; aqui ficam no lugar onde a
				// luva e escolhida. A layer "gloves overlay" so pinta a luva (o overlay de
				// arms descarta as primitives dela).
				if ( browsing->category == item_category::glove )
				{
					auto& vm = settings::g_esp.m_viewmodel;
					struct cham_line { const char* name; settings::esp::chams_layer* layer; const char* color_id; };
					const cham_line lines[ ]{
						{ "Gloves", &vm.gloves, "##opt_cham_gloves" },
						{ "Overlay", &vm.gloves_overlay, "##opt_cham_gloves_ov" },
						{ "Arms", &vm.arms.primary, "##opt_cham_arms" },
						{ "Arms Overlay", &vm.arms.overlay, "##opt_cham_arms_ov" } };

					section_begin( );
					card_title( "Chams" );
					auto first_line{ true };
					for ( const auto& line : lines )
					{
						if ( !std::exchange( first_line, false ) ) row_sep( );

						auto& layer = *line.layer;
						text_at( cx0, y, k_row_h, line.name, tokens::col_text );

						// valor: chip com o material (ou Disabled) + seta; abre a lista
						const std::string value = layer.enabled.value ? cham_material_name( static_cast< int >( layer.material.value ) ) : std::string{ "Disabled" };
						const std::string shown{ xui::truncate( xui::display_label( value ), 130.0f ) };
						const auto vw = xdraw::measure_text( shown ).first;
						const auto value_r = xui::rect{ std::floor( ctrl_r - vw - 30.0f ), y, vw + 30.0f, k_row_h };
						const auto hovered = !blocking && input.in_rect( value_r );
						const auto on = layer.enabled.value;
						dl.rect_filled( value_r.x, value_r.y, value_r.w, value_r.h,
							faded( on ? s.control_on.alpha( hovered ? 96 : 76 ) : tokens::col_text.alpha( hovered ? 40 : 26 ) ), xdraw::corner_radius{ 9.0f } );
						const auto vcol = on ? tokens::col_text : tokens::col_text_dim;
						text_at( value_r.x + 10.0f, y, k_row_h, shown, vcol, on ? bold : nullptr );
						const auto ax = value_r.right( ) - 12.0f, ay = y + k_row_h * 0.5f;
						dl.line( ax - 3.5f, ay - 1.5f, ax, ay + 2.0f, faded( vcol ), 1.4f );
						dl.line( ax, ay + 2.0f, ax + 3.5f, ay - 1.5f, faded( vcol ), 1.4f );
						if ( hovered && input.mouse_clicked )
						{
							open_cham_material_menu( &layer, value_r );
						}

						// cor: quadrado a esquerda do chip
						xui::push_style_var( xui::style_var::swatch_w, 18.0f );
						xui::push_style_var( xui::style_var::swatch_h, 18.0f );
						xui::push_style_var( xui::style_var::color_swatch_rounding, 5.0f );
						cursor_at( value_r.x - 8.0f - 18.0f, y + ( k_row_h - 18.0f ) * 0.5f );
						xui::color_picker( line.color_id, layer.color.value );
						xui::pop_style_var( 3 );

						y += k_row_h + k_gap;
					}
					section_end( );
				}

				// ── card Colors: cores proprias do skin ─────────────────────────
				section_begin( );
				{
					const auto head_y = y;
					constexpr auto k_head_h{ 22.0f };
					const auto title_w = text_at( cx0, head_y, k_head_h, "Colors", s.label_dim, tiny );

					const auto toggle_r = xui::rect{ ctrl_r - 36.0f, head_y + 1.0f, 36.0f, 20.0f };
					if ( toggle_at( xui::fnv1a( "skin_editor_colors" ), toggle_r, view.custom_colors ) )
					{
						skin_edit( def_index ).custom_colors = !view.custom_colors;
					}
					y += k_head_h + k_gap;

					std::string status{ "Original colors" };
					auto changed_count{ 0 };
					auto reset_ready{ false };

					if ( view.custom_colors )
					{
						auto l = features::changer::paintkit_colors::layout_for( def_index, view.paint_kit_id );
#ifdef AMPHS_PREVIEW
						if ( s_fake_colors )
						{
							static constexpr std::uint32_t k_fake[ 6 ]{ 0xFFD92B6Au, 0xFF9B38F0u, 0xFFB0B825u, 0xFFF6F2F2u, 0xFF1F1517u, 0xFF968A8Au };
							l = {};
							l.count = 6;
							l.known = true;
							for ( auto i = 0; i < 6; ++i ) l.defaults[ i ] = k_fake[ i ];
						}
#endif
						if ( needs_color_init( view, l ) )
						{
							init_skin_colors( skin_edit( def_index ), l );
						}

						// ⚠️ xui::color_picker GUARDA O ENDERECO da cor e escreve nele nos
						// frames seguintes: a cor vive num storage estavel (no de
						// unordered_map nao se move), nunca numa variavel local.
						static std::unordered_map<std::uint64_t, xdraw::color> storage{};
						static std::uint64_t synced_ctx{ ~0ull };

						const auto ctx_key = ( static_cast< std::uint64_t >( active_loadout_team( ) ) << 32 )
							| ( static_cast< std::uint64_t >( static_cast< std::uint16_t >( def_index ) ) << 8 );
						// troca de item, de kit ou init das cores originais: re-le o config
						const auto sync_sig = ctx_key ^ ( static_cast< std::uint64_t >( static_cast< std::uint32_t >( view.paint_kit_id ) ) << 40 )
							^ ( static_cast< std::uint64_t >( static_cast< std::uint32_t >( view.colors_kit ) ) << 20 ) ^ static_cast< std::uint64_t >( l.count );
						const auto resync = synced_ctx != sync_sig;
						synced_ctx = sync_sig;

						if ( l.pending || !l.count )
						{
							status = l.pending ? "Reading skin colors..." : "No paint to recolor";
						}
						else
						{
							constexpr auto k_cell_h{ 30.0f };
							constexpr auto k_cell_gap{ 6.0f };
							const auto cell_w = std::floor( ( cw - k_cell_gap ) * 0.5f );
							const auto rows = ( l.count + 1 ) / 2;

							// nome pela cor ORIGINAL (diz qual parte do skin e); repetido ganha numero
							std::array<std::string, 8> names{};
							for ( auto i = 0; i < l.count; ++i )
							{
								const char* base = editor_color_name( unpack_skin_color( features::changer::paintkit_colors::k_unset, l.defaults[ i ] ) );
								auto same{ 0 }, before{ 0 };
								for ( auto k = 0; k < l.count; ++k )
								{
									if ( std::string_view{ editor_color_name( unpack_skin_color( features::changer::paintkit_colors::k_unset, l.defaults[ k ] ) ) } != base ) continue;
									++same;
									if ( k < i ) ++before;
								}
								names[ i ] = base;
								if ( same > 1 ) names[ i ] += " " + std::to_string( before + 1 );
							}

							for ( auto i = 0; i < l.count; ++i )
							{
								auto& slot = storage[ ctx_key | static_cast< std::uint64_t >( i ) ];
								const auto packed = view.colors[ i ];
								if ( resync )
								{
									slot = unpack_skin_color( packed, l.defaults[ i ] );
								}

								const auto original = unpack_skin_color( features::changer::paintkit_colors::k_unset, l.defaults[ i ] );
								const auto changed = pack_skin_color( slot ) != pack_skin_color( original );
								if ( changed ) ++changed_count;

								const auto cell = xui::rect{ cx0 + static_cast< float >( i % 2 ) * ( cell_w + k_cell_gap ),
									y + static_cast< float >( i / 2 ) * ( k_cell_h + k_cell_gap ), cell_w, k_cell_h };
								const auto hovered = !blocking && input.in_rect( cell );
								if ( changed )
								{
									dl.rect_filled( cell.x, cell.y, cell.w, cell.h, faded( s.control_on.alpha( hovered ? 84 : 66 ) ), xdraw::corner_radius{ 9.0f } );
									dl.rect( cell.x + 0.5f, cell.y + 0.5f, cell.w - 1.0f, cell.h - 1.0f, faded( tokens::col_accent ), xdraw::corner_radius{ 9.0f }, 1.0f );
								}
								else
								{
									dl.rect_filled( cell.x, cell.y, cell.w, cell.h, faded( tokens::col_text.alpha( hovered ? 32 : 18 ) ), xdraw::corner_radius{ 9.0f } );
								}

								static constexpr const char* k_ids[ 8 ]{ "##skin_editor_cc0", "##skin_editor_cc1", "##skin_editor_cc2", "##skin_editor_cc3",
									"##skin_editor_cc4", "##skin_editor_cc5", "##skin_editor_cc6", "##skin_editor_cc7" };
								xui::next_color_default( original );
								color_chip( xui::rect{ cell.x + 1.0f, cell.y, cell.w - 1.0f, cell.h }, k_ids[ i ], slot, true, false );

								char hex[ 12 ]{};
								std::snprintf( hex, sizeof( hex ), "#%02X%02X%02X", slot.r, slot.g, slot.b );
								const auto hex_w = xdraw::measure_text( hex, tiny ).first;
								text_at( cell.right( ) - 8.0f - hex_w, cell.y, cell.h, hex, changed ? tokens::col_text : s.label_dim, tiny );
								const std::string_view name = names[ i ];
								const auto name_shown = xui::truncate( name, cell.w - 32.0f - 8.0f - hex_w - 8.0f );
								text_at( cell.x + 32.0f, cell.y, cell.h, name_shown, tokens::col_text );

								const auto now = pack_skin_color( slot );
								if ( now != pack_skin_color( unpack_skin_color( packed, l.defaults[ i ] ) ) )
								{
									skin_edit( def_index ).colors[ i ] = now;
								}
							}

							y += static_cast< float >( rows ) * k_cell_h + static_cast< float >( rows - 1 ) * k_cell_gap + k_gap;

							status = std::to_string( l.count ) + " from this skin";
							if ( changed_count > 0 ) status += "  \xC2\xB7  " + std::to_string( changed_count ) + " changed";
							reset_ready = changed_count > 0;

							// reset geral: todas voltam pra cor original do kit
							const auto reset_r = xui::rect{ toggle_r.x - 8.0f - 22.0f, head_y, 22.0f, k_head_h };
							const auto reset_hovered = reset_ready && !blocking && input.in_rect( reset_r );
							if ( reset_hovered )
							{
								dl.rect_filled( reset_r.x, reset_r.y, reset_r.w, reset_r.h, faded( tokens::col_text.alpha( 26 ) ), xdraw::corner_radius{ 7.0f } );
								island::tooltip( reset_r, "Reset all colors", fade_alpha, true );
							}
							{
								// seta circular: arco aberto + ponta
								const auto rc = faded( reset_ready ? ( reset_hovered ? tokens::col_text : tokens::col_text_dim ) : tokens::col_text_dim.alpha( 70 ) );
								const auto ccx = reset_r.x + reset_r.w * 0.5f, ccy = reset_r.y + reset_r.h * 0.5f;
								std::array<float, 22> pts{};
								for ( auto k = 0; k < 11; ++k )
								{
									const auto a = ( -200.0f + 290.0f * static_cast< float >( k ) / 10.0f ) * 3.14159265f / 180.0f;
									pts[ k * 2 ] = ccx + std::cos( a ) * 5.0f;
									pts[ k * 2 + 1 ] = ccy + std::sin( a ) * 5.0f;
								}
								dl.polyline( pts, rc, false, 1.4f );
								dl.line( pts[ 0 ], pts[ 1 ], pts[ 0 ] - 0.5f, pts[ 1 ] - 4.0f, rc, 1.4f );
								dl.line( pts[ 0 ], pts[ 1 ], pts[ 0 ] + 3.8f, pts[ 1 ] - 1.2f, rc, 1.4f );
							}
							if ( reset_hovered && input.mouse_clicked )
							{
								auto& edited = skin_edit( def_index );
								for ( auto i = 0; i < l.count; ++i )
								{
									edited.colors[ i ] = features::changer::paintkit_colors::k_unset;
									storage[ ctx_key | static_cast< std::uint64_t >( i ) ] = unpack_skin_color( features::changer::paintkit_colors::k_unset, l.defaults[ i ] );
								}
							}
						}
					}

					// estado ao lado do titulo (desenhado por ultimo: depende das linhas)
					{
						const auto sx = cx0 + title_w + 10.0f;
						const auto max_w = toggle_r.x - ( reset_ready || changed_count > 0 ? 38.0f : 8.0f ) - sx;
						const std::string_view status_view = status;
						const auto shown = xui::truncate( status_view, max_w );
						text_at( sx, head_y, k_head_h, shown, tokens::col_text_dim.alpha( 200 ), tiny );
					}
				}
				section_end( );

				// ── card Texture: desenho do usuario por cima da pintura ─────────
				// Camada por (arma, kit) em features::changer::skin_paint; a tela de
				// desenho e o paint_editor.hpp. So existe pra kit com pattern proprio
				// (custom paint / gunsmith / patina): e nessa textura que o desenho entra.
				if ( browsing->category != item_category::glove && view.paint_kit_id > 0 )
				{
					namespace paint = features::changer::skin_paint;
					auto paintable = features::changer::paintkit_colors::layout_for( def_index, view.paint_kit_id ).pattern != nullptr;
#ifdef AMPHS_PREVIEW
					paintable = true; // o preview nao tem a tabela de kits do jogo
#endif
					const auto drawn = paintable && paint::revision( def_index, view.paint_kit_id ) != 0;

					section_begin( );
					{
						constexpr auto k_head_h{ 26.0f };
						const auto head_y = y;
						const auto title_w = text_at( cx0, head_y, k_head_h, "Texture", s.label_dim, tiny );

						auto right = ctrl_r;
						const xui::rect paint_r{ right - 58.0f, head_y, 58.0f, k_head_h };
						right = paint_r.x - 6.0f;
						if ( island::chip( xui::fnv1a( "skin_editor_paint" ), paint_r, drawn ? "Edit" : "Paint", island::chip_kind::tint, fade_alpha, paintable ) )
						{
							rendering::paint_editor::open_args args{};
							args.def = def_index;
							args.kit = view.paint_kit_id;
							args.title = browsing->localized_name;
							if ( pk && !pk->localized_name.empty( ) ) args.title += " | " + pk->localized_name;
							args.parent = xui::fnv1a( "inventory_edit_popup" );
							// a pintura e na arma do preview: gira com a mesma rotacao do modal
							args.rot_x = &loadout_ui.rotation_x;
							args.rot_y = &loadout_ui.rotation_y;
							rendering::paint_editor::open( std::move( args ) );
						}

						if ( drawn )
						{
							const xui::rect remove_r{ right - 66.0f, head_y, 66.0f, k_head_h };
							right = remove_r.x - 6.0f;
							if ( island::chip( xui::fnv1a( "skin_editor_paint_remove" ), remove_r, "Remove", island::chip_kind::danger, fade_alpha ) )
							{
								paint::remove( def_index, view.paint_kit_id );
								features::changer::paintkit_colors::invalidate( );
							}
						}

						const std::string_view paint_status = !paintable ? "This finish has no texture to draw on"
							: !drawn ? "Draw on top of this skin" : "Drawing applied";
						const auto sx = cx0 + title_w + 10.0f;
						text_at( sx, head_y, k_head_h, xui::truncate( paint_status, right - sx ), tokens::col_text_dim.alpha( 200 ), tiny );
						y += k_head_h + k_gap;
					}
					section_end( );
				}
			}
			else
			{
				// ── aba Effects ──────────────────────────────────────────────────
				// Um card por efeito (features::changer::skin_effects / skin_glow). Fica fora
				// do applied_skin: mudar o efeito nao reconstroi o material da skin. So um
				// card aberto por vez; o estilo sai da lista do chip do cabecalho.
				using fx_t = settings::changer::skin_effect;
				using skin_fx = features::changer::skin_effects;

				const auto team = active_loadout_team( );
				auto& field = settings::g_changer.skin_effects;
				// efeito vale pros dois times (por time confundia: configurava num e jogava no outro)
				auto set_both = [ & ]( const fx_t& next ) { field.set( 2, def_index, next ); field.set( 3, def_index, next ); };

				// as listas de escolha vivem alem deste frame: nada capturado por referencia
				const auto get_fx = [ def_index ] { return settings::g_changer.skin_effects.get( active_loadout_team( ), def_index ); };
				const auto put_fx = [ def_index ]( const fx_t& next )
				{
					settings::g_changer.skin_effects.set( 2, def_index, next );
					settings::g_changer.skin_effects.set( 3, def_index, next );
				};

				auto nearest = [ ]( const float* values, int count, float v )
				{
					auto best{ 0 };
					for ( auto i = 1; i < count; ++i )
						if ( std::abs( values[ i ] - v ) < std::abs( values[ best ] - v ) ) best = i;
					return best;
				};

				enum class icon { particles, trail, glow, shader };
				auto draw_icon = [ & ]( icon kind, float cx, float cy, xdraw::color col )
				{
					const auto c = faded( col );
					switch ( kind )
					{
						case icon::particles: // faisca: 8 raios, 4 longos e 4 curtos
							for ( auto k = 0; k < 8; ++k )
							{
								const auto a = static_cast< float >( k ) * 0.7853982f;
								const auto r0 = ( k % 2 ) ? 2.8f : 2.4f, r1 = ( k % 2 ) ? 4.6f : 6.5f;
								dl.line( cx + std::cos( a ) * r0, cy + std::sin( a ) * r0, cx + std::cos( a ) * r1, cy + std::sin( a ) * r1, c, 1.4f );
							}
							break;
						case icon::trail: // rastro: curva longa + risco curto
						{
							std::array<float, 14> pts{};
							for ( auto k = 0; k < 7; ++k )
							{
								const auto t = static_cast< float >( k ) / 6.0f;
								pts[ k * 2 ] = cx - 6.5f + 13.0f * t;
								pts[ k * 2 + 1 ] = cy + 5.5f - 11.0f * std::sqrt( t );
							}
							dl.polyline( pts, c, false, 1.4f );
							dl.line( cx - 6.0f, cy - 1.0f, cx - 1.5f, cy - 5.0f, c, 1.4f );
							break;
						}
						case icon::glow: // sol
							dl.circle( cx, cy, 3.4f, c, 1.4f );
							for ( auto k = 0; k < 4; ++k )
							{
								const auto a = static_cast< float >( k ) * 1.5707963f;
								dl.line( cx + std::cos( a ) * 5.4f, cy + std::sin( a ) * 5.4f, cx + std::cos( a ) * 7.0f, cy + std::sin( a ) * 7.0f, c, 1.4f );
							}
							break;
						case icon::shader: // cubo
						{
							const std::array<float, 12> hex{ cx, cy - 6.5f, cx + 5.6f, cy - 3.2f, cx + 5.6f, cy + 3.2f, cx, cy + 6.5f, cx - 5.6f, cy + 3.2f, cx - 5.6f, cy - 3.2f };
							dl.polyline( hex, c, true, 1.3f );
							dl.line( cx - 5.6f, cy - 3.2f, cx, cy, c, 1.3f );
							dl.line( cx + 5.6f, cy - 3.2f, cx, cy, c, 1.3f );
							dl.line( cx, cy, cx, cy + 6.5f, c, 1.3f );
							break;
						}
					}
				};

				// Cabecalho de card: icone + nome + [cor] + chip do valor + seta. Devolve
				// 1 = chip clicado, 2 = resto do cabecalho clicado (ja abriu/fechou o card);
				// chip_out = retangulo do chip (ancora da lista).
				auto card_header = [ & ]( int card, icon kind, const char* name, std::string_view value, bool active,
					const xdraw::color* swatch, ID3D11ShaderResourceView* thumb, xui::rect& chip_out ) -> int
				{
					constexpr auto k_head_h{ 26.0f };
					const auto open = card_state == card;
					const auto hy = y;
					const auto head = xui::rect{ px, hy - k_card_pad, pw, k_head_h + k_card_pad * 2.0f };
					const auto arrow = xui::rect{ ctrl_r - 16.0f, hy, 16.0f, k_head_h };

					auto* const f = active ? bold : nullptr;
					if ( f ) xdraw::push_font( f );
					const std::string shown{ xui::truncate( value, 118.0f ) };
					if ( f ) xdraw::pop_font( );
					const auto vw = xdraw::measure_text( shown, f ).first;
					const auto lead = thumb ? 28.0f : 10.0f;
					const auto chip_w = std::floor( lead + vw + 6.0f + 9.0f + 9.0f );
					const auto chip = xui::rect{ arrow.x - 6.0f - chip_w, hy, chip_w, k_head_h };
					chip_out = chip;

					const auto chip_hovered = !blocking && input.in_rect( chip );
					const auto head_hovered = !blocking && input.in_rect( head ) && !chip_hovered;

					draw_icon( kind, cx0 + 8.0f, hy + k_head_h * 0.5f, active ? tokens::col_accent : tokens::col_text_dim );
					text_at( cx0 + 24.0f, hy, k_head_h, name, tokens::col_text, bold );

					if ( swatch && active && !open )
					{
						dl.rect_filled( chip.x - 8.0f - 16.0f, hy + 5.0f, 16.0f, 16.0f, faded( *swatch ), xdraw::corner_radius{ 5.0f } );
					}

					dl.rect_filled( chip.x, chip.y, chip.w, chip.h,
						faded( active ? s.control_on.alpha( chip_hovered ? 96 : 76 ) : tokens::col_text.alpha( chip_hovered ? 40 : 26 ) ), xdraw::corner_radius{ 9.0f } );
					if ( thumb )
					{
						dl.image( chip.x + 4.0f, hy + 4.0f, 18.0f, 18.0f, thumb, xdraw::corner_radius{ 4.0f }, faded( xdraw::color{ 255, 255, 255, 255 } ) );
					}
					const auto vcol = active ? tokens::col_text : tokens::col_text_dim;
					text_at( chip.x + lead, hy, k_head_h, shown, vcol, f );
					{
						const auto ax = chip.right( ) - 13.0f, ay = hy + k_head_h * 0.5f;
						dl.line( ax - 3.5f, ay - 1.5f, ax, ay + 2.0f, faded( vcol ), 1.4f );
						dl.line( ax, ay + 2.0f, ax + 3.5f, ay - 1.5f, faded( vcol ), 1.4f );
					}

					{
						const auto acol = faded( head_hovered ? tokens::col_text : tokens::col_text_dim.alpha( 170 ) );
						const auto ax = arrow.x + arrow.w * 0.5f, ay = hy + k_head_h * 0.5f;
						if ( open )
						{
							dl.line( ax - 4.0f, ay - 2.0f, ax, ay + 2.0f, acol, 1.5f );
							dl.line( ax, ay + 2.0f, ax + 4.0f, ay - 2.0f, acol, 1.5f );
						}
						else
						{
							dl.line( ax - 2.0f, ay - 4.0f, ax + 2.0f, ay, acol, 1.5f );
							dl.line( ax + 2.0f, ay, ax - 2.0f, ay + 4.0f, acol, 1.5f );
						}
					}

					y += k_head_h + k_gap;

					if ( chip_hovered && input.mouse_clicked ) return 1;
					if ( head_hovered && input.mouse_clicked )
					{
						editor_tab = open ? k_card_closed : card;
						return 2;
					}
					return 0;
				};

				// ── Particles: particula envolvendo a arma/faca em primeira pessoa ──
				{
					const auto fx = field.get( team, def_index );

					// "None" + estilos na ordem do generate.py (indice = estilo + 1)
					static constexpr const char* k_style_names[ ]{ "None", "Glow", "Flames", "Electric", "Sparks", "Smoke", "Stars", "Aura", "Rim",
						"Plasma", "Lightning", "Neon", "Pulse", "Scan", "Embers", "Frost", "Void", "Rainbow", "Inferno", "Spikes" };
					static_assert( std::size( k_style_names ) == skin_fx::k_style_count + 1, "skinfx names out of sync" );
					const auto style_index = std::clamp( fx.style + 1, 0, static_cast< int >( std::size( k_style_names ) ) - 1 );
					const auto fx_col = xdraw::color{ static_cast< std::uint8_t >( fx.color & 0xFF ), static_cast< std::uint8_t >( ( fx.color >> 8 ) & 0xFF ),
						static_cast< std::uint8_t >( ( fx.color >> 16 ) & 0xFF ), 0xFF };

					section_begin( );
					xui::rect chip{};
					if ( card_header( k_card_particles, icon::particles, "Particles", k_style_names[ style_index ], fx.active( ), &fx_col, nullptr, chip ) == 1 )
					{
						open_editor_choice_list( chip, "Particles", std::vector<std::string>( std::begin( k_style_names ), std::end( k_style_names ) ),
							[ get_fx ] { return get_fx( ).style + 1; },
							[ get_fx, put_fx ]( int i )
							{
								auto next = get_fx( );
								if ( next.style != i - 1 )
								{
									next.style = i - 1;
									put_fx( next );
								}
							} );
					}

					if ( card_state == k_card_particles )
					{
						row_sep( );
						if ( !fx.active( ) )
						{
							hint_row( "Pick a style on the chip to set it up." );
						}
						else
						{
							// ⚠️ color_picker guarda o ENDERECO da cor: storage estavel por team/def.
							static std::unordered_map<std::uint64_t, xdraw::color> fx_storage{};
							static std::uint64_t fx_synced{ ~0ull };
							const auto key = ( static_cast< std::uint64_t >( team ) << 32 ) | static_cast< std::uint16_t >( def_index );
							auto& slot = fx_storage[ key ];
							if ( fx_synced != key )
							{
								fx_synced = key;
								slot = fx_col;
							}

							color_row( "Color", "##skin_editor_fx_color", slot );
							const auto packed = 0xFF000000u | ( static_cast< std::uint32_t >( slot.b ) << 16 ) | ( static_cast< std::uint32_t >( slot.g ) << 8 ) | slot.r;
							if ( packed != ( fx.color | 0xFF000000u ) )
							{
								auto next = fx;
								next.color = packed;
								set_both( next );
							}

							// onde nasce: faca = contorno da lamina (fixo); arma = skin_effect::area
							// gravado 0 cano / 2 contorno da arma / 3 os dois; 1 = "cano" da config v2-v7 (le como cano)
							// (skin_effects.cpp make())
							if ( browsing->category == item_category::gun )
							{
								static constexpr const char* k_area_names[ ]{ "Muzzle", "Outline", "Both" };
								static constexpr int k_gun_area_values[ ]{ 0, 2, 3 };
								const auto area_now = fx.area == 2 ? 1 : fx.area == 3 ? 2 : 0;
								if ( const auto hit = seg_row( "Area", k_area_names, 3, area_now ); hit >= 0 && hit != area_now )
								{
									auto next = field.get( team, def_index );
									next.area = k_gun_area_values[ hit ];
									set_both( next );
								}
							}

							static constexpr const char* k_size_names[ ]{ "Small", "Normal", "Large", "Huge" };
							static constexpr float k_sizes[ ]{ 0.6f, 1.0f, 1.6f, 2.4f };
							static constexpr const char* k_density_names[ ]{ "Low", "Normal", "High", "Max" };
							static constexpr float k_densities[ ]{ 0.5f, 1.0f, 2.0f, 3.5f };

							const auto size_now = nearest( k_sizes, 4, fx.size );
							if ( const auto hit = seg_row( "Size", k_size_names, 4, size_now ); hit >= 0 && hit != size_now )
							{
								auto next = field.get( team, def_index );
								next.size = k_sizes[ hit ];
								set_both( next );
							}

							const auto density_now = nearest( k_densities, 4, fx.density );
							if ( const auto hit = seg_row( "Density", k_density_names, 4, density_now ); hit >= 0 && hit != density_now )
							{
								auto next = field.get( team, def_index );
								next.density = k_densities[ hit ];
								set_both( next );
							}

							if ( fx.style != fx_t::k_none && fx.style != skin_fx::k_glow_style )
							{
								text_at( cx0, y, k_row_h, "FX Glow", s.label_dim );
								if ( toggle_at( xui::fnv1a( "skin_editor_fx_glow" ), xui::rect{ ctrl_r - 36.0f, y + ( k_row_h - 20.0f ) * 0.5f, 36.0f, 20.0f }, fx.glow ) )
								{
									auto next = field.get( team, def_index );
									next.glow = !fx.glow;
									set_both( next );
								}
								y += k_row_h + k_gap;
							}
						}
					}
					section_end( );
				}

				// ── Trail (so faca): rastro da lamina seguindo a animacao real da faca ──
				// Independe do particle fx: roda junto com qualquer estilo.
				if ( is_knife )
				{
					const auto tfx = field.get( team, def_index );

					// "None" + TRAILS do generate.py (indice = trail + 1)
					static constexpr const char* k_trail_names[ ]{ "None", "Line", "Slash" };
					static_assert( std::size( k_trail_names ) == skin_fx::k_trail_count + 1, "knife trail names out of sync" );
					const auto trail_index = std::clamp( tfx.trail + 1, 0, static_cast< int >( std::size( k_trail_names ) ) - 1 );
					const auto trail_col = xdraw::color{ tfx.trail_color | 0xFF000000u };

					section_begin( );
					xui::rect chip{};
					if ( card_header( k_card_trail, icon::trail, "Trail", k_trail_names[ trail_index ], tfx.trail_active( ), &trail_col, nullptr, chip ) == 1 )
					{
						open_editor_choice_list( chip, "Trail", std::vector<std::string>( std::begin( k_trail_names ), std::end( k_trail_names ) ),
							[ get_fx ] { return get_fx( ).trail + 1; },
							[ get_fx, put_fx ]( int i )
							{
								auto next = get_fx( );
								if ( next.trail != i - 1 )
								{
									next.trail = i - 1;
									put_fx( next );
								}
							} );
					}

					if ( card_state == k_card_trail )
					{
						row_sep( );
						if ( !tfx.trail_active( ) )
						{
							hint_row( "Pick a style on the chip to set it up." );
						}
						else
						{
							// ⚠️ color_picker guarda o ENDERECO da cor: storage estavel por team/def
							static std::unordered_map<std::uint64_t, xdraw::color> trail_storage{};
							static std::uint64_t trail_synced{ ~0ull };
							const auto tkey = ( static_cast< std::uint64_t >( team ) << 32 ) | static_cast< std::uint16_t >( def_index );
							auto& tc = trail_storage[ tkey ];
							if ( trail_synced != tkey )
							{
								trail_synced = tkey;
								tc = trail_col;
							}

							color_row( "Color", "##skin_editor_trail_color", tc );
							if ( ( tc.val | 0xFF000000u ) != ( tfx.trail_color | 0xFF000000u ) )
							{
								auto next = field.get( team, def_index );
								next.trail_color = tc.val | 0xFF000000u;
								set_both( next );
							}

							static constexpr const char* k_width_names[ ]{ "Thin", "Normal", "Wide" };
							static constexpr float k_widths[ ]{ 0.6f, 1.0f, 1.6f };
							const auto width_now = nearest( k_widths, 3, tfx.trail_width );
							if ( const auto hit = seg_row( "Width", k_width_names, 3, width_now ); hit >= 0 && hit != width_now )
							{
								auto next = field.get( team, def_index );
								next.trail_width = k_widths[ hit ];
								set_both( next );
							}

							// vida da particula em s = quanto do caminho da lamina fica desenhado
							static constexpr const char* k_length_names[ ]{ "Short", "Normal", "Long" };
							static constexpr float k_lengths[ ]{ 0.12f, 0.22f, 0.4f };
							const auto length_now = nearest( k_lengths, 3, tfx.trail_length );
							if ( const auto hit = seg_row( "Length", k_length_names, 3, length_now ); hit >= 0 && hit != length_now )
							{
								auto next = field.get( team, def_index );
								next.trail_length = k_lengths[ hit ];
								set_both( next );
							}
						}
					}
					section_end( );
				}

				// ── Glow (features::changer::skin_glow) ─────────────────────────
				// Lamina (faca) / arma inteira acesa por MATERIAL: passes extras de
				// csgo_effects no modelo de 1a pessoa.
				{
					namespace glow_presets = features::changer::skin_glow_presets;
					const auto gfx = field.get( team, def_index );
					const auto has_glow = gfx.glow_style >= 0 && gfx.glow_style < glow_presets::k_count;
					const std::string glow_name = has_glow ? std::string{ xui::display_label( glow_presets::k_presets[ gfx.glow_style ].name ) } : std::string{ "None" };
					const auto glow_col = xdraw::color{ gfx.glow_color | 0xFF000000u };
					const auto rainbow = has_glow && glow_presets::k_presets[ gfx.glow_style ].animation == glow_presets::anim::rainbow;

					section_begin( );
					xui::rect chip{};
					if ( card_header( k_card_glow, icon::glow, "Glow", glow_name, has_glow, rainbow ? nullptr : &glow_col, nullptr, chip ) == 1 )
					{
						// "None" + presets na ordem de skin_glow_presets.hpp (indice = preset + 1)
						std::vector<std::string> names{ "None" };
						for ( auto i = 0; i < glow_presets::k_count; ++i ) names.emplace_back( xui::display_label( glow_presets::k_presets[ i ].name ) );
						open_editor_choice_list( chip, "Glow", std::move( names ),
							[ get_fx ] { return get_fx( ).glow_style + 1; },
							[ get_fx, put_fx ]( int i )
							{
								auto next = get_fx( );
								if ( next.glow_style != i - 1 )
								{
									next.glow_style = i - 1;
									put_fx( next );
								}
							} );
					}

					if ( card_state == k_card_glow )
					{
						row_sep( );
						if ( !has_glow )
						{
							hint_row( "Pick a style on the chip to set it up." );
						}
						else
						{
							const auto& preset = glow_presets::k_presets[ gfx.glow_style ];
							auto uses_c2 = false;
							auto animated = preset.animation != glow_presets::anim::none;
							for ( auto i = 0; i < preset.count; ++i )
							{
								uses_c2 |= preset.passes[ i ].tint == glow_presets::color::c2;
								for ( const auto& m : preset.passes[ i ].masks ) animated |= m.kind != glow_presets::pan::none;
							}

							// ⚠️ color_picker guarda o ENDERECO da cor: storage estavel por team/def/slot
							static std::unordered_map<std::uint64_t, xdraw::color> glow_storage{};
							static std::uint64_t glow_synced{ ~0ull };
							const auto gkey = ( static_cast< std::uint64_t >( team ) << 32 ) | static_cast< std::uint16_t >( def_index );
							auto& g1 = glow_storage[ gkey << 1 ];
							auto& g2 = glow_storage[ ( gkey << 1 ) | 1 ];
							if ( glow_synced != gkey )
							{
								glow_synced = gkey;
								g1 = xdraw::color{ gfx.glow_color | 0xFF000000u };
								g2 = xdraw::color{ gfx.glow_color2 | 0xFF000000u };
							}

							if ( !rainbow )
							{
								color_row( uses_c2 ? "Base" : "Color", "##skin_editor_glow_color", g1 );
								if ( ( g1.val | 0xFF000000u ) != ( gfx.glow_color | 0xFF000000u ) )
								{
									auto next = field.get( team, def_index );
									next.glow_color = g1.val | 0xFF000000u;
									set_both( next );
								}
							}

							if ( uses_c2 )
							{
								color_row( "Tip", "##skin_editor_glow_color2", g2 );
								if ( ( g2.val | 0xFF000000u ) != ( gfx.glow_color2 | 0xFF000000u ) )
								{
									auto next = field.get( team, def_index );
									next.glow_color2 = g2.val | 0xFF000000u;
									set_both( next );
								}
							}

							// brilho 0..2.3
							{
								constexpr auto k_max_bright{ 2.3f };
								char value[ 16 ]{};
								std::snprintf( value, sizeof( value ), "%.2f", gfx.glow_brightness );
								if ( const auto t = bar_row( "Brightness", xui::fnv1a( "skin_editor_glow_brightness" ), gfx.glow_brightness / k_max_bright, value ) )
								{
									const auto v = std::round( *t * k_max_bright * 100.0f ) / 100.0f;
									if ( v != gfx.glow_brightness )
									{
										auto next = field.get( team, def_index );
										next.glow_brightness = v;
										set_both( next );
									}
								}
							}

							if ( animated )
							{
								static constexpr const char* k_speed_names[ ]{ "Slow", "Normal", "Fast" };
								static constexpr float k_speeds[ ]{ 0.5f, 1.0f, 2.0f };
								const auto current = gfx.glow_speed < 0.75f ? 0 : gfx.glow_speed > 1.5f ? 2 : 1;
								if ( const auto hit = seg_row( "Speed", k_speed_names, 3, current ); hit >= 0 && hit != current )
								{
									auto next = field.get( team, def_index );
									next.glow_speed = k_speeds[ hit ];
									set_both( next );
								}
							}
						}
					}
					section_end( );
				}

				// ── Shader (features::changer::skin_glow, camada de shader) ──────
				// Os mesmos shaders do ceu / materiais fx (shader_materials_table.hpp) direto na
				// arma/faca de 1a pessoa e no preview: passe de material com o marcador, o hook
				// de SRV do sky_shader entrega o shader animado ao vivo.
				{
					namespace sm = features::world::shader_materials;
					const auto sfx = field.get( team, def_index );
					const auto has_shader = sfx.shader >= 0 && sfx.shader < sm::k_slot_count;

					static std::vector<Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>> shader_thumbs{};
					static int shader_grid_cat{};   // 0 skies, 1 fx
					static float shader_grid_scroll{};
					if ( shader_thumbs.empty( ) )
					{
						shader_thumbs.resize( sm::k_slot_count );
						for ( auto i = 0; i < sm::k_slot_count; ++i )
						{
							const auto& t = sm::k_slots[ i ].thumb;
							shader_thumbs[ i ] = xdraw::load_texture( std::span<const std::byte>{ reinterpret_cast< const std::byte* >( t.data( ) ), t.size( ) } );
						}
					}

					const std::string shader_name = has_shader ? std::string{ xui::display_label( sm::k_slots[ sfx.shader ].label ) } : std::string{ "None" };
					const auto was_open = card_state == k_card_shader;

					section_begin( );
					xui::rect chip{};
					const auto hit = card_header( k_card_shader, icon::shader, "Shader", shader_name, has_shader, nullptr,
						has_shader ? shader_thumbs[ sfx.shader ].Get( ) : nullptr, chip );
					// o chip do shader nao tem lista: a escolha e a grade de miniaturas do card
					if ( hit == 1 ) editor_tab = was_open ? k_card_closed : k_card_shader;
					if ( hit != 0 && !was_open )
					{
						if ( has_shader ) shader_grid_cat = sm::k_slots[ sfx.shader ].square ? 1 : 0;
						shader_grid_scroll = 0.0f;
					}

					if ( was_open )
					{
						row_sep( );

						// "None" desliga; Skies / FX trocam a categoria da grade
						static constexpr const char* k_cat_names[ ]{ "None", "Skies", "FX" };
						if ( const auto cat_hit = seg_row( "", k_cat_names, 3, has_shader ? shader_grid_cat + 1 : 0 ); cat_hit >= 0 )
						{
							if ( cat_hit == 0 )
							{
								if ( has_shader )
								{
									auto next = field.get( team, def_index );
									next.shader = fx_t::k_none;
									set_both( next );
								}
							}
							else if ( cat_hit - 1 != shader_grid_cat )
							{
								shader_grid_cat = cat_hit - 1;
								shader_grid_scroll = 0.0f;
							}
						}

						int shown[ sm::k_slot_count ]{};
						auto shown_count = 0;
						for ( auto i = 0; i < sm::k_slot_count; ++i )
						{
							if ( ( sm::k_slots[ i ].square ? 1 : 0 ) == shader_grid_cat )
								shown[ shown_count++ ] = i;
						}

						// grade com viewport e rolagem proprios (roda do mouse)
						constexpr int k_cols = 5;
						constexpr auto k_cell_gap = 5.0f;
						const auto cell = std::floor( ( cw - 6.0f - k_cell_gap * ( k_cols - 1 ) ) / k_cols );
						const auto row_h = cell + 14.0f + k_cell_gap;
						const auto rows = ( shown_count + k_cols - 1 ) / k_cols;
						const auto content_h = rows * row_h;
						const auto view_h = std::min( content_h, std::floor( row_h * 2.25f ) );
						const auto grid = xui::rect{ cx0, y, cw, view_h };
						const auto max_scroll = std::max( 0.0f, content_h - view_h );
						const auto grid_hovered = !blocking && input.in_rect( grid );
						if ( grid_hovered && input.scroll_delta != 0.0f && max_scroll > 0.0f )
						{
							shader_grid_scroll -= input.scroll_delta * row_h * 0.75f;
							xui::ctx( ).input.scroll_delta = 0.0f; // nao rola o painel junto
						}
						shader_grid_scroll = std::clamp( shader_grid_scroll, 0.0f, max_scroll );

						dl.push_clip( grid.x, grid.y, grid.w, grid.h );
						for ( auto k = 0; k < shown_count; ++k )
						{
							const auto i = shown[ k ];
							const auto thumb = xui::rect{ grid.x + ( k % k_cols ) * ( cell + k_cell_gap ), grid.y + ( k / k_cols ) * row_h - shader_grid_scroll, cell, cell };
							if ( thumb.bottom( ) + 14.0f < grid.y || thumb.y > grid.bottom( ) )
								continue;
							const auto hovered = grid_hovered && input.in_rect( thumb );
							const auto selected = i == sfx.shader;
							if ( shader_thumbs[ i ] )
								dl.image( thumb.x, thumb.y, thumb.w, thumb.h, shader_thumbs[ i ].Get( ), xdraw::corner_radius{ 6.0f }, faded( xdraw::color{ 255, 255, 255, 255 } ) );
							const auto border = selected ? tokens::col_accent : hovered ? tokens::col_text : tokens::col_text_dim.alpha( 50 );
							dl.rect( thumb.x, thumb.y, thumb.w, thumb.h, faded( border ), xdraw::corner_radius{ 6.0f }, selected ? 2.0f : 1.0f );
							const std::string label{ xui::display_label( sm::k_slots[ i ].label ) };
							if ( tiny ) xdraw::push_font( tiny );
							const auto name = xui::truncate( label, cell );
							const auto [tw, th] = xdraw::measure_text( name );
							dl.text( std::floor( thumb.x + ( cell - tw ) * 0.5f ), std::floor( thumb.bottom( ) + 1.0f ), name, faded( selected || hovered ? tokens::col_text : tokens::col_text_dim ) );
							if ( tiny ) xdraw::pop_font( );
							if ( hovered && input.mouse_clicked && !selected )
							{
								auto next = field.get( team, def_index );
								next.shader = i;
								set_both( next );
							}
						}
						dl.pop_clip( );

						if ( max_scroll > 0.0f )
						{
							const auto track = xui::rect{ grid.right( ) - 3.0f, grid.y, 3.0f, grid.h };
							const auto bar_h = std::max( 24.0f, grid.h * ( view_h / content_h ) );
							const auto bar_y = track.y + ( track.h - bar_h ) * ( shader_grid_scroll / max_scroll );
							dl.rect_filled( track.x, track.y, track.w, track.h, faded( tokens::col_text_dim.alpha( 30 ) ), xdraw::corner_radius{ 1.5f } );
							dl.rect_filled( track.x, bar_y, track.w, bar_h, faded( tokens::col_text.alpha( 140 ) ), xdraw::corner_radius{ 1.5f } );
						}
						y += view_h + k_gap;

						if ( has_shader )
						{
							static constexpr const char* k_blend_names[ ]{ "Cover", "Add" };
							const auto blend = sfx.shader_blend == 1 ? 1 : 0;
							if ( const auto blend_hit = seg_row( "Blend", k_blend_names, 2, blend ); blend_hit >= 0 && blend_hit != blend )
							{
								auto next = field.get( team, def_index );
								next.shader_blend = blend_hit;
								set_both( next );
							}

							if ( is_knife )
							{
								static constexpr const char* k_area_names[ ]{ "Blade", "Whole" };
								const auto area_now = sfx.shader_area == 1 ? 1 : 0;
								if ( const auto area_hit = seg_row( "Area", k_area_names, 2, area_now ); area_hit >= 0 && area_hit != area_now )
								{
									auto next = field.get( team, def_index );
									next.shader_area = area_hit;
									set_both( next );
								}
							}

							// opacidade 0..1
							{
								const auto t_now = std::clamp( sfx.shader_opacity, 0.0f, 1.0f );
								char value[ 16 ]{};
								std::snprintf( value, sizeof( value ), "%.0f%%", t_now * 100.0f );
								if ( const auto t = bar_row( "Opacity", xui::fnv1a( "skin_editor_shader_opacity" ), t_now, value ) )
								{
									const auto v = std::round( *t * 100.0f ) / 100.0f;
									if ( v != sfx.shader_opacity )
									{
										auto next = field.get( team, def_index );
										next.shader_opacity = v;
										set_both( next );
									}
								}
							}
						}
					}
					section_end( );
				}
			}

			cursor_at( px, top_y );
			s_sections[ tab_slot ] = sections_now;
			s_section_count[ tab_slot ] = section_count;

			xui::layout::item( pw, y - top_y );
			xui::end_child( );

			// ── acoes: rodape fixo, fora do child (nao rola com a aba) ─────────
			{
				const auto fx0 = area.x + s.window_pad_x;
				const auto fw = area.w - s.window_pad_x * 2.0f;
				constexpr auto k_btn_h{ 34.0f };
				const auto by = area.y + area.h - k_btn_h;
				auto right = fx0 + fw;

				// lixeira rosada: tira a skin do item (so quando o editor tem skin pra ele)
				if ( skin_map( ).contains( def_index ) )
				{
					const auto rm = xui::rect{ right - k_btn_h, by, k_btn_h, k_btn_h };
					right = rm.x - 6.0f;
					const auto rm_hovered = !blocking && input.in_rect( rm );
					const auto hv = xui::anim::lerp( xui::fnv1a( "skin_editor_remove" ), rm_hovered ? 1.0f : 0.0f, 16.0f );
					dl.rect_filled( rm.x, rm.y, rm.w, rm.h, faded( xdraw::color{ 233, 120, 140, static_cast< std::uint8_t >( 40.0f + 44.0f * hv ) } ), xdraw::corner_radius{ 11.0f } );
					const auto ink = faded( xui::lerp( xdraw::color{ 244, 164, 178, 255 }, xdraw::color{ 255, 214, 222, 255 }, hv ) );
					const auto ix = std::floor( rm.x + rm.w * 0.5f ), iy = std::floor( rm.y + rm.h * 0.5f );
					dl.line( ix - 6.0f, iy - 4.0f, ix + 6.0f, iy - 4.0f, ink, 1.4f );
					dl.line( ix - 2.0f, iy - 6.5f, ix + 2.0f, iy - 6.5f, ink, 1.4f );
					dl.line( ix - 2.0f, iy - 6.5f, ix - 2.0f, iy - 4.0f, ink, 1.4f );
					dl.line( ix + 2.0f, iy - 6.5f, ix + 2.0f, iy - 4.0f, ink, 1.4f );
					dl.line( ix - 4.5f, iy - 4.0f, ix - 3.5f, iy + 6.5f, ink, 1.4f );
					dl.line( ix + 4.5f, iy - 4.0f, ix + 3.5f, iy + 6.5f, ink, 1.4f );
					dl.line( ix - 3.5f, iy + 6.5f, ix + 3.5f, iy + 6.5f, ink, 1.4f );
					dl.line( ix - 1.5f, iy - 1.0f, ix - 1.5f, iy + 3.5f, ink, 1.2f );
					dl.line( ix + 1.5f, iy - 1.0f, ix + 1.5f, iy + 3.5f, ink, 1.2f );
					if ( rm_hovered )
					{
						island::tooltip( rm, "Remove skin", fade_alpha, true );
					}
					if ( rm_hovered && input.mouse_clicked )
					{
						skin_map( ).erase( def_index );
						// O editor e copia; sem isto o changer seguia aplicando ate o
						// proximo commit. Remover = arma volta pra skin real do inventario.
						if ( editor_active )
						{
							settings::g_changer.skins.for_team( editor_team ).erase( def_index );
						}
						xui::overlays::close( xui::fnv1a( "inventory_edit_popup" ) );
					}
				}

				// Both teams: mesma acao do ✓✓ (draw_add_both)
				{
					const auto state = editor_both_state( def_index, skin_view( def_index ) );
					const auto label_w = xdraw::measure_text( "Both teams" ).first;
					const auto bw = std::floor( 11.0f + 16.0f + 7.0f + label_w + 12.0f );
					const auto r = xui::rect{ right - bw, by, bw, k_btn_h };
					right = r.x - 6.0f;
					const auto hovered = !blocking && input.in_rect( r );
					const auto hv = xui::anim::lerp( xui::fnv1a( "skin_editor_both" ), hovered && state.supported ? 1.0f : 0.0f, 16.0f );
					dl.rect_filled( r.x, r.y, r.w, r.h, faded( tokens::col_text.alpha( static_cast< std::uint8_t >( 26.0f + 18.0f * hv ) ) ), xdraw::corner_radius{ 11.0f } );
					const auto ink = faded( state.both ? xdraw::color{ 111, 207, 144, 255 } : state.supported ? tokens::col_text : tokens::col_text_dim.alpha( 110 ) );
					for ( auto i = 0; i < 2; ++i )
					{
						const auto x = r.x + 11.0f + static_cast< float >( i ) * 6.0f, cy = std::floor( r.y + r.h * 0.5f );
						dl.line( x, cy, x + 3.0f, cy + 3.0f, ink, 1.4f );
						dl.line( x + 3.0f, cy + 3.0f, x + 9.0f, cy - 4.0f, ink, 1.4f );
					}
					const auto [tw, th] = xdraw::measure_text( "Both teams" );
					dl.text( std::floor( r.x + 11.0f + 16.0f + 7.0f ), std::floor( r.y + ( r.h - th ) * 0.5f ), "Both teams", ink );
					if ( hovered )
					{
						island::tooltip( r, state.supported ? "Add item to both teams" : "Available for one team only", fade_alpha, true );
						if ( state.supported && input.mouse_clicked )
						{
							features::changer::random_loadout::equip_both( def_index, skin_view( def_index ) );
						}
					}
				}

				// Add Item preenchido
				{
					const auto r = xui::rect{ fx0, by, right - fx0, k_btn_h };
					const auto hovered = !blocking && input.in_rect( r );
					const auto hv = xui::anim::lerp( xui::fnv1a( "skin_editor_add" ), hovered ? 1.0f : 0.0f, 16.0f );
					dl.rect_filled( r.x, r.y, r.w, r.h, faded( xui::lerp( s.control_on, xdraw::color{ 255, 255, 255, 255 }, 0.14f * hv ) ), xdraw::corner_radius{ 11.0f } );
					const auto [tw, th] = xdraw::measure_text( "Add Item", bold );
					dl.text( std::floor( r.x + ( r.w - tw ) * 0.5f ), std::floor( r.y + ( r.h - th ) * 0.5f ), "Add Item", faded( xdraw::color{ 255, 255, 255, 255 } ), bold );
					if ( hovered && input.mouse_clicked )
					{
						features::changer::equipment::request_skin( def_index, skin_view( def_index ), active_loadout_team( ) );
					}
				}
			}
		}

		static inline void draw_custom_agent_browser( float x, float y, float w, float h, float wx, float wy, float fade_alpha )
		{
			auto& dl = xui::draw::current( );
			const auto& style = xui::ctx( ).style;
			auto& econ = features::changer::g_econ_item_system;
			const int target = skins_ui.browsing_agent_team;
			const auto config_target = custom_model_target( target );
			features::changer::player_model::scan_once( );
			std::vector<features::changer::player_model::entry> models;
			{
				std::lock_guard lock{ features::changer::player_model::g_models_mutex };
				models = features::changer::player_model::g_models;
			}
			if ( model_inspection.target != target )
			{
				model_inspection = {};
				model_inspection.target = target;
				if ( config_target.enabled->value ) model_inspection.path = config_target.path->value;
				if ( model_inspection.path.empty( ) && !models.empty( ) ) model_inspection.path = models.front( ).rel;
			}
			bool available = false;
			for ( const auto& model : models )
			{
				if ( model.rel != model_inspection.path ) continue;
				model_inspection.name = model.name;
				model_inspection.image = model.preview;
				available = true;
				break;
			}
			// Resolve a same-team base without writing to any equipped agent setting.
			const auto* base = econ.find_def( editor_agent );
			using category = features::changer::econ_item_system::item_category;
			if ( !base || base->category != category::agent || (base->team( ) != 0 && base->team( ) != active_loadout_team( )) )
			{
				base = nullptr;
				for ( const auto* agent : econ.agents( ) )
				{
					if ( agent->team( ) != 0 && agent->team( ) != active_loadout_team( ) ) continue;
					base = agent;
					break;
				}
			}
			model_inspection.def = base ? base->def_index : 0;
			loadout_ui.selected_def = model_inspection.def;
			xui::layout::set_cursor( x-wx, y-wy );
			if ( !xui::begin_child( "##custom_agent_browser", w, h, false ) ) return;
			const auto* win = xui::layout::current_window( );
			const float ix = win->bounds.x + style.window_pad_x, iy = win->bounds.y + style.window_pad_y;
			const float iw = win->bounds.w - style.window_pad_x*2.f, ih = win->bounds.h - style.window_pad_y*2.f;
			xui::layout::set_cursor( ix-win->bounds.x, iy-win->bounds.y );
			if ( xui::button( "Back", 60.f, 26.f ) )
			{
				request_page( skins_page::grid );
				skins_ui.search_buf.clear( );
			}
			dl.text( ix+72.f, iy+6.f, std::string{config_target.title} + " models", tokens::col_text );
			xui::layout::set_cursor( ix+iw-90.f-win->bounds.x, iy-win->bounds.y );
			if ( xui::button( "Rescan", 90.f, 26.f ) )
			{
				features::changer::player_model::scan( );
				++custom_preview_retry_revision;
			}
			const float left_w = std::floor( iw*.48f ), right_x = ix+left_w+12.f, right_w = iw-left_w-12.f;
			const float content_y = iy+36.f, content_h = std::max( 80.f, ih-36.f );
			xui::layout::set_cursor( ix-win->bounds.x, content_y-win->bounds.y );
			xui::text_input( "##custom_agent_search", skins_ui.search_buf, 64, "Search models...", left_w );
			const auto needle = features::changer::weapon_model::lower( skins_ui.search_buf );
			std::erase_if( models, [&](const auto& model) {
				return !needle.empty( ) && features::changer::weapon_model::lower( model.rel + " " + model.name ).find( needle ) == std::string::npos;
			} );
			const float grid_y = content_y+34.f, grid_h = std::max( 40.f, content_h-34.f );
			xui::layout::set_cursor( ix-win->bounds.x, grid_y-win->bounds.y );
			if ( xui::begin_column( "##custom_agent_cards", left_w, grid_h ) )
			{
				const auto* grid = xui::layout::current_window( );
				const int columns = std::max( 1, static_cast<int>( (left_w+k_card_gap)/(k_card_w_ref+k_card_gap) ) );
				const float cw = std::floor( (left_w-(columns-1)*k_card_gap)/columns );
				const float ch = std::floor( cw*(k_card_h_ref/k_card_w_ref) );
				const int rows = (static_cast<int>(models.size( ))+columns-1)/columns;
				xui::layout::item( left_w, std::max( 30.f, rows*(ch+k_card_gap)-k_card_gap ) );
				for ( int i=0; i<static_cast<int>(models.size( )); ++i )
				{
					const xui::rect card{ grid->bounds.x+(i%columns)*(cw+k_card_gap), grid->bounds.y-grid->scroll_y+(i/columns)*(ch+k_card_gap), cw, ch };
					if ( card.bottom( ) < grid->bounds.y || card.y > grid->bounds.bottom( ) ) continue;
					const bool equipped = config_target.enabled->value && config_target.path->value == models[i].rel;
					draw_custom_model_tile( card, models[i], equipped, fade_alpha, target );
				}
				if ( models.empty( ) ) dl.text( grid->bounds.x+4.f, grid->bounds.y+4.f, "No models found", tokens::col_text_dim );
				xui::end_column( );
			}
			const float preview_h = std::max( 40.f, content_h-80.f );
			const xui::rect panel{ right_x, content_y, right_w, preview_h };
			draw_preview_panel( panel, fade_alpha );
			dl.text( right_x, panel.bottom( )+6.f, xui::truncate( model_inspection.name, right_w ), tokens::col_text );
			dl.text( right_x, panel.bottom( )+25.f, "Drag to rotate - scroll to zoom", tokens::col_text_dim );
			const bool equipped = config_target.enabled->value && config_target.path->value == model_inspection.path;
			xui::layout::set_cursor( right_x-win->bounds.x, panel.bottom( )+48.f-win->bounds.y );
			if ( xui::button( equipped ? "Equipped" : "Equip model", 108.f, 26.f ) && available && !equipped && !model_inspection.path.empty( ) )
			{
				config_target.path->value = model_inspection.path;
				config_target.name->value = model_inspection.name;
				config_target.enabled->value = true;
			}
			xui::layout::set_cursor( right_x+116.f-win->bounds.x, panel.bottom( )+48.f-win->bounds.y );
			if ( xui::button( "Use stock", 86.f, 26.f ) )
			{
				config_target.enabled->value = false;
				config_target.path->value.clear( );
				config_target.name->value.clear( );
				model_inspection.path.clear( );
				model_inspection.image.clear( );
				model_inspection.name = "Stock agent";
			}
			xui::layout::set_cursor( ix-win->bounds.x, iy-win->bounds.y );
			xui::layout::item( iw, ih );
			xui::end_child( );
			submit_preview( );
		}

		// ─── C4: codigo da tela (bomb_code.cpp) ──────────────────────────────
		static inline void draw_bomb_code_panel( const xui::rect& area, float fade_alpha )
		{
			namespace bomb = features::changer::bomb_code;
			auto& c = xui::ctx( );
			auto& dl = xui::draw::current( );
			auto& cfg = settings::g_changer.bomb_code;
			const auto w = std::min( area.w, 340.0f );
			const auto x = std::floor( area.x + ( area.w - w ) * 0.5f );
			auto y = area.y + 4.0f;
			const auto alpha = [ fade_alpha ]( xdraw::color col ) { col.a = static_cast< std::uint8_t >( col.a * fade_alpha ); return col; };

			dl.text( x, y, "Bomb screen", alpha( tokens::col_text ) );
			y += 22.0f;

			{
				xui::window_state row{};
				row.bounds = { x, y, w, 26.0f };
				row.is_child = true;
				c.windows.push_back( std::move( row ) );
				xui::push_id( "bomb_code_panel" );
				xui::checkbox( "Custom bomb code", cfg.enabled );
				xui::pop_id( );
				c.windows.pop_back( );
			}
			y += 32.0f;

			// 7 no maximo: a string fica no buffer inline (o FSN le sem lock)
			const auto* win = xui::layout::current_window( );
			xui::layout::set_cursor( x - win->bounds.x, y - win->bounds.y );
			if ( xui::text_input( "##bomb_code", cfg.code.value, bomb::k_code_length, "7355608", w ) )
			{
				std::string typed;
				for ( const auto raw : cfg.code.value )
				{
					const auto ch = raw >= 'a' && raw <= 'z' ? static_cast< char >( raw - 32 ) : raw;
					if ( bomb::supported( ch ) && typed.size( ) < static_cast< std::size_t >( bomb::k_code_length ) ) typed += ch;
				}
				cfg.code.value = std::move( typed );
			}
			y += 34.0f;

			dl.text( x, y, xui::truncate( "0-9  A-J L N-U Y  - _ =  (7-segment)", w ), alpha( tokens::col_text_dim ) );
			y += 18.0f;
			const auto status = cfg.enabled.value ? bomb::status( ) : std::string{};
			if ( !status.empty( ) )
			{
				const auto ok = status == "Applied";
				dl.text( x, y, xui::truncate( status, w ), alpha( ok ? xdraw::color{ 111, 207, 144, 255 } : tokens::col_text_dim ) );
			}
		}

        static inline void draw_attachment_control(const xui::rect& area)
        {
            const int slot=modal_place_slot;
            if(slot<0)return;
            auto value=cosmetic_draft.matches(loadout_ui.selected_def,active_loadout_team())
                ? cosmetic_draft.value : skin_view(loadout_ui.selected_def);
            auto& c=xui::ctx();
            xui::window_state local{};local.bounds=area;local.is_child=true;
            c.windows.push_back(std::move(local));xui::push_id("attachment_control");
            bool changed=false;
            if(slot<static_cast<int>(settings::changer::k_sticker_slots))
                changed=xui::slider_float("Wear",value.stickers[slot].wear,0.f,1.f,"%.3f");
            else changed=xui::slider_int("Charm seed",value.keychain.seed,0,100000);
            xui::pop_id();c.windows.pop_back();
            if(changed) {
                if(cosmetic_draft.matches(loadout_ui.selected_def,active_loadout_team()))cosmetic_draft.value=value;
                else skin_edit(loadout_ui.selected_def)=value;
            }
        }

		static inline void draw_skin_modal( float content_x, float body_y, float content_w, float body_h, float wx, float wy, float fade_alpha )
		{
			auto& econ = features::changer::g_econ_item_system;
			auto& dl = xui::draw::current( );
			const auto& s = xui::ctx( ).style;
			const auto& input = xui::ctx( ).input;

			const auto* browsing = econ.find_def( skins_ui.browsing_def );
			if ( !browsing )
			{
				// Nunca sair daqui sem desenhar: um frame em branco no meio da
				// transicao aparece como tela preta.
				request_page( skins_page::grid );
				draw_loadout_page( content_x, body_y, content_w, body_h, wx, wy, fade_alpha );
				return;
			}

			// o preview do modal e o item sendo editado
			loadout_ui.selected_def = skins_ui.browsing_def;

			xui::layout::set_cursor( content_x - wx, body_y - wy );

			xui::push_style_color( xui::style_col::child_bg, xdraw::color{ 0, 0, 0, 0 } );
			const auto modal_open = xui::begin_child( "##skin_modal", content_w, body_h, false );
			xui::pop_style_color( );
			if ( !modal_open )
			{
				return;
			}

			const auto win_bounds = xui::layout::current_window( )->bounds;
			const auto inner_x = win_bounds.x + s.window_pad_x;
			const auto inner_y = win_bounds.y + s.window_pad_y;
			const auto inner_w = win_bounds.w - s.window_pad_x * 2.0f;
			const auto inner_h = win_bounds.h - s.window_pad_y * 2.0f;

			constexpr auto k_title_h{ 30.0f };

			xui::overlays::touch(xui::fnv1a("inventory_edit_popup"));

			// ── lixeira (neverlose): tira a skin do item, volta a do inventario ──
			// Antes do skin_view abaixo: a referencia dele aponta pra entrada que o
			// erase apaga.
			if ( skin_map( ).contains( skins_ui.browsing_def ) )
			{
				const auto bin = xui::rect{ inner_x + inner_w - 52.0f, inner_y + 2.0f, 20.0f, 20.0f };
				const auto hovered = !xui::ctx( ).overlay_blocking( ) && input.in_rect( bin );
				auto col = hovered ? xdraw::color{ 255, 100, 100, 255 } : xdraw::color{ 235, 75, 75, 200 };
				col.a = static_cast< std::uint8_t >( col.a * fade_alpha );

				const auto cx = bin.x + bin.w * 0.5f;
				dl.line( cx - 6.0f, bin.y + 5.0f, cx + 6.0f, bin.y + 5.0f, col, 1.4f );
				dl.rect_filled( cx - 2.0f, bin.y + 3.0f, 4.0f, 1.5f, col );
				dl.rect( cx - 4.5f, bin.y + 7.0f, 9.0f, 10.0f, col, xdraw::corner_radius{ 1.5f }, 1.3f );
				dl.line( cx - 1.5f, bin.y + 9.5f, cx - 1.5f, bin.y + 14.5f, col, 1.0f );
				dl.line( cx + 1.5f, bin.y + 9.5f, cx + 1.5f, bin.y + 14.5f, col, 1.0f );

				if ( hovered && input.mouse_clicked )
				{
					const auto def_index = skins_ui.browsing_def;
					skin_map( ).erase( def_index );
					// mesmo caminho do "remove skin" do editor: sem isto o changer
					// seguia aplicando a copia ate o proximo commit
					if ( editor_active )
					{
						settings::g_changer.skins.for_team( editor_team ).erase( def_index );
					}
				}
			}

			const auto& skin = skin_view( skins_ui.browsing_def );

			// ── titulo centrado + sublinhado ─────────────────────────────────
			{
				std::string title = browsing->localized_name;
				if ( const auto* pk = econ.find_paint_kit( skin.paint_kit_id ); pk && skin.paint_kit_id != 0 )
				{
					title += " | " + pk->localized_name;
				}

				const auto trunc = xui::truncate( title, inner_w - 80.0f );
				const auto [tw, th] = xdraw::measure_text( trunc );

				auto col = tokens::col_text;
				col.a = static_cast< std::uint8_t >( col.a * fade_alpha );

				const auto tx = std::floor( inner_x + ( inner_w - tw ) * 0.5f );
				dl.text( tx, inner_y + ( k_title_h - th ) * 0.5f - 2.0f, trunc, col );

				// sublinhado na cor da raridade da skin (lavanda sem skin), como no neverlose
				auto rule = skin.paint_kit_id != 0
					? k_rarity_colors[ std::clamp( econ.combined_rarity( skins_ui.browsing_def, skin.paint_kit_id ), 0, 7 ) ]
					: tokens::col_accent;
				rule.a = static_cast< std::uint8_t >( 230.0f * fade_alpha );
				const auto rule_w = std::max( tw, 120.0f );
				dl.rect_filled( std::floor( inner_x + ( inner_w - rule_w ) * 0.5f ), inner_y + k_title_h - 6.0f, rule_w, 2.0f, rule, xdraw::corner_radius{ 1.0f } );
			}

			// ── X de fechar ──────────────────────────────────────────────────
			{
				const auto close = xui::rect{ inner_x + inner_w - 22.0f, inner_y + 2.0f, 20.0f, 20.0f };
				const auto hovered = !xui::ctx( ).overlay_blocking( ) && input.in_rect( close );

				if ( hovered && input.mouse_clicked )
				{
					request_page( skins_page::grid );
					skins_ui.search_buf.clear( );
				}

				auto col = hovered ? tokens::col_text : tokens::col_text_dim;
				col.a = static_cast< std::uint8_t >( col.a * fade_alpha );

				const auto cx = close.x + close.w * 0.5f;
				const auto cy = close.y + close.h * 0.5f;
				dl.line( cx - 5.0f, cy - 5.0f, cx + 5.0f, cy + 5.0f, col, 1.4f );
				dl.line( cx + 5.0f, cy - 5.0f, cx - 5.0f, cy + 5.0f, col, 1.4f );
			}

			// ── preview 3d ───────────────────────────────────────────────────
			const auto preview_y = inner_y + k_title_h + 6.0f;
			// O mesmo preview serve para escolher e posicionar todos os cosmeticos.
			const auto preview_h = std::floor( inner_h * 0.45f );

			// slot escolhido na fita: arrastar/roda no preview mexe nele (modo
			// nativo), sem abrir outra tela
			if ( modal_place_def != loadout_ui.selected_def )
			{
				modal_place_def = loadout_ui.selected_def;
				modal_place_slot = -1;
			}
			if ( modal_place_slot >= 0 )
			{
				if ( !cosmetic_draft.matches( loadout_ui.selected_def, active_loadout_team( ) ) )
				{
					finish_cosmetic_edit( );
					cosmetic_draft.begin( skin_view( loadout_ui.selected_def ), loadout_ui.selected_def, active_loadout_team( ) );
				}
				auto& placing = cosmetic_draft.value;
				int kind{};
				if ( modal_place_slot < static_cast< int >( settings::changer::k_sticker_slots )
					&& placing.stickers[ static_cast< std::size_t >( modal_place_slot ) ].active( ) )
				{
					preview_sticker_drag_slot = modal_place_slot;
					kind = 1;
				}
				else if ( modal_place_slot == static_cast< int >( settings::changer::k_sticker_slots ) && placing.keychain.active( ) )
				{
					preview_charm_drag = true;
					kind = 2;
				}
				else
				{
					modal_place_slot = -1;
				}
				native_place_session( kind, std::max( 0, preview_sticker_drag_slot ), placing );
			}

			draw_preview_panel( xui::rect{ inner_x, preview_y, inner_w, preview_h }, fade_alpha );

			if ( modal_place_slot >= 0 )
			{
				const auto placed = features::preview::get_placement( );
				const char* hint = !placed.active ? "Loading placement mode..."
					: preview_charm_drag ? "Drag: move charm  ·  Shift+drag: turn  ·  Wheel: zoom  ·  click the charm again for options"
					: "Drag: move  ·  Wheel: rotate  ·  Shift+drag: turn  ·  Ctrl+wheel: zoom  ·  click the slot again to change it";
				auto hint_col = tokens::col_text_dim;
				hint_col.a = static_cast< std::uint8_t >( hint_col.a * fade_alpha );
				const auto trunc = xui::truncate( hint, inner_w - 12.0f );
				const auto [hw, hh] = xdraw::measure_text( trunc );
				dl.text( std::floor( inner_x + ( inner_w - hw ) * 0.5f ), preview_y + preview_h - hh - 4.0f, trunc, hint_col );
			}
			preview_sticker_drag_slot = -1;
			preview_charm_drag = false;

			// ── fita de sticker/chaveiro (so arma de fogo) ───────────────────
			auto rows_y = preview_y + preview_h + 8.0f;

			if ( supports_cosmetics( browsing ) )
			{
                const float controls_w=std::min(inner_w,424.f), strip_w=std::min(260.f,controls_w*.64f);
                const float strip_x=std::floor(inner_x+(inner_w-controls_w)*.5f);
                draw_cosmetic_strip({strip_x,rows_y+7.f,strip_w,26.f},fade_alpha);
                const auto control=xui::rect{strip_x+strip_w+12.f,rows_y,controls_w-strip_w-12.f,42.f};
                draw_attachment_control(control);
                rows_y+=48.f;
			}

			// ── barra do item (neverlose) ────────────────────────────────────
			// Linha 1: icones [ajustes][modelo][add item][ambos] + nome do item.
			// Separador. Linha 2: ordenacao + busca na largura toda.
			constexpr auto k_bar_h{ 24.0f };
			{
				const auto blocking = xui::ctx( ).overlay_blocking( );
				const auto icon_button = [ & ]( const xui::rect& r, bool on, std::uintptr_t anim_id ) -> std::pair<bool, xdraw::color>
				{
					const auto hovered = !blocking && input.in_rect( r );
					const auto hover_t = xui::anim::lerp( anim_id, hovered ? 1.0f : 0.0f, 16.0f );
					if ( on || hover_t > 0.01f )
					{
						auto bg = on ? tokens::col_accent.alpha( 60 ) : tokens::col_text.alpha( static_cast< std::uint8_t >( 16.0f * hover_t ) );
						bg.a = static_cast< std::uint8_t >( bg.a * fade_alpha );
						dl.rect_filled( r.x, r.y, r.w, r.h, bg, xdraw::corner_radius{ 5.0f } );
					}
					auto col = ( on || hovered ) ? tokens::col_text : tokens::col_text_dim;
					col.a = static_cast< std::uint8_t >( col.a * fade_alpha );
					return { hovered && input.mouse_clicked, col };
				};

				auto x = inner_x;

				// ajustes: tres linhas com um pino cada
				{
					const auto r = xui::rect{ x, rows_y, k_bar_h, k_bar_h };
					const auto [clicked, col] = icon_button( r, false, xui::fnv1a( "skin_bar_customize" ) );
					for ( auto i = 0; i < 3; ++i )
					{
						const auto ly = r.y + 7.0f + i * 5.0f;
						dl.line( r.x + 6.0f, ly, r.x + 18.0f, ly, col, 1.2f );
						const auto knob_x = r.x + 9.0f + ( ( i == 1 ) ? 6.0f : ( i == 2 ) ? 3.0f : 0.0f );
						dl.rect_filled( knob_x - 1.5f, ly - 1.5f, 3.0f, 3.0f, col, xdraw::corner_radius{ 1.5f } );
					}
					if ( clicked ) open_inventory_popup( true, -1, r );
					x = r.right( ) + 4.0f;
				}

				// modelo: alterna a grade entre skins e custom model (.vmdl solto)
				if ( browsing->category == features::changer::econ_item_system::item_category::gun
					|| browsing->category == features::changer::econ_item_system::item_category::knife )
				{
					const auto r = xui::rect{ x, rows_y, k_bar_h, k_bar_h };
					const auto mode = skins_ui.weapon_model_mode;
					const auto [clicked, col] = icon_button( r, mode, xui::fnv1a( "skin_bar_model" ) );
					// moldura de tela cheia (os 4 cantos)
					const auto l = r.x + 6.0f, t = r.y + 6.0f, rr = r.right( ) - 6.0f, b = r.bottom( ) - 6.0f;
					constexpr auto k_arm{ 4.0f };
					dl.line( l, t, l + k_arm, t, col, 1.3f ); dl.line( l, t, l, t + k_arm, col, 1.3f );
					dl.line( rr, t, rr - k_arm, t, col, 1.3f ); dl.line( rr, t, rr, t + k_arm, col, 1.3f );
					dl.line( l, b, l + k_arm, b, col, 1.3f ); dl.line( l, b, l, b - k_arm, col, 1.3f );
					dl.line( rr, b, rr - k_arm, b, col, 1.3f ); dl.line( rr, b, rr, b - k_arm, col, 1.3f );

					// custom ativo nesta arma: ponto de accent no icone
					if ( !features::changer::weapon_models::desired_for( skins_ui.browsing_def ).empty( ) )
						dl.circle_filled( r.right( ) - 3.0f, r.y + 3.0f, 2.5f, tokens::col_accent.alpha( static_cast< std::uint8_t >( 230.0f * fade_alpha ) ) );

					if ( clicked )
					{
						skins_ui.weapon_model_mode = !mode;
						model_inspection = {};
						skins_ui.search_buf.clear( );
					}
					x = r.right( ) + 4.0f;
				}
				else
				{
					skins_ui.weapon_model_mode = false;
				}

				// add item: o check em accent e o commit
				const bool model_mode = skins_ui.weapon_model_mode;
				const auto add_def = model_mode ? (inspecting_weapon_model() ? model_inspection.def : std::int16_t{}) : skins_ui.browsing_def;
				const auto add_skin = cosmetic_draft.matches(add_def,active_loadout_team())
					? cosmetic_draft.value : skin_view(add_def);
				{
					const auto r = xui::rect{ x, rows_y, k_bar_h, k_bar_h };
					auto [clicked, col] = icon_button( r, false, xui::fnv1a( "skin_bar_add" ) );
					col = xui::lerp( tokens::col_accent, tokens::col_text, input.in_rect( r ) ? 0.35f : 0.0f );
					col.a = static_cast< std::uint8_t >( 255.0f * fade_alpha );
					const auto cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f;
					dl.line( cx - 5.0f, cy, cx - 1.5f, cy + 3.5f, col, 1.6f );
					dl.line( cx - 1.5f, cy + 3.5f, cx + 5.5f, cy - 4.0f, col, 1.6f );
					if ( clicked )
					{
						if (model_mode) apply_inspected_weapon_model();
						else features::changer::equipment::request_skin(add_def,add_skin,active_loadout_team());
					}
					x = r.right( ) + 4.0f;
				}
				draw_add_both( { x, rows_y, 32.0f, k_bar_h }, add_def, add_skin, model_mode );
				x += 32.0f + 10.0f;

				// nome do item (modelo), como "Luvas de Especialista" do neverlose
				{
					auto col = xui::lerp( tokens::col_text_dim, tokens::col_text, 0.7f );
					col.a = static_cast< std::uint8_t >( col.a * fade_alpha );
					const auto name = xui::truncate( browsing->localized_name, inner_x + inner_w - x );
					const auto [nw, nh] = xdraw::measure_text( name );
					dl.text( x, std::floor( rows_y + ( k_bar_h - nh ) * 0.5f ), name, col );
				}

				rows_y += k_bar_h + 8.0f;
				dl.rect_filled( inner_x, rows_y, inner_w, 1.0f, tokens::col_text.alpha( static_cast< std::uint8_t >( 16.0f * fade_alpha ) ) );
				rows_y += 9.0f;

				// ordenacao (clique alterna Rarity / Name) + busca
				constexpr auto k_sort_w{ 92.0f };
				{
					const auto r = xui::rect{ inner_x, rows_y, k_sort_w, k_bar_h };
					const auto hovered = !blocking && input.in_rect( r );
					auto bg = hovered ? s.combo_hovered : s.combo_bg;
					bg.a = static_cast< std::uint8_t >( bg.a * fade_alpha );
					dl.rect_filled( r.x, r.y, r.w, r.h, bg, xdraw::corner_radius{ s.combo_rounding } );
					auto col = hovered ? tokens::col_text : xui::lerp( tokens::col_text_dim, tokens::col_text, 0.6f );
					col.a = static_cast< std::uint8_t >( col.a * fade_alpha );
					const auto* label = skins_ui.sort_by_name ? "Name" : "Rarity";
					const auto [lw, lh] = xdraw::measure_text( label );
					dl.text( r.x + 8.0f, std::floor( r.y + ( r.h - lh ) * 0.5f ), label, col );
					const auto ax = r.right( ) - 12.0f, ay = r.y + r.h * 0.5f;
					dl.line( ax - 3.5f, ay - 1.5f, ax, ay + 2.0f, col, 1.2f );
					dl.line( ax, ay + 2.0f, ax + 3.5f, ay - 1.5f, col, 1.2f );
					if ( hovered && input.mouse_clicked ) skins_ui.sort_by_name = !skins_ui.sort_by_name;
				}

				xui::layout::set_cursor( inner_x + k_sort_w + 6.0f - win_bounds.x, rows_y - win_bounds.y );
				xui::text_input( "##skin_search", skins_ui.search_buf, 64, skins_ui.weapon_model_mode ? "Search models..." : "Search", inner_w - k_sort_w - 6.0f );
			}

			// ── grade de skins ───────────────────────────────────────────────
			const auto grid_y = rows_y + k_bar_h + 8.0f;
			const auto grid_h = ( inner_y + inner_h ) - grid_y;

			if ( grid_h < 30.0f )
			{
				xui::layout::item( inner_w, inner_h );
				xui::end_child( );
				submit_preview( );
				return;
			}

			// C4 nao tem paint kit: no lugar da grade vai o codigo da tela
			if ( skins_ui.browsing_def == 49 )
			{
				draw_bomb_code_panel( xui::rect{ inner_x, grid_y, inner_w, grid_h }, fade_alpha );
				xui::layout::item( inner_w, inner_h );
				xui::end_child( );
				submit_preview( );
				return;
			}

			auto needle = skins_ui.search_buf;
			for ( auto& ch : needle )
			{
				ch = static_cast< char >( std::tolower( static_cast< unsigned char >( ch ) ) );
			}

			// Luva/faca: toda a categoria. Arma: so os kits dela.
			const auto whole_category = ( browsing->category == features::changer::econ_item_system::item_category::glove
				|| browsing->category == features::changer::econ_item_system::item_category::knife );

			// ── lista da grade ───────────────────────────────────────────────
			// Montada e ORDENADA so quando a chave muda (item + busca). Rodava a
			// cada frame antes: com faca sao mais de mil combinacoes, e ordenar
			// tudo isso por frame nao se paga.
			struct grid_entry
			{
				std::int16_t def_index{};
				int paint_kit{};
				const features::changer::econ_item_system::paint_kit* pk{};
				const features::changer::econ_item_system::item_def* def{};
				int rarity{};
			};

			static std::vector<grid_entry> entries{};
			static std::int16_t cached_def{ -1 };
			static std::string cached_needle{ "" };
			static auto cached_category{ false };
			static std::int16_t cached_filter{ -1 };
			static int cached_sort{ -1 };

			// Busca ignora o filtro de modelo: digitar "karambit" com a aba
			// Bayonet aberta tem que achar a karambit.
			const auto model_filter = ( whole_category && needle.empty( ) ) ? skins_ui.model_filter : std::int16_t{ 0 };

			static std::size_t cached_econ_size{};

			const auto key_changed = ( cached_def != skins_ui.browsing_def )
				|| ( cached_econ_size != econ.skins( ).size( ) )
				|| ( cached_needle != needle )
				|| ( cached_category != whole_category )
				|| ( cached_filter != model_filter )
				|| ( cached_sort != static_cast< int >( skins_ui.sort_by_name ) );

			if ( key_changed )
			{
				cached_def = skins_ui.browsing_def;
				cached_needle = needle;
				cached_category = whole_category;
				cached_filter = model_filter;
				cached_sort = static_cast< int >( skins_ui.sort_by_name );
				cached_econ_size = econ.skins( ).size( );

				entries.clear( );
				entries.reserve( 256 );

				for ( const auto& combo : econ.skins( ) )
				{
					const auto* def = econ.find_def( combo.def_index );

					if ( whole_category )
					{
						if ( !def || def->category != browsing->category )
						{
							continue;
						}

						if ( model_filter != 0 && combo.def_index != model_filter )
						{
							continue;
						}
					}
					else if ( combo.def_index != skins_ui.browsing_def )
					{
						continue;
					}

					const auto* pk = econ.find_paint_kit( combo.paint_kit_id );
					if ( !pk || !def )
					{
						continue;
					}

					if ( !needle.empty( ) )
					{
						// Busca casa contra o nome da SKIN e o do MODELO: procurar
						// "karambit" tem que trazer o modelo inteiro, nao so as
						// skins que por acaso tenham a palavra no nome.
						auto hay = pk->localized_name + " " + def->localized_name;
						for ( auto& ch : hay )
						{
							ch = static_cast< char >( std::tolower( static_cast< unsigned char >( ch ) ) );
						}

						if ( hay.find( needle ) == std::string::npos )
						{
							continue;
						}
					}

					entries.push_back( { combo.def_index, combo.paint_kit_id, pk, def } );
				}

				// Agrupa por MODELO e ordena a skin dentro dele. Sem isso a faca
				// vinha na ordem crua do econ, com modelos intercalados.
				// Rarity (padrao do neverlose): raridade maior primeiro, depois o
				// mesmo agrupamento por modelo/nome.
				for ( auto& e : entries )
					e.rarity = econ.combined_rarity( e.def_index, e.paint_kit );

				const auto by_rarity = !skins_ui.sort_by_name;
				std::sort( entries.begin( ), entries.end( ),
					[ by_rarity ]( const grid_entry& a, const grid_entry& b )
					{
						if ( by_rarity && a.rarity != b.rarity )
						{
							return a.rarity > b.rarity;
						}

						if ( a.def_index != b.def_index )
						{
							return a.def->localized_name < b.def->localized_name;
						}

						return a.pk->localized_name < b.pk->localized_name;
					} );

				// A lista encolheu mas o scroll continuava la embaixo: dava a
				// impressao de que a busca nao achou nada, quando na verdade voce
				// estava olhando o fim de uma lista de 3 itens.
				auto& scroll = xui::ctx( ).child_scroll_cache[ xui::make_id( "##skin_modal_grid" ) ];
				scroll.scroll = 0.0f;
				scroll.scroll_target = 0.0f;
			}

			// Snapshot ANTES do loop: clicar num tile de outro modelo (luva/faca)
			// apaga entradas do skin_map, e uma referencia pra entrada apagada fica
			// pendurada. Guardar so o valor evita o problema inteiro.
			const auto current_kit = skin.paint_kit_id;
			const auto current_def = skins_ui.browsing_def;

			// ── abas de modelo (faca/luva) ───────────────────────────────────
			// Coluna a esquerda da grade com um modelo por linha + "All". So
			// entram modelos que tem skin no econ (a faca padrao nao aparece).
			constexpr auto k_model_list_w{ 138.0f };
			const auto grid_x = whole_category ? inner_x + k_model_list_w + 8.0f : inner_x;
			const auto grid_w = whole_category ? inner_w - k_model_list_w - 8.0f : inner_w;

			if ( whole_category )
			{
				// def_index, NAO ponteiro: o vetor de item_defs do econ e realocado
				// depois (carga em etapas) e ponteiro guardado vira lixo — era o
				// "BpAon"/"@)Cacador" na lista, e podia crashar.
				static std::vector<std::int16_t> models{};
				static auto models_category{ features::changer::econ_item_system::item_category::other };
				static std::size_t models_source{};

				if ( models_category != browsing->category || models_source != econ.skins( ).size( ) )
				{
					models_category = browsing->category;
					models_source = econ.skins( ).size( );
					models.clear( );

					for ( const auto& combo : econ.skins( ) )
					{
						const auto* def = econ.find_def( combo.def_index );
						if ( def && def->category == browsing->category
							&& std::find( models.begin( ), models.end( ), combo.def_index ) == models.end( ) )
						{
							models.push_back( combo.def_index );
						}
					}

					std::sort( models.begin( ), models.end( ), [ & ]( std::int16_t a, std::int16_t b )
						{
							const auto* da = econ.find_def( a );
							const auto* db = econ.find_def( b );
							return ( da ? da->localized_name : std::string{} ) < ( db ? db->localized_name : std::string{} );
						} );
				}

				xui::layout::set_cursor( inner_x - win_bounds.x, grid_y - win_bounds.y );

				if ( xui::begin_column( "##skin_model_tabs", k_model_list_w, grid_h ) )
				{
					const auto list_win = xui::layout::current_window( );
					constexpr auto k_tab_h{ 26.0f };
					constexpr auto k_tab_gap{ 2.0f };

					const auto count = static_cast< int >( models.size( ) ) + 1;
					xui::layout::item( k_model_list_w, count * k_tab_h + ( count - 1 ) * k_tab_gap );

					const auto base_y = list_win->bounds.y - list_win->scroll_y;

					for ( auto i = 0; i < count; ++i )
					{
						const auto id = i == 0 ? std::int16_t{ 0 } : models[ i - 1 ];
						const auto* def = id != 0 ? econ.find_def( id ) : nullptr;
						if ( id != 0 && !def )
						{
							continue;
						}

						const auto r = xui::rect{ list_win->bounds.x, std::floor( base_y + i * ( k_tab_h + k_tab_gap ) ), k_model_list_w, k_tab_h };
						if ( r.bottom( ) < list_win->bounds.y || r.y > list_win->bounds.bottom( ) )
						{
							continue;
						}

						const auto selected = model_filter == id;
						const auto hovered = !xui::ctx( ).overlay_blocking( ) && input.in_rect( r ) && input.in_rect( list_win->bounds );
						const auto hover_t = xui::anim::lerp( xui::fnv1a( "skin_model_tab" ) ^ static_cast< std::uintptr_t >( static_cast< std::uint16_t >( id ) ), hovered ? 1.0f : 0.0f, 16.0f );

						auto bg = selected ? xui::lighten( tokens::col_card, 2.4f ) : xui::lerp( tokens::col_card, xui::lighten( tokens::col_card, 1.7f ), hover_t );
						bg.a = static_cast< std::uint8_t >( bg.a * fade_alpha );
						dl.rect_filled( r.x, r.y, r.w, r.h, bg, xdraw::corner_radius{ tokens::btn_rounding } );

						if ( selected )
						{
							auto bar = tokens::col_accent;
							bar.a = static_cast< std::uint8_t >( 230.0f * fade_alpha );
							dl.rect_filled( r.x, r.y + 5.0f, 2.0f, r.h - 10.0f, bar, xdraw::corner_radius{ 1.0f } );
						}

						// ponto = modelo que esta equipado/sendo editado agora
						const auto is_current = def && def->def_index == current_def;
						const auto text_w = r.w - 18.0f - ( is_current ? 10.0f : 0.0f );
						// ⚠️ truncate devolve string_view: o texto tem que viver ate o
						// dl.text. Com um temporario (def ? nome : "All") a view
						// apontava pra memoria liberada — era o "BpA M9" na lista.
						const std::string_view full_name = def ? std::string_view{ def->localized_name } : std::string_view{ "All" };
						const auto name = xui::truncate( full_name, text_w );
						const auto [tw, th] = xdraw::measure_text( name );

						auto tc = selected ? tokens::col_text : xui::lerp( tokens::col_text_dim, tokens::col_text, hover_t * 0.6f );
						tc.a = static_cast< std::uint8_t >( tc.a * fade_alpha );
						dl.text( r.x + 10.0f, std::floor( r.y + ( r.h - th ) * 0.5f ), name, tc );

						if ( is_current )
						{
							auto dot = tokens::col_accent;
							dot.a = static_cast< std::uint8_t >( 200.0f * fade_alpha );
							dl.circle_filled( r.right( ) - 10.0f, r.y + r.h * 0.5f, 2.5f, dot );
						}

						if ( hovered && input.mouse_clicked )
						{
							skins_ui.model_filter = id;
							skins_ui.search_buf.clear( );
						}
					}

					xui::end_column( );
				}
			}

			xui::layout::set_cursor( grid_x - win_bounds.x, grid_y - win_bounds.y );

			// modo "model": a coluna de modelos de faca da esquerda continua,
			// e escolhe o TIPO de faca que recebe o custom
			if ( skins_ui.weapon_model_mode )
			{
				const auto model_target = ( whole_category && skins_ui.model_filter != 0 ) ? skins_ui.model_filter : skins_ui.browsing_def;
				draw_weapon_model_grid( grid_x, grid_y, grid_w, grid_h, win_bounds.x, win_bounds.y, model_target, fade_alpha );
			}
			else if ( xui::begin_column( "##skin_modal_grid", grid_w, grid_h ) )
			{
				const auto grid_win = xui::layout::current_window( );

				const auto columns = std::max( 1, static_cast< int >( ( grid_w + k_card_gap ) / ( k_card_w_ref + k_card_gap ) ) );
				const auto total_gap = ( columns - 1 ) * k_card_gap;
				const auto card_w = std::floor( ( grid_w - total_gap ) / static_cast< float >( columns ) );
				const auto card_h = std::floor( card_w * ( k_card_h_ref / k_card_w_ref ) );

				const auto rows = ( static_cast< int >( entries.size( ) ) + columns - 1 ) / columns;
				const auto total_h = rows * card_h + ( rows > 0 ? ( rows - 1 ) * k_card_gap : 0.0f );

				xui::layout::item( grid_w, total_h );

				const auto base_x = grid_win->bounds.x;
				const auto base_y = grid_win->bounds.y - grid_win->scroll_y;

				if ( entries.empty( ) )
				{
					auto col = tokens::col_text_dim;
					col.a = static_cast< std::uint8_t >( col.a * fade_alpha );
					dl.text( base_x + 4.0f, base_y + 4.0f, "No skins found", col );
				}

				for ( auto i = 0; i < static_cast< int >( entries.size( ) ); ++i )
				{
					const auto column = i % columns;
					const auto row = i / columns;

					const auto cx = std::floor( base_x + column * ( card_w + k_card_gap ) );
					const auto cy = std::floor( base_y + row * ( card_h + k_card_gap ) );

					if ( cy + card_h < grid_win->bounds.y || cy > grid_win->bounds.bottom( ) )
					{
						continue;
					}

					const auto& e = entries[ i ];
					const auto* def = econ.find_def( e.def_index );

					const auto equipped = ( e.def_index == current_def && e.paint_kit == current_kit );

					// clique = equipa a skin; botao direito = equipa e ja abre a
					// popup de customizacao
					const auto tile = xui::rect{ cx, cy, card_w, card_h };
					// pk resolvido de novo: o ponteiro do cache pode ter ficado velho
					// se o econ realocou (mesmo problema da lista de modelos)
					const auto* pk = econ.find_paint_kit( e.paint_kit );
					if ( !def || !pk )
					{
						continue;
					}

					const auto clicked = draw_skin_grid_tile( tile, def, pk, equipped, fade_alpha );
					const auto customize = !clicked && input.rmb_clicked && !xui::ctx( ).overlay_blocking( )
						&& input.in_rect( tile ) && input.in_rect( grid_win->bounds );

					if ( !clicked && !customize )
					{
						continue;
					}

					// Trocar de modelo (luva/faca) move a selecao junto: o item que
					// o preview mostra e o que o browser esta editando.
					if ( e.def_index != skins_ui.browsing_def )
					{
						if ( whole_category )
						{
							// so um item da categoria equipado por vez
							for ( auto it = skin_map( ).begin( ); it != skin_map( ).end( ); )
							{
								const auto* other = econ.find_def( it->first );
								it = ( other && other->category == browsing->category ) ? skin_map( ).erase( it ) : std::next( it );
							}
						}

						skins_ui.browsing_def = e.def_index;
					}

					auto& target = skin_edit( e.def_index );
					target.paint_kit_id = e.paint_kit;

					if ( target.wear <= 0.0f )
					{
						target.wear = 0.01f;
					}

					if ( customize )
					{
						loadout_ui.selected_def=e.def_index;
                        open_inventory_popup(true, -1, tile);
					}

					break;
				}

				xui::end_column( );
			}

			xui::layout::item( inner_w, inner_h );
			xui::end_child( );

			submit_preview( );
		}

		// ─── tela de agentes ─────────────────────────────────────────────────
		// Mesmo formato do modal de skin: titulo, personagem em 3d e a grade
		// embaixo. Antes a escolha de agente vivia numa sub-aba separada; aqui ela
		// sai do mesmo lugar onde o agente aparece, que e o slot da pagina inicial.
		static inline void draw_agent_modal( float content_x, float body_y, float content_w, float body_h, float wx, float wy, float fade_alpha )
		{
			auto& econ = features::changer::g_econ_item_system;
			auto& dl = xui::draw::current( );
			const auto& s = xui::ctx( ).style;
			const auto& input = xui::ctx( ).input;
			const auto blocking = xui::ctx( ).overlay_blocking( );

			auto& equipped = editor_agent;

			xui::layout::set_cursor( content_x - wx, body_y - wy );

			xui::push_style_color( xui::style_col::child_bg, xdraw::color{ 0, 0, 0, 0 } );
			const auto opened = xui::begin_child( "##agent_modal", content_w, body_h, false );
			xui::pop_style_color( );
			if ( !opened )
			{
				return;
			}

			const auto win = xui::layout::current_window( );
			const auto inner_x = win->bounds.x + s.window_pad_x;
			const auto inner_y = win->bounds.y + s.window_pad_y;
			const auto inner_w = win->bounds.w - s.window_pad_x * 2.0f;
			const auto inner_h = win->bounds.h - s.window_pad_y * 2.0f;

			constexpr auto k_title_h{ 30.0f };
			constexpr auto k_bar_h{ 24.0f };

			// lista do time atual (team 0 = serve pros dois)
			std::vector<const features::changer::econ_item_system::item_def*> agents;
			agents.reserve( econ.agents( ).size( ) );

			auto needle = skins_ui.search_buf;
			for ( auto& ch : needle )
			{
				ch = static_cast< char >( std::tolower( static_cast< unsigned char >( ch ) ) );
			}

			for ( const auto* a : econ.agents( ) )
			{
				const auto team = a->team( );
				if ( team != 0 && team != loadout_ui.team )
				{
					continue;
				}

				if ( !needle.empty( ) )
				{
					auto hay = a->localized_name;
					for ( auto& ch : hay )
					{
						ch = static_cast< char >( std::tolower( static_cast< unsigned char >( ch ) ) );
					}

					if ( hay.find( needle ) == std::string::npos )
					{
						continue;
					}
				}

				agents.push_back( a );
			}

			// Rarity (padrao do neverlose): raridade maior primeiro; Name: alfabetica
			std::stable_sort( agents.begin( ), agents.end( ), [ by_name = skins_ui.sort_by_name ]( const auto* a, const auto* b )
				{
					if ( !by_name && a->rarity != b->rarity ) return a->rarity > b->rarity;
					return a->localized_name < b->localized_name;
				} );

			if (!equipped && !agents.empty()) equipped = agents.front()->def_index;
			loadout_ui.selected_def = equipped;

			// ── titulo + sublinhado da raridade + X ──────────────────────────
			{
				const auto* def = econ.find_def( loadout_ui.selected_def );
				const std::string title = def ? def->localized_name : std::string{ "Agent" };

				const auto trunc = xui::truncate( title, inner_w - 80.0f );
				const auto [tw, th] = xdraw::measure_text( trunc );

				auto col = tokens::col_text;
				col.a = static_cast< std::uint8_t >( col.a * fade_alpha );

				dl.text( std::floor( inner_x + ( inner_w - tw ) * 0.5f ), inner_y + ( k_title_h - th ) * 0.5f - 2.0f, trunc, col );

				auto rule = def ? k_rarity_colors[ std::clamp( static_cast< int >( def->rarity ), 0, 7 ) ] : tokens::col_accent;
				rule.a = static_cast< std::uint8_t >( 230.0f * fade_alpha );
				const auto rule_w = std::max( tw, std::min( 300.0f, inner_w * 0.4f ) );
				dl.rect_filled( std::floor( inner_x + ( inner_w - rule_w ) * 0.5f ), inner_y + k_title_h - 6.0f, rule_w, 2.0f, rule, xdraw::corner_radius{ 1.0f } );

				const auto close = xui::rect{ inner_x + inner_w - 22.0f, inner_y + 2.0f, 20.0f, 20.0f };
				const auto hovered = !blocking && input.in_rect( close );

				if ( hovered && input.mouse_clicked )
				{
					skins_ui.search_buf.clear( );
					request_page( skins_page::grid );
				}

				auto xcol = hovered ? tokens::col_text : tokens::col_text_dim;
				xcol.a = static_cast< std::uint8_t >( xcol.a * fade_alpha );

				const auto cx = close.x + close.w * 0.5f;
				const auto cy = close.y + close.h * 0.5f;
				dl.line( cx - 5.0f, cy - 5.0f, cx + 5.0f, cy + 5.0f, xcol, 1.4f );
				dl.line( cx + 5.0f, cy - 5.0f, cx - 5.0f, cy + 5.0f, xcol, 1.4f );
			}

			// ── esquerda: personagem em 3d + barra de icones ─────────────────
			// Neverlose: o agente fica em pe numa coluna alta a esquerda e a grade
			// ocupa a direita. A textura do Panorama tem o tamanho do slot: coluna
			// alta = agente grande e nitido.
			const auto body_top = inner_y + k_title_h + 8.0f;
			const auto body_bottom = inner_y + inner_h;
			const auto left_w = std::clamp( std::floor( inner_w * 0.38f ), 180.0f, 320.0f );
			const auto preview_rect = xui::rect{ inner_x, body_top, left_w, body_bottom - body_top - k_bar_h - 8.0f };

			draw_preview_panel( preview_rect, fade_alpha );

			{
				const auto bar_y = body_bottom - k_bar_h;
				auto x = inner_x;

				const auto icon_button = [ & ]( std::uintptr_t anim_id ) -> std::pair<bool, xdraw::color>
				{
					const auto r = xui::rect{ x, bar_y, k_bar_h, k_bar_h };
					const auto hovered = !blocking && input.in_rect( r );
					const auto hover_t = xui::anim::lerp( anim_id, hovered ? 1.0f : 0.0f, 16.0f );
					if ( hover_t > 0.01f )
						dl.rect_filled( r.x, r.y, r.w, r.h, tokens::col_text.alpha( static_cast< std::uint8_t >( 16.0f * hover_t * fade_alpha ) ), xdraw::corner_radius{ 5.0f } );
					auto col = hovered ? tokens::col_text : tokens::col_text_dim;
					col.a = static_cast< std::uint8_t >( col.a * fade_alpha );
					return { hovered && input.mouse_clicked, col };
				};

				// modelo custom do jogador LOCAL (camadas). Inimigo/aliado ficaram
				// so em Visuals > players.
				{
					const auto [clicked, col] = icon_button( xui::fnv1a( "agent_bar_custom" ) );
					const auto cx = x + k_bar_h * 0.5f, cy = bar_y + k_bar_h * 0.5f;
					for ( auto i = 0; i < 3; ++i )
					{
						const auto ly = cy - 4.0f + i * 4.0f;
						const std::array<float, 8> pts{ cx - 6.0f, ly, cx, ly - 3.0f, cx + 6.0f, ly, cx, ly + 3.0f };
						dl.polyline( pts, col, true, 1.1f );
					}
					if ( clicked )
					{
						skins_ui.search_buf.clear( );
						request_page( skins_page::browser, 0 );
						skins_ui.browsing_agent_team = -1;
					}
					x += k_bar_h + 4.0f;
				}

				// add item: o check em accent e o commit
				{
					auto [clicked, col] = icon_button( xui::fnv1a( "agent_bar_add" ) );
					col = xui::lerp( tokens::col_accent, tokens::col_text, input.in_rect( { x, bar_y, k_bar_h, k_bar_h } ) ? 0.35f : 0.0f );
					col.a = static_cast< std::uint8_t >( 255.0f * fade_alpha );
					const auto cx = x + k_bar_h * 0.5f, cy = bar_y + k_bar_h * 0.5f;
					dl.line( cx - 5.0f, cy, cx - 1.5f, cy + 3.5f, col, 1.6f );
					dl.line( cx - 1.5f, cy + 3.5f, cx + 5.5f, cy - 4.0f, col, 1.6f );
					if ( clicked && equipped )
						features::changer::equipment::request_skin(equipped, {}, active_loadout_team());
				}
			}

			// ── direita: ordenacao + busca + grade ───────────────────────────
			const auto right_x = inner_x + left_w + 12.0f;
			const auto right_w = inner_x + inner_w - right_x;
			{
				constexpr auto k_sort_w{ 92.0f };
				const auto r = xui::rect{ right_x, body_top, k_sort_w, k_bar_h };
				const auto hovered = !blocking && input.in_rect( r );
				auto bg = hovered ? s.combo_hovered : s.combo_bg;
				bg.a = static_cast< std::uint8_t >( bg.a * fade_alpha );
				dl.rect_filled( r.x, r.y, r.w, r.h, bg, xdraw::corner_radius{ s.combo_rounding } );
				auto col = hovered ? tokens::col_text : xui::lerp( tokens::col_text_dim, tokens::col_text, 0.6f );
				col.a = static_cast< std::uint8_t >( col.a * fade_alpha );
				const auto* label = skins_ui.sort_by_name ? "Name" : "Rarity";
				const auto [lw, lh] = xdraw::measure_text( label );
				dl.text( r.x + 8.0f, std::floor( r.y + ( r.h - lh ) * 0.5f ), label, col );
				const auto ax = r.right( ) - 12.0f, ay = r.y + r.h * 0.5f;
				dl.line( ax - 3.5f, ay - 1.5f, ax, ay + 2.0f, col, 1.2f );
				dl.line( ax, ay + 2.0f, ax + 3.5f, ay - 1.5f, col, 1.2f );
				if ( hovered && input.mouse_clicked ) skins_ui.sort_by_name = !skins_ui.sort_by_name;

				xui::layout::set_cursor( right_x + k_sort_w + 6.0f - win->bounds.x, body_top - win->bounds.y );
				xui::text_input( "##agent_search", skins_ui.search_buf, 64, "Search", right_w - k_sort_w - 6.0f );
			}

			const auto grid_y = body_top + k_bar_h + 8.0f;
			const auto grid_h = body_bottom - grid_y;

			if ( grid_h < 30.0f || right_w < 60.0f )
			{
				xui::layout::item( inner_w, inner_h );
				xui::end_child( );
				submit_preview( );
				return;
			}

			xui::layout::set_cursor( right_x - win->bounds.x, grid_y - win->bounds.y );

			if ( xui::begin_column( "##agent_grid", right_w, grid_h ) )
			{
				const auto grid_win = xui::layout::current_window( );

				const auto columns = std::max( 1, static_cast< int >( ( right_w + k_card_gap ) / ( k_card_w_ref + k_card_gap ) ) );
				const auto total_gap = ( columns - 1 ) * k_card_gap;
				const auto card_w = std::floor( ( right_w - total_gap ) / static_cast< float >( columns ) );
				// caixa ~quadrada + linha do nome (o retrato do agente e busto)
				const auto card_h = std::floor( card_w * 0.82f + 20.0f );

				const auto rows = ( static_cast< int >( agents.size( ) ) + columns - 1 ) / columns;
				const auto total_h = rows * card_h + ( rows > 0 ? ( rows - 1 ) * k_card_gap : 0.0f );

				xui::layout::item( right_w, total_h );

				const auto base_x = grid_win->bounds.x;
				const auto base_y = grid_win->bounds.y - grid_win->scroll_y;

				if ( agents.empty( ) )
				{
					auto col = tokens::col_text_dim;
					col.a = static_cast< std::uint8_t >( col.a * fade_alpha );
					dl.text( base_x + 4.0f, base_y + 4.0f, "No agents found", col );
				}

				for ( auto i = 0; i < static_cast< int >( agents.size( ) ); ++i )
				{
					const auto cx = std::floor( base_x + ( i % columns ) * ( card_w + k_card_gap ) );
					const auto cy = std::floor( base_y + ( i / columns ) * ( card_h + k_card_gap ) );

					if ( cy + card_h < grid_win->bounds.y || cy > grid_win->bounds.bottom( ) )
					{
						continue;
					}

					const auto* def = agents[ i ];
					draw_agent_tile( xui::rect{ cx, cy, card_w, card_h }, def, def->def_index == equipped, fade_alpha );
					loadout_ui.selected_def = equipped;
				}

				xui::end_column( );
			}

			xui::layout::item( inner_w, inner_h );
			xui::end_child( );

			submit_preview( );
		}

		// ─── tile de cosmetico (sticker / chaveiro) ──────────────────────────
		static inline bool draw_cosmetic_tile(
			const xui::rect& card,
			const std::string& image_inventory,
			const std::string& label,
			int rarity,
			bool equipped,
			float fade_alpha )
		{
			auto& econ = features::changer::g_econ_item_system;
			auto& dl = xui::draw::current( );
			const auto& input = xui::ctx( ).input;

			// card meio cortado na borda da grade: so a parte visivel recebe hover/
			// clique, senao clicar no "Add item" do rodape pegava o card escondido
			// embaixo dele.
			const auto* grid = xui::layout::current_window( );
			const auto hovered = !xui::ctx( ).overlay_blocking( ) && input.in_rect( card )
				&& ( !grid || input.in_rect( grid->bounds ) );

			auto bg = tokens::col_card;
			bg = xui::lerp( bg, xui::lighten( bg, 1.4f ), hovered ? 0.5f : 0.0f );
			bg.a = static_cast< std::uint8_t >( bg.a * fade_alpha );
			dl.rect_filled( card.x, card.y, card.w, card.h, bg, xdraw::corner_radius{ tokens::btn_rounding } );

			if ( equipped )
			{
				auto border = tokens::col_accent;
				border.a = static_cast< std::uint8_t >( border.a * fade_alpha );
				dl.rect( card.x, card.y, card.w, card.h, border, xdraw::corner_radius{ tokens::btn_rounding }, 1.0f );
			}

			const auto image_h = std::floor( card.h * k_image_h_ratio );

			if ( const auto* img = econ.get_skin_image( image_inventory ) )
			{
				const auto target_h = image_h - 10.0f;
				const auto aspect = static_cast< float >( img->width ) / static_cast< float >( img->height );

				auto iw = target_h * aspect;
				auto ih = target_h;

				if ( iw > card.w - 10.0f )
				{
					iw = card.w - 10.0f;
					ih = iw / aspect;
				}

				dl.image(
					std::floor( card.x + ( card.w - iw ) * 0.5f ),
					std::floor( card.y + ( image_h - ih ) * 0.5f ),
					iw, ih, img->srv.Get( ),
					xdraw::color{ 255, 255, 255, static_cast< std::uint8_t >( 255.0f * fade_alpha ) } );
			}

			auto bar = k_rarity_colors[ std::clamp( rarity, 0, 7 ) ];
			bar.a = static_cast< std::uint8_t >( 200.0f * fade_alpha );
			dl.rect_filled( card.x + 6.0f, card.y + image_h - k_rarity_bar_h, card.w - 12.0f, k_rarity_bar_h, bar );

			auto text_col = hovered ? tokens::col_text : tokens::col_text_dim;
			text_col.a = static_cast< std::uint8_t >( text_col.a * fade_alpha );

			const auto trunc = xui::truncate( label, card.w - 10.0f );
			const auto [tw, th] = xdraw::measure_text( trunc );
			dl.text( card.x + ( card.w - tw ) * 0.5f, card.y + image_h + ( card.h - image_h - th ) * 0.5f, trunc, text_col );

			return hovered && input.mouse_clicked;
		}

		// ─── pagina de sticker / chaveiro ────────────────────────────────────
		// Pagina inteira em vez de painel apertado: a esquerda o preview 3d com os
		// ajustes do slot (desgaste/escala/rotacao/offset), a direita a grade
		// buscavel de kits com miniatura. Editar sticker sem enxergar o resultado
		// era o que estava ruim antes.

		// ─── popup "Stickers": abas + imagens do usuario + card do slot ─────────
		// Game stickers | My images (features::changer::sticker_images: arquivos
		// de %APPDATA%\amphs.club\stickers viram kits locais). Embaixo, o card do
		// adesivo que esta no slot: Wear / Scale / Rotation e Remove. Escolher um
		// adesivo NAO fecha mais o popup: o card aparece e o ajuste e ali.
		namespace sticker_ui {
			constexpr auto k_tabs_h{ 30.0f };
			constexpr auto k_card_h{ 98.0f };
			constexpr auto k_gap{ 8.0f };

			static inline void tabs( const xui::rect& r, int& tab )
			{
				auto& c = xui::ctx( );
				auto& dl = xui::draw::current( );
				static constexpr const char* k_names[ 2 ]{ "Game stickers", "My images" };

				dl.rect_filled( r.x, r.y, r.w, r.h, tokens::col_text.alpha( 15 ), xdraw::corner_radius{ 12.0f } );
				const auto w = std::floor( ( r.w - 8.0f ) * 0.5f );
				for ( auto i = 0; i < 2; ++i )
				{
					const xui::rect b{ r.x + 3.0f + static_cast< float >( i ) * ( w + 2.0f ), r.y + 3.0f, w, r.h - 6.0f };
					const auto hovered = !c.overlay_blocking( ) && c.input.in_rect( b );
					const auto on = tab == i;
					if ( on || hovered )
					{
						dl.rect_filled( b.x, b.y, b.w, b.h, tokens::col_text.alpha( on ? 43 : 16 ), xdraw::corner_radius{ 9.0f } );
					}
					xdraw::push_font( on ? island::font_bold( ) : island::font_regular( ) );
					const auto [ tw, th ] = xdraw::measure_text( k_names[ i ] );
					dl.text( std::floor( b.x + ( b.w - tw ) * 0.5f ), std::floor( b.y + ( b.h - th ) * 0.5f ), k_names[ i ],
						on ? tokens::col_text : tokens::col_text_dim );
					xdraw::pop_font( );
					if ( hovered && c.input.mouse_clicked ) tab = i;
				}
			}

			static inline void apply_to_slot( std::int16_t def, int slot, int kit )
			{
				finish_cosmetic_edit( );
				auto& sticker = skin_edit( def ).stickers[ static_cast< std::size_t >( slot ) ];
				sticker.kit = kit;
				sticker.enabled = true;
				if ( sticker.scale <= 0.0f ) sticker.scale = 1.0f;
				modal_place_slot = slot;
				modal_place_def = def;
				native_place_kind = 0;
				native_place_armed = false;
			}

			// Card do adesivo do slot, encostado no fundo de area. Devolve a altura
			// que ocupou (0 = slot vazio).
			static inline float slot_card( const xui::rect& area, std::int16_t def, int slot )
			{
				namespace lib = features::changer::sticker_images;
				const auto drafting = cosmetic_draft.matches( def, active_loadout_team( ) );
				auto value = drafting ? cosmetic_draft.value : skin_view( def );
				auto& sticker = value.stickers[ static_cast< std::size_t >( slot ) ];
				if ( !sticker.active( ) ) return 0.0f;

				auto& c = xui::ctx( );
				auto& dl = xui::draw::current( );
				const xui::rect card{ area.x, area.bottom( ) - k_card_h, area.w, k_card_h };
				dl.rect_filled( card.x, card.y, card.w, card.h, tokens::col_text.alpha( 14 ), xdraw::corner_radius{ 12.0f } );

				constexpr auto k_pad{ 12.0f };
				constexpr auto k_remove_w{ 78.0f };
				const auto* kit = lib::is_custom( sticker.kit ) ? lib::find_kit( sticker.kit )
					: features::changer::g_econ_item_system.find_sticker_kit( sticker.kit );
				const auto title = ( kit ? kit->localized_name : std::string{ "Sticker" } ) + "  ·  slot " + std::to_string( slot + 1 );
				xdraw::push_font( island::font_bold( ) );
				const auto shown = xui::truncate( title, card.w - k_pad * 2.0f - k_remove_w - 8.0f );
				const auto [ tw, th ] = xdraw::measure_text( shown );
				dl.text( card.x + k_pad, std::floor( card.y + 9.0f + ( 24.0f - th ) * 0.5f ), shown, tokens::col_text );
				xdraw::pop_font( );

				auto changed{ false }, placement{ false };
				if ( island::chip( xui::fnv1a( "sticker_card_remove" ), xui::rect{ card.right( ) - k_pad - k_remove_w, card.y + 9.0f, k_remove_w, 24.0f },
					"Remove", island::chip_kind::danger ) )
				{
					sticker = {};
					changed = true;
				}
				else
				{
					const auto bar_w = std::floor( ( card.w - k_pad * 2.0f - 12.0f ) / 3.0f );
					const auto bar = [ & ]( int index, const char* label, float& v, float lo, float hi, const char* fmt )
					{
						xui::window_state local{};
						local.bounds = xui::rect{ card.x + k_pad + static_cast< float >( index ) * ( bar_w + 6.0f ), card.y + 40.0f, bar_w, 30.0f };
						local.is_child = true;
						c.windows.push_back( std::move( local ) );
						xui::push_id( "sticker_card" );
						const auto moved = xui::slider_float( label, v, lo, hi, fmt );
						xui::pop_id( );
						c.windows.pop_back( );
						return moved;
					};
					changed |= bar( 0, "Wear", sticker.wear, 0.0f, 1.0f, "%.2f" );
					if ( bar( 1, "Scale", sticker.scale, 0.25f, 2.5f, "%.2f" ) ) changed = placement = true;
					if ( bar( 2, "Rotation", sticker.rotation, -180.0f, 180.0f, "%.0f" ) ) changed = placement = true;
				}

				// linha de baixo: estado da imagem do usuario, senao a dica
				auto note = std::string{ "Drag it on the weapon preview to move. Wheel rotates." };
				auto note_col = tokens::col_text_dim;
				if ( lib::is_custom( sticker.kit ) )
				{
					if ( !kit ) { note = "Image file not found in the stickers folder."; note_col = xdraw::color{ 244, 164, 178, 255 }; }
					else if ( const auto state = lib::status( sticker.kit ); !state.empty( ) && state != "Applied" ) note = state;
				}
				dl.text( card.x + k_pad, card.y + 74.0f, xui::truncate( note, card.w - k_pad * 2.0f ), note_col );

				if ( changed )
				{
					if ( drafting ) cosmetic_draft.value = value;
					else skin_edit( def ) = value;
					if ( !sticker.active( ) )
					{
						native_place_kind = 0;
						native_place_armed = false;
						modal_place_slot = -1;
					}
					else if ( placement && native_place_kind == 1 && native_place_slot == slot && native_place_def == def )
					{
						// Rotacao pelo card com a sessao de posicionamento viva: vai direto
						// pro painel (o jogo gira o adesivo ali mesmo, sem remontar). Derrubar
						// a sessao aqui custava DUAS remontagens por passo da barra (sai do
						// modo, entra de novo) e o arraste ficava morto no meio.
						features::preview::set_placement_seed( sticker.offset_x, sticker.offset_y, sticker.rotation );
					}
				}
				return k_card_h + k_gap;
			}

			// Aba "My images": busca + Open folder + grade (tile de importar primeiro).
			static inline void my_images( const xui::rect& area, std::int16_t def, int slot, std::string& query )
			{
				namespace lib = features::changer::sticker_images;
				auto& c = xui::ctx( );
				auto& dl = xui::draw::current( );
				const auto origin = xui::layout::current_window( )->bounds;
				lib::refresh( );

				constexpr auto k_folder_w{ 104.0f };
				xui::layout::set_cursor( area.x - origin.x, area.y - origin.y );
				if ( xui::text_input( "##sticker_image_search", query, 128, "Search my images...", area.w - k_folder_w - 6.0f ) )
				{
					c.child_scroll_cache.erase( xui::make_id( "##sticker_image_choices" ) );
				}
				if ( island::chip( xui::fnv1a( "sticker_image_folder" ), xui::rect{ area.right( ) - k_folder_w, area.y + 1.0f, k_folder_w, 26.0f }, "Open folder" ) )
				{
					lib::open_folder( );
				}

				auto needle = query;
				for ( auto& ch : needle ) ch = static_cast< char >( std::tolower( static_cast< unsigned char >( ch ) ) );
				auto images = lib::list( );
				if ( !needle.empty( ) )
				{
					std::erase_if( images, [ & ]( const lib::image_info& image )
						{
							auto name = image.name;
							for ( auto& ch : name ) ch = static_cast< char >( std::tolower( static_cast< unsigned char >( ch ) ) );
							return name.find( needle ) == std::string::npos;
						} );
				}

				xui::layout::set_cursor( area.x - origin.x, area.y - origin.y + 34.0f );
				if ( !xui::begin_column( "##sticker_image_choices", area.w, area.h - 34.0f ) ) return;

				const auto* grid = xui::layout::current_window( );
				const auto bounds = grid->bounds;
				const auto scroll = grid->scroll_y;
				const auto columns = std::max( 1, static_cast< int >( bounds.w / 108.0f ) );
				const auto gap{ 6.0f };
				const auto cw = ( bounds.w - gap * static_cast< float >( columns - 1 ) ) / static_cast< float >( columns );
				const auto ch{ 100.0f };
				const auto count = static_cast< int >( images.size( ) ) + 1; // +1 = tile de importar
				const auto rows = ( count + columns - 1 ) / columns;
				xui::layout::item( bounds.w, std::max( 26.0f, static_cast< float >( rows ) * ( ch + gap ) ) );

				const auto equipped = skin_view( def ).stickers[ static_cast< std::size_t >( slot ) ].kit;
				const auto accent = c.style.control_on;
				for ( auto i = 0; i < count; ++i )
				{
					const xui::rect card{ bounds.x + static_cast< float >( i % columns ) * ( cw + gap ),
						bounds.y - scroll + static_cast< float >( i / columns ) * ( ch + gap ), cw, ch };
					if ( card.bottom( ) < bounds.y || card.y > bounds.bottom( ) ) continue;
					const auto hovered = !c.overlay_blocking( ) && c.input.in_rect( card ) && c.input.in_rect( bounds );

					if ( i == 0 )
					{
						const auto busy = lib::import_busy( );
						dl.rect_filled( card.x, card.y, card.w, card.h, accent.alpha( hovered ? 70 : 40 ), xdraw::corner_radius{ 12.0f } );
						dl.rect( card.x + 0.5f, card.y + 0.5f, card.w - 1.0f, card.h - 1.0f, tokens::col_accent.alpha( 170 ), xdraw::corner_radius{ 12.0f }, 1.0f );
						const auto cx = std::floor( card.x + card.w * 0.5f ), cy = std::floor( card.y + card.h * 0.5f ) - 10.0f;
						if ( !busy )
						{
							dl.line( cx - 8.0f, cy, cx + 8.0f, cy, tokens::col_text, 2.0f );
							dl.line( cx, cy - 8.0f, cx, cy + 8.0f, tokens::col_text, 2.0f );
						}
						xdraw::push_font( island::font_bold( ) );
						const auto* label = busy ? "Choosing..." : "Import image";
						const auto [ lw, lh ] = xdraw::measure_text( label );
						dl.text( std::floor( card.x + ( card.w - lw ) * 0.5f ), std::floor( card.bottom( ) - lh - 14.0f ), label, tokens::col_text );
						xdraw::pop_font( );
						if ( hovered && c.input.mouse_clicked && !busy ) lib::import_dialog( );
						continue;
					}

					const auto& image = images[ static_cast< std::size_t >( i - 1 ) ];
					const auto on = equipped == image.id;
					dl.rect_filled( card.x, card.y, card.w, card.h,
						on ? accent.alpha( 66 ) : tokens::col_text.alpha( hovered ? 30 : 18 ), xdraw::corner_radius{ 12.0f } );
					if ( on )
					{
						dl.rect( card.x + 0.5f, card.y + 0.5f, card.w - 1.0f, card.h - 1.0f, tokens::col_accent, xdraw::corner_radius{ 12.0f }, 1.0f );
					}

					const xui::rect well{ card.x + 6.0f, card.y + 6.0f, card.w - 12.0f, card.h - 32.0f };
					dl.rect_filled( well.x, well.y, well.w, well.h, xdraw::color{ 0, 0, 0, 76 }, xdraw::corner_radius{ 8.0f } );
					if ( const auto* thumb = lib::thumbnail( image.id ); thumb && thumb->width > 0 && thumb->height > 0 )
					{
						const auto aspect = static_cast< float >( thumb->width ) / static_cast< float >( thumb->height );
						auto ih = well.h - 8.0f;
						auto iw = ih * aspect;
						if ( iw > well.w - 8.0f )
						{
							iw = well.w - 8.0f;
							ih = iw / aspect;
						}
						dl.image( std::floor( well.x + ( well.w - iw ) * 0.5f ), std::floor( well.y + ( well.h - ih ) * 0.5f ), iw, ih, thumb->srv.Get( ) );
					}

					const auto name = xui::truncate( image.name, card.w - 10.0f );
					const auto [ nw, nh ] = xdraw::measure_text( name );
					dl.text( std::floor( card.x + ( card.w - nw ) * 0.5f ), std::floor( card.bottom( ) - nh - 7.0f ), name,
						( on || hovered ) ? tokens::col_text : tokens::col_text_dim );

					if ( hovered && c.input.mouse_clicked )
					{
						apply_to_slot( def, slot, image.id );
						break;
					}
				}

				if ( images.empty( ) )
				{
					const auto* hint = needle.empty( ) ? "PNG, JPG, BMP or WebP. Transparent PNG keeps its shape." : "No image matches the search.";
					dl.text( bounds.x + cw + gap + 8.0f, bounds.y - scroll + 40.0f, xui::truncate( hint, bounds.w - cw - gap - 16.0f ), tokens::col_text_dim );
				}
				xui::end_column( );

				// resultado da ultima importacao/remocao: pilula no rodape da grade por
				// alguns segundos (library_status expira sozinho)
				if ( const auto state = lib::library_status( ); !state.empty( ) )
				{
					const auto shown = xui::truncate( state, area.w - 32.0f );
					const auto [ sw, sh ] = xdraw::measure_text( shown );
					const xui::rect pill{ std::floor( area.x + ( area.w - sw - 20.0f ) * 0.5f ), area.bottom( ) - sh - 14.0f, sw + 20.0f, sh + 8.0f };
					dl.rect_filled( pill.x, pill.y, pill.w, pill.h, xdraw::color{ 16, 16, 22, 235 }, xdraw::corner_radius{ pill.h * 0.5f } );
					dl.text( pill.x + 10.0f, pill.y + 4.0f, shown, tokens::col_text );
				}
			}
		} // namespace sticker_ui

        static inline void open_inventory_popup(bool customize, int slot, const xui::rect& anchor)
        {
            finish_cosmetic_edit();
            native_place_armed = native_place_dragging = false;
            native_place_kind = 0;
            modal_place_slot = -1;
            features::preview::set_placement_pick(0.f,0.f,false);
            const auto def = loadout_ui.selected_def;
            const auto team = active_loadout_team();
            const auto id = xui::fnv1a("inventory_edit_popup");
            auto valid = [def,team] {
                return editor_active && editor_team==team && active_loadout_team()==team
                    && loadout_ui.selected_def==def && skins_ui.current==skins_page::browser;
            };
            const bool charm = slot == static_cast<int>(settings::changer::k_sticker_slots);
            auto content = [def,slot,customize,charm,query=std::string{},sticker_tab=-1](const xui::rect& area) mutable -> bool {
                auto& econ=features::changer::g_econ_item_system;
                if(customize) {
                    if(const auto* item=econ.find_def(def))draw_skin_editor(area,item,1.f);
                    return false;
                }
                auto& c=xui::ctx();
                const auto origin=xui::layout::current_window()->bounds;
                // Adesivo: abas Game stickers | My images em cima e o card do slot
                // embaixo (sticker_ui). O chaveiro segue so com a busca e a grade.
                auto list=area;
                if(!charm) {
                    if(sticker_tab<0) sticker_tab=features::changer::sticker_images::is_custom(skin_view(def).stickers[slot].kit)?1:0;
                    const int shown_tab=sticker_tab;
                    sticker_ui::tabs({area.x,area.y,area.w,sticker_ui::k_tabs_h},sticker_tab);
                    if(sticker_tab!=shown_tab) query.clear();
                    const float top=sticker_ui::k_tabs_h+sticker_ui::k_gap;
                    const float used=sticker_ui::slot_card({area.x,area.y+top,area.w,area.h-top},def,slot);
                    list={area.x,area.y+top,area.w,area.h-top-used};
                    if(sticker_tab==1) {sticker_ui::my_images(list,def,slot,query);return false;}
                }
                xui::layout::set_cursor(list.x-origin.x,list.y-origin.y);
                const bool changed=xui::text_input("##attachment_search",query,128,"Search...",list.w);
                if(changed)c.child_scroll_cache.erase(xui::make_id("##attachment_choices"));
                auto needle=query;
                for(auto& ch:needle)ch=static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                struct entry {int id;const std::string* image;const std::string* name;int rarity;};
                std::vector<entry> entries;
                if(charm) {
                    for(const auto& item:econ.keychains())if(needle.empty()||item.search_text.find(needle)!=std::string::npos)
                        entries.push_back({item.id,&item.image_inventory,&item.localized_name,item.rarity});
                } else {
                    for(const auto& item:econ.sticker_kits())if(needle.empty()||item.search_text.find(needle)!=std::string::npos)
                        entries.push_back({item.id,&item.image_inventory,&item.localized_name,item.rarity});
                }
                xui::layout::set_cursor(list.x-origin.x,list.y-origin.y+34.f);
                bool selected=false;
                if(xui::begin_column("##attachment_choices",list.w,list.h-34.f)) {
                    const auto* grid=xui::layout::current_window();
                    const auto bounds=grid->bounds;const auto scroll=grid->scroll_y;
                    const int columns=std::max(1,static_cast<int>(bounds.w/108.f));
                    const float gap=6.f,cw=(bounds.w-gap*(columns-1))/columns,ch=100.f;
                    const int rows=(static_cast<int>(entries.size())+columns-1)/columns;
                    xui::layout::item(bounds.w,std::max(26.f,rows*(ch+gap)));
                    if(entries.empty())xui::draw::current().text(bounds.x+4,bounds.y+4,
                        "No items found",tokens::col_text_dim);
                    const auto& current=skin_view(def);
                    const int equipped=charm?current.keychain.id:current.stickers[slot].kit;
                    for(int i=0;i<static_cast<int>(entries.size());++i) {
                        const xui::rect card{bounds.x+(i%columns)*(cw+gap),bounds.y-scroll+(i/columns)*(ch+gap),cw,ch};
                        if(card.bottom()<bounds.y||card.y>bounds.bottom())continue;
                        const auto& item=entries[i];
                        if(!draw_cosmetic_tile(card,*item.image,*item.name,item.rarity,equipped==item.id,1.f))continue;
                        finish_cosmetic_edit();
                        auto& edited=skin_edit(def);
                        if(charm) {edited.keychain.id=item.id;edited.keychain.enabled=true;}
                        else {auto& sticker=edited.stickers[slot];sticker.kit=item.id;sticker.enabled=true;
                            if(sticker.scale<=0.f)sticker.scale=1.f;}
                        modal_place_slot=slot;modal_place_def=def;
                        native_place_kind=0;native_place_armed=false;
                        selected=true;break;
                    }
                    xui::end_column();
                }
                // adesivo escolhido: o popup fica aberto com o card do slot; chaveiro fecha
                return charm&&selected;
            };
            xui::overlays::add(std::make_unique<rendering::inventory_popup>(id,anchor,
                customize?"Customize":charm?"Charms":"Stickers",customize?380.f:charm?460.f:480.f,
                customize?572.f:charm?430.f:520.f,std::move(content),std::move(valid),settings::g_misc.menu_scale.value,customize));
        }

		// ─── popup do charm (neverwin "Charm") ───────────────────────────────
		// Segundo clique no charm da fita (ja selecionado). Item (clique = trocar),
		// chams do charm (Model troca o material, Overlay passa por cima;
		// settings::g_changer.charm_chams, por arma, ao vivo), Variant/Template
		// (= seed; NL: variant = seed / 10000), Copy/Paste, Reset Position e Delete.
		// Mesmo id do popup de escolha: a lista de material (filho) vive enquanto
		// ele existir. Id/seed/posicao seguem o caminho do slot: draft do
		// posicionamento quando ativo, senao a copia do editor (vira jogo no Add item).
		struct charm_clipboard
		{
			bool valid{};
			settings::changer::applied_keychain keychain{};
			settings::changer::charm_cham chams{};
		};
		inline charm_clipboard charm_copy{};

		[[nodiscard]] static inline settings::changer::applied_keychain charm_view( std::int16_t def )
		{
			return cosmetic_draft.matches( def, active_loadout_team( ) ) ? cosmetic_draft.value.keychain : skin_view( def ).keychain;
		}

		static inline void charm_write( std::int16_t def, const settings::changer::applied_keychain& keychain )
		{
			if ( cosmetic_draft.matches( def, active_loadout_team( ) ) ) cosmetic_draft.value.keychain = keychain;
			else skin_edit( def ).keychain = keychain;
		}

		static inline void open_charm_popup( const xui::rect& anchor )
		{
			const auto def = loadout_ui.selected_def;
			const auto team = active_loadout_team( );
			const auto id = xui::fnv1a( "inventory_edit_popup" );
			auto valid = [ def, team ] {
				return editor_active && editor_team == team && active_loadout_team( ) == team
					&& loadout_ui.selected_def == def && skins_ui.current == skins_page::browser && charm_view( def ).active( );
			};

			auto content = [ def, anchor ]( const xui::rect& area ) -> bool
			{
				auto& econ = features::changer::g_econ_item_system;
				auto& dl = xui::draw::current( );
				auto& c = xui::ctx( );
				const auto& s = c.style;
				const auto& input = c.input;
				const auto blocking = c.overlay_blocking( );
				const auto origin = xui::layout::current_window( )->bounds;
				const auto clicked = [ & ]( const xui::rect& r ) { return !blocking && input.mouse_clicked && input.in_rect( r ); };
				const auto hovering = [ & ]( const xui::rect& r ) { return !blocking && input.in_rect( r ); };

				const auto keychain = charm_view( def );
				const auto chams = settings::g_changer.charm_chams.get( def );
				constexpr auto k_row_h{ 28.0f };
				const auto x = area.x, w = area.w;
				auto y = area.y;

				const auto card_bg = [ & ]( float top, float bottom, bool hot = false )
				{
					dl.rect_filled( x, top, w, bottom - top, tokens::col_text.alpha( hot ? 18 : 9 ), xdraw::corner_radius{ 8.0f } );
					dl.rect( x, top, w, bottom - top, tokens::col_text.alpha( 10 ), xdraw::corner_radius{ 8.0f } );
				};
				const auto row_label = [ & ]( std::string_view text, float row_y, xdraw::color col )
				{
					const auto [tw, th] = xdraw::measure_text( text );
					dl.text( x + 12.0f, std::floor( row_y + ( k_row_h - th ) * 0.5f ), text, col );
				};
				const auto label_col = xui::lerp( tokens::col_text_dim, tokens::col_text, 0.8f );

				// ── item: miniatura + nome; clique troca o charm ────────────────────
				{
					const auto card = xui::rect{ x, y, w, 52.0f };
					const auto hot = hovering( card );
					card_bg( card.y, card.bottom( ), hot );
					const auto* chain = econ.find_keychain( keychain.id );
					if ( chain )
					{
						if ( const auto* img = econ.get_skin_image( chain->image_inventory ) )
						{
							const auto aspect = static_cast< float >( img->width ) / static_cast< float >( std::max( 1, img->height ) );
							auto ih = 40.0f, iw = ih * aspect;
							if ( iw > 40.0f ) { iw = 40.0f; ih = iw / aspect; }
							dl.image( std::floor( x + 6.0f + ( 40.0f - iw ) * 0.5f ), std::floor( y + 6.0f + ( 40.0f - ih ) * 0.5f ), iw, ih, img->srv.Get( ),
								xdraw::color{ 255, 255, 255, 255 } );
						}
						const auto name = xui::truncate( chain->localized_name, w - 66.0f );
						dl.text( x + 56.0f, y + 10.0f, name, k_rarity_colors[ std::clamp( static_cast< int >( chain->rarity ), 0, 7 ) ] );
					}
					dl.text( x + 56.0f, y + 28.0f, "Charm", hot ? tokens::col_text : tokens::col_text_dim );
					if ( clicked( card ) )
					{
						open_inventory_popup( false, static_cast< int >( settings::changer::k_sticker_slots ), anchor );
						return true;
					}
					y += 52.0f + 8.0f;
				}

				// ── chams + variant/template ────────────────────────────────────────
				{
					const auto top = y;
					card_bg( top, top + 6.0f + k_row_h * 4.0f + 6.0f );
					y += 6.0f;

					struct cham_row { const char* name; bool overlay; };
					for ( const auto row : { cham_row{ "Model", false }, cham_row{ "Overlay", true } } )
					{
						row_label( row.name, y, label_col );
						const auto material = row.overlay ? chams.overlay : chams.model;
						const auto value = material != settings::changer::charm_cham::k_off ? cham_material_name( material ) : std::string{ "Disabled" };
						const auto shown = xui::truncate( xui::display_label( value ), w * 0.45f );
						const auto [vw, vh] = xdraw::measure_text( shown );
						const auto right = x + w - 12.0f;
						const auto value_r = xui::rect{ right - vw - 12.0f, y, vw + 12.0f, k_row_h };
						const auto hot = hovering( value_r );
						const auto vcol = hot ? tokens::col_text : xui::lerp( tokens::col_text_dim, tokens::col_text, 0.6f );
						dl.text( value_r.x, std::floor( y + ( k_row_h - vh ) * 0.5f ), shown, vcol );
						const auto cx = right - 3.0f, cy = y + k_row_h * 0.5f;
						dl.line( cx - 2.5f, cy - 3.5f, cx + 1.0f, cy, vcol, 1.3f );
						dl.line( cx + 1.0f, cy, cx - 2.5f, cy + 3.5f, vcol, 1.3f );
						if ( clicked( value_r ) )
						{
							open_material_list( value_r,
								[ def, overlay = row.overlay ] {
									const auto now = settings::g_changer.charm_chams.get( def );
									return static_cast< int >( overlay ? now.overlay : now.model );
								},
								[ def, overlay = row.overlay ]( int picked ) {
									auto next = settings::g_changer.charm_chams.get( def );
									( overlay ? next.overlay : next.model ) = picked;
									settings::g_changer.charm_chams.set( def, next );
								} );
						}

						// cor: swatch redondo a esquerda do valor. ⚠️ o color_picker guarda o
						// ENDERECO da cor: storage estavel (no de unordered_map). seen = ultimo
						// valor da config visto, pra Paste/config carregada nao serem desfeitos.
						static std::unordered_map<std::uint32_t, std::pair<xdraw::color, std::uint32_t>> swatches{};
						const auto key = ( static_cast< std::uint32_t >( static_cast< std::uint16_t >( def ) ) << 1 ) | ( row.overlay ? 1u : 0u );
						auto& [col, seen] = swatches[ key ];
						const auto stored = row.overlay ? chams.overlay_color : chams.model_color;
						if ( seen != stored )
						{
							col = xdraw::color{ stored };
							seen = stored;
						}
						xui::layout::set_cursor( value_r.x - 8.0f - s.swatch_w - origin.x, y + ( k_row_h - s.swatch_h ) * 0.5f - origin.y );
						xui::color_picker( row.overlay ? "##charm_overlay_color" : "##charm_model_color", col );
						if ( col.val != seen )
						{
							auto next = settings::g_changer.charm_chams.get( def );
							( row.overlay ? next.overlay_color : next.model_color ) = col.val;
							settings::g_changer.charm_chams.set( def, next );
							seen = col.val;
						}
						y += k_row_h;
					}

					// seed do jogo (0..100000) = variant * 10000 + template, igual o NL
					auto variant = std::clamp( keychain.seed, 0, 100000 ) / 10000;
					auto pattern = std::clamp( keychain.seed, 0, 100000 ) % 10000;
					xui::layout::set_cursor( x + 12.0f - origin.x, y + ( k_row_h - 16.0f ) * 0.5f - origin.y );
					const auto variant_changed = xui::slider_int( "Variant##charm_variant", variant, 0, 10 );
					y += k_row_h;
					xui::layout::set_cursor( x + 12.0f - origin.x, y + ( k_row_h - 16.0f ) * 0.5f - origin.y );
					const auto pattern_changed = xui::slider_int( "Template##charm_template", pattern, 0, 9999 );
					y += k_row_h;
					if ( variant_changed || pattern_changed )
					{
						auto next = keychain;
						next.seed = std::clamp( variant * 10000 + pattern, 0, 100000 );
						if ( next.seed != keychain.seed ) charm_write( def, next );
					}
					y = top + 6.0f + k_row_h * 4.0f + 6.0f + 8.0f;
				}

				// ── acoes ───────────────────────────────────────────────────────────
				enum class icon { copy, paste, reset, trash };
				const auto draw_icon = [ & ]( icon kind, float cx, float cy, xdraw::color col )
				{
					switch ( kind )
					{
					case icon::copy:
						dl.rect( cx - 5.0f, cy - 3.0f, 8.0f, 9.0f, col, xdraw::corner_radius{ 2.0f }, 1.3f );
						dl.rect_filled( cx - 2.0f, cy - 6.0f, 8.0f, 9.0f, col.alpha( static_cast< std::uint8_t >( col.a * 0.55f ) ), xdraw::corner_radius{ 2.0f } );
						break;
					case icon::paste:
						dl.rect( cx - 5.0f, cy - 4.5f, 10.0f, 11.0f, col, xdraw::corner_radius{ 2.0f }, 1.3f );
						dl.rect_filled( cx - 2.5f, cy - 6.5f, 5.0f, 3.5f, col, xdraw::corner_radius{ 1.0f } );
						break;
					case icon::reset:
						dl.circle( cx, cy, 5.0f, col, 1.3f );
						dl.circle_filled( cx, cy, 1.6f, col );
						dl.line( cx, cy - 8.0f, cx, cy - 5.5f, col, 1.3f );
						dl.line( cx, cy + 5.5f, cx, cy + 8.0f, col, 1.3f );
						dl.line( cx - 8.0f, cy, cx - 5.5f, cy, col, 1.3f );
						dl.line( cx + 5.5f, cy, cx + 8.0f, cy, col, 1.3f );
						break;
					case icon::trash:
						dl.line( cx - 6.0f, cy - 4.5f, cx + 6.0f, cy - 4.5f, col, 1.4f );
						dl.rect_filled( cx - 2.0f, cy - 7.0f, 4.0f, 2.0f, col, xdraw::corner_radius{ 0.5f } );
						dl.rect( cx - 4.5f, cy - 3.0f, 9.0f, 10.0f, col, xdraw::corner_radius{ 1.5f }, 1.3f );
						break;
					}
				};
				const auto action = [ & ]( icon kind, const char* text, bool enabled, xdraw::color tint ) -> bool
				{
					const auto r = xui::rect{ x, y, w, k_row_h };
					const auto hot = enabled && hovering( r );
					if ( hot ) dl.rect_filled( r.x + 4.0f, r.y + 1.0f, r.w - 8.0f, r.h - 2.0f, tint.alpha( 22 ), xdraw::corner_radius{ 6.0f } );
					const auto col = !enabled ? tokens::col_text_dim.alpha( 90 ) : hot ? xui::lighten( tint, 1.15f ) : tint;
					draw_icon( kind, x + 22.0f, y + k_row_h * 0.5f, col );
					const auto [tw, th] = xdraw::measure_text( text );
					dl.text( x + 40.0f, std::floor( y + ( k_row_h - th ) * 0.5f ), text, col );
					y += k_row_h;
					return enabled && clicked( r );
				};
				const auto separator = [ & ]( )
				{
					y += 4.0f;
					dl.line( x + 8.0f, std::floor( y ), x + w - 8.0f, std::floor( y ), s.separator, 1.0f );
					y += 5.0f;
				};

				separator( );
				const auto plain = xui::lerp( tokens::col_text_dim, tokens::col_text, 0.75f );
				if ( action( icon::copy, "Copy", true, plain ) )
				{
					charm_copy = { true, keychain, chams };
				}
				if ( action( icon::paste, "Paste", charm_copy.valid && charm_copy.keychain.active( ), plain ) )
				{
					charm_write( def, charm_copy.keychain );
					settings::g_changer.charm_chams.set( def, charm_copy.chams );
				}
				separator( );
				constexpr xdraw::color k_danger{ 232, 92, 92, 255 };
				if ( action( icon::reset, "Reset Position", true, k_danger ) )
				{
					auto next = keychain;
					next.offset_x = next.offset_y = next.offset_z = 0.0f;
					charm_write( def, next );
				}
				if ( action( icon::trash, "Delete", true, k_danger ) )
				{
					// mesmo caminho do botao direito no slot (o draft nao pode reescrever depois)
					finish_cosmetic_edit( );
					native_place_kind = 0;
					native_place_armed = false;
					modal_place_slot = -1;
					skin_edit( def ).keychain = {};
					return true;
				}
				return false;
			};

			xui::overlays::add( std::make_unique<rendering::inventory_popup>( id, anchor, "Charm", 264.0f, 380.0f,
				std::move( content ), std::move( valid ), settings::g_misc.menu_scale.value ) );
		}

		static inline void draw_cosmetic_page( bool stickers, float content_x, float body_y, float content_w, float body_h, float wx, float wy, float fade_alpha )
		{
			auto& econ = features::changer::g_econ_item_system;
			auto& dl = xui::draw::current( );
			const auto& s = xui::ctx( ).style;
			const auto& input = xui::ctx( ).input;

			xui::layout::set_cursor( content_x - wx, body_y - wy );

			if ( !xui::begin_child( "##cosmetic_page", content_w, body_h, false ) )
			{
				return;
			}

			const auto win = xui::layout::current_window( );
			const auto inner_x = win->bounds.x + s.window_pad_x;
			const auto inner_y = win->bounds.y + s.window_pad_y;
			const auto inner_w = win->bounds.w - s.window_pad_x * 2.0f;
			const auto inner_h = win->bounds.h - s.window_pad_y * 2.0f;

			constexpr auto model_w{ 210.0f };
			constexpr auto bar_h{ 26.0f };

			if (!cosmetic_draft.matches(loadout_ui.selected_def, active_loadout_team())) {
				finish_cosmetic_edit();
				cosmetic_draft.begin(skin_view(loadout_ui.selected_def), loadout_ui.selected_def, active_loadout_team());
			}
			auto& skin = cosmetic_draft.value;
			const auto slot = static_cast< std::size_t >(
				std::clamp( loadout_ui.sticker_slot, 0, static_cast< int >( settings::changer::k_sticker_slots ) - 1 ) );

			// ── voltar ───────────────────────────────────────────────────────
			{
				const auto back = xui::rect{ inner_x, inner_y, 60.0f, bar_h };
				const auto hovered = !xui::ctx( ).overlay_blocking( ) && input.in_rect( back );

				if ( hovered && input.mouse_clicked )
				{
					// Volta pra ARMA, nao pra pagina inicial: chegamos aqui a
					// partir do modal dela, e voltar tres telas pra continuar
					// colando adesivo nao faz sentido.
					if ( skins_ui.browsing_def != 0 )
					{
						request_page( skins_page::browser, skins_ui.browsing_def );
					}
					else
					{
						request_page( skins_page::grid );
					}
				}

				auto bg = hovered ? s.button_hovered : s.button_bg;
				bg.a = static_cast< std::uint8_t >( bg.a * fade_alpha );
				dl.rect_filled( back.x, back.y, back.w, back.h, bg, xdraw::corner_radius{ s.button_rounding } );

				auto col = hovered ? tokens::col_text : tokens::col_text_dim;
				col.a = static_cast< std::uint8_t >( col.a * fade_alpha );

				const auto [tw, th] = xdraw::measure_text( "Back" );
				dl.text( back.x + ( back.w - tw ) * 0.5f, back.y + ( back.h - th ) * 0.5f, "Back", col );
			}

			// ── titulo ───────────────────────────────────────────────────────
			{
				auto col = tokens::col_text;
				col.a = static_cast< std::uint8_t >( col.a * fade_alpha );

				char title[ 96 ]{};
				if ( stickers )
				{
					std::snprintf( title, sizeof( title ), "sticker · slot %d", static_cast< int >( slot ) + 1 );
				}
				else
				{
					std::snprintf( title, sizeof( title ), "Charm" );
				}

				const auto [tw, th] = xdraw::measure_text( title );
				dl.text( inner_x + 68.0f, inner_y + ( bar_h - th ) * 0.5f, title, col );
			}

			xui::layout::set_cursor(inner_x + inner_w - 82.f - win->bounds.x, inner_y - win->bounds.y);
			if (xui::button("Add item",82.f,bar_h))
				features::changer::equipment::request_skin(loadout_ui.selected_def,skin,active_loadout_team());
            draw_add_both({inner_x+inner_w-120.f,inner_y,32.f,bar_h},loadout_ui.selected_def,skin);

			// ── coluna esquerda: preview 3d + ajustes ────────────────────────
			const auto left_y = inner_y + bar_h + 10.0f;
			const auto preview_h = std::max( 100.0f, inner_h * 0.45f );

			// Modo de posicionamento: arrastar no modelo move o adesivo do slot
			// aberto. Fica ligado so durante este painel.
			preview_sticker_drag_slot = ( stickers && skin.stickers[ slot ].active() )
				? static_cast< int >( slot )
				: -1;

			preview_charm_drag = !stickers && skin.keychain.active();

			native_place_session( preview_sticker_drag_slot >= 0 ? 1 : preview_charm_drag ? 2 : 0,
				std::max( 0, preview_sticker_drag_slot ), skin );

			draw_preview_panel( xui::rect{ inner_x, left_y, inner_w, preview_h }, fade_alpha );

			preview_sticker_drag_slot = -1;
			preview_charm_drag = false;

			if ((stickers && skin.stickers[slot].active()) || (!stickers && skin.keychain.active()))
			{
				auto hint = tokens::col_text_dim;
				hint.a = static_cast< std::uint8_t >( hint.a * fade_alpha );

				const auto placed = features::preview::get_placement( );
				const char* k_hint = !placed.active ? "Loading placement mode..."
					: stickers ? "Drag on the weapon: move  ·  Wheel: rotate  ·  Shift+drag: turn  ·  Ctrl+wheel: zoom"
					: "Drag on the weapon: move  ·  Shift+drag: turn  ·  Wheel: zoom";
				const auto trunc = xui::truncate( k_hint, inner_w );
				const auto [hw, hh] = xdraw::measure_text( trunc );
				dl.text( std::floor( inner_x + ( inner_w - hw ) * 0.5f ), left_y + preview_h + 2.0f, trunc, hint );
			}

			{
				const auto controls_y = left_y + preview_h + 22.0f;
				const auto controls_h = win->bounds.bottom( ) - controls_y - s.window_pad_y;

				if ( controls_h > 30.0f )
				{
					xui::layout::set_cursor( inner_x - win->bounds.x, controls_y - win->bounds.y );

					if ( xui::begin_child( "##cosmetic_controls", model_w, controls_h, true ) )
					{
						if ( stickers )
						{
							auto& sticker = skin.stickers[ slot ];

							if ( sticker.kit > 0 )
							{
								// posicao e rotacao vao pelo preview (modo nativo do jogo)
								xui::slider_float( "Wear", sticker.wear, 0.0f, 1.0f, "%.3f" );

								if ( xui::button( "Clear slot", 0.0f, 22.0f ) )
								{
									sticker = {};
								}
							}
							else
							{
								xui::text( "Select a sticker", tokens::col_text_dim );
							}
						}
						else if ( skin.keychain.id > 0 )
						{
							// O seed escolhe a variacao de posicao que o jogo sorteia:
							// o mesmo chaveiro pende diferente conforme o seed.
							xui::slider_int( "seed", skin.keychain.seed, 0, 100000 );

							if ( xui::button( "Remove charm", 0.0f, 22.0f ) )
							{
								skin.keychain = {};
							}
						}
						else
						{
							xui::text( "Select a charm", tokens::col_text_dim );
						}

						xui::end_child( );
					}
				}
			}

			// ── coluna direita: busca + grade ────────────────────────────────
			const auto grid_x = inner_x + model_w + 18.0f;
			const auto grid_w = inner_w - model_w - 18.0f;

			xui::layout::set_cursor( grid_x - win->bounds.x, left_y + preview_h + 22.f - win->bounds.y );
			xui::text_input( "##cosmetic_search", loadout_ui.cosmetic_search, 64, "Search...", grid_w );

			auto needle = loadout_ui.cosmetic_search;
			for ( auto& ch : needle )
			{
				ch = static_cast< char >( std::tolower( static_cast< unsigned char >( ch ) ) );
			}

			// Filtrou, a lista encolheu, mas o scroll continuava la embaixo — dava
			// a impressao de "a busca nao achou nada". Com 11 mil stickers isso
			// acontece o tempo todo.
			{
				static std::string last_needle{};
				static auto last_stickers{ false };

				if ( last_needle != needle || last_stickers != stickers )
				{
					last_needle = needle;
					last_stickers = stickers;

					auto& scroll = xui::ctx( ).child_scroll_cache[ xui::make_id( "##cosmetic_grid" ) ];
					scroll.scroll = 0.0f;
					scroll.scroll_target = 0.0f;
				}
			}

			struct entry
			{
				int id{};
				const std::string* image{};
				const std::string* label{};
				int rarity{};
			};

			std::vector<entry> entries;

			if ( stickers )
			{
				entries.reserve( econ.sticker_kits( ).size( ) );
				for ( const auto& kit : econ.sticker_kits( ) )
				{
					if ( needle.empty( ) || kit.search_text.find( needle ) != std::string::npos )
					{
						entries.push_back( { kit.id, &kit.image_inventory, &kit.localized_name, kit.rarity } );
					}
				}
			}
			else
			{
				entries.reserve( econ.keychains( ).size( ) );
				for ( const auto& chain : econ.keychains( ) )
				{
					if ( needle.empty( ) || chain.search_text.find( needle ) != std::string::npos )
					{
						entries.push_back( { chain.id, &chain.image_inventory, &chain.localized_name, chain.rarity } );
					}
				}
			}

			const auto grid_y = left_y + preview_h + 22.f + bar_h + 6.f;
			const auto grid_h = win->bounds.bottom( ) - grid_y - s.window_pad_y;

			xui::layout::set_cursor( grid_x - win->bounds.x, grid_y - win->bounds.y );

			if ( xui::begin_column( "##cosmetic_grid", grid_w, grid_h ) )
			{
				const auto grid_win = xui::layout::current_window( );

				const auto columns = std::max( 1, static_cast< int >( ( grid_w + k_card_gap ) / ( k_card_w_ref + k_card_gap ) ) );
				const auto total_gap = ( columns - 1 ) * k_card_gap;
				const auto card_w = std::floor( ( grid_w - total_gap ) / static_cast< float >( columns ) );
				const auto card_h = std::floor( card_w * ( k_card_h_ref / k_card_w_ref ) );

				const auto rows = ( static_cast< int >( entries.size( ) ) + columns - 1 ) / columns;
				const auto total_h = rows * card_h + ( rows > 0 ? ( rows - 1 ) * k_card_gap : 0.0f );

				xui::layout::item( grid_w, total_h );

				const auto base_x = grid_win->bounds.x;
				const auto base_y = grid_win->bounds.y - grid_win->scroll_y;

				const auto equipped_id = stickers ? skin.stickers[ slot ].kit : skin.keychain.id;

				if ( entries.empty( ) )
				{
					auto col = tokens::col_text_dim;
					col.a = static_cast< std::uint8_t >( col.a * fade_alpha );

					const auto* msg = ( stickers ? econ.sticker_kits( ).empty( ) : econ.keychains( ).empty( ) )
					? "Item catalog unavailable"
						: "No items found";

					dl.text( base_x + 4.0f, base_y + 4.0f, msg, col );
				}

				for ( auto i = 0; i < static_cast< int >( entries.size( ) ); ++i )
				{
					const auto column = i % columns;
					const auto row = i / columns;

					const auto cx = std::floor( base_x + column * ( card_w + k_card_gap ) );
					const auto cy = std::floor( base_y + row * ( card_h + k_card_gap ) );

					if ( cy + card_h < grid_win->bounds.y || cy > grid_win->bounds.bottom( ) )
					{
						continue;
					}

					const auto& e = entries[ i ];

					if ( !draw_cosmetic_tile( xui::rect{ cx, cy, card_w, card_h }, *e.image, *e.label, e.rarity, e.id == equipped_id, fade_alpha ) )
					{
						continue;
					}

					if ( stickers )
					{
						auto& target = skin.stickers[ slot ];
						target.kit = e.id;
						target.enabled = true;

						if ( target.scale <= 0.0f )
						{
							target.scale = 1.0f;
						}
					}
					else
					{
						skin.keychain.id = e.id;
						skin.keychain.enabled = true;
					}

					break;
				}

				xui::end_column( );
			}

			xui::end_child( );

			// mantem o painel do Panorama vivo enquanto o usuario escolhe
			submit_preview( );
		}


        static inline void draw_equipment_page(float content_x, float body_y, float content_w, float body_h,
                                               float wx, float wy, float fade_alpha) {
            namespace equipment = features::changer::equipment;
            preview_rect_cache = {};
            auto& econ = features::changer::g_econ_item_system;
            auto& dl = xui::draw::current();
            const auto& style = xui::ctx().style;
            xui::layout::set_cursor(content_x - wx, body_y - wy);
            if (!xui::begin_child("##equipment_page", content_w, body_h, false)) return;
            const auto win = xui::layout::current_window();
            const auto x = win->bounds.x + style.window_pad_x;
            const auto y = win->bounds.y + style.window_pad_y;
            const auto w = win->bounds.w - style.window_pad_x * 2;
            const auto h = win->bounds.h - style.window_pad_y * 2;
            const char* title = equipment_category == equipment::category::music ? "Music kits" :
                equipment_category == equipment::category::medal ? "Medals & coins" : "Graffiti";
            xui::layout::set_cursor(x - win->bounds.x, y - win->bounds.y);
            if (xui::button("Back", 55, 26)) request_page(skins_page::grid);
            dl.text(x + 68, y + 6, title, tokens::col_text);
            xui::layout::set_cursor(x - win->bounds.x, y + 37 - win->bounds.y);
            xui::text_input("##equipment_search", equipment_search, 96, "Search items...", w);
            auto needle = equipment_search;
            for (auto& ch : needle) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            static std::string last_filter;
            const auto filter = std::to_string(static_cast<int>(equipment_category)) + needle;
            if (filter != last_filter) {
                auto& scroll = xui::ctx().child_scroll_cache[xui::make_id("##equipment_grid")];
                scroll.scroll = scroll.scroll_target = 0;
                last_filter = filter;
            }
            const equipment::entry* selected{};
            std::vector<const equipment::entry*> entries;
            for (const auto& e : econ.equipment_items()) {
                if (e.type != equipment_category) continue;
                if (e.key() == equipment_selected) selected = &e;
                if (needle.empty() || e.search.find(needle) != std::string::npos) entries.push_back(&e);
            }
            const auto grid_y = y + 76;
            const auto grid_h = std::max(20.0f, h - 116);
            xui::layout::set_cursor(x - win->bounds.x, grid_y - win->bounds.y);
            if (xui::begin_column("##equipment_grid", w, grid_h)) {
                const auto grid = xui::layout::current_window();
                constexpr float gap = 8, card_h = 104;
                const int columns = std::max(1, static_cast<int>((w + gap) / 126));
                const float card_w = std::floor((w - (columns - 1) * gap) / columns);
                const int rows = (static_cast<int>(entries.size()) + columns - 1) / columns;
                xui::layout::item(w, rows * (card_h + gap));
                if (entries.empty()) dl.text(grid->bounds.x + 4, grid->bounds.y + 8, "No items found", tokens::col_text_dim);
                for (int i = 0; i < static_cast<int>(entries.size()); ++i) {
                    const float cy = grid->bounds.y - grid->scroll_y + (i / columns) * (card_h + gap);
                    if (cy + card_h < grid->bounds.y || cy > grid->bounds.bottom()) continue;
                    const auto& e = *entries[i];
                    const xui::rect card{grid->bounds.x + (i % columns) * (card_w + gap), cy, card_w, card_h};
                    if (draw_cosmetic_tile(card, e.image, e.name, e.rarity, e.key() == equipment_selected, fade_alpha)) {
                        equipment_selected = e.key(); selected = &e;
                    }
                }
                xui::end_column();
            }
            const auto footer_y = y + h - 30;
            dl.text(x, footer_y + 5, xui::truncate(selected ? selected->name : "Select an item", w - 130), tokens::col_text);
            xui::layout::set_cursor(x + w - 118 - win->bounds.x, footer_y - win->bounds.y);
            if (xui::button("Add item", 118, 26) && selected) equipment::request(*selected);

            xui::end_child();
        }

	} // namespace detail

	// Roda ANTES do xui::begin_window (ver rendering.hpp). Se o clique caiu no
	// slot do preview no frame passado, ja marca o active_slider — assim a janela
	// nem chega a reivindicar o arraste, e girar o modelo nao arrasta o menu nem
	// no primeiro frame.
	// Anel de 8 pontinhos girando. Feito com circle_filled porque o xdraw nao tem
	// primitiva de arco — anel de pontos com rastro de alpha le como "carregando"
	// do mesmo jeito e nao exige mexer no backend de desenho.
	void menu::draw_loading_spinner( const xui::rect& area, float alpha_scale )
	{
		auto& dl = xui::draw::current( );

		constexpr auto k_dots{ 8 };
		constexpr auto k_period_ms{ 900.0f };

		// steady_clock, nao GetTickCount64: 15,6 ms de resolucao daria um giro aos
		// trancos.
		const auto now = std::chrono::steady_clock::now( ).time_since_epoch( );
		const auto ms = static_cast< float >(
			std::chrono::duration_cast< std::chrono::milliseconds >( now ).count( ) % 100000 );

		const auto phase = std::fmod( ms, k_period_ms ) / k_period_ms;

		const auto cx = area.x + area.w * 0.5f;
		const auto cy = area.y + area.h * 0.5f;
		const auto radius = std::clamp( std::min( area.w, area.h ) * 0.09f, 9.0f, 22.0f );

		for ( int i = 0; i < k_dots; ++i )
		{
			const auto step = static_cast< float >( i ) / static_cast< float >( k_dots );
			const auto angle = ( step + phase ) * 6.2831853f;

			// Rastro: o ponto da frente opaco, os de tras sumindo.
			const auto fade = 0.18f + 0.82f * step;

			auto col = tokens::col_text;
			col.a = static_cast< std::uint8_t >(
				std::clamp( 235.0f * fade * alpha_scale, 0.0f, 255.0f ) );

			dl.circle_filled(
				cx + std::cos( angle ) * radius,
				cy + std::sin( angle ) * radius,
				2.4f, col );
		}
	}

	void menu::arm_skin_preview_capture( bool menu_open )
	{
		auto& c = xui::ctx( );
		const auto& input = c.input;
		const auto id = detail::preview_capture_id( );

		if ( !input.mouse_down || !menu_open )
		{
			if ( c.active_slider == id )
			{
				c.active_slider = xui::null_id;
			}

			detail::finish_cosmetic_edit();
			detail::preview_capture_active = false;
			detail::loadout_ui.rotating = false;
			detail::loadout_ui.panning = false;
			if (!menu_open) {
				if (detail::editor_active) xui::overlays::close_all();
				detail::preview_rect_cache = {};
				detail::cosmetic_draft.active = false;
				detail::editor_active = false;
				detail::editor_skins.clear();
				detail::skins_ui.current = detail::skins_ui.target = detail::skins_page::grid;
				detail::loadout_ui.selected_def = 0;
			}
			return;
		}

		if ( detail::preview_capture_active )
		{
			c.active_slider = id;
			c.active_window = xui::null_id;
			return;
		}

		if ( input.mouse_clicked
			&& c.active_slider == xui::null_id
			&& detail::preview_rect_cache.w > 0.0f
			&& input.in_rect( detail::preview_rect_cache )
			&& !c.overlay_blocking( ) )
		{
			detail::preview_capture_active = true;
			c.active_slider = id;
			c.active_window = xui::null_id;
		}
	}

	void menu::draw_skins( float group_w ) const
	{
		detail::sync_game_loadout();
		static auto last_subtab{ -1 };
		if ( this->m_subtab != last_subtab )
		{
			last_subtab = this->m_subtab;
			detail::skins_ui.current = detail::skins_page::grid;
			detail::skins_ui.target = detail::skins_page::grid;
			detail::skins_ui.fade = 1.0f;
			detail::skins_ui.browsing_agent_team = 0;
			detail::skins_ui.search_buf.clear( );
		}

		auto& econ = features::changer::g_econ_item_system;
		auto& dl = xui::draw::current( );
		const auto& s = xui::ctx( ).style;
		const auto& input = xui::ctx( ).input;

		const auto wx = this->m_x;
		const auto wy = this->m_y;
		const auto content_x = this->m_body_x;
		const auto body_y = this->m_body_y;
		const auto content_w = this->m_body_w;
		const auto body_h = this->m_body_h;

#ifdef AMPHS_PREVIEW
		// teste: AMPHS_PREVIEW_SKIN_EDITOR=<def>[:<material glow>[:<aba>[:<particle fx>[:<trail>[:<shader>[:<popup>]]]]]]
		// desenha so o editor de skin desse item no tamanho do popup Customize (o preview nao tem itens do
		// jogo, entao o popup de verdade nunca abre aqui); -1 = nao mexe. popup=1 abre o editor DENTRO de um
		// rendering::inventory_popup igual ao do jogo (mesmo overlay/clip/entrada: reproduz bug de arrasto)
		// aba: 0 Skin; 1/2/3/4 = Effects com o card Particles/Trail/Glow/Shader aberto; 5 = Effects fechado.
		// def >= 5027 ou 4725 = luva (card Chams). AMPHS_PREVIEW_SKIN_COLORS=1 = card Colors com 6 cores falsas.
		{
			static int s_editor_def{ -2 };
			static bool s_editor_popup{};
			static bool s_popup_opened{};
			static features::changer::econ_item_system::item_def s_fake{};
			if ( s_editor_def == -2 )
			{
				char buf[ 32 ]{};
				int def{ -1 }, glow{ -1 }, tab{ -1 }, style{ -1 }, trail{ -1 }, shader{ -1 }, popup{ 0 };
				if ( GetEnvironmentVariableA( "AMPHS_PREVIEW_SKIN_EDITOR", buf, sizeof( buf ) ) > 0 )
					std::sscanf( buf, "%d:%d:%d:%d:%d:%d:%d", &def, &glow, &tab, &style, &trail, &shader, &popup );
				s_editor_popup = popup == 1;
				if ( tab >= 0 ) detail::editor_tab = tab;
				s_editor_def = def;
				if ( def > 0 )
				{
					using category = features::changer::econ_item_system::item_category;
					s_fake.def_index = static_cast< std::int16_t >( def );
					s_fake.category = ( def >= 5027 || def == 4725 ) ? category::glove : ( def >= 500 || def == 42 || def == 59 ) ? category::knife : category::gun;
					s_fake.localized_name = s_fake.category == category::glove ? "Sport Gloves" : s_fake.category == category::knife ? "Karambit" : "AK-47";
					if ( glow >= 0 || style >= 0 || trail >= 0 || shader >= 0 )
					{
						auto fx = settings::g_changer.skin_effects.get( 2, s_fake.def_index );
						if ( glow >= 0 ) fx.glow_style = glow;
						if ( shader >= 0 ) fx.shader = shader;
						if ( style >= 0 ) fx.style = style;
						if ( trail >= 0 ) fx.trail = trail;
						settings::g_changer.skin_effects.set( 2, s_fake.def_index, fx );
						settings::g_changer.skin_effects.set( 3, s_fake.def_index, fx );
					}
				}
			}
			if ( s_editor_def > 0 && s_editor_popup )
			{
				if ( !std::exchange( s_popup_opened, true ) )
				{
					const auto anchor = xui::rect{ content_x, body_y - 8.0f, 380.0f, 2.0f };
					xui::overlays::add( std::make_unique<rendering::inventory_popup>( xui::fnv1a( "inventory_edit_popup" ), anchor, "Customize", 380.0f, 572.0f,
						[ ]( const xui::rect& area ) -> bool { detail::draw_skin_editor( area, &s_fake, 1.0f ); return false; },
						[ ] { return true; }, settings::g_misc.menu_scale.value, true ) );
				}
				return;
			}
			if ( s_editor_def > 0 )
			{
				// mesmo miolo do popup Customize (380 x 572 menos o titulo)
				detail::draw_skin_editor( xui::rect{ content_x, body_y, std::min( content_w, 364.0f ), std::min( body_h, 522.0f ) }, &s_fake, 1.0f );
				return;
			}
		}
		// teste: AMPHS_PREVIEW_PAINT=<def>:<kit> abre o editor de desenho (paint_editor.hpp) direto
		{
			static int s_paint_def{ -2 }, s_paint_kit{};
			if ( s_paint_def == -2 )
			{
				char buf[ 32 ]{};
				int def{ -1 }, kit{ 1 };
				if ( GetEnvironmentVariableA( "AMPHS_PREVIEW_PAINT", buf, sizeof( buf ) ) > 0 )
					std::sscanf( buf, "%d:%d", &def, &kit );
				s_paint_def = def;
				s_paint_kit = kit;
			}
			if ( s_paint_def > 0 )
			{
				rendering::paint_editor::open_args args{};
				args.def = static_cast< std::int16_t >( std::exchange( s_paint_def, -1 ) );
				args.kit = s_paint_kit;
				args.title = "AK-47 | Neon Rider";
				rendering::paint_editor::open( std::move( args ) );
			}
		}
		// teste: AMPHS_PREVIEW_STICKERS=<def>:<slot>:<aba>[:<pre>] abre o popup Stickers com o codigo real
		// do sticker_ui (abas, My images, card do slot). aba 0 Game stickers, 1 My images; pre=1 poe a 1a
		// imagem da pasta no slot (o card aparece).
		{
			static int s_def{ -2 }, s_slot{}, s_tab{ 1 }, s_pre{};
			static bool s_opened{};
			if ( s_def == -2 )
			{
				char buf[ 48 ]{};
				int def{ -1 }, slot{ 0 }, tab{ 1 }, pre{ 0 };
				if ( GetEnvironmentVariableA( "AMPHS_PREVIEW_STICKERS", buf, sizeof( buf ) ) > 0 )
					std::sscanf( buf, "%d:%d:%d:%d", &def, &slot, &tab, &pre );
				s_def = def;
				s_slot = std::clamp( slot, 0, static_cast< int >( settings::changer::k_sticker_slots ) - 1 );
				s_tab = tab == 0 ? 0 : 1;
				s_pre = pre;
			}
			if ( s_def > 0 )
			{
				if ( !std::exchange( s_opened, true ) )
				{
					const auto anchor = xui::rect{ content_x, body_y - 8.0f, 480.0f, 2.0f };
					xui::overlays::add( std::make_unique<rendering::inventory_popup>( xui::fnv1a( "inventory_edit_popup" ), anchor, "Stickers", 480.0f, 520.0f,
						[ query = std::string{}, tab = s_tab ]( const xui::rect& area ) mutable -> bool
						{
							namespace ui = detail::sticker_ui;
							const auto def = static_cast< std::int16_t >( s_def );
							if ( std::exchange( s_pre, 0 ) == 1 )
							{
								features::changer::sticker_images::refresh( true );
								if ( const auto images = features::changer::sticker_images::list( ); !images.empty( ) )
									ui::apply_to_slot( def, s_slot, images.front( ).id );
							}
							ui::tabs( { area.x, area.y, area.w, ui::k_tabs_h }, tab );
							const auto top = ui::k_tabs_h + ui::k_gap;
							const auto used = ui::slot_card( { area.x, area.y + top, area.w, area.h - top }, def, s_slot );
							if ( tab == 1 ) ui::my_images( { area.x, area.y + top, area.w, area.h - top - used }, def, s_slot, query );
							return false;
						},
						[ ] { return true; }, settings::g_misc.menu_scale.value ) );
				}
				return;
			}
		}
		// teste: AMPHS_PREVIEW_MODEL_GRID=<pasta csgo>[|knife] desenha a grade de
		// modelos custom com o scan real da pasta (o preview nao tem econ: faca
		// agrupa pela pasta do modelo stock herdado, arma = so AK por pack)
		{
			namespace wm = features::changer::weapon_model;
			static int s_mode{ -1 };
			static std::vector<detail::model_section> s_sections{};
			if ( s_mode == -1 )
			{
				s_mode = 0;
				char buf[ 512 ]{};
				if ( GetEnvironmentVariableA( "AMPHS_PREVIEW_MODEL_GRID", buf, sizeof( buf ) ) > 0 )
				{
					std::string arg{ buf };
					const auto knife = arg.ends_with( "|knife" );
					if ( knife ) arg.resize( arg.size( ) - 6 );
					features::changer::player_model::g_csgo_root = arg;
					wm::scan( );
					s_mode = knife ? 2 : 1;

					const auto ak = wm::key_for( "weapons/models/ak47/weapon_rif_ak47.vmdl" );
					std::unordered_map<std::string, std::size_t> by_key{};
					for ( const auto& m : wm::g_models )
					{
						std::string title{};
						if ( knife )
						{
							const auto tokens = wm::stock_tokens( m.base_model );
							if ( m.base_model.find( "/knife" ) == std::string::npos || tokens.size( ) < 2 ) continue;
							title = tokens[ 1 ];
						}
						else
						{
							if ( !wm::fits( m, ak ) ) continue;
							title = m.pack;
						}
						const auto [it, fresh] = by_key.try_emplace( title, s_sections.size( ) );
						if ( fresh ) s_sections.push_back( { title, {} } );
						s_sections[ it->second ].items.push_back( &m );
					}
				}
			}
			if ( s_mode > 0 )
			{
				const auto w = std::min( content_w, 720.0f );
				xui::layout::set_cursor( content_x - wx, body_y - wy );
				if ( xui::begin_column( "##preview_model_grid", w, body_h ) )
				{
					const auto* win = xui::layout::current_window( );
					detail::draw_model_sections( w, s_sections, 2,
						[ & ]( int i, const xui::rect& card )
						{
							return detail::draw_weapon_model_tile( card, win->bounds, i == 0 ? "Stock" : "Rescan folders", nullptr, 0, 0,
								i == 0 ? "stock" : "rescan", i == 0, false, 1.0f );
						},
						[ & ]( const wm::entry& m ) { return std::pair{ m.name == "beast / bone", m.name == "gaiya" }; },
						1.0f );
					xui::end_column( );
				}
				return;
			}
		}
#endif

		const auto dt = xdraw::delta_time( );
		const auto fade_target = ( detail::skins_ui.current == detail::skins_ui.target ) ? 1.0f : 0.0f;
		detail::skins_ui.fade += ( fade_target - detail::skins_ui.fade ) * std::min( 14.0f * dt, 1.0f );

		if ( detail::skins_ui.fade < 0.05f && detail::skins_ui.current != detail::skins_ui.target )
		{
			detail::skins_ui.current = detail::skins_ui.target;
			detail::skins_ui.fade = 0.0f;
		}

		const bool editing = detail::skins_ui.current != detail::skins_page::grid &&
			detail::skins_ui.current != detail::skins_page::equipment_picker;
		if (detail::editor_active && (!editing || detail::editor_team != detail::active_loadout_team())) {
			xui::overlays::close_all();
			detail::cosmetic_draft.active = false;
			detail::editor_active = false;
			detail::editor_skins.clear();
			detail::loadout_ui.selected_def = 0;
		}
		if (editing && !detail::editor_active) {
			detail::editor_team = detail::active_loadout_team();
			detail::editor_skins = settings::g_changer.skins.for_team(detail::editor_team);
			detail::editor_agent = detail::editor_team == 3 ? settings::g_changer.agents.ct_def : settings::g_changer.agents.t_def;
			if (!detail::editor_agent && detail::game_loadout.valid)
				detail::editor_agent = detail::game_loadout.for_team(detail::editor_team)[15].def;
			detail::editor_active = true;
		}

		const auto fade_alpha = xui::ease::out_cubic( std::clamp( detail::skins_ui.fade, 0.0f, 1.0f ) );

		xui::layout::set_cursor( content_x - wx, body_y - wy );

        if (detail::skins_ui.current == detail::skins_page::equipment_picker) {
            detail::draw_equipment_page(content_x, body_y, content_w, body_h, wx, wy, fade_alpha);
            return;
        }

		if ( detail::skins_ui.current == detail::skins_page::agent_picker )
		{
			detail::draw_agent_modal( content_x, body_y, content_w, body_h, wx, wy, fade_alpha );
			return;
		}

		if ( detail::skins_ui.current == detail::skins_page::sticker_browser
			|| detail::skins_ui.current == detail::skins_page::keychain_browser )
		{
			detail::draw_cosmetic_page(
				detail::skins_ui.current == detail::skins_page::sticker_browser,
				content_x, body_y, content_w, body_h, wx, wy, fade_alpha );
			return;
		}

		if ( detail::skins_ui.current == detail::skins_page::grid )
		{
			// Sem sub-aba: a pagina inicial e a unica raiz. A escolha de agente
			// virou tela propria (clicar no personagem), e os alvos custom de
			// inimigo/aliado vivem em Visuals > players, onde ja estavam.
			detail::draw_loadout_page( content_x, body_y, content_w, body_h, wx, wy, fade_alpha );
		}
		else
		{
			// ⚠️ O criterio e o browsing_def, NAO o browsing_agent_team. O
			// request_page( grid ) zera o browsing_agent_team no mesmo frame do
			// clique, mas o fade ainda desenha a pagina ANTIGA por ~0,2 s — com o
			// criterio no agent_team, o "back" do modelo custom caia no modal de
			// arma com def 0, que nao desenha nada. Era a tela preta ao voltar.
			// browsing_def sobrevive a transicao: so muda em request_page(browser).
			if ( detail::skins_ui.browsing_def != 0 )
			{
				detail::draw_skin_modal( content_x, body_y, content_w, body_h, wx, wy, fade_alpha );
				return;
			}

			if ( detail::skins_ui.browsing_agent_team < 0 )
			{
				detail::draw_custom_agent_browser( content_x, body_y, content_w, body_h, wx, wy, fade_alpha );
				return;
			}

			if ( !xui::begin_child( "##skins_browser", content_w, body_h, true ) )
			{
				return;
			}

			const auto win = xui::layout::current_window( );
			const auto inner_w = win->bounds.w - s.window_pad_x * 2.0f;

			const auto total_gap = ( detail::k_columns - 1 ) * detail::k_card_gap;
			const auto card_w = std::floor( ( inner_w - total_gap ) / static_cast< float >( detail::k_columns ) );
			const auto card_h = std::floor( card_w * ( detail::k_card_h_ref / detail::k_card_w_ref ) );

			const auto grid_w = card_w * detail::k_columns + total_gap;
			const auto offset_x = std::max( 0.0f, ( inner_w - grid_w ) * 0.5f );

			constexpr auto bar_h{ 26.0f };
			const auto bar_x = win->bounds.x + s.window_pad_x;
			const auto bar_y = win->bounds.y + s.window_pad_y - win->scroll_y;

			const auto back_w{ 60.0f };
			const auto back_rect = xui::rect{ bar_x, bar_y, back_w, bar_h };
			const auto back_hovered = !xui::ctx( ).overlay_blocking( ) && input.in_rect( back_rect );
			const auto back_hover = back_hovered ? 1.0f : 0.0f;

			if ( back_hovered && input.mouse_clicked )
			{
				detail::request_page( detail::skins_page::grid );
				detail::skins_ui.search_buf.clear( );
			}

			auto back_bg = xui::lerp( s.button_bg, s.button_hovered, back_hover );
			back_bg.a = static_cast< std::uint8_t >( back_bg.a * fade_alpha );
			dl.rect_filled( back_rect.x, back_rect.y, back_rect.w, back_rect.h, back_bg, xdraw::corner_radius{ s.button_rounding } );

			const auto [bw, bh] = xdraw::measure_text( "back" );
			auto back_text = xui::lerp( s.text_dim, s.text, back_hover );
			back_text.a = static_cast< std::uint8_t >( back_text.a * fade_alpha );
			dl.text( back_rect.x + ( back_rect.w - bw ) * 0.5f, back_rect.y + ( back_rect.h - bh ) * 0.5f, "back", back_text );

			// capsula no fim da barra de search: abre o popup de config da arma
			// browseada (mesmo do botao-direito nos cards ja skined). So aparece
			// no browser de armas — nao faz sentido no browser custom/agents
			const auto show_settings_cap = ( detail::skins_ui.browsing_agent_team == 0 && detail::skins_ui.browsing_def != 0 );
			constexpr auto cap_w{ 22.0f };
			constexpr auto cap_h{ 12.0f };
			const auto cap_gap{ 8.0f };

			const auto search_x = back_rect.right( ) + 6.0f;
			const auto search_max_right = show_settings_cap
				? ( win->bounds.right( ) - s.window_pad_x - cap_w - cap_gap )
				: ( win->bounds.right( ) - s.window_pad_x );
			const auto search_w = std::max( 40.0f, search_max_right - search_x );

			xui::layout::set_cursor( search_x - win->bounds.x, bar_y - win->bounds.y );
			xui::text_input( "##skin_search", detail::skins_ui.search_buf, 64, "search...", search_w );

			// capsula do popup — so aparece no browser de armas (skip pra custom/agents)
			if ( show_settings_cap )
			{
			const auto cap_hit_w{ 22.0f };
			const auto cap_hit_h{ 22.0f };
			const auto cap_hit_x = std::floor( win->bounds.right( ) - s.window_pad_x - cap_hit_w );
			const auto cap_hit_y = std::floor( bar_y + ( bar_h - cap_hit_h ) * 0.5f );
			const auto cap_hit = xui::rect{ cap_hit_x, cap_hit_y, cap_hit_w, cap_hit_h };

			const auto ctx_id = xui::fnv1a( "skin_ctx_header" ) ^ static_cast< std::uintptr_t >( detail::skins_ui.browsing_def );
			const auto is_ctx_open = xui::overlays::is_open( ctx_id );

			const auto can_click_cap = !xui::ctx( ).overlay_blocking( ) || is_ctx_open;
			const auto cap_hovered = can_click_cap && input.in_rect( cap_hit );

			const auto hover_anim = xui::anim::lerp( ctx_id + 1, cap_hovered ? 1.0f : 0.0f, 12.0f );
			const auto open_anim = xui::anim::lerp( ctx_id + 2, is_ctx_open ? 1.0f : 0.0f, 10.0f );
			const auto press = std::max( hover_anim, open_anim );

			xdraw::color cap_bg = s.text.alpha( 16 );
			if ( open_anim > 0.5f )
			{
				cap_bg = s.accent;
				cap_bg.a = 97;
			}
			else if ( press > 0.01f )
			{
				cap_bg = s.accent;
				cap_bg.a = static_cast< std::uint8_t >( 16.0f + 40.0f * press );
			}
			cap_bg.a = static_cast< std::uint8_t >( cap_bg.a * fade_alpha );

			const auto cap_x = std::floor( cap_hit.x + ( cap_hit_w - cap_w ) * 0.5f );
			const auto cap_y = std::floor( cap_hit.y + ( cap_hit_h - cap_h ) * 0.5f );
			const auto cap_r = cap_h * 0.5f;

			dl.rect_filled( cap_x, cap_y, cap_w, cap_h, cap_bg, xdraw::corner_radius{ cap_r } );

			auto glyph = ( open_anim > 0.5f )
				? s.checkbox_mark_icon
				: xui::lerp( s.text_dim, s.text, press );
			glyph.a = static_cast< std::uint8_t >( glyph.a * fade_alpha );

			auto half = glyph;
			half.a = static_cast< std::uint8_t >( ( 52.0f + 58.0f * press ) * fade_alpha );

			const auto sep_x = open_anim * 2.4f;
			const auto sep_y = open_anim * 1.4f;

			if ( sep_x < 0.05f && sep_y < 0.05f )
			{
				dl.push_clip( cap_x, cap_y, cap_w * 0.5f, cap_h );
				dl.rect_filled( cap_x, cap_y, cap_w, cap_h, half, xdraw::corner_radius{ cap_r } );
				dl.pop_clip( );

				dl.rect( cap_x, cap_y, cap_w, cap_h, glyph, xdraw::corner_radius{ cap_r }, 1.35f );
				dl.line( cap_x + cap_w * 0.5f, cap_y + 2.0f, cap_x + cap_w * 0.5f, cap_y + cap_h - 2.0f, glyph, 1.2f );
				dl.line( cap_x + 3.0f, cap_y + 3.0f, cap_x + 5.4f, cap_y + 3.0f, glyph, 1.0f );
			}
			else
			{
				{
					const auto dx = -sep_x;
					const auto dy = +sep_y;
					dl.push_clip( cap_x + dx, cap_y + dy, cap_w * 0.5f, cap_h );
					dl.rect_filled( cap_x + dx, cap_y + dy, cap_w, cap_h, half, xdraw::corner_radius{ cap_r } );
					dl.rect( cap_x + dx, cap_y + dy, cap_w, cap_h, glyph, xdraw::corner_radius{ cap_r }, 1.35f );
					dl.pop_clip( );
				}
				{
					const auto dx = +sep_x;
					const auto dy = -sep_y;
					dl.push_clip( cap_x + cap_w * 0.5f + dx, cap_y + dy, cap_w * 0.5f + 1.0f, cap_h );
					dl.rect( cap_x + dx, cap_y + dy, cap_w, cap_h, glyph, xdraw::corner_radius{ cap_r }, 1.35f );
					dl.pop_clip( );
				}
			}

			if ( cap_hovered && input.mouse_clicked )
			{
				if ( is_ctx_open )
				{
					xui::overlays::close( ctx_id );
				}
				else
				{
					const auto weapon_def = econ.find_def( detail::skins_ui.browsing_def );
					const auto applied_it2 = detail::skin_map( ).find( detail::skins_ui.browsing_def );

					std::string weapon_name = weapon_def ? weapon_def->localized_name : std::string{};
					std::string skin_name{};
					if ( applied_it2 != detail::skin_map( ).end( ) )
					{
						for ( const auto& p : econ.paint_kits( ) )
						{
							if ( p.id == applied_it2->second.paint_kit_id )
							{
								skin_name = p.localized_name;
								break;
							}
						}
					}

					xui::overlays::add( std::make_unique<detail::skin_context_overlay>( ctx_id, cap_hit, detail::skins_ui.browsing_def, std::move( weapon_name ), std::move( skin_name ) ) );
				}
			}
			} // if ( show_settings_cap )

			const auto grid_top_y = bar_y + bar_h + 12.0f;
			const auto base_x = win->bounds.x + s.window_pad_x + offset_x;

			if ( detail::skins_ui.browsing_agent_team != 0 )
			{
				std::string search_lower = detail::skins_ui.search_buf;
				for ( auto& c : search_lower )
				{
					c = static_cast< char >( std::tolower( c ) );
				}

				std::vector<const features::changer::econ_item_system::item_def*> agent_items;
				for ( const auto* a : econ.agents( ) )
				{
					const auto agent_team = a->team( );
					if ( agent_team != 0 && agent_team != detail::skins_ui.browsing_agent_team )
					{
						continue;
					}

					if ( !search_lower.empty( ) )
					{
						std::string n = a->localized_name;
						for ( auto& c : n )
						{
							c = static_cast< char >( std::tolower( c ) );
						}

						if ( n.find( search_lower ) == std::string::npos )
						{
							continue;
						}
					}

					agent_items.push_back( a );
				}

				const auto rows = ( static_cast< int >( agent_items.size( ) ) + detail::k_columns - 1 ) / detail::k_columns;
				const auto grid_h = rows * card_h + ( rows > 0 ? ( rows - 1 ) * detail::k_card_gap : 0.0f );

				xui::layout::set_cursor( s.window_pad_x, s.window_pad_y );
				xui::layout::item( inner_w, ( bar_h + 12.0f ) + grid_h );

				const auto& sel = settings::g_changer.agents;
				const auto current_agent = ( detail::skins_ui.browsing_agent_team == 3 ) ? sel.ct_def : sel.t_def;

				for ( auto i = 0; i < static_cast< int >( agent_items.size( ) ); ++i )
				{
					const auto col = i % detail::k_columns;
					const auto row = i / detail::k_columns;

					const auto cx = std::floor( base_x + col * ( card_w + detail::k_card_gap ) );
					const auto cy = std::floor( grid_top_y + row * ( card_h + detail::k_card_gap ) );

					if ( cy + card_h < win->bounds.y || cy > win->bounds.bottom( ) )
					{
						continue;
					}

					const auto card = xui::rect{ cx, cy, card_w, card_h };
					detail::draw_agent_tile( card, agent_items[ i ], agent_items[ i ]->def_index == current_agent, fade_alpha );
				}

				win->content_h = ( s.window_pad_y + bar_h + 12.0f + grid_h ) - win->scroll_y;
				xui::end_child( );
				return;
			}

			const auto weapon = econ.find_def( detail::skins_ui.browsing_def );

			std::unordered_set<int> valid_kits;
			for ( const auto& skin : econ.skins( ) )
			{
				if ( skin.def_index == detail::skins_ui.browsing_def )
				{
					valid_kits.insert( skin.paint_kit_id );
				}
			}

			std::string search_lower = detail::skins_ui.search_buf;
			for ( auto& c : search_lower )
			{
				c = static_cast< char >( std::tolower( c ) );
			}

			std::vector<const features::changer::econ_item_system::paint_kit*> kits;
			kits.reserve( valid_kits.size( ) );

			for ( const auto& pk : econ.paint_kits( ) )
			{
				if ( valid_kits.find( pk.id ) == valid_kits.end( ) )
				{
					continue;
				}

				if ( !search_lower.empty( ) )
				{
					std::string n = pk.localized_name;
					for ( auto& c : n )
					{
						c = static_cast< char >( std::tolower( c ) );
					}

					if ( n.find( search_lower ) == std::string::npos )
					{
						continue;
					}
				}

				kits.push_back( &pk );
			}

			const auto rows = ( static_cast< int >( kits.size( ) ) + detail::k_columns - 1 ) / detail::k_columns;
			const auto grid_h = rows * card_h + ( rows > 0 ? ( rows - 1 ) * detail::k_card_gap : 0.0f );

			const auto reserved_h = ( bar_h + 12.0f ) + grid_h;
			xui::layout::set_cursor( s.window_pad_x, s.window_pad_y );
			xui::layout::item( inner_w, reserved_h );

			const auto applied_it = detail::skin_map( ).find( detail::skins_ui.browsing_def );
			const auto current_kit = detail::skin_view(detail::skins_ui.browsing_def).paint_kit_id;

			for ( auto i = 0; i < static_cast< int >( kits.size( ) ); ++i )
			{
				const auto col = i % detail::k_columns;
				const auto row = i / detail::k_columns;

				const auto cx = std::floor( base_x + col * ( card_w + detail::k_card_gap ) );
				const auto cy = std::floor( grid_top_y + row * ( card_h + detail::k_card_gap ) );

				if ( cy + card_h < win->bounds.y || cy > win->bounds.bottom( ) )
				{
					continue;
				}

				const auto card = xui::rect{ cx, cy, card_w, card_h };
				detail::draw_skin_tile( card, kits[ i ], weapon, current_kit, fade_alpha );
			}

			const auto total_content_h = s.window_pad_y + bar_h + 12.0f + grid_h;
			win->content_h = total_content_h - win->scroll_y;

			xui::end_child( );

			// O browser de paint kit e a mesma sessao de preview: sem renovar aqui,
			// o painel Panorama expirava no meio da escolha e voltava vazio.
			if ( detail::skins_ui.browsing_def != 0 )
			{
				detail::loadout_ui.selected_def = detail::skins_ui.browsing_def;
			}

			detail::submit_preview( );
		}
	}

} // namespace rendering
