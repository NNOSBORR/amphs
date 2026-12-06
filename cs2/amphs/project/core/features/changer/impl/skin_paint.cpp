#include <pch/pch.hpp>
#include <core/features/changer/skin_paint.hpp>

#include <external/lz4/lz4.h>

#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

// Arquivo da camada: cabecalho fixo + RGBA em LZ4. Formato proprio (nao PNG)
// pra nao depender de encoder: quem le e escreve e so este arquivo.

namespace features::changer::skin_paint {
	namespace {
		constexpr std::uint32_t k_magic{ 0x544E5041u }; // "APNT"
		constexpr std::uint32_t k_version{ 1 };
		constexpr std::size_t k_pixels{ static_cast< std::size_t >( k_size ) * k_size * 4 };

		struct file_header
		{
			std::uint32_t magic{};
			std::uint32_t version{};
			std::uint32_t w{};
			std::uint32_t h{};
			std::uint32_t revision{};
			std::uint32_t packed{};
		};

		std::mutex g_mutex{};
		std::unordered_map<std::uint64_t, std::uint32_t> g_revisions{};
		std::unordered_map<int, std::uint32_t> g_kit_stamps{};
		bool g_scanned{};

		[[nodiscard]] std::uint64_t key_of( std::int16_t def, int paint_kit )
		{
			return ( static_cast< std::uint64_t >( static_cast< std::uint16_t >( def ) ) << 32 ) | static_cast< std::uint32_t >( paint_kit );
		}

		[[nodiscard]] std::filesystem::path folder( )
		{
			wchar_t buf[ MAX_PATH ]{};
			const auto n = GetEnvironmentVariableW( L"APPDATA", buf, MAX_PATH );
			if ( !n || n >= MAX_PATH ) return {};
			return std::filesystem::path{ buf } / L"amphs.club" / L"paints";
		}

		[[nodiscard]] std::filesystem::path path_of( std::int16_t def, int paint_kit )
		{
			const auto dir = folder( );
			if ( dir.empty( ) ) return {};
			wchar_t name[ 48 ]{};
			std::swprintf( name, std::size( name ), L"p%d_%d.apnt", static_cast< int >( def ), paint_kit );
			return dir / name;
		}

		[[nodiscard]] bool valid( const file_header& h )
		{
			return h.magic == k_magic && h.version == k_version && h.w == static_cast< std::uint32_t >( k_size )
				&& h.h == static_cast< std::uint32_t >( k_size ) && h.revision != 0 && h.packed > 0 && h.packed <= k_pixels + 65536;
		}

		// uma vez: le so o cabecalho de cada arquivo da pasta. g_mutex travado.
		void ensure_scanned( )
		{
			if ( std::exchange( g_scanned, true ) ) return;

			const auto dir = folder( );
			std::error_code error;
			if ( dir.empty( ) || !std::filesystem::is_directory( dir, error ) ) return;

			for ( std::filesystem::directory_iterator it{ dir, error }, end{}; !error && it != end; it.increment( error ) )
			{
				const auto& path = it->path( );
				int def{}, kit{};
				// a extensao e conferida a parte: o swscanf ja devolve 2 antes de chegar nela
				// (e o ".apnt.tmp" de um save interrompido casaria)
				if ( path.extension( ) != L".apnt" ) continue;
				if ( std::swscanf( path.filename( ).c_str( ), L"p%d_%d", &def, &kit ) != 2 || def <= 0 || def > 32767 || kit <= 0 ) continue;

				std::ifstream in{ path, std::ios::binary };
				file_header header{};
				in.read( reinterpret_cast< char* >( &header ), sizeof( header ) );
				if ( in.gcount( ) != static_cast< std::streamsize >( sizeof( header ) ) || !valid( header ) ) continue;

				g_revisions[ key_of( static_cast< std::int16_t >( def ), kit ) ] = header.revision;
			}
		}

		[[nodiscard]] std::uint32_t content_revision( const std::vector<std::uint8_t>& rgba )
		{
			std::uint32_t hash{ 0x811C9DC5u };
			for ( const auto byte : rgba ) hash = ( hash ^ byte ) * 0x01000193u;
			return hash ? hash : 1u;
		}
	} // namespace

