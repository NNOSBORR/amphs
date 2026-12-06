#pragma once
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <span>
#include <string>
#include <external/xdraw/xdraw.hpp>

// Pilha animada das info flags do ESP de jogador. Compartilhada pelo ESP e pelo
// preview do menu, pra o preview mostrar exatamente o que aparece em jogo.
//
// Cada flag entra com fade + deslize da esquerda e um flash curto; ao sair, as de
// baixo sobem suavemente (altura de cada linha pesa pelo alpha). Flags de evento
// tem animacao propria: reload (spinner de pixel), spotted (ping de radar),
// hostage (respira / reticencias enquanto pega) e ping (numero corre + barras).
// Sugestao do Discord "More info flags" (Zephyr, 2026-10-04).
namespace features::esp::player_flags {

	enum class kind : std::uint8_t
	{
		plain,
		reload,
		ping,
		spotted,
		hostage,
	};

	// id = indice estavel da flag (enum do settings), nao a posicao na pilha.
	struct entry
	{
		int id{ -1 };
		bool active{};
		std::string text{};
		xdraw::color color{};
		kind type{ kind::plain };
		float value{};	// ping: ms. hostage: 0 = carregando, 1 = pegando.
	};

	inline constexpr int k_max{ 16 };

	// Estado por jogador. Vive na thread de render (Present), sem lock.
	struct state
	{
		std::array<float, k_max> presence{};	// 0..1 linear: 0-0.5 abre a linha, 0.5-1 acende o texto
		std::array<float, k_max> since{};		// segundos desde que acendeu
		std::array<std::string, k_max> last_text{};
		std::array<xdraw::color, k_max> last_color{};
		std::array<float, k_max> last_value{};
		float ping_shown{ -1.0f };
		double last_draw{};	// jogador sumiu (morto/fora da tela) -> recomeca do zero
		float last_height{};	// altura da pilha no frame anterior (lado de cima cresce pra cima)
	};

	namespace detail {

		inline float approach( float cur, float target, float rate, float dt )
		{
			return cur + ( target - cur ) * ( 1.0f - std::exp( -rate * dt ) );
		}

		inline float ease_out( float t )
		{
			t = std::clamp( t, 0.0f, 1.0f );
			const auto inv = 1.0f - t;
			return 1.0f - inv * inv * inv;
		}

		// Relogio continuo pras animacoes ciclicas. Sem static local: o build nao
		// tem static thread-safe (ver utilities/lazy.hpp).
		inline double now_seconds( )
		{
			using namespace std::chrono;
			return duration<double>( steady_clock::now( ).time_since_epoch( ) ).count( );
		}

		inline float phase( double now, double period )
		{
			return static_cast<float>( std::fmod( now, period ) / period );
		}

		inline xdraw::color scale_alpha( xdraw::color c, float a )
		{
			return c.alpha( static_cast<std::uint8_t>( std::clamp( c.a * a, 0.0f, 255.0f ) ) );
		}

		inline xdraw::color mix_white( xdraw::color c, float t )
		{
			t = std::clamp( t, 0.0f, 1.0f );
			const auto m = [ t ]( std::uint8_t v ) { return static_cast<std::uint8_t>( v + ( 255 - v ) * t ); };
			return xdraw::color{ m( c.r ), m( c.g ), m( c.b ), c.a };
		}

		inline xdraw::color outline( float a )
		{
			return xdraw::color{ 0, 0, 0, static_cast<std::uint8_t>( std::clamp( 200.0f * a, 0.0f, 255.0f ) ) };
		}

		inline constexpr float k_enter_time{ 0.32f };	// 0 -> 1
		inline constexpr float k_exit_time{ 0.26f };	// 1 -> 0
		inline constexpr float k_slide{ 6.0f };
		inline constexpr float k_flash_time{ 0.3f };
		inline constexpr float k_max_dt{ 0.1f };
		inline constexpr double k_stale_gap{ 0.3 };

		inline float remap( float v, float from, float to )
		{
			return std::clamp( ( v - from ) / ( to - from ), 0.0f, 1.0f );
		}

		// Seno de um relogio em double: reduz antes de virar float, senao com dias
		// de uptime o float perde precisao e o pulso fica em degraus.
		inline float wave( double now, double speed )
		{
			return static_cast<float>( std::sin( std::fmod( now * speed, 2.0 * std::numbers::pi ) ) );
		}

	} // namespace detail

	inline xdraw::color ping_color( int ping )
	{
		if ( ping <= 20 ) return xdraw::color( 98, 217, 109, 255 );
		if ( ping <= 50 ) return xdraw::color( 230, 206, 137, 255 );
		if ( ping <= 70 ) return xdraw::color( 230, 156, 110, 255 );
		return xdraw::color( 222, 59, 59, 255 );
	}

	inline int ping_bars( int ping )
	{
		if ( ping <= 50 ) return 3;
		if ( ping <= 100 ) return 2;
		return 1;
	}

