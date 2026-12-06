// Regras de seguranca da API Lua (ver policy.hpp). Sem pch: compila sozinho
// no harness tests/lua_security.
//
// engine.exec endurecido em 2026-10-03: o stub antigo so tirava ' ' do inicio
// de cada segmento e so separava por ';', entao "\tquit", "\nbind ..." e
// "echo x\nquit" passavam. Agora qualquer caractere de controle e recusado,
// segmentos sao separados por ';' E por quebra de linha, e o nome do comando
// e comparado sem espaco/tab nem aspas em volta.

#include "policy.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>

namespace lua::policy {

	namespace {

		std::string lower( std::string_view s )
		{
			std::string out{ s };
			std::ranges::transform( out, out.begin( ), [ ]( unsigned char c ) { return static_cast< char >( std::tolower( c ) ); } );
			return out;
		}

		bool is_space( char c ) { return c == ' ' || c == '\t'; }

		// Comandos que um script nunca pode mandar. Prefixo de nome exato (o
		// comando inteiro, nao substring): "quit" bloqueia "quit" e "quit 1",
		// nao "quitter".
		constexpr const char* k_blocked_commands[]{
			// tira o usuario do jogo/servidor
			"quit", "exit", "disconnect", "connect", "retry", "map", "changelevel", "killserver",
			"playdemo", "timedemo", "gameui_activate",
			// persistencia: binds, aliases, cfg, configs gravadas em disco
			"exec", "execifexists", "bind", "unbind", "unbindall", "bind_osx", "alias",
			"host_writeconfig", "writeid", "writeip", "con_logfile", "log",
			// servidor remoto / cheats
			"rcon", "rcon_password", "rcon_address", "sv_cheats", "password",
		};

		bool check_segment( std::string_view seg, std::string& why )
		{
			while ( !seg.empty( ) && is_space( seg.front( ) ) ) seg.remove_prefix( 1 );
			// aspas em volta do nome do comando sao aceitas pelo console ("quit")
			while ( !seg.empty( ) && seg.front( ) == '"' ) seg.remove_prefix( 1 );
			std::size_t n = 0;
			while ( n < seg.size( ) && !is_space( seg[ n ] ) && seg[ n ] != '"' ) ++n;
			const auto name = seg.substr( 0, n );
			if ( name.empty( ) ) return true;

			for ( const auto* blocked : k_blocked_commands )
				if ( name == blocked )
				{
					why = std::string{ "'" } + blocked + "' is not allowed";
					return false;
				}
			return true;
		}

	} // namespace

	bool check_console_command( std::string_view cmd, std::string& why )
	{
		if ( cmd.empty( ) || cmd.size( ) > 250 ) { why = "command must be 1..250 chars"; return false; }

		// Controle (\0, \t fora de espaco, \n, \r, ESC...) nao tem uso legitimo e
		// e exatamente o que esconde um segundo comando. Tab e tratado como espaco.
		for ( const unsigned char c : cmd )
			if ( ( c < 0x20 && c != '\t' ) || c == 0x7F )
			{
				why = "control characters are not allowed";
				return false;
			}

		const auto l = lower( cmd );
		// ';' separa comandos mesmo dentro de aspas pra efeito desta checagem:
		// pode recusar algo inofensivo ("say \"a;quit\""), nunca deixa passar.
		std::size_t start = 0;
		for ( std::size_t i = 0; i <= l.size( ); ++i )
		{
			if ( i == l.size( ) || l[ i ] == ';' )
			{
				if ( !check_segment( std::string_view{ l }.substr( start, i - start ), why ) ) return false;
				start = i + 1;
			}
		}
		return true;
	}

	bool check_cvar_read( std::string_view name, std::string& why )
	{
		if ( name.empty( ) || name.size( ) > 64 ) { why = "invalid cvar name"; return false; }
		for ( const unsigned char c : name )
			if ( !std::isalnum( c ) && c != '_' && c != '.' && c != '+' && c != '-' )
			{
				why = "invalid cvar name";
				return false;
			}
		return true;
	}

	bool check_cvar_write( std::string_view name, std::string_view value, std::string& why )
	{
		if ( !check_cvar_read( name, why ) ) return false;
		if ( value.size( ) > 128 ) { why = "value too long"; return false; }
		// valor nao pode abrir outro comando
		if ( value.find_first_of( ";\"" ) != std::string_view::npos ) { why = "invalid characters in value"; return false; }
		return check_console_command( std::string{ name } + " " + std::string{ value }, why );
	}

	bool check_asset_name( std::string_view name, std::string_view allowed_exts, std::string& why )
	{
		why = "invalid file name";
		if ( name.empty( ) || name.size( ) > 128 ) return false;
		// so nome simples: nada de pasta, ADS, curinga, controle ou ponto/espaco nas pontas
		for ( const unsigned char c : name )
			if ( c < 0x20 || c == 0x7F || std::strchr( "/\\:*?\"<>|", c ) ) return false;
		if ( name.front( ) == '.' || name.front( ) == ' ' || name.back( ) == '.' || name.back( ) == ' ' ) return false;
		if ( name.find( ".." ) != std::string_view::npos ) return false;

		// CON, NUL, COM1.png... (o Windows ignora a extensao nesses)
		const auto stem = lower( name.substr( 0, name.find( '.' ) ) );
		static constexpr const char* reserved[]{ "con", "prn", "aux", "nul", "conin$", "conout$" };
		for ( const auto* r : reserved )
			if ( stem == r ) return false;
		if ( stem.size( ) == 4 && ( stem.starts_with( "com" ) || stem.starts_with( "lpt" ) ) && std::isdigit( static_cast< unsigned char >( stem[ 3 ] ) ) )
			return false;

		const auto dot = name.rfind( '.' );
		if ( dot == std::string_view::npos ) { why = "missing extension"; return false; }
		const auto ext = lower( name.substr( dot ) );
		const auto exts = lower( allowed_exts );
		std::string_view rest{ exts };
		while ( !rest.empty( ) )
		{
			const auto sep = rest.find( ';' );
			if ( rest.substr( 0, sep ) == ext ) { why.clear( ); return true; }
			if ( sep == std::string_view::npos ) break;
			rest.remove_prefix( sep + 1 );
		}
		why = "extension not allowed (" + std::string{ allowed_exts } + ")";
		return false;
	}

	bool check_db_key( std::string_view key, std::string& why )
	{
		if ( key.empty( ) || key.size( ) > k_db_max_key ) { why = "invalid key"; return false; }
		for ( const unsigned char c : key )
			if ( c < 0x20 || c == 0x7F )
			{
				why = "invalid key";
				return false;
			}
		return true;
	}

	bool rate_limiter::take( double now, double cost )
	{
		if ( last < 0.0 ) last = now;
		tokens = std::min( capacity, tokens + ( now - last ) * refill_per_sec );
		last = now;
		if ( tokens < cost ) return false;
		tokens -= cost;
		return true;
	}

} // namespace lua::policy