	std::uint32_t revision( std::int16_t def, int paint_kit )
	{
		if ( def <= 0 || paint_kit <= 0 ) return 0;

		std::lock_guard lock{ g_mutex };
		ensure_scanned( );
		const auto it = g_revisions.find( key_of( def, paint_kit ) );
		return it != g_revisions.end( ) ? it->second : 0u;
	}

	bool load( std::int16_t def, int paint_kit, recolor::image& out )
	{
		const auto path = path_of( def, paint_kit );
		if ( path.empty( ) ) return false;

		std::ifstream in{ path, std::ios::binary };
		file_header header{};
		in.read( reinterpret_cast< char* >( &header ), sizeof( header ) );
		if ( in.gcount( ) != static_cast< std::streamsize >( sizeof( header ) ) || !valid( header ) ) return false;

		std::vector<char> packed( header.packed );
		in.read( packed.data( ), static_cast< std::streamsize >( packed.size( ) ) );
		if ( in.gcount( ) != static_cast< std::streamsize >( packed.size( ) ) ) return false;

		out.w = k_size;
		out.h = k_size;
		out.rgba.assign( k_pixels, 0 );
		const auto got = LZ4_decompress_safe( packed.data( ), reinterpret_cast< char* >( out.rgba.data( ) ),
			static_cast< int >( packed.size( ) ), static_cast< int >( k_pixels ) );
		return got == static_cast< int >( k_pixels );
	}

	bool remove( std::int16_t def, int paint_kit )
	{
		const auto path = path_of( def, paint_kit );
		std::error_code error;
		if ( !path.empty( ) ) std::filesystem::remove( path, error );

		std::lock_guard lock{ g_mutex };
		ensure_scanned( );
		++g_kit_stamps[ paint_kit ];
		return g_revisions.erase( key_of( def, paint_kit ) ) > 0;
	}

	std::uint32_t kit_stamp( int paint_kit )
	{
		std::lock_guard lock{ g_mutex };
		const auto it = g_kit_stamps.find( paint_kit );
		return it != g_kit_stamps.end( ) ? it->second : 0u;
	}

	bool save( std::int16_t def, int paint_kit, const recolor::image& layer )
	{
		if ( def <= 0 || paint_kit <= 0 || layer.w != k_size || layer.h != k_size || layer.rgba.size( ) != k_pixels ) return false;

		auto any{ false };
		for ( std::size_t i = 3; i < k_pixels && !any; i += 4 ) any = layer.rgba[ i ] != 0;
		if ( !any )
		{
			remove( def, paint_kit );
			return true;
		}

		const auto path = path_of( def, paint_kit );
		if ( path.empty( ) ) return false;

		std::vector<char> packed( static_cast< std::size_t >( LZ4_compressBound( static_cast< int >( k_pixels ) ) ) );
		const auto size = LZ4_compress_default( reinterpret_cast< const char* >( layer.rgba.data( ) ), packed.data( ),
			static_cast< int >( k_pixels ), static_cast< int >( packed.size( ) ) );
		if ( size <= 0 ) return false;

		file_header header{ k_magic, k_version, static_cast< std::uint32_t >( k_size ), static_cast< std::uint32_t >( k_size ),
			content_revision( layer.rgba ), static_cast< std::uint32_t >( size ) };

		std::error_code error;
		std::filesystem::create_directories( path.parent_path( ), error );

		// grava ao lado e troca: o worker do gerador pode estar lendo o antigo
		auto temp = path;
		temp += L".tmp";
		{
			std::ofstream out{ temp, std::ios::binary | std::ios::trunc };
			out.write( reinterpret_cast< const char* >( &header ), sizeof( header ) );
			out.write( packed.data( ), size );
			out.close( );
			if ( out.fail( ) )
			{
				std::filesystem::remove( temp, error );
				return false;
			}
		}
		std::filesystem::rename( temp, path, error );
		if ( error )
		{
			std::filesystem::remove( temp, error );
			return false;
		}

		std::lock_guard lock{ g_mutex };
		ensure_scanned( );
		g_revisions[ key_of( def, paint_kit ) ] = header.revision;
		++g_kit_stamps[ paint_kit ];
		return true;
	}

