#pragma once

// Recolor de textura de pattern de paint kit (custom paint / gunsmith / patina).
//
// O shader de geracao do skin (csgo_customweapon.vfx) nao tem entrada de cor no
// estilo Custom Texture: a cor do skin E o pattern (BC7). Entao o recolor e feito
// na propria textura: detecta a paleta real do pattern (k-means em OKLab), troca
// a cor de cada cluster pela escolhida pelo usuario preservando o detalhe de
// luminancia de cada pixel (deslocamento suave por cluster), re-encoda em BC7 e
// regrava um vtex_c com o MESMO header do original. Quem injeta o resultado no
// composite e o paintkit_colors (loose var RESOURCE_TEXTURE g_tPattern).
//
// Header-only e sem dependencia do engine: o mesmo codigo roda no harness de
// teste offline (scratchpad) e na DLL. Sem excecoes C++ (DLL manual-mapped).

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

#include <external/bc7.hpp>
#include <external/lz4/lz4.h>

namespace features::changer::recolor {

	struct image
	{
		int w{};
		int h{};
		std::vector<std::uint8_t> rgba{};
	};

	// Partes do vtex_c original que o writer reaproveita.
	struct vtex_layout
	{
		std::size_t header_size{};   // = file_size do resource header (inicio dos pixels)
		std::size_t data_block{};    // offset do bloco DATA
		std::size_t mip_size_slot{}; // offset do uint32 com o tamanho em disco do mip 0 (0 = sem tabela)
		std::size_t compress_flag{}; // offset do int "comprimido" da tabela de mips
		std::size_t fallback{};      // offset do bloco de fallback 32x32 (extra tipo 1), 0 = ausente
		std::size_t fallback_size{};
	};

	namespace detail {

		template <typename T>
		[[nodiscard]] inline bool read( std::span<const std::uint8_t> data, std::size_t offset, T& out )
		{
			if ( offset + sizeof( T ) > data.size( ) )
			{
				return false;
			}

			std::memcpy( &out, data.data( ) + offset, sizeof( T ) );
			return true;
		}

		[[nodiscard]] inline float srgb_to_linear( float c )
		{
			return c <= 0.04045f ? c / 12.92f : std::pow( ( c + 0.055f ) / 1.055f, 2.4f );
		}

		[[nodiscard]] inline float linear_to_srgb( float c )
		{
			c = std::clamp( c, 0.0f, 1.0f );
			return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow( c, 1.0f / 2.4f ) - 0.055f;
		}

		// Tabela sRGB8 -> linear: a conversao roda por pixel (4M px). Global de
		// namespace (init no load da DLL): o build nao tem static local thread-safe
		// (utilities/lazy.hpp) e isto roda em workers concorrentes.
		[[nodiscard]] inline std::array<float, 256> make_linear_table( )
		{
			std::array<float, 256> t{};
			for ( auto i = 0; i < 256; ++i )
			{
				t[ i ] = srgb_to_linear( i / 255.0f );
			}
			return t;
		}

		inline const std::array<float, 256> g_linear_table = make_linear_table( );

		[[nodiscard]] inline const std::array<float, 256>& linear_table( )
		{
			return g_linear_table;
		}

	} // namespace detail

	struct lab
	{
		float L{}, a{}, b{};
	};

	[[nodiscard]] inline lab to_oklab( std::uint8_t r8, std::uint8_t g8, std::uint8_t b8 )
	{
		const auto& lin = detail::linear_table( );
		const auto r = lin[ r8 ], g = lin[ g8 ], b = lin[ b8 ];

		const auto l = std::cbrt( 0.4122214708f * r + 0.5363325363f * g + 0.0514459929f * b );
		const auto m = std::cbrt( 0.2119034982f * r + 0.6806995451f * g + 0.1073969566f * b );
		const auto s = std::cbrt( 0.0883024619f * r + 0.2817188376f * g + 0.6299787005f * b );

		return {
			0.2104542553f * l + 0.7936177850f * m - 0.0040720468f * s,
			1.9779984951f * l - 2.4285922050f * m + 0.4505937099f * s,
			0.0259040371f * l + 0.7827717662f * m - 0.8086757660f * s };
	}

