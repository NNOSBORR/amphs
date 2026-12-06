#include <pch/pch.hpp>
#include <core/settings.hpp>
#include <core/features/features.hpp>
#include <utilities/manual_resolver/manual_resolver.hpp>
#include <core/features/esp/item_geometry.hpp>
#include <core/features/esp/projectile_state.hpp>
#include <core/features/esp/oof_shapes.hpp>
#include <core/systems/material_presets.hpp>
#include <core/features/preview/preview.hpp>
#include <core/features/preview/comparison_view.hpp>
#include <core/features/world/atmosphere.hpp>
#include <core/features/world/sky_shader.hpp>
#include <core/features/world/night_lights.hpp>
#include <core/features/world/deep_snow.hpp>

#include "../../rendering.hpp"
#include "chams_material_picker.hpp"
#include "shader_sky_picker.hpp"
#include "world_theme_picker.hpp"

namespace rendering {

	namespace world_ui {
		// Estado da pagina world esp fora do draw_world: o submit do preview 3D
		// roda depois da janela e precisa saber a secao/classe abertas.
		int section{}, item_group{}, proj_group{};
		int preview_layer{ 1 };        // painel unico (sem par): 0 = invisivel, 1 = visivel
		float preview_split{ 0.5f };   // divisor invisivel|visivel arrastavel
		float stage_w{ 238.0f }, stage_h{ 196.0f };
		bool items_visible{};          // card PREVIEW desenhado neste frame

		// Popup "custom skies" (custom_color): tint do ceu/nuvens/sol do mapa + live sky
		// (camadas do sky_prelude.hlsli). Mesmas cores pros dois: com o live sky ligado
		// nuvem/sol do mapa somem e as cores vao pras camadas (sky_shader fill_live).
		int sky_tab{};


		void sky_section( const char* title )
		{
			xui::layout::spacing( 4.0f );
			xui::text( title, tokens::col_text_dim );
		}

		// Toggle de camada: ligar uma camada liga o live sky junto (senao nada aparece).
		void layer_toggle( const char* label, xui::setting& s, settings::world::scene::skyboxing& sk )
		{
			if ( xui::checkbox( label, s ) && s.value )
				sk.live_sky.value = true;
		}

		// Domo do sol visto de cima: centro = zenite, borda = horizonte (anel de fora
		// = ate -10 graus), angulo = direcao (0 em cima = +X do mapa, sentido de
		// rotacao igual ao yaw do jogo). Arrastar move o astro (e passa pra custom);
		// duplo clique volta pro padrao. No "match map light" mostra o sol do mapa.
		void draw_sun_dome( settings::world::scene::skyboxing& sk )
		{
			constexpr float pi = std::numbers::pi_v<float>;
			auto& c = xui::ctx( );
			auto& input = c.input;
			auto& dl = xui::draw::current( );
			const auto w = xui::layout::avail( ).first;
			const auto r = xui::layout::item( w, 176.0f );
			const auto id = xui::make_id( "##sun_dome" );
			const float cx = std::floor( r.x + r.w * 0.5f ), cy = std::floor( r.y + 86.0f );
			const float R = 72.0f;
			const float outer = R * ( 100.0f / 90.0f );

			// posicao mostrada: sol do mapa (match) ou a custom
			float height = sk.live_orb_height.value, dir = sk.live_orb_direction.value;
			bool from_map = false;
			if ( sk.live_orb_position.value == 0 )
			{
				float md[ 3 ]{};
				if ( features::world::g_scene.sun_world_dir( md ) )
				{
					height = std::asin( std::clamp( md[ 2 ], -1.0f, 1.0f ) ) * 180.0f / pi;
					dir = std::atan2( md[ 1 ], md[ 0 ] ) * 180.0f / pi;
					from_map = true;
				}
			}

			const float mdx = input.mouse_x - cx, mdy = input.mouse_y - cy;
			const bool inside = mdx * mdx + mdy * mdy <= ( outer + 10.0f ) * ( outer + 10.0f );
			const bool hovered = !c.overlay_blocking( ) && input.in_rect( r ) && inside;
			if ( hovered && input.mouse_double_clicked )
			{
				sk.live_orb_height.value = 35.0f;
				sk.live_orb_direction.value = 120.0f;
			}
			else if ( hovered && input.mouse_clicked && c.active_slider == xui::null_id )
			{
				c.active_slider = id;
			}
			if ( c.active_slider == id )
			{
				c.active_window = xui::null_id;
				if ( input.mouse_down )
				{
					// tela: +X do mapa pra cima, +Y pra esquerda (visto de cima)
					const float dist = std::sqrt( mdx * mdx + mdy * mdy );
					float az = std::atan2( -mdx, -mdy ) * 180.0f / pi;
					if ( az < 0.0f ) az += 360.0f;
					sk.live_orb_direction.value = std::round( az );
					sk.live_orb_height.value = std::round( std::clamp( 90.0f - dist / R * 90.0f, -10.0f, 90.0f ) );
					sk.live_orb_position.value = 1;
					height = sk.live_orb_height.value;
					dir = sk.live_orb_direction.value;
					from_map = false;
				}
				else
				{
					c.active_slider = xui::null_id;
				}
			}

			// ceu: aneis do horizonte (cor de baixo) pro zenite (cor de cima)
			const auto lerp_col = [ ]( xdraw::color a, xdraw::color b, float t ) {
				const auto mix = [ t ]( std::uint8_t x, std::uint8_t y ) { return static_cast< std::uint8_t >( x + ( y - x ) * t ); };
				return xdraw::color{ mix( a.r, b.r ), mix( a.g, b.g ), mix( a.b, b.b ), 255 };
			};
			const auto low = sk.live_sky_bottom.value, high = sk.live_sky_top.value;
			dl.circle_filled( cx, cy, outer, xdraw::color{ 14, 15, 19, 255 } );
			for ( int k = 0; k < 8; ++k )
			{
				const float t = k / 7.0f;
				dl.circle_filled( cx, cy, R * ( 1.0f - t * 0.95f ), lerp_col( low, high, std::pow( t, 0.7f ) ) );
			}
			const auto guide = xdraw::color{ 255, 255, 255, 34 };
			dl.circle( cx, cy, R * ( 60.0f / 90.0f ), guide );
			dl.circle( cx, cy, R * ( 30.0f / 90.0f ), guide );
			dl.line( cx - R, cy, cx + R, cy, guide );
			dl.line( cx, cy - R, cx, cy + R, guide );
			const bool active = c.active_slider == id;
			dl.circle( cx, cy, R, active || hovered ? c.style.accent : xdraw::color{ 255, 255, 255, 90 }, 1.0f );
			dl.circle( cx, cy, outer, xdraw::color{ 255, 255, 255, 25 } );

			// rotulos de direcao (graus do yaw do mapa)
			constexpr const char* marks[ ]{ "0", "90", "180", "270" };
			for ( int k = 0; k < 4; ++k )
			{
				const float a = k * 0.5f * pi;
				const auto [tw, th] = xdraw::measure_text( marks[ k ] );
				const float tx = cx - std::sin( a ) * ( outer + 10.0f ) - tw * 0.5f;
				const float ty = cy - std::cos( a ) * ( outer + 10.0f ) - th * 0.5f;
				dl.text( std::floor( tx ), std::floor( ty ), marks[ k ], tokens::col_text_dim );
			}

			// astro
			const float a = dir * pi / 180.0f;
			const float rad = R * ( 90.0f - std::clamp( height, -10.0f, 90.0f ) ) / 90.0f;
			const float sx = cx - std::sin( a ) * rad, sy = cy - std::cos( a ) * rad;
			auto sun = sk.sun_color.value;
			sun.a = 255;
			dl.line( cx, cy, sx, sy, xdraw::color{ sun.r, sun.g, sun.b, 70 } );
			dl.circle_filled( sx, sy, 13.0f, xdraw::color{ sun.r, sun.g, sun.b, 28 } );
			dl.circle_filled( sx, sy, 9.0f, xdraw::color{ sun.r, sun.g, sun.b, 60 } );
			dl.circle_filled( sx, sy, 5.5f, sun );
			dl.circle( sx, sy, 5.5f, xdraw::color{ 0, 0, 0, 120 } );

			const auto info = from_map
				? std::format( "map sun   {:.0f} deg up   {:.0f} deg", height, dir < 0.0f ? dir + 360.0f : dir )
				: std::format( "{:.0f} deg up   {:.0f} deg", height, dir );
			const auto [iw, ih] = xdraw::measure_text( info );
			dl.text( std::floor( cx - iw * 0.5f ), std::floor( r.bottom( ) - ih ), info,
				active ? c.style.accent : tokens::col_text_dim );
			if ( hovered && !active )
			{
				constexpr const char* k_hint{ "drag the sun" };
				const auto [hw, hh] = xdraw::measure_text( k_hint );
				dl.text( std::floor( r.x + 2.0f ), std::floor( r.y + 2.0f ), k_hint, tokens::col_text_dim );
			}
		}

		void draw_custom_skies( settings::world::scene::skyboxing& sk )
		{
			constexpr const char* tabs[ ]{ "sky", "clouds", "sun", "storm", "aurora", "stars" };
			xui::segmented( "##custom_sky_tab", sky_tab, tabs, 6 );

			switch ( sky_tab )
			{
			case 0:
				xui::color_picker( "sky color##csky", sk.skybox_color.value, 0.0f, false );
				xui::layout::spacing( 4.0f );
				xui::checkbox( "live sky##csky", sk.live_sky );
				if ( !sk.live_sky.value )
				{
					xui::text( "procedural sky with clouds, sun, storm...", tokens::col_text_dim );
					break;
				}
				if ( !sk.shader_sky.value )
				{
					xui::color_picker( "zenith color##csky", sk.live_sky_top.value, 0.0f, false );
					xui::color_picker( "horizon color##csky", sk.live_sky_bottom.value, 0.0f, false );
				}
				xui::slider_float( "intensity##csky", sk.shader_sky_brightness.value, 0.0f, 16.0f, "%.2fx" );
				// ceu parado de proposito: com live sky o spin do shader sky fica desligado
				xui::text( sk.shader_sky.value ? "base: shader sky (sky stays still)" : "base: gradient (shader sky off)", tokens::col_text_dim );
				break;
			case 1:
			{
				constexpr const char* styles[ ]{ "puffy", "wispy", "layered" };
				xui::color_picker( "cloud color##csky", sk.cloud_color.value );
				xui::layout::spacing( 4.0f );
				layer_toggle( "cloud layer##csky", sk.live_clouds, sk );
				xui::combo( "style##csky_cloud", sk.live_cloud_style.value, styles, 3 );
				xui::slider_float( "amount##csky_cloud", sk.live_cloud_cover.value, 0.0f, 1.0f, "%.2f" );
				xui::slider_float( "size##csky_cloud", sk.live_cloud_size.value, 0.25f, 4.0f, "%.2fx" );
				xui::slider_float( "opacity##csky_cloud", sk.live_cloud_opacity.value, 0.0f, 1.0f, "%.2f" );
				xui::slider_float( "softness##csky_cloud", sk.live_cloud_softness.value, 0.0f, 1.0f, "%.2f" );
				xui::slider_float( "brightness##csky_cloud", sk.live_cloud_brightness.value, 0.0f, 3.0f, "%.2fx" );
				xui::slider_float( "horizon fade##csky_cloud", sk.live_cloud_horizon.value, 0.0f, 1.0f, "%.2f" );
				sky_section( "wind" );
				xui::slider_float( "speed##csky_cloud", sk.live_cloud_speed.value, 0.0f, 5.0f, "%.2fx" );
				xui::slider_float( "direction##csky_cloud", sk.live_cloud_drift.value, 0.0f, 360.0f, "%.0f deg" );
				break;
			}
			case 2:
			{
				constexpr const char* styles[ ]{ "sun", "moon", "ringed planet" };
				xui::color_picker( "sun color##csky", sk.sun_color.value, 0.0f, false );
				xui::layout::spacing( 4.0f );
				layer_toggle( "sky orb##csky", sk.live_orb, sk );
				xui::combo( "style##csky_orb", sk.live_orb_style.value, styles, 3 );
				if ( sk.live_orb_style.value == 1 )
					xui::slider_float( "moon phase##csky", sk.live_orb_phase.value, 0.0f, 1.0f, "%.2f" );
				xui::slider_float( "size##csky_orb", sk.live_orb_size.value, 0.2f, 6.0f, "%.2fx" );
				xui::slider_float( "glow##csky_orb", sk.live_orb_glow.value, 0.0f, 2.0f, "%.2f" );
				xui::slider_float( "brightness##csky_orb", sk.live_orb_brightness.value, 0.0f, 20.0f, "%.1f" );
				xui::layout::spacing( 4.0f );
				{
					constexpr const char* modes[ ]{ "match map light", "custom" };
					xui::combo( "position##csky_orb", sk.live_orb_position.value, modes, 2 );
				}
				draw_sun_dome( sk );
				if ( sk.live_orb_position.value == 1 )
				{
					xui::slider_float( "height##csky_orb", sk.live_orb_height.value, -10.0f, 90.0f, "%.0f deg" );
					xui::slider_float( "direction##csky_orb", sk.live_orb_direction.value, 0.0f, 360.0f, "%.0f deg" );
					xui::checkbox( "move shadows too##csky", sk.live_orb_shadows );
				}
				else
				{
					xui::text( "sits where the map's real sun is (shadows match)", tokens::col_text_dim );
				}
				break;
			}
			case 3:
				layer_toggle( "storm clouds##csky", sk.live_storm, sk );
				xui::checkbox( "lightning bolts##csky", sk.live_storm_bolts );
				xui::slider_float( "darkness##csky_storm", sk.live_storm_darkness.value, 0.0f, 1.0f, "%.2f" );
				xui::slider_float( "flashes##csky_storm", sk.live_storm_flashes.value, 0.0f, 3.0f, "%.2f/s" );
				xui::slider_float( "flash power##csky_storm", sk.live_storm_power.value, 0.0f, 4.0f, "%.2fx" );
				sky_section( "atmosphere" );
				layer_toggle( "horizon glow##csky", sk.live_horizon, sk );
				xui::color_picker( "glow color##csky", sk.live_horizon_color.value, 0.0f, false );
				xui::slider_float( "glow##csky_horizon", sk.live_horizon_glow.value, 0.0f, 3.0f, "%.2f" );
				xui::slider_float( "haze##csky_horizon", sk.live_haze.value, 0.0f, 1.0f, "%.2f" );
				layer_toggle( "rainbow##csky", sk.live_rainbow, sk );
				xui::slider_float( "strength##csky_rainbow", sk.live_rainbow_strength.value, 0.0f, 2.0f, "%.2f" );
				break;
			case 4:
				layer_toggle( "sky aurora##csky", sk.live_aurora, sk );
				xui::color_picker( "low color##csky_aurora", sk.live_aurora_color_a.value, 0.0f, false );
				xui::color_picker( "high color##csky_aurora", sk.live_aurora_color_b.value, 0.0f, false );
				xui::slider_float( "strength##csky_aurora", sk.live_aurora_strength.value, 0.0f, 4.0f, "%.2fx" );
				xui::slider_float( "speed##csky_aurora", sk.live_aurora_speed.value, 0.0f, 5.0f, "%.2fx" );
				xui::slider_float( "height##csky_aurora", sk.live_aurora_height.value, 0.3f, 3.0f, "%.2f" );
				xui::slider_float( "wave##csky_aurora", sk.live_aurora_wave.value, 0.0f, 3.0f, "%.2f" );
				break;
			default:
				layer_toggle( "shooting stars##csky", sk.live_meteors, sk );
				xui::slider_float( "rate##csky_meteor", sk.live_meteor_rate.value, 0.05f, 4.0f, "%.2f/s" );
				layer_toggle( "extra stars##csky", sk.live_stars, sk );
				xui::slider_float( "amount##csky_stars", sk.live_stars_amount.value, 0.0f, 1.0f, "%.2f" );
				break;
			}
		}
	}

