#pragma once

// Atlas dos digitos da tela da C4 com codigo proprio (2026-10-16).
//
// Como o jogo desenha a tela (RE 2026-10-16, assets do pak01):
// - mesh `c4_screen` = 1 quad com weapons/models/c4/materials/weapon_c4_digits.vmat
//   (csgo_weapon.vfx), g_tColor = c4_digits_psd_<hash>.vtex: BC7 1024x1024, 9 mips
//   (menor primeiro, LZ4 por mip quando ganha), fallback 32x32 no header.
// - g_vTexCoordOffset dinamico:
//     U = exists(7af244a1) ? .292*floor(8*time()%3) : 0   (pisca entre 3 paineis)
//     V = c4_digits * .0625                              (linha = digitos digitados)
//   (no modo 22cbb69d o U varre a linha 0: o '+' que anda na tela).
// - Linha = 64 px; 3 paineis de 299 px; 7 celulas de 43 px por painel, base x =
//   30 + painel*299 + coluna*43. Linhas 2..8 = 1..7 digitos digitados de "7355608"
//   (painel 0 com '-', paineis 1/2 com o ultimo digito trocado = o piscar da
//   digitacao). Linha 8 painel 1 = "+++++++", painel 2 = vazio.
//
// Aqui: le o vtex_c ORIGINAL, tira os glifos do proprio atlas (todos os 10
// digitos existem nele), sintetiza letras 7 segmentos a partir dos digitos e
// regrava as linhas 2..8 com o codigo pedido. Header-only, sem engine e sem
// excecao: roda num worker da DLL e no harness offline.

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <core/features/changer/paintkit_recolor.hpp>

namespace features::changer::bomb_code {

	inline constexpr int k_code_length{ 7 };

	// ── caracteres aceitos ──────────────────────────────────────────────────
	// bits a..g = 0..6 (a topo, b sup. dir., c inf. dir., d base, e inf. esq.,
	// f sup. esq., g meio). '+' e ' ' sao glifos proprios do atlas.
	[[nodiscard]] constexpr int segments( char c ) noexcept
	{
		constexpr auto m = []( const char* s ) {
			int out{};
			for ( ; *s; ++s ) out |= 1 << ( *s - 'a' );
			return out;
		};
		switch ( c >= 'a' && c <= 'z' ? static_cast< char >( c - 32 ) : c )
		{
		case '0': return m( "abcdef" );
		case '1': return m( "bc" );
		case '2': return m( "abdeg" );
		case '3': return m( "abcdg" );
		case '4': return m( "bcfg" );
		case '5': return m( "acdfg" );
		case '6': return m( "acdefg" );
		case '7': return m( "abc" );
		case '8': return m( "abcdefg" );
		case '9': return m( "abcdfg" );
		case '-': return m( "g" );
		case '_': return m( "d" );
		case '=': return m( "dg" );
		case 'A': return m( "abcefg" );
		case 'B': return m( "cdefg" );
		case 'C': return m( "adef" );
		case 'D': return m( "bcdeg" );
		case 'E': return m( "adefg" );
		case 'F': return m( "aefg" );
		case 'G': return m( "acdef" );
		case 'H': return m( "bcefg" );
		case 'I': return m( "ef" );
		case 'J': return m( "bcde" );
		case 'L': return m( "def" );
		case 'N': return m( "ceg" );
		case 'O': return m( "cdeg" );
		case 'P': return m( "abefg" );
		case 'Q': return m( "abcfg" );
		case 'R': return m( "eg" );
		case 'S': return m( "acdfg" );
		case 'T': return m( "defg" );
		case 'U': return m( "bcdef" );
		case 'Y': return m( "bcdfg" );
		default: return -1;
		}
	}

	[[nodiscard]] constexpr bool supported( char c ) noexcept { return c == ' ' || c == '+' || segments( c ) >= 0; }

