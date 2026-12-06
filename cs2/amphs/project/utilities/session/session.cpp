#include <pch/pch.hpp>

#include "session.hpp"

#include <utilities/diag.hpp>

#include <thread>
#include <cstring>
#include <winhttp.h>
#pragma comment( lib, "winhttp.lib" )

namespace session {
namespace {

	// Deve bater 1:1 com injector.cpp (amphs / Amphs)
	constexpr wchar_t k_shmem_name[] = L"Local\\D3D11ContextShare";
	constexpr wchar_t k_ready_event[] = L"Local\\D3D11ContextReady";

#pragma pack( push, 1 )
	struct shared_user_data
	{
		char username[ 64 ];
		char plan[ 32 ];
		char plan_expiry[ 32 ];
		char cargo[ 32 ];
		char avatar_url[ 256 ];
		bool is_admin;
		bool is_staff;
		bool valid;
		char senha[ 64 ];
		char hwid[ 20 ];
		char api_token[ 68 ];
	};
#pragma pack( pop )

	// Mesma chave XOR do injector (session file fallback)
	constexpr std::uint8_t k_session_xor_key[] = {
		0x76, 0x49, 0x58, 0x59, 0x53, 0x33, 0x4E, 0x33,
		0x53, 0x69, 0x6F, 0x6E, 0x32, 0x30, 0x32, 0x36
	};

	std::mutex g_mu{};
	user_info g_user{};
	std::atomic<bool> g_ready{ false };
	std::atomic<bool> g_async_started{ false };

	std::mutex g_avatar_mu{};
	std::vector<std::uint8_t> g_avatar_bytes{};
	std::atomic<bool> g_avatar_pending{ false };
	std::atomic<bool> g_avatar_download_started{ false };

	bool try_read_session_file( shared_user_data* out )
	{
		char tmp[ MAX_PATH ]{};
		if ( !GetTempPathA( MAX_PATH, tmp ) )
		{
			return false;
		}

		char path[ MAX_PATH ]{};
		std::snprintf( path, MAX_PATH, "%sdxgi_runtime_session.dat", tmp );

		const auto h = CreateFileA(
			path,
			GENERIC_READ,
			FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
			nullptr,
			OPEN_EXISTING,
			FILE_ATTRIBUTE_NORMAL,
			nullptr );
		if ( h == INVALID_HANDLE_VALUE )
		{
			return false;
		}

		DWORD read = 0;
		const auto ok = ReadFile( h, out, sizeof( shared_user_data ), &read, nullptr );
		CloseHandle( h );

		if ( !ok || read != sizeof( shared_user_data ) )
		{
			return false;
		}

		auto* p = reinterpret_cast< std::uint8_t* >( out );
		for ( std::size_t i = 0; i < sizeof( shared_user_data ); ++i )
		{
			p[ i ] ^= k_session_xor_key[ i % sizeof( k_session_xor_key ) ];
		}

		return out->valid;
	}

	bool try_read_shmem( shared_user_data* out )
	{
		const auto h_map = OpenFileMappingW( FILE_MAP_READ, FALSE, k_shmem_name );
		if ( !h_map )
		{
			return false;
		}

		const auto* ptr = static_cast< const shared_user_data* >(
			MapViewOfFile( h_map, FILE_MAP_READ, 0, 0, sizeof( shared_user_data ) ) );

		bool got = false;
		if ( ptr && ptr->valid )
		{
			*out = *ptr;
			got = true;
		}

		if ( ptr )
		{
			UnmapViewOfFile( ptr );
		}
		CloseHandle( h_map );
		return got;
	}

	void signal_ready_event( )
	{
		const auto h = OpenEventW( EVENT_MODIFY_STATE, FALSE, k_ready_event );
		if ( h )
		{
			SetEvent( h );
			CloseHandle( h );
		}
	}

