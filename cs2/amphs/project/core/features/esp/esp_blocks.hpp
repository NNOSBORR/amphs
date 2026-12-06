#pragma once

// Blocos de texto do ESP de jogador (nome+avatar+aviso, arma) posicionados
// pelo esp_layout. O ESP do jogo e o preview do menu chamam estes MESMOS
// desenhos; so os dados mudam (jogador real x amostra fixa).

#include "esp_layout.hpp"
#include "player_label.hpp"

namespace features::esp::layout {

	[[nodiscard]] inline float aligned_x( const rect& r, side s, float w )
	{
		switch ( align_for( s ) )
		{
		case align::left: return r.x;
		case align::right: return r.x + r.w - w;
		default: return std::floor( r.x + ( r.w - w ) * 0.5f );
		}
	}

	// uniao de dois retangulos (o vazio nao conta)
	[[nodiscard]] inline rect unite( const rect& a, const rect& b )
	{
		if ( a.w <= 0.0f || a.h <= 0.0f ) return b;
		if ( b.w <= 0.0f || b.h <= 0.0f ) return a;
		const auto x0 = std::min( a.x, b.x ), y0 = std::min( a.y, b.y );
		const auto x1 = std::max( a.x + a.w, b.x + b.w ), y1 = std::max( a.y + a.h, b.y + b.h );
		return { x0, y0, x1 - x0, y1 - y0 };
	}

	// Nome/avatar e, colado nele, o aviso de cheater. Em cima o aviso fica por
	// fora (acima do nome, como sempre foi); nos outros lados vem depois.
	// Devolve a area desenhada (o preview do menu usa pra clicar/arrastar).
	inline rect draw_label_block( xdraw::draw_list& dl, const box& b, side s, offsets& o,
		std::string_view name, bool avatar, ID3D11ShaderResourceView* texture, xdraw::color color,
		bool warning, xdraw::color warning_color, std::uint8_t opacity = 255 )
	{
		rect area{};
		const auto [lw, lh] = player_label::measure( name, avatar );
		if ( lw > 0.0f )
		{
			const auto r = place( o, b, s, lw, lh + 2.0f );
			// folga de 2px do lado da caixa
			const auto y = ( s == side::bottom ) ? r.y + 2.0f : r.y;
			player_label::draw_at( dl, r.x, y, name, avatar, texture, color, opacity );
			area = unite( area, rect{ r.x, y, lw, lh } );
		}

		if ( warning && warning_color.a )
		{
			const auto [ww, wh] = player_label::measure_warning( );
			const auto r = place( o, b, s, ww, wh + 3.0f );
			const auto y = s == side::top ? r.y : r.y + 3.0f;
			player_label::draw_warning_at( dl, r.x, y, warning_color );
			area = unite( area, rect{ r.x, y, ww, wh } );
		}
		return area;
	}

	// Icone da arma em cima e o nome embaixo dele, num bloco so. A fonte atual
	// do xdraw e a do texto (o chamador empurra a pixel7).
	inline rect draw_weapon_block( xdraw::draw_list& dl, const box& b, side s, offsets& o,
		ID3D11ShaderResourceView* icon, float iw, float ih, std::string_view text,
		xdraw::color icon_color, xdraw::color text_color, float alpha = 1.0f )
	{
		const auto has_icon = icon && iw > 0.0f && ih > 0.0f;
		const auto [tw, th] = text.empty( ) ? std::pair{ 0.0f, 0.0f } : xdraw::measure_text( text );
		const auto h = ( has_icon ? ih + 2.0f : 0.0f ) + ( text.empty( ) ? 0.0f : th + 2.0f );
		if ( h <= 0.0f )
		{
			return {};
		}

		const auto w = std::max( has_icon ? iw : 0.0f, tw );
		const auto r = place( o, b, s, w, h );
		const auto scale = [ alpha ]( xdraw::color c ) { c.a = static_cast< std::uint8_t >( c.a * std::clamp( alpha, 0.0f, 1.0f ) ); return c; };

		// conteudo encosta 2px longe da caixa em cima/embaixo
		auto y = r.y + ( s == side::top ? 0.0f : 2.0f );
		if ( has_icon )
		{
			const auto ix = std::floor( aligned_x( r, s, iw ) );
			const auto iy = std::floor( y );
			const auto outline = scale( xdraw::color{ 0, 0, 0, 255 } );
			dl.image( ix - 1.0f, iy, iw, ih, icon, outline );
			dl.image( ix + 1.0f, iy, iw, ih, icon, outline );
			dl.image( ix, iy - 1.0f, iw, ih, icon, outline );
			dl.image( ix, iy + 1.0f, iw, ih, icon, outline );
			dl.image( ix, iy, iw, ih, icon, scale( icon_color ) );
			y += ih + 2.0f;
		}

		if ( !text.empty( ) )
		{
			dl.text( std::floor( aligned_x( r, s, tw ) ), std::floor( y ), text, scale( text_color ), xdraw::text_style::outlined );
		}
		return r;
	}

} // namespace features::esp::layout
