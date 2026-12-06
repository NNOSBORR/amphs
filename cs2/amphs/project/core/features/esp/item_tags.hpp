#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <external/xdraw/xdraw.hpp>
#include "player_flags.hpp"

// Tags de item do ESP de jogador (bomb / kit / zeus / granadas), uma linha
// centralizada embaixo da caixa, logo abaixo da arma. Compartilhado pelo ESP
// (player.overlay.cpp) e pelo preview do menu (menu.player.cpp), igual ao
// player_flags.hpp. Sugestao do Discord "More weapon tags in esp" (2026-10-07).
//
// Cada tag e icone da HUD do jogo (systems::g_icons) e/ou texto minusculo na
// fonte pixel das flags; entra e sai com fade + a linha fecha a largura. A bomba
// respira (destaque). Sem icone (preview fora do jogo) cai pro texto.
namespace features::esp::item_tags {

	// Ordem = ordem na linha. Indice estavel so dentro do estado de animacao.
	enum id : int { bomb, kit, taser, he, flash, smoke, fire, decoy, k_count };

	enum class display : std::uint8_t { icon, text, icon_and_text };

	struct icon
	{
		ID3D11ShaderResourceView* texture{};
		float w{};
		float h{};
	};

	struct entry
	{
		int id{ -1 };
		bool active{};
		std::string_view label{};
		xdraw::color color{};
		icon ico{};
		int count{ 1 };		// flash x2
		bool pulse{};		// bomba
	};

	struct state
	{
		std::array<float, k_count> presence{};
		std::array<int, k_count> last_count{};
		double last_draw{};
	};

	inline constexpr float k_icon_h{ 10.0f };
	inline constexpr float k_gap{ 5.0f };
	inline constexpr float k_enter{ 0.22f };
	inline constexpr float k_exit{ 0.2f };

	// Nome do svg em icons/equipment (o mesmo do weapon esp / buy log).
	inline const char* icon_name( int tag )
	{
		switch ( tag )
		{
		case bomb: return "c4";
		case kit: return "defuser";
		case taser: return "taser";
		case he: return "hegrenade";
		case flash: return "flashbang";
		case smoke: return "smokegrenade";
		case fire: return "molotov";
		case decoy: return "decoy";
		default: return "";
		}
	}

	inline const char* label( int tag )
	{
		switch ( tag )
		{
		case bomb: return "bomb";
		case kit: return "kit";
		case taser: return "zeus";
		case he: return "he";
		case flash: return "flash";
		case smoke: return "smoke";
		case fire: return "fire";
		case decoy: return "decoy";
		default: return "";
		}
	}

	// altura cheia de uma linha (o ESP no lado de cima precisa dela antes de desenhar)
	[[nodiscard]] inline float full_height( )
	{
		return std::max( k_icon_h, xdraw::measure_text( "0" ).second ) + 2.0f;
	}

	// Desenha a linha a partir de y com a fonte ATUAL do xdraw. `align`: 0 =
	// centrada em x, 1 = comeca em x, 2 = termina em x (lados da caixa).
	// Devolve a altura ocupada (ja pesada pelo fade, pra quem vem embaixo nao pular).
	inline float draw( xdraw::draw_list& dl, float cx, float y, std::span<const entry> entries, state& s, float dt, display mode, float master_alpha = 1.0f, int align = 0 )
	{
		namespace pd = player_flags::detail;
		const auto now = pd::now_seconds( );
		if ( s.last_draw > 0.0 && now - s.last_draw > pd::k_stale_gap )
			s.presence.fill( 0.0f );
		s.last_draw = now;
		dt = std::clamp( dt, 0.0f, pd::k_max_dt );

		struct laid
		{
			const entry* e{};
			float icon_w{};
			float text_w{};
			float w{};
			float t{};		// presenca suavizada
			std::string text{};
		};
		std::array<laid, k_count> rows{};
		std::size_t n{};

		const auto text_h = xdraw::measure_text( "0" ).second;
		const auto row_h = std::max( k_icon_h, text_h );
		auto total = 0.0f;
		auto row_t = 0.0f;

		for ( const auto& e : entries )
		{
			if ( e.id < 0 || e.id >= k_count || n >= rows.size( ) )
				continue;
			auto& p = s.presence[ static_cast<std::size_t>( e.id ) ];
			p = e.active ? std::min( 1.0f, p + dt / k_enter ) : std::max( 0.0f, p - dt / k_exit );
			if ( e.active )
				s.last_count[ static_cast<std::size_t>( e.id ) ] = e.count;
			if ( p <= 0.0f )
				continue;

			laid r{};
			r.e = &e;
			r.t = pd::ease_out( p );
			const bool has_icon = mode != display::text && e.ico.texture && e.ico.h > 0.0f;
			if ( has_icon )
				r.icon_w = std::floor( e.ico.w * ( k_icon_h / e.ico.h ) );
			// Granada com icone fica so no icone (linha curta); texto so no modo
			// "text" ou sem icone.
			if ( !has_icon || mode == display::text || ( mode == display::icon_and_text && e.id < he ) )
				r.text = std::string( e.label );
			const auto cnt = s.last_count[ static_cast<std::size_t>( e.id ) ];
			if ( cnt > 1 )
				r.text += std::string( r.text.empty( ) ? "x" : " x" ) + std::to_string( cnt );
			if ( !r.text.empty( ) )
				r.text_w = xdraw::measure_text( r.text ).first;
			r.w = r.icon_w + r.text_w + ( r.icon_w > 0.0f && r.text_w > 0.0f ? 2.0f : 0.0f );
			total += ( r.w + k_gap ) * r.t;
			row_t = std::max( row_t, r.t );
			rows[ n++ ] = std::move( r );
		}

		if ( n == 0 )
			return 0.0f;
		total -= k_gap * rows[ n - 1 ].t;

		auto x = std::floor( align == 1 ? cx : align == 2 ? cx - total : cx - total * 0.5f );
		const auto icon_y = std::floor( y + ( row_h - k_icon_h ) * 0.5f );
		const auto text_y = std::floor( y + ( row_h - text_h ) * 0.5f );

		for ( std::size_t i = 0; i < n; ++i )
		{
			const auto& r = rows[ i ];
			auto a = r.t * master_alpha;
			if ( r.e->pulse )
				a *= 0.78f + 0.22f * pd::wave( now, 4.0 );
			const auto col = pd::scale_alpha( r.e->color, a );
			auto rx = std::floor( x );

			if ( r.icon_w > 0.0f )
			{
				const auto outline = pd::outline( a );
				auto* tex = r.e->ico.texture;
				dl.image( rx - 1.0f, icon_y, r.icon_w, k_icon_h, tex, outline );
				dl.image( rx + 1.0f, icon_y, r.icon_w, k_icon_h, tex, outline );
				dl.image( rx, icon_y - 1.0f, r.icon_w, k_icon_h, tex, outline );
				dl.image( rx, icon_y + 1.0f, r.icon_w, k_icon_h, tex, outline );
				dl.image( rx, icon_y, r.icon_w, k_icon_h, tex, col );
				rx += r.icon_w + 2.0f;
			}
			if ( r.text_w > 0.0f )
				dl.text( rx, text_y, r.text, col, xdraw::text_style::outlined );

			x += ( r.w + k_gap ) * r.t;
		}

		return std::floor( ( row_h + 2.0f ) * row_t );
	}

} // namespace features::esp::item_tags