	inline void from_oklab( const lab& c, std::uint8_t& r8, std::uint8_t& g8, std::uint8_t& b8 )
	{
		const auto l_ = c.L + 0.3963377774f * c.a + 0.2158037573f * c.b;
		const auto m_ = c.L - 0.1055613458f * c.a - 0.0638541728f * c.b;
		const auto s_ = c.L - 0.0894841775f * c.a - 1.2914855480f * c.b;

		const auto l = l_ * l_ * l_, m = m_ * m_ * m_, s = s_ * s_ * s_;

		const auto r = 4.0767416621f * l - 3.3077115913f * m + 0.2309699292f * s;
		const auto g = -1.2684380046f * l + 2.6097574011f * m - 0.3413193965f * s;
		const auto b = -0.0041960863f * l - 0.7034186147f * m + 1.7076147010f * s;

		r8 = static_cast< std::uint8_t >( std::lround( detail::linear_to_srgb( r ) * 255.0f ) );
		g8 = static_cast< std::uint8_t >( std::lround( detail::linear_to_srgb( g ) * 255.0f ) );
		b8 = static_cast< std::uint8_t >( std::lround( detail::linear_to_srgb( b ) * 255.0f ) );
	}

	[[nodiscard]] inline lab to_oklab( std::uint32_t packed )
	{
		return to_oklab( static_cast< std::uint8_t >( packed & 0xFF ), static_cast< std::uint8_t >( ( packed >> 8 ) & 0xFF ), static_cast< std::uint8_t >( ( packed >> 16 ) & 0xFF ) );
	}

	[[nodiscard]] inline std::uint32_t pack( const lab& c )
	{
		std::uint8_t r{}, g{}, b{};
		from_oklab( c, r, g, b );
		return 0xFF000000u | ( static_cast< std::uint32_t >( b ) << 16 ) | ( static_cast< std::uint32_t >( g ) << 8 ) | r;
	}

	[[nodiscard]] inline float dist2( const lab& x, const lab& y )
	{
		const auto dl = x.L - y.L, da = x.a - y.a, db = x.b - y.b;
		return dl * dl + da * da + db * db;
	}