	// Normaliza o que veio da UI/config: maiusculas, so caracteres desenhaveis,
	// no maximo 7. Vazio = codigo do jogo.
	[[nodiscard]] inline std::string sanitize( std::string_view text )
	{
		std::string out;
		for ( const auto raw : text )
		{
			auto c = raw >= 'a' && raw <= 'z' ? static_cast< char >( raw - 32 ) : raw;
			if ( !supported( c ) ) continue;
			out += c;
			if ( out.size( ) >= static_cast< std::size_t >( k_code_length ) ) break;
		}
		while ( !out.empty( ) && out.back( ) == ' ' ) out.pop_back( );
		while ( !out.empty( ) && out.front( ) == ' ' ) out.erase( out.begin( ) );
		return out;
	}

	namespace detail {

		constexpr int k_row_h{ 64 };
		constexpr int k_cell_w{ 41 };      // [base-8, base+33): paineis nao se sobrepoem
		constexpr int k_cell_left{ 8 };
		constexpr int k_first_base{ 30 };
		constexpr int k_panel_w{ 299 };
		constexpr int k_col_w{ 43 };
		constexpr int k_first_row{ 2 };
		constexpr int k_last_row{ 8 };

		struct glyph
		{
			std::array<std::uint8_t, k_cell_w * k_row_h * 4> px{};
		};

		[[nodiscard]] inline int cell_x( int panel, int col ) { return k_first_base + panel * k_panel_w + col * k_col_w - k_cell_left; }

		inline void read_cell( const recolor::image& img, int row, int panel, int col, glyph& out )
		{
			const auto x0 = cell_x( panel, col ), y0 = row * k_row_h;
			for ( int y = 0; y < k_row_h; ++y )
				std::memcpy( out.px.data( ) + y * k_cell_w * 4, img.rgba.data( ) + ( static_cast< std::size_t >( y0 + y ) * img.w + x0 ) * 4, k_cell_w * 4 );
		}

		inline void write_cell( recolor::image& img, int row, int panel, int col, const glyph& g )
		{
			const auto x0 = cell_x( panel, col ), y0 = row * k_row_h;
			for ( int y = 0; y < k_row_h; ++y )
				std::memcpy( img.rgba.data( ) + ( static_cast< std::size_t >( y0 + y ) * img.w + x0 ) * 4, g.px.data( ) + y * k_cell_w * 4, k_cell_w * 4 );
		}

		// glifo != fundo (nucleo + sombra), mesmo limiar do prototipo
		[[nodiscard]] inline bool ink( const glyph& g, int i, const std::uint8_t* bg )
		{
			const auto* p = g.px.data( ) + i * 4;
			return std::abs( p[ 0 ] - bg[ 0 ] ) + std::abs( p[ 1 ] - bg[ 1 ] ) + std::abs( p[ 2 ] - bg[ 2 ] ) > 24;
		}

		[[nodiscard]] inline glyph shifted( const glyph& g, int dx, int dy, const std::uint8_t* bg )
		{
			glyph out{};
			for ( int y = 0; y < k_row_h; ++y )
				for ( int x = 0; x < k_cell_w; ++x )
				{
					const int sx = x - dx, sy = y - dy;
					auto* d = out.px.data( ) + ( y * k_cell_w + x ) * 4;
					if ( sx < 0 || sy < 0 || sx >= k_cell_w || sy >= k_row_h ) { std::memcpy( d, bg, 4 ); continue; }
					std::memcpy( d, g.px.data( ) + ( sy * k_cell_w + sx ) * 4, 4 );
				}
			return out;
		}

		// Fonte de glifos montada do proprio atlas.
		struct font
		{
			std::array<glyph, 10> digit{};
			glyph dash{}, plus{}, blank{};
			std::array<std::uint8_t, 4> bg{};
			// sintese: biblioteca alinhada ao '8' + dono (segmentos) de cada pixel
			std::array<glyph, 12> aligned{};      // 0..9, '-', ' '
			std::array<int, 12> aligned_segs{};
			std::array<std::uint8_t, k_cell_w * k_row_h> owner{};

