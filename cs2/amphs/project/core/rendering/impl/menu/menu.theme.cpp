#include <pch/pch.hpp>
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <string_view>
#include "menu_theme.hpp"

namespace rendering::theme {

	namespace {

		state g_state{};
		bool g_dirty{};
		std::chrono::steady_clock::time_point g_dirty_at{};

		struct palette
		{
			xdraw::color accent;
			xdraw::color control;
			xdraw::color glass;
			xdraw::color text;
			xdraw::color text_dim;
		};

		// 0 = Island padrao (lavanda). 1..4 = a mesma estrutura com outra cor de
		// marca: accent claro (realces, logo), control mais fundo (texto branco
		// por cima continua legivel) e o vidro puxado de leve pro tom. 5 = claro:
		// vidro quase branco, texto quase preto, control lilas medio — o rotulo
		// escuro do slider precisa ler tanto no trilho quanto no preenchimento.
		constexpr palette k_table[ k_light + 1 ]{
			{ { 167, 162, 250, 255 }, { 110, 102, 232, 255 }, { 16, 16, 22, 209 }, { 255, 255, 255, 250 }, { 198, 198, 210, 235 } },
			{ { 125, 200, 255, 255 }, { 46, 116, 214, 255 }, { 13, 17, 24, 209 }, { 255, 255, 255, 250 }, { 192, 202, 214, 235 } },
			{ { 255, 158, 190, 255 }, { 208, 66, 116, 255 }, { 22, 15, 19, 209 }, { 255, 255, 255, 250 }, { 214, 198, 205, 235 } },
			{ { 128, 232, 190, 255 }, { 26, 140, 98, 255 }, { 13, 20, 17, 209 }, { 255, 255, 255, 250 }, { 196, 212, 205, 235 } },
			{ { 255, 196, 120, 255 }, { 196, 112, 26, 255 }, { 22, 18, 13, 209 }, { 255, 255, 255, 250 }, { 214, 206, 196, 235 } },
			{ { 91, 80, 224, 255 }, { 124, 116, 240, 255 }, { 244, 245, 249, 226 }, { 22, 24, 32, 245 }, { 86, 92, 106, 235 } },
		};

		[[nodiscard]] float luminance( const xdraw::color& c )
		{
			return c.r * 0.299f + c.g * 0.587f + c.b * 0.114f;
		}

		[[nodiscard]] std::uint8_t channel( int v )
		{
			return static_cast< std::uint8_t >( std::clamp( v, 0, 255 ) );
		}

		[[nodiscard]] std::wstring file_path( )
		{
			wchar_t buf[ MAX_PATH ]{};

			// testes / prints: outro arquivo
			if ( const auto n = GetEnvironmentVariableW( L"AMPHS_THEME_FILE", buf, MAX_PATH ); n > 0 && n < MAX_PATH )
			{
				return buf;
			}

#if defined( AMPHS_PREVIEW )
			// O preview nao le nem grava o tema do usuario: os prints das paginas
			// precisam sair iguais em qualquer maquina/sessao.
			return {};
#else
			const auto n = GetEnvironmentVariableW( L"APPDATA", buf, MAX_PATH );
			if ( !n || n >= MAX_PATH )
			{
				return {};
			}

			std::wstring dir{ buf };
			dir += L"\\amphs.club";
			CreateDirectoryW( dir.c_str( ), nullptr );
			return dir + L"\\menu_theme.txt";
#endif
		}

		[[nodiscard]] bool read_file( const std::wstring& path, std::string& out )
		{
			const auto file = CreateFileW( path.c_str( ), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr );
			if ( file == INVALID_HANDLE_VALUE )
			{
				return false;
			}

			char buf[ 2048 ]{};
			DWORD got{};
			const auto ok = ReadFile( file, buf, sizeof( buf ), &got, nullptr );
			CloseHandle( file );

			if ( !ok )
			{
				return false;
			}

			out.assign( buf, got );
			return true;
		}

		// "a,b,c,d" -> inteiros; devolve quantos leu. Sem excecao (DLL manual-mapped).
		[[nodiscard]] int parse_ints( std::string_view text, int* out, int max )
		{
			auto count = 0;
			const auto* p = text.data( );
			const auto* const end = p + text.size( );

			while ( count < max && p < end )
			{
				while ( p < end && ( *p == ' ' || *p == ',' ) )
				{
					++p;
				}

				int value{};
				const auto result = std::from_chars( p, end, value );
				if ( result.ec != std::errc{} )
				{
					break;
				}

				out[ count++ ] = value;
				p = result.ptr;
			}

			return count;
		}