	bool blend_onto( std::int16_t def, int paint_kit, recolor::image& img )
	{
		recolor::image layer{};
		if ( img.w <= 0 || img.h <= 0 || img.rgba.size( ) != static_cast< std::size_t >( img.w ) * img.h * 4 || !load( def, paint_kit, layer ) ) return false;

		// linhas da camada com alguma cobertura: o resto da imagem nem e visitado
		std::vector<std::uint8_t> row_used( static_cast< std::size_t >( k_size ) );
		for ( auto y = 0; y < k_size; ++y )
		{
			const auto* row = layer.rgba.data( ) + static_cast< std::size_t >( y ) * k_size * 4;
			for ( auto x = 0; x < k_size; ++x )
			{
				if ( row[ x * 4 + 3 ] ) { row_used[ static_cast< std::size_t >( y ) ] = 1; break; }
			}
		}

		const auto fx = static_cast< float >( k_size ) / static_cast< float >( img.w );
		const auto fy = static_cast< float >( k_size ) / static_cast< float >( img.h );

		for ( auto y = 0; y < img.h; ++y )
		{
			const auto v = std::clamp( ( static_cast< float >( y ) + 0.5f ) * fy - 0.5f, 0.0f, static_cast< float >( k_size - 1 ) );
			const auto y0 = static_cast< int >( v );
			const auto y1 = std::min( y0 + 1, k_size - 1 );
			if ( !row_used[ static_cast< std::size_t >( y0 ) ] && !row_used[ static_cast< std::size_t >( y1 ) ] ) continue;

			const auto wy = v - static_cast< float >( y0 );
			const auto* r0 = layer.rgba.data( ) + static_cast< std::size_t >( y0 ) * k_size * 4;
			const auto* r1 = layer.rgba.data( ) + static_cast< std::size_t >( y1 ) * k_size * 4;
			auto* dst = img.rgba.data( ) + static_cast< std::size_t >( y ) * img.w * 4;

			for ( auto x = 0; x < img.w; ++x, dst += 4 )
			{
				const auto u = std::clamp( ( static_cast< float >( x ) + 0.5f ) * fx - 0.5f, 0.0f, static_cast< float >( k_size - 1 ) );
				const auto x0 = static_cast< int >( u );
				const auto x1 = std::min( x0 + 1, k_size - 1 );
				const std::uint8_t* tap[ 4 ]{ r0 + x0 * 4, r0 + x1 * 4, r1 + x0 * 4, r1 + x1 * 4 };
				if ( !( tap[ 0 ][ 3 ] | tap[ 1 ][ 3 ] | tap[ 2 ][ 3 ] | tap[ 3 ][ 3 ] ) ) continue;

				const auto wx = u - static_cast< float >( x0 );
				const float weight[ 4 ]{ ( 1.0f - wx ) * ( 1.0f - wy ), wx * ( 1.0f - wy ), ( 1.0f - wx ) * wy, wx * wy };

				// interpola com a cor multiplicada pelo alpha: texel transparente nao
				// puxa a borda do traco pra preto
				float pr{}, pg{}, pb{}, pa{};
				for ( auto i = 0; i < 4; ++i )
				{
					const auto a = static_cast< float >( tap[ i ][ 3 ] ) * ( 1.0f / 255.0f ) * weight[ i ];
					pr += static_cast< float >( tap[ i ][ 0 ] ) * a;
					pg += static_cast< float >( tap[ i ][ 1 ] ) * a;
					pb += static_cast< float >( tap[ i ][ 2 ] ) * a;
					pa += a;
				}

				const auto keep = 1.0f - std::min( pa, 1.0f );
				dst[ 0 ] = static_cast< std::uint8_t >( std::clamp( static_cast< float >( dst[ 0 ] ) * keep + pr + 0.5f, 0.0f, 255.0f ) );
				dst[ 1 ] = static_cast< std::uint8_t >( std::clamp( static_cast< float >( dst[ 1 ] ) * keep + pg + 0.5f, 0.0f, 255.0f ) );
				dst[ 2 ] = static_cast< std::uint8_t >( std::clamp( static_cast< float >( dst[ 2 ] ) * keep + pb + 0.5f, 0.0f, 255.0f ) );
			}
		}

		return true;
	}

} // namespace features::changer::skin_paint
