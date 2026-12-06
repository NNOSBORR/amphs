#pragma once

// Seletor visual do shader sky (world visuals > shader sky, 10-11): no popup do shader
// sky, a linha "sky" abre um popup proprio com abas por pack e cards com miniatura
// (miniaturas dos packs embutidos = as mesmas dos shader materials). A engrenagem do
// card seleciona o ceu e troca o popup pros ajustes (sliders do pack, intensidade,
// velocidade, posicao, cores) — os mesmos do popup do shader sky.
// Mesmo motivo do chams_material_picker: o xui nao empilha popups, entao a linha fecha
// o popup do shader sky e draw_sky_popup( ) (menu.core.cpp) desenha o novo.

#include <core/settings.hpp>
#include <core/features/world/sky_shader.hpp>
#include "chams_material_picker.hpp"

namespace rendering::sky_picker {

	namespace ssky = features::world::sky_shader;
	namespace sm = features::world::shader_materials;

	inline constexpr const char* k_popup{ "##shader_sky_picker" };
	inline constexpr float k_popup_w{ 300.0f };

	inline bool g_armed{};               // popup em uso (aberto pela linha)
	inline xui::rect g_anchor{};
	inline bool g_settings{};            // mostrando os ajustes em vez da grade
	inline int g_tab{ -1 };              // pack mostrado na grade (-1 = o selecionado)
	inline float g_scroll{};
	inline int g_pending_pack{ -1 };     // troca de pack: o ceu entra quando o pack ja estiver ativo
	inline int g_pending_sky{ -1 };
	// abre no frame seguinte ao clique, com o botao solto (mesmo motivo do chams_material_picker)
	inline bool g_open_pending{};

	[[nodiscard]] inline int current_sky( );

	// slot de shader material do ceu `sky` do pack (so packs embutidos tem), -1 = nenhum
	[[nodiscard]] inline int slot_of( const ssky::pack_info& p, int sky )
	{
		if ( p.builtin < 0 )
			return -1;
		for ( int i = 0; i < sm::k_slot_count; ++i )
		{
			const auto& s = sm::k_slots[ i ];
			if ( !s.square && s.pack == p.builtin && s.sky == std::max( sky, 0 ) )
				return i;
		}
		return -1;
	}

	// miniatura (ou o ceu ao vivo, animado, com `live`)
	inline ID3D11ShaderResourceView* thumb( const ssky::pack_info& p, int sky, bool live = false )
	{
		const auto slot = slot_of( p, sky );
		return slot >= 0 ? chams_picker::shader_ui::card_texture( slot, live ) : nullptr;
	}