	// Avanca o estado (sem desenhar). Separado pra dar pra testar sem xdraw.
	inline void step( state& s, std::span<const entry> entries, float dt )
	{
		dt = std::clamp( dt, 0.0f, detail::k_max_dt );

		for ( const auto& e : entries )
		{
			if ( e.id < 0 || e.id >= k_max )
				continue;

			const auto i = static_cast<std::size_t>( e.id );
			auto& p = s.presence[ i ];
			p = e.active ? std::min( 1.0f, p + dt / detail::k_enter_time ) : std::max( 0.0f, p - dt / detail::k_exit_time );

			if ( e.active )
			{
				// Ao sair a flag continua mostrando o ultimo texto aceso, nao o
				// texto "desligado" que o chamador montou.
				s.last_text[ i ] = e.text;
				s.last_color[ i ] = e.color;
				s.last_value[ i ] = e.value;
				s.since[ i ] += dt;
			}
			else if ( p < 0.5f )
			{
				// So zera depois que o texto apagou: flag que pisca por 1 frame
				// (spotted na borda da visao) nao refaz o flash toda hora.
				s.since[ i ] = 0.0f;
			}

			if ( e.type == kind::ping )
			{
				if ( s.ping_shown < 0.0f || !e.active )
					s.ping_shown = e.value;
				else
					s.ping_shown = detail::approach( s.ping_shown, e.value, 8.0f, dt );
			}
		}
	}

	// Altura que a flag ocupa na pilha (0..line_h): a 1a metade da presenca abre
	// a linha, entao o texto nunca aparece por cima da vizinha que ainda desliza.
	inline float row_height( const state& s, int id, float line_h )
	{
		if ( id < 0 || id >= k_max )
			return 0.0f;
		return line_h * detail::ease_out( detail::remap( s.presence[ static_cast<std::size_t>( id ) ], 0.0f, 0.5f ) );
	}

	// Opacidade do texto: so a 2a metade. Na saida o texto apaga no lugar antes
	// da linha fechar.
	inline float opacity( const state& s, int id )
	{
		if ( id < 0 || id >= k_max )
			return 0.0f;
		return detail::ease_out( detail::remap( s.presence[ static_cast<std::size_t>( id ) ], 0.5f, 1.0f ) );
	}

	namespace detail {

		// Spinner de 8 pixels (estilo loading classico). Cauda esmaece atras da cabeca.
		inline void draw_spinner( xdraw::draw_list& dl, float cx, float cy, xdraw::color col, float a, double now )
		{
			static constexpr std::array<std::array<float, 2>, 8> k_ring{ { { 3, 0 }, { 2, 2 }, { 0, 3 }, { -2, 2 }, { -3, 0 }, { -2, -2 }, { 0, -3 }, { 2, -2 } } };
			const auto head = static_cast<int>( std::fmod( now * 12.0, 8.0 ) );

			for ( const auto& p : k_ring )
				dl.rect_filled( std::floor( cx + p[ 0 ] ) - 1.0f, std::floor( cy + p[ 1 ] ) - 1.0f, 3.0f, 3.0f, outline( a * 0.45f ), {}, false );

			for ( int k = 0; k < 8; ++k )
			{
				const auto age = ( head - k + 8 ) % 8;	// 0 = cabeca
				const auto tail = std::max( 0.35f, 1.0f - age * 0.11f );
				const auto& p = k_ring[ static_cast<std::size_t>( k ) ];
				dl.rect_filled( std::floor( cx + p[ 0 ] ), std::floor( cy + p[ 1 ] ), 1.0f, 1.0f, scale_alpha( col, a * tail ), {}, false );
			}
		}

		// Ponto fixo + anel que expande e some, como blip de radar.
		inline void draw_radar_ping( xdraw::draw_list& dl, float cx, float cy, xdraw::color col, float a, double now )
		{
			const auto t = phase( now, 1.1 );
			const auto r = 1.5f + t * 4.0f;
			const auto ring_a = a * ( 1.0f - t ) * ( 1.0f - t );

			dl.circle( cx, cy, r, outline( ring_a * 0.7f ), 2.5f, 16 );
			dl.circle( cx, cy, r, scale_alpha( col, ring_a ), 1.0f, 16 );

			dl.rect_filled( std::floor( cx ) - 2.0f, std::floor( cy ) - 2.0f, 4.0f, 4.0f, outline( a ), {}, false );
			dl.rect_filled( std::floor( cx ) - 1.0f, std::floor( cy ) - 1.0f, 2.0f, 2.0f, scale_alpha( col, a ), {}, false );
		}

