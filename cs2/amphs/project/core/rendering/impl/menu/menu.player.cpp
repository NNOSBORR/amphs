#include <pch/pch.hpp>
#include <core/settings.hpp>
#include <core/features/changer/player_model.hpp>
#include <core/features/features.hpp>
#include <core/features/preview/preview.hpp>
#include <core/features/preview/comparison_view.hpp>
#include <core/features/esp/player_label.hpp>
#include <core/features/esp/skeleton_style.hpp>
#include <core/features/esp/player_flags.hpp>
#include <core/features/esp/item_tags.hpp>
#include <core/features/esp/readiness_bar.hpp>
#include <core/features/esp/esp_blocks.hpp>
#include <core/features/esp/oof_shapes.hpp>
#include <core/features/esp/aura.hpp>
#include <utilities/session/session.hpp>
#include <core/systems/material_presets.hpp>

#include "../../rendering.hpp"
#include "chams_material_picker.hpp"
#include "chams_material_list.hpp"

namespace rendering {

	namespace detail {
		float preview_splits[2]{0.5f, 0.5f};

		constexpr auto& k_cham_material_names = chams_list::k_names;
		constexpr auto& k_cham_material_ids = chams_list::k_ids;
		static_assert( std::size( k_cham_material_names ) == std::size( k_cham_material_ids ) );
		constexpr auto k_cham_material_count = static_cast< int >( std::size( k_cham_material_names ) );

		// Popup de chams: estaticos embutidos em "material" e, separado, a secao
		// "animated / custom" com o pack e os presets do usuario
		// (chams_material_picker.hpp).
		inline static void draw_material_combo( settings::esp::chams_layer& layer )
		{
			const std::vector<const char*> names( k_cham_material_names, k_cham_material_names + k_cham_material_count );
			const std::vector<settings::esp::cham_ids> ids( k_cham_material_ids, k_cham_material_ids + k_cham_material_count );
			chams_picker::draw( "material", layer.material.value, names, ids );
		}

		// Custom model por time (inimigo/aliado): combo com todos os .vmdl soltos
		// achados na maquina — mesmo scan do browser da aba skins. O int do combo
		// vive em static storage pelo mesmo motivo do draw_material_combo.
		inline static void draw_model_override( const char* label, const char* popup_id, settings::esp::player::model_override& cfg )
		{
			namespace pm = features::changer::player_model;

			xui::checkbox( label, cfg.enabled );
			if ( !xui::begin_popup( popup_id, 260.0f ) )
			{
				return;
			}

			pm::scan_once( );

			std::lock_guard lock{ pm::g_models_mutex };

			static std::unordered_map<std::uintptr_t, int> storage{};

			const auto id = xui::make_id( "model" );
			auto& stored = storage[ id ];

			const auto model_count = static_cast< int >( pm::g_models.size( ) );

			if ( !xui::overlays::find( id ) )
			{
				// -1 = path configurado mas o pack sumiu do disco: mostra vazio sem
				// clobberar a config so por abrir o popup
				stored = cfg.path.value.empty( ) ? 0 : -1;
				for ( auto i = 0; i < model_count; ++i )
				{
					if ( pm::g_models[ i ].rel == cfg.path.value )
					{
						stored = i + 1;
						break;
					}
				}
			}

			std::vector<const char*> names{};
			names.reserve( model_count + 1 );
			names.push_back( "none" );
			for ( const auto& m : pm::g_models )
			{
				names.push_back( m.name.c_str( ) );
			}

			xui::combo( "model", stored, names.data( ), model_count + 1 );

			if ( stored == 0 )
			{
				cfg.path.value.clear( );
				cfg.name.value.clear( );
			}
			else if ( stored > 0 && stored <= model_count )
			{
				cfg.path.value = pm::g_models[ stored - 1 ].rel;
				cfg.name.value = pm::g_models[ stored - 1 ].name;
			}

			if ( xui::button( "rescan", 96.0f, 22.0f ) )
			{
				pm::g_scanned = false; // proximo scan_once revarre o disco
			}

			xui::end_popup( );
		}

		// Dissolve on death: liga/cor da borda por alvo; duracao, largura, escala
		// e "esconder depois" sao globais (settings m_chams.dissolve_*) e aparecem
		// no mesmo popup em cada subaba, como o ragdoll anti-gravity.
		inline static void draw_dissolve( const char* id_suffix, settings::esp::player::chams::dissolve_target& target )
		{
			auto& g = settings::g_esp.m_player.m_chams;
			char label_buf[ 64 ]{};
			char popup_id[ 64 ]{};

			std::snprintf( label_buf, sizeof( label_buf ), "dissolve on death##%s", id_suffix );
			std::snprintf( popup_id, sizeof( popup_id ), "##dissolve_%s", id_suffix );
			xui::checkbox( label_buf, target.enabled );
			if ( xui::begin_popup( popup_id, 220.0f ) )
			{
				std::snprintf( label_buf, sizeof( label_buf ), "edge color##dissolve_%s", id_suffix );
				xui::color_picker( label_buf, target.color );
				std::snprintf( label_buf, sizeof( label_buf ), "duration##dissolve_%s", id_suffix );
				xui::slider_float( label_buf, g.dissolve_duration, 0.5f, 5.0f, "%.1fs" );
				std::snprintf( label_buf, sizeof( label_buf ), "edge width##dissolve_%s", id_suffix );
				xui::slider_float( label_buf, g.dissolve_edge, 0.01f, 0.3f, "%.2f" );
				std::snprintf( label_buf, sizeof( label_buf ), "noise scale##dissolve_%s", id_suffix );
				xui::slider_float( label_buf, g.dissolve_scale, 0.5f, 8.0f, "%.1f" );
				xui::checkbox( "hide after dissolve", g.dissolve_hide );
				xui::end_popup( );
			}
		}

		// Popup do glow (engrenagem do checkbox "glow"). Estilo/espessura/velocidade/
		// strength sao globais: o mesmo PS desenha enemy/team/local num draw so
		// (esp/glow_outline). id_suffix separa o popup de cada aba.
		inline static void draw_glow_options( const char* id_suffix )
		{
			auto& g = settings::g_esp.m_player.m_glow;
			char popup_id[ 64 ]{};
			char label[ 64 ]{};
			std::snprintf( popup_id, sizeof( popup_id ), "##%s_popup", id_suffix );
			if ( !xui::begin_popup( popup_id, 220.0f ) )
				return;
			// ordem = settings glow.style / glow_outline.cpp (indice salvo na config)
			static const char* const k_glow_styles[ ]{ "outline", "glow", "saiyan", "kurama", "neon", "pulse", "electric", "rainbow", "dashed" };
			std::snprintf( label, sizeof( label ), "style##%s", id_suffix );
			xui::combo( label, g.style.value, k_glow_styles, static_cast< int >( std::size( k_glow_styles ) ) );
			const auto style = g.style.value;
			if ( style != 1 )
			{
				const bool aura = style == 2 || style == 3;
				std::snprintf( label, sizeof( label ), "%s##%s", aura ? "size" : "thickness", id_suffix );
				xui::slider_float( label, g.thickness.value, 1.0f, 8.0f, aura ? "%.1f" : "%.1f px" );
			}
			if ( style >= 2 && style != 4 )
			{
				std::snprintf( label, sizeof( label ), "speed##%s", id_suffix );
				xui::slider_float( label, g.speed.value, 0.0f, 3.0f, "%.2fx" );
			}
			std::snprintf( label, sizeof( label ), "strength##%s", id_suffix );
			xui::slider_float( label, g.strength, 0.1f, 10.0f, "%.2f" );
			xui::end_popup( );
		}

	} // namespace detail

	// ─── Visuals > Players (estilo neverlose, 2026-10-08) ───────────────────
	// Island (2026-11-10): [Enemies | Teammates | Local] no topo e 3 colunas —
	// card de ajustes, card do preview 3d (modelo com o ESP desenhado por cima)
	// e card do modelo; corpo estreito cai pra 2 (ajustes empilhados | preview).
	// Os elementos do ESP (caixa, barras, nome, arma, tags, flags) se ligam SO
	// pelo popup "ESP Items" (botao pessoa+ ao lado do seletor; chips no card
	// foram reprovados pelo dono em 11-10) e se ARRASTAM pra qualquer lado da
	// caixa no proprio preview; soltar em "Remove Item" desliga, clicar abre as
	// opcoes. O lado vai pra config (`side`/`position`) e o ESP do jogo desenha
	// com o mesmo layout (esp_layout.hpp / esp_blocks.hpp).

	namespace detail {

		namespace lay = features::esp::layout;
		using ov_t = settings::esp::player::overlay;

		enum esp_elem : int { e_box, e_skeleton, e_health, e_ammo, e_ready, e_name, e_weapon, e_tags, e_flags, e_count };

		constexpr const char* k_elem_titles[ e_count ]{ "Bounding Box", "Skeleton", "Health Bar", "Ammo Bar", "Readiness Bar", "Name", "Weapon", "Item Tags", "Info Flags" };
		constexpr const char* k_side_names[ ]{ "left", "top", "bottom", "right" };

		[[nodiscard]] inline bool draggable( int e ) { return e >= e_health && e <= e_flags; }

		[[nodiscard]] inline lay::side get_side( int e, const ov_t& ov )
		{
			switch ( e )
			{
			case e_health: return lay::to_side( ov.m_health_bar.position.value );
			case e_ammo: return lay::to_side( ov.m_ammo_bar.position.value );
			case e_ready: return lay::to_side( ov.m_readiness_bar.position.value );
			case e_name: return ov.m_name.side.value;
			case e_weapon: return ov.m_weapon.side.value;
			case e_tags: return ov.m_item_tags.side.value;
			case e_flags: return ov.m_info_flags.side.value;
			default: return lay::side::top;
			}
		}

		inline void set_side( int e, ov_t& ov, lay::side s )
		{
			switch ( e )
			{
			case e_health: ov.m_health_bar.position.value = static_cast< ov_t::health_bar::position_type >( s ); break;
			case e_ammo: ov.m_ammo_bar.position.value = static_cast< ov_t::ammo_bar::position_type >( s ); break;
			case e_ready: ov.m_readiness_bar.position.value = static_cast< ov_t::readiness_bar::position_type >( s ); break;
			case e_name: ov.m_name.side.value = s; break;
			case e_weapon: ov.m_weapon.side.value = s; break;
			case e_tags: ov.m_item_tags.side.value = s; break;
			case e_flags: ov.m_info_flags.side.value = s; break;
			default: break;
			}
		}

		// liga/desliga como o checkbox faria (armed/bind acompanham o valor)
		inline void set_setting( xui::setting& st, bool on )
		{
			st.value = on;
			st.armed = on;
			st.bind.active = on;
		}

		inline void remove_elem( int e, ov_t& ov )
		{
			switch ( e )
			{
			case e_box: set_setting( ov.m_box.enabled, false ); break;
			case e_skeleton: set_setting( ov.m_skeleton.enabled, false ); break;
			case e_health: set_setting( ov.m_health_bar.enabled, false ); break;
			case e_ammo: set_setting( ov.m_ammo_bar.enabled, false ); break;
			case e_ready: set_setting( ov.m_readiness_bar.enabled, false ); break;
			case e_name:
				set_setting( ov.m_name.enabled, false );
				set_setting( ov.m_avatar, false );
				set_setting( ov.m_cheater_warning, false );
				break;
			case e_weapon: set_setting( ov.m_weapon.enabled, false ); break;
			case e_tags: set_setting( ov.m_item_tags.enabled, false ); break;
			case e_flags: set_setting( ov.m_info_flags.enabled, false ); break;
			default: break;
			}
		}

		inline void side_combo( const char* label, int e, ov_t& ov )
		{
			static std::unordered_map<std::uintptr_t, int> storage{};
			const auto id = xui::make_id( label );
			auto& v = storage[ id ];
			if ( !xui::overlays::find( id ) )
			{
				v = static_cast< int >( get_side( e, ov ) );
			}
			if ( xui::combo( label, v, k_side_names, 4 ) && v >= 0 && v < 4 )
			{
				set_side( e, ov, static_cast< lay::side >( v ) );
			}
		}