	void menu::draw_world( float group_w ) const
	{
		auto& w = settings::g_world;

		const auto wx = this->m_x;
		const auto wy = this->m_y;
		const auto content_x = this->m_body_x;
		const auto body_y = this->m_body_y;
		const auto content_w = this->m_body_w;
		const auto col_w = ( content_w - tokens::gap ) * 0.5f;
		const auto right_x = content_x + col_w + tokens::gap;
		const auto body_h = this->m_body_h;

		// subabas 3..4 da aba visuals mapeiam para 0..1 do world (esp/scene);
		// removals viraram multicombo dentro do scene, entao nao ha subaba propria.
		const auto subtab = this->m_subtab - 3;

		// Base materials only; occluded layers resolve to the ignorez twin at apply
		// time. amphs additions sit at the end of the enum, so the combo maps
		// display index -> id through a table instead of casting the index.
		// (escopo de funcao: usado pelo item chams no subtab 0 e world chams no 1)
		constexpr const char* cham_material_names[ ]{
			"liquid", "metallic", "matte", "flat", "bloom", "outlines", "glow", "electric", "distortion", "hologram", "pearl",
			"shaded", "iridescent", "latex", "fresnel glow", "glass", "chrome", "crystal", "flow", "dark matter", "data", "purple glow", "metallic 2", "weed", "prism vortex (test)", "wireframe", "ghost"
		};
		constexpr settings::esp::cham_ids cham_material_ids[ ]{
			settings::esp::cham_ids::liquid, settings::esp::cham_ids::metallic, settings::esp::cham_ids::matte,
			settings::esp::cham_ids::flat, settings::esp::cham_ids::bloom, settings::esp::cham_ids::outlines,
			settings::esp::cham_ids::glow, settings::esp::cham_ids::electric, settings::esp::cham_ids::distortion,
			settings::esp::cham_ids::hologram, settings::esp::cham_ids::pearl,
			settings::esp::cham_ids::shaded, settings::esp::cham_ids::iridescent, settings::esp::cham_ids::latex,
			settings::esp::cham_ids::fresnel_glow, settings::esp::cham_ids::glass, settings::esp::cham_ids::chrome,
			settings::esp::cham_ids::crystal, settings::esp::cham_ids::flow, settings::esp::cham_ids::dark_matter,
			settings::esp::cham_ids::data, settings::esp::cham_ids::purple_glow, settings::esp::cham_ids::metallic2,
			settings::esp::cham_ids::weed, settings::esp::cham_ids::prism_vortex, settings::esp::cham_ids::wireframe, settings::esp::cham_ids::ghost
		};
		static_assert( std::size( cham_material_names ) == std::size( cham_material_ids ) );
		constexpr auto cham_material_count = static_cast< int >( std::size( cham_material_names ) );

		// The int overload of xui::combo keeps a pointer to the index inside the
		// combo overlay across frames — the index must live in static storage.
		auto draw_material_combo = [ & ]( const char* label, config::enm<settings::esp::cham_ids>& material, bool hidden = false )
			{
				material.value = settings::esp::to_visible_cham( material.value );
				std::vector<const char*> names{};
				std::vector<settings::esp::cham_ids> ids{};
				for (int i=0;i<cham_material_count;++i)
				{
					const auto id = cham_material_ids[i];
					if (hidden && id != settings::esp::cham_ids::flat &&
						settings::esp::to_occluded_cham(id) == settings::esp::cham_ids::flat_ignorez) continue;
					names.push_back(cham_material_names[i]); ids.push_back(id);
				}
				if (hidden && material.value != settings::esp::cham_ids::flat && !settings::esp::is_custom_cham(material.value) &&
					settings::esp::to_occluded_cham(material.value) == settings::esp::cham_ids::flat_ignorez)
					material.value = settings::esp::cham_ids::flat;

				// estaticos em "material", pack/presets do usuario na secao
				// "animated / custom" (presets sempre tem gemeo ignorez)
				chams_picker::draw( label, material.value, names, ids );
			};

		xui::layout::set_cursor( content_x - wx, body_y - wy );

		if ( subtab == 0 )
		{
			auto& item = settings::g_esp.m_item;
			auto& proj = settings::g_esp.m_projectile.m_overlay;
			auto& other = settings::g_esp.m_other;
			auto& section = world_ui::section;
			auto& item_group = world_ui::item_group;
			auto& proj_group = world_ui::proj_group;
			// UI-only: never saved or copied into real grenade settings.
			static xui::setting offscreen_preview{false};
			static config::val<float> preview_bearing{135.0f};
			// Secoes e classes ficam a vista (linhas de pilulas, como as subabas
			// la de cima) em vez de escondidas num combo "Configure".
			constexpr const char* sections[]{ "items", "grenades", "bomb & other" };
			constexpr const char* item_classes[]{ "pistols", "smgs", "rifles", "shotguns", "snipers", "utility" };
			constexpr const char* displays[]{ "Text", "Icon", "Text + icon" };
			constexpr int indicator_ids[]{ 0, 3, 4, 1, 5 };
			constexpr int k_sections = 3;
			constexpr float k_bar_h = 26.0f;
			// linha de pilulas: container sem fundo, sem padding e sem rolagem
			// (begin_column rola, e o espacamento do item estourava os 26px)
			const auto begin_bar = [ & ]( std::string_view id )
			{
				// Island: sem janela atras, a linha de pilulas ganha o proprio vidro
				// (o cursor ja esta no canto da barra: set_cursor logo antes)
				if ( !xui::search::crawling( ) )
				{
					if ( const auto* win = xui::layout::current_window_const( ) )
					{
						glass_panel( xui::draw::current( ), xui::rect{ std::floor( win->bounds.x + win->cursor_x ), std::floor( win->bounds.y + win->cursor_y ), content_w - 14.0f, k_bar_h }, k_bar_h * 0.5f, false );
					}
				}
				xui::push_style_color( xui::style_col::child_bg, xdraw::color{ 0, 0, 0, 0 } );
				xui::push_style_var( xui::style_var::window_pad_x, 0.0f );
				xui::push_style_var( xui::style_var::window_pad_y, 0.0f );
				// mesma borda direita dos cards, que reservam a calha da barra de rolagem
				const auto open = xui::begin_child( id, content_w - 14.0f, k_bar_h, false );
				xui::pop_style_var( 2 );
				xui::pop_style_color( 1 );
				return open;
			};
			const auto end_bar = [ ]
			{
				xui::push_style_color( xui::style_col::child_bg, xdraw::color{ 0, 0, 0, 0 } );
				xui::end_child( );
				xui::pop_style_color( 1 );
			};

			// A busca indexa o que esta desenhado, e aqui so a secao escolhida
			// e desenhada. No crawl passa pelas 3 (cada item guarda a secao
			// dele); ao navegar ate um resultado a pilula troca.
			const auto crawl = xui::search::crawling( );
			if ( !crawl && s_nav_section >= 0 )
			{
				section = std::clamp( s_nav_section, 0, k_sections - 1 );
				s_nav_section = -1;
			}
			section = std::clamp( section, 0, k_sections - 1 );
			const auto saved_section = section;
			struct section_restore
			{
				int& section;
				int saved;
				bool active;
				~section_restore( ) { if ( active ) section = saved; s_probe_section = -1; s_probe_section_name = nullptr; }
			} restore{ section, saved_section, crawl };

			for ( auto pass = crawl ? 0 : saved_section; pass <= ( crawl ? k_sections - 1 : saved_section ); ++pass )
			{
			section = pass;
			auto y = body_y;

			// ── secao (items / grenades / bomb & other) ──
			if ( pass == ( crawl ? 0 : saved_section ) )
			{
				s_probe_section = -1;
				xui::layout::set_cursor( content_x - wx, y - wy );
				if ( begin_bar( "##world_esp_sections" ) )
				{
					xui::segmented( "##world_esp_section", section, sections, k_sections, k_bar_h );
					end_bar( );
				}
			}
			y += k_bar_h + 6.0f;
			if ( crawl )
			{
				s_probe_section = pass;
				s_probe_section_name = sections[ pass ];
			}

			// ── classe (so items; grenades e global, layout do neverlose) ──
			if ( section == 0 )
			{
				xui::layout::set_cursor( content_x - wx, y - wy );
				if ( begin_bar( "##world_esp_classes" ) )
				{
					xui::segmented( "##world_esp_item_class", item_group, item_classes, 6, k_bar_h );
					end_bar( );
				}
				y += k_bar_h + tokens::gap;
			}
			else
			{
				y += tokens::gap - 6.0f;
			}
			const auto cols_h = body_h - ( y - body_y );

			xui::push_id( static_cast<std::uintptr_t>( section + 700 ) );

			// ───────────────────────── items ─────────────────────────
			if ( section == 0 )
			{
				xui::push_id( static_cast<std::uintptr_t>( item_group + 1 ) );
				auto& g = item.m_overlay.get_group( item_group );
				auto& chams = item.m_chams.groups[ item_group ];

				xui::layout::set_cursor( content_x - wx, y - wy );
				if ( xui::begin_column( "##world_items_left", col_w, cols_h ) )
				{
					if ( xui::begin_child( "OVERLAY##world_items_overlay", 0.0f ) )
					{
						xui::checkbox( "Item ESP", item.m_overlay.group_toggle( item_group ) );
						if ( xui::begin_popup( "##item_esp_popup", 240.0f ) )
						{
							xui::combo( "Display", g.display.value, displays, 3 );
							xui::slider_float( "Max distance", g.max_distance, 1.0f, 200.0f, "%.0fm" );
							xui::color_picker( "Text color", g.text_color );
							xui::color_picker( "Icon color", g.icon_color );
							xui::end_popup( );
						}
						xui::checkbox( "Box", g.box );
						if ( xui::begin_popup( "##item_box_popup", 240.0f ) )
						{
							xui::color_picker( "Box color", g.box_color );
							xui::slider_float( "Box thickness", g.box_thickness, 0.5f, 3.0f, "%.1f" );
							xui::end_popup( );
						}
						xui::end_child( );
					}
					if ( xui::begin_child( "CHAMS##world_items_chams", 0.0f ) )
					{
						xui::checkbox( "Visible chams", chams.primary.enabled );
						if ( xui::begin_popup( "##item_vis_chams_popup", 260.0f ) )
						{
							draw_material_combo( "Material##visible", chams.primary.material );
							xui::color_picker( "Color##visible", chams.primary.color );
							xui::end_popup( );
						}
						xui::checkbox( "Invisible chams", chams.secondary.enabled );
						if ( xui::begin_popup( "##item_inv_chams_popup", 260.0f ) )
						{
							draw_material_combo( "Material##invisible", chams.secondary.material, true );
							xui::color_picker( "Color##invisible", chams.secondary.color );
							xui::end_popup( );
						}
						xui::checkbox( "Item glow", item.m_glow.group_toggle( item_group ) );
						if ( xui::begin_popup( "##item_glow_popup", 240.0f ) )
						{
							xui::color_picker( "Glow color", item.m_glow.groups[ item_group ].color );
							xui::end_popup( );
						}
						static auto applied_at = std::chrono::steady_clock::time_point{};
						xui::layout::separator( );
						xui::push_style_color( xui::style_col::button_border, tokens::col_text_dim.alpha( 46 ) );
						const bool apply_all = xui::button( "Apply to all classes", xui::layout::avail( ).first, 26.0f );
						xui::pop_style_color( 1 );
						if ( apply_all )
						{
							features::esp::item_geometry::apply_display_to_all( item.m_overlay, static_cast<unsigned>( item_group ) );
							features::esp::item_geometry::apply_appearance_to_all( item, static_cast<unsigned>( item_group ) );
							applied_at = std::chrono::steady_clock::now( );
						}
						if ( std::chrono::duration<float>( std::chrono::steady_clock::now( ) - applied_at ).count( ) < 2.5f )
							xui::text( "Applied to all classes.", { 160, 190, 240, 255 } );
						xui::end_child( );
					}
					xui::end_column( );
				}

				xui::layout::set_cursor( right_x - wx, y - wy );
				if ( xui::begin_column( "##world_items_right", col_w, cols_h ) )
				{
					if ( xui::begin_child( "PREVIEW##world_items_preview", 0.0f ) )
					{
						if ( !crawl )
						{
							world_ui::items_visible = true;
							this->draw_item_preview( item_group );
						}
						xui::end_child( );
					}
					xui::end_column( );
				}
				xui::pop_id( );
			}
			// ───────────────────────── grenades ─────────────────────────
			// Layout do neverlose (10-28): linhas com icone + cor + switch e "..."
			// com o resto. As opcoes por tipo (he/flash/smoke/molotov/decoy) viraram
			// globais: o switch escreve em todos os tipos e mostra "ligado" se algum
			// estiver. Os campos por tipo continuam no config.
			else if ( section == 1 )
			{
				auto& colors = proj.m_grenade_colors;
				auto& traj = settings::g_misc.m_projectile_trajectory;
				auto& trail = settings::g_esp.m_projectile.m_trail;
				auto& area = proj.m_smoke_area;
				auto& fire = proj.m_infernos;
				auto& pfire = proj.m_projectile_inferno;
				constexpr int k_groups = 5;
				constexpr int k_indicators = settings::esp::projectile::overlay::indicator::k_group_count;

				// switch "de todos": proxy so de UI, sincronizado a cada frame
				const auto all_switch = [ & ]( std::string_view label, xui::setting& proxy, bool any, auto&& set )
					{
						proxy.value = any;
						if ( xui::checkbox( label, proxy ) )
							set( proxy.value );
					};
				const auto any_group = [ & ]( auto&& pred ) { for ( auto i = 0; i < k_groups; ++i ) if ( pred( proj.get_group( i ) ) ) return true; return false; };
				const auto any_ind = [ & ]( auto&& pred ) { for ( auto i = 0; i < k_indicators; ++i ) if ( pred( proj.m_indicator.get_group( i ) ) ) return true; return false; };
				const auto each_group = [ & ]( auto&& fn ) { for ( auto i = 0; i < k_groups; ++i ) fn( proj.get_group( i ) ); };
				const auto each_ind = [ & ]( auto&& fn ) { for ( auto i = 0; i < k_indicators; ++i ) fn( proj.m_indicator.get_group( i ) ); };
				using display_type = settings::esp::projectile::overlay::group::display_type;

				static xui::setting p_enabled{ false }, p_icon{ false }, p_text{ false }, p_progress{ false }, p_time{ false },
					p_distance{ false }, p_glow{ false }, p_effect_icon{ false }, p_offscreen{ false }, p_dmg_self{ false }, p_dmg_enemy{ false },
					p_held_fire{ false };

				xui::layout::set_cursor( content_x - wx, y - wy );
				if ( xui::begin_column( "##world_nades_left", col_w, cols_h ) )
				{
					if ( xui::begin_child( "GRENADES##world_nades_main", 0.0f ) )
					{
						// ── Enabled: ESP da granada em voo + indicador de queda ──
						auto any_active{ false };
						for ( auto i = 0u; i < static_cast< unsigned >( k_groups ); ++i )
							any_active |= proj.is_active( i );
						all_switch( "Enabled##nades_enabled", p_enabled, any_active,
							[ & ]( bool v ) { for ( auto i = 0u; i < static_cast< unsigned >( k_groups ); ++i ) proj.group_toggle( i ).value = v; } );
						if ( xui::begin_popup( "##nades_enabled_popup", 250.0f ) )
						{
							all_switch( "Icon##nades_icon", p_icon, any_group( [ ]( auto& g ) { return g.display.value != display_type::text; } ), [ & ]( bool v )
								{
									each_group( [ & ]( auto& g )
										{
											const auto text = g.display.value != display_type::icon;
											g.display.value = v ? ( text ? display_type::text_and_icon : display_type::icon ) : display_type::text;
										} );
								} );
							all_switch( "Text##nades_text", p_text, any_group( [ ]( auto& g ) { return g.display.value != display_type::icon; } ), [ & ]( bool v )
								{
									each_group( [ & ]( auto& g )
										{
											const auto icon = g.display.value != display_type::text;
											g.display.value = v ? ( icon ? display_type::text_and_icon : display_type::text ) : display_type::icon;
										} );
								} );
							all_switch( "Progress Bar##nades_progress", p_progress, any_ind( [ ]( auto& g ) { return g.enabled.value; } ), [ & ]( bool v ) { each_ind( [ & ]( auto& g ) { g.enabled.value = v; } ); } );
							all_switch( "Time Remaining##nades_time", p_time, any_ind( [ ]( auto& g ) { return g.timer.value; } ), [ & ]( bool v ) { each_ind( [ & ]( auto& g ) { g.timer.value = v; } ); } );
							all_switch( "Distance##nades_distance", p_distance, any_ind( [ ]( auto& g ) { return g.show_distance.value; } ), [ & ]( bool v ) { each_ind( [ & ]( auto& g ) { g.show_distance.value = v; } ); } );
							all_switch( "Glow##nades_glow", p_glow, any_ind( [ ]( auto& g ) { return g.glow.value; } ), [ & ]( bool v ) { each_ind( [ & ]( auto& g ) { g.glow.value = v; } ); } );
							xui::checkbox( "Trajectory##nades_thrown", traj.thrown );
							all_switch( "Effect Icon##nades_effect_icon", p_effect_icon, any_ind( [ ]( auto& g ) { return g.effect_icon.value; } ), [ & ]( bool v ) { each_ind( [ & ]( auto& g ) { g.effect_icon.value = v; } ); } );
							xui::layout::separator( );
							{
								// estilo/cores do indicador: le do HE, grava em todos
								auto& ref = proj.m_indicator.get_group( 0 );
								constexpr const char* k_indicator_styles[ ]{ "Modern", "Minimal", "Pill" };
								static int style_item{};
								if ( !xui::overlays::find( xui::make_id( "Style##nades_style" ) ) )
									style_item = std::clamp( ref.style.value, 1, 3 ) - 1;
								if ( xui::combo( "Style##nades_style", style_item, k_indicator_styles, 3 ) )
									each_ind( [ & ]( auto& g ) { g.style.value = style_item + 1; } );
								auto ring = ref.arc_color.value, icon = ref.icon_color.value, bg = ref.background_color.value;
								if ( xui::color_picker( "Ring color##nades", ring ) ) each_ind( [ & ]( auto& g ) { g.arc_color.value = ring; } );
								if ( xui::color_picker( "Icon / text color##nades", icon ) ) each_ind( [ & ]( auto& g ) { g.icon_color.value = icon; } );
								if ( xui::color_picker( "Background color##nades", bg ) ) each_ind( [ & ]( auto& g ) { g.background_color.value = bg; } );
								auto thick = ref.ring_thickness.value;
								if ( xui::slider_float( "Ring thickness##nades", thick, 1.0f, 5.0f, "%.1fpx" ) ) each_ind( [ & ]( auto& g ) { g.ring_thickness.value = thick; } );
								auto glow = ref.glow_strength.value;
								if ( xui::slider_float( "Glow strength##nades", glow, 0.1f, 1.0f, "%.2f" ) ) each_ind( [ & ]( auto& g ) { g.glow_strength.value = glow; } );
								auto dist = proj.get_group( 0 ).max_distance.value;
								if ( xui::slider_float( "Max distance##nades", dist, 1.0f, 200.0f, "%.0fm" ) ) each_group( [ & ]( auto& g ) { g.max_distance.value = dist; } );
							}
							xui::end_popup( );
						}
						{
							auto col = proj.get_group( 0 ).icon_color.value;
							if ( xui::inline_color( "##nades_icon_color", col ) )
								each_group( [ & ]( auto& g ) { g.icon_color.value = col; g.text_color.value = col; } );
						}
						xui::layout::separator( );

						// ── areas no chao ──
						xui::checkbox( "Smoke Radius", area.enabled );
						if ( xui::begin_popup( "##smoke_radius_popup", 240.0f ) )
						{
							xui::color_picker( "Outline color##smoke_radius", area.outline_color );
							xui::checkbox( "Animated pulse##smoke_radius", area.animate );
							xui::checkbox( "Glow##smoke_radius", area.glow );
							if ( area.glow.value ) xui::slider_float( "Glow strength##smoke_radius", area.glow_strength, 0.1f, 1.0f, "%.2f" );
							// so vale se a grade de voxels nao estiver disponivel (update do jogo)
							xui::slider_float( "Fallback radius##smoke_radius", area.radius, 80.0f, 220.0f, "%.0fu" );
							xui::end_popup( );
						}
						xui::inline_color( "##smoke_radius_fill", area.fill_color );

						xui::checkbox( "Inferno Radius", proj.inferno );
						if ( xui::begin_popup( "##inferno_radius_popup", 250.0f ) )
						{
							xui::color_picker( "Lethal outline##inferno_radius", fire.outline_color );
							xui::color_picker( "Safe outline##inferno_radius", fire.safe_outline_color );
							xui::slider_float( "Outline thickness##inferno_radius", fire.outline_thickness, 0.5f, 1.5f, "%.1f" );
							xui::checkbox( "Animated pulse##inferno_radius", fire.animate );
							xui::checkbox( "Glow##inferno_radius", fire.glow );
							if ( fire.glow.value ) xui::slider_float( "Glow strength##inferno_radius", fire.glow_strength, 0.1f, 1.0f, "%.2f" );
							xui::end_popup( );
						}
						xui::inline_color_pair( "##inferno_radius_fill", fire.fill_color, fire.safe_fill_color );

						xui::checkbox( "Projectile Inferno Radius", pfire.enabled );
						if ( xui::begin_popup( "##projectile_inferno_popup", 250.0f ) )
						{
							xui::color_picker( "Lethal outline##projectile_inferno", pfire.outline_color );
							xui::color_picker( "Safe outline##projectile_inferno", pfire.safe_outline_color );
							all_switch( "Held molotov##projectile_inferno", p_held_fire, !pfire.hide_held.value, [ & ]( bool v ) { pfire.hide_held.value = !v; } );
							xui::text( "Estimate: the server rolls each flame.", tokens::col_text_dim );
							xui::end_popup( );
						}
						xui::inline_color_pair( "##projectile_inferno_fill", pfire.fill_color, pfire.safe_fill_color );
						xui::layout::separator( );

						// ── cor de verdade dos efeitos (features/world/grenade_colors.hpp) ──
						xui::checkbox( "Colorize Smoke", colors.smoke );
						if ( xui::begin_popup( "##colorize_smoke_popup", 240.0f ) )
						{
							// opacidade real da smoke (features/world/smoke_alpha.hpp)
							xui::checkbox( "Smoke transparency", colors.smoke_transparency );
							if ( colors.smoke_transparency.value )
								xui::slider_float( "Opacity##smoke_density", colors.smoke_density, 5.0f, 100.0f, "%.0f%%" );
							xui::end_popup( );
						}
						xui::inline_color( "##colorize_smoke_color", colors.smoke_color );

						xui::checkbox( "Colorize Molotov", colors.fire );
						if ( xui::begin_popup( "##colorize_molotov_popup", 240.0f ) )
						{
							xui::slider_float( "Brightness##fire_color", colors.fire_brightness, 0.2f, 4.0f, "%.1fx" );
							xui::end_popup( );
						}
						xui::inline_color( "##colorize_molotov_color", colors.fire_color );

						xui::checkbox( "Colorize Explosion", colors.explosion );
						if ( xui::begin_popup( "##colorize_explosion_popup", 240.0f ) )
						{
							xui::slider_float( "Brightness##explosion_color", colors.explosion_brightness, 0.2f, 4.0f, "%.1fx" );
							xui::end_popup( );
						}
						xui::inline_color( "##colorize_explosion_color", colors.explosion_color );

						xui::checkbox( "Colorize Flash", colors.flash );
						xui::inline_color( "##colorize_flash_color", colors.flash_color );
						xui::layout::separator( );

						// ── Effects: rastro de particula real (features/world/nade_trail.hpp) ──
						xui::checkbox( "Effects", trail.enabled );
						if ( xui::begin_popup( "##nade_effects_popup", 260.0f ) )
						{
							constexpr const char* trail_styles[ ]{ "glow ribbon", "smoke trail", "sparks", "comet" };
							static_assert( std::size( trail_styles ) == settings::esp::projectile::trail::k_style_count );
							xui::combo( "Style##nadetrail", trail.style.value, trail_styles, settings::esp::projectile::trail::k_style_count );
							xui::color_picker( "HE grenade##nadetrail", trail.he_color );
							xui::color_picker( "Flashbang##nadetrail", trail.flash_color );
							xui::color_picker( "Smoke##nadetrail", trail.smoke_color );
							xui::color_picker( "Molotov##nadetrail", trail.molotov_color );
							xui::color_picker( "Decoy##nadetrail", trail.decoy_color );
							xui::slider_float( "Width##nadetrail", trail.width, 0.25f, 3.0f, "%.2fx" );
							xui::slider_float( "Lifetime##nadetrail", trail.lifetime, 0.2f, 4.0f, "%.1f s" );
							xui::layout::separator( );
							xui::checkbox( "Hide own##nadetrail", trail.hide_own );
							xui::checkbox( "Hide teammates##nadetrail", trail.hide_teammates );
							xui::checkbox( "Hide enemies##nadetrail", trail.hide_enemies );
							xui::checkbox( "Through walls##nadetrail", trail.through_walls );
							xui::end_popup( );
						}
						xui::inline_color( "##nade_effects_color", trail.molotov_color );
						xui::end_child( );
					}
					xui::end_column( );
				}

				xui::layout::set_cursor( right_x - wx, y - wy );
				if ( xui::begin_column( "##world_nades_right", col_w, cols_h ) )
				{
					if ( xui::begin_child( "GRENADE TRAJECTORY##world_nades_trajectory", 0.0f ) )
					{
						xui::checkbox( "Grenade Trajectory", traj.enabled );
						if ( xui::begin_popup( "##grenade_trajectory_popup", 270.0f ) )
						{
							xui::color_picker( "Color##trajectory", traj.held_color );
							xui::slider_float( "Exponent##trajectory", traj.exponent, 0.25f, 4.0f, "%.2f" );
							xui::slider_float( "Thickness##trajectory", traj.width, 0.5f, 3.0f, "%.2fx" );
							xui::slider_float( "Points Thickness##trajectory", traj.points_thickness, 0.0f, 6.0f, traj.points_thickness.value > 0.0f ? "%.1fpx" : "auto" );
							xui::checkbox( "Shimmer##trajectory", traj.shimmer );
							if ( traj.shimmer.value )
							{
								xui::slider_float( "Strength##shimmer", traj.shimmer_strength, 0.05f, 1.0f, "%.2f" );
								xui::checkbox( "Local grenade only##shimmer", traj.shimmer_local_only );
							}
							xui::layout::separator( );
							xui::checkbox( "Thrown Grenades##trajectory", traj.thrown );
							xui::checkbox( "Pin Pulled Only##trajectory", traj.pin_pulled_only );
							xui::checkbox( "Precise Trajectory##trajectory", traj.precise );
							xui::layout::separator( );
							constexpr const char* materials[ ]{ "solid", "outline", "neon", "tube", "dashed", "dotted", "arrows", "rainbow", "pulse" };
							static_assert( std::size( materials ) == settings::misc::projectile_trajectory::k_material_count );
							xui::combo( "Material##trajectory", traj.material.value, materials, static_cast< int >( std::size( materials ) ) );
							xui::checkbox( "Glow##trajectory", traj.glow );
							if ( traj.glow.value ) xui::slider_float( "Glow strength##trajectory", traj.glow_strength, 0.1f, 1.0f, "%.2f" );
							xui::color_picker( "Hit color##trajectory", traj.will_deal_damage_held_color );
							xui::color_picker( "Team damage color##trajectory", traj.team_damage_color );
							xui::color_picker( "Thrown color##trajectory", traj.thrown_color );
							xui::color_picker( "Enemy color##trajectory", traj.enemy_color );
							xui::end_popup( );
						}
						xui::inline_color( "##trajectory_color", traj.held_color );

						// dano da HE antes de jogar (chip no ponto de queda)
						xui::checkbox( "HE Damage Preview", traj.preview_damage );
						if ( xui::begin_popup( "##he_damage_preview_popup", 240.0f ) )
						{
							xui::checkbox( "Include self damage", traj.preview_self_damage );
							auto& he = proj.m_indicator.get_group( 0 );
							xui::color_picker( "Damage text", he.icon_color );
							xui::color_picker( "Damage background", he.background_color );
							xui::color_picker( "Damage ring", he.arc_color );
							xui::end_popup( );
						}
						// super toss: compensa a velocidade herdada do player no arremesso
						xui::checkbox( "Super Toss", traj.straight_throw );
						xui::end_child( );
					}

					if ( xui::begin_child( "PROXIMITY##world_nades_proximity", 0.0f ) )
					{
						// indicador fora da tela + dano estimado, todos os tipos
						all_switch( "Grenade Proximity Warnings", p_offscreen, any_ind( [ ]( auto& g ) { return g.offscreen.value; } ), [ & ]( bool v ) { each_ind( [ & ]( auto& g ) { g.offscreen.value = v; } ); } );
						if ( xui::begin_popup( "##grenade_proximity_popup", 260.0f ) )
						{
							auto& ref = proj.m_indicator.get_group( 0 );
							xui::checkbox( "Show preview", offscreen_preview );
							xui::slider_float( "Preview direction", preview_bearing, -180.0f, 180.0f, "%.0f deg" );
							{
								namespace shapes = features::esp::oof_shapes;
								static int pointer_item{};
								if ( !xui::overlays::find( xui::make_id( "Pointer" ) ) )
									pointer_item = shapes::clamp_pointer( ref.pointer.value, false ) - shapes::k_first_pointer;
								if ( xui::combo( "Pointer", pointer_item, shapes::k_pointer_names, shapes::k_pointer_count - 1 - shapes::k_first_pointer ) )
									each_ind( [ & ]( auto& g ) { g.pointer.value = pointer_item + shapes::k_first_pointer; } );
							}
							const auto all_slider = [ & ]( const char* label, config::val<float> settings::esp::projectile::overlay::indicator::group::* field, float lo, float hi, const char* fmt )
								{
									auto v = ( ref.*field ).value;
									if ( xui::slider_float( label, v, lo, hi, fmt ) ) each_ind( [ & ]( auto& g ) { ( g.*field ).value = v; } );
								};
							using ig = settings::esp::projectile::overlay::indicator::group;
							all_slider( "Horizontal radius", &ig::offscreen_radius_x, 60.0f, 800.0f, "%.0fpx" );
							all_slider( "Vertical radius", &ig::offscreen_radius_y, 60.0f, 500.0f, "%.0fpx" );
							all_slider( "Indicator size", &ig::offscreen_size, 12.0f, 32.0f, "%.0fpx" );
							all_slider( "Arrow width", &ig::arrow_width, 8.0f, 40.0f, "%.0fpx" );
							all_slider( "Arrow length", &ig::arrow_height, 6.0f, 26.0f, "%.0fpx" );
							xui::layout::separator( );
							// dano estimado so existe na HE
							auto& he = proj.m_indicator.get_group( 0 );
							xui::checkbox( "Estimated self damage", he.damage_self );
							xui::checkbox( "Estimated enemy damage", he.damage_enemy );
							xui::color_picker( "Enemy damage color", he.damage_color );
							xui::color_picker( "Self damage color", he.self_color );
							xui::slider_float( "Danger pulse", he.danger_pulse, 0.0f, 1.0f, "%.2f" );
							xui::end_popup( );
						}
						xui::end_child( );
					}

					// flash: aviso de flash que vai cegar + virada legit (features/misc/flash_guard.hpp)
					if ( xui::begin_child( "FLASH##world_nades_flash_guard", 0.0f ) )
					{
						auto& fg = settings::g_misc.m_flash_guard;
						xui::checkbox( "Flash warning", fg.warning );
						if ( xui::begin_popup( "##flash_warning_popup", 250.0f ) )
						{
							constexpr const char* sizes[ ]{ "small", "normal", "large" };
							xui::color_picker( "keyword color##flash_warning", fg.warning_color );
							xui::combo( "size##flash_warning", fg.warning_size.value, sizes, 3 );
							xui::slider_float( "min risk##flash_warning", fg.warning_min_risk, 0.0f, 100.0f, "%.0f%%" );
							xui::checkbox( "sound##flash_warning", fg.warning_sound );
							if ( fg.warning_sound.value )
								xui::slider_float( "volume##flash_warning", fg.sound_volume, 5.0f, 100.0f, "%.0f%%" );
							xui::checkbox( "ignore team flashes##flash_warning", fg.ignore_team );
							xui::end_popup( );
						}
						xui::checkbox( "Flash dodge", fg.dodge );
						if ( xui::begin_popup( "##flash_dodge_popup", 250.0f ) )
						{
							xui::slider_float( "speed##flash_dodge", fg.dodge_speed, 120.0f, 1500.0f, "%.0f deg/s" );
							xui::slider_float( "min risk##flash_dodge", fg.dodge_min_risk, 10.0f, 100.0f, "%.0f%%" );
							xui::slider_float( "away angle##flash_dodge", fg.dodge_angle, 95.0f, 160.0f, "%.0f deg" );
							xui::slider_int( "curve##flash_dodge", fg.dodge_curve, 0, 100, "%d%%" );
							xui::checkbox( "return to aim##flash_dodge", fg.return_to_aim );
							xui::checkbox( "ignore team flashes##flash_dodge", fg.ignore_team );
							xui::end_popup( );
						}
						xui::end_child( );
					}
					xui::end_column( );
				}
			}
			// ───────────────────────── bomb & other ─────────────────────────
			else
			{
				xui::layout::set_cursor( content_x - wx, y - wy );
				if ( xui::begin_column( "##world_other_left", col_w, cols_h ) )
				{
					if ( xui::begin_child( "BOMB##world_other_bomb", 0.0f ) )
					{
						xui::checkbox( "Bomb timer", other.bomb_timer );
						if ( xui::begin_popup( "##bomb_timer_popup", 240.0f ) )
						{
							xui::color_picker( "Timer color", other.bomb_color );
							xui::color_picker( "Danger color", other.bomb_danger_color );
							xui::color_picker( "Safe color", other.bomb_safe_color );
							xui::end_popup( );
						}
						xui::checkbox( "Bomb light", other.bomb_light );
						if ( xui::begin_popup( "##bomb_light_popup", 240.0f ) )
						{
							xui::color_picker( "Color##bomb_light", other.bomb_light_color );
							xui::slider_float( "Brightness##bomb_light", other.bomb_light_brightness, 0.2f, 8.0f, "%.1fx" );
							xui::end_popup( );
						}
						xui::end_child( );
					}
					xui::end_column( );
				}
				xui::layout::set_cursor( right_x - wx, y - wy );
				if ( xui::begin_column( "##world_other_right", col_w, cols_h ) )
				{
					if ( xui::begin_child( "MATCH##world_other_match", 0.0f ) )
					{
						xui::checkbox( "Spectator list", other.spectator_list );
						xui::checkbox( "Team damage", other.team_damage );
						if ( xui::begin_popup( "##team_damage_popup", 260.0f ) )
						{
							xui::checkbox( "Kick warning", other.team_damage_warning );
							xui::checkbox( "Chat warning", other.team_damage_chat );
							xui::end_popup( );
						}
						xui::end_child( );
					}
					xui::end_column( );
				}
			}
			xui::pop_id( );
			}
			if(!crawl && offscreen_preview.value && section==1) {
				const auto id=indicator_ids[proj_group];
				features::esp::projectile::g_overlay.draw_offscreen_preview(proj.m_indicator.get_group(id),
					preview_bearing.value*std::numbers::pi_v<float>/180.0f,id==1 || id==4);
			}
		}
		if ( subtab == 1 )
		{
			auto& scene = w.m_scene;

			if ( !xui::begin_column( "##world_col_scene_left", col_w, body_h ) )
			{
				return;
			}

			if ( xui::begin_child( "##world_scene_left", 0.0f ) )
			{
				// atmosphere (features/world/atmosphere): preset que escreve ceu,
				// luz, clima e postfx de uma vez; os controles abaixo seguem
				// editaveis. Troca detectada pelo retorno do combo (apply e
				// idempotente, o retorno fica true enquanto o overlay fecha).
				{
					namespace atm = features::world::atmosphere;
					scene.atmosphere.value = std::clamp( scene.atmosphere.value, 0, atm::k_count - 1 );
					if ( xui::combo( "scene preset##atm", scene.atmosphere.value, atm::names.data( ), atm::k_count ) )
					{
						atm::apply( scene.atmosphere.value );
					}
				}

				xui::checkbox( "skybox material", scene.skybox.custom_skybox );
				if ( xui::begin_popup( "##skybox_popup", 220.0f ) )
				{
					const auto& skyboxes = features::world::g_scene.get_skyboxes( );
					if ( !skyboxes.empty( ) )
					{
						std::vector<const char*> names;
						names.reserve( skyboxes.size( ) );
						for ( const auto& skybox : skyboxes )
						{
							names.push_back( skybox.display_name.c_str( ) );
						}

						scene.skybox.selected_skybox.value = std::clamp(
							scene.skybox.selected_skybox.value, 0,
							static_cast<int>( skyboxes.size( ) ) - 1 );
						xui::combo(
							"skybox", scene.skybox.selected_skybox.value,
							names.data( ), static_cast<int>( names.size( ) ) );
					}
					xui::end_popup( );
				}

				// Retirado (sky_shader::k_animated_skybox_retired): os ceus viraram o pack
				// "amphs skies" do shader sky. Bloco fica compilando, so nao desenha.
				if constexpr ( !features::world::sky_shader::k_animated_skybox_retired )
				{
				// O ceu animado NAO arrasta mais o "skybox color" junto: as
				// nuvens/sol do mapa ja sao apagados por sky_override_on, e o tint
				// do descriptor ja e neutralizado pra (1,1,1) quando o toggle esta
				// off. O "skybox color" volta a ser so cor opcional.
				xui::checkbox( "animated skybox", scene.skybox.animated_skybox );
				if ( xui::begin_popup( "##animsky_popup", 220.0f ) )
				{
					const auto& anim_sets = features::world::g_scene.get_anim_skyboxes( );
					if ( !anim_sets.empty( ) )
					{
						std::vector<const char*> anim_names;
						anim_names.reserve( anim_sets.size( ) );
						for ( const auto& set : anim_sets )
						{
							anim_names.push_back( set.display_name.c_str( ) );
						}

						scene.skybox.selected_anim_skybox.value = std::clamp(
							scene.skybox.selected_anim_skybox.value, 0,
							static_cast<int>( anim_sets.size( ) ) - 1 );
						xui::combo(
							"animation", scene.skybox.selected_anim_skybox.value,
							anim_names.data( ), static_cast<int>( anim_names.size( ) ) );
					}
					xui::slider_float( "speed##animsky", scene.skybox.anim_skybox_fps, 1.0f, 60.0f, "%.0f fps" );

					xui::slider_float( "scale##animsky", scene.skybox.anim_skybox_scale, 0.1f, 8.0f, "%.2fx" );
					xui::slider_float( "rotation x##animsky", scene.skybox.anim_skybox_rotation_x, -180.0f, 180.0f, "%.0f deg" );
					xui::slider_float( "rotation y##animsky", scene.skybox.anim_skybox_rotation_y, -180.0f, 180.0f, "%.0f deg" );
					xui::slider_float( "rotation z##animsky", scene.skybox.anim_skybox_rotation_z, -180.0f, 180.0f, "%.1f deg" );
					xui::slider_float( "intensity##animsky", scene.skybox.anim_skybox_intensity, 0.0f, 5.0f, "%.2fx" );
					if ( xui::button( "reset position##animsky", 200.0f, 24.0f ) )
					{
						scene.skybox.anim_skybox_scale.value = 1.0f;
						scene.skybox.anim_skybox_rotation_x.value = 0.0f;
						scene.skybox.anim_skybox_rotation_y.value = 0.0f;
						scene.skybox.anim_skybox_rotation_z.value = 0.0f;
					}
					xui::color_picker( "primary color##animsky", scene.skybox.anim_skybox_primary_color, 0.0f, false );
					xui::checkbox( "ping-pong##animsky", scene.skybox.anim_skybox_pingpong );
					xui::end_popup( );
				}
				}

				// shader sky (features/world/sky_shader): ceu procedural por shader
				// HLSL (packs no formato Starline) no lugar do ceu do mapa
				xui::checkbox( "shader sky", scene.skybox.shader_sky );
				if ( xui::begin_popup( "##shadersky_popup", 260.0f ) )
				{
					// ceu escolhido numa grade com miniaturas (shader_sky_picker.hpp; a engrenagem
					// do card abre esses mesmos ajustes)
					features::world::sky_shader::sync_params( );
					sky_picker::draw_row( );
					sky_picker::draw_settings( scene.skybox );
					xui::end_popup( );
				}

				// domo em volta da camera desenhado com um cham (estatico ou
				// preset animado); fica na frente do ceu e do 3d skybox
				xui::checkbox( "sky chams", scene.skybox.sky_chams );
				if ( xui::begin_popup( "##skychams_popup", 240.0f ) )
				{
					draw_material_combo( "material##skychams", scene.skybox.sky_chams_material );
					xui::color_picker( "color##skychams", scene.skybox.sky_chams_color );
					xui::slider_float( "size##skychams", scene.skybox.sky_chams_size, 1000.0f, 30000.0f, "%.0f u" );
					xui::slider_float( "height##skychams", scene.skybox.sky_chams_height, -5000.0f, 5000.0f, "%.0f u" );
					xui::end_popup( );
				}

				// custom skies (setting "skybox color" na config): cores do ceu do mapa +
				// live sky (nuvens, astro, tempestade, aurora, estrelas) num popup so
				xui::checkbox( "custom skies", scene.skybox.custom_color );
				if ( xui::begin_popup( "##skycolor_popup", 360.0f ) )
				{
					world_ui::draw_custom_skies( scene.skybox );
					xui::end_popup( );
				}

				xui::checkbox( "nightmode", scene.nightmode );
				if ( xui::begin_popup( "##nightmode_popup", 220.0f ) )
				{
					xui::color_picker( "color##nightmode", scene.nightmode_color );
					xui::end_popup( );
				}

				xui::checkbox( "world color", scene.world_setting );
				if ( xui::begin_popup( "##worldcolor_popup", 220.0f ) )
				{
					xui::color_picker( "color##world", scene.world_color );
					xui::end_popup( );
				}

				// world theme (features/world/world_theme): retextura chao/paredes
				// com texturas do jogo; popup = preview grande + grade de temas
				xui::checkbox( "world theme", scene.world_theme );
				if ( xui::begin_popup( "##worldtheme_popup", 330.0f ) )
				{
					world_theme_picker::draw( scene );
					xui::end_popup( );
				}

				xui::checkbox( "world chams", scene.world_chams );
				if ( xui::begin_popup( "##worldchams_popup", 260.0f ) )
				{
					// replace = troca o material; tint = mantem o do mapa e so tinge
					// (preserva alpha-test/blend/decal). No replace, as categorias
					// desmarcadas abaixo caem no tint.
					// "overlay only" = mapa original + so a layer de overlay por cima.
					constexpr const char* wchams_modes[ ]{ "replace material", "tint only", "overlay only" };
					xui::combo( "mode##wchams", scene.world_chams_mode.value, wchams_modes, 3 );
					using wchams_mode = settings::world::scene::chams_mode;
					if ( scene.world_chams_mode.value != wchams_mode::none )
					{
						draw_material_combo( "material##wchams", scene.world_chams_material );
						xui::color_picker( "color##wchams", scene.world_chams_color );
					}

					// Overlay: 2o draw do mundo com outro material por cima (igual a
					// layer overlay dos player chams). Segue as categorias abaixo.
					xui::checkbox( "overlay##wchams", scene.world_chams_overlay );
					if ( scene.world_chams_overlay.value )
					{
						draw_material_combo( "overlay material##wchams", scene.world_chams_overlay_material );
						xui::color_picker( "overlay color##wchams", scene.world_chams_overlay_color );
					}

					if ( scene.world_chams_mode.value == wchams_mode::replace || scene.world_chams_overlay.value )
					{
						xui::text( "apply on:", { 150, 160, 185, 255 } );
						xui::checkbox( "brushes / world##wchams", scene.world_chams_cat_world );
						xui::checkbox( "static props##wchams", scene.world_chams_cat_props );
						xui::checkbox( "blends (vertex paint)##wchams", scene.world_chams_cat_blend );
						xui::checkbox( "foliage / alpha-tested##wchams", scene.world_chams_cat_foliage );
						xui::checkbox( "glass / water##wchams", scene.world_chams_cat_glass );
						xui::checkbox( "decals / overlays##wchams", scene.world_chams_cat_decals );
					}

					xui::checkbox( "hue cycle##wchams", scene.world_chams_hue_cycle );
					if ( scene.world_chams_hue_cycle.value )
					{
						xui::slider_float( "speed##wchamshue", scene.world_chams_hue_speed, -360.0f, 360.0f, "%.0f deg/s" );
						xui::slider_float( "spread##wchamshue", scene.world_chams_hue_spread, 0.0f, 1.0f, "%.2f" );
					}

					// Console: "[wchams] <material> -> <destino> (<motivo>)" pra cada
					// material visto mas nao pintado incondicionalmente. Rescan
					// descarta o cache e reclassifica (loga de novo) o mapa inteiro.
					// Diagnostico de desenvolvimento: so aparece no build dev.
#ifdef DEV
					xui::checkbox( "debug log##wchams", scene.world_chams_debug );
#endif
					if ( xui::button( "rescan materials##wchams", 200.0f, 24.0f ) )
					{
						features::world::g_scene.request_material_rescan( );
					}
					xui::end_popup( );
				}

				// Transparent props: OCULTO (pedido 10-14) enquanto a opacidade na layer
				// Fade nao fecha. k_hide_transparent_props=false devolve a opcao; com ela
				// escondida o setting e forcado off (config antiga nao liga o hook).
				constexpr bool k_hide_transparent_props = true;
				if ( k_hide_transparent_props )
				{
					scene.prop_transparency.value = false;
				}
				else
				{
				xui::checkbox( "transparent props", scene.prop_transparency );
				if ( xui::begin_popup( "##propalpha_popup", 220.0f ) )
				{
					xui::slider_float( "opacity##propalpha", scene.prop_alpha, 5.0f, 100.0f, "%.0f%%" );
					constexpr const char* k_prop_modes[ ]{ "original material", "translucent clone", "matte clone" };
					xui::combo( "material##propmode", scene.prop_material_mode.value, k_prop_modes, 3 );
					xui::end_popup( );
				}
				}

				xui::checkbox( "lighting", scene.lighting );
				if ( xui::begin_popup( "##lighting_popup", 220.0f ) )
				{
					xui::slider_float( "intensity##light", scene.lighting_intensity, 0.0f, 2.0f, "%.2f" );
					xui::color_picker( "color##light", scene.lighting_color );
					xui::end_popup( );
				}

				xui::checkbox( "sun direction", scene.sun_direction );
				if ( xui::begin_popup( "##sundir_popup", 220.0f ) )
				{
					xui::slider_float( "direction##sun", scene.sun_yaw, 0.0f, 360.0f, "%.0f" );
					xui::slider_float( "height##sun", scene.sun_height, 5.0f, 89.0f, "%.0f" );
					xui::end_popup( );
				}

				xui::checkbox( "bloom", scene.bloom );
				if ( xui::begin_popup( "##bloom_popup", 220.0f ) )
				{
					xui::slider_float( "value##bloom", scene.bloom_value, 0.0f, 2.0f, "%.2f" );
					xui::end_popup( );
				}

				xui::checkbox( "gamma", scene.gamma );
				if ( xui::begin_popup( "##gamma_popup", 220.0f ) )
				{
					xui::slider_float( "value##gamma", scene.gamma_value, 0.5f, 5.0f, "%.1f" );
					xui::end_popup( );
				}

				// time of day (features/world/time_of_day): camada por cima de
				// sky/world color, lighting, sun direction, fog e bloom; nunca
				// escreve nesses settings. Ordem = enum time_of_day::mode.
				{
					constexpr const char* tod_modes[ ]{ "off", "dawn", "noon", "sunset", "night", "midnight", "cycle" };
					scene.time_of_day.value = std::clamp( scene.time_of_day.value, 0, 6 );
					xui::combo( "time of day##tod", scene.time_of_day.value, tod_modes, 7 );
					if ( scene.time_of_day.value != 0 )
					{
						xui::slider_float( "strength##tod", scene.time_of_day_strength, 0.0f, 1.0f, "%.2f" );
						xui::slider_float( "transition##tod", scene.time_of_day_transition, 0.0f, 5.0f, "%.1fs" );
						if ( scene.time_of_day.value == 6 )
						{
							xui::slider_float( "day length##tod", scene.time_of_day_day_length, 1.0f, 60.0f, "%.0f min" );
							xui::slider_float( "start time##tod", scene.time_of_day_start_hour, 0.0f, 24.0f, "%.1f h" );
						}
					}
				}

				// exposure (features/world/exposure): trava a auto-exposicao do
				// jogo; sem isso a noite clareia sozinha de volta.
				xui::checkbox( "exposure", scene.exposure );
				if ( xui::begin_popup( "##exposure_popup", 220.0f ) )
				{
					xui::slider_float( "value##exposure", scene.exposure_value, 0.05f, 2.0f, "%.2fx" );
					xui::end_popup( );
				}

				// night lights (features/world/night_lights): luminarias do mapa
				// acendem como luz dinamica do motor quando o mapa escurece.
				xui::checkbox( "night lights", scene.night_lights );
				if ( xui::begin_popup( "##night_lights_popup", 250.0f ) )
				{
					constexpr const char* nl_modes[ ]{ "auto (night)", "always" };
					scene.night_lights_mode.value = std::clamp( scene.night_lights_mode.value, 0, 1 );
					xui::combo( "mode##nl", scene.night_lights_mode.value, nl_modes, 2 );
					xui::slider_float( "brightness##nl", scene.night_lights_brightness, 0.1f, 4.0f, "%.2fx" );
					xui::slider_float( "range##nl", scene.night_lights_range, 0.4f, 2.5f, "%.2fx" );
					xui::slider_int( "lights##nl", scene.night_lights_count.value, 4, 24, "%d" );
					xui::slider_float( "flicker##nl", scene.night_lights_flicker, 0.0f, 1.0f, "%.2f" );
					xui::slider_float( "glow##nl", scene.night_lights_glow, 0.0f, 3.0f, "%.2fx" );

					xui::color_picker( "lamp color##nl", scene.night_lights_color.value );
					xui::checkbox( "fill lights##nl", scene.night_lights_fill );

					const auto st = features::world::night_lights::get_status( );
					char line[ 96 ]{};
					if ( st.map_lights < 0 )
						_snprintf_s( line, sizeof( line ), _TRUNCATE, "map not in table" );
					else
						_snprintf_s( line, sizeof( line ), _TRUNCATE, "%d lights (%d lamps) | on %d/%d | night %.0f%%",
									 st.map_lights, st.fixtures, st.active, st.budget, st.night * 100.0f );
					xui::text( line, { 150, 160, 185, 255 } );
					xui::end_popup( );
				}

				// sky objects (features/world/sky_objects): camadas de ceu feitas de
				// particulas, uma por camada ligada. Convivem com skybox material /
				// animated skybox / sky chams (nao mexem neles). Uma linha so
				// (checkbox mestre + engrenagem); tudo o mais no popup, com abas
				// night / cosmic / day (+ "more" pra camada nova fora da tabela
				// world_sky::layer_group) montadas da tabela de camadas.
				// Retirado (k_sky_objects_retired): bloco fica compilando, so nao desenha.
				if constexpr ( !features::world::k_sky_objects_retired )
				{
					auto& sky = w.m_sky_objects;
					constexpr int preset_count = static_cast<int>( world_sky::k_preset_count );
					constexpr int layer_count = static_cast<int>( world_sky::k_layer_count );
					constexpr int group_count_max = static_cast<int>( world_sky::k_group_count );

					xui::checkbox( "sky objects", sky.enabled );
					if ( xui::begin_popup( "##sky_objects_popup", 330.0f ) )
					{
						// Troca detectada pelo RETORNO do combo (o indice muda dentro do
						// overlay entre frames; antes/depois nunca dispara). O retorno
						// fica true enquanto o overlay fecha, entao aplicar e idempotente.
						sky.preset.value = std::clamp( sky.preset.value, 0, preset_count - 1 );
						if ( xui::combo( "preset##sky_preset", sky.preset.value, world_sky::preset_names.data( ), preset_count )
							 && sky.preset.value > 0 )
						{
							const auto& preset = world_sky::presets[ static_cast<std::size_t>( sky.preset.value ) ];
							for ( std::size_t i = 0; i < world_sky::k_layer_count; ++i )
							{
								auto& layer = sky.layers[ i ];   // referencia: layer nunca e copiado
								// entrada omitida no fim do preset = desligada com os defaults do descritor
								const auto v = world_sky::preset_value( preset, i );
								layer.enabled.value = v.enabled;
								layer.enabled.armed = v.enabled;   // igual ao clique do checkbox
								layer.enabled.bind.active = v.enabled;
								layer.color.value = xdraw::color{ v.r, v.g, v.b, v.a };
								layer.density.value = v.density;
								layer.speed.value = v.speed;
								layer.height.value = v.height;
								layer.size.value = v.size;
							}
						}

						// So vale quando a view nao tem far plane finito: com far, o
						// runtime poe tudo a 85% dele (atras de toda a geometria).
						xui::slider_float( "fallback distance##sky_distance", sky.distance, world_sky::k_distance_min, world_sky::k_distance_max, "%.0f u" );

						// Abas so dos grupos que tem camada. Estado de UI (aba e camada
						// editada por aba) em static: nao e config. Os arrays que o
						// combo/segmented recebem tambem sao static (o overlay do combo
						// pode ler os itens depois desta chamada).
						static std::array<const char*, world_sky::k_group_count> group_items{};
						static std::array<int, world_sky::k_group_count> group_ids{};
						static std::array<const char*, world_sky::k_layer_count> edit_items{};
						static std::array<int, world_sky::k_layer_count> edit_layers{};
						static std::array<int, world_sky::k_group_count> edit_selected{};
						static int sky_tab = 0;

						int group_count = 0;
						for ( int g = 0; g < group_count_max; ++g )
						{
							bool used = false;
							for ( std::size_t i = 0; i < world_sky::k_layer_count; ++i )
								used = used || static_cast<int>( world_sky::layer_group( i ) ) == g;
							if ( !used ) continue;
							group_items[ static_cast<std::size_t>( group_count ) ] = world_sky::group_names[ static_cast<std::size_t>( g ) ];
							group_ids[ static_cast<std::size_t>( group_count ) ] = g;
							++group_count;
						}

						bool edited = false;
						if ( group_count > 0 )
						{
							sky_tab = std::clamp( sky_tab, 0, group_count - 1 );
							xui::segmented( "##sky_group", sky_tab, group_items.data( ), group_count );
							sky_tab = std::clamp( sky_tab, 0, group_count - 1 );
							const int group = group_ids[ static_cast<std::size_t>( sky_tab ) ];

							// on/off de cada camada da aba (mesmos ids "##sky_<key>" de antes)
							int edit_count = 0;
							char label[ 96 ]{};
							for ( int i = 0; i < layer_count; ++i )
							{
								const auto index = static_cast<std::size_t>( i );
								if ( static_cast<int>( world_sky::layer_group( index ) ) != group ) continue;
								const auto& desc = world_sky::layers[ index ];
								std::snprintf( label, sizeof( label ), "%s##sky_%s", desc.name, desc.key );
								edited |= xui::checkbox( label, sky.layers[ index ].enabled );
								edit_items[ static_cast<std::size_t>( edit_count ) ] = desc.name;
								edit_layers[ static_cast<std::size_t>( edit_count ) ] = i;
								++edit_count;
							}

							// Uma camada editada por vez: combo "edit" + os 5 controles dela.
							if ( edit_count > 0 )
							{
								auto& selected = edit_selected[ static_cast<std::size_t>( group ) ];
								selected = std::clamp( selected, 0, edit_count - 1 );
								if ( edit_count > 1 )
								{
									std::snprintf( label, sizeof( label ), "edit##sky_edit_%d", group );
									xui::combo( label, selected, edit_items.data( ), edit_count );
									selected = std::clamp( selected, 0, edit_count - 1 );
								}

								const auto index = static_cast<std::size_t>( edit_layers[ static_cast<std::size_t>( selected ) ] );
								const auto& desc = world_sky::layers[ index ];
								auto& layer = sky.layers[ index ];
								std::snprintf( label, sizeof( label ), "color##sky_%s", desc.key );
								edited |= xui::color_picker( label, layer.color );
								std::snprintf( label, sizeof( label ), "density##sky_%s", desc.key );
								edited |= xui::slider_float( label, layer.density, world_sky::k_density_min, world_sky::k_density_max, "%.2f" );
								std::snprintf( label, sizeof( label ), "speed##sky_%s", desc.key );
								edited |= xui::slider_float( label, layer.speed, world_sky::k_speed_min, world_sky::k_speed_max, "%.2fx" );
								if ( desc.type == world_sky::kind::object )
								{
									std::snprintf( label, sizeof( label ), "elevation##sky_%s", desc.key );
									edited |= xui::slider_float( label, layer.height, world_sky::k_object_elev_min, world_sky::k_object_elev_max, "%.0f deg" );
								}
								else
								{
									std::snprintf( label, sizeof( label ), "height##sky_%s", desc.key );
									edited |= xui::slider_float( label, layer.height, world_sky::k_dome_height_min, world_sky::k_dome_height_max, "%.0f u" );
								}
								std::snprintf( label, sizeof( label ), "size##sky_%s", desc.key );
								edited |= xui::slider_float( label, layer.size, world_sky::k_size_min, world_sky::k_size_max, "%.2fx" );
							}
						}
						// Mexeu em qualquer camada depois de um preset: vira "custom".
						if ( edited ) sky.preset.value = 0;

						xui::end_popup( );
					}
				}

				xui::end_child( );
			}

			// efeitos que aparecem no mundo do jogo (vieram do misc)
			if ( xui::begin_child( "##world_effects", 0.0f ) )
			{
				auto& impacts = settings::g_misc.m_impacts;
				auto& dlights = settings::g_misc.m_dlight;

				constexpr const char* bullet_impact_types[ ]{ "overlay", "sparks", "both" };

				xui::checkbox( "bullet impacts", impacts.bullet_impact_effect );
				if ( xui::begin_popup( "##bulletfx_popup", 220.0f ) )
				{
					xui::combo( "type##bulletfx", impacts.bullet_impact_effect_type.value, bullet_impact_types, 3 );

					const auto type = impacts.bullet_impact_effect_type.value;
					const auto show_overlay = type == settings::misc::impacts::bullet_impact_type::overlay || type == settings::misc::impacts::bullet_impact_type::both;
					const auto show_sparks = type == settings::misc::impacts::bullet_impact_type::sparks || type == settings::misc::impacts::bullet_impact_type::both;

					if ( show_overlay )
					{
						xui::slider_float( "duration##bulletfx", impacts.bullet_impact_effect_duration, 0.1f, 5.0f, "%.1fs" );
						xui::color_picker( "fill##bulletfx", impacts.bullet_impact_effect_fill_color );
						xui::color_picker( "edge##bulletfx", impacts.bullet_impact_effect_edge_color );

						xui::checkbox( "glow##bulletfx", impacts.bullet_impact_effect_glow );
						if ( impacts.bullet_impact_effect_glow )
						{
							xui::slider_float( "glow strength##bulletfx", impacts.bullet_impact_effect_glow_strength, 0.1f, 1.0f, "%.2f" );
						}
					}

					if ( show_sparks )
					{
						xui::color_picker( "spark##bulletfx", impacts.bullet_impact_effect_color_spark );
					}

					xui::end_popup( );
				}

				xui::checkbox( "bullet tracers", impacts.bullet_tracers );
				if ( xui::begin_popup( "##tracers_popup", 220.0f ) )
				{
					// ordem = STYLES de tools/tracerfx/generate.py
					constexpr const char* k_tracer_styles[ ]{ "laser", "energy", "lightning", "plasma", "wave", "smoke", "fire", "pearls", "solid", "stars" };
					constexpr int k_tracer_style_count{ static_cast< int >( std::size( k_tracer_styles ) ) };
					impacts.bullet_tracer_style.value = std::clamp( impacts.bullet_tracer_style.value, 0, k_tracer_style_count - 1 );
					xui::combo( "style##tracer", impacts.bullet_tracer_style.value, k_tracer_styles, k_tracer_style_count );
					xui::slider_float( "width##tracer", impacts.bullet_tracer_width, 0.25f, 4.0f, "%.2fx" );
					xui::slider_float( "duration##tracer", impacts.bullet_tracer_duration, 0.1f, 5.0f, "%.1fs" );
					xui::color_picker( "color##tracer", impacts.bullet_tracer_color );
					xui::end_popup( );
				}

				// postfx: onda do ponto do kill + mundo cinza, inimigo morto colorido
				auto& scene_fx = settings::g_world.m_scene;
				xui::checkbox( "kill shockwave", scene_fx.kill_shockwave );
				if ( xui::begin_popup( "##killwave_popup", 240.0f ) )
				{
					xui::slider_float( "wave strength##killwave", scene_fx.kill_shockwave_strength, 0.0f, 3.0f, "%.2f" );
					xui::slider_float( "duration##killwave", scene_fx.kill_shockwave_duration, 0.2f, 2.0f, "%.2fs" );
					xui::color_picker( "wave color##killwave", scene_fx.kill_shockwave_color );
					xui::checkbox( "desaturate world##killwave", scene_fx.kill_shockwave_desaturate );
					if ( scene_fx.kill_shockwave_desaturate.value )
					{
						xui::slider_float( "amount##killwave", scene_fx.kill_shockwave_desaturate_amount, 0.0f, 1.0f, "%.2f" );
						xui::checkbox( "keep enemy color##killwave", scene_fx.kill_shockwave_keep_enemy );
					}
					if ( xui::button( "test##killwave", 200.0f, 24.0f ) )
					{
						features::world::g_kill_wave.preview( );
					}
					xui::end_popup( );
				}

				// cor do sangue de impacto + decals (blood_color.cpp); desligado = vermelho vanilla
				auto& blood = settings::g_world.m_blood;
				xui::checkbox( "blood color", blood.enabled );
				if ( xui::begin_popup( "##blood_popup", 220.0f ) )
				{
					// ordem = settings::world::blood::mode_id
					constexpr const char* k_blood_modes[ ]{ "custom", "neon", "rainbow", "black", "white" };
					constexpr int k_blood_mode_count{ static_cast< int >( std::size( k_blood_modes ) ) };
					static_assert( k_blood_mode_count == settings::world::blood::k_mode_count );
					blood.mode.value = std::clamp( blood.mode.value, 0, k_blood_mode_count - 1 );
					xui::combo( "mode##blood", blood.mode.value, k_blood_modes, k_blood_mode_count );
					if ( blood.mode.value == settings::world::blood::custom || blood.mode.value == settings::world::blood::neon )
					{
						xui::color_picker( "color##blood", blood.color );
					}
					if ( blood.mode.value == settings::world::blood::rainbow )
					{
						xui::slider_float( "speed##blood", blood.rainbow_speed, 0.1f, 5.0f, "%.1fx" );
					}
					xui::end_popup( );
				}

				xui::checkbox( "dynamic light", dlights.enabled );
				if ( xui::begin_popup( "##dlight_popup", 240.0f ) )
				{
					// local — mesmo estilo de enemies/teammates: um checkbox próprio
					// no topo do grupo, para poder desligar o self mantendo o resto.
					xui::checkbox( "local##dl_self", dlights.self_enabled );
					xui::color_picker( "color##dl_self", dlights.color );
					xui::slider_float( "radius##dl_self", dlights.radius, 50.0f, 15000.0f, "%.0f" );
					xui::slider_float( "z offset##dl_self", dlights.z_offset, 0.0f, 100.0f, "%.0f" );

					xui::layout::separator( );

					// enemies — radius cap menor pra proteger fps em situações amontoadas
					xui::checkbox( "enemies##dl_en", dlights.m_enemies.enabled );
					xui::color_picker( "color##dl_en", dlights.m_enemies.color );
					xui::slider_float( "radius##dl_en", dlights.m_enemies.radius, 50.0f, 800.0f, "%.0f" );
					xui::slider_float( "z offset##dl_en", dlights.m_enemies.z_offset, 0.0f, 100.0f, "%.0f" );

					xui::layout::separator( );

					xui::checkbox( "teammates##dl_tm", dlights.m_teammates.enabled );
					xui::color_picker( "color##dl_tm", dlights.m_teammates.color );
					xui::slider_float( "radius##dl_tm", dlights.m_teammates.radius, 50.0f, 800.0f, "%.0f" );
					xui::slider_float( "z offset##dl_tm", dlights.m_teammates.z_offset, 0.0f, 100.0f, "%.0f" );
					xui::end_popup( );
				}

				// lanterna (video primordial 10-13): cone de luz da camera por shader
				// (world/impl/flashlight.cpp); tecla propria, nao depende do dynamic light
				auto& flashlight = settings::g_misc.m_flashlight;
				xui::checkbox( "flashlight", flashlight.enabled );
				if ( xui::begin_popup( "##flashlight_popup", 240.0f ) )
				{
					xui::checkbox( "rainbow##flashlight", flashlight.rainbow );
					if ( flashlight.rainbow.value )
					{
						xui::slider_float( "speed##flashlight_rb", flashlight.rainbow_speed, 0.05f, 5.0f, "%.2fx" );
					}
					else
					{
						xui::color_picker( "color##flashlight", flashlight.color );
					}
					xui::slider_float( "brightness##flashlight", flashlight.brightness, 1.0f, 200.0f, "%.0f%%" );
					xui::slider_float( "size##flashlight", flashlight.size, 1.0f, 200.0f, "%.0f%%" );
					xui::slider_float( "reach##flashlight", flashlight.reach, 100.0f, 3000.0f, "%.0f" );
					xui::checkbox( "all weapons##flashlight", flashlight.all_weapons );
					xui::end_popup( );
				}

				xui::end_child( );
			}

			// removals viraram um multicombo (mesmo widget do "hitboxes" no legit),
			// mantendo as chaves de config originais — array local sincronizado a
			// cada frame com os xui::setting individuais.
			if ( xui::begin_child( "##world_removals", 0.0f ) )
			{
				auto& rem = settings::g_misc.m_removals;

				static constexpr const char* removal_names[ ]{
					"crosshair", "scope", "overhead", "legs", "recoil",
					"skybox fog", "3d skybox", "decals", "smoke", "fog", "hands", "weapon", "fullbright"
				};
				constexpr auto removal_count = static_cast< int >( std::size( removal_names ) );

				xui::setting* const removal_ptrs[ removal_count ]{
					&rem.crosshair, &rem.scope, &rem.overhead, &rem.legs, &rem.recoil,
					&rem.skybox_fog, &rem.skybox_3d, &rem.decals, &rem.smoke, &rem.fog, &rem.hands, &rem.weapon, &rem.fullbright
				};

				// O multicombo_overlay muta removal_bools[] APOS este passo do frame
				// (process_input roda depois do menu terminar). No proximo frame um
				// sync ingenuo settings->bools sobrescreve o clique. Fix: rastrear
				// o valor do setting no frame anterior; so sincroniza para bools se
				// mudou por fora (bind, load config). Caso contrario mantem bools e
				// propaga bools->settings.
				static bool removal_bools[ removal_count ]{};
				static bool removal_prev[ removal_count ]{};
				static bool removal_init{};

				for ( int i = 0; i < removal_count; ++i )
				{
					const auto cur = removal_ptrs[ i ]->value;
					if ( !removal_init || cur != removal_prev[ i ] )
					{
						removal_bools[ i ] = cur;
					}
					removal_prev[ i ] = cur;
				}
				removal_init = true;

				xui::multicombo( "removals", removal_bools, removal_names, removal_count );

				for ( int i = 0; i < removal_count; ++i )
				{
					removal_ptrs[ i ]->value = removal_bools[ i ];
					removal_prev[ i ] = removal_bools[ i ];
				}

				if ( rem.fullbright.value )
				{
					xui::color_picker( "fullbright color##rem", rem.fullbright_color.value );
				}

				xui::slider_float( "flash alpha##flash", rem.flash_alpha, 0.0f, 100.0f, "%.0f%%" );

				xui::end_child( );
			}

			xui::end_column( );

			xui::layout::set_cursor( right_x - wx, body_y - wy );

			if ( !xui::begin_column( "##world_col_scene_right", col_w, body_h ) )
			{
				return;
			}

			if ( xui::begin_child( "##world_scene_right", 0.0f ) )
			{
				xui::checkbox( "depth of field", scene.dof );
				if ( xui::begin_popup( "##dof_popup", 220.0f ) )
				{
					xui::slider_float( "near blurry", scene.dof_near_blurry, 0.0f, 50.0f, "%.0f" );
					xui::slider_float( "near crisp", scene.dof_near_crisp, 0.0f, 100.0f, "%.0f" );
					xui::slider_float( "far crisp", scene.dof_far_crisp, 100.0f, 2000.0f, "%.0f" );
					xui::slider_float( "far blurry", scene.dof_far_blurry, 200.0f, 5000.0f, "%.0f" );
					xui::end_popup( );
				}

				xui::checkbox( "god rays", scene.god_rays );
                if ( xui::begin_popup( "##godrays_popup", 220.0f ) )
                {
                    xui::checkbox( "include HUD", scene.god_rays_include_hud );
                    xui::color_picker( "color##godrays", scene.god_rays_color, 0.0f, false );
                    xui::slider_float( "intensity##godrays", scene.god_rays_intensity, 0.0f, 3.0f, "%.2f" );
                    xui::slider_float( "length##godrays", scene.god_rays_length, 0.0f, 1.0f, "%.2f" );
                    xui::slider_float( "decay##godrays", scene.god_rays_decay, 0.85f, 1.0f, "%.3f" );
                    xui::slider_float( "threshold##godrays", scene.god_rays_threshold, 0.0f, 1.0f, "%.2f" );
                    xui::end_popup( );
                }

				xui::checkbox( "motion blur", scene.motion_blur );
				if ( xui::begin_popup( "##motionblur_popup", 220.0f ) )
				{
					xui::slider_float( "amount##motionblur", scene.motion_blur_amount, 0.0f, 0.95f, "%.2f" );
					xui::end_popup( );
				}

				xui::checkbox( "chromatic aberration", scene.chromatic_aberration );
				if ( xui::begin_popup( "##chroma_popup", 220.0f ) )
				{
					xui::slider_float( "strength##chroma", scene.chromatic_aberration_amount, 0.0f, 4.0f, "%.2f" );
					xui::slider_float( "edge focus##chroma", scene.chromatic_aberration_falloff, 0.0f, 1.0f, "%.2f" );
					xui::end_popup( );
				}

				// ── looks (postfx.cpp) ──
				xui::checkbox( "night vision", scene.nvg );
				if ( xui::begin_popup( "##nvg_popup", 220.0f ) )
				{
					xui::checkbox( "include HUD", scene.nvg_include_hud );
					xui::color_picker( "color##nvg", scene.nvg_color, 0.0f, false );
					xui::slider_float( "gain##nvg", scene.nvg_gain, 0.25f, 4.0f, "%.2f" );
					xui::slider_float( "vignette##nvg", scene.nvg_vignette, 0.0f, 1.0f, "%.2f" );
					xui::slider_float( "grain##nvg", scene.nvg_grain, 0.0f, 1.0f, "%.2f" );
					xui::slider_float( "glow##nvg", scene.nvg_glow, 0.0f, 2.0f, "%.2f" );
					xui::end_popup( );
				}

				xui::checkbox( "thermal", scene.thermal );
				if ( xui::begin_popup( "##thermal_popup", 220.0f ) )
				{
					static const char* const thermal_palettes[] = { "white hot", "black hot", "ironbow" };
					xui::combo( "palette##thermal", scene.thermal_palette.value, thermal_palettes, 3 );
					xui::slider_float( "blur##thermal", scene.thermal_blur, 0.0f, 3.0f, "%.2f" );
					xui::slider_float( "grain##thermal", scene.thermal_grain, 0.0f, 1.0f, "%.2f" );
					xui::checkbox( "hot players", scene.thermal_hot_players );
					xui::end_popup( );
				}

				xui::checkbox( "retro crt", scene.crt );
				if ( xui::begin_popup( "##crt_popup", 220.0f ) )
				{
					xui::slider_int( "pixel size##crt", scene.crt_pixel_size, 1, 16, "%d px" );
					xui::slider_float( "scanlines##crt", scene.crt_scanlines, 0.0f, 1.0f, "%.2f" );
					xui::slider_int( "lines##crt", scene.crt_scanline_count, 60, 1080, "%d" );
					xui::slider_float( "curvature##crt", scene.crt_curvature, 0.0f, 0.5f, "%.2f" );
					xui::checkbox( "rgb mask", scene.crt_rgb_mask );
					xui::slider_float( "chroma split##crt", scene.crt_chroma, 0.0f, 2.0f, "%.2f" );
					xui::slider_float( "vignette##crt", scene.crt_vignette, 0.0f, 1.0f, "%.2f" );
					xui::end_popup( );
				}

				xui::checkbox( "psychedelic", scene.psychedelic );
				if ( xui::begin_popup( "##psychedelic_popup", 220.0f ) )
				{
					xui::slider_float( "chroma strength##psy", scene.psychedelic_chroma, 0.0f, 4.0f, "%.2f" );
					xui::slider_float( "chroma speed##psy", scene.psychedelic_chroma_speed, 0.0f, 5.0f, "%.2f" );
					xui::checkbox( "swirl", scene.psychedelic_swirl );
					xui::slider_float( "hue speed##psy", scene.psychedelic_hue_speed, 0.0f, 2.0f, "%.2f" );
					xui::checkbox( "wave", scene.psychedelic_wave );
					xui::slider_float( "wave amplitude##psy", scene.psychedelic_wave_amp, 0.0f, 0.05f, "%.3f" );
					xui::slider_float( "wave frequency##psy", scene.psychedelic_wave_freq, 1.0f, 40.0f, "%.1f" );
					xui::checkbox( "kaleidoscope", scene.psychedelic_kaleido );
					xui::slider_int( "segments##psy", scene.psychedelic_kaleido_segments, 2, 16, "%d" );
					xui::end_popup( );
				}

				// ── color grading block (um pass so: grade > grain > vinheta) ──
				xui::checkbox( "color grading", scene.color_grading );
				if ( xui::begin_popup( "##grade_popup", 220.0f ) )
				{
					static const char* const grade_presets[] = { "cinematic", "noir", "anime", "vintage", "cold", "custom" };
					xui::combo( "preset##grade", scene.color_grading_preset.value, grade_presets, 6 );
					if ( scene.color_grading_preset.value == 5 )
					{
						xui::slider_float( "exposure##grade", scene.grade_exposure, -2.0f, 2.0f, "%.2f" );
						xui::slider_float( "contrast##grade", scene.grade_contrast, 0.5f, 2.0f, "%.2f" );
						xui::slider_float( "saturation##grade", scene.grade_saturation, 0.0f, 2.0f, "%.2f" );
						xui::slider_float( "temperature##grade", scene.grade_temperature, -1.0f, 1.0f, "%.2f" );
						xui::slider_float( "tint##grade", scene.grade_tint, -1.0f, 1.0f, "%.2f" );
						xui::slider_float( "shadows##grade", scene.grade_shadows, -1.0f, 1.0f, "%.2f" );
						xui::slider_float( "highlights##grade", scene.grade_highlights, -1.0f, 1.0f, "%.2f" );
						xui::slider_float( "teal & orange##grade", scene.grade_split, 0.0f, 1.0f, "%.2f" );
						xui::slider_float( "glow##grade", scene.grade_glow, 0.0f, 1.0f, "%.2f" );
					}
					xui::end_popup( );
				}

				xui::checkbox( "film grain", scene.film_grain );
				if ( xui::begin_popup( "##filmgrain_popup", 220.0f ) )
				{
					xui::slider_float( "intensity##grain", scene.film_grain_intensity, 0.0f, 1.0f, "%.2f" );
					xui::slider_float( "size##grain", scene.film_grain_size, 1.0f, 6.0f, "%.1f px" );
					xui::checkbox( "animated", scene.film_grain_animated );
					xui::end_popup( );
				}

				xui::checkbox( "vignette", scene.vignette );
				if ( xui::begin_popup( "##vignette_popup", 220.0f ) )
				{
					xui::color_picker( "color##vignette", scene.vignette_color, 0.0f, false );
					xui::slider_float( "strength##vignette", scene.vignette_strength, 0.0f, 1.0f, "%.2f" );
					xui::slider_float( "radius##vignette", scene.vignette_radius, 0.0f, 1.0f, "%.2f" );
					xui::slider_float( "softness##vignette", scene.vignette_softness, 0.02f, 1.0f, "%.2f" );
					xui::end_popup( );
				}

				// ── graphics / "modo grafico" (postfx_ps_gfx*): qualidade de imagem
				// (ssao, sharpen, clarity, bloom, vibrance). Modo = settings
				// graphics_mode (0 hd .. 3 custom); sliders so no custom.
				xui::checkbox( "graphics", scene.graphics );
				if ( xui::begin_popup( "##gfx_popup", 220.0f ) )
				{
					static const char* const gfx_modes[] = { "hd", "cinematic", "vivid", "custom" };
					scene.graphics_mode.value = std::clamp( scene.graphics_mode.value, 0, 3 );
					xui::combo( "preset##gfx", scene.graphics_mode.value, gfx_modes, 4 );
					xui::slider_float( "strength##gfx", scene.graphics_strength, 0.0f, 1.0f, "%.2f" );
					if ( scene.graphics_mode.value == 3 )
					{
						// SSAO usa a profundidade da cena (postfx_depth); 0 = nem captura.
						xui::slider_float( "ssao##gfx", scene.gfx_ssao, 0.0f, 1.5f, "%.2f" );
						xui::slider_float( "ssao radius##gfx", scene.gfx_ssao_radius, 8.0f, 128.0f, "%.0f u" );
						xui::slider_float( "sharpen##gfx", scene.gfx_sharpen, 0.0f, 1.0f, "%.2f" );
						xui::slider_float( "clarity##gfx", scene.gfx_clarity, 0.0f, 1.0f, "%.2f" );
						xui::slider_float( "bloom##gfx", scene.gfx_bloom, 0.0f, 1.0f, "%.2f" );
						xui::slider_float( "vibrance##gfx", scene.gfx_vibrance, 0.0f, 1.0f, "%.2f" );
					}
					xui::end_popup( );
				}

				xui::end_child( );
			}

			auto& weather = w.m_weather;

			if ( xui::begin_child( "##world_weather", 0.0f ) )
			{
				xui::checkbox( "particles world", weather.enabled );
				if ( xui::begin_popup( "##weather_popup", 220.0f ) )
				{
					weather.migrate_selection();
					weather.migrate_controls();
					// Persistent settings storage also remains valid while the overlay animates closed.
					xui::multicombo( "effects", weather.effects.values, world_weather::names.data(), static_cast<int>(world_weather::names.size()) );

					weather.editing_effect = std::clamp(weather.editing_effect, 0, static_cast<int>(world_weather::effects.size()) - 1);
					xui::combo("edit effect", weather.editing_effect, world_weather::names.data(), static_cast<int>(world_weather::names.size()));
					auto& effect = weather.per_effect[weather.editing_effect];
					xui::slider_float( "quantity", effect.quantity, 10.0f, 300.0f, "%.0f%%" );
					xui::slider_float( "speed", effect.speed, 0.1f, 3.0f, "%.1fx" );
					xui::slider_float( "size##weather", effect.size, 0.25f, 3.0f, "%.2fx" );
					xui::color_picker( "color##weather", effect.color, 0.0f, false );
					xui::checkbox( "collision", weather.collision );
					xui::end_popup( );
				}

				// chuva v4 (tools/rainfx, rain_fx_v4): so age com "rain" marcado em
				// particles world. Desligado = respingo + anel padrao, sem nevoa.
				xui::checkbox( "rain effects", weather.rain_fx );
				if ( xui::begin_popup( "##rain_fx_popup", 220.0f ) )
				{
					xui::slider_float( "center bias##rainfx", weather.rain_center_bias, 0.0f, 100.0f, "%.0f%%" );
					xui::slider_float( "max tilt##rainfx", weather.rain_max_tilt, 0.0f, 85.0f, "%.0f deg" );
					xui::checkbox( "glow##rainfx", weather.rain_glow );
					xui::color_picker( "glow color##rainfx", weather.rain_glow_color );
					xui::slider_float( "splashes##rainfx", weather.rain_splash, 0.0f, 2.0f, "%.2f" );
					xui::slider_float( "ripples##rainfx", weather.rain_ripples, 0.0f, 2.0f, "%.2f" );
					xui::slider_float( "ground mist##rainfx", weather.rain_mist, 0.0f, 2.0f, "%.2f" );
					xui::checkbox( "rain sound##rainfx", weather.rain_sound );
					xui::slider_float( "volume##rainfx", weather.rain_sound_volume, 0.0f, 100.0f, "%.0f%%" );
					xui::end_popup( );
				}

				xui::checkbox( "lightning", weather.lightning );
				if ( xui::begin_popup( "##lightning_popup", 220.0f ) )
				{
					{
						constexpr const char* k_lightning_styles[ ]{ "natural (storm)", "classic" };
						weather.lightning_style.value = std::clamp( weather.lightning_style.value, 0, 1 );
						xui::combo( "style##lightning", weather.lightning_style.value, k_lightning_styles, 2 );
					}
					xui::slider_float( "interval##lightning", weather.lightning_interval, 1.0f, 15.0f, "%.1f s" );
					xui::slider_float( "intensity##lightning", weather.lightning_intensity, 0.0f, 3.0f, "%.2fx" );
					xui::checkbox( "thunder sound##lightning", weather.thunder_sound );
					xui::slider_float( "volume##thunder", weather.thunder_sound_volume, 0.0f, 100.0f, "%.0f%%" );
					xui::end_popup( );
				}

				xui::checkbox( "fog", weather.fog_enabled );
				if ( xui::begin_popup( "##fog_popup", 220.0f ) )
				{
					xui::slider_float( "density##fog", weather.fog_density, 0.0f, 1.0f, "%.2f" );
					xui::slider_float( "anisotropy", weather.fog_anisotropy, 0.0f, 1.0f, "%.2f" );
					xui::slider_float( "draw distance", weather.fog_draw_distance, 500.0f, 20000.0f, "%.0f" );
					xui::color_picker( "color##fog", weather.fog_color );
					xui::end_popup( );
				}

				xui::checkbox( "wetness", weather.wetness );
				if ( xui::begin_popup( "##wetness_popup", 220.0f ) )
				{
					xui::slider_float( "density##wet", weather.wetness_density, 0.0f, 5.0f, "%.1f" );
					xui::slider_float( "speed##wet", weather.wetness_speed, 0.0f, 3.0f, "%.1f" );
					xui::end_popup( );
				}

				// geada nativa do CS2 (update 11-11) em maos/luvas, armas, players e
				// galinhas (world/impl/frost.cpp). Cresce ao ar livre, derrete sob teto.
				xui::checkbox( "frost", weather.frost );
				if ( xui::begin_popup( "##frost_popup", 220.0f ) )
				{
					xui::checkbox( "keep indoors##frost", weather.frost_indoors );
					// grow/melt eram convars r_csgo_frost_*; o CS2 1.41.9.8 (11-17) tirou as
					// convars e os tempos ficaram fixos no jogo. Chaves mantidas no config.
					xui::end_popup( );
				}

				xui::checkbox( "rain droplets", weather.rain_droplets );
				if ( xui::begin_popup( "##rain_droplets_popup", 220.0f ) )
				{
					xui::slider_float( "intensity##rain", weather.rain_droplets_intensity, 0.0f, 2.0f, "%.2f" );
					xui::slider_float( "density##rain", weather.rain_droplets_density, 0.25f, 3.0f, "%.2f" );
					xui::slider_float( "speed##rain", weather.rain_droplets_speed, 0.0f, 2.0f, "%.2f" );
					xui::slider_float( "size##rain", weather.rain_droplets_size, 0.25f, 2.0f, "%.2f" );
					xui::slider_float( "fog##rain", weather.rain_droplets_fog, 0.0f, 1.0f, "%.2f" );
					// pulo/queda/pouso aceleram, flick de mouse arrasta pro lado
					xui::slider_float( "react##rain", weather.rain_droplets_react, 0.0f, 2.0f, "%.2f" );
					xui::end_popup( );
				}

				// ── material de verdade no chao (world/impl/surface_weather.cpp) ──
				// coverage: < .25 chao externo, < .50 + telhados/escadas, resto = todo piso.
				const auto coverage_text = [ ]( float amount ) -> std::string_view
					{
						if ( !std::isfinite( amount ) || amount < 0.25f ) return "Ground, tiles & slabs.";
						if ( amount < 0.5f ) return "+ roofs & stairs.";
						return "+ every flat surface.";
					};

				xui::checkbox( "snow cover", weather.snow_cover );
				if ( xui::begin_popup( "##snowcover_popup", 220.0f ) )
				{
					xui::checkbox( "auto with snow weather##snowcover", weather.snow_cover_auto );
					xui::slider_float( "coverage##snowcover", weather.snow_cover_amount, 0.0f, 1.0f, "%.2f" );
					xui::text( coverage_text( weather.snow_cover_amount.value ), { 150, 160, 185, 255 } );
					xui::color_picker( "color##snowcover", weather.snow_cover_color, 0.0f, false );
					xui::slider_float( "sparkle##snowcover", weather.snow_cover_sparkle, 0.0f, 1.0f, "%.2f" );
					// desmarcado = neve nativa do cbble tambem em parede/telhado/prop (mapas csgo_environment)
					xui::checkbox( "floors only##snowcover", weather.snow_cover_tops_off );
					xui::checkbox( "on objects##snowcover", weather.snow_on_objects );
					xui::end_popup( );
				}

				// ── neve funda: malha 3D de verdade (world/impl/deep_snow.cpp) ──
				xui::checkbox( "deep snow", weather.deep_snow );
				if ( xui::begin_popup( "##deepsnow_popup", 220.0f ) )
				{
					constexpr const char* k_levels[ ]{ "dusting", "light", "moderate", "heavy", "blizzard", "custom" };
					weather.deep_snow_level.value = std::clamp( weather.deep_snow_level.value, 0, 5 );
					// Nivel = espessura + neve caindo + vento/nevoa (heavy/blizzard).
					if ( xui::combo( "level##deepsnow", weather.deep_snow_level.value, k_levels, 6 ) )
						features::world::deep_snow::apply_level( weather.deep_snow_level.value );
					bool edited = false;
					edited |= xui::slider_float( "depth##deepsnow", weather.deep_snow_depth, 0.5f, 32.0f, "%.1f u" );
					edited |= xui::slider_float( "ground##deepsnow", weather.deep_snow_ground, 0.0f, 8.0f, "%.1f u" );
					edited |= xui::slider_float( "drifts##deepsnow", weather.deep_snow_drifts, 0.0f, 1.0f, "%.2f" );
					edited |= xui::slider_float( "softness##deepsnow", weather.deep_snow_softness, 0.0f, 1.0f, "%.2f" );
					xui::slider_float( "distance##deepsnow", weather.deep_snow_distance, 1024.0f, 8192.0f, "%.0f u" );
					if ( edited ) weather.deep_snow_level.value = 5;
					xui::end_popup( );
				}

				xui::checkbox( "puddles", weather.puddles );
				if ( xui::begin_popup( "##puddles_popup", 220.0f ) )
				{
					xui::checkbox( "auto with rain weather##puddles", weather.puddles_auto );
					xui::slider_float( "coverage##puddles", weather.puddles_amount, 0.0f, 1.0f, "%.2f" );
					xui::text( coverage_text( weather.puddles_amount.value ), { 150, 160, 185, 255 } );
					xui::slider_float( "reflection##puddles", weather.puddles_reflection, 0.0f, 1.0f, "%.2f" );
					xui::slider_float( "patches##puddles", weather.puddles_ripple, 0.0f, 1.0f, "%.2f" );
					xui::end_popup( );
				}

				xui::checkbox( "wind", weather.wind );
				if ( xui::begin_popup( "##wind_popup", 220.0f ) )
				{
					xui::slider_float( "strength##wind", weather.wind_strength, 0.0f, 5.0f, "%.1f" );
					xui::slider_float( "direction##wind", weather.wind_direction, 0.0f, 360.0f, "%.0f" );
					xui::slider_float( "turbulence##wind", weather.wind_turbulence, 0.0f, 5.0f, "%.1f" );
					xui::end_popup( );
				}

				xui::end_child( );
			}

			xui::end_column( );
		}

	}