		void append_color( std::string& text, const char* key, const xdraw::color& c )
		{
			char line[ 64 ]{};
			std::snprintf( line, sizeof( line ), "%s=%d,%d,%d,%d\n", key, c.r, c.g, c.b, c.a );
			text += line;
		}

		void save( )
		{
			const auto path = file_path( );
			if ( path.empty( ) )
			{
				return;
			}

			std::string text;
			char line[ 64 ]{};
			std::snprintf( line, sizeof( line ), "preset=%d\ndark_palette=%d\nrounding=%d\n", g_state.preset, g_state.dark_palette, static_cast< int >( std::lround( g_state.rounding ) ) );
			text += line;
			// aba Style: blur em niveis, o resto em porcento
			const auto pct = []( float v ) { return static_cast< int >( std::lround( v * 100.0f ) ); };
			std::snprintf( line, sizeof( line ), "blur=%d\nborder=%d\nshadow=%d\n", g_state.blur, pct( g_state.border ), pct( g_state.shadow ) );
			text += line;
			std::snprintf( line, sizeof( line ), "backdrop=%d\nanim=%d\n", pct( g_state.backdrop ), pct( g_state.anim ) );
			text += line;
			append_color( text, "accent", tokens::col_accent );
			append_color( text, "control", g_state.control );
			append_color( text, "text", tokens::col_text );
			append_color( text, "text_dim", tokens::col_text_dim );
			append_color( text, "background", tokens::col_dark );

			const auto file = CreateFileW( path.c_str( ), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr );
			if ( file == INVALID_HANDLE_VALUE )
			{
				return;
			}

			DWORD put{};
			WriteFile( file, text.data( ), static_cast< DWORD >( text.size( ) ), &put, nullptr );
			CloseHandle( file );
		}

	} // namespace

	state& get( )
	{
		return g_state;
	}

	bool is_light( )
	{
		return luminance( tokens::col_dark ) > 140.0f;
	}

	xdraw::color palette_swatch( int preset )
	{
		return k_table[ std::clamp( preset, 0, k_light ) ].accent;
	}

	void derive_from_text( )
	{
		// apagado = o texto puxado 28% na direcao do fundo (clareia no tema
		// claro, escurece no escuro)
		const auto& t = tokens::col_text;
		const auto& b = tokens::col_dark;
		const auto mix = []( std::uint8_t a, std::uint8_t c ) { return channel( static_cast< int >( a * 0.72f + c * 0.28f ) ); };
		tokens::col_text_dim = xdraw::color{ mix( t.r, b.r ), mix( t.g, b.g ), mix( t.b, b.b ), 235 };
	}

	void derive_from_background( )
	{
		const auto& bg = tokens::col_dark;
		const auto light = is_light( );
		const auto shift = [ &bg ]( int delta, std::uint8_t a )
		{
			return xdraw::color{ channel( bg.r + delta ), channel( bg.g + delta ), channel( bg.b + delta ), a };
		};

		tokens::col_sidebar = light ? xdraw::color{ 0, 0, 0, 12 } : xdraw::color{ 6, 6, 10, 64 };
		// Camada sutil por cima do vidro (tiles do inventario, filhos planos):
		// clareia no escuro, escurece um tom no claro. No claro ela e uma cor
		// CLARA translucida de proposito: quem usar col_card com alfa cheio (a
		// velha armadilha) ganha cinza-claro, nunca uma caixa preta com texto
		// escuro.
		tokens::col_card = light ? xdraw::color{ 222, 225, 234, 170 } : xdraw::color{ 255, 255, 255, 12 };
		// popups flutuam sobre o jogo: quase opacos, um tom acima do vidro
		tokens::col_elevated = shift( light ? 6 : 16, 240 );
	}

	void apply_palette( int preset )
	{
		preset = std::clamp( preset, 0, k_light );
		const auto& p = k_table[ preset ];

		g_state.preset = preset;
		if ( preset < k_palettes )
		{
			g_state.dark_palette = preset;
		}

		// a opacidade e escolha do usuario: sobrevive a troca de paleta
		const auto alpha = tokens::col_dark.a;

		tokens::col_accent = p.accent;
		tokens::col_dark = p.glass;
		tokens::col_dark.a = alpha;
		tokens::col_text = p.text;
		tokens::col_text_dim = p.text_dim;
		g_state.control = p.control;

		derive_from_background( );
	}