	void apply_user( const shared_user_data& data, const char* source )
	{
		user_info u{};
		u.username = data.username;
		u.plan = data.plan;
		u.plan_expiry = data.plan_expiry;
		u.cargo = data.cargo;
		u.avatar_url = data.avatar_url;
		u.password = data.senha;
		u.hwid = data.hwid;
		u.api_token = data.api_token;
		u.is_admin = data.is_admin;
		u.is_staff = data.is_staff;
		u.logged_in = true;

		{
			std::lock_guard lock( g_mu );
			g_user = std::move( u );
		}
		g_ready.store( true, std::memory_order_release );

		diag::writef(
			diag::level::info,
			"[session] login OK via %s: user='%s' plan='%s' token_len=%zu admin=%d staff=%d",
			source,
			data.username,
			data.plan,
			std::strlen( data.api_token ),
			static_cast< int >( data.is_admin ),
			static_cast< int >( data.is_staff ) );

		signal_ready_event( );

		// Avatar download (background, WinHTTP — same as amphs injector/DLL)
		std::string avatar_url = data.avatar_url;
		if ( !avatar_url.empty( ) && !g_avatar_download_started.exchange( true ) )
		{
			std::thread( [ url = std::move( avatar_url ) ]( )
				{
					auto download = [ ]( const std::string& full_url, std::vector<std::uint8_t>& out ) -> bool
						{
							out.clear( );
							const bool https = full_url.rfind( "https://", 0 ) == 0;
							const auto rest = full_url.substr( https ? 8 : 7 );
							const auto slash = rest.find( '/' );
							const auto host_a = slash == std::string::npos ? rest : rest.substr( 0, slash );
							const auto path_a = slash == std::string::npos ? std::string( "/" ) : rest.substr( slash );
							const std::wstring host( host_a.begin( ), host_a.end( ) );
							const std::wstring path( path_a.begin( ), path_a.end( ) );

							const auto sess = WinHttpOpen(
								L"Mozilla/5.0 (Windows NT 10.0; Win64; x64)",
								WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
								WINHTTP_NO_PROXY_NAME,
								WINHTTP_NO_PROXY_BYPASS,
								0 );
							if ( !sess )
							{
								return false;
							}

							const auto conn = WinHttpConnect(
								sess,
								host.c_str( ),
								https ? INTERNET_DEFAULT_HTTPS_PORT : INTERNET_DEFAULT_HTTP_PORT,
								0 );
							if ( !conn )
							{
								WinHttpCloseHandle( sess );
								return false;
							}

							const auto req = WinHttpOpenRequest(
								conn,
								L"GET",
								path.c_str( ),
								nullptr,
								WINHTTP_NO_REFERER,
								WINHTTP_DEFAULT_ACCEPT_TYPES,
								https ? WINHTTP_FLAG_SECURE : 0 );
							if ( !req )
							{
								WinHttpCloseHandle( conn );
								WinHttpCloseHandle( sess );
								return false;
							}

							if ( !WinHttpSendRequest( req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0 ) ||
								!WinHttpReceiveResponse( req, nullptr ) )
							{
								WinHttpCloseHandle( req );
								WinHttpCloseHandle( conn );
								WinHttpCloseHandle( sess );
								return false;
							}

							DWORD size = 0, downloaded = 0;
							do
							{
								size = 0;
								WinHttpQueryDataAvailable( req, &size );
								if ( !size )
								{
									break;
								}
								const auto old = out.size( );
								out.resize( old + size );
								if ( !WinHttpReadData( req, out.data( ) + old, size, &downloaded ) )
								{
									out.resize( old );
									break;
								}
								out.resize( old + downloaded );
							} while ( size > 0 );

							WinHttpCloseHandle( req );
							WinHttpCloseHandle( conn );
							WinHttpCloseHandle( sess );
							return !out.empty( );
						};

					for ( int attempt = 0; attempt < 3; ++attempt )
					{
						std::vector<std::uint8_t> body{};
						if ( download( url, body ) )
						{
							const auto n = body.size( );
							std::lock_guard lock( g_avatar_mu );
							g_avatar_bytes = std::move( body );
							g_avatar_pending.store( true, std::memory_order_release );
							diag::writef( diag::level::info, "[session] avatar downloaded (%zu bytes)", n );
							return;
						}
						Sleep( 1000 );
					}
					diag::write( diag::level::warning, "[session] avatar download failed after 3 attempts" );
				} ).detach( );
		}
	}

	bool try_read_once( )
	{
		if ( g_ready.load( std::memory_order_acquire ) )
		{
			return true;
		}

		shared_user_data data{};
		if ( try_read_shmem( &data ) )
		{
			apply_user( data, "shmem" );
			return true;
		}

		if ( try_read_session_file( &data ) )
		{
			apply_user( data, "file" );
			return true;
		}

		return false;
	}

} // namespace

	void start( )
	{
		bool expected = false;
		if ( !g_async_started.compare_exchange_strong( expected, true ) )
		{
			// Already started — quick re-check
			try_read_once( );
			return;
		}

		// Immediate attempt, then background retry (loader race)
		if ( try_read_once( ) )
		{
			return;
		}

		std::thread( [ ]
			{
				for ( int attempt = 1; attempt <= 20; ++attempt )
				{
					if ( try_read_once( ) )
					{
						if ( attempt > 1 )
						{
							diag::writef(
								diag::level::info,
								"[session] recovered on attempt %d/20",
								attempt );
						}
						return;
					}
					Sleep( 500 );
				}
				diag::write(
					diag::level::warning,
					"[session] gave up after 20 attempts — injector did not write session" );
			} ).detach( );
	}

	bool try_read( )
	{
		return try_read_once( );
	}

	bool is_ready( )
	{
		return g_ready.load( std::memory_order_acquire );
	}

	user_info get( )
	{
		std::lock_guard lock( g_mu );
		return g_user;
	}

	bool avatar_pending( )
	{
		return g_avatar_pending.load( std::memory_order_acquire );
	}

	bool take_avatar_bytes( std::vector<std::uint8_t>& out )
	{
		if ( !g_avatar_pending.load( std::memory_order_acquire ) )
		{
			return false;
		}

		std::lock_guard lock( g_avatar_mu );
		if ( g_avatar_bytes.empty( ) )
		{
			g_avatar_pending.store( false, std::memory_order_release );
			return false;
		}

		out = std::move( g_avatar_bytes );
		g_avatar_bytes.clear( );
		g_avatar_pending.store( false, std::memory_order_release );
		return !out.empty( );
	}

	std::string api_token( )
	{
		std::lock_guard lock( g_mu );
		return g_user.api_token;
	}

	std::string password( )
	{
		std::lock_guard lock( g_mu );
		return g_user.password;
	}

	std::string hwid( )
	{
		std::lock_guard lock( g_mu );
		return g_user.hwid;
	}

} // namespace session
