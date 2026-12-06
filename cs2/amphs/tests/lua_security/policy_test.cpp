// Harness offline das regras de seguranca da API Lua (project/core/lua/impl/policy.cpp).
// Sem jogo, sem Lua: so a decisao "o script pode mandar isso?".
//   tests\lua_security\run.bat
#include <core/lua/impl/policy.hpp>

#include <cstdio>
#include <string>
#include <string_view>

static int g_fail = 0;

static void expect_cmd( std::string_view cmd, bool allowed )
{
	std::string why{};
	const bool got = lua::policy::check_console_command( cmd, why );
	if ( got == allowed ) return;
	++g_fail;
	std::string shown{};
	for ( const unsigned char c : cmd )
	{
		char b[ 8 ];
		if ( c < 0x20 || c == 0x7F ) { std::snprintf( b, sizeof( b ), "<%02X>", c ); shown += b; }
		else shown += static_cast< char >( c );
	}
	std::printf( "FAIL exec \"%s\": expected %s, got %s (%s)\n", shown.c_str( ), allowed ? "allow" : "block", got ? "allow" : "block", why.c_str( ) );
}

static void expect_cvar_write( std::string_view name, std::string_view value, bool allowed )
{
	std::string why{};
	if ( lua::policy::check_cvar_write( name, value, why ) == allowed ) return;
	++g_fail;
	std::printf( "FAIL cvar_write %.*s=%.*s: expected %s (%s)\n", int( name.size( ) ), name.data( ), int( value.size( ) ), value.data( ), allowed ? "allow" : "block", why.c_str( ) );
}

static void expect_asset( std::string_view name, bool allowed )
{
	std::string why{};
	if ( lua::policy::check_asset_name( name, ".png;.jpg;.jpeg;.gif;.bmp", why ) == allowed ) return;
	++g_fail;
	std::printf( "FAIL asset \"%.*s\": expected %s (%s)\n", int( name.size( ) ), name.data( ), allowed ? "allow" : "block", why.c_str( ) );
}

int main( )
{
	// legitimo
	expect_cmd( "echo hello", true );
	expect_cmd( "say gg", true );
	expect_cmd( "cl_showfps 1", true );
	expect_cmd( "echo a; echo b", true );
	expect_cmd( "quitter", true );            // so o nome exato e bloqueado
	expect_cmd( "echo quit", true );          // argumento, nao comando
	expect_cmd( "\techo tab", true );         // tab = espaco

	// bloqueado direto
	for ( const auto* c : { "quit", "QUIT", "exit", "disconnect", "connect 1.2.3.4", "retry", "map de_dust2",
	                        "changelevel de_mirage", "exec autoexec", "execifexists x", "bind mouse1 quit",
	                        "unbind mouse1", "unbindall", "alias a quit", "host_writeconfig", "con_logfile x.txt",
	                        "rcon status", "rcon_password x", "sv_cheats 1", "writeip", "playdemo x" } )
		expect_cmd( c, false );

	// bypasses do stub antigo (2026-10-03)
	expect_cmd( "\tquit", false );
	expect_cmd( "\t\tbind k quit", false );
	expect_cmd( "\nquit", false );
	expect_cmd( "echo x\nquit", false );
	expect_cmd( "echo x\rquit", false );
	expect_cmd( "echo x;\tquit", false );
	expect_cmd( "echo x;  \t quit", false );
	expect_cmd( "\"quit\"", false );
	expect_cmd( "echo x;\"bind\" k quit", false );
	expect_cmd( std::string_view{ "echo\0quit", 9 }, false );
	expect_cmd( "echo \x1b[0m", false );
	expect_cmd( "echo x;;;quit", false );
	expect_cmd( "say \"a;quit\"", false );    // conservador: recusa em vez de interpretar aspas

	// tamanho
	expect_cmd( "", false );
	expect_cmd( std::string( 251, 'a' ), false );
	expect_cmd( std::string( 250, 'a' ), true );

	// cvar
	expect_cvar_write( "cl_showfps", "1", true );
	expect_cvar_write( "cl_showfps", "1;quit", false );
	expect_cvar_write( "cl_showfps", "1\nquit", false );
	expect_cvar_write( "cl_showfps", "\"1\" ;bind k quit", false );
	expect_cvar_write( "cl showfps", "1", false );
	expect_cvar_write( "quit", "", false );
	expect_cvar_write( "bind", "k", false );

	// nomes de imagem (render.load_image)
	for ( const auto* n : { "kill.png", "Kill Counter.PNG", "frame_01.jpg", "skull.gif", "a.jpeg", "x.bmp" } )
		expect_asset( n, true );
	for ( const auto* n : { "", "kill", "kill.exe", "kill.png.lua", "../kill.png", "..\\kill.png", "sub/kill.png",
	                        "sub\\kill.png", "C:kill.png", "kill.png:ads", "kill.png ", "kill.png.", ".kill.png",
	                        "a..png", "con.png", "NUL.png", "com1.png", "LPT9.gif", "conout$.png", "k*.png", "k?.png" } )
		expect_asset( n, false );
	expect_asset( std::string_view{ "kill\0.png", 9 }, false );
	expect_asset( "kill\n.png", false );
	expect_asset( std::string( 125, 'a' ) + ".png", false );
	expect_asset( std::string( 124, 'a' ) + ".png", true );

	// rate limiter: 8 de rajada, depois 4/s
	lua::policy::rate_limiter rl{};
	int ok = 0;
	for ( int i = 0; i < 20; ++i ) ok += rl.take( 0.0 );
	if ( ok != 8 ) { ++g_fail; std::printf( "FAIL rate burst: %d\n", ok ); }
	if ( !rl.take( 0.3 ) ) { ++g_fail; std::printf( "FAIL rate refill\n" ); }

	std::printf( g_fail ? "%d FAIL\n" : "lua_security: all ok\n", g_fail );
	return g_fail ? 1 : 0;
}
