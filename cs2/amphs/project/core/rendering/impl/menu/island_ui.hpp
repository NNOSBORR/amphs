#pragma once

// Island (2026-11-10, etapa 4): pecas avulsas das telas grandes (Recorder,
// Lua, Configs, List, Materials). O card flutuante em si e o begin_child com
// style.card_glass (xui.cpp) e o vidro avulso e o rendering::glass_panel
// (menu.core.cpp); aqui ficam o chip, o estilo de chip pros campos/botoes do
// xui e o tooltip.
//
// Incluir DEPOIS do rendering.hpp (usa xui, xdraw, tokens e g_fonts).

namespace rendering::island {

	[[nodiscard]] inline std::uint8_t a8( float v, float alpha = 1.0f )
	{
		return static_cast< std::uint8_t >( std::clamp( v * alpha, 0.0f, 255.0f ) );
	}

	// largura util do corpo: nas telas de card o m_body_w leva a calha da
	// rolagem das colunas; aqui o corpo acaba junto com a ilha
	[[nodiscard]] inline float body_width( float body_x, float body_w, float menu_x, float menu_w )
	{
		return std::min( body_w, menu_x + menu_w - body_x );
	}

	[[nodiscard]] inline xdraw::font* font_bold( )
	{
		return g_fonts.nav_bold ? g_fonts.nav_bold : g_fonts.inter_bold[ fonts::size::petite ];
	}

	[[nodiscard]] inline xdraw::font* font_regular( )
	{
		return g_fonts.nav_regular ? g_fonts.nav_regular : g_fonts.inter_medium[ fonts::size::petite ];
	}

	// mouse dentro do recorte atual (linha meio escondida na borda da lista
	// rolavel nao recebe hover/clique)
	[[nodiscard]] inline bool mouse_in_clip( )
	{
		const auto& in = xui::ctx( ).input;
		const auto& clips = xui::draw::current( ).clip_stack;
		if ( clips.empty( ) ) return true;
		const auto& c = clips.back( );
		return in.mouse_x >= c.left && in.mouse_x < c.right && in.mouse_y >= c.top && in.mouse_y < c.bottom;
	}

	// Campos de texto e botoes do xui viram chips enquanto o objeto vive: raio
	// 10, branco 10%, sem contorno duro. Vale so para a pagina que o declara.
	struct chip_style
	{
		explicit chip_style( float field_h = 26.0f )
		{
			const auto fill = tokens::col_text.alpha( 26 );
			const auto none = tokens::col_text.alpha( 0 );
			xui::push_style_color( xui::style_col::button_bg, fill );
			xui::push_style_color( xui::style_col::button_hovered, tokens::col_text.alpha( 44 ) );
			xui::push_style_color( xui::style_col::button_border, none );
			xui::push_style_color( xui::style_col::text_input_bg, fill );
			xui::push_style_color( xui::style_col::text_input_border, none );
			xui::push_style_var( xui::style_var::button_rounding, 10.0f );
			xui::push_style_var( xui::style_var::text_input_rounding, 10.0f );
			xui::push_style_var( xui::style_var::text_input_h, field_h );
		}
		~chip_style( )
		{
			xui::pop_style_var( 3 );
			xui::pop_style_color( 5 );
		}
		chip_style( const chip_style& ) = delete;
		chip_style& operator=( const chip_style& ) = delete;
	};

	// botao do xui preenchido com a cor de controle ligado (acao principal)
	struct accent_button_style
	{
		accent_button_style( )
		{
			const auto on = xui::ctx( ).style.control_on;
			xui::push_style_color( xui::style_col::button_bg, on.alpha( 235 ) );
			xui::push_style_color( xui::style_col::button_hovered, xui::lerp( on, xdraw::color{ 255, 255, 255, 255 }, 0.14f ) );
			xui::push_style_color( xui::style_col::text_dim, xdraw::color{ 255, 255, 255, 240 } );
			xui::push_style_color( xui::style_col::text, xdraw::color{ 255, 255, 255, 255 } );
		}
		~accent_button_style( ) { xui::pop_style_color( 4 ); }
		accent_button_style( const accent_button_style& ) = delete;
		accent_button_style& operator=( const accent_button_style& ) = delete;
	};