			[[nodiscard]] bool build( const recolor::image& img )
			{
				std::memcpy( bg.data( ), img.rgba.data( ) + ( static_cast< std::size_t >( 1000 ) * img.w + 1000 ) * 4, 4 );
				read_cell( img, 2, 0, 0, dash );
				read_cell( img, 2, 1, 0, plus );
				read_cell( img, 8, 2, 0, blank );
				constexpr struct { char c; int row, panel, col; } k_src[]{
					{ '7', 8, 0, 0 }, { '3', 8, 0, 1 }, { '5', 8, 0, 2 }, { '6', 8, 0, 4 }, { '0', 8, 0, 5 }, { '8', 8, 0, 6 },
					{ '2', 2, 1, 6 }, { '9', 2, 2, 6 }, { '4', 3, 1, 6 }, { '1', 4, 1, 6 } };
				for ( const auto& s : k_src ) read_cell( img, s.row, s.panel, s.col, digit[ s.c - '0' ] );

				// layout mudou (update do atlas)? cada glifo tem que ter tinta e o
				// vazio nenhuma: senao nao mexe na textura
				const auto count = [ & ]( const glyph& g ) { int n{}; for ( int i = 0; i < k_cell_w * k_row_h; ++i ) n += ink( g, i, bg.data( ) ); return n; };
				if ( count( blank ) != 0 || count( dash ) < 20 || count( plus ) < 20 ) return false;
				for ( const auto& d : digit ) if ( count( d ) < 60 ) return false;

				// alinha cada glifo ao '8' (3 e 7 do atlas estao 1 px deslocados)
				const auto& eight = digit[ 8 ];
				for ( int i = 0; i < 12; ++i )
				{
					const glyph& g = i < 10 ? digit[ i ] : i == 10 ? dash : blank;
					aligned_segs[ i ] = segments( i < 10 ? static_cast< char >( '0' + i ) : i == 10 ? '-' : '#' );
					if ( i == 11 ) { aligned_segs[ i ] = 0; aligned[ i ] = g; continue; }
					int best_dx{}, best_dy{}, best = -1;
					for ( int dy = -2; dy <= 2; ++dy )
						for ( int dx = -3; dx <= 3; ++dx )
						{
							int score{};
							for ( int y = 0; y < k_row_h; ++y )
								for ( int x = 0; x < k_cell_w; ++x )
								{
									const int sx = x - dx, sy = y - dy;
									if ( sx < 0 || sy < 0 || sx >= k_cell_w || sy >= k_row_h ) continue;
									score += ink( g, sy * k_cell_w + sx, bg.data( ) ) && ink( eight, y * k_cell_w + x, bg.data( ) );
								}
							score = score * 16 - ( std::abs( dx ) + std::abs( dy ) );
							if ( score > best ) { best = score; best_dx = dx; best_dy = dy; }
						}
					aligned[ i ] = shifted( g, best_dx, best_dy, bg.data( ) );
				}

				// assinatura de cada pixel = em quais digitos ele tem tinta; dono =
				// menor conjunto de segmentos cuja uniao de digitos chega mais perto
				std::array<int, 7> member{};
				for ( int s = 0; s < 7; ++s )
					for ( int d = 0; d < 10; ++d )
						if ( aligned_segs[ d ] >> s & 1 ) member[ s ] |= 1 << d;
				std::array<int, 128> unions{};
				for ( int sub = 0; sub < 128; ++sub )
					for ( int s = 0; s < 7; ++s )
						if ( sub >> s & 1 ) unions[ sub ] |= member[ s ];
				for ( int i = 0; i < k_cell_w * k_row_h; ++i )
				{
					int signature{};
					for ( int d = 0; d < 10; ++d ) signature |= ink( aligned[ d ], i, bg.data( ) ) << d;
					if ( !signature ) { owner[ i ] = 0; continue; }
					int best_sub{}, best_cost = 1 << 30;
					for ( int sub = 1; sub < 128; ++sub )
					{
						const int cost = std::popcount( static_cast< unsigned >( unions[ sub ] ^ signature ) ) * 8 + std::popcount( static_cast< unsigned >( sub ) );
						if ( cost < best_cost ) { best_cost = cost; best_sub = sub; }
					}
					owner[ i ] = static_cast< std::uint8_t >( best_sub );
				}
				return true;
			}