	// ── vtex_c BC7 (todos os 742 patterns de skin do pak01 sao BC7, 1 mip) ──
	[[nodiscard]] inline bool decode_vtex( std::span<const std::uint8_t> file, image& out, vtex_layout& layout )
	{
		std::uint32_t file_size{}, block_offset{}, block_count{};
		std::uint16_t header_version{};
		if ( !detail::read( file, 0, file_size ) || !detail::read( file, 4, header_version )
			|| !detail::read( file, 8, block_offset ) || !detail::read( file, 12, block_count ) )
		{
			return false;
		}

		if ( header_version != 12 || block_count == 0 || block_count > 64 || file_size >= file.size( ) )
		{
			return false;
		}

		std::size_t data{};
		for ( std::uint32_t i = 0; i < block_count; ++i )
		{
			const auto entry = 8 + static_cast< std::size_t >( block_offset ) + i * 12;
			std::uint32_t tag{}, offset{};
			if ( !detail::read( file, entry, tag ) || !detail::read( file, entry + 4, offset ) )
			{
				return false;
			}

			if ( tag == ( 'D' | ( 'A' << 8 ) | ( 'T' << 16 ) | ( 'A' << 24 ) ) )
			{
				data = entry + 4 + offset;
			}
		}

		std::uint16_t width{}, height{}, depth{};
		std::uint8_t format{}, mips{};
		std::uint32_t extra_offset{}, extra_count{};
		if ( !data || !detail::read( file, data + 0x14, width ) || !detail::read( file, data + 0x16, height )
			|| !detail::read( file, data + 0x18, depth ) || !detail::read( file, data + 0x1A, format )
			|| !detail::read( file, data + 0x1B, mips ) || !detail::read( file, data + 0x20, extra_offset )
			|| !detail::read( file, data + 0x24, extra_count ) )
		{
			return false;
		}

		// So o formato que os patterns usam: BC7, 1 mip, 2D.
		if ( format != 20 || mips != 1 || depth > 1 || !width || !height || ( width & 3 ) || ( height & 3 ) || width > 8192 || height > 8192 )
		{
			return false;
		}

		layout = {};
		layout.header_size = file_size;
		layout.data_block = data;

		auto compressed = false;
		std::uint32_t on_disk = static_cast< std::uint32_t >( width ) * height; // BC7: 1 byte/pixel
		const auto raw_size = on_disk;

		for ( std::uint32_t i = 0; i < extra_count && i < 16; ++i )
		{
			const auto entry = data + 0x20 + extra_offset + static_cast< std::size_t >( i ) * 12;
			std::uint32_t type{}, offset{}, size{};
			if ( !detail::read( file, entry, type ) || !detail::read( file, entry + 4, offset ) || !detail::read( file, entry + 8, size ) )
			{
				return false;
			}

			const auto body = entry + 4 + offset;
			if ( type == 1 )
			{
				layout.fallback = body;
				layout.fallback_size = size;
			}
			else if ( type == 4 && size >= 12 )
			{
				std::uint32_t flag{}, array_offset{}, count{};
				if ( !detail::read( file, body, flag ) || !detail::read( file, body + 4, array_offset ) || !detail::read( file, body + 8, count ) || count != 1 )
				{
					return false;
				}

				const auto slot = body + 4 + array_offset;
				std::uint32_t mip0{};
				if ( !detail::read( file, slot, mip0 ) )
				{
					return false;
				}

				layout.compress_flag = body;
				layout.mip_size_slot = slot;
				compressed = flag == 1 && mip0 < raw_size;
				on_disk = compressed ? mip0 : raw_size;
			}
		}

		if ( layout.header_size + on_disk > file.size( ) )
		{
			return false;
		}

		std::vector<std::uint8_t> blocks( raw_size );
		if ( compressed )
		{
			const auto decoded = LZ4_decompress_safe( reinterpret_cast< const char* >( file.data( ) + layout.header_size ),
				reinterpret_cast< char* >( blocks.data( ) ), static_cast< int >( on_disk ), static_cast< int >( raw_size ) );
			if ( decoded != static_cast< int >( raw_size ) )
			{
				return false;
			}
		}
		else
		{
			std::memcpy( blocks.data( ), file.data( ) + layout.header_size, raw_size );
		}

		out.w = width;
		out.h = height;
		out.rgba.assign( static_cast< std::size_t >( width ) * height * 4, 0 );
		bc7::decode_image( blocks.data( ), out.rgba.data( ), width, height );
		return true;
	}

	// ── BC7 modo 6 (1 subset, RGBA 7.7.7.7 + p-bit, indices de 4 bits) ──────
	namespace detail {

		inline constexpr std::array<int, 16> k_weights4{ 0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64 };

		struct bit_writer
		{
			std::uint8_t* out{};
			int pos{};

			void put( std::uint32_t value, int bits )
			{
				for ( auto i = 0; i < bits; ++i, ++pos )
				{
					if ( value & ( 1u << i ) )
					{
						out[ pos >> 3 ] |= static_cast< std::uint8_t >( 1u << ( pos & 7 ) );
					}
				}
			}
		};

		// endpoint 8 bits -> 7 bits + p-bit compartilhado pelos 4 canais
		inline void quantize_endpoint( const float ( &e )[ 4 ], std::uint8_t ( &c7 )[ 4 ], std::uint8_t& p, std::uint8_t ( &expanded )[ 4 ] )
		{
			auto best_err = 1e30f;
			for ( std::uint8_t pb = 0; pb < 2; ++pb )
			{
				std::uint8_t q[ 4 ]{};
				auto err = 0.0f;
				for ( auto c = 0; c < 4; ++c )
				{
					const auto v = std::clamp( static_cast< int >( std::lround( ( e[ c ] - pb ) * 0.5f ) ), 0, 127 );
					q[ c ] = static_cast< std::uint8_t >( v );
					const auto d = static_cast< float >( ( v << 1 ) | pb ) - e[ c ];
					err += d * d;
				}

				if ( err < best_err )
				{
					best_err = err;
					p = pb;
					for ( auto c = 0; c < 4; ++c )
					{
						c7[ c ] = q[ c ];
						expanded[ c ] = static_cast< std::uint8_t >( ( q[ c ] << 1 ) | pb );
					}
				}
			}
		}

	} // namespace detail