	// Painel do ceu arrastavel: horizontal = rotation, vertical = tilt; duplo clique zera.
	// O panorama (equiretangular 2:1) desliza junto com a rotacao.
	inline void draw_rotation_pad( settings::world::scene::skyboxing& sk )
	{
		auto& c = xui::ctx( );
		auto& input = c.input;
		auto& dl = xui::draw::current( );
		const auto* p = ssky::selected( );
		const auto w = xui::layout::avail( ).first;
		const auto r = xui::layout::item( w, std::floor( w * 0.42f ) );
		const auto id = xui::make_id( "##ssky_rotation_pad" );
		static float last_x{}, last_y{};

		const auto hovered = !c.overlay_blocking( ) && input.in_rect( r );
		if ( hovered && input.mouse_double_clicked )
		{
			sk.shader_sky_rotation.value = 0.0f;
			sk.shader_sky_tilt.value = 0.0f;
		}
		else if ( hovered && input.mouse_clicked && c.active_slider == xui::null_id )
		{
			c.active_slider = id;
			last_x = input.mouse_x;
			last_y = input.mouse_y;
		}
		if ( c.active_slider == id )
		{
			c.active_window = xui::null_id;
			if ( input.mouse_down )
			{
				auto rot = sk.shader_sky_rotation.value - ( input.mouse_x - last_x ) * ( 360.0f / std::max( r.w, 1.0f ) );
				rot = std::remainder( rot, 360.0f );
				sk.shader_sky_rotation.value = std::clamp( rot, -180.0f, 180.0f );
				sk.shader_sky_tilt.value = std::clamp( sk.shader_sky_tilt.value - ( input.mouse_y - last_y ) * 0.4f, -90.0f, 90.0f );
				last_x = input.mouse_x;
				last_y = input.mouse_y;
			}
			else
			{
				c.active_slider = xui::null_id;
			}
		}

		// panorama deslizando com a rotacao (u envolve: 2 pedacos)
		if ( const auto srv = p ? thumb( *p, current_sky( ), true ) : nullptr )
		{
			auto u = sk.shader_sky_rotation.value / 360.0f;
			u -= std::floor( u );
			const auto split = r.w * ( 1.0f - u );
			dl.image_uv( r.x, r.y, split, r.h, srv, u, 0.0f, 1.0f, 1.0f );
			if ( u > 0.0f )
				dl.image_uv( r.x + split, r.y, r.w - split, r.h, srv, 0.0f, 0.0f, u, 1.0f );
		}
		else
		{
			dl.rect_filled( r.x, r.y, r.w, r.h, tokens::col_elevated, xdraw::corner_radius{ 4.0f } );
		}

		// horizonte (tilt) e mira do centro
		const auto active = c.active_slider == id;
		const auto line_col = active ? c.style.accent : xdraw::color{ 255, 255, 255, 150 };
		const auto hy = std::floor( r.y + r.h * 0.5f + ( sk.shader_sky_tilt.value / 90.0f ) * r.h * 0.5f );
		dl.line( r.x, hy, r.right( ), hy, line_col, 1.0f );
		dl.line( r.x + r.w * 0.5f, r.y, r.x + r.w * 0.5f, r.bottom( ), xdraw::color{ 255, 255, 255, 60 }, 1.0f );
		dl.rect( r.x, r.y, r.w, r.h, active || hovered ? c.style.accent : tokens::col_text_dim.alpha( 60 ), xdraw::corner_radius{ 4.0f } );

		const auto info = std::format( "{:.0f} deg   tilt {:.0f}", sk.shader_sky_rotation.value, sk.shader_sky_tilt.value );
		const auto [iw, ih] = xdraw::measure_text( info );
		dl.rect_filled( r.x + 4.0f, r.bottom( ) - ih - 8.0f, iw + 8.0f, ih + 4.0f, xdraw::color{ 0, 0, 0, 150 }, xdraw::corner_radius{ 3.0f } );
		dl.text( r.x + 8.0f, r.bottom( ) - ih - 6.0f, info, xdraw::color{ 255, 255, 255, 230 } );
		if ( hovered && !active )
		{
			constexpr const char* k_hint{ "drag to rotate  -  double click resets" };
			const auto [hw, hh] = xdraw::measure_text( k_hint );
			dl.text( std::floor( r.x + ( r.w - hw ) * 0.5f ), r.y + 6.0f, k_hint, xdraw::color{ 255, 255, 255, 200 } );
		}
	}

	[[nodiscard]] inline int sky_count( const ssky::pack_info& p )
	{
		return p.sky_names.empty( ) || p.params.empty( ) ? 1 : static_cast< int >( p.sky_names.size( ) );
	}

	[[nodiscard]] inline std::string sky_name( const ssky::pack_info& p, int sky )
	{
		if ( sky_count( p ) == 1 )
			return p.name;
		return sky >= 0 && sky < static_cast< int >( p.sky_names.size( ) ) ? p.sky_names[ sky ] : p.name;
	}

	// ceu atual do pack selecionado (slider 0 = indice do ceu em pack combinado)
	[[nodiscard]] inline int current_sky( )
	{
		const auto* p = ssky::selected( );
		if ( !p || sky_count( *p ) == 1 )
			return 0;
		return std::clamp( static_cast< int >( std::lround( ssky::param_values( )[ 0 ] ) ), 0, sky_count( *p ) - 1 );
	}

	inline void apply_pending( )
	{
		if ( g_pending_pack < 0 || ssky::selected_index( ) != g_pending_pack )
			return;
		if ( const auto* p = ssky::selected( ); p && sky_count( *p ) > 1 && g_pending_sky >= 0 )
			ssky::param_values( )[ 0 ] = static_cast< float >( std::min( g_pending_sky, sky_count( *p ) - 1 ) );
		g_pending_pack = g_pending_sky = -1;
	}