			[[nodiscard]] glyph get( char c ) const
			{
				if ( c >= '0' && c <= '9' ) return digit[ c - '0' ];
				if ( c == '-' ) return dash;
				if ( c == '+' ) return plus;
				const int want = segments( c );
				if ( want < 0 ) return blank;
				glyph out = blank;
				for ( int i = 0; i < k_cell_w * k_row_h; ++i )
				{
					const int o = owner[ i ];
					if ( !o ) continue;
					const int need = o & want;
					for ( int g = 0; g < 12; ++g )
					{
						if ( ( aligned_segs[ g ] & o ) != need ) continue;
						std::memcpy( out.px.data( ) + i * 4, aligned[ g ].px.data( ) + i * 4, 4 );
						break;
					}
				}
				return out;
			}
		};

		// troca usada nos paineis 1/2 (o "erro" que pisca durante a digitacao)
		[[nodiscard]] inline char flicker( char c, int variant )
		{
			if ( c >= '0' && c <= '9' ) return static_cast< char >( '0' + ( c - '0' + ( variant ? 5 : 1 ) ) % 10 );
			return variant ? '+' : '-';
		}

		// ── vtex_c: BC7 com N mips (menor primeiro), LZ4 por mip ───────────────
		struct vtex_info
		{
			std::size_t header_size{};
			int width{}, height{}, mips{};
			std::size_t sizes_slot{};   // uint32[mips], indice = mip
			bool compressed{};
			std::size_t fallback{};     // 32x32 BC7 (1024 bytes) no header, 0 = ausente
			std::vector<std::size_t> mip_offset{}, mip_size{};
		};

		[[nodiscard]] inline std::size_t mip_bytes( int w, int h, int mip )
		{
			const auto mw = std::max( 4, w >> mip ), mh = std::max( 4, h >> mip );
			return static_cast< std::size_t >( mw ) * mh;
		}

		[[nodiscard]] inline bool parse( std::span<const std::uint8_t> file, vtex_info& out )
		{
			using recolor::detail::read;
			std::uint32_t file_size{}, block_offset{}, block_count{};
			std::uint16_t version{};
			if ( !read( file, 0, file_size ) || !read( file, 4, version ) || !read( file, 8, block_offset ) || !read( file, 12, block_count )
				|| version != 12 || !block_count || block_count > 64 || file_size >= file.size( ) )
				return false;
			std::size_t data{};
			for ( std::uint32_t i = 0; i < block_count; ++i )
			{
				const auto entry = 8 + static_cast< std::size_t >( block_offset ) + i * 12;
				std::uint32_t tag{}, offset{};
				if ( !read( file, entry, tag ) || !read( file, entry + 4, offset ) ) return false;
				if ( tag == ( 'D' | ( 'A' << 8 ) | ( 'T' << 16 ) | ( 'A' << 24 ) ) ) data = entry + 4 + offset;
			}
			std::uint16_t w{}, h{}, depth{};
			std::uint8_t format{}, mips{};
			std::uint32_t extra_offset{}, extra_count{};
			if ( !data || !read( file, data + 0x14, w ) || !read( file, data + 0x16, h ) || !read( file, data + 0x18, depth )
				|| !read( file, data + 0x1A, format ) || !read( file, data + 0x1B, mips ) || !read( file, data + 0x20, extra_offset )
				|| !read( file, data + 0x24, extra_count ) )
				return false;
			if ( format != 20 || depth > 1 || w != 1024 || h != 1024 || !mips || mips > 11 ) return false;

			out = {};
			out.header_size = file_size;
			out.width = w;
			out.height = h;
			out.mips = mips;
			for ( std::uint32_t i = 0; i < extra_count && i < 16; ++i )
			{
				const auto entry = data + 0x20 + extra_offset + static_cast< std::size_t >( i ) * 12;
				std::uint32_t type{}, offset{}, size{};
				if ( !read( file, entry, type ) || !read( file, entry + 4, offset ) || !read( file, entry + 8, size ) ) return false;
				const auto body = entry + 4 + offset;
				if ( type == 1 && size == 1024 ) out.fallback = body;
				else if ( type == 4 && size >= 12 )
				{
					std::uint32_t flag{}, array_offset{}, count{};
					if ( !read( file, body, flag ) || !read( file, body + 4, array_offset ) || !read( file, body + 8, count ) ) return false;
					if ( count != mips ) return false;
					out.compressed = flag == 1;
					out.sizes_slot = body + 4 + array_offset;
				}
			}
			if ( out.fallback && out.fallback + 1024 > out.header_size ) out.fallback = 0;

			out.mip_offset.assign( mips, 0 );
			out.mip_size.assign( mips, 0 );
			auto cursor = out.header_size;
			for ( int m = mips - 1; m >= 0; --m )
			{
				std::uint32_t size = static_cast< std::uint32_t >( mip_bytes( w, h, m ) );
				if ( out.sizes_slot && !read( file, out.sizes_slot + static_cast< std::size_t >( m ) * 4, size ) ) return false;
				out.mip_offset[ m ] = cursor;
				out.mip_size[ m ] = size;
				cursor += size;
			}
			return cursor <= file.size( );
		}