	namespace {

		struct preview_icon
		{
			ID3D11ShaderResourceView* texture{};
			float w{};
			float h{};
		};

		// Icone da HUD do jogo (o mesmo que o item ESP desenha). No jogo vem do
		// systems::g_icons (le o pak01 do CS2); no AmphsPreview vem de
		// bin/preview_icons/<nome>.svg, extraido do mesmo pak.
		preview_icon item_icon( const char* name, float scale )
		{
#ifdef AMPHS_PREVIEW
			struct entry { Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> tex; int w{}, h{}; };
			static std::map<std::string, entry> cache{};
			const auto key = std::format( "{}@{:.2f}", name, scale );
			auto it = cache.find( key );
			if ( it == cache.end( ) )
			{
				entry e{};
				wchar_t exe[ MAX_PATH ]{};
				manual_resolver::module_file_name( manual_resolver::get_exe_module( ), exe, MAX_PATH );
				const auto path = std::filesystem::path( exe ).parent_path( ) / L"preview_icons" / ( std::string( name ) + ".svg" );
				std::ifstream file( path, std::ios::binary );
				if ( file )
				{
					const std::string svg( ( std::istreambuf_iterator<char>( file ) ), std::istreambuf_iterator<char>( ) );
					e.tex = xdraw::load_svg( svg.c_str( ), scale, &e.w, &e.h );
				}
				it = cache.emplace( key, std::move( e ) ).first;
			}
			if ( !it->second.tex ) return {};
			return { it->second.tex.Get( ), static_cast<float>( it->second.w ), static_cast<float>( it->second.h ) };
#else
			const auto ico = systems::g_icons.get( std::string( name ), scale );
			if ( !ico || !ico->texture ) return {};
			return { ico->texture.Get( ), static_cast<float>( ico->width ), static_cast<float>( ico->height ) };
#endif
		}

	} // namespace