	void apply_style( xui::style& style )
	{
		const auto light = is_light( );
		// tinta dos controles: a cor do texto em alfa baixo (branco no escuro,
		// quase preto no claro). Os defaults do xui.hpp sao BRANCO fixo — num
		// fundo claro o trilho do switch, o segmentado e os chips sumiam.
		const auto ink = tokens::col_text;

		style.card_rounding = g_state.rounding;
		style.card_glass_bg = tokens::col_dark;
		// filete do vidro: o alfa de sempre x "Border"; sombra x "Shadow"
		style.card_glass_border = ink.alpha( channel( static_cast< int >( std::lround( ( light ? 30.0f : 36.0f ) * g_state.border ) ) ) );
		style.card_shadow = g_state.shadow;
		// desfoque e global (HUD incluso): fica no xdraw
		xdraw::set_blur_strength( g_state.blur );

		style.control_on = g_state.control.alpha( 255 );
		style.slider_fill = style.control_on;

		style.bar_bg = ink.alpha( 20 );
		// segmento ativo: vidro claro no escuro; no claro, pilula branca sobre o
		// trilho cinza (segmented do iOS)
		style.seg_active = light ? xdraw::color{ 255, 255, 255, 240 } : ink.alpha( 46 );
		style.chip_bg = ink.alpha( light ? 22 : 26 );
		style.badge_bg = ink.alpha( light ? 26 : 31 );
		style.toggle_off = ink.alpha( light ? 54 : 36 );
		style.toggle_knob_off = light ? xdraw::color{ 255, 255, 255, 255 } : xdraw::color{ 201, 201, 212, 255 };
		style.row_separator = ink.alpha( light ? 24 : 20 );
		style.bar_locked = light ? xdraw::color{ 214, 64, 96, 84 } : xdraw::color{ 233, 120, 140, 56 };

		// rotulo apagado: o text_dim opaco, um fio mais fundo no escuro (#B9B9C6
		// na paleta padrao)
		const auto& dim = tokens::col_text_dim;
		const auto k = light ? 1.0f : 0.935f;
		style.label_dim = xdraw::color{ channel( static_cast< int >( dim.r * k ) ), channel( static_cast< int >( dim.g * k ) ), channel( static_cast< int >( dim.b * k ) ), 255 };

		// grava ~0.6 s depois da ultima mudanca (arrastar o slider nao escreve
		// o arquivo a cada frame)
		if ( g_dirty && std::chrono::steady_clock::now( ) - g_dirty_at >= std::chrono::milliseconds{ 600 } )
		{
			g_dirty = false;
			save( );
		}
	}

	float opacity( )
	{
		return static_cast< float >( tokens::col_dark.a ) / 255.0f;
	}

	void set_opacity( float value )
	{
		tokens::col_dark.a = channel( static_cast< int >( std::lround( std::clamp( value, k_opacity_min, 1.0f ) * 255.0f ) ) );
		mark_dirty( );
	}

	void set_rounding( float value )
	{
		g_state.rounding = std::round( std::clamp( value, k_rounding_min, k_rounding_max ) );
		mark_dirty( );
	}

	void set_blur( int levels )
	{
		g_state.blur = std::clamp( levels, 0, k_blur_max );
		mark_dirty( );
	}

	void set_border( float value )
	{
		g_state.border = std::clamp( std::round( value * 20.0f ) / 20.0f, 0.0f, k_border_max );
		mark_dirty( );
	}

	void set_shadow( float value )
	{
		g_state.shadow = std::clamp( std::round( value * 20.0f ) / 20.0f, 0.0f, k_shadow_max );
		mark_dirty( );
	}

	void set_backdrop( float value )
	{
		g_state.backdrop = std::clamp( std::round( value * 20.0f ) / 20.0f, 0.0f, k_backdrop_max );
		mark_dirty( );
	}

	void set_anim( float value )
	{
		g_state.anim = std::clamp( std::round( value * 20.0f ) / 20.0f, k_anim_min, k_anim_max );
		mark_dirty( );
	}

	void reset( )
	{
		g_state.rounding = k_rounding_default;
		g_state.blur = k_blur_max;
		g_state.border = 1.0f;
		g_state.shadow = 1.0f;
		g_state.backdrop = 0.0f;
		g_state.anim = 1.0f;
		tokens::col_dark.a = k_table[ 0 ].glass.a;
		apply_palette( 0 );
		mark_dirty( );
	}

	void mark_dirty( )
	{
		g_dirty = true;
		g_dirty_at = std::chrono::steady_clock::now( );
	}