	inline void encode_block_mode6( const std::uint8_t* px /* 16 RGBA */, std::uint8_t* out /* 16 bytes */ )
	{
		// eixo principal (iteracao de potencia na covariancia RGBA)
		float mean[ 4 ]{};
		for ( auto i = 0; i < 16; ++i )
		{
			for ( auto c = 0; c < 4; ++c )
			{
				mean[ c ] += px[ i * 4 + c ];
			}
		}

		for ( auto& m : mean )
		{
			m /= 16.0f;
		}

		float cov[ 4 ][ 4 ]{};
		for ( auto i = 0; i < 16; ++i )
		{
			float d[ 4 ];
			for ( auto c = 0; c < 4; ++c )
			{
				d[ c ] = px[ i * 4 + c ] - mean[ c ];
			}

			for ( auto r = 0; r < 4; ++r )
			{
				for ( auto c = 0; c < 4; ++c )
				{
					cov[ r ][ c ] += d[ r ] * d[ c ];
				}
			}
		}

		float axis[ 4 ]{ 0.5f, 0.5f, 0.5f, 0.25f };
		for ( auto it = 0; it < 8; ++it )
		{
			float next[ 4 ]{};
			for ( auto r = 0; r < 4; ++r )
			{
				for ( auto c = 0; c < 4; ++c )
				{
					next[ r ] += cov[ r ][ c ] * axis[ c ];
				}
			}

			const auto len = std::sqrt( next[ 0 ] * next[ 0 ] + next[ 1 ] * next[ 1 ] + next[ 2 ] * next[ 2 ] + next[ 3 ] * next[ 3 ] );
			if ( len < 1e-6f )
			{
				break;
			}

			for ( auto c = 0; c < 4; ++c )
			{
				axis[ c ] = next[ c ] / len;
			}
		}

		auto tmin = 1e30f, tmax = -1e30f;
		for ( auto i = 0; i < 16; ++i )
		{
			auto t = 0.0f;
			for ( auto c = 0; c < 4; ++c )
			{
				t += ( px[ i * 4 + c ] - mean[ c ] ) * axis[ c ];
			}

			tmin = ( std::min )( tmin, t );
			tmax = ( std::max )( tmax, t );
		}

		float e0[ 4 ], e1[ 4 ];
		for ( auto c = 0; c < 4; ++c )
		{
			e0[ c ] = std::clamp( mean[ c ] + axis[ c ] * tmin, 0.0f, 255.0f );
			e1[ c ] = std::clamp( mean[ c ] + axis[ c ] * tmax, 0.0f, 255.0f );
		}

		std::uint8_t q0[ 4 ]{}, q1[ 4 ]{}, x0[ 4 ]{}, x1[ 4 ]{};
		std::uint8_t p0{}, p1{};
		detail::quantize_endpoint( e0, q0, p0, x0 );
		detail::quantize_endpoint( e1, q1, p1, x1 );

		std::uint8_t palette[ 16 ][ 4 ];
		for ( auto i = 0; i < 16; ++i )
		{
			const auto w = detail::k_weights4[ i ];
			for ( auto c = 0; c < 4; ++c )
			{
				palette[ i ][ c ] = static_cast< std::uint8_t >( ( ( 64 - w ) * x0[ c ] + w * x1[ c ] + 32 ) >> 6 );
			}
		}

		std::uint8_t idx[ 16 ];
		for ( auto i = 0; i < 16; ++i )
		{
			auto best = 0;
			auto best_err = 1 << 30;
			for ( auto k = 0; k < 16; ++k )
			{
				auto err = 0;
				for ( auto c = 0; c < 4; ++c )
				{
					const auto d = static_cast< int >( px[ i * 4 + c ] ) - palette[ k ][ c ];
					err += d * d;
				}

				if ( err < best_err )
				{
					best_err = err;
					best = k;
				}
			}

			idx[ i ] = static_cast< std::uint8_t >( best );
		}

		// indice ancora (pixel 0) tem o MSB implicito 0: se precisar, inverte
		if ( idx[ 0 ] & 8 )
		{
			std::swap( q0, q1 );
			std::swap( p0, p1 );
			for ( auto& i : idx )
			{
				i = static_cast< std::uint8_t >( 15 - i );
			}
		}

		std::memset( out, 0, 16 );
		detail::bit_writer w{ out, 0 };
		w.put( 1u << 6, 7 ); // modo 6
		for ( auto c = 0; c < 4; ++c )
		{
			w.put( q0[ c ], 7 );
			w.put( q1[ c ], 7 );
		}

		w.put( p0, 1 );
		w.put( p1, 1 );
		w.put( idx[ 0 ], 3 );
		for ( auto i = 1; i < 16; ++i )
		{
			w.put( idx[ i ], 4 );
		}
	}