	// Preview do item ESP: arma representativa da classe. No jogo e o modelo
	// 3D do Panorama (MapItemPreviewPanel) pintado pelo item chams com o
	// material real da camada escolhida; ate o painel compor, e fora do jogo,
	// fica o icone da HUD tingido com a cor do chams. Box/icone/nome por cima,
	// iguais aos do item.overlay.cpp.
	void menu::draw_item_preview( int item_group ) const
	{
		constexpr const char* k_models[ ]{ "deagle", "mp9", "ak47", "nova", "awp", "hegrenade" };
		item_group = std::clamp( item_group, 0, 5 );
		const auto* model = k_models[ item_group ];

		const auto& item = settings::g_esp.m_item;
		const auto& ov = item.m_overlay.groups[ item_group ];
		const auto& chams = item.m_chams.groups[ item_group ];
		const auto& glow = item.m_glow.groups[ item_group ];
		const bool esp_on = const_cast< settings::esp::item::overlay& >( item.m_overlay ).group_toggle( item_group ).value;
		const bool glow_on = const_cast< settings::esp::item::glow& >( item.m_glow ).group_toggle( item_group ).value;

		const auto avail_w = xui::layout::avail( ).first;
		const auto stage = xui::layout::item( avail_w, 216.0f );
		world_ui::stage_w = stage.w;
		world_ui::stage_h = stage.h;
		auto& dl = xui::draw::current( );
		const auto& st = xui::ctx( ).style;

		dl.rect_filled( stage.x, stage.y, stage.w, stage.h, xdraw::color{ 0, 0, 0, 70 }, xdraw::corner_radius{ 6.0f } );

		// divisor arrastavel igual ao do preview de player (duplo clique centraliza)
		auto& split = world_ui::preview_split;
		const bool split_hot = features::preview::update_comparison_split( stage, split, true, true );
		const auto split_x = std::round( stage.x + stage.w * split );

		// retangulo da arma na tela: ancora do box e do rotulo
		xui::rect model_rect{ stage.x + stage.w * 0.12f, stage.y + stage.h * 0.30f, stage.w * 0.76f, stage.h * 0.36f };

		const auto frame = features::preview::get_frame( );
		const auto hidden_frame = features::preview::get_occluded_frame( );
		const bool live = frame.valid && frame.width && frame.height
			&& hidden_frame.valid && hidden_frame.width == frame.width && hidden_frame.height == frame.height
			&& features::preview::get_status( ) == features::preview::status::ready;

		if ( live )
		{
			// mesmo recorte do preview de player: preserva a proporcao
			auto span_u = 1.0f, span_v = 1.0f;
			const auto source_aspect = static_cast< float >( frame.width ) / static_cast< float >( frame.height );
			const auto view_aspect = stage.w / stage.h;
			if ( view_aspect > source_aspect ) span_v = source_aspect / view_aspect;
			else if ( view_aspect < source_aspect ) span_u = view_aspect / source_aspect;
			features::preview::draw_comparison_images( dl, stage, hidden_frame.texture, frame.texture, split,
				0.5f - span_u * 0.5f, 0.5f - span_v * 0.5f, 0.5f + span_u * 0.5f, 0.5f + span_v * 0.5f,
				xdraw::color{ 255, 255, 255, 255 } );
		}
		else
		{
			// Enquanto o modelo 3D nao compoe: bolinha girando (anel de 8 pontos
			// com rastro), no lugar do icone da HUD tingido.
			const auto t = std::chrono::duration<float>( std::chrono::steady_clock::now( ).time_since_epoch( ) ).count( );
			const auto cx = std::floor( stage.x + stage.w * 0.5f ) + 0.5f;
			const auto cy = std::floor( stage.y + ( stage.h - 24.0f ) * 0.5f ) + 0.5f;
			constexpr int k_dots = 8;
			constexpr float k_radius = 11.0f;
			const auto head = static_cast< int >( t * 12.0f ) % k_dots;
			for ( int i = 0; i < k_dots; ++i )
			{
				const auto a = static_cast< float >( i ) * 2.0f * std::numbers::pi_v<float> / k_dots - std::numbers::pi_v<float> * 0.5f;
				const auto age = ( head - i + k_dots ) % k_dots;
				const auto alpha = static_cast< std::uint8_t >( 235 - age * 26 );
				dl.circle_filled( cx + std::cos( a ) * k_radius, cy + std::sin( a ) * k_radius, age == 0 ? 2.6f : 2.0f,
					st.text.alpha( alpha ) );
			}
		}

		// divisor + rotulos, mesmo desenho do preview de player (so com o 3D
		// composto: carregando fica so a bolinha)
		if ( live )
		{
			const auto line = st.text_dim.alpha( split_hot ? 245 : 150 );
			dl.line( split_x, stage.y + 22.0f, split_x, stage.bottom( ), line );
			dl.rect_filled( split_x - 4.0f, stage.y + stage.h * 0.5f - 11.0f, 8.0f, 22.0f, xdraw::color{ 12, 12, 14, 255 }, xdraw::corner_radius{ 3.0f } );
			dl.rect( split_x - 4.0f, stage.y + stage.h * 0.5f - 11.0f, 8.0f, 22.0f, line, xdraw::corner_radius{ 3.0f } );
			dl.text( stage.x + 6.0f, stage.y + 4.0f, "invisible", st.text_dim );
			const auto [tw, th] = xdraw::measure_text( "visible" );
			dl.text( stage.right( ) - tw - 6.0f, stage.y + 4.0f, "visible", st.text_dim );
		}

		if ( !esp_on )
		{
			const auto* hint = "item esp off";
			const auto [tw, th] = xdraw::measure_text( hint );
			dl.text( std::floor( stage.x + ( stage.w - tw ) * 0.5f ), stage.bottom( ) - th - 10.0f, hint, st.text_dim );
			return;
		}
		// box/icone/nome so por cima do modelo composto
		if ( !live ) return;

		auto label_y = model_rect.bottom( ) + 3.0f;
		const auto label_x = model_rect.x + model_rect.w * 0.5f;
		if ( ov.box.value )
		{
			// mesmo traco do ESP: linha unica, sem contorno, alinhada ao pixel
			const auto x0 = std::floor( model_rect.x - 6.0f ) + 0.5f, y0 = std::floor( model_rect.y - 6.0f ) + 0.5f;
			const auto bw = std::floor( model_rect.w + 12.0f ), bh = std::floor( model_rect.h + 12.0f );
			dl.rect( x0, y0, bw, bh, ov.box_color.value, ov.box_thickness.value, false );
			label_y = y0 + bh + 3.0f;
		}

		using display = settings::esp::item::overlay::group::display_type;
		const auto show_icon = ov.display.value == display::icon || ov.display.value == display::text_and_icon;
		const auto show_text = ov.display.value == display::text || ov.display.value == display::text_and_icon;
		if ( show_icon )
		{
			const auto mini = item_icon( model, 0.35f );
			if ( mini.texture )
			{
				const auto sx = std::floor( label_x - mini.w * 0.5f ), sy = std::floor( label_y );
				constexpr xdraw::color outline{ 0, 0, 0, 255 };
				dl.image( sx - 1.0f, sy, mini.w, mini.h, mini.texture, outline );
				dl.image( sx + 1.0f, sy, mini.w, mini.h, mini.texture, outline );
				dl.image( sx, sy - 1.0f, mini.w, mini.h, mini.texture, outline );
				dl.image( sx, sy + 1.0f, mini.w, mini.h, mini.texture, outline );
				dl.image( sx, sy, mini.w, mini.h, mini.texture, ov.icon_color.value );
				label_y += mini.h + 1.0f;
			}
		}
		if ( show_text )
		{
			xdraw::push_font( rendering::g_fonts.smallest_pixel7[ rendering::fonts::size::normal ] );
			const auto [tw, th] = xdraw::measure_text( model );
			dl.text( std::floor( label_x - tw * 0.5f ), std::floor( label_y ), model, ov.text_color.value, xdraw::text_style::outlined );
			xdraw::pop_font( );
		}
	}