	int load( )
	{
		const auto path = file_path( );
		std::string text;
		if ( path.empty( ) || !read_file( path, text ) )
		{
			return g_state.preset;
		}

		struct slot
		{
			bool has{};
			xdraw::color value{};
		};
		slot accent{}, control{}, txt{}, dim{}, background{};
		auto preset = 0, dark_palette = -1, rounding = -1;
		// aba Style (-1 = chave ausente, arquivo de antes de 11-11: fica o padrao)
		auto blur = -1, border = -1, shadow = -1, backdrop = -1, anim = -1;

		for ( std::size_t pos = 0; pos < text.size( ); )
		{
			auto eol = text.find( '\n', pos );
			if ( eol == std::string::npos )
			{
				eol = text.size( );
			}

			std::string_view line{ text.data( ) + pos, eol - pos };
			pos = eol + 1;

			if ( !line.empty( ) && line.back( ) == '\r' )
			{
				line.remove_suffix( 1 );
			}

			const auto eq = line.find( '=' );
			if ( eq == std::string_view::npos )
			{
				continue;
			}

			const auto key = line.substr( 0, eq );
			int v[ 4 ]{};
			const auto n = parse_ints( line.substr( eq + 1 ), v, 4 );
			const auto color = [ & ]( slot& s )
			{
				if ( n == 4 )
				{
					s.has = true;
					s.value = xdraw::color{ channel( v[ 0 ] ), channel( v[ 1 ] ), channel( v[ 2 ] ), channel( v[ 3 ] ) };
				}
			};

			if ( key == "preset" && n >= 1 ) preset = std::clamp( v[ 0 ], 0, k_light );
			else if ( key == "dark_palette" && n >= 1 ) dark_palette = std::clamp( v[ 0 ], 0, k_palettes - 1 );
			else if ( key == "rounding" && n >= 1 ) rounding = v[ 0 ];
			else if ( key == "blur" && n >= 1 ) blur = v[ 0 ];
			else if ( key == "border" && n >= 1 ) border = v[ 0 ];
			else if ( key == "shadow" && n >= 1 ) shadow = v[ 0 ];
			else if ( key == "backdrop" && n >= 1 ) backdrop = v[ 0 ];
			else if ( key == "anim" && n >= 1 ) anim = v[ 0 ];
			else if ( key == "accent" ) color( accent );
			else if ( key == "control" ) color( control );
			else if ( key == "text" ) color( txt );
			else if ( key == "text_dim" ) color( dim );
			else if ( key == "background" ) color( background );
		}

		apply_palette( preset );

		if ( dark_palette >= 0 )
		{
			g_state.dark_palette = dark_palette;
		}
		if ( rounding >= 0 )
		{
			g_state.rounding = std::clamp( static_cast< float >( rounding ), k_rounding_min, k_rounding_max );
		}
		if ( blur >= 0 ) g_state.blur = std::clamp( blur, 0, k_blur_max );
		if ( border >= 0 ) g_state.border = std::clamp( static_cast< float >( border ) / 100.0f, 0.0f, k_border_max );
		if ( shadow >= 0 ) g_state.shadow = std::clamp( static_cast< float >( shadow ) / 100.0f, 0.0f, k_shadow_max );
		if ( backdrop >= 0 ) g_state.backdrop = std::clamp( static_cast< float >( backdrop ) / 100.0f, 0.0f, k_backdrop_max );
		if ( anim >= 0 ) g_state.anim = std::clamp( static_cast< float >( anim ) / 100.0f, k_anim_min, k_anim_max );
		xdraw::set_blur_strength( g_state.blur );
		if ( accent.has )
		{
			tokens::col_accent = accent.value;
		}
		if ( control.has )
		{
			g_state.control = control.value;
		}

		// Texto e fundo salvos so valem juntos e com contraste: arquivo editado
		// a mao (ou picker largado em cima da mesma cor) nao pode deixar o menu
		// ilegivel — sem ler nada, nem o "Reset" se acha.
		const auto want_text = txt.has ? txt.value : tokens::col_text;
		auto want_bg = background.has ? background.value : tokens::col_dark;
		want_bg.a = channel( std::max< int >( want_bg.a, static_cast< int >( k_opacity_min * 255.0f ) ) );

		if ( std::abs( luminance( want_text ) - luminance( want_bg ) ) >= 60.0f )
		{
			if ( background.has )
			{
				tokens::col_dark = want_bg;
				derive_from_background( );
			}
			if ( txt.has )
			{
				tokens::col_text = want_text;
				if ( dim.has )
				{
					tokens::col_text_dim = dim.value;
				}
				else
				{
					derive_from_text( );
				}
			}
		}

		g_dirty = false;
		return g_state.preset;
	}

} // namespace rendering::theme
