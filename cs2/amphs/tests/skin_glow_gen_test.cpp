// Offline check of the material glow texture generator (project/core/features/changer/skin_glow_gen.hpp)
// against the python reference dump (tools/skinfx/blade_glow.py -> content/materials/chams/glow/review/ref).
//
// Build (from amphs.club/cs2/amphs):
//   clang-cl /std:c++latest /O2 /EHsc /Iproject tests/skin_glow_gen_test.cpp project/external/lz4/lz4.c /Fe:<out>.exe
// Run:  <out>.exe tools/skinfx/content/materials/chams/glow/review/ref <out dir for vtex_c>
// Exit 0 = every texture within 1/255 of the python output (float rounding), vtex_c written.
#include <cstdio>
#include <fstream>
#include <string>
#include <core/features/changer/skin_glow_gen.hpp>

namespace gen = features::changer::skin_glow_gen;
namespace pack = features::changer::skin_glow_pack;

static bool read_file( const std::string& path, gen::bytes& out )
{
	std::ifstream in( path, std::ios::binary );
	if ( !in ) return false;
	out.assign( std::istreambuf_iterator<char>( in ), std::istreambuf_iterator<char>( ) );
	return true;
}

static int compare( const char* what, const gen::bytes& a, const gen::bytes& b )
{
	if ( a.size( ) != b.size( ) )
	{
		std::printf( "%-16s SIZE MISMATCH %zu vs %zu\n", what, a.size( ), b.size( ) );
		return 1;
	}
	int worst = 0;
	std::size_t off = 0;
	for ( std::size_t i = 0; i < a.size( ); ++i )
	{
		const auto d = std::abs( int( a[ i ] ) - int( b[ i ] ) );
		if ( d > 1 ) ++off;
		worst = std::max( worst, d );
	}
	std::printf( "%-16s max diff %d, texels off by >1: %zu\n", what, worst, off );
	return off ? 1 : 0;
}

int main( int argc, char** argv )
{
	if ( argc < 3 )
	{
		std::printf( "usage: %s <ref dir> <out dir>\n", argv[ 0 ] );
		return 2;
	}
	const std::string ref = argv[ 1 ], out = argv[ 2 ];
	int fails = 0;

	const auto& k = pack::k_knives[ 0 ];
	std::array<gen::bytes, gen::k_knife_tex_count> tex{};
	if ( !gen::build_knife( k, tex ) )
	{
		std::printf( "build_knife(%s) FAILED\n", k.name );
		return 1;
	}
	for ( int i = 0; i < gen::k_knife_tex_count; ++i )
	{
		gen::bytes expect;
		const auto path = ref + "/" + k.name + "_" + gen::k_knife_tex[ i ] + ".u8";
		if ( !read_file( path, expect ) )
		{
			std::printf( "missing %s\n", path.c_str( ) );
			++fails;
			continue;
		}
		fails += compare( ( std::string( k.name ) + "_" + gen::k_knife_tex[ i ] ).c_str( ), tex[ i ], expect );

		gen::bytes file;
		if ( !gen::make_vtex( tex[ i ], pack::k_size, file ) )
		{
			std::printf( "make_vtex FAILED\n" );
			++fails;
			continue;
		}
		std::ofstream( out + "/amphs_glow_" + k.name + "_" + gen::k_knife_tex[ i ] + ".vtex_c", std::ios::binary )
			.write( reinterpret_cast< const char* >( file.data( ) ), static_cast< std::streamsize >( file.size( ) ) );
	}
	for ( int i = 0; i < gen::k_shared_tex_count; ++i )
	{
		gen::bytes px, expect, file;
		if ( !gen::build_shared( i, px ) || !read_file( ref + "/shared_" + gen::k_shared_tex[ i ] + ".u8", expect ) )
		{
			std::printf( "shared %s FAILED\n", gen::k_shared_tex[ i ] );
			++fails;
			continue;
		}
		fails += compare( gen::k_shared_tex[ i ], px, expect );
		if ( gen::make_vtex( px, gen::k_shared_size, file ) )
		{
			std::ofstream( out + "/amphs_glow_" + gen::k_shared_tex[ i ] + ".vtex_c", std::ios::binary )
				.write( reinterpret_cast< const char* >( file.data( ) ), static_cast< std::streamsize >( file.size( ) ) );
		}
	}
	// every knife must decode
	for ( const auto& kk : pack::k_knives )
	{
		std::array<gen::bytes, gen::k_knife_tex_count> t{};
		if ( !gen::build_knife( kk, t ) )
		{
			std::printf( "build_knife(%s) FAILED\n", kk.name );
			++fails;
		}
	}
	std::printf( fails ? "FAILED (%d)\n" : "OK\n", fails );
	return fails ? 1 : 0;
}
