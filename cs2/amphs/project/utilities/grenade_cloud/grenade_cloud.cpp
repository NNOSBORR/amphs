#include <pch/pch.hpp>
#include "grenade_cloud.hpp"
#include <utilities/session/session.hpp>
#include <external/nlohmann/json.hpp>
#include <winhttp.h>
#include <atomic>
#include <cmath>
#include <charconv>
#include <limits>
#include <mutex>
#include <thread>

#pragma comment(lib, "winhttp.lib")

// Sem excecao C++ em runtime (DLL manual-mapped): json::parse sem throw, todo
// acesso com checagem de tipo, dump com error_handler replace.

namespace grenade_cloud {

	namespace {

		using json = nlohmann::json;

		std::mutex g_mutex{};
		snapshot g_state{};
		std::string g_search{};
		std::atomic<bool> g_busy{};

		constexpr std::size_t k_max_response{ 4u << 20 };

		std::string env_str( const char* name )
		{
#ifdef AMPHS_PREVIEW
			char buf[ 256 ]{};
			const auto n = GetEnvironmentVariableA( name, buf, sizeof( buf ) );
			if ( n > 0 && n < sizeof( buf ) ) return buf;
#else
			( void ) name;
#endif
			return {};
		}

		std::string token( )
		{
			if ( auto t = env_str( "AMPHS_LUA_TOKEN" ); !t.empty( ) ) return t;
			return session::api_token( );
		}