	[[nodiscard]] inline std::vector<std::uint8_t> encode_bc7( const image& img )
	{
		std::vector<std::uint8_t> blocks( static_cast< std::size_t >( img.w ) * img.h );
		std::uint8_t px[ 64 ];
		const auto bw = img.w / 4, bh = img.h / 4;
		for ( auto by = 0; by < bh; ++by )
		{
			for ( auto bx = 0; bx < bw; ++bx )
			{
				for ( auto y = 0; y < 4; ++y )
				{
					std::memcpy( px + y * 16, img.rgba.data( ) + ( static_cast< std::size_t >( by * 4 + y ) * img.w + bx * 4 ) * 4, 16 );
				}

				encode_block_mode6( px, blocks.data( ) + ( static_cast< std::size_t >( by ) * bw + bx ) * 16 );
			}
		}

		return blocks;
	}

	[[nodiscard]] inline image downsample( const image& src, int w, int h )
	{
		image out{ w, h, std::vector<std::uint8_t>( static_cast< std::size_t >( w ) * h * 4 ) };
		const auto sx = src.w / w, sy = src.h / h;
		for ( auto y = 0; y < h; ++y )
		{
			for ( auto x = 0; x < w; ++x )
			{
				std::uint32_t acc[ 4 ]{};
				for ( auto j = 0; j < sy; ++j )
				{
					for ( auto i = 0; i < sx; ++i )
					{
						const auto* p = src.rgba.data( ) + ( static_cast< std::size_t >( y * sy + j ) * src.w + ( x * sx + i ) ) * 4;
						for ( auto c = 0; c < 4; ++c )
						{
							acc[ c ] += p[ c ];
						}
					}
				}

				for ( auto c = 0; c < 4; ++c )
				{
					out.rgba[ ( static_cast< std::size_t >( y ) * w + x ) * 4 + c ] = static_cast< std::uint8_t >( acc[ c ] / static_cast< std::uint32_t >( sx * sy ) );
				}
			}
		}

		return out;
	}

	// Regrava o vtex_c: header/blocos do original, mip 0 novo (LZ4 como o
	// original), fallback 32x32 re-encodado a partir da imagem nova.
	[[nodiscard]] inline std::vector<std::uint8_t> encode_vtex( std::span<const std::uint8_t> original, const vtex_layout& layout, const image& img )
	{
		std::vector<std::uint8_t> out( original.begin( ), original.begin( ) + static_cast< std::ptrdiff_t >( layout.header_size ) );

		const auto blocks = encode_bc7( img );

		if ( layout.fallback && layout.fallback_size == 1024 && img.w >= 32 && img.h >= 32 && layout.fallback + 1024 <= out.size( ) )
		{
			const auto fallback_blocks = encode_bc7( downsample( img, 32, 32 ) );
			std::memcpy( out.data( ) + layout.fallback, fallback_blocks.data( ), 1024 );
		}

		std::vector<std::uint8_t> packed( static_cast< std::size_t >( LZ4_compressBound( static_cast< int >( blocks.size( ) ) ) ) );
		const auto packed_size = LZ4_compress_default( reinterpret_cast< const char* >( blocks.data( ) ), reinterpret_cast< char* >( packed.data( ) ),
			static_cast< int >( blocks.size( ) ), static_cast< int >( packed.size( ) ) );

		const auto use_lz4 = layout.mip_size_slot && packed_size > 0 && static_cast< std::size_t >( packed_size ) < blocks.size( );
		if ( layout.mip_size_slot )
		{
			const std::uint32_t flag = use_lz4 ? 1u : 0u;
			const auto size = static_cast< std::uint32_t >( use_lz4 ? packed_size : blocks.size( ) );
			std::memcpy( out.data( ) + layout.compress_flag, &flag, 4 );
			std::memcpy( out.data( ) + layout.mip_size_slot, &size, 4 );
		}

		if ( use_lz4 )
		{
			out.insert( out.end( ), packed.begin( ), packed.begin( ) + packed_size );
		}
		else
		{
			out.insert( out.end( ), blocks.begin( ), blocks.end( ) );
		}

		return out;
	}