	inline void pick( int pack, int sky )
	{
		if ( ssky::selected_index( ) != pack )
			ssky::select( pack );
		g_pending_pack = pack;
		g_pending_sky = sky;
		apply_pending( );
	}

	// Ajustes do ceu selecionado: sliders do pack (sem o "sky", que e a grade) e os gerais.
	inline void draw_settings( settings::world::scene::skyboxing& sk )
	{
		draw_rotation_pad( sk );
		if ( const auto* pack = ssky::selected( ) )
		{
			float* values = ssky::param_values( );
			const auto combined = sky_count( *pack ) > 1;
			const int sky = combined ? current_sky( ) : -1;
			// Rotulos estaveis (o xui pode guardar o string_view do label).
			static std::array<std::string, ssky::k_max_params> labels{};
			// Ceu sem rotulo proprio nenhum (pack amphs skies): sliders comuns do json.
			const bool sky_labeled = sky >= 0 && sky < static_cast< int >( pack->sky_labels.size( ) )
				&& std::ranges::any_of( pack->sky_labels[ sky ], [ ]( const std::string& l ) { return !l.empty( ); } );
			for ( int i = combined ? 1 : 0; i < static_cast< int >( pack->params.size( ) ); ++i )
			{
				const auto& prm = pack->params[ i ];
				std::string text = prm.label;
				if ( sky_labeled )
				{
					// Setting sem uso no ceu escolhido some.
					const auto& l = pack->sky_labels[ sky ][ i ];
					if ( l.empty( ) ) continue;
					text = l;
				}
				labels[ i ] = text + "##sskyp" + std::to_string( i );
				xui::slider_float( labels[ i ], values[ i ], prm.min, prm.max, "%.2f" );
			}
		}

		xui::slider_float( "intensity##ssky", sk.shader_sky_brightness.value, 0.0f, 16.0f, "%.2fx" );
		xui::slider_float( "speed##ssky", sk.shader_sky_speed.value, 0.0f, 4.0f, "%.2fx" );
		xui::slider_float( "rotation##ssky", sk.shader_sky_rotation.value, -180.0f, 180.0f, "%.0f deg" );
		xui::slider_float( "tilt##ssky", sk.shader_sky_tilt.value, -90.0f, 90.0f, "%.0f deg" );
		xui::slider_float( "spin##ssky", sk.shader_sky_spin.value, -30.0f, 30.0f, "%.1f/s" );
		if ( xui::button( "reset position##ssky", 200.0f, 24.0f ) )
		{
			sk.shader_sky_rotation.value = 0.0f;
			sk.shader_sky_tilt.value = 0.0f;
			sk.shader_sky_spin.value = 0.0f;
		}
		xui::color_picker( "primary##ssky", sk.shader_sky_primary.value, 0.0f, false );
		xui::color_picker( "secondary##ssky", sk.shader_sky_secondary.value, 0.0f, false );

		if ( !ssky::status( ).empty( ) )
			xui::text( ssky::status( ), ssky::status_is_error( ) ? xdraw::color{ 255, 120, 120, 255 } : xdraw::color{ 150, 160, 185, 255 } );
		if ( xui::button( "reset settings##ssky", 200.0f, 24.0f ) ) ssky::reset_params( );
	}

