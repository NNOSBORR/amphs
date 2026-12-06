#pragma once

// LED do teclado da C4 na cor da bomb light (2026-10-17).
//
// O ponto amarelo NAO e particula: e self-illum do weapon_c4.vmat (csgo_weapon.vfx,
// F_SELF_ILLUM, g_tSelfIllumMask = c4_led_selfillum_psd_<hash>.vtex, g_vSelfIllumTint
// branco, g_flSelfIllumAlbedoFactor = 1). Brilho dinamico pelo atributo c4_light:
//   g_flSelfIllumBrightness = exists(c4_light) ? c4_light.x^2*12 - 6 : 0
//   g_flSelfIllumScale      = exists(c4_light) ? c4_light.x : 0
// Com fator de albedo 1 a cor do brilho E o albedo: a mancha amarela do
// c4_color_psd_<hash>.vtex (BC7 2048x2048, 10 mips, LZ4 por mip) debaixo da mascara
// (BC1 512x512, 2 regioes). Aqui: recolore so os pixels sob a mascara, em todos os
// mips e no fallback 32x32; os blocos BC7 fora dela ficam byte a byte iguais.
// Header-only, sem engine e sem excecao: roda no worker da DLL e no harness offline.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

#include <core/features/changer/paintkit_recolor.hpp>

namespace features::world::bomb_led {

	namespace detail {

		using features::changer::recolor::detail::read;

		constexpr std::uint8_t k_format_bc1{ 1 };
		constexpr std::uint8_t k_format_bc7{ 20 };

		struct vtex_info
		{
			std::size_t header_size{};
			int width{}, height{}, mips{};
			std::uint8_t format{};
			std::size_t sizes_slot{};   // uint32[mips], indice = mip
			bool compressed{};
			std::size_t fallback{};     // 32x32 no header (extra tipo 1), 0 = ausente
			std::size_t fallback_size{};
			std::vector<std::size_t> mip_offset{}, mip_size{};

			[[nodiscard]] int block_bytes( ) const { return format == k_format_bc1 ? 8 : 16; }
			[[nodiscard]] int mip_w( int m ) const { return std::max( 4, width >> m ); }
			[[nodiscard]] int mip_h( int m ) const { return std::max( 4, height >> m ); }
			[[nodiscard]] std::size_t mip_bytes( int m ) const
			{
				return static_cast< std::size_t >( mip_w( m ) / 4 ) * ( mip_h( m ) / 4 ) * block_bytes( );
			}
		};

		[[nodiscard]] inline bool parse( std::span<const std::uint8_t> file, std::uint8_t format, vtex_info& out )
		{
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
			std::uint8_t fmt{}, mips{};
			std::uint32_t extra_offset{}, extra_count{};
			if ( !data || !read( file, data + 0x14, w ) || !read( file, data + 0x16, h ) || !read( file, data + 0x18, depth )
				|| !read( file, data + 0x1A, fmt ) || !read( file, data + 0x1B, mips ) || !read( file, data + 0x20, extra_offset )
				|| !read( file, data + 0x24, extra_count ) )
				return false;
			if ( fmt != format || depth > 1 || w < 4 || h < 4 || w > 8192 || h > 8192 || ( w & ( w - 1 ) ) || ( h & ( h - 1 ) ) || !mips || mips > 14 )
				return false;

			out = {};
			out.header_size = file_size;
			out.width = w;
			out.height = h;
			out.mips = mips;
			out.format = fmt;
			for ( std::uint32_t i = 0; i < extra_count && i < 16; ++i )
			{
				const auto entry = data + 0x20 + extra_offset + static_cast< std::size_t >( i ) * 12;
				std::uint32_t type{}, offset{}, size{};
				if ( !read( file, entry, type ) || !read( file, entry + 4, offset ) || !read( file, entry + 8, size ) ) return false;
				const auto body = entry + 4 + offset;
				if ( type == 1 && size == static_cast< std::uint32_t >( 8 * 8 * out.block_bytes( ) ) )
				{
					out.fallback = body;
					out.fallback_size = size;
				}
				else if ( type == 4 && size >= 12 )
				{
					std::uint32_t flag{}, array_offset{}, count{};
					if ( !read( file, body, flag ) || !read( file, body + 4, array_offset ) || !read( file, body + 8, count ) ) return false;
					if ( count != mips ) return false;
					out.compressed = flag == 1;
					out.sizes_slot = body + 4 + array_offset;
				}
			}
			if ( out.fallback && out.fallback + out.fallback_size > out.header_size ) out.fallback = 0;

			out.mip_offset.assign( mips, 0 );
			out.mip_size.assign( mips, 0 );
			auto cursor = out.header_size;
			for ( int m = mips - 1; m >= 0; --m )
			{
				auto size = static_cast< std::uint32_t >( out.mip_bytes( m ) );
				if ( out.sizes_slot && !read( file, out.sizes_slot + static_cast< std::size_t >( m ) * 4, size ) ) return false;
				out.mip_offset[ m ] = cursor;
				out.mip_size[ m ] = size;
				cursor += size;
			}
			return cursor <= file.size( );
		}