		// Opcoes de um elemento (popup aberto pelo chip ou pelo preview). Mesmo
		// conteudo dos popups antigos da coluna ESP.
		inline void draw_elem_options( int e, ov_t& ov, ID3D11ShaderResourceView* )
		{
			switch ( e )
			{
			case e_box:
			{
				xui::checkbox( "enabled##box", ov.m_box.enabled );
				xui::color_picker( "visible color##box", ov.m_box.visible_color );
				xui::color_picker( "invisible color##box", ov.m_box.occluded_color );
				xui::layout::separator( );
				constexpr const char* box_styles[ ]{ "full", "cornered" };
				xui::combo( "style##box", ov.m_box.style.value, box_styles, 2 );
				xui::checkbox( "fill##box", ov.m_box.fill );
				xui::checkbox( "outline##box", ov.m_box.outline );
				xui::slider_float( "corner length##box", ov.m_box.corner_length, 2.0f, 20.0f, "%.0f" );
				break;
			}
			case e_skeleton:
			{
				xui::checkbox( "enabled##skel", ov.m_skeleton.enabled );
				xui::color_picker( "visible color##skel", ov.m_skeleton.visible_color );
				xui::color_picker( "invisible color##skel", ov.m_skeleton.occluded_color );
				xui::layout::separator( );
				constexpr const char* skel_modes[ ]{ "normal", "backtrack" };
				xui::combo( "mode##skel", ov.m_skeleton.type.value, skel_modes, 2 );
				xui::slider_float( "thickness##skel", ov.m_skeleton.thickness, 0.5f, 4.0f, "%.1f" );
				break;
			}
			case e_health:
			{
				xui::checkbox( "enabled##hp", ov.m_health_bar.enabled );
				side_combo( "position##hp", e, ov );
				xui::checkbox( "outline##hp", ov.m_health_bar.outline_setting );
				xui::checkbox( "gradient##hp", ov.m_health_bar.gradient );
				xui::checkbox( "show value##hp", ov.m_health_bar.show_value );
				xui::checkbox( "glow##hp", ov.m_health_bar.glow );
				xui::color_picker( "full color##hp", ov.m_health_bar.full_color );
				xui::color_picker( "low color##hp", ov.m_health_bar.low_color );
				xui::color_picker( "background##hp", ov.m_health_bar.background_color );
				xui::color_picker( "outline color##hp", ov.m_health_bar.outline_color );
				xui::color_picker( "text color##hp", ov.m_health_bar.text_color );
				xui::color_picker( "glow color##hp", ov.m_health_bar.glow_color );
				xui::slider_float( "glow strength##hp", ov.m_health_bar.glow_strength, 0.1f, 1.0f, "%.2f" );
				break;
			}
			case e_ammo:
			{
				xui::checkbox( "enabled##ammo", ov.m_ammo_bar.enabled );
				side_combo( "position##ammo", e, ov );
				xui::checkbox( "outline##ammo", ov.m_ammo_bar.outline_setting );
				xui::checkbox( "gradient##ammo", ov.m_ammo_bar.gradient );
				xui::checkbox( "show value##ammo", ov.m_ammo_bar.show_value );
				xui::checkbox( "glow##ammo", ov.m_ammo_bar.glow );
				xui::color_picker( "full color##ammo", ov.m_ammo_bar.full_color );
				xui::color_picker( "low color##ammo", ov.m_ammo_bar.low_color );
				xui::color_picker( "background##ammo", ov.m_ammo_bar.background_color );
				xui::color_picker( "outline color##ammo", ov.m_ammo_bar.outline_color );
				xui::color_picker( "text color##ammo", ov.m_ammo_bar.text_color );
				xui::color_picker( "glow color##ammo", ov.m_ammo_bar.glow_color );
				xui::slider_float( "glow strength##ammo", ov.m_ammo_bar.glow_strength, 0.1f, 1.0f, "%.2f" );
				break;
			}
			case e_ready:
			{
				xui::checkbox( "enabled##ready", ov.m_readiness_bar.enabled );
				side_combo( "position##ready", e, ov );
				xui::checkbox( "outline##ready", ov.m_readiness_bar.outline_setting );
				xui::color_picker( "color##ready", ov.m_readiness_bar.color );
				xui::color_picker( "background##ready", ov.m_readiness_bar.background_color );
				xui::color_picker( "outline color##ready", ov.m_readiness_bar.outline_color );
				break;
			}
			case e_name:
			{
				xui::checkbox( "name##name", ov.m_name.enabled );
				xui::inline_color( "##name_color", ov.m_name.color );
				xui::checkbox( "avatar##name", ov.m_avatar );
				xui::checkbox( "cheater warning##name", ov.m_cheater_warning );
				xui::inline_color( "##cheater_warning_color", ov.m_cheater_warning_color );
				side_combo( "side##name", e, ov );
				break;
			}
			case e_weapon:
			{
				xui::checkbox( "enabled##wep", ov.m_weapon.enabled );
				constexpr const char* display_types[ ]{ "text", "icon", "text + icon" };
				xui::combo( "display##wep", ov.m_weapon.display.value, display_types, 3 );
				side_combo( "side##wep", e, ov );
				xui::color_picker( "text color##wep", ov.m_weapon.text_color );
				xui::color_picker( "icon color##wep", ov.m_weapon.icon_color );
				break;
			}
			case e_tags:
			{
				xui::checkbox( "enabled##itags", ov.m_item_tags.enabled );
				constexpr const char* tag_names[ ]{ "bomb", "kit", "zeus", "grenades" };
				static_assert( std::size( tag_names ) == ov_t::item_tags::count );
				xui::multicombo( "tags##itags", ov.m_item_tags.tags.values, tag_names, ov_t::item_tags::count );
				constexpr const char* display_types[ ]{ "icon", "text", "icon + text" };
				xui::combo( "display##itags", ov.m_item_tags.display.value, display_types, 3 );
				side_combo( "side##itags", e, ov );
				xui::color_picker( "bomb##itags", ov.m_item_tags.bomb_color );
				xui::color_picker( "kit##itags", ov.m_item_tags.kit_color );
				xui::color_picker( "zeus##itags", ov.m_item_tags.taser_color );
				xui::color_picker( "grenades##itags", ov.m_item_tags.grenade_color );
				break;
			}
			case e_flags:
			{
				xui::checkbox( "enabled##flags", ov.m_info_flags.enabled );
				constexpr const char* flag_names[ ]{ "money", "armor", "kit", "scoped", "defusing", "flashed", "ping", "distance", "reloading", "spotted", "hostage" };
				static_assert( std::size( flag_names ) == ov_t::info_flags::count );
				xui::multicombo( "flags##mc", ov.m_info_flags.flags.values, flag_names, ov_t::info_flags::count );
				side_combo( "side##flags", e, ov );
				xui::color_picker( "money##flags", ov.m_info_flags.money_color );
				xui::color_picker( "armor##flags", ov.m_info_flags.armor_color );
				xui::color_picker( "kit##flags", ov.m_info_flags.kit_color );
				xui::color_picker( "scoped##flags", ov.m_info_flags.scoped_color );
				xui::color_picker( "defusing##flags", ov.m_info_flags.defusing_color );
				xui::color_picker( "flashed##flags", ov.m_info_flags.flashed_color );
				xui::color_picker( "distance##flags", ov.m_info_flags.distance_color );
				xui::color_picker( "reloading##flags", ov.m_info_flags.reloading_color );
				xui::color_picker( "spotted##flags", ov.m_info_flags.spotted_color );
				xui::color_picker( "hostage##flags", ov.m_info_flags.hostage_color );
				break;
			}
			default: break;
			}
		}

		// Popup "ESP Items" (o icone de pessoa+ do neverlose): chips por secao.
		// Devolve o elemento clicado com o botao direito (opcoes), -1 nenhum.
		inline int draw_esp_items( ov_t& ov, xui::rect& clicked_rect )
		{
			auto result{ -1 };
			const auto dim = xui::ctx( ).style.text_dim;

			// Main ──────────────────────────────────────────────────────────
			xui::text( "Main", dim );
			const xui::chip main_chips[ ]
			{
				{ "bounding box", &ov.m_box.enabled.value },
				{ "skeleton", &ov.m_skeleton.enabled.value },
				{ "name", &ov.m_name.enabled.value },
				{ "avatar", &ov.m_avatar.value },
				{ "health bar", &ov.m_health_bar.enabled.value },
				{ "ammo bar", &ov.m_ammo_bar.enabled.value },
				{ "readiness", &ov.m_readiness_bar.enabled.value },
				{ "weapon", &ov.m_weapon.enabled.value },
				{ "cheater", &ov.m_cheater_warning.value },
			};
			static constexpr int k_main_elem[ ]{ e_box, e_skeleton, e_name, e_name, e_health, e_ammo, e_ready, e_weapon, e_name };
			xui::setting* main_settings[ ]{ &ov.m_box.enabled, &ov.m_skeleton.enabled, &ov.m_name.enabled, &ov.m_avatar, &ov.m_health_bar.enabled,
				&ov.m_ammo_bar.enabled, &ov.m_readiness_bar.enabled, &ov.m_weapon.enabled, &ov.m_cheater_warning };
			bool before[ std::size( main_settings ) ]{};
			for ( std::size_t i = 0; i < std::size( main_settings ); ++i ) before[ i ] = main_settings[ i ]->value;
			if ( const auto i = xui::chips( "##chips_main", main_chips, &clicked_rect ); i >= 0 )
			{
				result = k_main_elem[ i ];
			}
			// chip so mexe no .value: armed/bind acompanham como no checkbox
			for ( std::size_t i = 0; i < std::size( main_settings ); ++i )
			{
				if ( main_settings[ i ]->value != before[ i ] )
				{
					set_setting( *main_settings[ i ], main_settings[ i ]->value );
				}
			}

			// Flags ─────────────────────────────────────────────────────────
			xui::text( "Flags", dim );
			constexpr const char* flag_labels[ ]{ "money", "armor", "kit", "scoped", "defusing", "flashed", "ping", "distance", "reload", "spotted", "hostage" };
			std::array<xui::chip, ov_t::info_flags::count> flag_chips{};
			for ( int i = 0; i < ov_t::info_flags::count; ++i )
			{
				flag_chips[ i ] = { flag_labels[ i ], &ov.m_info_flags.flags.values[ i ] };
			}
			if ( xui::chips( "##chips_flags", flag_chips, &clicked_rect ) >= 0 )
			{
				result = e_flags;
			}
			{
				auto any{ false };
				for ( int i = 0; i < ov_t::info_flags::count; ++i ) any |= ov.m_info_flags.flags.values[ i ];
				if ( any != ov.m_info_flags.enabled.value ) set_setting( ov.m_info_flags.enabled, any );
			}

			// Item tags ─────────────────────────────────────────────────────
			xui::text( "Items", dim );
			constexpr const char* tag_labels[ ]{ "bomb", "kit", "zeus", "grenades" };
			std::array<xui::chip, ov_t::item_tags::count> tag_chips{};
			for ( int i = 0; i < ov_t::item_tags::count; ++i )
			{
				tag_chips[ i ] = { tag_labels[ i ], &ov.m_item_tags.tags.values[ i ] };
			}
			if ( xui::chips( "##chips_tags", tag_chips, &clicked_rect ) >= 0 )
			{
				result = e_tags;
			}
			{
				auto any{ false };
				for ( int i = 0; i < ov_t::item_tags::count; ++i ) any |= ov.m_item_tags.tags.values[ i ];
				if ( any != ov.m_item_tags.enabled.value ) set_setting( ov.m_item_tags.enabled, any );
			}

			xui::text( "Right click an item for its options", dim.alpha( 140 ) );
			return result;
		}

		// estado do preview (so a thread de render toca)
		struct preview_ui
		{
			int drag_elem{ -1 };
			bool dragging{};
			float start_x{}, start_y{};
			int opts_elem{ -1 };
			xui::rect opts_anchor{};
			xui::rect items_anchor{};
		};
		inline preview_ui g_pv{};
		inline constexpr auto k_drag_id = xui::fnv1a( "##players_preview_drag" );

