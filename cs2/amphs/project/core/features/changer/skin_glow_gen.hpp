#pragma once

// Material blade glow: rebuilds the per-knife UV textures from the compact fields embedded in
// skin_glow_pack.hpp and wraps them in a vtex_c (template header + raw I8 mip chain).
//
// Engine-free and header-only: the same code runs in the DLL (skin_glow.cpp, on a threadpool
// worker) and in the offline test (tests/skin_glow_gen_test.cpp), which compares the result with
// the reference dump of tools/skinfx/blade_glow.py. finalize() here and finalize() in the python
// MUST stay in sync (same formulas, same float32 order of operations).
// No C++ exceptions (manual-mapped DLL): vectors are sized up front, failures return false.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include <external/lz4/lz4.h>
#include <core/features/changer/skin_glow_pack.hpp>

namespace features::changer::skin_glow_gen {

	namespace pack = skin_glow_pack;

	// per-knife textures, in this order (file amphs_glow_<knife>_<name>.vtex_c)
	inline constexpr const char* k_knife_tex[ ]{ "cov", "grad", "base", "edge", "thin", "rim", "scan" };
	inline constexpr int k_knife_tex_count{ 7 };
	// shared textures (amphs_glow_<name>.vtex_c), order of pack::k_shared
	inline constexpr const char* k_shared_tex[ ]{ "noise", "arcs", "frost", "stripe" };
	inline constexpr int k_shared_tex_count{ 4 };
	inline constexpr int k_shared_size{ 256 };

	using bytes = std::vector<std::uint8_t>;

	// LZ4 block -> bytes, then undo the row delta filter (width = row length) when asked
	[[nodiscard]] inline bool unpack( const pack::chunk& c, int width, bool delta, bytes& out )
	{
		if ( c.offset + c.packed > sizeof( pack::k_blob ) || !c.size || c.size > 4u * 1024u * 1024u )
		{
			return false;
		}
		out.assign( c.size, 0 );
		const auto n = LZ4_decompress_safe( reinterpret_cast< const char* >( pack::k_blob + c.offset ), reinterpret_cast< char* >( out.data( ) ),
			static_cast< int >( c.packed ), static_cast< int >( c.size ) );
		if ( n != static_cast< int >( c.size ) )
		{
			return false;
		}
		if ( delta )
		{
			if ( width <= 0 || c.size % static_cast< std::uint32_t >( width ) )
			{
				return false;
			}
			for ( std::size_t row = 0; row < c.size; row += static_cast< std::size_t >( width ) )
			{
				for ( int x = 1; x < width; ++x )
				{
					out[ row + x ] = static_cast< std::uint8_t >( out[ row + x ] + out[ row + x - 1 ] );
				}
			}
		}
		return true;
	}

	namespace detail {

		[[nodiscard]] inline std::uint8_t q8( float v )
		{
			return static_cast< std::uint8_t >( std::clamp( std::floor( v * 255.0f + 0.5f ), 0.0f, 255.0f ) );
		}

		[[nodiscard]] inline float clamp01( float v ) { return std::clamp( v, 0.0f, 1.0f ); }

		// n -> n*factor bilinear at texel centres, clamped edges: rows first, then columns
		// (python upsample(): rows = a[i0]*(1-w) + a[i1]*w, then the same along x)
		inline void upsample( const bytes& src, int n, int factor, std::vector<float>& out )
		{
			const auto m = n * factor;
			std::vector<int> i0( m ), i1( m );
			std::vector<float> w( m );
			for ( auto i = 0; i < m; ++i )
			{
				const auto s = ( static_cast< float >( i ) + 0.5f ) / static_cast< float >( factor ) - 0.5f;
				const auto fl = std::floor( s );
				i0[ i ] = std::clamp( static_cast< int >( fl ), 0, n - 1 );
				i1[ i ] = std::clamp( static_cast< int >( fl ) + 1, 0, n - 1 );
				w[ i ] = s - fl;
			}
			std::vector<float> rows( static_cast< std::size_t >( m ) * n );
			for ( auto y = 0; y < m; ++y )
			{
				for ( auto x = 0; x < n; ++x )
				{
					const auto a = static_cast< float >( src[ static_cast< std::size_t >( i0[ y ] ) * n + x ] ) / 255.0f;
					const auto b = static_cast< float >( src[ static_cast< std::size_t >( i1[ y ] ) * n + x ] ) / 255.0f;
					rows[ static_cast< std::size_t >( y ) * n + x ] = a * ( 1.0f - w[ y ] ) + b * w[ y ];
				}
			}
			out.assign( static_cast< std::size_t >( m ) * m, 0.0f );
			for ( auto y = 0; y < m; ++y )
			{
				const auto* r = rows.data( ) + static_cast< std::size_t >( y ) * n;
				for ( auto x = 0; x < m; ++x )
				{
					out[ static_cast< std::size_t >( y ) * m + x ] = r[ i0[ x ] ] * ( 1.0f - w[ x ] ) + r[ i1[ x ] ] * w[ x ];
				}
			}
		}