		[[nodiscard]] inline bool mip_blocks( std::span<const std::uint8_t> file, const vtex_info& info, int mip, std::vector<std::uint8_t>& out )
		{
			const auto raw = info.mip_bytes( mip );
			const auto size = info.mip_size[ static_cast< std::size_t >( mip ) ];
			const auto offset = info.mip_offset[ static_cast< std::size_t >( mip ) ];
			out.assign( raw, 0 );
			if ( info.compressed && size < raw )
			{
				return LZ4_decompress_safe( reinterpret_cast< const char* >( file.data( ) + offset ), reinterpret_cast< char* >( out.data( ) ),
					static_cast< int >( size ), static_cast< int >( raw ) ) == static_cast< int >( raw );
			}
			if ( size != raw ) return false;
			std::memcpy( out.data( ), file.data( ) + offset, raw );
			return true;
		}

		// BC1 -> canal R (a mascara e cinza)
		inline void decode_bc1_red( const std::uint8_t* block, std::uint8_t* out16 )
		{
			const auto c0 = static_cast< std::uint16_t >( block[ 0 ] | ( block[ 1 ] << 8 ) );
			const auto c1 = static_cast< std::uint16_t >( block[ 2 ] | ( block[ 3 ] << 8 ) );
			const auto r0 = static_cast< int >( ( ( c0 >> 11 ) & 31 ) * 255 / 31 );
			const auto r1 = static_cast< int >( ( ( c1 >> 11 ) & 31 ) * 255 / 31 );
			int palette[ 4 ]{ r0, r1, 0, 0 };
			if ( c0 > c1 )
			{
				palette[ 2 ] = ( 2 * r0 + r1 ) / 3;
				palette[ 3 ] = ( r0 + 2 * r1 ) / 3;
			}
			else palette[ 2 ] = ( r0 + r1 ) / 2; // [3] = preto (transparente)
			const auto bits = static_cast< std::uint32_t >( block[ 4 ] | ( block[ 5 ] << 8 ) | ( block[ 6 ] << 16 ) | ( static_cast< std::uint32_t >( block[ 7 ] ) << 24 ) );
			for ( int i = 0; i < 16; ++i ) out16[ i ] = static_cast< std::uint8_t >( palette[ ( bits >> ( i * 2 ) ) & 3 ] );
		}

		// Peso da mascara na resolucao de cada mip da cor (0..255). Nivel 0 = mascara
		// ampliada bilinear pro tamanho do mip 0 da cor; os demais = media 2x2.
		struct mask_pyramid
		{
			std::vector<std::vector<std::uint8_t>> level{};
			std::vector<int> w{}, h{};
		};