		// icone "pessoa +" (ESP Items); sem o "+" e a pessoa simples
		inline void draw_person( xdraw::draw_list& dl, float cx, float cy, xdraw::color col, bool plus )
		{
			const auto px = plus ? cx - 2.0f : cx;
			dl.circle_filled( px, cy - 3.0f, 2.6f, col );
			dl.rect_filled( px - 4.5f, cy + 1.0f, 9.0f, 4.5f, col, xdraw::corner_radius{ 2.5f, 2.5f, 1.0f, 1.0f } );
			if ( plus )
			{
				dl.rect_filled( cx + 4.0f, cy - 2.5f, 5.0f, 1.2f, col );
				dl.rect_filled( cx + 5.9f, cy - 4.4f, 1.2f, 5.0f, col );
			}
		}

	} // namespace detail

	void menu::draw_players_preview( const xui::rect& area ) const
	{
		namespace lay = features::esp::layout;
		using namespace detail;

#ifdef AMPHS_PREVIEW
		// teste: AMPHS_PREVIEW_ESP_DEMO=1 liga caixa/barras/nome/arma/tags/flags no
		// 1o frame (o perfil em branco nasce tudo desligado e o preview ficaria vazio)
		{
			static bool s_demo_done{};
			char buf[ 8 ]{};
			if ( !s_demo_done && GetEnvironmentVariableA( "AMPHS_PREVIEW_ESP_DEMO", buf, sizeof( buf ) ) > 0 )
			{
				for ( auto& o : settings::g_esp.m_player.m_overlay )
				{
					o.m_box.enabled.value = o.m_health_bar.enabled.value = o.m_ammo_bar.enabled.value = true;
					o.m_name.enabled.value = o.m_weapon.enabled.value = o.m_item_tags.enabled.value = true;
					o.m_info_flags.enabled.value = o.m_skeleton.enabled.value = true;
				}
				auto& g = settings::g_esp.m_player.m_glow;
				g.enemy.enabled.value = g.team.enabled.value = true;
				g.enemy.color.value = xdraw::color{ 167, 162, 250, 255 };
			}
			s_demo_done = true;
		}
#endif

		const auto subtab = std::clamp( this->m_subtab, 0, 1 );
		auto& p = settings::g_esp.m_player;
		auto& ov = p.m_overlay[ subtab ];
		auto& c = xui::ctx( );
		const auto& input = c.input;
		auto& dl = xui::draw::current( );
		const auto& st = c.style;

		// ── modelo 3d ────────────────────────────────────────────────────────
		const auto view = xui::rect{ area.x, area.y, area.w, area.h };
		const auto frame = features::preview::get_frame( );
		const auto hidden_frame = features::preview::get_occluded_frame( );

		// Recorte da textura que aparece no painel. Preserva a proporcao, depois
		// aproxima e sobe o enquadramento. ⚠️ O mesmo recorte vale pro
		// uv_to_view: caixa e esqueleto saem dos ossos mapeados por ele.
		constexpr auto k_zoom{ 0.80f };
		constexpr auto k_raise{ 0.04f };

		auto span_u = 1.0f;
		auto span_v = 1.0f;
		if ( frame.valid && frame.width && frame.height )
		{
			const auto source_aspect = static_cast< float >( frame.width ) / static_cast< float >( frame.height );
			const auto view_aspect = view.w / view.h;
			if ( view_aspect > source_aspect ) span_v = source_aspect / view_aspect;
			else if ( view_aspect < source_aspect ) span_u = view_aspect / source_aspect;
		}
		span_u *= k_zoom;
		span_v *= k_zoom;
		const auto center_v = std::clamp( 0.5f + k_raise, span_v * 0.5f, 1.0f - span_v * 0.5f );
		const auto src_u0 = 0.5f - span_u * 0.5f, src_u1 = 0.5f + span_u * 0.5f;
		const auto src_v0 = center_v - span_v * 0.5f, src_v1 = center_v + span_v * 0.5f;

		auto& split = preview_splits[ subtab ];
		// (Island) o seletor de time saiu de cima do painel: o card inteiro e do preview
		const auto split_enabled = this->m_open && g_pv.drag_elem < 0;

		// Glow (o do jogo e um contorno, so quando visivel): a silhueta do modelo
		// na cor do glow em aneis, ATRAS da imagem — o corpo cobre o miolo e
		// sobra o halo. So no lado "visible" do comparativo, como no jogo.
		const auto draw_glow = [ & ]( ID3D11ShaderResourceView* tex, float u0, float v0, float u1, float v1, const xui::rect& at )
		{
			const auto& glow_cfg = subtab == 0 ? p.m_glow.enemy : p.m_glow.team;
			if ( !glow_cfg.enabled.value || !tex )
			{
				return;
			}
			const auto col = glow_cfg.color.value;
			// estilos de linha: linha cheia ate a espessura (aproximacao do PS do jogo,
			// glow_outline); glow do motor e auras (saiyan/kurama) caem nos aneis
			const auto glow_style = p.m_glow.style.value;
			if ( glow_style != 1 && glow_style != 2 && glow_style != 3 )
			{
				const auto thickness = std::clamp( p.m_glow.thickness.value, 1.0f, 8.0f );
				constexpr int k_line_dirs{ 24 };
				for ( float d = 1.0f; d <= thickness + 0.01f; d += 1.0f )
				{
					for ( int k = 0; k < k_line_dirs; ++k )
					{
						const auto ang = 6.2831853f * static_cast< float >( k ) / k_line_dirs;
						dl.image_uv_mask( at.x + std::cos( ang ) * d, at.y + std::sin( ang ) * d, at.w, at.h, tex, u0, v0, u1, v1, col );
					}
				}
				return;
			}
			const auto radius = ( glow_style == 2 || glow_style == 3 )
				? std::clamp( p.m_glow.thickness.value * 2.5f, 4.0f, 20.0f )
				: std::clamp( 1.5f + p.m_glow.strength.value * 0.9f, 2.0f, 8.0f );
			constexpr int k_rings{ 4 };
			constexpr int k_dirs{ 12 };
			for ( int r = k_rings; r >= 1; --r )
			{
				const auto d = radius * static_cast< float >( r ) / k_rings;
				const auto a = static_cast< std::uint8_t >( col.a * 0.30f * ( 1.0f - static_cast< float >( r - 1 ) / k_rings ) );
				for ( int k = 0; k < k_dirs; ++k )
				{
					const auto ang = 6.2831853f * static_cast< float >( k ) / k_dirs;
					dl.image_uv_mask( at.x + std::cos( ang ) * d, at.y + std::sin( ang ) * d, at.w, at.h, tex, u0, v0, u1, v1, col.alpha( a ) );
				}
			}
		};

		if ( frame.valid && hidden_frame.valid && frame.width == hidden_frame.width && frame.height == hidden_frame.height )
		{
			const auto split_x = view.x + std::round( view.w * split );
			dl.push_clip( split_x, view.y, view.right( ) - split_x, view.h );
			draw_glow( frame.texture, src_u0, src_v0, src_u1, src_v1, view );
			dl.pop_clip( );
			features::preview::draw_comparison_images( dl, view, hidden_frame.texture, frame.texture, split,
				src_u0, src_v0, src_u1, src_v1, xdraw::color{ 255, 255, 255, 255 } );
		}
		else
		{
			menu::draw_loading_spinner( view, 1.0f );
		}

		const auto uv_to_view = [ & ]( float u, float v )
		{
			return std::pair{ view.x + view.w * ( ( u - src_u0 ) / std::max( src_u1 - src_u0, 0.0001f ) ),
				view.y + view.h * ( ( v - src_v0 ) / std::max( src_v1 - src_v0, 0.0001f ) ) };
		};

		// caixa do corpo: ossos reais quando o painel ja publicou, senao a
		// silhueta calibrada pelo enquadramento fixo da camera
		auto body = xui::rect{ std::floor( view.x + view.w * 0.32f ), std::floor( view.y + view.h * 0.12f ),
			std::floor( view.w * 0.36f ), std::floor( view.h * 0.76f ) };
		auto have_bones{ false };
		{
			float hu{}, hv{}, lu{}, lv{}, ru{}, rv{};
			if ( features::preview::bone_uv( "head_0", hu, hv ) && features::preview::bone_uv( "ankle_L", lu, lv )
				&& features::preview::bone_uv( "ankle_R", ru, rv ) )
			{
				const auto [tx, ty] = uv_to_view( hu, hv );
				const auto bottom_y = std::max( uv_to_view( lu, lv ).second, uv_to_view( ru, rv ).second );
				const auto height = bottom_y - ty;
				if ( height > 8.0f )
				{
					const auto head_room = height * 0.09f;
					const auto width = height * 0.42f;
					body = xui::rect{ std::floor( tx - width * 0.5f ), std::floor( ty - head_room ), std::floor( width ), std::floor( height + head_room ) };
					have_bones = true;
				}
			}
		}
		const auto b = lay::box{ body.x, body.y, body.right( ), body.bottom( ) };

		// ── ESP em cima do modelo (mesmo layout do jogo) ─────────────────────
		std::array<xui::rect, e_count> hits{};
		const auto to_x = [ ]( const lay::rect& r, float pad = 2.0f ) { return xui::rect{ r.x - pad, r.y - pad, r.w + pad * 2.0f, r.h + pad * 2.0f }; };

		dl.push_clip( view.x, view.y, view.w, view.h );

		if ( ov.m_box.enabled.value )
		{
			const auto col = ov.m_box.visible_color.value;
			if ( ov.m_box.fill.value ) dl.rect_filled( body.x, body.y, body.w, body.h, col.alpha( 40 ) );
			if ( ov.m_box.style.value == ov_t::box::style_type::full )
			{
				if ( ov.m_box.outline.value ) dl.rect( body.x - 1.0f, body.y - 1.0f, body.w + 2.0f, body.h + 2.0f, xdraw::color{ 0, 0, 0, 160 } );
				dl.rect( body.x, body.y, body.w, body.h, col );
			}
			else
			{
				const auto len = std::min( ov.m_box.corner_length.value, std::min( body.w, body.h ) * 0.5f );
				const auto corner = [ & ]( float x, float y, float dx, float dy )
				{
					dl.line( x, y, x + dx * len, y, col, 1.0f );
					dl.line( x, y, x, y + dy * len, col, 1.0f );
				};
				corner( body.x, body.y, 1.0f, 1.0f );
				corner( body.right( ), body.y, -1.0f, 1.0f );
				corner( body.x, body.bottom( ), 1.0f, -1.0f );
				corner( body.right( ), body.bottom( ), -1.0f, -1.0f );
			}
			hits[ e_box ] = body;
		}

		features::esp::skeleton_style::joints skel_joints{};
		if ( ov.m_skeleton.enabled.value )
		{
			namespace style = features::esp::skeleton_style;
			auto& joints = skel_joints;
			if ( have_bones )
			{
				static constexpr const char* k_names[ style::joint_count ]
				{
					"head_0", "neck_0", "spine_1", "pelvis",
					"arm_upper_L", "arm_lower_L", "hand_L",
					"arm_upper_R", "arm_lower_R", "hand_R",
					"leg_upper_L", "leg_lower_L", "ankle_L",
					"leg_upper_R", "leg_lower_R", "ankle_R",
				};
				for ( int i = 0; i < style::joint_count; ++i )
				{
					float u{}, v{};
					if ( features::preview::bone_uv( k_names[ i ], u, v ) )
					{
						const auto [x, y] = uv_to_view( u, v );
						joints[ i ] = { x, y, true, true };
					}
				}
			}
			else
			{
				const auto at = [ & ]( float fx, float fy ) { return style::joint{ body.x + body.w * fx, body.y + body.h * fy, true, true }; };
				joints = {
					at( 0.50f, 0.075f ), at( 0.50f, 0.155f ), at( 0.50f, 0.33f ), at( 0.50f, 0.50f ),
					at( 0.30f, 0.20f ), at( 0.24f, 0.34f ), at( 0.22f, 0.47f ),
					at( 0.70f, 0.20f ), at( 0.76f, 0.34f ), at( 0.78f, 0.47f ),
					at( 0.40f, 0.52f ), at( 0.37f, 0.74f ), at( 0.35f, 0.97f ),
					at( 0.60f, 0.52f ), at( 0.63f, 0.74f ), at( 0.65f, 0.97f ),
				};
			}
			// lado "invisible" do comparativo na cor de ocluido, como no jogo
			const auto split_x = view.x + std::round( view.w * split );
			dl.push_clip( view.x, view.y, split_x - view.x, view.h );
			style::draw( dl, joints, ov.m_skeleton.thickness.value, ov.m_skeleton.occluded_color.value, ov.m_skeleton.occluded_color.value, 1.0f );
			dl.pop_clip( );
			dl.push_clip( split_x, view.y, view.right( ) - split_x, view.h );
			style::draw( dl, joints, ov.m_skeleton.thickness.value, ov.m_skeleton.visible_color.value, ov.m_skeleton.visible_color.value, 1.0f );
			dl.pop_clip( );

			// area do esqueleto (ancora do popup e contorno de hover)
			auto x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
			for ( const auto& jt : joints )
			{
				if ( !jt.valid ) continue;
				x0 = std::min( x0, jt.x ); y0 = std::min( y0, jt.y );
				x1 = std::max( x1, jt.x ); y1 = std::max( y1, jt.y );
			}
			if ( x1 > x0 && y1 > y0 )
			{
				hits[ e_skeleton ] = xui::rect{ x0 - 4.0f, y0 - 8.0f, x1 - x0 + 8.0f, y1 - y0 + 12.0f };
			}
		}

		lay::offsets o{};

		// barra generica do preview (vida/municao): mesmas contas do ESP
		const auto draw_bar = [ & ]( lay::side s, float fraction, bool outline, bool gradient, xdraw::color full, xdraw::color low,
			xdraw::color background, xdraw::color outline_col ) -> lay::rect
		{
			const auto outline_size = outline ? 1.0f : 0.0f;
			const auto r = lay::bar( o, b, s, 3.5f, 4.0f, outline_size );
			const auto vertical = lay::vertical( s );
			if ( outline ) dl.rect_filled( r.x - 1.0f, r.y - 1.0f, r.w + 2.0f, r.h + 2.0f, outline_col );
			dl.rect_filled( r.x, r.y, r.w, r.h, background );
			const auto filled = std::floor( ( vertical ? r.h : r.w ) * fraction );
			if ( filled > 0.0f )
			{
				if ( gradient )
				{
					if ( vertical ) dl.rect_filled_gradient( r.x, r.y + r.h - filled, r.w, filled, full, full, low, low );
					else dl.rect_filled_gradient( r.x, r.y, filled, r.h, low, full, full, low );
				}
				else
				{
					const auto col = xui::lerp( low, full, fraction );
					if ( vertical ) dl.rect_filled( r.x, r.y + r.h - filled, r.w, filled, col );
					else dl.rect_filled( r.x, r.y, filled, r.h, col );
				}
			}
			return r;
		};

		xdraw::push_font( rendering::g_fonts.smallest_pixel7[ rendering::fonts::size::normal ] );

		if ( ov.m_health_bar.enabled.value )
		{
			const auto& cfg = ov.m_health_bar;
			const auto s = lay::to_side( cfg.position.value );
			const auto r = draw_bar( s, 0.72f, cfg.outline_setting.value, cfg.gradient.value, cfg.full_color.value, cfg.low_color.value,
				cfg.background_color.value, cfg.outline_color.value );
			if ( cfg.show_value.value )
			{
				const auto [tw, th] = xdraw::measure_text( "72" );
				const auto ty = lay::vertical( s ) ? r.y + r.h - std::floor( r.h * 0.72f ) - th - 2.0f : r.y - th - 2.0f;
				dl.text( std::floor( r.x + r.w * 0.5f - tw * 0.5f ), std::floor( ty ), "72", cfg.text_color.value, xdraw::text_style::outlined );
			}
			hits[ e_health ] = to_x( r, 3.0f );
		}

		if ( ov.m_ammo_bar.enabled.value )
		{
			const auto& cfg = ov.m_ammo_bar;
			const auto s = lay::to_side( cfg.position.value );
			constexpr auto k_ammo{ 13.0f / 30.0f };
			const auto r = draw_bar( s, k_ammo, cfg.outline_setting.value, cfg.gradient.value, cfg.full_color.value, cfg.low_color.value,
				cfg.background_color.value, cfg.outline_color.value );
			if ( cfg.show_value.value )
			{
				const auto [tw, th] = xdraw::measure_text( "13/30" );
				const auto vertical = lay::vertical( s );
				const auto ty = vertical ? r.y + r.h - std::floor( r.h * k_ammo ) - th - 2.0f : s == lay::side::top ? r.y - th - 2.0f : r.y + r.h + 2.0f;
				dl.text( std::floor( r.x + r.w * 0.5f - tw * 0.5f ), std::floor( ty ), "13/30", cfg.text_color.value, xdraw::text_style::outlined );
				if ( !vertical ) lay::advance( o, s, th + 2.0f );
			}
			hits[ e_ammo ] = to_x( r, 3.0f );
		}

		// readiness: ciclo de 3.5 s (enche em 1.6 s e some com o fade do jogo)
		if ( ov.m_readiness_bar.enabled.value )
		{
			const auto& cfg = ov.m_readiness_bar;
			static std::array<features::esp::readiness::fade, 2> s_fades{};
			auto& rf = s_fades[ subtab ];
			const auto t = std::fmod( std::chrono::duration<double>( std::chrono::steady_clock::now( ).time_since_epoch( ) ).count( ), 3.5 );
			rf.step( t < 1.6, static_cast<float>( t / 1.6 ), xdraw::delta_time( ) );
			// arrastando, a barra fica cheia pra dar onde pegar
			const auto shown_a = g_pv.drag_elem == e_ready ? 1.0f : rf.alpha;
			const auto s = lay::to_side( cfg.position.value );
			const auto outline_size = cfg.outline_setting.value ? 1.0f : 0.0f;
			const auto r = lay::bar( o, b, s, 2.5f, 4.0f, outline_size, features::esp::player_flags::detail::ease_out( std::max( shown_a, 0.35f ) ) );
			const auto scaled = [ shown_a ]( xdraw::color col ) { return features::esp::player_flags::detail::scale_alpha( col, std::max( shown_a, 0.35f ) ); };
			if ( outline_size > 0.0f ) dl.rect_filled( r.x - 1.0f, r.y - 1.0f, r.w + 2.0f, r.h + 2.0f, scaled( cfg.outline_color.value ) );
			dl.rect_filled( r.x, r.y, r.w, r.h, scaled( cfg.background_color.value ) );
			const auto fill = std::floor( ( lay::vertical( s ) ? r.h : r.w ) * ( g_pv.drag_elem == e_ready ? 1.0f : rf.shown ) );
			if ( fill > 0.0f )
			{
				if ( lay::vertical( s ) ) dl.rect_filled( r.x, r.y + r.h - fill, r.w, fill, scaled( cfg.color.value ) );
				else dl.rect_filled( r.x, r.y, fill, r.h, scaled( cfg.color.value ) );
			}
			hits[ e_ready ] = to_x( r, 3.0f );
		}

		xdraw::pop_font( );

		// nome + avatar + aviso
		if ( ov.m_name.enabled.value || ov.m_avatar.value || ov.m_cheater_warning.value )
		{
			const auto account = session::get( );
			const std::string full_label = account.username.empty( ) ? std::string{ "amphs" } : account.username;
			// O preview recorta na borda da area do modelo e nos lados sobra pouco
			// espaco (a barra de vida tambem mora ali): nick comprido era cortado
			// no meio. Encurta com "..." pro espaco livre do lado escolhido.
			const auto name_side = ov.m_name.side.value;
			const auto avatar_w = ov.m_avatar.value ? features::esp::player_label::k_avatar_size + 4.0f : 0.0f;
			auto name_room = view.w - 8.0f;
			if ( name_side == lay::side::left ) name_room = ( b.x0 - o.left - lay::k_side_gap ) - ( view.x + 4.0f );
			else if ( name_side == lay::side::right ) name_room = ( view.right( ) - 4.0f ) - ( b.x1 + o.right + lay::k_side_gap );
			const std::string label{ xui::truncate( full_label, std::max( 14.0f, name_room - avatar_w ) ) };
			const auto r = lay::draw_label_block( dl, b, name_side, o,
				ov.m_name.enabled.value ? std::string_view{ label } : std::string_view{}, ov.m_avatar.value,
				m_textures.user.resource.Get( ), ov.m_name.color.value, ov.m_cheater_warning.value, ov.m_cheater_warning_color.value );
			hits[ e_name ] = to_x( r );
		}

		xdraw::push_font( rendering::g_fonts.smallest_pixel7[ rendering::fonts::size::normal ] );

		if ( ov.m_weapon.enabled.value )
		{
			const auto show_text = ov.m_weapon.display.value != ov_t::weapon::display_type::icon;
			ID3D11ShaderResourceView* icon{};
			float iw{}, ih{};
#ifndef AMPHS_PREVIEW
			if ( ov.m_weapon.display.value != ov_t::weapon::display_type::text )
			{
				if ( const auto ico = systems::g_icons.get( "ak47", 0.35f ); ico && ico->texture )
				{
					icon = ico->texture.Get( );
					iw = static_cast< float >( ico->width );
					ih = static_cast< float >( ico->height );
				}
			}
#endif
			// sem icone (AmphsPreview / icone carregando) o texto aparece sempre
			const auto r = lay::draw_weapon_block( dl, b, ov.m_weapon.side.value, o, icon, iw, ih,
				( show_text || !icon ) ? std::string_view{ "ak47" } : std::string_view{}, ov.m_weapon.icon_color.value, ov.m_weapon.text_color.value );
			hits[ e_weapon ] = to_x( r );
		}

		// item tags: mesma linha do jogo; zeus e a granada extra piscam no ciclo
		if ( ov.m_item_tags.enabled.value )
		{
			namespace it = features::esp::item_tags;
			using tag = ov_t::item_tags::tag;
			const auto& cfg = ov.m_item_tags;
			const auto mode = static_cast<it::display>( cfg.display.value );
			static std::array<it::state, 2> s_tags{};
			const auto t = std::fmod( std::chrono::duration<double>( std::chrono::steady_clock::now( ).time_since_epoch( ) ).count( ), 8.0 );
			const auto icon_of = [ mode ]( int id ) -> it::icon
			{
#ifndef AMPHS_PREVIEW
				if ( mode != it::display::text )
					if ( const auto ico = systems::g_icons.get( std::string( it::icon_name( id ) ), 0.3f ); ico && ico->texture && ico->height > 0 )
						return { ico->texture.Get( ), static_cast<float>( ico->width ), static_cast<float>( ico->height ) };
#endif
				( void )mode; ( void )id;
				return {};
			};
			std::array<it::entry, it::k_count> entries{};
			std::size_t n{};
			const auto push = [ & ]( int id, bool active, xdraw::color color, int count = 1, bool pulse = false )
			{
				entries[ n++ ] = { id, active, it::label( id ), color, active ? icon_of( id ) : it::icon{}, count, pulse };
			};
			const auto nades = cfg.has( tag::grenades );
			push( it::bomb, cfg.has( tag::bomb ), cfg.bomb_color.value, 1, true );
			push( it::kit, cfg.has( tag::kit ), cfg.kit_color.value );
			push( it::taser, cfg.has( tag::taser ) && t < 5.0, cfg.taser_color.value );
			push( it::he, nades, cfg.grenade_color.value );
			push( it::flash, nades, cfg.grenade_color.value, t < 3.0 ? 2 : 1 );
			push( it::smoke, nades && t >= 2.0, cfg.grenade_color.value );

			const auto s = cfg.side.value;
			auto at = lay::anchor_for( o, b, s, it::full_height( ) + 2.0f );
			if ( s == lay::side::bottom ) at.y += 2.0f;
			const auto align = at.a == lay::align::left ? 1 : at.a == lay::align::right ? 2 : 0;
			const auto used = it::draw( dl, at.x, at.y, std::span<const it::entry>( entries.data( ), n ), s_tags[ subtab ], xdraw::delta_time( ), mode, 1.0f, align );
			lay::advance( o, s, used > 0.0f && !lay::vertical( s ) ? used + 2.0f : used );
			constexpr auto k_w{ 70.0f };
			const auto hx = align == 1 ? at.x : align == 2 ? at.x - k_w : at.x - k_w * 0.5f;
			hits[ e_tags ] = xui::rect{ hx, at.y - 1.0f, k_w, std::max( used, 10.0f ) + 2.0f };
		}

		// info flags: mesma pilha animada do jogo, com flags de evento ciclando
		if ( ov.m_info_flags.enabled.value )
		{
			using flag = ov_t::info_flags::flag;
			namespace pf = features::esp::player_flags;
			const auto& cfg = ov.m_info_flags;
			static std::array<pf::state, 2> s_states{};
			const auto t = std::fmod( std::chrono::duration<double>( std::chrono::steady_clock::now( ).time_since_epoch( ) ).count( ), 12.0 );
			const auto between = [ t ]( double from, double to ) { return t >= from && t < to; };
			const auto ping = 34.0f + 30.0f * static_cast<float>( between( 4.0, 9.0 ) );
			std::array<pf::entry, flag::count> entries{};
			std::size_t n{};
			const auto push = [ & ]( flag f, bool active, std::string text, xdraw::color color, pf::kind type = pf::kind::plain, float value = 0.0f )
			{
				entries[ n++ ] = { static_cast<int>( f ), cfg.has( f ) && active, std::move( text ), color, type, value };
			};
			const auto grabbing = between( 6.5, 8.0 );
			push( flag::money, true, "$3400", cfg.money_color.value );
			push( flag::armor, true, "hk", cfg.armor_color.value );
			push( flag::kit, between( 0.0, 6.0 ), "kit", cfg.kit_color.value );
			push( flag::hostage, between( 6.5, 11.0 ), grabbing ? "grabbing" : "hostage", cfg.hostage_color.value, pf::kind::hostage, grabbing ? 1.0f : 0.0f );
			push( flag::scoped, between( 3.0, 5.5 ), "zoom", cfg.scoped_color.value );
			push( flag::defusing, between( 9.0, 11.5 ), "defusing", cfg.defusing_color.value );
			push( flag::reloading, between( 1.0, 3.2 ) || between( 7.5, 9.5 ), "reload", cfg.reloading_color.value, pf::kind::reload );
			push( flag::flashed, between( 5.0, 6.5 ), "flashed", cfg.flashed_color.value );
			push( flag::spotted, between( 2.0, 8.5 ), "spotted", cfg.spotted_color.value, pf::kind::spotted );
			push( flag::ping, true, {}, pf::ping_color( static_cast<int>( ping ) ), pf::kind::ping, ping );
			push( flag::distance, true, "12m", cfg.distance_color.value );

			auto& fs = s_states[ subtab ];
			const auto s = cfg.side.value;
			auto at = lay::anchor_for( o, b, s, fs.last_height );
			if ( s == lay::side::right ) at.x += 1.0f;
			const auto align = s == lay::side::left ? 1 : lay::vertical( s ) ? 0 : 2;
			const auto used = pf::draw( dl, at.x, at.y, std::span<const pf::entry>( entries.data( ), n ), fs, xdraw::delta_time( ), 1.0f, align );
			lay::advance( o, s, used );
			constexpr auto k_w{ 56.0f };
			const auto hx = align == 0 ? at.x : align == 1 ? at.x - k_w : at.x - k_w * 0.5f;
			hits[ e_flags ] = xui::rect{ hx, at.y, k_w, std::max( used, 10.0f ) };
		}

		xdraw::pop_font( );

		// ── interacao: hover / arrastar / soltar / clicar ────────────────────
		const auto remove_zone = xui::rect{ std::floor( view.x + view.w * 0.5f - 62.0f ), std::floor( view.bottom( ) - 30.0f ), 124.0f, 24.0f };
		const auto can_interact = this->m_open && !c.overlay_blocking( ) && !this->search_swallows_mouse( ) && !xui::search::crawling( );
		const auto mouse_in_view = view.contains( input.mouse_x, input.mouse_y );

		auto hovered_elem{ -1 };
		if ( can_interact && mouse_in_view && g_pv.drag_elem < 0 )
		{
			// de tras pra frente: os textos (desenhados por ultimo) ganham da caixa
			for ( int e = e_count - 1; e >= 0; --e )
			{
				if ( hits[ e ].w <= 0.0f ) continue;
				// esqueleto: pega so perto das LINHAS (o miolo vazio fica pro
				// divisor do comparativo e pra caixa)
				if ( e == e_skeleton )
				{
					namespace style = features::esp::skeleton_style;
					const auto near_segment = [ & ]( int a, int b )
					{
						const auto& ja = skel_joints[ a ];
						const auto& jb = skel_joints[ b ];
						if ( !ja.valid || !jb.valid ) return false;
						const auto vx = jb.x - ja.x, vy = jb.y - ja.y;
						const auto len2 = vx * vx + vy * vy;
						const auto t = len2 > 0.0f ? std::clamp( ( ( input.mouse_x - ja.x ) * vx + ( input.mouse_y - ja.y ) * vy ) / len2, 0.0f, 1.0f ) : 0.0f;
						const auto dx = ja.x + vx * t - input.mouse_x, dy = ja.y + vy * t - input.mouse_y;
						return dx * dx + dy * dy <= 25.0f;
					};
					auto hit{ near_segment( style::neck, style::head ) };
					for ( const auto& chain : style::detail::k_chains )
					{
						for ( std::size_t k = 1; k < chain.size( ) && chain[ k ] >= 0 && !hit; ++k )
						{
							hit = near_segment( chain[ k - 1 ], chain[ k ] );
						}
					}
					// cabeca (arco em cima do pescoco)
					if ( !hit && skel_joints[ style::head ].valid )
					{
						const auto& h = skel_joints[ style::head ];
						const auto dx = input.mouse_x - h.x, dy = input.mouse_y - h.y;
						hit = dx * dx + dy * dy <= 14.0f * 14.0f;
					}
					if ( hit )
					{
						hovered_elem = e;
						break;
					}
					continue;
				}
				if ( hits[ e ].contains( input.mouse_x, input.mouse_y ) )
				{
					// a caixa so pega a borda, senao engole o divisor do comparativo
					if ( e == e_box && xui::rect{ body.x + 6.0f, body.y + 6.0f, body.w - 12.0f, body.h - 12.0f }.contains( input.mouse_x, input.mouse_y ) ) continue;
					hovered_elem = e;
					break;
				}
			}
		}

		if ( hovered_elem >= 0 && g_pv.drag_elem < 0 )
		{
			const auto& r = hits[ hovered_elem ];
			dl.rect( r.x - 1.0f, r.y - 1.0f, r.w + 2.0f, r.h + 2.0f, st.accent.alpha( 120 ), xdraw::corner_radius{ 3.0f } );
			if ( input.mouse_clicked )
			{
				g_pv.drag_elem = hovered_elem;
				g_pv.dragging = false;
				g_pv.start_x = input.mouse_x;
				g_pv.start_y = input.mouse_y;
				// o clique e do preview: a janela nao arrasta e o divisor nao pega
				c.active_window = xui::null_id;
				c.active_slider = k_drag_id;
			}
			else if ( input.rmb_clicked )
			{
				g_pv.opts_elem = hovered_elem;
				g_pv.opts_anchor = r;
				xui::open_popup( "##esp_elem_opts", r, 236.0f );
			}
		}

		if ( g_pv.drag_elem >= 0 )
		{
			const auto e = g_pv.drag_elem;
			if ( input.mouse_down )
			{
				if ( !g_pv.dragging && draggable( e ) && std::hypot( input.mouse_x - g_pv.start_x, input.mouse_y - g_pv.start_y ) > 4.0f )
				{
					g_pv.dragging = true;
				}

				if ( g_pv.dragging )
				{
					const auto over_remove = remove_zone.contains( input.mouse_x, input.mouse_y );
					// soltando fora do remover: o lado muda AO VIVO enquanto arrasta
					if ( !over_remove )
					{
						// histerese na diagonal da caixa: perto do canto o lado ficava
						// trocando a cada frame (o item "piscava" entre cima e lado)
						const auto dx = std::fabs( ( input.mouse_x - b.cx( ) ) / std::max( b.w( ) * 0.5f, 1.0f ) );
						const auto dy = std::fabs( ( input.mouse_y - b.cy( ) ) / std::max( b.h( ) * 0.5f, 1.0f ) );
						const auto wanted = lay::nearest_side( b, input.mouse_x, input.mouse_y );
						if ( wanted != get_side( e, ov ) && std::fabs( dx - dy ) > 0.18f )
						{
							set_side( e, ov, wanted );
						}
					}

					// zonas de soltura nos 4 lados da caixa
					const auto cur = get_side( e, ov );
					const auto zone = [ & ]( lay::side s, float x, float y, float w, float h )
					{
						const auto on = !over_remove && cur == s;
						dl.rect_filled( x, y, w, h, st.accent.alpha( on ? 46 : 14 ), xdraw::corner_radius{ 3.0f } );
						if ( on ) dl.rect( x, y, w, h, st.accent.alpha( 160 ), xdraw::corner_radius{ 3.0f } );
					};
					constexpr auto k_z{ 14.0f };
					zone( lay::side::left, body.x - k_z - 4.0f, body.y, k_z, body.h );
					zone( lay::side::right, body.right( ) + 4.0f, body.y, k_z, body.h );
					zone( lay::side::top, body.x, body.y - k_z - 4.0f, body.w, k_z );
					zone( lay::side::bottom, body.x, body.bottom( ) + 4.0f, body.w, k_z );

					// fantasma com o nome do item seguindo o mouse
					const auto* title = k_elem_titles[ e ];
					const auto [tw, th] = xdraw::measure_text( title );
					const auto gx = std::floor( input.mouse_x + 10.0f ), gy = std::floor( input.mouse_y + 8.0f );
					dl.rect_filled( gx, gy, tw + 14.0f, th + 8.0f, st.popup_bg, xdraw::corner_radius{ 5.0f } );
					dl.rect( gx, gy, tw + 14.0f, th + 8.0f, st.accent.alpha( 140 ), xdraw::corner_radius{ 5.0f } );
					dl.text( gx + 7.0f, gy + 4.0f, title, st.text );
				}
			}
			else
			{
				if ( g_pv.dragging )
				{
					if ( remove_zone.contains( input.mouse_x, input.mouse_y ) )
					{
						remove_elem( e, ov );
					}
				}
				else if ( hits[ e ].w > 0.0f )
				{
					// clique simples: opcoes do item ancoradas nele
					g_pv.opts_elem = e;
					g_pv.opts_anchor = hits[ e ];
					xui::open_popup( "##esp_elem_opts", hits[ e ], 236.0f );
				}
				g_pv.drag_elem = -1;
				g_pv.dragging = false;
				if ( c.active_slider == k_drag_id ) c.active_slider = xui::null_id;
			}
		}

		// "Remove Item" aparece so durante o arraste, como no neverlose
		if ( g_pv.dragging )
		{
			const auto hot = remove_zone.contains( input.mouse_x, input.mouse_y );
			const auto red = xdraw::color{ 235, 90, 100, 255 };
			dl.rect_filled( remove_zone.x, remove_zone.y, remove_zone.w, remove_zone.h, hot ? red.alpha( 60 ) : st.popup_bg, xdraw::corner_radius{ 12.0f } );
			dl.rect( remove_zone.x, remove_zone.y, remove_zone.w, remove_zone.h, hot ? red.alpha( 200 ) : xdraw::color{ 255, 255, 255, 24 }, xdraw::corner_radius{ 12.0f } );
			constexpr auto k_remove = "Remove Item";
			const auto [tw, th] = xdraw::measure_text( k_remove );
			const auto ix = std::floor( remove_zone.x + ( remove_zone.w - tw - 14.0f ) * 0.5f );
			const auto iy = std::floor( remove_zone.y + remove_zone.h * 0.5f );
			const auto tcol = hot ? red : st.text_dim;
			// lixeira: tampa + corpo
			dl.rect_filled( ix, iy - 5.0f, 9.0f, 1.5f, tcol );
			dl.rect( ix + 1.5f, iy - 3.0f, 6.0f, 8.0f, tcol, xdraw::corner_radius{ 1.0f } );
			dl.text( ix + 14.0f, std::floor( remove_zone.y + ( remove_zone.h - th ) * 0.5f ), k_remove, tcol );
		}

		dl.pop_clip( );

		// divisor behind walls | visible (depois do hit-test: arrastar item tem prioridade)
		{
			const auto split_hot = features::preview::update_comparison_split( view, split, split_enabled && hovered_elem < 0 && g_pv.drag_elem < 0, true );
			const auto x = view.x + std::round( view.w * split );
			const auto line = st.text.alpha( split_hot ? 200 : 72 );
			dl.line( x, view.y + 42.0f, x, view.bottom( ) - 38.0f, line );
			dl.rect_filled( x - 3.0f, view.y + view.h * 0.5f - 10.0f, 6.0f, 20.0f, st.popup_bg, xdraw::corner_radius{ 3.0f } );
			dl.rect( x - 3.0f, view.y + view.h * 0.5f - 10.0f, 6.0f, 20.0f, line, xdraw::corner_radius{ 3.0f } );

			// rodape: o que cada metade mostra (durante o arraste o lugar e do "Remove Item")
			if ( !g_pv.dragging )
			{
				constexpr auto k_hidden = "Behind walls";
				constexpr auto k_visible = "Visible";
				const auto th = xdraw::measure_text( k_hidden ).second;
				const auto ty = std::floor( view.bottom( ) - 12.0f - th );
				dl.text( std::floor( view.x + 14.0f ), ty, k_hidden, st.text_dim );
				dl.text( std::floor( view.right( ) - 14.0f - xdraw::measure_text( k_visible ).first ), ty, k_visible, st.text_dim );
			}
		}

		// chip do canto: so o que o preview faz de verdade — modelo 3d ao vivo com
		// o chams da config, e os itens do ESP arrastados de lado (ele NAO gira)
		{
			constexpr auto k_live = "Live 3D";
			constexpr auto k_hint = "drag items to move";
			const auto [lw, lh] = xdraw::measure_text( k_live );
			const auto hw = xdraw::measure_text( k_hint ).first;
			const auto chip = xui::rect{ std::floor( view.x + 12.0f ), std::floor( view.y + 12.0f ), std::floor( lw + hw + 31.0f ), std::floor( lh + 8.0f ) };
			if ( chip.right( ) + 12.0f <= view.right( ) )
			{
				const auto ty = std::floor( chip.y + ( chip.h - lh ) * 0.5f );
				const auto ink = xdraw::color{ 230, 230, 238, 255 };
				dl.rect_filled( chip.x, chip.y, chip.w, chip.h, st.text.alpha( 31 ), xdraw::corner_radius{ 9.0f } );
				dl.text( chip.x + 9.0f, ty, k_live, ink );
				dl.circle_filled( std::floor( chip.x + 9.0f + lw + 6.0f ) + 0.5f, std::floor( chip.center_y( ) ) + 0.5f, 1.4f, ink.alpha( 170 ) );
				dl.text( chip.x + 9.0f + lw + 13.0f, ty, k_hint, ink );
			}
		}
	}