		[[nodiscard]] inline bool mip_blocks( std::span<const std::uint8_t> file, const vtex_info& info, int mip, std::vector<std::uint8_t>& out )
		{
			const auto raw = mip_bytes( info.width, info.height, mip );
			const auto size = info.mip_size[ mip ];
			out.assign( raw, 0 );
			if ( info.compressed && size < raw )
			{
				return LZ4_decompress_safe( reinterpret_cast< const char* >( file.data( ) + info.mip_offset[ mip ] ), reinterpret_cast< char* >( out.data( ) ),
					static_cast< int >( size ), static_cast< int >( raw ) ) == static_cast< int >( raw );
			}
			if ( size != raw ) return false;
			std::memcpy( out.data( ), file.data( ) + info.mip_offset[ mip ], raw );
			return true;
		}

	} // namespace detail

	// Texto de cada painel por linha. Codigo menor que 7 fica encostado a direita
	// (o que sobra a esquerda e tela apagada) e a digitacao e redistribuida nas 7
	// linhas da animacao do jogo.
	struct screen_rows
	{
		std::array<std::array<std::string, 3>, detail::k_last_row + 1> text{};
	};

	[[nodiscard]] inline screen_rows layout( const std::string& code )
	{
		screen_rows out{};
		const int length = static_cast< int >( std::min<std::size_t>( code.size( ), k_code_length ) );
		const std::string lead( static_cast< std::size_t >( k_code_length - length ), ' ' );
		for ( int row = detail::k_first_row; row <= detail::k_last_row; ++row )
		{
			const int step = row - 1; // 1..7 digitos do jogo
			// arredonda pra baixo do meio: 1o caractere ja no 1o passo, o ultimo so no 7o
			const int typed = std::min( length, ( step * length + 3 ) / k_code_length );
			const std::string done = code.substr( 0, static_cast< std::size_t >( typed ) );
			const auto pad = static_cast< std::size_t >( length - typed );
			auto& panels = out.text[ row ];
			panels[ 0 ] = lead + std::string( pad, '-' ) + done;
			if ( row == detail::k_last_row )
			{
				panels[ 1 ] = lead + std::string( static_cast< std::size_t >( length ), '+' );
				panels[ 2 ] = std::string( k_code_length, ' ' );
				continue;
			}
			const auto head = typed ? done.substr( 0, done.size( ) - 1 ) : std::string{};
			const auto last = typed ? done.back( ) : ' ';
			panels[ 1 ] = lead + std::string( pad, '+' ) + head + ( typed ? std::string( 1, detail::flicker( last, 0 ) ) : std::string{} );
			panels[ 2 ] = lead + std::string( pad, '-' ) + head + ( typed ? std::string( 1, detail::flicker( last, 1 ) ) : std::string{} );
		}
		return out;
	}