	// ── paleta ───────────────────────────────────────────────────────────────
	struct palette_entry
	{
		std::uint32_t color{}; // sRGB, R no byte baixo
		float weight{};        // fracao de pixels
		lab center{};
	};

	namespace detail {

		struct kmeans_result
		{
			std::vector<lab> centers{};
			std::vector<int> counts{};
			double sse{};
		};

		[[nodiscard]] inline kmeans_result kmeans( const std::vector<lab>& samples, int k )
		{
			kmeans_result r{};
			// init deterministico: farthest-first a partir da amostra mais proxima da media
			lab mean{};
			for ( const auto& s : samples )
			{
				mean.L += s.L; mean.a += s.a; mean.b += s.b;
			}

			const auto n = static_cast< float >( samples.size( ) );
			mean.L /= n; mean.a /= n; mean.b /= n;

			auto first = std::min_element( samples.begin( ), samples.end( ), [ & ]( const lab& x, const lab& y ) { return dist2( x, mean ) < dist2( y, mean ); } );
			r.centers.push_back( *first );

			std::vector<float> nearest( samples.size( ), 1e30f );
			while ( static_cast< int >( r.centers.size( ) ) < k )
			{
				auto best = 0.0f;
				std::size_t best_i = 0;
				for ( std::size_t i = 0; i < samples.size( ); ++i )
				{
					nearest[ i ] = ( std::min )( nearest[ i ], dist2( samples[ i ], r.centers.back( ) ) );
					if ( nearest[ i ] > best )
					{
						best = nearest[ i ];
						best_i = i;
					}
				}

				if ( best <= 1e-6f )
				{
					break;
				}

				r.centers.push_back( samples[ best_i ] );
			}

			const auto kk = r.centers.size( );
			std::vector<int> assign( samples.size( ) );
			for ( auto it = 0; it < 16; ++it )
			{
				std::vector<lab> sum( kk );
				r.counts.assign( kk, 0 );
				r.sse = 0.0;
				for ( std::size_t i = 0; i < samples.size( ); ++i )
				{
					auto best = 0;
					auto best_d = 1e30f;
					for ( std::size_t c = 0; c < kk; ++c )
					{
						const auto d = dist2( samples[ i ], r.centers[ c ] );
						if ( d < best_d )
						{
							best_d = d;
							best = static_cast< int >( c );
						}
					}

					assign[ i ] = best;
					r.counts[ best ]++;
					sum[ best ].L += samples[ i ].L; sum[ best ].a += samples[ i ].a; sum[ best ].b += samples[ i ].b;
					r.sse += best_d;
				}

				for ( std::size_t c = 0; c < kk; ++c )
				{
					if ( r.counts[ c ] )
					{
						r.centers[ c ] = { sum[ c ].L / r.counts[ c ], sum[ c ].a / r.counts[ c ], sum[ c ].b / r.counts[ c ] };
					}
				}
			}

			return r;
		}

	} // namespace detail