	// Alimenta o preview 3d com o agente do lado que a sub-aba edita. Chamado
	// junto com o desenho: o painel do Panorama morre 5 s depois da ultima
	// request, entao precisa ser renovado todo frame com a aba aberta.
	void menu::submit_esp_preview( ) const
	{
		// tab::visuals (nao o literal 2: o enum reordenou e 2 virou tab::skins,
		// o que deixava o preview de ESP sem nunca setar o subtab -> chams nao
		// pareava -> spinner eterno. 2026-11-02).
		if ( this->m_tab != static_cast< int >( tab::visuals ) || this->m_subtab > 1 )
		{
			auto& c = xui::ctx();
			for (auto& split : detail::preview_splits)
				if (c.active_slider == reinterpret_cast<std::uintptr_t>(&split)) c.active_slider = xui::null_id;
			if ( c.active_slider == detail::k_drag_id ) c.active_slider = xui::null_id;
			detail::g_pv.drag_elem = -1;
			detail::g_pv.dragging = false;
			// Desliga o chams do preview ao sair da aba: senao ele continuaria
			// pintando o modelo escondido enquanto o painel morre.
			features::esp::player::chams::set_preview_subtab( -1 );
			return;
		}

		// Diz ao chams qual lado o preview esta mostrando. Sem isto ele nao sabe
		// se aplica a config de enemies ou a de allies.
		features::esp::player::chams::set_preview_subtab( this->m_subtab );

		auto& econ = features::changer::g_econ_item_system;

		// sub-aba 0 = enemies -> lado oposto ao seu; 1 = allies -> seu lado.
		// Sem partida os dois caem no CT, que e o que existe no menu.
		const auto team = ( this->m_subtab == 0 ) ? 2 : 3;

		const features::changer::econ_item_system::item_def* agent{};

		for ( const auto* candidate : econ.agents( ) )
		{
			const auto candidate_team = candidate->team( );
			if ( ( candidate_team == team || candidate_team == 0 ) && !candidate->model_player.empty( ) )
			{
				agent = candidate;
				break;
			}
		}

		if ( !agent )
		{
			return;
		}

		auto request = features::preview::make_agent_request( static_cast< std::uint16_t >( agent->def_index ) );
		request.compare_chams = true;
		// proporcao do card do preview dentro da pagina (o recorte se ajusta ao card)
		request.viewport_w = 280;
		request.viewport_h = 420;

		features::preview::submit( request );
	}