	// Gera o vtex_c novo a partir do original. Vazio = falhou (layout/arquivo
	// inesperado): quem chama deixa a textura do jogo.
	[[nodiscard]] inline std::vector<std::uint8_t> build_vtex( std::span<const std::uint8_t> original, const std::string& code )
	{
		using namespace detail;
		vtex_info info{};
		std::vector<std::uint8_t> blocks;
		if ( code.empty( ) || !parse( original, info ) || !mip_blocks( original, info, 0, blocks ) ) return {};

		recolor::image img{ info.width, info.height, std::vector<std::uint8_t>( static_cast< std::size_t >( info.width ) * info.height * 4 ) };
		bc7::decode_image( blocks.data( ), img.rgba.data( ), info.width, info.height );

		font f{};
		if ( !f.build( img ) ) return {};

		const auto rows = layout( code );
		for ( int row = k_first_row; row <= k_last_row; ++row )
			for ( int panel = 0; panel < 3; ++panel )
				for ( int col = 0; col < k_code_length; ++col )
					write_cell( img, row, panel, col, f.get( rows.text[ row ][ panel ][ static_cast< std::size_t >( col ) ] ) );

		// mip 0: so os blocos das linhas 2..8 sao re-encodados; o resto e o BC7
		// original byte a byte
		{
			const auto bw = info.width / 4;
			std::uint8_t px[ 64 ];
			for ( int by = k_first_row * k_row_h / 4; by < ( k_last_row + 1 ) * k_row_h / 4; ++by )
				for ( int bx = 0; bx < bw; ++bx )
				{
					for ( int y = 0; y < 4; ++y )
						std::memcpy( px + y * 16, img.rgba.data( ) + ( static_cast< std::size_t >( by * 4 + y ) * info.width + bx * 4 ) * 4, 16 );
					recolor::encode_block_mode6( px, blocks.data( ) + ( static_cast< std::size_t >( by ) * bw + bx ) * 16 );
				}
		}

		std::vector<std::vector<std::uint8_t>> mips( static_cast< std::size_t >( info.mips ) );
		mips[ 0 ] = std::move( blocks );
		auto level = img;
		for ( int m = 1; m < info.mips; ++m )
		{
			const auto w = std::max( 4, info.width >> m ), h = std::max( 4, info.height >> m );
			level = recolor::downsample( level, w, h );
			mips[ static_cast< std::size_t >( m ) ] = recolor::encode_bc7( level );
		}

		std::vector<std::uint8_t> out( original.begin( ), original.begin( ) + static_cast< std::ptrdiff_t >( info.header_size ) );
		if ( info.fallback )
		{
			const auto fallback_mip = recolor::encode_bc7( recolor::downsample( img, 32, 32 ) );
			if ( fallback_mip.size( ) == 1024 ) std::memcpy( out.data( ) + info.fallback, fallback_mip.data( ), 1024 );
		}
		for ( int m = info.mips - 1; m >= 0; --m )
		{
			const auto& raw = mips[ static_cast< std::size_t >( m ) ];
			std::uint32_t size = static_cast< std::uint32_t >( raw.size( ) );
			if ( info.compressed )
			{
				std::vector<char> packed( static_cast< std::size_t >( LZ4_compressBound( static_cast< int >( raw.size( ) ) ) ) );
				const auto packed_size = LZ4_compress_default( reinterpret_cast< const char* >( raw.data( ) ), packed.data( ),
					static_cast< int >( raw.size( ) ), static_cast< int >( packed.size( ) ) );
				if ( packed_size > 0 && static_cast< std::size_t >( packed_size ) < raw.size( ) )
				{
					size = static_cast< std::uint32_t >( packed_size );
					out.insert( out.end( ), packed.begin( ), packed.begin( ) + packed_size );
				}
				else out.insert( out.end( ), raw.begin( ), raw.end( ) );
			}
			else out.insert( out.end( ), raw.begin( ), raw.end( ) );
			if ( info.sizes_slot ) std::memcpy( out.data( ) + info.sizes_slot + static_cast< std::size_t >( m ) * 4, &size, 4 );
		}
		return out;
	}

} // namespace features::changer::bomb_code
