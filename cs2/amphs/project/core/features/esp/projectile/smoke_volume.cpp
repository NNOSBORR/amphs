#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/diag.hpp>
#include <protection/game_addresses.hpp>
#include <protection/patterns.hpp>
#include "../smoke_volume.hpp"

namespace features::esp::smoke_volume {

	namespace {

		// Morton 3D padrao (x no bit 0, y no 1, z no 2), 5 bits por eixo.
		[[nodiscard]] std::uint32_t spread( std::uint32_t v )
		{
			v &= 0x3FF;
			v = ( v | ( v << 16 ) ) & 0x30000FF;
			v = ( v | ( v << 8 ) ) & 0x300F00F;
			v = ( v | ( v << 4 ) ) & 0x30C30C3;
			return ( v | ( v << 2 ) ) & 0x9249249;
		}
		[[nodiscard]] std::uint32_t morton( int x, int y, int z )
		{
			return spread( static_cast< std::uint32_t >( x ) ) | ( spread( static_cast< std::uint32_t >( y ) ) << 1 ) | ( spread( static_cast< std::uint32_t >( z ) ) << 2 );
		}

		[[nodiscard]] bool user_pointer( std::uintptr_t p )
		{
			return p >= 0x10000 && p < 0x7FFFFFFF0000ull;
		}

		// base das celulas do frame atual; 0 = smoke sem volume (ainda nao abriu)
		[[nodiscard]] std::uintptr_t cell_base( std::uintptr_t smoke, math::vector3* center )
		{
			const auto& l = get_layout( );
			if ( !smoke || !l.valid( ) )
				return 0;
			const auto volume = smoke + l.volume;
			const auto data = memory::safe_read<std::uintptr_t>( volume + l.data ).value_or( 0 );
			const auto frame = memory::safe_read<std::uint32_t>( volume + l.frame ).value_or( 0xFFFFFFFF );
			if ( !user_pointer( data ) || frame > 0x400 )
				return 0;
			if ( center )
			{
				const auto c = memory::safe_read<math::vector3>( volume + 0xE8 );
				if ( !c || !std::isfinite( c->x ) || !std::isfinite( c->y ) || !std::isfinite( c->z ) || std::fabs( c->x ) > 65536.0f )
					return 0;
				*center = *c;
			}
			return data + l.cells + ( static_cast< std::uintptr_t >( frame ) << 19 );
		}

		[[nodiscard]] float density( std::uintptr_t base, int x, int y, int z )
		{
			const auto v = memory::safe_read<float>( base + 16ull * morton( x, y, z ) ).value_or( 0.0f );
			return std::isfinite( v ) ? v : 0.0f;
		}

		// camadas olhadas por coluna: do chao (abaixo do centro) ate ~100 u acima
		constexpr int k_z_low{ 10 };
		constexpr int k_z_high{ 21 };

	} // namespace

	const layout& get_layout( )
	{
		static layout cached{};
		static bool resolved{};
		if ( resolved )
			return cached;
		resolved = true;

		const auto vol = PATTERN( patterns::smoke_volume_offset );
		const auto df = PATTERN( patterns::smoke_volume_data_frame );
		const auto cells = PATTERN( patterns::smoke_volume_cells );
		if ( vol )
			cached.volume = memory::safe_read<std::uint32_t>( vol + 12 ).value_or( 0 );
		if ( df )
		{
			cached.data = memory::safe_read<std::uint8_t>( df + 7 ).value_or( 0 );
			cached.frame = memory::safe_read<std::uint32_t>( df + 45 ).value_or( 0 );
		}
		if ( cells )
			cached.cells = memory::safe_read<std::uint32_t>( cells + 50 ).value_or( 0 );
		// offsets absurdos = assinatura casou no lugar errado
		if ( cached.volume > 0x10000 || cached.frame > 0x1000 || cached.cells > 0x100000 )
			cached = {};
		diag::writef( cached.valid( ) ? diag::level::info : diag::level::error,
			"[smoke volume] layout volume %#x data %#x frame %#x cells %#x%s",
			cached.volume, cached.data, cached.frame, cached.cells, cached.valid( ) ? "" : " - smoke radius cai no circulo estimado" );
		return cached;
	}

	bool read( std::uintptr_t smoke, footprint& out )
	{
		out.valid = false;
		const auto base = cell_base( smoke, &out.center );
		if ( !base )
			return false;

		auto any{ false };
		for ( auto y = 0; y < k_grid; ++y )
		{
			for ( auto x = 0; x < k_grid; ++x )
			{
				auto best{ 0.0f };
				std::int8_t low{ -1 };
				for ( auto z = k_z_low; z <= k_z_high; ++z )
				{
					const auto d = density( base, x, y, z );
					if ( d >= k_dense && low < 0 )
						low = static_cast< std::int8_t >( z );
					best = std::max( best, d );
				}
				out.density[ y * k_grid + x ] = best;
				out.low_z[ y * k_grid + x ] = low;
				any |= best >= k_dense;
			}
		}
		out.valid = any;
		return any;
	}