		// 3 barras de sinal alinhadas pela base do texto; apagadas ficam a 30%.
		inline void draw_signal( xdraw::draw_list& dl, float x, float base_y, int lit, xdraw::color col, float a )
		{
			for ( int b = 0; b < 3; ++b )
			{
				const auto h = 2.0f + b * 2.0f;
				const auto bx = x + b * 3.0f;
				const auto by = base_y - h;
				dl.rect_filled( bx - 1.0f, by - 1.0f, 4.0f, h + 2.0f, outline( a ), {}, false );
				dl.rect_filled( bx, by, 2.0f, h, scale_alpha( col, a * ( b < lit ? 1.0f : 0.3f ) ), {}, false );
			}
		}

	} // namespace detail

	// Desenha a pilha a partir de (x, y) com a fonte ATUAL do xdraw.
	// master_alpha: fade do preview do menu; o ESP passa 1.
	// `align`: 0 = coluna comeca em x (lado direito da caixa), 1 = cada linha
	// termina em x (lado esquerdo), 2 = cada linha centrada em x (cima/baixo).
	// Devolve a altura da pilha (o ESP no lado de cima usa a do frame anterior).
	inline float draw( xdraw::draw_list& dl, float x, float y, std::span<const entry> entries, state& s, float dt, float master_alpha = 1.0f, int align = 0 )
	{
		const auto now = detail::now_seconds( );

		// Jogador ficou sem desenhar (morto, fora da tela, snapshot velho): sem
		// isso as flags de evento voltavam acesas e as fixas pulavam o fade-in.
		if ( s.last_draw > 0.0 && now - s.last_draw > detail::k_stale_gap )
		{
			s.presence.fill( 0.0f );
			s.since.fill( 0.0f );
			s.ping_shown = -1.0f;
		}
		s.last_draw = now;

		step( s, entries, dt );

		const auto line_h = xdraw::measure_text( "0" ).second;
		auto cursor = 0.0f;

		for ( const auto& e : entries )
		{
			if ( e.id < 0 || e.id >= k_max )
				continue;

			const auto i = static_cast<std::size_t>( e.id );
			const auto shown = opacity( s, e.id );
			const auto row_y = std::floor( y + cursor );
			cursor += row_height( s, e.id, line_h );

			if ( shown <= 0.01f )
				continue;

			const auto a = shown * master_alpha;
			// do lado esquerdo a linha entra deslizando pro outro sentido
			const auto slide = ( 1.0f - shown ) * ( align == 1 ? detail::k_slide : align == 2 ? 0.0f : -detail::k_slide );

			// Flash comeca quando o texto aparece (metade da entrada), nao no acender.
			auto col = s.last_color[ i ];
			const auto flash_from = detail::k_enter_time * 0.5f;
			if ( s.since[ i ] > 0.0f )
				col = detail::mix_white( col, ( 1.0f - detail::remap( s.since[ i ], flash_from, flash_from + detail::k_flash_time ) ) * 0.6f );

			std::string text = s.last_text[ i ];
			auto text_a = a;

			switch ( e.type )
			{
			case kind::reload:
				text_a *= 0.75f + 0.25f * detail::wave( now, 6.0 );
				break;
			case kind::ping:
				text = std::to_string( static_cast<int>( std::lround( std::max( 0.0f, s.ping_shown ) ) ) ) + "ms";
				col = ping_color( static_cast<int>( std::lround( std::max( 0.0f, s.ping_shown ) ) ) );
				break;
			case kind::hostage:
				if ( s.last_value[ i ] > 0.5f )
					text += std::string( static_cast<std::size_t>( std::fmod( now * 3.0, 4.0 ) ), '.' );
				else
					text_a *= 0.8f + 0.2f * detail::wave( now, 3.0 );
				break;
			default:
				break;
			}

			const auto [tw, th] = xdraw::measure_text( text );
			// enfeite depois do texto (spinner / radar / barras de sinal)
			const auto extra = e.type == kind::reload || e.type == kind::spotted ? 10.0f : e.type == kind::ping ? 11.0f : 0.0f;
			const auto row_w = tw + extra;
			const auto rx = std::floor( ( align == 1 ? x - row_w : align == 2 ? x - row_w * 0.5f : x ) + slide );

			dl.text( rx, row_y, text, detail::scale_alpha( col, text_a ), xdraw::text_style::outlined );

			const auto mid_y = row_y + th * 0.5f;

			switch ( e.type )
			{
			case kind::reload:
				detail::draw_spinner( dl, rx + tw + 6.0f, mid_y, col, a, now );
				break;
			case kind::spotted:
				detail::draw_radar_ping( dl, rx + tw + 6.0f, mid_y, col, a, now );
				break;
			case kind::ping:
				detail::draw_signal( dl, rx + tw + 3.0f, std::floor( row_y + th - 3.0f ), ping_bars( static_cast<int>( std::lround( std::max( 0.0f, s.ping_shown ) ) ) ), col, a );
				break;
			default:
				break;
			}
		}

		s.last_height = cursor;
		return cursor;
	}

} // namespace features::esp::player_flags