		// POST /api/grenades.php — preview: AMPHS_LUA_API=127.0.0.1:3132 aponta pro site local
		std::string post( const std::string& body, const std::string& bearer )
		{
			std::wstring host = L"amphs.club";
			INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
			DWORD flags = WINHTTP_FLAG_SECURE;
			if ( const auto local = env_str( "AMPHS_LUA_API" ); !local.empty( ) )
			{
				const auto colon = local.find( ':' );
				host = std::wstring( local.begin( ), colon == std::string::npos ? local.end( ) : local.begin( ) + static_cast< std::ptrdiff_t >( colon ) );
				port = colon == std::string::npos ? INTERNET_DEFAULT_HTTP_PORT : static_cast< INTERNET_PORT >( std::atoi( local.c_str( ) + colon + 1 ) );
				flags = 0;
			}

			std::string result{};
			const auto session_h = WinHttpOpen( L"amphs.club/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0 );
			if ( !session_h ) return result;
			WinHttpSetTimeouts( session_h, 5000, 5000, 8000, 8000 );
			if ( const auto conn = WinHttpConnect( session_h, host.c_str( ), port, 0 ) )
			{
				if ( const auto req = WinHttpOpenRequest( conn, L"POST", L"/api/grenades.php", nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags ) )
				{
					DWORD redirects = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
					WinHttpSetOption( req, WINHTTP_OPTION_REDIRECT_POLICY, &redirects, sizeof( redirects ) );
					std::wstring hdr{ L"Content-Type: application/json\r\nAccept: application/json" };
					if ( !bearer.empty( ) )
					{
						hdr += L"\r\nAuthorization: Bearer ";
						hdr += std::wstring( bearer.begin( ), bearer.end( ) );
					}
					if ( WinHttpSendRequest( req, hdr.c_str( ), static_cast< DWORD >( -1 ), const_cast< char* >( body.data( ) ),
							static_cast< DWORD >( body.size( ) ), static_cast< DWORD >( body.size( ) ), 0 )
						&& WinHttpReceiveResponse( req, nullptr ) )
					{
						char buf[ 16384 ];
						for ( ;; )
						{
							DWORD read{};
							if ( !WinHttpReadData( req, buf, sizeof( buf ), &read ) || !read ) break;
							result.append( buf, read );
							if ( result.size( ) > k_max_response ) { result.clear( ); break; }
						}
					}
					WinHttpCloseHandle( req );
				}
				WinHttpCloseHandle( conn );
			}
			WinHttpCloseHandle( session_h );
			return result;
		}

		json call( const json& body, const std::string& bearer, std::string& err )
		{
			const auto resp = post( body.dump( -1, ' ', false, json::error_handler_t::replace ), bearer );
			if ( resp.empty( ) ) { err = "no response from amphs.club"; return nullptr; }
			auto j = json::parse( resp, nullptr, false );
			if ( j.is_discarded( ) || !j.is_object( ) ) { err = "grenade library not available on the server yet"; return nullptr; }
			const auto ok = j.contains( "success" ) && j[ "success" ].is_boolean( ) && j[ "success" ].get<bool>( );
			if ( !ok )
			{
				err = j.contains( "error" ) && j[ "error" ].is_string( ) ? j[ "error" ].get<std::string>( ) : "request failed";
				return nullptr;
			}
			return j;
		}

		std::string str( const json& j, const char* key, std::size_t max = 200 )
		{
			if ( !j.contains( key ) || !j[ key ].is_string( ) ) return {};
			auto s = j[ key ].get<std::string>( );
			if ( s.size( ) > max ) s.resize( max );
			return s;
		}

		double num( const json& j, const char* key, double fallback = 0.0 )
		{
			if ( !j.contains( key ) ) return fallback;
			const auto& v = j[ key ];
			if ( v.is_number( ) )
			{
				const auto result = v.get<double>( );
				return std::isfinite( result ) ? result : fallback;
			}
			if ( v.is_string( ) )
			{
				const auto text = v.get<std::string>( );
				double result{};
				const auto parsed = std::from_chars( text.data( ), text.data( ) + text.size( ), result );
				if ( parsed.ec == std::errc{} && parsed.ptr == text.data( ) + text.size( ) && std::isfinite( result ) ) return result;
			}
			return fallback;
		}

		bool flag( const json& j, const char* key )
		{
			if ( !j.contains( key ) ) return false;
			const auto& v = j[ key ];
			if ( v.is_boolean( ) ) return v.get<bool>( );
			if ( v.is_number( ) ) return v.get<double>( ) != 0.0;
			if ( v.is_string( ) ) return v == "1" || v == "true";
			return false;
		}

		bool finite3( const float* v ) { return std::isfinite( v[ 0 ] ) && std::isfinite( v[ 1 ] ) && std::isfinite( v[ 2 ] ); }

		bool parse_item( const json& j, item& out )
		{
			if ( !j.is_object( ) ) return false;
			const auto id = num( j, "id", NAN );
			if ( !std::isfinite( id ) || id < 1 || id > std::numeric_limits<int>::max( ) || std::trunc( id ) != id ) return false;
			out.id = static_cast< int >( id );
			out.local_id = str( j, "local_id", 64 );
			out.name = str( j, "name", 64 );
			out.desc = str( j, "description", 240 );
			out.author = str( j, "username", 64 );
			out.map = str( j, "map", 64 );
			out.is_public = flag( j, "is_public" );
			out.owned = flag( j, "owned" );
			out.downloads = static_cast< int >( std::clamp( num( j, "downloads" ), 0.0, static_cast<double>( std::numeric_limits<int>::max( ) ) ) );

			if ( !j.contains( "data" ) || !j[ "data" ].is_object( ) ) return false;
			const auto& d = j[ "data" ];
			for ( const auto key : { "type", "sx", "sy", "sz", "pitch", "yaw" } )
				if ( !std::isfinite( num( d, key, NAN ) ) ) return false;
			for ( const auto key : { "type", "strength", "run_ticks", "strafe", "jump_delay_ticks" } )
			{
				const auto value = num( d, key, d.contains( key ) ? NAN : 0.0 );
				if ( !std::isfinite( value ) || std::trunc( value ) != value || value < -1 || value > 128 ) return false;
			}
			if ( num( d, "type" ) < 0 || num( d, "type" ) > 4 || std::abs( num( d, "pitch" ) ) > 89 ) return false;
			if ( num( d, "strength" ) < 0 || num( d, "strength" ) > 2 || num( d, "run_ticks" ) < 0
				|| std::abs( num( d, "strafe" ) ) > 1 || num( d, "jump_delay_ticks" ) < 0 || num( d, "jump_delay_ticks" ) > 32 ) return false;
			out.type = std::clamp( static_cast< int >( num( d, "type" ) ), 0, 4 );
			for ( auto i = 0; i < 3; ++i )
			{
				const auto key_s = i == 0 ? "sx" : i == 1 ? "sy" : "sz";
				const auto key_l = i == 0 ? "lx" : i == 1 ? "ly" : "lz";
				out.stand[ i ] = static_cast< float >( num( d, key_s, NAN ) );
				out.land[ i ] = static_cast< float >( num( d, key_l, 0.0 ) );
			}
			out.pitch = std::clamp( static_cast< float >( num( d, "pitch", NAN ) ), -89.0f, 89.0f );
			out.yaw = static_cast< float >( num( d, "yaw", NAN ) );
			out.has_land = flag( d, "has_land" ) && finite3( out.land );
			out.jump = flag( d, "jump" );
			out.jump_delay_ticks = static_cast<int>( num( d, "jump_delay_ticks" ) );
			out.crouch = flag( d, "crouch" );
			out.manual = flag( d, "manual" );
			out.strength = std::clamp( static_cast< int >( num( d, "strength" ) ), 0, 2 );
			out.run_ticks = std::clamp( static_cast< int >( num( d, "run_ticks" ) ), 0, 128 );
			out.strafe = std::clamp( static_cast< int >( num( d, "strafe" ) ), -1, 1 );
			if ( d.contains( "power_fraction" ) )
			{
				const auto power = num( d, "power_fraction", NAN );
				if ( !std::isfinite( power ) || power < 0 || power > 1 ) return false;
				out.power_fraction = static_cast<float>( power );
			}
			return out.id > 0 && !out.name.empty( ) && finite3( out.stand ) && std::isfinite( out.pitch ) && std::isfinite( out.yaw );
		}

		json to_data( const item& it )
		{
			json j{
				{ "type", it.type },
				{ "sx", it.stand[ 0 ] }, { "sy", it.stand[ 1 ] }, { "sz", it.stand[ 2 ] },
				{ "pitch", it.pitch }, { "yaw", it.yaw },
				{ "has_land", it.has_land },
				{ "lx", it.land[ 0 ] }, { "ly", it.land[ 1 ] }, { "lz", it.land[ 2 ] },
				{ "jump", it.jump }, { "jump_delay_ticks", it.jump_delay_ticks }, { "crouch", it.crouch }, { "manual", it.manual },
				{ "strength", it.strength }, { "run_ticks", it.run_ticks }, { "strafe", it.strafe } };
			// so manda a carga exata quando a gravacao tem uma (toque rapido etc.)
			if ( it.power_fraction >= 0.0f ) j[ "power_fraction" ] = it.power_fraction;
			return j;
		}

		void set_status( std::string text )
		{
			std::scoped_lock lock( g_mutex );
			g_state.status = std::move( text );
		}

		std::vector<item> parse_list( const json& j )
		{
			std::vector<item> out{};
			if ( j.is_null( ) || !j.contains( "lineups" ) || !j[ "lineups" ].is_array( ) ) return out;
			for ( const auto& e : j[ "lineups" ] )
			{
				item it{};
				if ( parse_item( e, it ) && out.size( ) < 500 ) out.push_back( std::move( it ) );
			}
			return out;
		}

		void refresh_worker( const std::string& map, const std::string& search, const std::string& bearer )
		{
			std::string err{};
			const auto pub = call( { { "action", "list_public" }, { "map", map }, { "q", search } }, bearer, err );
			auto public_items = parse_list( pub );

			std::vector<item> mine{};
			std::string mine_err{};
			if ( !bearer.empty( ) )
			{
				mine = parse_list( call( { { "action", "list_mine" }, { "map", map } }, bearer, mine_err ) );
			}

			std::scoped_lock lock( g_mutex );
			if ( g_state.map != map ) return; // trocou de mapa no meio
			g_state.public_items = std::move( public_items );
			g_state.mine = std::move( mine );
			g_state.signed_in = !bearer.empty( );
			g_state.status = !err.empty( ) ? err
				: !mine_err.empty( ) ? "mine: " + mine_err
				: std::to_string( g_state.public_items.size( ) ) + " public lineups on " + map;
		}

		// uma operacao por vez; termina sempre com refresh do mapa atual
		template<class F>
		void submit( std::string busy_text, F&& fn, bool needs_token = true )
		{
			auto bearer = token( );
			if ( needs_token && bearer.empty( ) )
			{
				set_status( "sign in through the loader to use the grenade library" );
				return;
			}
			if ( g_busy.exchange( true ) )
			{
				set_status( "busy, wait..." );
				return;
			}
			{
				std::scoped_lock lock( g_mutex );
				g_state.busy = true;
				g_state.status = std::move( busy_text );
			}

			std::thread( [ fn = std::forward<F>( fn ), bearer = std::move( bearer ) ]( ) mutable
				{
					std::string map{}, search{};
					{
						std::scoped_lock lock( g_mutex );
						map = g_state.map;
						search = g_search;
					}
					std::string err{};
					const auto done = fn( bearer, err );
					if ( !map.empty( ) )
					{
						refresh_worker( map, search, bearer );
					}
					{
						std::scoped_lock lock( g_mutex );
						g_state.busy = false;
						if ( !err.empty( ) ) g_state.status = err;
						else if ( !done.empty( ) ) g_state.status = done;
					}
					g_busy = false;
				} ).detach( );
		}

	} // namespace