	bool contains( std::uintptr_t smoke, const math::vector3& p )
	{
		math::vector3 center{};
		const auto base = cell_base( smoke, &center );
		if ( !base )
			return false;
		const auto x = static_cast< int >( std::floor( ( p.x - center.x ) / k_cell + 16.0f ) );
		const auto y = static_cast< int >( std::floor( ( p.y - center.y ) / k_cell + 16.0f ) );
		const auto z = static_cast< int >( std::floor( ( p.z - center.z ) / k_cell + 16.0f ) );
		if ( x < 0 || y < 0 || x >= k_grid || y >= k_grid )
			return false;
		// a camada do ponto e a de cima (fogo/granada encostados no chao)
		for ( auto dz = 0; dz <= 1; ++dz )
		{
			const auto zz = z + dz;
			if ( zz >= 0 && zz < k_grid && density( base, x, y, zz ) >= k_dense )
				return true;
		}
		return false;
	}

	contour march( const footprint& fp, float iso )
	{
		contour out{};
		if ( !fp.valid )
			return out;

		using fire_contour::point;
		// nos = centros das celulas (em indice de grade); borda de fora vale 0
		const auto node = [ & ]( int x, int y ) { return point{ static_cast< float >( x ), static_cast< float >( y ), 0.0f }; };
		const auto cut = [ & ]( int x0, int y0, int x1, int y1 )
			{
				const auto a = fp.at( x0, y0 ), b = fp.at( x1, y1 );
				const auto t = std::clamp( std::fabs( b - a ) > 1e-4f ? ( iso - a ) / ( b - a ) : 0.5f, 0.0f, 1.0f );
				return fire_contour::mix( node( x0, y0 ), node( x1, y1 ), t );
			};

		for ( auto y = -1; y < k_grid; ++y )
		{
			for ( auto x = -1; x < k_grid; ++x )
			{
				// cantos em volta do quadrado: 0 (x,y) 1 (x+1,y) 2 (x+1,y+1) 3 (x,y+1)
				const std::array<std::pair<int, int>, 4> c{ { { x, y }, { x + 1, y }, { x + 1, y + 1 }, { x, y + 1 } } };
				std::array<bool, 4> in{};
				auto mask{ 0 };
				for ( auto i = 0; i < 4; ++i )
				{
					in[ i ] = fp.at( c[ i ].first, c[ i ].second ) >= iso;
					mask |= in[ i ] << i;
				}
				if ( mask == 0 )
					continue;

				// poligono: anda pelos 4 lados, cantos dentro + cortes
				auto& poly = out.fill.emplace_back( );
				std::array<point, 4> crossing{};
				std::array<bool, 4> crosses{};
				for ( auto i = 0; i < 4; ++i )
				{
					const auto j = ( i + 1 ) & 3;
					if ( in[ i ] )
						poly.push_back( node( c[ i ].first, c[ i ].second ) );
					if ( in[ i ] != in[ j ] )
					{
						crosses[ i ] = true;
						crossing[ i ] = cut( c[ i ].first, c[ i ].second, c[ j ].first, c[ j ].second );
						poly.push_back( crossing[ i ] );
					}
				}
				if ( poly.size( ) < 3 )
					out.fill.pop_back( );

				// contorno: liga os cortes em pares; sela ligada (fumaca conecta)
				std::array<int, 4> edges{};
				auto n{ 0 };
				for ( auto i = 0; i < 4; ++i )
					if ( crosses[ i ] )
						edges[ n++ ] = i;
				if ( n == 2 )
				{
					out.outline.push_back( { crossing[ edges[ 0 ] ], crossing[ edges[ 1 ] ] } );
				}
				else if ( n == 4 )
				{
					// sela: cantos 0 e 2 dentro -> cortes 0-1 e 2-3 ligam por fora dos cantos de fora
					if ( in[ 0 ] )
					{
						out.outline.push_back( { crossing[ 0 ], crossing[ 1 ] } );
						out.outline.push_back( { crossing[ 2 ], crossing[ 3 ] } );
					}
					else
					{
						out.outline.push_back( { crossing[ 3 ], crossing[ 0 ] } );
						out.outline.push_back( { crossing[ 1 ], crossing[ 2 ] } );
					}
				}
			}
		}
		return out;
	}

} // namespace features::esp::smoke_volume
