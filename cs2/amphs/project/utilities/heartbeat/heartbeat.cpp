#include <pch/pch.hpp>
#include "heartbeat.hpp"

#include <utilities/session/session.hpp>
#include <utilities/steam/steam.hpp>

#include <windows.h>
#include <winhttp.h>
#include <atomic>
#include <string>
#include <thread>

#pragma comment(lib, "winhttp.lib")

namespace heartbeat {

	namespace {

		constexpr DWORD k_interval_ms = 5u * 60u * 1000u; // casa com SEC_ONLINE_MS (7 min) do servidor
		constexpr DWORD k_first_delay_ms = 15u * 1000u;  // 1o sinal logo apos a init, antes do intervalo cheio
		std::atomic_bool g_started{ false };

		struct handle
		{
			HINTERNET value{};
			~handle( ) { if ( value ) WinHttpCloseHandle( value ); }
		};

		std::string json_escape( const std::string& in )
		{
			std::string out;
			out.reserve( in.size( ) + 8 );
			for ( const unsigned char c : in )
			{
				if ( c == '"' || c == '\\' ) { out += '\\'; out += static_cast< char >( c ); }
				else if ( c < 0x20 ) { char tmp[ 8 ]{}; std::snprintf( tmp, sizeof( tmp ), "\\u%04x", c ); out += tmp; }
				else out += static_cast< char >( c );
			}
			return out;
		}

		// Mesma receita do movement_cloud: timeouts curtos, HTTPS, Bearer do menu_tokens.
		// Leva a conta Steam logada (id64 + nick) pra auditoria de uso: o site guarda
		// por sessao e alerta conta amphs com varias Steams / Steam em varias contas.
		bool send_once( const std::string& token )
		{
			if ( token.empty( ) ) return false;
			std::string body = std::string( "{\"kind\":\"heartbeat\",\"build\":\"" ) + __DATE__ + " " + __TIME__ + "\"";
			if ( const auto sid = steam::user::get_steam_id( ) ) body += ",\"steam_id\":\"" + std::to_string( sid ) + "\"";
			if ( const auto name = json_escape( steam::friends::get_persona_name( ) ); !name.empty( ) ) body += ",\"steam_name\":\"" + name + "\"";
			body += "}";

			handle sess{ WinHttpOpen( L"amphs.club/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0 ) };
			if ( !sess.value ) return false;
			WinHttpSetTimeouts( sess.value, 4000, 4000, 6000, 6000 );
			handle conn{ WinHttpConnect( sess.value, L"amphs.club", INTERNET_DEFAULT_HTTPS_PORT, 0 ) };
			if ( !conn.value ) return false;
			handle req{ WinHttpOpenRequest( conn.value, L"POST", L"/api/menu_event", nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE ) };
			if ( !req.value ) return false;
			DWORD redirects = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
			WinHttpSetOption( req.value, WINHTTP_OPTION_REDIRECT_POLICY, &redirects, sizeof( redirects ) );

			const std::wstring headers = L"Content-Type: application/json\r\nAccept: application/json\r\nAuthorization: Bearer " + std::wstring( token.begin( ), token.end( ) );
			if ( !WinHttpSendRequest( req.value, headers.c_str( ), static_cast< DWORD >( headers.size( ) ),
				const_cast< char* >( body.data( ) ), static_cast< DWORD >( body.size( ) ), static_cast< DWORD >( body.size( ) ), 0 ) )
				return false;
			if ( !WinHttpReceiveResponse( req.value, nullptr ) ) return false;
			DWORD status = 0, size = sizeof( status );
			WinHttpQueryHeaders( req.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX );
			return status == 200;
		}

	} // namespace

	void start( )
	{
		bool expected = false;
		if ( !g_started.compare_exchange_strong( expected, true ) ) return;

		std::thread( [ ]( )
		{
			// espera o loader entregar a sessao (token) — ate 60 s
			for ( int i = 0; i < 120 && !session::is_ready( ); ++i ) Sleep( 500 );
			if ( !session::is_ready( ) ) return;

			Sleep( k_first_delay_ms );
			for ( ;; )
			{
				const auto token = session::get( ).api_token;
				send_once( token ); // falhou = tenta de novo no proximo ciclo; 401 = sessao expirou, para de insistir? nao: o site ignora, barato
				Sleep( k_interval_ms );
			}
		} ).detach( );
	}

} // namespace heartbeat