		[[nodiscard]] inline bool build_mask( std::span<const std::uint8_t> file, int width, int height, int levels, mask_pyramid& out )
		{
			vtex_info info{};
			std::vector<std::uint8_t> blocks;
			if ( !parse( file, k_format_bc1, info ) || !mip_blocks( file, info, 0, blocks ) ) return false;
			const int mw = info.width, mh = info.height;
			std::vector<std::uint8_t> mask( static_cast< std::size_t >( mw ) * mh );
			std::uint8_t px[ 16 ];
			for ( int by = 0; by < mh / 4; ++by )
				for ( int bx = 0; bx < mw / 4; ++bx )
				{
					decode_bc1_red( blocks.data( ) + ( static_cast< std::size_t >( by ) * ( mw / 4 ) + bx ) * 8, px );
					for ( int y = 0; y < 4; ++y )
						std::memcpy( mask.data( ) + static_cast< std::size_t >( by * 4 + y ) * mw + bx * 4, px + y * 4, 4 );
				}
			// ruido de compressao abaixo de ~3% nao e LED
			std::size_t lit{};
			for ( auto& v : mask )
			{
				if ( v < 8 ) v = 0;
				else ++lit;
			}
			if ( !lit ) return false;

			out = {};
			out.level.resize( static_cast< std::size_t >( levels ) );
			out.w.resize( static_cast< std::size_t >( levels ) );
			out.h.resize( static_cast< std::size_t >( levels ) );
			auto& base = out.level[ 0 ];
			base.assign( static_cast< std::size_t >( width ) * height, 0 );
			out.w[ 0 ] = width;
			out.h[ 0 ] = height;
			const float sx = static_cast< float >( mw ) / width, sy = static_cast< float >( mh ) / height;
			for ( int y = 0; y < height; ++y )
			{
				const float fy = std::clamp( ( y + 0.5f ) * sy - 0.5f, 0.0f, static_cast< float >( mh - 1 ) );
				const int y0 = static_cast< int >( fy ), y1 = std::min( y0 + 1, mh - 1 );
				const float ty = fy - y0;
				for ( int x = 0; x < width; ++x )
				{
					const float fx = std::clamp( ( x + 0.5f ) * sx - 0.5f, 0.0f, static_cast< float >( mw - 1 ) );
					const int x0 = static_cast< int >( fx ), x1 = std::min( x0 + 1, mw - 1 );
					const float tx = fx - x0;
					const auto at = [ & ]( int xx, int yy ) { return static_cast< float >( mask[ static_cast< std::size_t >( yy ) * mw + xx ] ); };
					const float v = ( at( x0, y0 ) * ( 1 - tx ) + at( x1, y0 ) * tx ) * ( 1 - ty ) + ( at( x0, y1 ) * ( 1 - tx ) + at( x1, y1 ) * tx ) * ty;
					base[ static_cast< std::size_t >( y ) * width + x ] = static_cast< std::uint8_t >( std::lround( v ) );
				}
			}
			for ( int l = 1; l < levels; ++l )
			{
				const int pw = out.w[ l - 1 ], ph = out.h[ l - 1 ];
				const int w = std::max( 1, pw / 2 ), h = std::max( 1, ph / 2 );
				const auto& prev = out.level[ l - 1 ];
				auto& cur = out.level[ l ];
				cur.assign( static_cast< std::size_t >( w ) * h, 0 );
				for ( int y = 0; y < h; ++y )
					for ( int x = 0; x < w; ++x )
					{
						const auto at = [ & ]( int xx, int yy ) { return static_cast< int >( prev[ static_cast< std::size_t >( std::min( yy, ph - 1 ) ) * pw + std::min( xx, pw - 1 ) ] ); };
						cur[ static_cast< std::size_t >( y ) * w + x ] = static_cast< std::uint8_t >( ( at( 2 * x, 2 * y ) + at( 2 * x + 1, 2 * y ) + at( 2 * x, 2 * y + 1 ) + at( 2 * x + 1, 2 * y + 1 ) + 2 ) / 4 );
					}
				out.w[ l ] = w;
				out.h[ l ] = h;
			}
			return true;
		}

		struct tint
		{
			float rgb[ 3 ]{}; // 0..1, ja com o brilho
		};

		// Mesma luminancia (canal maximo) do LED original, matiz/saturacao da cor
		// escolhida. O amarelo do albedo tem max ~0.85-0.9: normaliza por 0.85 pra
		// cor cheia no centro do LED com brilho 1x.
		inline void recolor_pixel( std::uint8_t* px, std::uint8_t weight, const tint& t )
		{
			if ( !weight ) return;
			// a mascara e borrada e passa do plastico do LED: so recolore o que e
			// amarelo no original (LED ~(210,186,54); bege/branco/cinza vizinhos ~0)
			const int yellow = std::min( px[ 0 ], px[ 1 ] ) - px[ 2 ];
			const float score = std::clamp( ( yellow - 20 ) / 60.0f, 0.0f, 1.0f );
			if ( score <= 0.0f ) return;
			const float v = std::max( { px[ 0 ], px[ 1 ], px[ 2 ] } ) / 255.0f;
			const float level = std::min( v / 0.85f, 1.0f );
			// o filtro de amarelo ja segura o vazamento: mascara fraca na borda do
			// plastico conta cheia (senao a borda fica lavada)
			const float w = std::min( weight / 96.0f, 1.0f ) * score;
			float target_rgb[ 3 ]{ t.rgb[ 0 ] * level, t.rgb[ 1 ] * level, t.rgb[ 2 ] * level };
			// brilho alto satura no matiz (nao estoura pro branco)
			const float peak = std::max( { target_rgb[ 0 ], target_rgb[ 1 ], target_rgb[ 2 ] } );
			if ( peak > 1.0f )
				for ( auto& c : target_rgb ) c /= peak;
			for ( int c = 0; c < 3; ++c )
			{
				const float target = std::clamp( target_rgb[ c ], 0.0f, 1.0f ) * 255.0f;
				px[ c ] = static_cast< std::uint8_t >( std::lround( px[ c ] + ( target - px[ c ] ) * w ) );
			}
		}