	enum class chip_kind { plain, tint, danger };

	// Chip: raio 10, branco 10% (sem contorno duro). tint = estado ligado (tinta
	// da cor de controle); danger = rosado (acao destrutiva). Devolve true no
	// clique.
	inline bool chip( std::uintptr_t id, const xui::rect& r, std::string_view label, chip_kind kind = chip_kind::plain,
		float alpha = 1.0f, bool enabled = true, xdraw::font* font = nullptr, float radius = 10.0f )
	{
		auto& c = xui::ctx( );
		auto& dl = xui::draw::current( );
		const auto hovered = enabled && !c.overlay_blocking( ) && c.input.in_rect( r ) && mouse_in_clip( );
		const auto hv = xui::anim::lerp( id, hovered ? 1.0f : 0.0f, 16.0f );
		const auto dim = enabled ? 1.0f : 0.45f;

		auto bg = tokens::col_text.alpha( a8( 26.0f + 18.0f * hv, alpha * dim ) );
		auto ink = tokens::col_text.alpha( a8( 235.0f + 20.0f * hv, alpha * dim ) );
		if ( kind == chip_kind::tint )
		{
			bg = c.style.control_on.alpha( a8( 120.0f + 60.0f * hv, alpha * dim ) );
			ink = xdraw::color{ 255, 255, 255, a8( 245.0f, alpha * dim ) };
		}
		else if ( kind == chip_kind::danger )
		{
			bg = xdraw::color{ 233, 120, 140, a8( 36.0f + 44.0f * hv, alpha * dim ) };
			ink = xui::lerp( xdraw::color{ 244, 164, 178, 255 }, xdraw::color{ 255, 214, 222, 255 }, hv ).alpha( a8( 255.0f, alpha * dim ) );
		}

		if ( bg.a > 0 )
		{
			dl.rect_filled( r.x, r.y, r.w, r.h, bg, xdraw::corner_radius{ std::min( radius, r.h * 0.5f ) } );
		}

		auto* f = font ? font : font_regular( );
		xdraw::push_font( f );
		const auto text = xui::truncate( label, r.w - 8.0f );
		const auto [ tw, th ] = xdraw::measure_text( text );
		dl.text( std::floor( r.x + ( r.w - tw ) * 0.5f ), std::floor( r.y + ( r.h - th ) * 0.5f ), text, ink );
		xdraw::pop_font( );

		return hovered && c.input.mouse_clicked;
	}

	// Tooltip numa pilula opaca, na camada de cima. Centrado sob (ou sobre) a
	// ancora.
	inline void tooltip( const xui::rect& anchor, std::string_view text, float alpha = 1.0f, bool above = false )
	{
		if ( text.empty( ) || alpha <= 0.02f )
		{
			return;
		}

		auto& top = xdraw::get( xdraw::layer::top );
		auto* f = font_regular( );
		const auto [ tw, th ] = xdraw::measure_text( text, f );
		const auto w = std::floor( tw + 20.0f );
		const auto h = 24.0f;
		const auto x = std::max( 6.0f, std::floor( anchor.x + ( anchor.w - w ) * 0.5f ) );
		const auto y = above ? anchor.y - h - 6.0f : anchor.bottom( ) + 6.0f;

		top.rect_filled( x, y + 2.0f, w, h, xdraw::color{ 0, 0, 0, a8( 70.0f, alpha ) }, xdraw::corner_radius{ 12.0f } );
		top.rect_filled( x, y, w, h, tokens::col_elevated.alpha( a8( 250.0f, alpha ) ), xdraw::corner_radius{ 12.0f } );
		top.rect( x, y, w, h, tokens::col_text.alpha( a8( 30.0f, alpha ) ), xdraw::corner_radius{ 12.0f }, 1.0f );
		top.text( std::floor( x + 10.0f ), std::floor( y + ( h - th ) * 0.5f ), text, tokens::col_text.alpha( a8( 250.0f, alpha ) ), f );
	}

} // namespace rendering::island