	// Quantas cores o skin realmente tem: menor k cujo ganho marginal de SSE cai
	// abaixo de 2% do SSE de k=1; depois funde clusters a menos de 0.06 em OKLab
	// e absorve clusters com menos de 1% dos pixels. Ordena por area.
	[[nodiscard]] inline std::vector<palette_entry> detect_palette( const image& img, int max_k = 8 )
	{
		std::vector<lab> samples;
		const auto step = ( std::max )( 1, ( std::max )( img.w, img.h ) / 128 );
		samples.reserve( static_cast< std::size_t >( ( img.w / step + 1 ) * ( img.h / step + 1 ) ) );
		for ( auto y = 0; y < img.h; y += step )
		{
			for ( auto x = 0; x < img.w; x += step )
			{
				const auto* p = img.rgba.data( ) + ( static_cast< std::size_t >( y ) * img.w + x ) * 4;
				if ( p[ 3 ] < 16 )
				{
					continue;
				}

				samples.push_back( to_oklab( p[ 0 ], p[ 1 ], p[ 2 ] ) );
			}
		}

		if ( samples.empty( ) )
		{
			return {};
		}

		std::vector<detail::kmeans_result> runs;
		for ( auto k = 1; k <= max_k + 1; ++k )
		{
			runs.push_back( detail::kmeans( samples, k ) );
		}

		const auto base = ( std::max )( runs[ 0 ].sse, 1e-9 );
		auto chosen = max_k;
		for ( auto k = 1; k <= max_k; ++k )
		{
			if ( ( runs[ k - 1 ].sse - runs[ k ].sse ) / base < 0.02 )
			{
				chosen = k;
				break;
			}
		}

		auto run = runs[ chosen - 1 ];
		std::vector<palette_entry> out;
		for ( std::size_t c = 0; c < run.centers.size( ); ++c )
		{
			if ( run.counts[ c ] )
			{
				out.push_back( { 0, static_cast< float >( run.counts[ c ] ) / samples.size( ), run.centers[ c ] } );
			}
		}

		// funde vizinhos quase iguais (o usuario veria dois quadradinhos da mesma cor)
		for ( auto merged = true; merged; )
		{
			merged = false;
			for ( std::size_t i = 0; i < out.size( ) && !merged; ++i )
			{
				for ( std::size_t j = i + 1; j < out.size( ) && !merged; ++j )
				{
					const auto tiny = out[ i ].weight < 0.01f || out[ j ].weight < 0.01f;
					if ( dist2( out[ i ].center, out[ j ].center ) < 0.06f * 0.06f || ( tiny && dist2( out[ i ].center, out[ j ].center ) < 0.15f * 0.15f ) )
					{
						const auto wi = out[ i ].weight, wj = out[ j ].weight, ws = wi + wj;
						out[ i ].center = { ( out[ i ].center.L * wi + out[ j ].center.L * wj ) / ws, ( out[ i ].center.a * wi + out[ j ].center.a * wj ) / ws, ( out[ i ].center.b * wi + out[ j ].center.b * wj ) / ws };
						out[ i ].weight = ws;
						out.erase( out.begin( ) + static_cast< std::ptrdiff_t >( j ) );
						merged = true;
					}
				}
			}
		}

		std::sort( out.begin( ), out.end( ), [ ]( const palette_entry& x, const palette_entry& y ) { return x.weight > y.weight; } );
		for ( auto& e : out )
		{
			e.color = pack( e.center );
		}

		return out;
	}