		// Re-encoda (BC7 modo 6) so os blocos com algum peso de mascara. false = nada tocado.
		inline bool recolor_blocks( std::uint8_t* blocks, int w, int h, const std::vector<std::uint8_t>& mask, int mask_w, int mask_h, const tint& t )
		{
			if ( mask_w != w || mask_h != h ) return false;
			bool touched{};
			std::uint8_t px[ 64 ];
			for ( int by = 0; by < h / 4; ++by )
				for ( int bx = 0; bx < w / 4; ++bx )
				{
					std::uint8_t peak{};
					for ( int y = 0; y < 4; ++y )
						for ( int x = 0; x < 4; ++x )
							peak = std::max( peak, mask[ static_cast< std::size_t >( by * 4 + y ) * w + bx * 4 + x ] );
					if ( !peak ) continue;
					auto* block = blocks + ( static_cast< std::size_t >( by ) * ( w / 4 ) + bx ) * 16;
					bc7::decode_block( block, px );
					for ( int y = 0; y < 4; ++y )
						for ( int x = 0; x < 4; ++x )
							recolor_pixel( px + ( y * 4 + x ) * 4, mask[ static_cast< std::size_t >( by * 4 + y ) * w + bx * 4 + x ], t );
					features::changer::recolor::encode_block_mode6( px, block );
					touched = true;
				}
			return touched;
		}

		[[nodiscard]] inline int mask_level_for( const mask_pyramid& pyramid, int w, int h )
		{
			for ( std::size_t l = 0; l < pyramid.level.size( ); ++l )
				if ( pyramid.w[ l ] == w && pyramid.h[ l ] == h ) return static_cast< int >( l );
			return -1;
		}

	} // namespace detail

	// vtex_c novo da textura de cor da C4 com o LED na cor pedida (rgb 0..255,
	// brilho multiplica). Vazio = layout inesperado (update): fica a textura do jogo.
	[[nodiscard]] inline std::vector<std::uint8_t> build_vtex( std::span<const std::uint8_t> color_file, std::span<const std::uint8_t> mask_file,
		std::uint8_t r, std::uint8_t g, std::uint8_t b, float brightness )
	{
		using namespace detail;
		vtex_info info{};
		if ( !parse( color_file, k_format_bc7, info ) ) return {};

		// niveis ate 4x4 (o menor mip) e o fallback 32x32
		int levels{ 1 };
		while ( ( info.width >> levels ) >= 4 && ( info.height >> levels ) >= 4 ) ++levels;
		mask_pyramid mask{};
		if ( !build_mask( mask_file, info.width, info.height, levels, mask ) ) return {};

		const auto gain = std::clamp( std::isfinite( brightness ) ? brightness : 1.0f, 0.2f, 8.0f );
		tint t{};
		t.rgb[ 0 ] = r / 255.0f * gain;
		t.rgb[ 1 ] = g / 255.0f * gain;
		t.rgb[ 2 ] = b / 255.0f * gain;

		std::vector<std::vector<std::uint8_t>> mips( static_cast< std::size_t >( info.mips ) );
		bool touched{};
		for ( int m = 0; m < info.mips; ++m )
		{
			auto& blocks = mips[ static_cast< std::size_t >( m ) ];
			if ( !mip_blocks( color_file, info, m, blocks ) ) return {};
			const auto level = mask_level_for( mask, info.mip_w( m ), info.mip_h( m ) );
			if ( level < 0 ) return {};
			touched |= recolor_blocks( blocks.data( ), info.mip_w( m ), info.mip_h( m ), mask.level[ static_cast< std::size_t >( level ) ],
				mask.w[ static_cast< std::size_t >( level ) ], mask.h[ static_cast< std::size_t >( level ) ], t );
		}
		if ( !touched ) return {};

		std::vector<std::uint8_t> out( color_file.begin( ), color_file.begin( ) + static_cast< std::ptrdiff_t >( info.header_size ) );
		if ( info.fallback )
		{
			const auto level = mask_level_for( mask, 32, 32 );
			if ( level >= 0 )
				(void) recolor_blocks( out.data( ) + info.fallback, 32, 32, mask.level[ static_cast< std::size_t >( level ) ], 32, 32, t );
		}
		for ( int m = info.mips - 1; m >= 0; --m )
		{
			const auto& raw = mips[ static_cast< std::size_t >( m ) ];
			auto size = static_cast< std::uint32_t >( raw.size( ) );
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
		// file_size do header nao muda (os pixels vem depois dele)
		return out;
	}

} // namespace features::world::bomb_led