	// Alimenta o painel 3D enquanto o card PREVIEW esta na tela. O painel do
	// Panorama morre 5 s depois da ultima request, entao renova todo frame.
	void menu::submit_item_preview( ) const
	{
		static bool was_active{};
		const bool active = this->m_open && this->m_tab == static_cast< int >( tab::visuals ) && this->m_subtab == 3
			&& world_ui::section == 0 && world_ui::items_visible;
		world_ui::items_visible = false;

		if ( !active )
		{
			if ( was_active )
			{
				// sai da aba: o chams para de pintar o painel e o giro nao vaza
				// pro preview da aba de skins
				features::esp::item::chams::set_preview_group( -1, 1 );
				auto& c = xui::ctx( );
				if ( c.active_slider == reinterpret_cast< std::uintptr_t >( &world_ui::preview_split ) ) c.active_slider = xui::null_id;
				was_active = false;
			}
			return;
		}
		was_active = true;

		const auto group = std::clamp( world_ui::item_group, 0, 5 );
		features::esp::item::chams::set_preview_group( group, world_ui::preview_layer );

		// deagle, mp9, ak47, nova, awp, he — mesmos do icone do card
		constexpr std::uint16_t k_defs[ ]{ 1, 34, 7, 35, 9, 44 };
		auto request = features::preview::make_weapon_request( k_defs[ group ], settings::changer::applied_skin{} );
		request.viewport_w = static_cast< std::uint32_t >( std::lround( world_ui::stage_w ) );
		request.viewport_h = static_cast< std::uint32_t >( std::lround( world_ui::stage_h ) );
		// dois paineis (invisivel|visivel); o balanco e nativo do painel
		request.compare_chams = true;
		features::preview::submit( request );
	}

} // namespace rendering