	void menu::draw_player( float group_w ) const
	{
		( void )group_w;
		namespace lay = features::esp::layout;
		using namespace detail;

		auto& esp = settings::g_esp;
		auto& p = esp.m_player;
		auto& c = xui::ctx( );
		const auto& input = c.input;
		const auto& st = c.style;

		const auto subtab = std::clamp( this->m_subtab, 0, 2 );
		const auto has_overlay = ( subtab <= 1 );
		const auto crawling = xui::search::crawling( );
		// UI-only (igual ao preview de granada): nunca salvo
		static xui::setting oof_preview{ false };

		// ── grade da pagina (Island) ────────────────────────────────────────
		// Tudo sai de m_body_*: o seletor de time no topo e, embaixo, 3 colunas
		// (ajustes | preview 3d | modelo). Corpo estreito = 2 colunas (ajustes
		// empilhados | preview). A largura do corpo quem decide e o menu.core.
		constexpr auto k_bar_h{ 36.0f };		// pilula do seletor (altura da sub-barra)
		constexpr auto k_bar_gap{ 12.0f };
		constexpr auto k_card_gap{ 16.0f };		// respiro entre cards (mockup)
		constexpr auto k_gutter{ 14.0f };		// calha de rolagem que o begin_column reserva
		constexpr auto k_three_min_w{ 720.0f };	// abaixo disso as linhas dos cards nao cabem em 3

		auto body_x = this->m_body_x;
		auto body_w = this->m_body_w;
#ifdef AMPHS_PREVIEW
		// teste: AMPHS_PREVIEW_PLAYERS_W=<largura> simula um corpo mais largo
		// (centrado no real) pra conferir as 3 colunas por print
		{
			static float s_force_w{ -1.0f };
			if ( s_force_w < 0.0f )
			{
				char buf[ 16 ]{};
				s_force_w = GetEnvironmentVariableA( "AMPHS_PREVIEW_PLAYERS_W", buf, sizeof( buf ) ) > 0 ? static_cast< float >( std::atof( buf ) ) : 0.0f;
			}
			if ( s_force_w > 0.0f )
			{
				body_x -= ( s_force_w - body_w ) * 0.5f;
				body_w = s_force_w;
			}
		}
#endif
		const auto page_x = std::floor( body_x );
		const auto page_w = std::max( 0.0f, std::floor( body_w - k_gutter ) );	// largura visivel dos cards
		const auto cards_y = std::floor( this->m_body_y + k_bar_h + k_bar_gap );
		const auto cards_h = std::max( 0.0f, this->m_body_h - k_bar_h - k_bar_gap );
		const auto three_cols = body_w >= k_three_min_w;

		// a sub-aba Local nao tem overlay: os cards de time usam o indice travado
		const auto team_idx = std::min( subtab, 1 );
		auto& ov = p.m_overlay[ team_idx ];
		auto& chams = ( team_idx == 0 ) ? p.m_chams.enemy : p.m_chams.team;
		auto& chams_ragdoll = ( team_idx == 0 ) ? p.m_chams.enemy_ragdoll : p.m_chams.team_ragdoll;
		auto& glow = ( team_idx == 0 ) ? p.m_glow.enemy : p.m_glow.team;
		auto& glow_ragdoll = ( team_idx == 0 ) ? p.m_glow.enemy_ragdoll : p.m_glow.team_ragdoll;

		// chams no formato do neverlose: linha = [nome  cor ... switch]
		const auto cham_row = [ ]( const char* label, const char* popup_id, const char* color_id, settings::esp::chams_layer& layer, auto&& extra )
		{
			layer.material.value = settings::esp::to_visible_cham( layer.material.value );
			xui::checkbox( label, layer.enabled );
			if ( xui::begin_popup( popup_id, 248.0f ) )
			{
				draw_material_combo( layer );
				extra( );
				xui::end_popup( );
			}
			xui::inline_color( color_id, layer.color );
		};
		const auto none = [ ] { };

		// ── cards ───────────────────────────────────────────────────────────
		const auto card_main = [ & ]
		{
			// crawl da busca: os itens do ESP moram em chips dentro de um popup
			// que o crawl nao abre — indexa num card invisivel
			if ( crawling && xui::begin_child( "ESP##player_esp", 0.0f ) )
			{
				xui::rect dummy{};
				draw_esp_items( ov, dummy );
				xui::end_child( );
			}

			if ( !xui::begin_child( subtab == 0 ? "ENEMY##player_main" : "TEAM##player_main", 0.0f ) )
			{
				return;
			}

			xui::checkbox( "offscreen arrow", ov.m_oof_arrow.enabled );
			if ( xui::begin_popup( "##oof_popup", 260.0f ) )
			{
				auto& oof = ov.m_oof_arrow;
				namespace shapes = features::esp::oof_shapes;
				constexpr const char* k_color_modes[ ]{ "visibility", "health" };
				xui::checkbox( "show preview##oof", oof_preview );
				// lista comeca no dart (classic aposentado): combo trabalha no indice da lista.
				// O overlay do combo guarda o endereco do indice e grava nele depois que
				// esta funcao retorna: static, ressincronizado so com o overlay fechado.
				static int style_item{};
				if ( !xui::overlays::find( xui::make_id( "style##oof" ) ) )
					style_item = shapes::clamp_pointer( oof.style.value ) - shapes::k_first_pointer;
				if ( xui::combo( "style##oof", style_item, shapes::k_pointer_names, shapes::k_pointer_count - shapes::k_first_pointer ) )
					oof.style.value = style_item + shapes::k_first_pointer;
				oof.color_mode.value = std::clamp( oof.color_mode.value, 0, 1 );
				xui::combo( "color by##oof", oof.color_mode.value, k_color_modes, 2 );
				xui::color_picker( "occluded color##oof", oof.occluded_color );
				xui::slider_float( "width##oof", oof.width, 4.0f, 40.0f, "%.0f" );
				xui::slider_float( "length##oof", oof.height, 4.0f, 40.0f, "%.0f" );
				if ( oof.style.value == shapes::chevron || oof.style.value == shapes::double_chevron || oof.style.value == shapes::arc )
					xui::slider_float( "thickness##oof", oof.thickness, 1.0f, 8.0f, "%.1f" );
				xui::slider_float( "radius x##oof", oof.radius_x, 50.0f, 600.0f, "%.0f" );
				xui::slider_float( "radius y##oof", oof.radius_y, 50.0f, 600.0f, "%.0f" );
				xui::slider_float( "outline##oof", oof.outline, 0.0f, 3.0f, "%.1f" );
				xui::color_picker( "outline color##oof", oof.outline_color );
				xui::checkbox( "glow##oof", oof.glow );
				if ( oof.glow.value ) xui::slider_float( "glow strength##oof", oof.glow_strength, 0.1f, 1.0f, "%.2f" );
				xui::layout::separator( );
				xui::checkbox( "show name##oof", oof.info_name );
				xui::checkbox( "show distance##oof", oof.info_distance );
				xui::checkbox( "show health##oof", oof.info_health );
				if ( oof.info_name.value || oof.info_distance.value || oof.info_health.value )
					xui::color_picker( "info color##oof", oof.info_color );
				xui::layout::separator( );
				xui::slider_float( "scale by distance##oof", oof.distance_scale, 0.0f, 1.0f, "%.2f" );
				xui::slider_float( "fade by distance##oof", oof.distance_fade, 0.0f, 1.0f, "%.2f" );
				if ( oof.distance_fade.value > 0.0f ) xui::slider_float( "fade range##oof", oof.fade_distance, 5.0f, 120.0f, "%.0fm" );
				xui::checkbox( "pulse when visible##oof", oof.pulse );
				xui::checkbox( "instant direction##oof", oof.snap );
				xui::end_popup( );
			}
			xui::inline_color( "##oof_color", ov.m_oof_arrow.visible_color );

			if ( subtab == 0 )
			{
				auto& sound = p.m_sound;
				xui::checkbox( "sounds", sound.enabled );
				if ( xui::begin_popup( "##sound_esp_popup", 240.0f ) )
				{
					// ordem = settings::esp::player::sound_esp::style_id; o estilo vale
					// pra todo evento (passo, pulo, aterrissagem) — ground_fx.hpp
					constexpr const char* k_sound_styles[]{ "classic", "shockwave ring", "double ring", "dust burst", "sparks" };
					constexpr int k_sound_style_count{ static_cast<int>(std::size(k_sound_styles)) };
					static_assert(k_sound_style_count == settings::esp::player::sound_esp::k_style_count);
					sound.style.value = std::clamp(sound.style.value, 0, k_sound_style_count - 1);
					xui::combo("style##sound_esp", sound.style.value, k_sound_styles, k_sound_style_count);
					xui::checkbox("color by speed##sound_esp", sound.speed_color);
					xui::slider_float("radius##sound_esp", sound.radius, 4.0f, 100.0f, "%.0f");
					xui::slider_float("duration##sound_esp", sound.duration, 0.3f, 3.0f, "%.2fs");
					xui::checkbox("trail##sound_esp", sound.trail);
					xui::checkbox("glow##sound_esp", sound.glow);
					// pulo/aterrissagem dos inimigos como eventos de som (ex "jump / land effects")
					xui::checkbox("jump / land##sound_esp", sound.jump_land);
					if (xui::button("test##sound_esp", 200.0f, 24.0f))
					{
						features::esp::player::g_sound.preview();
					}
					xui::end_popup();
				}
				xui::inline_color( "##sound_color", sound.color );

				auto& fp = p.m_footprints;
				xui::checkbox( "footprints", fp.enabled );
				if ( xui::begin_popup( "##footprints_popup", 220.0f ) )
				{
					xui::checkbox( "glow##footprints", fp.glow );
					xui::slider_float( "lifetime##footprints", fp.lifetime, 3.0f, 60.0f, "%.0fs" );
					xui::slider_float( "step spacing##footprints", fp.spacing, 12.0f, 80.0f, "%.0f" );
					xui::slider_float( "size##footprints", fp.size, 4.0f, 40.0f, "%.0f" );
					xui::end_popup( );
				}
				xui::inline_color( "##footprints_color", fp.color );

				detail::draw_model_override( "custom model##enemy", "##enemy_model_popup", p.m_enemy_model );
			}
			else
			{
				detail::draw_model_override( "custom model##team", "##team_model_popup", p.m_team_model );
			}

			xui::end_child( );
		};

		const auto card_model = [ & ]
		{
			if ( !xui::begin_child( subtab == 0 ? "ENEMY MODEL##player_model" : "TEAM MODEL##player_model", 0.0f ) )
			{
				return;
			}

			cham_row( "player##cm_main", "##primary_main", "##col_primary_main", chams.primary, none );
			cham_row( "behind walls##cm_main", "##secondary_main", "##col_secondary_main", chams.secondary, none );
			cham_row( "overlay##cm_main", "##overlay_main", "##col_overlay_main", chams.overlay, none );

			if ( subtab == 0 )
			{
				// backtrack: o trail mora no MESMO popup do chams (pedido 10-08)
				cham_row( "backtrack##cm_bt", "##primary_bt", "##col_primary_bt", p.m_chams.backtrack.primary, [ & ]
				{
					xui::layout::separator( );
					xui::checkbox( "behind walls##bt", p.m_chams.backtrack.secondary.enabled );
					xui::inline_color( "##col_secondary_bt", p.m_chams.backtrack.secondary.color );
					xui::layout::separator( );
					xui::checkbox( "trail##bt", p.m_chams.backtrack_trail );
					xui::slider_int( "poses##bt", p.m_chams.backtrack_trail_count.value, 2, 16 );
					xui::checkbox( "fade trail##bt", p.m_chams.backtrack_trail_fade );
				} );
				cham_row( "on shot##cm_os", "##primary_os", "##col_primary_os", p.m_chams.onshot.primary, [ & ]
				{
					xui::layout::separator( );
					xui::checkbox( "behind walls##os", p.m_chams.onshot.secondary.enabled );
					xui::inline_color( "##col_secondary_os", p.m_chams.onshot.secondary.color );
					xui::slider_float( "fade##ft", p.m_chams.onshot_fade_time, 0.1f, 5.0f, "%.1f s" );
				} );
			}

			// PVS cull off: chams aparece no mapa todo (atraves das paredes)
			xui::checkbox( "render through walls##cm_pvs", subtab == 0 ? p.m_chams.enemy_through_walls : p.m_chams.team_through_walls );

			cham_row( "ragdolls##cm_rag", "##primary_ragdoll", "##col_primary_ragdoll", chams_ragdoll.primary, none );
			cham_row( "ragdolls (walls)##cm_rag", "##secondary_ragdoll", "##col_secondary_ragdoll", chams_ragdoll.secondary, none );

			detail::draw_dissolve( subtab == 0 ? "enemy" : "team", subtab == 0 ? p.m_chams.enemy_dissolve : p.m_chams.team_dissolve );

			// convar global (ragdoll_gravity_scale): nao e por time
			xui::checkbox( "ragdoll anti-gravity", settings::g_misc.m_ragdoll_gravity.enabled );
			if ( xui::begin_popup( "##ragdoll_gravity_popup", 220.0f ) )
			{
				xui::slider_float( "gravity##rg", settings::g_misc.m_ragdoll_gravity.scale.value, -2.0f, 1.0f, "%.2f" );
				xui::end_popup( );
			}

			xui::checkbox( "glow", glow.enabled );
			detail::draw_glow_options( "glow" );
			xui::inline_color( "##glow_color", glow.color );
			xui::checkbox( "ragdoll glow", glow_ragdoll.enabled );
			xui::inline_color( "##glow_rag_color", glow_ragdoll.color );

			xui::end_child( );
		};

		const auto card_local = [ & ]
		{
			if ( !xui::begin_child( "LOCAL MODEL##local_chams_glow", 0.0f ) )
			{
				return;
			}

			cham_row( "player##cm_local", "##primary_local_main", "##col_primary_local", p.m_chams.local.primary, none );
			cham_row( "behind walls##cm_local", "##secondary_local_main", "##col_secondary_local", p.m_chams.local.secondary, none );
			cham_row( "overlay##cm_local", "##overlay_local_main", "##col_overlay_local", p.m_chams.local.overlay, none );

			xui::checkbox( "lower opacity", esp.m_local_alpha.enabled );
			if ( xui::begin_popup( "##local_alpha_popup", 220.0f ) )
			{
				xui::slider_float( "opacity", esp.m_local_alpha.opacity, 0.0f, 1.0f, "%.2f" );
				xui::checkbox( "only when scoped", esp.m_local_alpha.only_scoped );
				xui::end_popup( );
			}

			xui::layout::separator( );

			cham_row( "ragdolls##cm_local_rag", "##primary_local_ragdoll", "##col_primary_local_rag", p.m_chams.local_ragdoll.primary, none );
			cham_row( "ragdolls (walls)##cm_local_rag", "##secondary_local_ragdoll", "##col_secondary_local_rag", p.m_chams.local_ragdoll.secondary, none );
			detail::draw_dissolve( "local", p.m_chams.local_dissolve );

			// mesma setting global mostrada nas outras subabas de players
			xui::checkbox( "ragdoll anti-gravity", settings::g_misc.m_ragdoll_gravity.enabled );
			if ( xui::begin_popup( "##ragdoll_gravity_local_popup", 220.0f ) )
			{
				xui::slider_float( "gravity##rg_local", settings::g_misc.m_ragdoll_gravity.scale.value, -2.0f, 1.0f, "%.2f" );
				xui::end_popup( );
			}

			xui::layout::separator( );

			xui::checkbox( "glow", p.m_glow.local.enabled );
			detail::draw_glow_options( "local_glow" );
			xui::inline_color( "##local_glow_color", p.m_glow.local.color );
			xui::checkbox( "ragdoll glow", p.m_glow.local_ragdoll.enabled );
			xui::inline_color( "##local_glow_rag_color", p.m_glow.local_ragdoll.color );

			xui::end_child( );
		};

		const auto card_viewmodel = [ & ]
		{
			if ( !xui::begin_child( "VIEWMODEL##viewmodel", 0.0f ) )
			{
				return;
			}

			cham_row( "Chams Weapon", "##primary_vm_weapon", "##col_vm_weapon", esp.m_viewmodel.weapon.primary, none );
			cham_row( "Weapon Overlay", "##overlay_vm_weapon", "##col_vm_weapon_ov", esp.m_viewmodel.weapon.overlay, none );

			xui::layout::separator( );

			cham_row( "Chams Arms", "##primary_vm_arms", "##col_vm_arms", esp.m_viewmodel.arms.primary, none );
			cham_row( "Arms Overlay", "##overlay_vm_arms", "##col_vm_arms_ov", esp.m_viewmodel.arms.overlay, none );
			xui::layout::separator( );
			cham_row( "Glove Chams", "##primary_vm_gloves", "##col_vm_gloves", esp.m_viewmodel.gloves, none );
			cham_row( "Glove Overlay", "##overlay_vm_gloves", "##col_vm_gloves_ov", esp.m_viewmodel.gloves_overlay, none );

			// aura (ref. "Gun aura"): RETIRADA 10-21 (features::esp::aura::k_retired).
			// Nenhum alvo marcado = so a arma. Cor do inline so vale com "custom color".
			if constexpr ( !features::esp::aura::k_retired )
			{
			xui::layout::separator( );
			auto& aura = esp.m_aura;
			xui::checkbox( "Aura", aura.enabled );
			if ( xui::begin_popup( "##aura_popup", 248.0f ) )
			{
				constexpr const char* k_aura_styles[ ]{ "fire", "spirit", "lightning", "rainbow", "void" };
				constexpr int k_aura_style_count{ static_cast< int >( std::size( k_aura_styles ) ) };
				static_assert( k_aura_style_count == features::esp::aura::k_style_count );
				aura.style.value = std::clamp( aura.style.value, 0, k_aura_style_count - 1 );
				xui::combo( "style##aura", aura.style.value, k_aura_styles, k_aura_style_count );
				xui::layout::separator( );
				xui::checkbox( "your gun##aura", aura.gun );
				xui::checkbox( "your arms##aura", aura.arms );
				xui::checkbox( "you (third person)##aura", aura.local );
				xui::checkbox( "enemies##aura", aura.enemies );
				xui::checkbox( "teammates##aura", aura.team );
				xui::layout::separator( );
				xui::slider_float( "size##aura", aura.size, 0.4f, 2.5f, "%.2fx" );
				xui::slider_float( "speed##aura", aura.speed, 0.0f, 3.0f, "%.2fx" );
				xui::slider_float( "intensity##aura", aura.intensity, 0.1f, 2.0f, "%.2f" );
				xui::checkbox( "custom color##aura", aura.custom_color );
				xui::end_popup( );
			}
			xui::inline_color( "##col_aura", aura.color );
			}

			xui::end_child( );
		};

		const auto card_accessories = [ & ]
		{
			if ( !xui::begin_child( "ACCESSORIES##local_accessories", 0.0f ) )
			{
				return;
			}

			auto& accessories = esp.m_local_accessories;
			xui::checkbox( "accessories", accessories.enabled );
			xui::combo( "hat##local_accessories", accessories.hat.value, features::misc::accessory_models::hat_names,
				static_cast<int>( std::size( features::misc::accessory_models::hat_names ) ), xui::layout::item_width( ) - 30.0f );
			const auto fit_popup = []( const char* id, settings::esp::local_accessories::fit& fit )
			{
				if ( xui::begin_popup( id, 240.0f ) )
				{
					xui::slider_float( "size", fit.scale, 0.25f, 3.0f, "%.2fx" );
					xui::slider_float( "height", fit.height, -15.0f, 15.0f, "%.1f" );
					xui::slider_float( "forward", fit.forward, -15.0f, 15.0f, "%.1f" );
					xui::slider_float( "side", fit.side, -15.0f, 15.0f, "%.1f" );
					xui::slider_float( "pitch", fit.pitch, -180.0f, 180.0f, "%.0f" );
					xui::slider_float( "yaw", fit.yaw, -180.0f, 180.0f, "%.0f" );
					xui::slider_float( "roll", fit.roll, -180.0f, 180.0f, "%.0f" );
					xui::end_popup( );
				}
			};
			fit_popup( "##local_hat_fit", accessories.hat_fit );
			xui::combo( "eyewear##local_accessories", accessories.eyewear.value, features::misc::accessory_models::eyewear_names,
				static_cast<int>( std::size( features::misc::accessory_models::eyewear_names ) ), xui::layout::item_width( ) - 30.0f );
			fit_popup( "##local_eyewear_fit", accessories.eyewear_fit );

			xui::end_child( );
		};

		// ── colunas ─────────────────────────────────────────────────────────
		// coluna rolavel de cards; `card_w` e a largura visivel (a calha fica por fora)
		const auto column = [ & ]( const char* id, float x, float card_w, auto&& cards )
		{
			xui::layout::set_cursor( x - this->m_x, cards_y - this->m_y );
			if ( xui::begin_column( id, card_w + k_gutter, cards_h ) )
			{
				cards( );
				xui::end_column( );
			}
		};

		// Card do preview: o MESMO vidro dos outros cards (begin_child), um pouco
		// mais transparente pro jogo aparecer atras do modelo. O conteudo e
		// desenhado depois do end_child, no escopo de id da pagina: os popups
		// dos elementos abrem la e precisam do mesmo escopo.
		const auto preview_card = [ & ]( float x, float w )
		{
			auto view = xui::rect{ x, cards_y, w, cards_h };
			const auto saved_bg = c.style.card_glass_bg;
			c.style.card_glass_bg.a = static_cast< std::uint8_t >( static_cast< float >( saved_bg.a ) * 0.76f );
			xui::layout::set_cursor( x - this->m_x, cards_y - this->m_y );
			if ( xui::begin_child( "##players_preview_card", w, cards_h ) )
			{
				if ( const auto* win = xui::layout::current_window_const( ) )
				{
					view = win->bounds;
				}
				xui::end_child( );
			}
			c.style.card_glass_bg = saved_bg;
			this->draw_players_preview( view );
		};

		if ( has_overlay )
		{
			if ( three_cols )
			{
				// mockup: 290 | 320 | 290 em 932. No corpo de 780 (o de hoje) da
				// 234 | 280 | 234: o preview segura 280 ate os lados baterem em 230;
				// mais estreito que isso quem cede e ele (ate 240), depois os lados
				const auto avail_w = page_w - k_card_gap * 2.0f;
				auto side_w = std::max( avail_w * 0.3223f, 230.0f );
				if ( avail_w - side_w * 2.0f < 280.0f )
				{
					side_w = std::max( ( avail_w - 280.0f ) * 0.5f, std::min( 230.0f, ( avail_w - 240.0f ) * 0.5f ) );
				}
				side_w = std::floor( side_w );
				const auto mid_w = std::floor( avail_w - side_w * 2.0f );
				column( "##player_col_left", page_x, side_w, card_main );
				column( "##player_col_right", page_x + side_w + mid_w + k_card_gap * 2.0f, side_w, card_model );
				// a busca indexa so os cards: o preview nao tem widget pra achar
				if ( !crawling )
				{
					preview_card( page_x + side_w + k_card_gap, mid_w );
				}
			}
			else
			{
				const auto prev_w = std::floor( std::clamp( page_w * 0.42f, 260.0f, 340.0f ) );
				const auto left_w = std::max( 0.0f, page_w - k_card_gap - prev_w );
				column( "##player_col_left", page_x, left_w, [ & ]
				{
					card_main( );
					card_model( );
				} );
				if ( !crawling )
				{
					preview_card( page_x + left_w + k_card_gap, prev_w );
				}
			}
		}
		else if ( three_cols )
		{
			const auto third_w = std::floor( ( page_w - k_card_gap * 2.0f ) / 3.0f );
			column( "##player_col_left", page_x, third_w, card_local );
			column( "##player_col_mid", page_x + third_w + k_card_gap, third_w, card_viewmodel );
			column( "##player_col_right", page_x + ( third_w + k_card_gap ) * 2.0f, third_w, card_accessories );
		}
		else
		{
			const auto half_w = std::floor( ( page_w - k_card_gap ) * 0.5f );
			column( "##player_col_left", page_x, half_w, card_local );
			column( "##player_col_right", page_x + half_w + k_card_gap, half_w, [ & ]
			{
				card_viewmodel( );
				card_accessories( );
			} );
		}

		if ( crawling )
		{
			return;
		}

		// ── seletor de time: [Enemies | Teammates | Local] [pessoa+] ────────
		{
			auto& dl = xui::draw::current( );
			constexpr const char* k_team_names[ ]{ "Enemies", "Teammates", "Local" };
			constexpr auto k_inset{ 3.0f };
			constexpr auto k_seg_gap{ 2.0f };
			constexpr auto k_seg_pad{ 14.0f };
			const auto can_click = this->m_open && !c.overlay_blocking( ) && !this->search_swallows_mouse( );
			auto* f_bold = g_fonts.nav_bold ? g_fonts.nav_bold : g_fonts.inter_bold[ fonts::size::petite ];
			auto* f_regular = g_fonts.nav_regular ? g_fonts.nav_regular : g_fonts.inter_medium[ fonts::size::petite ];

			// mesmo vidro da sub-barra e dos cards (cena desfocada + tinta + filete)
			const auto glass = [ & ]( const xui::rect& r )
			{
				const auto rr = r.h * 0.5f;
				dl.rect_filled_blurred( r.x, r.y, r.w, r.h, xdraw::corner_radius{ rr } );
				dl.rect_filled( r.x, r.y, r.w, r.h, st.card_glass_bg, xdraw::corner_radius{ rr } );
				dl.rect( r.x, r.y, r.w, r.h, st.card_glass_border, xdraw::corner_radius{ rr }, 1.0f );
			};

			// largura pelo negrito (o ativo): trocar de time nao mexe no layout
			float widths[ 3 ]{};
			auto total = k_inset * 2.0f + k_seg_gap * 2.0f;
			for ( int i = 0; i < 3; ++i )
			{
				widths[ i ] = std::floor( xdraw::measure_text( k_team_names[ i ], f_bold ).first + k_seg_pad * 2.0f );
				total += widths[ i ];
			}

			// so a pilula e centrada: o [pessoa+] some no Local e ela nao pode pular
			const auto bar = xui::rect{ std::floor( page_x + ( page_w - total ) * 0.5f ), std::floor( this->m_body_y ), total, k_bar_h };
			const auto seg_h = k_bar_h - k_inset * 2.0f;
			glass( bar );

			float xs[ 3 ]{};
			auto sx = bar.x + k_inset;
			for ( int i = 0; i < 3; ++i )
			{
				xs[ i ] = sx;
				sx += widths[ i ] + k_seg_gap;
			}

			// polegar deslizante, relativo a pilula (nao fica pra tras no arraste do menu)
			const auto thumb_x = xui::anim::lerp( xui::fnv1a( "players_team_thumb_x" ), xs[ subtab ] - bar.x, 18.0f, xs[ subtab ] - bar.x );
			const auto thumb_w = xui::anim::lerp( xui::fnv1a( "players_team_thumb_w" ), widths[ subtab ], 18.0f, widths[ subtab ] );
			dl.rect_filled( bar.x + thumb_x, bar.y + k_inset, thumb_w, seg_h, st.control_on, xdraw::corner_radius{ seg_h * 0.5f } );

			for ( int i = 0; i < 3; ++i )
			{
				const auto seg = xui::rect{ xs[ i ], bar.y + k_inset, widths[ i ], seg_h };
				const auto hovered = can_click && input.in_rect( seg );
				if ( hovered && input.mouse_clicked && i != subtab )
				{
					this->m_subtab = i;
				}

				const auto on = i == subtab;
				const auto hv = xui::anim::lerp( xui::fnv1a( "players_team_seg" ) + static_cast< std::uintptr_t >( i ), hovered ? 1.0f : 0.0f, 16.0f );
				auto* font = on ? f_bold : f_regular;
				const auto [tw, th] = xdraw::measure_text( k_team_names[ i ], font );
				dl.text( std::floor( seg.x + ( seg.w - tw ) * 0.5f ), std::floor( seg.y + ( seg.h - th ) * 0.5f ), k_team_names[ i ],
					on ? xdraw::color{ 255, 255, 255, 255 } : xui::lerp( st.text_dim, st.text, hv * 0.7f ), font );
			}

			// [pessoa+]: popup "ESP Items" — unico lugar que liga/desliga os elementos
			if ( has_overlay )
			{
				const auto r = xui::rect{ bar.right( ) + 8.0f, bar.y, k_bar_h, k_bar_h };
				const auto items_open = xui::popup_open( "##esp_items" );
				const auto hov = can_click && input.in_rect( r );
				const auto h = xui::anim::lerp( xui::fnv1a( "nl_esp_items_btn" ), ( hov || items_open ) ? 1.0f : 0.0f, 16.0f );
				glass( r );
				dl.rect_filled( r.x + k_inset, r.y + k_inset, r.w - k_inset * 2.0f, r.h - k_inset * 2.0f,
					st.text.alpha( static_cast< std::uint8_t >( 40.0f * h ) ), xdraw::corner_radius{ seg_h * 0.5f } );
				draw_person( dl, r.center_x( ), r.center_y( ), xui::lerp( st.text_dim, items_open ? st.accent : st.text, h ), true );
				if ( hov && input.mouse_clicked && !items_open )
				{
					xui::open_popup( "##esp_items", r, 282.0f );
				}
				g_pv.items_anchor = r;
			}

			// ESP Items (chips); botao direito num chip abre as opcoes daquele item
			if ( has_overlay )
			{
				xui::rect chip_rect{};
				auto want_opts{ -1 };
				if ( xui::begin_popup_anchored( "##esp_items", 282.0f, g_pv.items_anchor, "ESP Items" ) )
				{
					want_opts = draw_esp_items( ov, chip_rect );
					xui::end_popup( );
				}
				if ( want_opts >= 0 )
				{
					xui::overlays::close( xui::make_id( "##esp_items" ) );
					g_pv.opts_elem = want_opts;
					g_pv.opts_anchor = chip_rect;
					xui::open_popup( "##esp_elem_opts", chip_rect, 236.0f );
				}

				if ( g_pv.opts_elem >= 0 && g_pv.opts_elem < e_count )
				{
					if ( xui::begin_popup_anchored( "##esp_elem_opts", 236.0f, g_pv.opts_anchor, k_elem_titles[ g_pv.opts_elem ] ) )
					{
						draw_elem_options( g_pv.opts_elem, ov, nullptr );
						xui::end_popup( );
					}
				}
			}
		}

		if ( has_overlay && oof_preview.value )
			features::esp::player::g_overlay.draw_oof_preview( ov.m_oof_arrow );
	}

} // namespace rendering
