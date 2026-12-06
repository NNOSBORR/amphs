#pragma once

// Onde cada elemento do ESP de jogador mora em volta da caixa. Usado pelo ESP
// de verdade (player.overlay.cpp) E pelo preview do menu (menu.player.cpp):
// arrastar um elemento pra outro lado no preview so muda o `side` da config,
// e os dois desenham com as mesmas contas — o que o usuario ve no menu e o que
// aparece no jogo.
//
// Regra de empilhamento por lado:
//   top/bottom -> linhas centradas que crescem pra fora da caixa (y);
//   left/right -> barras verticais crescem pra fora (x) e os textos formam uma
//                 coluna depois delas, descendo a partir do topo da caixa.
// Ordem de desenho: barras primeiro, depois textos (o ESP ja chamava assim).

#include <core/settings.hpp>

namespace features::esp::layout {

	using side = settings::esp::player::overlay::side_type;

	struct offsets
	{
		float left{};
		float top{};
		float bottom{};
		float right{};
		// coluna de texto dos lados (descendo a partir do topo da caixa)
		float left_y{};
		float right_y{};
	};

	struct box
	{
		float x0{}, y0{}, x1{}, y1{};

		[[nodiscard]] float w( ) const { return x1 - x0; }
		[[nodiscard]] float h( ) const { return y1 - y0; }
		[[nodiscard]] float cx( ) const { return ( x0 + x1 ) * 0.5f; }
		[[nodiscard]] float cy( ) const { return ( y0 + y1 ) * 0.5f; }
	};

	struct rect
	{
		float x{}, y{}, w{}, h{};
	};

	// alinhamento horizontal do conteudo dentro do bloco reservado
	enum class align : std::uint8_t { left, center, right };

	[[nodiscard]] inline align align_for( side s )
	{
		switch ( s )
		{
		case side::left: return align::right;
		case side::right: return align::left;
		default: return align::center;
		}
	}

	[[nodiscard]] inline bool vertical( side s ) { return s == side::left || s == side::right; }

	inline constexpr float k_side_gap{ 3.0f };

	// Reserva um bloco w x h no lado e devolve onde desenhar (canto superior
	// esquerdo). top/bottom: centrado na caixa. left: encostado na borda
	// esquerda das barras daquele lado. right: idem do outro lado.
	inline rect place( offsets& o, const box& b, side s, float w, float h )
	{
		rect r{ 0.0f, 0.0f, w, h };
		switch ( s )
		{
		case side::top:
			r.x = std::floor( b.cx( ) - w * 0.5f );
			r.y = std::floor( b.y0 - o.top - h );
			o.top += h;
			break;
		case side::bottom:
			r.x = std::floor( b.cx( ) - w * 0.5f );
			r.y = std::floor( b.y1 + o.bottom );
			o.bottom += h;
			break;
		case side::left:
			r.x = std::floor( b.x0 - o.left - k_side_gap - w );
			r.y = std::floor( b.y0 + o.left_y );
			o.left_y += h;
			break;
		case side::right:
			r.x = std::floor( b.x1 + o.right + k_side_gap );
			r.y = std::floor( b.y0 + o.right_y );
			o.right_y += h;
			break;
		}
		return r;
	}

	// Ancora pra quem desenha sozinho e so devolve a altura no fim (flags,
	// item tags): x conforme o alinhamento do lado, y do topo da linha.
	// `expected_h` so importa no top (cresce pra cima: precisa da altura antes);
	// depois chame `advance` com a altura real.
	struct anchor
	{
		float x{};
		float y{};
		align a{ align::center };
	};

	[[nodiscard]] inline anchor anchor_for( const offsets& o, const box& b, side s, float expected_h )
	{
		switch ( s )
		{
		case side::top: return { b.cx( ), std::floor( b.y0 - o.top - expected_h ), align::center };
		case side::bottom: return { b.cx( ), std::floor( b.y1 + o.bottom ), align::center };
		case side::left: return { std::floor( b.x0 - o.left - k_side_gap ), std::floor( b.y0 + o.left_y ), align::right };
		case side::right: return { std::floor( b.x1 + o.right + k_side_gap ), std::floor( b.y0 + o.right_y ), align::left };
		}
		return {};
	}

	inline void advance( offsets& o, side s, float h )
	{
		switch ( s )
		{
		case side::top: o.top += h; break;
		case side::bottom: o.bottom += h; break;
		case side::left: o.left_y += h; break;
		case side::right: o.right_y += h; break;
		}
	}

	// Barra (vida/municao/readiness): vertical nos lados, horizontal em cima/
	// embaixo, sempre colada na caixa e empurrando o proximo pra fora.
	// `extent_scale` encolhe o espaco reservado (fade da readiness).
	inline rect bar( offsets& o, const box& b, side s, float size, float padding, float outline, float extent_scale = 1.0f )
	{
		const auto extent = ( size + padding + outline * 2.0f ) * extent_scale;
		rect r{};
		switch ( s )
		{
		case side::left:
			r = { std::floor( b.x0 - size - padding - o.left - outline ), std::floor( b.y0 ), size, std::floor( b.h( ) ) };
			o.left += extent;
			break;
		case side::right:
			r = { std::floor( b.x1 + padding + o.right + outline ), std::floor( b.y0 ), size, std::floor( b.h( ) ) };
			o.right += extent;
			break;
		case side::top:
			r = { std::floor( b.x0 ), std::floor( b.y0 - size - padding - o.top - outline ), std::floor( b.w( ) ), size };
			o.top += extent;
			break;
		case side::bottom:
			r = { std::floor( b.x0 ), std::floor( b.y1 + padding + o.bottom + outline ), std::floor( b.w( ) ), size };
			o.bottom += extent;
			break;
		}
		return r;
	}

	// posicao das barras (enum de cada uma) -> lado
	template<typename E>
	[[nodiscard]] inline side to_side( E position )
	{
		return static_cast< side >( std::min<int>( static_cast< int >( position ), 3 ) );
	}

	// Lado mais proximo de um ponto (drop do arraste no preview): compara a
	// distancia normalizada pela meia caixa, assim caixa alta e fina tambem
	// divide bem entre cima/baixo e os lados.
	[[nodiscard]] inline side nearest_side( const box& b, float px, float py )
	{
		const auto hw = std::max( b.w( ) * 0.5f, 1.0f );
		const auto hh = std::max( b.h( ) * 0.5f, 1.0f );
		const auto dx = ( px - b.cx( ) ) / hw;
		const auto dy = ( py - b.cy( ) ) / hh;
		if ( std::fabs( dx ) > std::fabs( dy ) )
		{
			return dx < 0.0f ? side::left : side::right;
		}
		return dy < 0.0f ? side::top : side::bottom;
	}

} // namespace features::esp::layout