		[[nodiscard]] inline float lattice( std::int64_t ix, std::int64_t iy, int cells, std::uint32_t seed )
		{
			const auto x = static_cast< std::uint32_t >( ( ( ix % cells ) + cells ) % cells );
			const auto y = static_cast< std::uint32_t >( ( ( iy % cells ) + cells ) % cells );
			auto v = ( x * 0x8DA6B343u ) ^ ( y * 0xD8163841u ) ^ ( seed * 0xCB1AB31Fu );
			v ^= v >> 13;
			v *= 0x85EBCA6Bu;
			v ^= v >> 16;
			return static_cast< float >( v & 0xFFFFu ) / 65535.0f;
		}

		// tileable value noise (python hash_noise)
		inline void hash_noise( int size, int cells, std::uint32_t seed, std::vector<float>& out )
		{
			std::vector<std::int64_t> xi( size );
			std::vector<float> fx( size );
			for ( auto i = 0; i < size; ++i )
			{
				const auto x = ( static_cast< float >( i ) + 0.5f ) * static_cast< float >( cells ) / static_cast< float >( size );
				const auto fl = std::floor( x );
				xi[ i ] = static_cast< std::int64_t >( fl );
				auto f = x - fl;
				fx[ i ] = f * f * ( 3.0f - 2.0f * f );
			}
			out.assign( static_cast< std::size_t >( size ) * size, 0.0f );
			for ( auto y = 0; y < size; ++y )
			{
				for ( auto x = 0; x < size; ++x )
				{
					const auto a = lattice( xi[ x ], xi[ y ], cells, seed );
					const auto b = lattice( xi[ x ] + 1, xi[ y ], cells, seed );
					const auto c = lattice( xi[ x ], xi[ y ] + 1, cells, seed );
					const auto d = lattice( xi[ x ] + 1, xi[ y ] + 1, cells, seed );
					const auto FX = fx[ x ], FY = fx[ y ];
					out[ static_cast< std::size_t >( y ) * size + x ] = ( a * ( 1.0f - FX ) + b * FX ) * ( 1.0f - FY ) + ( c * ( 1.0f - FX ) + d * FX ) * FY;
				}
			}
		}

		// scan stripe f(n.uv): sharp band + soft tail (python stripe())
		[[nodiscard]] inline float stripe( float u, float v, int nu, int nv )
		{
			auto ph = static_cast< float >( nu ) * u + static_cast< float >( nv ) * v;
			ph = ph - std::floor( ph );
			const auto band = std::pow( clamp01( 1.0f - std::fabs( ph - 0.5f ) / 0.09f ), 1.5f );
			const auto tail = ph < 0.5f ? clamp01( ( ph - 0.18f ) / 0.32f ) * 0.35f : 0.0f;
			return std::max( band, tail );
		}

	} // namespace detail

	// compact fields of one knife -> the 7 textures (k_knife_tex order), size^2 u8 each
	[[nodiscard]] inline bool build_knife( const pack::knife& k, std::array<bytes, k_knife_tex_count>& out )
	{
		constexpr auto S = pack::k_size;
		bytes cov8, t8, e8;
		if ( !unpack( k.cov, S, true, cov8 ) || cov8.size( ) != static_cast< std::size_t >( S ) * S
			|| !unpack( k.t, pack::k_low_t, true, t8 ) || t8.size( ) != static_cast< std::size_t >( pack::k_low_t ) * pack::k_low_t
			|| !unpack( k.e, pack::k_low_e, true, e8 ) || e8.size( ) != static_cast< std::size_t >( pack::k_low_e ) * pack::k_low_e )
		{
			return false;
		}

		std::vector<float> t, e, n1, n2, n3;
		detail::upsample( t8, pack::k_low_t, S / pack::k_low_t, t );
		detail::upsample( e8, pack::k_low_e, S / pack::k_low_e, e );
		detail::hash_noise( S, 24, 1, n1 );
		detail::hash_noise( S, 48, 2, n2 );
		detail::hash_noise( S, 96, 3, n3 );

		for ( auto& o : out )
		{
			o.assign( static_cast< std::size_t >( S ) * S, 0 );
		}

		const auto L = k.length;
		for ( auto y = 0; y < S; ++y )
		{
			for ( auto x = 0; x < S; ++x )
			{
				const auto i = static_cast< std::size_t >( y ) * S + x;
				const auto cov = static_cast< float >( cov8[ i ] ) / 255.0f;
				const auto tv = t[ i ];
				const auto ev = e[ i ] * pack::k_e_range;
				const auto jn = n1[ i ] * 0.5f + n2[ i ] * 0.3f + n3[ i ] * 0.2f;
				const auto j = detail::clamp01( ( jn - 0.25f ) / 0.5f );
				const auto f = detail::clamp01( ( tv * L - 0.15f ) / 0.55f );

				const auto grad = cov * ( 0.06f + 0.94f * std::pow( detail::clamp01( tv ), 1.6f ) );
				const auto base = cov * std::pow( detail::clamp01( 1.0f - tv ), 1.3f );
				const auto edge = cov * std::exp( -ev / 0.10f ) * ( 0.25f + 0.75f * f );
				const auto thin = cov * std::exp( -std::pow( ev / 0.035f, 1.5f ) ) * f;
				const auto w = 0.05f + 0.20f * std::pow( j, 1.5f );
				const auto rim = std::max( std::pow( detail::clamp01( 1.0f - ev / w ), 0.6f ), std::exp( -ev / 0.03f ) ) * cov * ( 0.2f + 0.8f * f );
				const auto scan = detail::stripe( ( static_cast< float >( x ) + 0.5f ) / static_cast< float >( S ),
					( static_cast< float >( y ) + 0.5f ) / static_cast< float >( S ), k.scan_n[ 0 ], k.scan_n[ 1 ] );

				out[ 0 ][ i ] = detail::q8( cov );
				out[ 1 ][ i ] = detail::q8( grad );
				out[ 2 ][ i ] = detail::q8( base );
				out[ 3 ][ i ] = detail::q8( edge );
				out[ 4 ][ i ] = detail::q8( thin );
				out[ 5 ][ i ] = detail::q8( rim );
				out[ 6 ][ i ] = detail::q8( scan );
			}
		}
		return true;
	}