	snapshot get( )
	{
		std::scoped_lock lock( g_mutex );
		return g_state;
	}

	void refresh( std::string map, std::string search )
	{
		if ( map.empty( ) || map.size( ) > 64 || search.size( ) > 48 )
		{
			return;
		}
		{
			std::scoped_lock lock( g_mutex );
			if ( g_state.map != map )
			{
				g_state.public_items.clear( );
				g_state.mine.clear( );
			}
			g_state.map = std::move( map );
			g_search = std::move( search );
		}
		// o refresh em si e o passo final de todo submit
		submit( "loading lineups...", []( const std::string&, std::string& ) -> std::string { return {}; }, false );
	}

	void publish( item lineup, bool is_public )
	{
		if ( lineup.name.empty( ) || lineup.local_id.empty( ) || !finite3( lineup.stand ) )
		{
			set_status( "invalid lineup" );
			return;
		}
		submit( is_public ? "publishing " + lineup.name + "..." : "uploading " + lineup.name + "...",
			[ lineup = std::move( lineup ), is_public ]( const std::string& bearer, std::string& err ) -> std::string
			{
				const json body{
					{ "action", "save" }, { "local_id", lineup.local_id }, { "map", lineup.map },
					{ "name", lineup.name }, { "description", lineup.desc },
					{ "is_public", is_public ? 1 : 0 }, { "data", to_data( lineup ) } };
				if ( call( body, bearer, err ).is_null( ) ) return {};
				return is_public ? "published " + lineup.name : "uploaded " + lineup.name + " (private)";
			} );
	}

	void set_public( int id, bool is_public )
	{
		if ( id <= 0 ) return;
		submit( "updating...", [ id, is_public ]( const std::string& bearer, std::string& err ) -> std::string
			{
				if ( call( { { "action", "set_public" }, { "id", id }, { "is_public", is_public ? 1 : 0 } }, bearer, err ).is_null( ) ) return {};
				return is_public ? "lineup is public" : "lineup is private";
			} );
	}

	void remove( int id )
	{
		if ( id <= 0 ) return;
		submit( "removing from cloud...", [ id ]( const std::string& bearer, std::string& err ) -> std::string
			{
				if ( call( { { "action", "delete" }, { "id", id } }, bearer, err ).is_null( ) ) return {};
				return "removed from cloud";
			} );
	}

	void count_download( int id )
	{
		if ( id <= 0 ) return;
		// fire-and-forget, sem disputar o "busy" da UI
		std::thread( [ id ]
			{
				std::string err{};
				( void ) call( { { "action", "download" }, { "id", id } }, {}, err );
			} ).detach( );
	}

} // namespace grenade_cloud