	// Linha "sky: [miniatura] nome" no popup do shader sky.
	inline void draw_row( )
	{
		auto& c = xui::ctx( );
		auto& dl = xui::draw::current( );
		const auto* p = ssky::selected( );
		const auto sky = current_sky( );

		constexpr auto k_row_h = 34.0f;
		const auto r = xui::layout::item( xui::layout::avail( ).first, k_row_h );
		const auto hovered = !c.overlay_blocking( ) && c.input.in_rect( r );
		dl.rect_filled( r.x, r.y + 1.0f, r.w, r.h - 2.0f, hovered ? xui::lighten( tokens::col_card, 1.8f ) : tokens::col_elevated, xdraw::corner_radius{ 4.0f } );
		const auto th = k_row_h - 6.0f;
		const auto tw = std::floor( th * 1.7f );
		if ( const auto srv = p ? thumb( *p, sky, true ) : nullptr )
			dl.image( r.x + 3.0f, r.y + 3.0f, tw, th, srv, xdraw::corner_radius{ 3.0f } );
		else
			dl.rect( r.x + 3.0f, r.y + 3.0f, tw, th, tokens::col_text_dim.alpha( 90 ), xdraw::corner_radius{ 3.0f } );
		const std::string text = p ? sky_name( *p, sky ) : std::string( "no packs" );
		const auto shown = xui::truncate( text, r.w - tw - 34.0f );
		const auto [sw, sh] = xdraw::measure_text( shown );
		dl.text( std::floor( r.x + tw + 10.0f ), std::floor( r.y + ( k_row_h - sh ) * 0.5f ), shown, tokens::col_text );
		chams_picker::shader_ui::draw_gear( dl, r.right( ) - 12.0f, r.y + k_row_h * 0.5f, 4.5f, hovered ? c.style.accent : tokens::col_text_dim, tokens::col_elevated );

		if ( hovered && c.input.mouse_clicked && p )
		{
			g_armed = true;
			g_anchor = r;
			g_settings = false;
			g_tab = -1;
			g_scroll = 0.0f;
			if ( const auto win = xui::layout::current_window( ); win && win->is_popup && win->group_id != xui::null_id )
				xui::overlays::close( win->group_id );
			g_open_pending = true;
		}
	}