	[[nodiscard]] inline bool build_shared( int index, bytes& out )
	{
		if ( index < 0 || index >= k_shared_tex_count )
		{
			return false;
		}
		return unpack( pack::k_shared[ index ], k_shared_size, true, out ) && out.size( ) == static_cast< std::size_t >( k_shared_size ) * k_shared_size;
	}

	// vtex_c = template header (resourcecompiler output of a raw I8 texture of the same size)
	// + mip chain smallest first (1x1 ... size^2), box filtered with rounding like the compiler
	[[nodiscard]] inline bool make_vtex( const bytes& pixels, int size, bytes& file )
	{
		const auto& hc = size == 512 ? pack::k_header_512 : pack::k_header_256;
		if ( ( size != 512 && size != 256 ) || pixels.size( ) != static_cast< std::size_t >( size ) * size )
		{
			return false;
		}
		bytes header;
		if ( !unpack( hc, 0, false, header ) )
		{
			return false;
		}

		std::vector<bytes> mips;
		mips.push_back( pixels );
		for ( auto n = size; n > 1; n /= 2 )
		{
			const auto& src = mips.back( );
			const auto h = n / 2;
			bytes dst( static_cast< std::size_t >( h ) * h );
			for ( auto y = 0; y < h; ++y )
			{
				for ( auto x = 0; x < h; ++x )
				{
					const auto i = static_cast< std::size_t >( 2 * y ) * n + 2 * x;
					const auto sum = static_cast< unsigned >( src[ i ] ) + src[ i + 1 ] + src[ i + n ] + src[ i + n + 1 ];
					dst[ static_cast< std::size_t >( y ) * h + x ] = static_cast< std::uint8_t >( ( sum + 2u ) / 4u );
				}
			}
			mips.push_back( std::move( dst ) );
		}

		// the template carries a 32x32 "fallback bits" copy of ITS pixels (random noise, shown while
		// the texture streams in): overwrite it with our 32x32 mip. Resource header: u32 size,
		// u16 hdr version, u16 version, u32 block offset (from +8), u32 block count; block = 'DATA',
		// u32 offset (from +4 of the entry), u32 size. VTEX: +32 u32 extra offset (from +32), +36 count;
		// extra entry = u32 type (1 = fallback bits), u32 offset (from +4), u32 size.
		{
			const auto rd = [ &header ]( std::size_t at ) -> std::uint32_t
			{
				std::uint32_t v{};
				if ( at + 4 <= header.size( ) ) std::memcpy( &v, header.data( ) + at, 4 );
				return v;
			};
			const auto block_off = rd( 8 ), block_count = rd( 12 );
			for ( std::uint32_t b = 0; b < block_count && b < 8; ++b )
			{
				const auto entry = 8u + block_off + b * 12u;
				if ( entry + 12 > header.size( ) || std::memcmp( header.data( ) + entry, "DATA", 4 ) != 0 ) continue;
				const auto data = entry + 4u + rd( entry + 4 );
				const auto extra = data + 32u + rd( data + 32 );
				const auto extra_count = rd( data + 36 );
				for ( std::uint32_t e = 0; e < extra_count && e < 8; ++e )
				{
					const auto ex = extra + e * 12u;
					if ( rd( ex ) != 1 || rd( ex + 8 ) != 32u * 32u ) continue;
					const auto at = ex + 4u + rd( ex + 4 );
					for ( const auto& m : mips )
					{
						if ( m.size( ) == 32u * 32u && at + m.size( ) <= header.size( ) )
						{
							std::memcpy( header.data( ) + at, m.data( ), m.size( ) );
						}
					}
				}
			}
		}

		std::size_t total = header.size( );
		for ( const auto& m : mips )
		{
			total += m.size( );
		}
		file.clear( );
		file.reserve( total );
		file.insert( file.end( ), header.begin( ), header.end( ) );
		for ( auto it = mips.rbegin( ); it != mips.rend( ); ++it )
		{
			file.insert( file.end( ), it->begin( ), it->end( ) );
		}
		return true;
	}

} // namespace features::changer::skin_glow_gen