	// Troca a cor de cada cluster pela alvo. Cada pixel e deslocado em OKLab pela
	// media ponderada (gaussiana na distancia aos centros) de (alvo - centro):
	// o detalhe de luminancia/croma do pixel em volta do centro sobrevive, so o
	// "tom" do cluster muda. Clusters sem mudanca nao mexem em nada.
	inline void apply( image& img, const std::vector<palette_entry>& palette, std::span<const std::uint32_t> targets )
	{
		const auto k = ( std::min )( palette.size( ), targets.size( ) );
		if ( !k )
		{
			return;
		}

		std::vector<lab> delta( k );
		auto any = false;
		for ( std::size_t i = 0; i < k; ++i )
		{
			const auto t = to_oklab( targets[ i ] );
			delta[ i ] = { t.L - palette[ i ].center.L, t.a - palette[ i ].center.a, t.b - palette[ i ].center.b };
			any |= ( targets[ i ] & 0xFFFFFF ) != ( palette[ i ].color & 0xFFFFFF );
		}

		if ( !any )
		{
			return;
		}

		auto min_sep = 1e30f;
		for ( std::size_t i = 0; i < k; ++i )
		{
			for ( std::size_t j = i + 1; j < k; ++j )
			{
				min_sep = ( std::min )( min_sep, std::sqrt( dist2( palette[ i ].center, palette[ j ].center ) ) );
			}
		}

		const auto sigma = std::clamp( k > 1 ? 0.35f * min_sep : 0.1f, 0.015f, 0.12f );
		const auto inv = 1.0f / ( 2.0f * sigma * sigma );

		// cache direto por cor RGB: pattern tem poucas cores distintas em
		// relacao aos 4M pixels (cbrt/exp por pixel era ~0.5 s em 2048^2)
		std::vector<std::uint64_t> cache( std::size_t{ 1 } << 18, 0 );

		const auto count = static_cast< std::size_t >( img.w ) * img.h;
		for ( std::size_t i = 0; i < count; ++i )
		{
			auto* p = img.rgba.data( ) + i * 4;
			const auto rgb = static_cast< std::uint32_t >( p[ 0 ] ) | ( static_cast< std::uint32_t >( p[ 1 ] ) << 8 ) | ( static_cast< std::uint32_t >( p[ 2 ] ) << 16 );
			auto& slot = cache[ ( rgb * 2654435761u ) >> 14 ];
			if ( ( slot >> 32 ) == ( rgb | 0x1000000u ) )
			{
				const auto out = static_cast< std::uint32_t >( slot );
				p[ 0 ] = static_cast< std::uint8_t >( out & 0xFF );
				p[ 1 ] = static_cast< std::uint8_t >( ( out >> 8 ) & 0xFF );
				p[ 2 ] = static_cast< std::uint8_t >( ( out >> 16 ) & 0xFF );
				continue;
			}

			const auto c = to_oklab( p[ 0 ], p[ 1 ], p[ 2 ] );

			float w[ 8 ]{};
			auto min_d = 1e30f;
			float d[ 8 ];
			for ( std::size_t j = 0; j < k; ++j )
			{
				d[ j ] = dist2( c, palette[ j ].center );
				min_d = ( std::min )( min_d, d[ j ] );
			}

			auto sum = 0.0f;
			for ( std::size_t j = 0; j < k; ++j )
			{
				// relativo ao mais proximo: pixel longe de tudo segue o cluster mais proximo
				w[ j ] = std::exp( -( d[ j ] - min_d ) * inv );
				sum += w[ j ];
			}

			lab n = c;
			for ( std::size_t j = 0; j < k; ++j )
			{
				const auto f = w[ j ] / sum;
				n.L += delta[ j ].L * f;
				n.a += delta[ j ].a * f;
				n.b += delta[ j ].b * f;
			}

			n.L = std::clamp( n.L, 0.0f, 1.0f );
			from_oklab( n, p[ 0 ], p[ 1 ], p[ 2 ] );
			slot = ( static_cast< std::uint64_t >( rgb | 0x1000000u ) << 32 )
				| ( static_cast< std::uint64_t >( p[ 0 ] ) | ( static_cast< std::uint64_t >( p[ 1 ] ) << 8 ) | ( static_cast< std::uint64_t >( p[ 2 ] ) << 16 ) );
		}
	}

	// FNV-1a do conjunto alvo: identidade do arquivo gerado (cache do composite
	// muda junto com a cor).
	[[nodiscard]] inline std::uint64_t palette_hash( std::span<const std::uint32_t> targets, std::uint64_t seed )
	{
		auto h = 1469598103934665603ull ^ seed;
		for ( const auto t : targets )
		{
			for ( auto s = 0; s < 32; s += 8 )
			{
				h ^= ( t >> s ) & 0xFF;
				h *= 1099511628211ull;
			}
		}

		return h;
	}

} // namespace features::changer::recolor