	inline void draw_grid( )
	{
		auto& c = xui::ctx( );
		auto& input = c.input;
		const auto& packs = ssky::packs( );
		const auto selected = ssky::selected_index( );
		if ( g_tab < 0 || g_tab >= static_cast< int >( packs.size( ) ) )
			g_tab = std::max( selected, 0 );

		// abas: um botao por pack, 2 por linha
		{
			const auto bw = xui::layout::item_width( 2 );
			for ( int i = 0; i < static_cast< int >( packs.size( ) ); ++i )
			{
				if ( i % 2 )
					xui::layout::same_line( );
				const auto label = std::format( "{}{}##sskytab{}", i == g_tab ? "> " : "", packs[ i ].name, i );
				if ( xui::button( label, bw, 22.0f ) && g_tab != i )
				{
					g_tab = i;
					g_scroll = 0.0f;
				}
				if ( i % 2 || i + 1 == static_cast< int >( packs.size( ) ) )
					xui::layout::new_line( );
			}
		}
		if ( packs.empty( ) )
			return;

		const auto& pack = packs[ g_tab ];
		const auto count = sky_count( pack );
		const auto cur = g_tab == selected ? current_sky( ) : -1;

		constexpr int k_cols = 2;
		constexpr auto k_gap = 8.0f;
		constexpr auto k_view_h = 300.0f;
		const auto width = xui::layout::avail( ).first;
		const auto cell_w = std::floor( ( width - 8.0f - k_gap * ( k_cols - 1 ) ) / k_cols );
		const auto cell_h = std::floor( cell_w * 0.58f );
		const auto row_h = cell_h + 16.0f + k_gap;
		const auto rows = ( count + k_cols - 1 ) / k_cols;
		const auto content_h = rows * row_h;
		const auto view_h = std::min( k_view_h, content_h );
		const auto view = xui::layout::item( width, view_h );
		const auto max_scroll = std::max( 0.0f, content_h - view_h );

		const auto view_hovered = !c.overlay_blocking( ) && input.in_rect( view );
		if ( view_hovered && input.scroll_delta != 0.0f && max_scroll > 0.0f )
		{
			g_scroll -= input.scroll_delta * row_h * 0.6f;
			input.scroll_delta = 0.0f;
		}
		g_scroll = std::clamp( g_scroll, 0.0f, max_scroll );

		auto& dl = xui::draw::current( );
		dl.push_clip( view.x, view.y, view.w, view.h );
		for ( int k = 0; k < count; ++k )
		{
			const auto card = xui::rect{ view.x + ( k % k_cols ) * ( cell_w + k_gap ), view.y + ( k / k_cols ) * row_h - g_scroll, cell_w, cell_h };
			if ( card.bottom( ) + 16.0f < view.y || card.y > view.bottom( ) )
				continue;
			const auto gear = xui::rect{ card.right( ) - 18.0f, card.y + 2.0f, 16.0f, 16.0f };
			const auto gear_hovered = view_hovered && input.in_rect( gear );
			const auto hovered = view_hovered && input.in_rect( card ) && !gear_hovered;
			const auto is_sel = k == cur;

			if ( const auto srv = thumb( pack, k, is_sel || hovered || gear_hovered ) )
				dl.image( card.x, card.y, card.w, card.h, srv, xdraw::corner_radius{ 4.0f } );
			else
				dl.rect_filled( card.x, card.y, card.w, card.h, tokens::col_elevated, xdraw::corner_radius{ 4.0f } );
			const auto border = is_sel ? c.style.accent : hovered ? tokens::col_text : tokens::col_text_dim.alpha( 60 );
			dl.rect( card.x, card.y, card.w, card.h, border, xdraw::corner_radius{ 4.0f }, is_sel ? 2.0f : 1.0f );

			dl.circle_filled( gear.x + 8.0f, gear.y + 8.0f, 8.0f, xdraw::color{ 0, 0, 0, static_cast< std::uint8_t >( gear_hovered ? 170 : 110 ) } );
			chams_picker::shader_ui::draw_gear( dl, gear.x + 8.0f, gear.y + 8.0f, 4.5f, gear_hovered ? c.style.accent : tokens::col_text, xdraw::color{ 20, 20, 24, 255 } );

			const auto name = xui::truncate( sky_name( pack, k ), cell_w );
			const auto [tw, th] = xdraw::measure_text( name );
			dl.text( std::floor( card.x + ( cell_w - tw ) * 0.5f ), std::floor( card.bottom( ) + 2.0f ), name,
				is_sel ? c.style.accent : hovered ? tokens::col_text : tokens::col_text_dim );

			if ( input.mouse_clicked && ( gear_hovered || hovered ) )
			{
				if ( !is_sel )
					pick( g_tab, k );
				if ( gear_hovered )
					g_settings = true;
			}
		}
		dl.pop_clip( );

		if ( max_scroll > 0.0f )
		{
			const auto track = xui::rect{ view.right( ) - 3.0f, view.y, 3.0f, view.h };
			const auto bar_h = std::max( 24.0f, view.h * ( view_h / content_h ) );
			const auto bar_y = track.y + ( track.h - bar_h ) * ( g_scroll / max_scroll );
			dl.rect_filled( track.x, track.y, track.w, track.h, tokens::col_text_dim.alpha( 30 ), xdraw::corner_radius{ 1.5f } );
			dl.rect_filled( track.x, bar_y, track.w, bar_h, tokens::col_text.alpha( 140 ), xdraw::corner_radius{ 1.5f } );
		}
	}

	// Uma vez por frame, dentro da janela do menu (menu.core.cpp).
	inline void draw_sky_popup( )
	{
		if ( !g_armed )
			return;
		if ( g_open_pending )
		{
			const auto& input = xui::ctx( ).input;
			if ( input.mouse_clicked || input.mouse_down )
				return;
			g_open_pending = false;
			xui::open_popup( k_popup, g_anchor, k_popup_w );
		}
		ssky::sync_params( );
		apply_pending( );
		const auto* p = ssky::selected( );
		const std::string title = g_settings && p ? std::format( "{} settings", sky_name( *p, current_sky( ) ) ) : std::string( "shader sky" );
		if ( !xui::begin_popup_anchored( k_popup, k_popup_w, g_anchor, title ) )
		{
			g_settings = false;
			return;
		}
		if ( g_settings )
		{
			if ( xui::button( "< skies##sskyback", 96.0f, 22.0f ) )
				g_settings = false;
			else
				draw_settings( settings::g_world.m_scene.skybox );
		}
		else
		{
			draw_grid( );
		}
		xui::end_popup( );
	}

} // namespace rendering::sky_picker
