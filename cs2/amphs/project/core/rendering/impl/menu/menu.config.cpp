#include <pch/pch.hpp>
#include <utilities/math/math.hpp>
#include <utilities/session/session.hpp>
#include <core/settings.hpp>

#include "../../rendering.hpp"
#include "island_ui.hpp"

#include <winhttp.h>
#include <atomic>
#include <mutex>
#include <thread>
#include <unordered_map>

#pragma comment( lib, "winhttp.lib" )

namespace rendering {

	// Public configs tab — same vixy.pro cloud API the old amphs client used:
	// GET  /api/cloud_public.php?page=N                      (no auth, lists public)
	// POST /api/cloud_config.php {"action":"load_id"|"create"} (Bearer api_token)
	// POST /api/cloud_load.php   {"action":"load_id"|"load_code"} (public fallback)
	namespace cloudpub {

		struct entry
		{
			int id{};
			std::string name{};
			std::string author{};
			std::string share_code{};
		};

		inline std::mutex mtx{};
		inline std::vector<entry> list{};
		inline std::string status{};
		inline std::string pending_data{};
		inline std::string pending_name{};
		inline int pending_id{ -1 };
		inline bool has_pending{};
		inline int loaded_id{ -1 };          // render thread only
		inline bool fetched_once{};          // render thread only
		inline int confirm_delete_id{ -1 };  // render thread only
		inline int confirm_load_id{ -1 };    // render thread only
		inline float confirm_timer{};        // render thread only
		inline std::string search_buf{};
		inline std::atomic<bool> fetching{ false };
		inline std::atomic<bool> loading{ false };
		inline std::atomic<bool> publishing{ false };
		inline std::atomic<bool> need_refetch{ false };

		// estado das MINHAS configs na nuvem (action:list) — usado na aba my
		// configs pra mostrar a pill public/private/upload por linha (match por nome)
		struct mine_entry
		{
			int id{};
			bool is_public{};
		};

		inline std::unordered_map<std::string, mine_entry> mine{};  // guarded by mtx
		inline bool fetched_mine_once{};                            // render thread only
		inline std::atomic<bool> fetching_mine{ false };
		inline std::atomic<bool> need_refetch_mine{ false };

		static void set_status( std::string s )
		{
			std::scoped_lock lock{ mtx };
			status = std::move( s );
		}

		static std::string http_request( const wchar_t* verb, const wchar_t* path, const std::string& body, const std::string& token )
		{
			const auto session_h = WinHttpOpen( L"amphs.club/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0 );
			if ( !session_h )
			{
				return {};
			}

			const auto conn = WinHttpConnect( session_h, L"amphs.club", INTERNET_DEFAULT_HTTPS_PORT, 0 );
			if ( !conn )
			{
				WinHttpCloseHandle( session_h );
				return {};
			}

			const auto req = WinHttpOpenRequest( conn, verb, path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE );
			if ( !req )
			{
				WinHttpCloseHandle( conn );
				WinHttpCloseHandle( session_h );
				return {};
			}

			std::wstring hdr{ L"Content-Type: application/json" };
			if ( !token.empty( ) )
			{
				hdr += L"\r\nAuthorization: Bearer ";
				hdr += std::wstring( token.begin( ), token.end( ) );
			}

			std::string result{};

			if ( WinHttpSendRequest( req, hdr.c_str( ), static_cast< DWORD >( -1 ),
					body.empty( ) ? WINHTTP_NO_REQUEST_DATA : const_cast< char* >( body.data( ) ),
					static_cast< DWORD >( body.size( ) ), static_cast< DWORD >( body.size( ) ), 0 )
				&& WinHttpReceiveResponse( req, nullptr ) )
			{
				DWORD avail{};
				do
				{
					avail = 0;
					if ( !WinHttpQueryDataAvailable( req, &avail ) || !avail )
					{
						break;
					}

					std::vector<char> buf( avail );
					DWORD read{};
					if ( WinHttpReadData( req, buf.data( ), avail, &read ) && read )
					{
						result.append( buf.data( ), read );
					}
				} while ( avail > 0 );
			}

			WinHttpCloseHandle( req );
			WinHttpCloseHandle( conn );
			WinHttpCloseHandle( session_h );
			return result;
		}

		// PHP/mysqli often serializes ints as strings — accept both
		static int to_int( const nlohmann::json& v )
		{
			if ( v.is_number( ) )
			{
				return v.get<int>( );
			}

			if ( v.is_string( ) )
			{
				return std::atoi( v.get<std::string>( ).c_str( ) );
			}

			return 0;
		}

		static std::string json_escape( const std::string& s )
		{
			std::string r{};
			r.reserve( s.size( ) );

			for ( const auto c : s )
			{
				if ( c == '"' )
				{
					r += "\\\"";
				}
				else if ( c == '\\' )
				{
					r += "\\\\";
				}
				else if ( c == '\n' )
				{
					r += "\\n";
				}
				else
				{
					r += c;
				}
			}

			return r;
		}

		static std::string extract_config_data( const std::string& resp, std::string& err )
		{
			if ( resp.empty( ) )
			{
				err = "no response from server";
				return {};
			}

			const auto j = nlohmann::json::parse( resp, nullptr, false );
			if ( j.is_discarded( ) || !j.value( "success", false ) )
			{
				err = ( !j.is_discarded( ) && j.contains( "error" ) && j[ "error" ].is_string( ) ) ? j[ "error" ].get<std::string>( ) : "request failed";
				return {};
			}

			if ( j.contains( "config" ) && j[ "config" ].is_object( ) && j[ "config" ].contains( "data" ) && j[ "config" ][ "data" ].is_string( ) )
			{
				return j[ "config" ][ "data" ].get<std::string>( );
			}

			err = "malformed response";
			return {};
		}

		static void fetch_async( )
		{
			if ( fetching.exchange( true ) )
			{
				return;
			}

			set_status( "loading..." );

			std::thread( [ ]
			{
				const auto resp = http_request( L"GET", L"/api/cloud_public.php?page=1", {}, {} );

				std::vector<entry> fresh{};
				std::string err{};

				const auto j = nlohmann::json::parse( resp, nullptr, false );
				if ( resp.empty( ) )
				{
					err = "no response from server";
				}
				else if ( j.is_discarded( ) || !j.value( "success", false ) )
				{
					err = ( !j.is_discarded( ) && j.contains( "error" ) && j[ "error" ].is_string( ) ) ? j[ "error" ].get<std::string>( ) : "request failed";
				}
				else if ( j.contains( "configs" ) && j[ "configs" ].is_array( ) )
				{
					for ( const auto& c : j[ "configs" ] )
					{
						entry e{};
						e.id = c.contains( "id" ) ? to_int( c[ "id" ] ) : 0;
						e.name = ( c.contains( "name" ) && c[ "name" ].is_string( ) ) ? c[ "name" ].get<std::string>( ) : "unnamed";
						e.author = ( c.contains( "username" ) && c[ "username" ].is_string( ) ) ? c[ "username" ].get<std::string>( ) : "";
						e.share_code = ( c.contains( "share_code" ) && c[ "share_code" ].is_string( ) ) ? c[ "share_code" ].get<std::string>( ) : "";
						fresh.push_back( std::move( e ) );
					}
				}

				{
					std::scoped_lock lock{ mtx };
					list = std::move( fresh );
					status = err;
				}

				fetching = false;
			} ).detach( );
		}

		static void load_async( int id, std::string share_code, std::string name, std::string token )
		{
			if ( loading.exchange( true ) )
			{
				return;
			}

			set_status( "downloading " + name + "..." );

			std::thread( [ id, share_code = std::move( share_code ), name = std::move( name ), token = std::move( token ) ]
			{
				const auto body = "{\"action\":\"load_id\",\"id\":" + std::to_string( id ) + "}";

				std::string err{};
				std::string data{};

				if ( !token.empty( ) )
				{
					data = extract_config_data( http_request( L"POST", L"/api/cloud_config.php", body, token ), err );
				}

				if ( data.empty( ) )
				{
					data = extract_config_data( http_request( L"POST", L"/api/cloud_load.php", body, token ), err );
				}

				if ( data.empty( ) && !share_code.empty( ) && share_code != "null" )
				{
					const auto b2 = "{\"action\":\"load_code\",\"code\":\"" + json_escape( share_code ) + "\"}";
					data = extract_config_data( http_request( L"POST", L"/api/cloud_load.php", b2, token ), err );
				}

				if ( data.empty( ) )
				{
					set_status( err.empty( ) ? "failed to load" : err );
				}
				else
				{
					std::scoped_lock lock{ mtx };
					pending_data = std::move( data );
					pending_name = name;
					pending_id = id;
					has_pending = true;
				}

				loading = false;
			} ).detach( );
		}

		// Import a private config someone shared with you: cloud_load.php accepts a
		// private row when it's looked up by share_code (that's what the code is for).
		static void load_code_async( std::string code, std::string token )
		{
			if ( loading.exchange( true ) )
			{
				return;
			}

			set_status( "importing " + code + "..." );

			std::thread( [ code = std::move( code ), token = std::move( token ) ]
			{
				const auto body = "{\"action\":\"load_code\",\"code\":\"" + json_escape( code ) + "\"}";

				std::string err{};
				auto data = extract_config_data( http_request( L"POST", L"/api/cloud_load.php", body, token ), err );

				if ( data.empty( ) && !token.empty( ) )
				{
					data = extract_config_data( http_request( L"POST", L"/api/cloud_config.php", body, token ), err );
				}

				if ( data.empty( ) )
				{
					set_status( err.empty( ) ? "invalid or unknown code" : err );
				}
				else
				{
					std::scoped_lock lock{ mtx };
					pending_data = std::move( data );
					pending_name = code;
					pending_id = -1;
					has_pending = true;
				}

				loading = false;
			} ).detach( );
		}

		// Lista MINHAS configs na nuvem (públicas E privadas) pra aba my configs
		// saber o estado de cada nome: não enviada / private / public.
		static void fetch_mine_async( std::string token )
		{
			if ( token.empty( ) || fetching_mine.exchange( true ) )
			{
				return;
			}

			std::thread( [ token = std::move( token ) ]
			{
				const auto resp = http_request( L"POST", L"/api/cloud_config.php", "{\"action\":\"list\"}", token );

				std::unordered_map<std::string, mine_entry> fresh{};

				const auto j = nlohmann::json::parse( resp, nullptr, false );
				if ( !j.is_discarded( ) && j.value( "success", false ) && j.contains( "configs" ) && j[ "configs" ].is_array( ) )
				{
					for ( const auto& c : j[ "configs" ] )
					{
						if ( !c.contains( "name" ) || !c[ "name" ].is_string( ) )
						{
							continue;
						}

						mine_entry e{};
						e.id = c.contains( "id" ) ? to_int( c[ "id" ] ) : 0;
						e.is_public = c.contains( "is_public" ) && to_int( c[ "is_public" ] ) != 0;
						fresh[ c[ "name" ].get<std::string>( ) ] = e;
					}
				}

				{
					std::scoped_lock lock{ mtx };
					mine = std::move( fresh );
				}

				fetching_mine = false;
			} ).detach( );
		}

		// Alterna public/private de uma config MINHA na nuvem. O `update` do server
		// reescreve name+is_public+data juntos, então baixa o data atual primeiro
		// pra não sobrescrever o conteúdo salvo na nuvem só por trocar visibilidade.
		static void set_visibility_async( int id, std::string name, std::string token, bool make_public )
		{
			if ( publishing.exchange( true ) )
			{
				return;
			}

			set_status( "making " + name + ( make_public ? " public..." : " private..." ) );

			std::thread( [ id, name = std::move( name ), token = std::move( token ), make_public ]
			{
				const auto body = "{\"action\":\"load_id\",\"id\":" + std::to_string( id ) + "}";

				std::string err{};
				const auto data = extract_config_data( http_request( L"POST", L"/api/cloud_config.php", body, token ), err );

				if ( data.empty( ) )
				{
					set_status( err.empty( ) ? "failed to fetch config" : err );
					publishing = false;
					return;
				}

				const auto up = "{\"action\":\"update\",\"id\":" + std::to_string( id ) +
					",\"name\":\"" + json_escape( name ) + "\",\"is_public\":" + ( make_public ? "1" : "0" ) +
					",\"data\":\"" + json_escape( data ) + "\"}";
				const auto resp = http_request( L"POST", L"/api/cloud_config.php", up, token );

				const auto j = nlohmann::json::parse( resp, nullptr, false );
				if ( resp.empty( ) )
				{
					set_status( "no response from server" );
				}
				else if ( j.is_discarded( ) || !j.value( "success", false ) )
				{
					set_status( ( !j.is_discarded( ) && j.contains( "error" ) && j[ "error" ].is_string( ) ) ? j[ "error" ].get<std::string>( ) : "update failed" );
				}
				else
				{
					set_status( name + ( make_public ? " is now public" : " is now private" ) );
					need_refetch = true;
					need_refetch_mine = true;
				}

				publishing = false;
			} ).detach( );
		}

		// Overwrite one of YOUR cloud configs with the settings currently loaded.
		// The server's `update` rewrites name+is_public+data together, so all three go
		// (make_public preserva/define a visibilidade da row).
		static void update_async( int id, std::string name, std::string token, std::string payload, bool make_public )
		{
			if ( publishing.exchange( true ) )
			{
				return;
			}

			set_status( "saving " + name + "..." );

			std::thread( [ id, name = std::move( name ), token = std::move( token ), payload = std::move( payload ), make_public ]
			{
				const auto body = "{\"action\":\"update\",\"id\":" + std::to_string( id ) +
					",\"name\":\"" + json_escape( name ) + "\",\"is_public\":" + ( make_public ? "1" : "0" ) + ",\"data\":\"" + json_escape( payload ) + "\"}";
				const auto resp = http_request( L"POST", L"/api/cloud_config.php", body, token );

				const auto j = nlohmann::json::parse( resp, nullptr, false );
				if ( resp.empty( ) )
				{
					set_status( "no response from server" );
				}
				else if ( j.is_discarded( ) || !j.value( "success", false ) )
				{
					set_status( ( !j.is_discarded( ) && j.contains( "error" ) && j[ "error" ].is_string( ) ) ? j[ "error" ].get<std::string>( ) : "save failed" );
				}
				else
				{
					set_status( "saved " + name );
					need_refetch = true;
					need_refetch_mine = true;
				}

				publishing = false;
			} ).detach( );
		}

		static void delete_async( int id, std::string name, std::string token )
		{
			if ( publishing.exchange( true ) )
			{
				return;
			}

			set_status( "deleting " + name + "..." );

			std::thread( [ id, name = std::move( name ), token = std::move( token ) ]
			{
				const auto body = "{\"action\":\"delete\",\"id\":" + std::to_string( id ) + "}";
				const auto resp = http_request( L"POST", L"/api/cloud_config.php", body, token );

				const auto j = nlohmann::json::parse( resp, nullptr, false );
				if ( resp.empty( ) )
				{
					set_status( "no response from server" );
				}
				else if ( j.is_discarded( ) || !j.value( "success", false ) )
				{
					set_status( ( !j.is_discarded( ) && j.contains( "error" ) && j[ "error" ].is_string( ) ) ? j[ "error" ].get<std::string>( ) : "delete failed" );
				}
				else
				{
					set_status( "deleted " + name );
					need_refetch = true;
					need_refetch_mine = true;
				}

				publishing = false;
			} ).detach( );
		}

		static void publish_async( std::string name, std::string token, std::string payload, bool make_public )
		{
			if ( publishing.exchange( true ) )
			{
				return;
			}

			set_status( ( make_public ? "publishing " : "uploading " ) + name + "..." );

			std::thread( [ name = std::move( name ), token = std::move( token ), payload = std::move( payload ), make_public ]
			{
				const auto body = "{\"action\":\"create\",\"name\":\"" + json_escape( name ) +
					"\",\"is_public\":" + ( make_public ? "1" : "0" ) + ",\"data\":\"" + json_escape( payload ) + "\"}";
				const auto resp = http_request( L"POST", L"/api/cloud_config.php", body, token );

				const auto j = nlohmann::json::parse( resp, nullptr, false );
				if ( resp.empty( ) )
				{
					set_status( "no response from server" );
				}
				else if ( j.is_discarded( ) || !j.value( "success", false ) )
				{
					set_status( ( !j.is_discarded( ) && j.contains( "error" ) && j[ "error" ].is_string( ) ) ? j[ "error" ].get<std::string>( ) : "publish failed" );
				}
				else
				{
					set_status( make_public ? ( "published " + name ) : ( "uploaded " + name + " (private)" ) );
					need_refetch = true;
					need_refetch_mine = true;
				}

				publishing = false;
			} ).detach( );
		}

	} // namespace cloudpub

	namespace detail {

		std::string search_buf{};
		std::vector<std::wstring> config_list{};
		auto selected{ -1 };
		auto needs_refresh{ true };
		auto confirm_delete{ false };
		auto confirm_reset{ false };
		auto confirm_timer{ 0.0f };
		auto confirm_delete_row{ -1 };      // linha com delete pendente (pill "sure?")
		auto confirm_load_row{ -1 };        // linha com load pendente (pill "sure?")
		auto confirm_cloud_row{ -1 };       // linha com upload/toggle de visibilidade pendente
		auto confirm_save_row{ -1 };        // linha com save pendente (pill "sure?") — save sobrescreve
		auto row_confirm_timer{ 0.0f };
		auto save_flash_row{ -1 };          // linha que acabou de salvar (flash "saved")
		auto save_flash_timer{ 0.0f };      // segundos restantes do flash

		static inline bool copy_to_clipboard( const std::string& text )
		{
			if ( !OpenClipboard( nullptr ) )
			{
				return false;
			}

			EmptyClipboard( );

			const auto size = ( text.size( ) + 1 ) * sizeof( char );

			auto mem = GlobalAlloc( GMEM_MOVEABLE, size );
			if ( !mem )
			{
				CloseClipboard( );
				return false;
			}

			auto dest = GlobalLock( mem );
			if ( dest )
			{
				std::memcpy( dest, text.c_str( ), size );
				GlobalUnlock( mem );
			}

			SetClipboardData( CF_TEXT, mem );
			CloseClipboard( );
			return true;
		}

		static inline std::string paste_from_clipboard( )
		{
			if ( !OpenClipboard( nullptr ) )
			{
				return {};
			}

			std::string result{};

			auto mem = GetClipboardData( CF_TEXT );
			if ( mem )
			{
				auto data = static_cast< const char* >( GlobalLock( mem ) );
				if ( data )
				{
					result = data;
					GlobalUnlock( mem );
				}
			}

			CloseClipboard( );
			return result;
		}

		static inline void wide_to_utf8( const std::wstring& wide, char* out, int out_size )
		{
			WideCharToMultiByte( CP_UTF8, 0, wide.c_str( ), -1, out, out_size, nullptr, nullptr );
		}

		static inline std::wstring utf8_to_wide( const std::string& utf8 )
		{
			wchar_t buf[ 128 ]{};
			MultiByteToWideChar( CP_UTF8, 0, utf8.c_str( ), -1, buf, 128 );
			return buf;
		}

		static inline bool config_matches_search( const std::wstring& wname )
		{
			if ( detail::search_buf.empty( ) )
			{
				return true;
			}

			char narrow[ 128 ]{};
			wide_to_utf8( wname, narrow, sizeof( narrow ) );

			std::string lower_name{ narrow };
			std::string lower_search{ detail::search_buf };

			for ( auto& c : lower_name )
			{
				c = static_cast< char >( std::tolower( c ) );
			}

			for ( auto& c : lower_search )
			{
				c = static_cast< char >( std::tolower( c ) );
			}

			return lower_name.find( lower_search ) != std::string::npos;
		}

		static inline std::string selected_name( )
		{
			if ( detail::selected < 0 || detail::selected >= static_cast< int >( detail::config_list.size( ) ) )
			{
				return {};
			}

			char narrow[ 128 ]{};
			wide_to_utf8( detail::config_list[ detail::selected ], narrow, sizeof( narrow ) );
			return narrow;
		}

		static inline void reset_defaults( )
		{
			auto& reg = config::detail::get_registry( );

			for ( auto& f : reg.fields )
			{
				char key_str[ 12 ];
				std::snprintf( key_str, sizeof( key_str ), "%08x", f.key );

				auto def = reg.defaults.find( key_str );
				if ( def != reg.defaults.end( ) )
				{
					config::serial::json_to_field( *def, f );
				}
			}

			// Reset defaults seguem o mesmo contrato dos load/save: VACNet-safe
			// nao pode ficar desligado sem decisao consciente. apply_blank_profile
			// zera xui::setting (safe mode inclusive); re-liga aqui como o load faz.
			settings::g_misc.safe_mode.value = true;
			settings::finalize_binds( );
		}

	} // namespace detail

	void menu::draw_config( float group_w )
	{
		( void )group_w;

		if ( this->m_subtab == 1 )
		{
			this->draw_config_public( );
			return;
		}

		if ( detail::needs_refresh )
		{
			detail::config_list = config::registry::list( );
			detail::needs_refresh = false;

			if ( detail::selected >= static_cast< int >( detail::config_list.size( ) ) )
			{
				detail::selected = -1;
			}
		}

		const auto dt = xdraw::delta_time( );

		if ( detail::confirm_delete || detail::confirm_reset )
		{
			detail::confirm_timer += dt;

			if ( detail::confirm_timer > 3.0f )
			{
				detail::confirm_delete = false;
				detail::confirm_reset = false;
			}
		}

		auto& dl = xui::draw::current( );
		const auto& s = xui::ctx( ).style;
		const auto& input = xui::ctx( ).input;

		// pill de acao por linha — mesmo visual do public import. `active` tinge a
		// pill com o accent (estado "public" da pill de visibilidade).
		// Island: chip (branco 10%, raio 9). danger = rosado; active = tinta da cor
		// de controle (estado "Public" da pill de visibilidade).
		auto row_pill = [ & ]( const xui::rect& r, const char* label, std::uintptr_t anim_id, bool danger, bool active = false ) -> bool
			{
				return island::chip( anim_id, r, label,
					danger ? island::chip_kind::danger : active ? island::chip_kind::tint : island::chip_kind::plain, 1.0f, true, nullptr, 9.0f );
			};

		if ( detail::confirm_delete_row >= 0 || detail::confirm_load_row >= 0 || detail::confirm_cloud_row >= 0 || detail::confirm_save_row >= 0 )
		{
			detail::row_confirm_timer += dt;
			if ( detail::row_confirm_timer > 3.0f )
			{
				detail::confirm_delete_row = -1;
				detail::confirm_load_row = -1;
				detail::confirm_cloud_row = -1;
				detail::confirm_save_row = -1;
			}
		}

		if ( detail::save_flash_row >= 0 )
		{
			detail::save_flash_timer -= dt;
			if ( detail::save_flash_timer <= 0.0f )
			{
				detail::save_flash_row = -1;
			}
		}

		// estado das minhas configs na nuvem — alimenta a pill public/private/upload
		const auto token = session::api_token( );

		if ( !token.empty( ) && ( cloudpub::need_refetch_mine.exchange( false ) || !cloudpub::fetched_mine_once ) )
		{
			cloudpub::fetched_mine_once = true;
			cloudpub::fetch_mine_async( token );
		}

		std::unordered_map<std::string, cloudpub::mine_entry> mine{};
		std::string status{};
		{
			std::scoped_lock lock{ cloudpub::mtx };
			mine = cloudpub::mine;
			status = cloudpub::status;
		}

		// Island: um card de vidro com o titulo dentro (o mesmo begin_child das
		// outras paginas). A lista e so uma coluna rolavel, sem fundo proprio; as
		// linhas tem um fundo sutil e os campos/botoes sao chips.
		const island::chip_style chips;
		xui::layout::set_cursor( this->m_body_x - this->m_x, this->m_body_y - this->m_y );

		if ( !xui::begin_child( "My Configs##cfg_panel", island::body_width( this->m_body_x, this->m_body_w, this->m_x, this->m_w ), this->m_body_h, false ) )
		{
			return;
		}

		xui::text_input( "##cfg_search", detail::search_buf, 64, "Search configs, or type a name to save..." );

		constexpr auto btn_h{ 28.0f };
		constexpr auto status_h{ 18.0f };
		const auto [ avail_w, avail_h ] = xui::layout::avail( );
		const auto list_h = std::max( 80.0f, avail_h - btn_h - status_h - s.item_spacing_y * 2.0f );

		if ( xui::begin_column( "##cfg_list", avail_w, list_h ) )
		{
			// largura da coluna inteira: no card de vidro a scrollbar cai no pad do card
			const auto row_w = std::min( xui::layout::current_window( )->bounds.w, avail_w );
			constexpr auto row_h{ 34.0f };
			auto visible_rows{ 0 };

			for ( auto i = 0; i < static_cast< int >( detail::config_list.size( ) ); ++i )
			{
				const auto& wname = detail::config_list[ i ];

				if ( !detail::config_matches_search( wname ) )
				{
					continue;
				}

				char narrow[ 128 ]{};
				detail::wide_to_utf8( wname, narrow, sizeof( narrow ) );

				const auto row = xui::layout::item( row_w, row_h );
				const auto is_selected = ( detail::selected == i );
				const auto is_hovered = input.in_rect( row );

				// pills cloud/load/save/delete na borda direita — testadas ANTES do
				// clique da linha; cloud, load e delete pedem confirmacao ("sure?").
				// Delete fica separado dos outros (vao maior) e em tom de perigo
				constexpr auto pill_w{ 50.0f };
				constexpr auto cloud_w{ 62.0f };
				constexpr auto pill_h{ 22.0f };
				const auto pill_y = std::floor( row.y + ( row.h - pill_h ) * 0.5f );
				const xui::rect btn_delete{ row.right( ) - pill_w - 6.0f, pill_y, pill_w, pill_h };
				const xui::rect btn_save{ btn_delete.x - pill_w - 14.0f, pill_y, pill_w, pill_h };
				const xui::rect btn_load{ btn_save.x - pill_w - 4.0f, pill_y, pill_w, pill_h };
				const xui::rect btn_cloud{ btn_load.x - cloud_w - 4.0f, pill_y, cloud_w, pill_h };
				auto consumed_click{ false };

				// estado desta config na nuvem (match por nome)
				const auto it_mine = mine.find( narrow );
				const auto on_cloud = it_mine != mine.end( );
				const auto is_public = on_cloud && it_mine->second.is_public;

				const auto hover_anim = xui::anim::lerp( xui::fnv1a( "cfgrow" ) + i, is_hovered ? 1.0f : 0.0f, 14.0f );
				const auto sel_anim = xui::anim::lerp( xui::fnv1a( "cfgsel" ) + i, is_selected ? 1.0f : 0.0f, 10.0f );

				// Linha: fundo sutil. Selecionada = um pouco mais clara, com filete. A
				// config ATIVA (a que esta carregada) leva tinta da cor de controle, um
				// ponto e a etiqueta "Active" ao lado do nome.
				const auto is_active = !widgets::s_config_name.empty( ) && widgets::s_config_name == narrow;
				const auto act_anim = xui::anim::lerp( xui::fnv1a( "cfgact" ) + i, is_active ? 1.0f : 0.0f, 10.0f, is_active ? 1.0f : 0.0f );
				dl.rect_filled( row.x, row.y, row.w, row.h, tokens::col_text.alpha( static_cast< std::uint8_t >( 10.0f + 8.0f * hover_anim + 10.0f * sel_anim ) ), xdraw::corner_radius{ 10.0f } );
				if ( act_anim > 0.01f )
				{
					dl.rect_filled( row.x, row.y, row.w, row.h, s.control_on.alpha( static_cast< std::uint8_t >( 62.0f * act_anim ) ), xdraw::corner_radius{ 10.0f } );
					dl.circle_filled( row.x + 14.0f, std::floor( row.y + row.h * 0.5f ), 3.5f, tokens::col_accent.alpha( static_cast< std::uint8_t >( 255.0f * act_anim ) ) );
				}
				if ( sel_anim > 0.01f )
				{
					dl.rect( row.x, row.y, row.w, row.h, tokens::col_text.alpha( static_cast< std::uint8_t >( 44.0f * sel_anim ) ), xdraw::corner_radius{ 10.0f }, 1.0f );
				}

				const auto name_x = std::floor( row.x + 12.0f + 14.0f * act_anim );
				const auto name_t = xui::truncate( narrow, std::max( 20.0f, btn_cloud.x - name_x - 12.0f - ( is_active ? 60.0f : 0.0f ) ) );
				const auto [ tw, th ] = xdraw::measure_text( name_t );
				const auto text_col = xui::lerp( tokens::col_text_dim, tokens::col_text, std::max( hover_anim, std::max( sel_anim, act_anim ) ) );

				dl.text( name_x, std::floor( row.y + ( row.h - th ) * 0.5f ), name_t, text_col );
				if ( act_anim > 0.01f )
				{
					auto* f_tag = g_fonts.menu_heading;
					const auto [ aw, ah ] = xdraw::measure_text( "Active", f_tag );
					const xui::rect tag{ std::floor( name_x + tw + 9.0f ), std::floor( row.y + ( row.h - 18.0f ) * 0.5f ), std::floor( aw + 14.0f ), 18.0f };
					dl.rect_filled( tag.x, tag.y, tag.w, tag.h, tokens::col_accent.alpha( static_cast< std::uint8_t >( 48.0f * act_anim ) ), xdraw::corner_radius{ 9.0f } );
					dl.text( std::floor( tag.x + 7.0f ), std::floor( tag.y + ( tag.h - ah ) * 0.5f ), "Active", tokens::col_accent.alpha( static_cast< std::uint8_t >( 255.0f * act_anim ) ), f_tag );
				}

				// pill de visibilidade: SO "public" <-> "private", com "sure?".
				// public = aparece na lista public configs; private = sai de la.
				// Config que nunca subiu pra nuvem conta como private; tornar public
				// sobe/atualiza os settings DELA na nuvem com is_public=1.
				const auto cloud_confirm = ( detail::confirm_cloud_row == i );
				const auto* cloud_label = cloud_confirm ? "Sure?" : ( is_public ? "Public" : "Private" );

				if ( row_pill( btn_cloud, cloud_label, xui::fnv1a( "cfgcloud" ) + i, false, is_public && !cloud_confirm ) )
				{
					if ( cloud_confirm )
					{
						detail::confirm_cloud_row = -1;

						if ( token.empty( ) )
						{
							cloudpub::set_status( "not logged in" );
						}
						else if ( !cloudpub::publishing )
						{
							if ( is_public )
							{
								// public -> private: some da lista public (data preservado)
								cloudpub::set_visibility_async( it_mine->second.id, narrow, token, false );
							}
							else
							{
								// private -> public: carrega ESTA config e sobe os
								// settings dela como publica (atualiza a row se ja existir)
								config::registry::load( wname );
								// Config salvo nao destrava o semi: safe mode volta ligado.
								settings::g_misc.safe_mode.value = true;
								settings::finalize_binds( );
								detail::selected = i;
								widgets::s_config_name = narrow;

								const auto payload = config::export_share( narrow );
								if ( payload.empty( ) )
								{
									cloudpub::set_status( "export failed" );
								}
								else if ( on_cloud )
								{
									cloudpub::update_async( it_mine->second.id, narrow, token, payload, true );
								}
								else
								{
									cloudpub::publish_async( narrow, token, payload, true );
								}
							}
						}
					}
					else
					{
						detail::confirm_cloud_row = i;
						detail::confirm_delete_row = -1;
						detail::confirm_load_row = -1;
						detail::confirm_save_row = -1;
						detail::row_confirm_timer = 0.0f;
					}

					consumed_click = true;
				}

				// load = carrega esta config, com confirmacao "sure?" igual o delete
				const auto loading = ( detail::confirm_load_row == i );

				if ( row_pill( btn_load, loading ? "Sure?" : "Load", xui::fnv1a( "cfgload" ) + i, false ) )
				{
					if ( loading )
					{
						detail::selected = i;
						config::registry::load( wname );
								// Config salvo nao destrava o semi: safe mode volta ligado.
								settings::g_misc.safe_mode.value = true;
						settings::finalize_binds( );
						widgets::s_config_name = narrow;
						detail::confirm_load_row = -1;
					}
					else
					{
						detail::confirm_load_row = i;
						detail::confirm_delete_row = -1;
						detail::confirm_cloud_row = -1;
						detail::confirm_save_row = -1;
						detail::row_confirm_timer = 0.0f;
					}

					consumed_click = true;
				}

				// save = sobrescreve esta config com os settings atuais. Como e' destrutivo
				// (perde a versao anterior), pede confirmacao: 1o clique vira "sure?", 2o
				// clique salva de fato. Timer de 3s reseta a confirmacao (compartilhado
				// com delete/load/cloud). Ao salvar, a pill pisca verde com "saved" por ~1s.
				const auto flashing_save = ( detail::save_flash_row == i ) && detail::save_flash_timer > 0.0f;
				const auto saving = ( detail::confirm_save_row == i );

				if ( flashing_save )
				{
					const auto f = std::clamp( detail::save_flash_timer, 0.0f, 1.0f );
					constexpr xdraw::color green{ 90, 205, 130, 255 };

					dl.rect_filled( btn_save.x, btn_save.y, btn_save.w, btn_save.h, green.alpha( static_cast< std::uint8_t >( 220.0f * f ) ), xdraw::corner_radius{ 9.0f } );

					auto* f_pill = island::font_regular( );
					const auto [ sw, sh ] = xdraw::measure_text( "Saved", f_pill );
					dl.text( std::floor( btn_save.x + ( btn_save.w - sw ) * 0.5f ), std::floor( btn_save.y + ( btn_save.h - sh ) * 0.5f ), "Saved", xui::lerp( tokens::col_dark, xdraw::color{ 255, 255, 255, 255 }, f ), f_pill );

					// enquanto piscando "saved", clicar de novo pede confirmacao pra
					// re-salvar (mesmo padrao — nao sobrescreve sem sure)
					if ( btn_save.contains( input.mouse_x, input.mouse_y ) && input.mouse_clicked && !xui::ctx( ).overlay_blocking( ) )
					{
						detail::confirm_save_row = i;
						detail::confirm_delete_row = -1;
						detail::confirm_load_row = -1;
						detail::confirm_cloud_row = -1;
						detail::row_confirm_timer = 0.0f;
						consumed_click = true;
					}
				}
				else if ( row_pill( btn_save, saving ? "Sure?" : "Save", xui::fnv1a( "cfgsave" ) + i, saving ) )
				{
					if ( saving )
					{
						config::registry::save( wname );
						detail::needs_refresh = true;
						detail::save_flash_row = i;
						detail::save_flash_timer = 1.0f;
						detail::confirm_save_row = -1;
					}
					else
					{
						detail::confirm_save_row = i;
						detail::confirm_delete_row = -1;
						detail::confirm_load_row = -1;
						detail::confirm_cloud_row = -1;
						detail::row_confirm_timer = 0.0f;
					}
					consumed_click = true;
				}

				const auto deleting = ( detail::confirm_delete_row == i );

				if ( row_pill( btn_delete, deleting ? "Sure?" : "Delete", xui::fnv1a( "cfgdel" ) + i, true ) )
				{
					if ( deleting )
					{
						config::registry::remove( wname );

						// se essa config existe na nuvem, apaga la tambem — delete
						// remove a config POR COMPLETO (local + sua copia na nuvem)
						if ( on_cloud && !token.empty( ) && !cloudpub::publishing )
						{
							cloudpub::delete_async( it_mine->second.id, narrow, token );
						}

						if ( detail::selected == i )
						{
							detail::selected = -1;
						}
						detail::needs_refresh = true;
						detail::confirm_delete_row = -1;
					}
					else
					{
						detail::confirm_delete_row = i;
						detail::confirm_load_row = -1;
						detail::confirm_cloud_row = -1;
						detail::confirm_save_row = -1;
						detail::row_confirm_timer = 0.0f;
					}

					consumed_click = true;
				}

				// clicar no nome so seleciona (destaca) — carregar e' pela pill load
				if ( is_hovered && input.mouse_clicked && !consumed_click && !xui::ctx( ).overlay_blocking( ) )
				{
					detail::selected = i;
					detail::confirm_reset = false;
					detail::confirm_delete_row = -1;
					detail::confirm_load_row = -1;
					detail::confirm_cloud_row = -1;
					detail::confirm_save_row = -1;
				}

				visible_rows++;
			}

			if ( visible_rows == 0 )
			{
				const auto row = xui::layout::item( row_w, row_h );
				dl.text( row.x + 10.0f, row.y + 9.0f, detail::config_list.empty( ) ? "No configs found" : "No matches", tokens::col_text_dim );
			}

			xui::end_column( );
		}

		// status das operacoes de nuvem (upload/toggle) — mesmo lugar da aba public
		{
			const auto st = xui::layout::item( avail_w, status_h );
			if ( !status.empty( ) )
			{
				status[ 0 ] = static_cast< char >( std::toupper( static_cast< unsigned char >( status[ 0 ] ) ) );
				dl.text( st.x + 2.0f, st.y, xui::truncate( status, avail_w - 4.0f ), tokens::col_text_dim );
			}
		}

		// bottom: reset + save — load/delete/visibilidade sao por linha
		const auto btn_w = ( avail_w - s.item_spacing_x ) / 2.0f;

		if ( detail::confirm_reset )
		{
			if ( xui::button( "confirm", btn_w, btn_h ) )
			{
				detail::reset_defaults( );
				detail::confirm_reset = false;
			}
		}
		else if ( xui::button( "reset", btn_w, btn_h ) )
		{
			detail::confirm_reset = true;
			detail::confirm_delete = false;
			detail::confirm_timer = 0.0f;
		}

		xui::layout::same_line( );

		// save: salva os settings ATUAIS numa config com o nome digitado no search
		// (cria se nao existir, sobrescreve se ja existir). Nuvem e' SO pela pill
		// public/private da linha — este botao nao toca na nuvem.
		bool save_clicked{};
		{
			const island::accent_button_style primary;
			save_clicked = xui::button( "save", btn_w, btn_h );
		}
		if ( save_clicked )
		{
			auto name = !detail::search_buf.empty( ) ? detail::search_buf : detail::selected_name( );
			while ( !name.empty( ) && ( name.back( ) == ' ' || name.back( ) == '\t' ) )
			{
				name.pop_back( );
			}

			if ( name.empty( ) )
			{
				cloudpub::set_status( "type a name or select a config" );
			}
			else
			{
				const auto wname = detail::utf8_to_wide( name );

				// seleciona a linha se o nome ja existir na lista
				for ( auto i = 0; i < static_cast< int >( detail::config_list.size( ) ); ++i )
				{
					if ( detail::config_list[ i ] == wname )
					{
						detail::selected = i;
						break;
					}
				}

				config::registry::save( wname );
				detail::needs_refresh = true;
				widgets::s_config_name = name;
				cloudpub::set_status( "saved " + name );
			}
		}

		xui::end_child( );
	}

	void menu::draw_config_public( )
	{
		auto& dl = xui::draw::current( );
		const auto& s = xui::ctx( ).style;
		const auto& input = xui::ctx( ).input;

		// apply a finished download on the render thread (import touches live settings)
		{
			std::string data{};
			std::string name{};
			auto id{ -1 };

			{
				std::scoped_lock lock{ cloudpub::mtx };
				if ( cloudpub::has_pending )
				{
					data.swap( cloudpub::pending_data );
					name.swap( cloudpub::pending_name );
					id = cloudpub::pending_id;
					cloudpub::has_pending = false;
				}
			}

			if ( !data.empty( ) )
			{
				const auto result = config::import_auto( data );
				if ( result.success )
				{
					// Mesma regra dos load locais: safe mode volta ligado pra
					// nao perder o guarda VACNet quando o import vem de outra
					// pessoa (public config / share code).
					settings::g_misc.safe_mode.value = true;
					settings::finalize_binds( );
					cloudpub::loaded_id = id;
					cloudpub::set_status( "loaded " + name );
					widgets::s_config_name = name;
				}
				else
				{
					cloudpub::set_status( "incompatible config (old format)" );
				}
			}
		}

		if ( cloudpub::need_refetch.exchange( false ) || !cloudpub::fetched_once )
		{
			cloudpub::fetched_once = true;
			cloudpub::fetch_async( );
		}

		if ( cloudpub::confirm_delete_id >= 0 || cloudpub::confirm_load_id >= 0 )
		{
			cloudpub::confirm_timer += xdraw::delta_time( );

			if ( cloudpub::confirm_timer > 3.0f )
			{
				cloudpub::confirm_delete_id = -1;
				cloudpub::confirm_load_id = -1;
			}
		}

		const auto me = session::get( ).username;
		const auto token = session::api_token( );

		// estado das minhas configs na nuvem — usado pra esconder as MINHAS rows
		// privadas caso o server (versao antiga) liste elas no public
		if ( !token.empty( ) && ( cloudpub::need_refetch_mine.exchange( false ) || !cloudpub::fetched_mine_once ) )
		{
			cloudpub::fetched_mine_once = true;
			cloudpub::fetch_mine_async( token );
		}

		auto is_mine = [ &me ]( const std::string& author )
			{
				if ( me.empty( ) || author.empty( ) || author.size( ) != me.size( ) )
				{
					return false;
				}

				for ( std::size_t i = 0; i < me.size( ); ++i )
				{
					if ( std::tolower( static_cast< unsigned char >( me[ i ] ) ) != std::tolower( static_cast< unsigned char >( author[ i ] ) ) )
					{
						return false;
					}
				}

				return true;
			};

		// small pill used for the per-row owner actions
		auto row_pill = [ & ]( const xui::rect& r, const char* label, std::uintptr_t anim_id, bool danger ) -> bool
			{
				return island::chip( anim_id, r, label, danger ? island::chip_kind::danger : island::chip_kind::plain, 1.0f, true, nullptr, 9.0f );
			};

		// Island: mesmo card de vidro da aba My Configs
		const island::chip_style chips;
		xui::layout::set_cursor( this->m_body_x - this->m_x, this->m_body_y - this->m_y );

		if ( !xui::begin_child( "Public Configs##pubcfg_panel", island::body_width( this->m_body_x, this->m_body_w, this->m_x, this->m_w ), this->m_body_h, false ) )
		{
			return;
		}

		xui::text_input( "##pubcfg_search", cloudpub::search_buf, 64, "Search public configs, or type a name to publish..." );

		constexpr auto btn_h{ 28.0f };
		constexpr auto status_h{ 18.0f };
		const auto [ avail_w, avail_h ] = xui::layout::avail( );
		const auto list_h = std::max( 80.0f, avail_h - btn_h - status_h - s.item_spacing_y * 2.0f );

		std::vector<cloudpub::entry> rows{};
		std::unordered_map<std::string, cloudpub::mine_entry> mine{};
		std::string status{};
		{
			std::scoped_lock lock{ cloudpub::mtx };
			rows = cloudpub::list;
			mine = cloudpub::mine;
			status = cloudpub::status;
		}

		// o cloud_public.php antigo do server nao filtra is_public — esconde aqui
		// qualquer row MINHA que a action:list diz ser privada
		auto is_my_private = [ &mine ]( int id )
			{
				for ( const auto& [ n, m ] : mine )
				{
					if ( m.id == id )
					{
						return !m.is_public;
					}
				}

				return false;
			};

		auto matches_search = [ ]( const cloudpub::entry& e )
			{
				if ( cloudpub::search_buf.empty( ) )
				{
					return true;
				}

				auto lower = [ ]( std::string v )
					{
						for ( auto& c : v )
						{
							c = static_cast< char >( std::tolower( static_cast< unsigned char >( c ) ) );
						}
						return v;
					};

				const auto needle = lower( cloudpub::search_buf );
				return lower( e.name ).find( needle ) != std::string::npos || lower( e.author ).find( needle ) != std::string::npos;
			};

		if ( xui::begin_column( "##pubcfg_list", avail_w, list_h ) )
		{
			const auto row_w = std::min( xui::layout::current_window( )->bounds.w, avail_w );
			constexpr auto row_h{ 34.0f };
			auto visible_rows{ 0 };

			for ( auto i = 0; i < static_cast< int >( rows.size( ) ); ++i )
			{
				const auto& e = rows[ i ];

				if ( !matches_search( e ) || is_my_private( e.id ) )
				{
					continue;
				}

				const auto row = xui::layout::item( row_w, row_h );
				const auto is_loaded = ( cloudpub::loaded_id == e.id );
				const auto is_hovered = input.in_rect( row );
				const auto owned = is_mine( e.author );

				// acoes na borda direita, testadas ANTES do clique da linha. Dono =
				// load/save/delete; quem nao e dono so tem load. load pede "sure?".
				constexpr auto pill_w{ 50.0f };
				constexpr auto pill_h{ 22.0f };
				const auto pill_y = std::floor( row.y + ( row.h - pill_h ) * 0.5f );

				xui::rect btn_delete{};
				xui::rect btn_save{};
				xui::rect btn_load{};
				auto consumed_click{ false };

				if ( owned )
				{
					// Delete separado dos outros, em tom de perigo
					btn_delete = { row.right( ) - pill_w - 6.0f, pill_y, pill_w, pill_h };
					btn_save = { btn_delete.x - pill_w - 14.0f, pill_y, pill_w, pill_h };
					btn_load = { btn_save.x - pill_w - 4.0f, pill_y, pill_w, pill_h };
				}
				else
				{
					btn_load = { row.right( ) - pill_w - 6.0f, pill_y, pill_w, pill_h };
				}

				const auto hover_anim = xui::anim::lerp( xui::fnv1a( "pubcfgrow" ) + i, is_hovered ? 1.0f : 0.0f, 14.0f );
				const auto sel_anim = xui::anim::lerp( xui::fnv1a( "pubcfgsel" ) + i, is_loaded ? 1.0f : 0.0f, 10.0f );

				// linha: fundo sutil; a config carregada daqui (ativa) leva tinta da cor
				// de controle, um ponto e a etiqueta "Active"
				dl.rect_filled( row.x, row.y, row.w, row.h, tokens::col_text.alpha( static_cast< std::uint8_t >( 10.0f + 8.0f * hover_anim ) ), xdraw::corner_radius{ 10.0f } );
				if ( sel_anim > 0.01f )
				{
					dl.rect_filled( row.x, row.y, row.w, row.h, s.control_on.alpha( static_cast< std::uint8_t >( 62.0f * sel_anim ) ), xdraw::corner_radius{ 10.0f } );
					dl.circle_filled( row.x + 14.0f, std::floor( row.y + row.h * 0.5f ), 3.5f, tokens::col_accent.alpha( static_cast< std::uint8_t >( 255.0f * sel_anim ) ) );
				}

				// autor (so p/ configs de outras pessoas) fica a esquerda da pill load
				auto name_right = btn_load.x - 12.0f;
				if ( !owned && !e.author.empty( ) )
				{
					const auto by = "by " + e.author;
					const auto [ aw, ah ] = xdraw::measure_text( by );
					dl.text( std::floor( btn_load.x - aw - 10.0f ), std::floor( row.y + ( row.h - ah ) * 0.5f ), by, tokens::col_text_dim );
					name_right = btn_load.x - aw - 22.0f;
				}

				const auto name_x = std::floor( row.x + 12.0f + 14.0f * sel_anim );
				const auto name_t = xui::truncate( e.name, std::max( 20.0f, name_right - name_x - ( is_loaded ? 60.0f : 0.0f ) ) );
				const auto [ tw, th ] = xdraw::measure_text( name_t );
				const auto text_col = xui::lerp( tokens::col_text_dim, tokens::col_text, std::max( hover_anim, sel_anim ) );

				dl.text( name_x, std::floor( row.y + ( row.h - th ) * 0.5f ), name_t, text_col );
				if ( sel_anim > 0.01f )
				{
					auto* f_tag = g_fonts.menu_heading;
					const auto [ gw, gh ] = xdraw::measure_text( "Active", f_tag );
					const xui::rect tag{ std::floor( name_x + tw + 9.0f ), std::floor( row.y + ( row.h - 18.0f ) * 0.5f ), std::floor( gw + 14.0f ), 18.0f };
					dl.rect_filled( tag.x, tag.y, tag.w, tag.h, tokens::col_accent.alpha( static_cast< std::uint8_t >( 48.0f * sel_anim ) ), xdraw::corner_radius{ 9.0f } );
					dl.text( std::floor( tag.x + 7.0f ), std::floor( tag.y + ( tag.h - gh ) * 0.5f ), "Active", tokens::col_accent.alpha( static_cast< std::uint8_t >( 255.0f * sel_anim ) ), f_tag );
				}

				// load (dono e nao-dono): baixa e aplica a config, com "sure?"
				const auto loading_this = ( cloudpub::confirm_load_id == e.id );

				if ( row_pill( btn_load, loading_this ? "Sure?" : "Load", xui::fnv1a( "pubload" ) + i, false ) )
				{
					if ( loading_this )
					{
						if ( !cloudpub::loading )
						{
							cloudpub::load_async( e.id, e.share_code, e.name, token );
						}

						cloudpub::confirm_load_id = -1;
					}
					else
					{
						cloudpub::confirm_load_id = e.id;
						cloudpub::confirm_delete_id = -1;
						cloudpub::confirm_timer = 0.0f;
					}

					consumed_click = true;
				}

				if ( owned )
				{
					const auto deleting = ( cloudpub::confirm_delete_id == e.id );
					const auto busy = cloudpub::publishing.load( );

					if ( row_pill( btn_save, "Save", xui::fnv1a( "pubsave" ) + i, false ) && !busy )
					{
						const auto payload = config::export_share( e.name );

						if ( token.empty( ) )
						{
							cloudpub::set_status( "not logged in" );
						}
						else if ( payload.empty( ) )
						{
							cloudpub::set_status( "export failed" );
						}
						else
						{
							// rows visiveis aqui sao publicas — mantem publica
							cloudpub::update_async( e.id, e.name, token, payload, true );
						}

						consumed_click = true;
					}

					if ( row_pill( btn_delete, deleting ? "Sure?" : "Delete", xui::fnv1a( "pubdel" ) + i, true ) )
					{
						if ( deleting )
						{
							if ( !busy )
							{
								cloudpub::delete_async( e.id, e.name, token );
							}

							cloudpub::confirm_delete_id = -1;
						}
						else
						{
							cloudpub::confirm_delete_id = e.id;
							cloudpub::confirm_load_id = -1;
							cloudpub::confirm_timer = 0.0f;
						}

						consumed_click = true;
					}
				}

				visible_rows++;
			}

			if ( visible_rows == 0 )
			{
				const auto row = xui::layout::item( row_w, row_h );
				const auto* empty_text = cloudpub::fetching ? "Loading..." : ( rows.empty( ) ? "No public configs" : "No matches" );
				dl.text( row.x + 10.0f, row.y + 9.0f, empty_text, tokens::col_text_dim );
			}

			xui::end_column( );
		}

		{
			const auto st = xui::layout::item( avail_w, status_h );
			if ( !status.empty( ) )
			{
				status[ 0 ] = static_cast< char >( std::toupper( static_cast< unsigned char >( status[ 0 ] ) ) );
				dl.text( st.x + 2.0f, st.y, xui::truncate( status, avail_w - 4.0f ), tokens::col_text_dim );
			}
		}

		const auto btn_w = ( avail_w - s.item_spacing_x ) / 2.0f;

		if ( xui::button( "refresh", btn_w, btn_h ) && !cloudpub::fetching )
		{
			cloudpub::fetch_async( );
		}

		xui::layout::same_line( );

		// publishes the CURRENT settings as a public cloud config named after the search box
		bool publish_clicked{};
		{
			const island::accent_button_style primary;
			publish_clicked = xui::button( "publish", btn_w, btn_h );
		}
		if ( publish_clicked && !cloudpub::publishing )
		{
			const auto name = cloudpub::search_buf;

			if ( token.empty( ) )
			{
				cloudpub::set_status( "not logged in" );
			}
			else if ( name.empty( ) )
			{
				cloudpub::set_status( "type a name in the search box first" );
			}
			else
			{
				const auto payload = config::export_share( name );
				if ( payload.empty( ) )
				{
					cloudpub::set_status( "export failed" );
				}
				else
				{
					// aba public: publicar aqui e' explicitamente tornar publica
					cloudpub::publish_async( name, token, payload, true );
				}
			}
		}

		xui::end_child( );
	}


	// ------------------------------------------------------------------
	// Topo direito do menu (visual minimalista, teste 2026-10-05): uma pilula
	// com [salvar | nome da config  v]. Salvar grava direto na config ativa
	// (sem "sure?", e' a acao que o usuario quer na mao); a seta abre a lista
	// das configs locais e clicar numa carrega igual a pill "load" da aba.
	// ------------------------------------------------------------------
	namespace cfg_switch {

		inline float save_flash{};    // segundos restantes do check verde
		inline bool save_ok{ true };

		static void load_index( int i )
		{
			if ( i < 0 || i >= static_cast< int >( detail::config_list.size( ) ) )
			{
				return;
			}

			const auto& wname = detail::config_list[ i ];
			char narrow[ 128 ]{};
			detail::wide_to_utf8( wname, narrow, sizeof( narrow ) );

			config::registry::load( wname );
			// Config salvo nao destrava o semi: safe mode volta ligado.
			settings::g_misc.safe_mode.value = true;
			settings::finalize_binds( );
			detail::selected = i;
			widgets::s_config_name = narrow;
		}

		class list_overlay : public xui::overlay
		{
		public:
			list_overlay( std::uintptr_t id, const xui::rect& anchor ) : overlay{ id, anchor } {}

			[[nodiscard]] bool hit_test( float x, float y ) const override
			{
				return this->list_rect( ).contains( x, y ) || this->m_anchor.contains( x, y );
			}

			bool process_input( const xui::input_state& input ) override
			{
				// m_anim so anda no render, que vem depois do process: 0 = o mesmo
				// clique que abriu a lista, nao pode fecha-la de novo
				if ( this->m_closing || this->m_anim <= 0.0f )
				{
					return false;
				}

				const auto r = this->list_rect( );
				const auto clicked = input.mouse_clicked || input.rmb_clicked;

				if ( clicked && this->m_anchor.contains( input.mouse_x, input.mouse_y ) )
				{
					// a propria pilula fecha (o draw do topo nao reabre: overlay ainda vivo)
					this->m_closing = true;
					return true;
				}

				if ( clicked && !r.contains( input.mouse_x, input.mouse_y ) )
				{
					this->m_closing = true;
					return false;
				}

				if ( input.mouse_clicked )
				{
					const auto n = static_cast< int >( detail::config_list.size( ) );
					for ( int i = 0; i < n; ++i )
					{
						if ( this->row_rect( r, i ).contains( input.mouse_x, input.mouse_y ) )
						{
							load_index( i );
							this->m_closing = true;
							return true;
						}
					}
				}

				return r.contains( input.mouse_x, input.mouse_y );
			}

			void render( const xui::style& style, const xui::input_state& input ) override
			{
				const auto dt = xdraw::delta_time( );
				this->m_anim = std::clamp( this->m_anim + ( this->m_closing ? -dt / 0.10f : dt / 0.12f ), 0.0f, 1.0f );
				if ( this->m_closing && this->m_anim <= 0.001f )
				{
					this->m_closed = true;
					return;
				}

				const auto a = this->m_anim;
				const auto col = [ a ]( xdraw::color c ) { return c.alpha( static_cast< std::uint8_t >( c.a * a ) ); };
				const auto r = this->list_rect( );
				auto& dl = xdraw::get( xdraw::layer::top );

				dl.rect_filled( r.x, r.y, r.w, r.h, col( tokens::col_elevated.alpha( 245 ) ), xdraw::corner_radius{ 8.0f } );
				dl.rect( r.x, r.y, r.w, r.h, col( tokens::col_text.alpha( 22 ) ), xdraw::corner_radius{ 8.0f }, 1.0f );

				const auto n = static_cast< int >( detail::config_list.size( ) );
				dl.push_clip( r.x, r.y, r.w, r.h );
				if ( n == 0 )
				{
					const char* empty = "no configs";
					const auto [ tw, th ] = xdraw::measure_text( empty );
					dl.text( std::floor( r.x + ( r.w - tw ) * 0.5f ), std::floor( r.y + ( r.h - th ) * 0.5f ), empty, col( style.text_dim ) );
				}
				for ( int i = 0; i < std::min( n, k_max_rows ); ++i )
				{
					const auto row = this->row_rect( r, i );
					const auto hovered = row.contains( input.mouse_x, input.mouse_y );
					const auto active = ( i == detail::selected );

					if ( hovered || active )
					{
						dl.rect_filled( row.x, row.y, row.w, row.h,
							col( active ? tokens::col_accent.alpha( 40 ) : tokens::col_text.alpha( 12 ) ), xdraw::corner_radius{ 5.0f } );
					}

					char narrow[ 128 ]{};
					detail::wide_to_utf8( detail::config_list[ i ], narrow, sizeof( narrow ) );
					const std::string full{ narrow };
					const std::string label{ xui::truncate( full, row.w - 16.0f ) };
					const auto [ tw, th ] = xdraw::measure_text( label );
					dl.text( std::floor( row.x + 8.0f ), std::floor( row.y + ( row.h - th ) * 0.5f ), label,
						col( active ? tokens::col_accent : ( hovered ? style.text : style.text_dim ) ) );
				}
				dl.pop_clip( );
			}

		private:
			static constexpr auto k_row_h{ 24.0f };
			static constexpr auto k_max_rows{ 10 };

			[[nodiscard]] xui::rect list_rect( ) const
			{
				const auto n = std::clamp( static_cast< int >( detail::config_list.size( ) ), 1, k_max_rows );
				// +14: a pilula fica 8px acima da borda de baixo da ilha; a lista abre fora dela
				return { this->m_anchor.x, this->m_anchor.bottom( ) + 14.0f, this->m_anchor.w, 8.0f + k_row_h * static_cast< float >( n ) };
			}

			[[nodiscard]] xui::rect row_rect( const xui::rect& r, int i ) const
			{
				return { r.x + 4.0f, r.y + 4.0f + k_row_h * static_cast< float >( i ), r.w - 8.0f, k_row_h };
			}

			float m_anim{};
		};

		// disquete minimalista em linhas (12x12, centrado no botao)
		static void draw_floppy( xdraw::draw_list& dl, float cx, float cy, xdraw::color c )
		{
			const auto x = std::floor( cx - 6.0f ), y = std::floor( cy - 6.0f );
			dl.rect( x, y, 12.0f, 12.0f, c, xdraw::corner_radius{ 2.0f }, 1.2f );
			dl.rect_filled( x + 3.0f, y + 1.0f, 5.0f, 3.0f, c );                                // obturador
			dl.rect( x + 3.0f, y + 7.0f, 6.0f, 4.0f, c, xdraw::corner_radius{ 1.0f }, 1.0f ); // etiqueta
		}

		static void draw_check( xdraw::draw_list& dl, float cx, float cy, xdraw::color c )
		{
			dl.line( cx - 5.0f, cy, cx - 1.5f, cy + 3.5f, c, 1.6f );
			dl.line( cx - 1.5f, cy + 3.5f, cx + 5.0f, cy - 3.5f, c, 1.6f );
		}

	} // namespace cfg_switch

	float menu::draw_config_switcher( float right_edge, float top )
	{
		auto& c = xui::ctx( );
		const auto& input = c.input;
		auto& dl = xui::draw::current( );
		const auto dt = xdraw::delta_time( );

		if ( detail::needs_refresh )
		{
			detail::config_list = config::registry::list( );
			detail::needs_refresh = false;
			if ( detail::selected >= static_cast< int >( detail::config_list.size( ) ) )
			{
				detail::selected = -1;
			}
		}

		// Island: pilula de 38px dentro da ilha (disquete | nome v), mesma funcao
		constexpr auto h{ 38.0f };
		constexpr auto save_w{ 38.0f };
		constexpr auto name_w{ 104.0f };
		constexpr auto rr{ h * 0.5f };
		const auto w = save_w + name_w;
		const auto x = std::floor( right_edge - w );
		const auto y = std::floor( top );

		const auto pill = xui::rect{ x, y, w, h };
		const auto save_r = xui::rect{ x, y, save_w, h };
		const auto drop_r = xui::rect{ x + save_w, y, name_w, h };

		const auto list_id = xui::fnv1a( "##cfg_switch_list" );
		const auto list_open = xui::overlays::is_open( list_id );
		if ( list_open )
		{
			xui::overlays::touch( list_id );
			if ( auto* ov = xui::overlays::find( list_id ) )
			{
				ov->update_anchor( drop_r );
			}
		}

		const auto can_interact = !c.overlay_blocking( ) && !this->search_swallows_mouse( );
		const auto save_hov = can_interact && input.in_rect( save_r );
		const auto drop_hov = can_interact && input.in_rect( drop_r );

		// salvar na config ativa. Sem nenhuma carregada cria "config N" com o
		// primeiro N livre — nunca sobrescreve uma config que nao esta em uso.
		if ( save_hov && input.mouse_clicked )
		{
			auto name = widgets::s_config_name;
			if ( name.empty( ) )
			{
				const auto list = config::registry::list( );
				for ( int n = 1; n < 1000 && name.empty( ); ++n )
				{
					const auto candidate = "config " + std::to_string( n );
					if ( std::find( list.begin( ), list.end( ), detail::utf8_to_wide( candidate ) ) == list.end( ) )
					{
						name = candidate;
					}
				}
			}

			cfg_switch::save_ok = !name.empty( ) && config::registry::save( detail::utf8_to_wide( name ) );
			if ( cfg_switch::save_ok )
			{
				widgets::s_config_name = name;
				detail::needs_refresh = true;
			}
			cfg_switch::save_flash = 1.2f;
		}

		// abrir a lista
		if ( drop_hov && input.mouse_clicked && !list_open )
		{
			detail::config_list = config::registry::list( );
			xui::overlays::add( std::make_unique<cfg_switch::list_overlay>( list_id, drop_r ) );
		}

		cfg_switch::save_flash = std::max( 0.0f, cfg_switch::save_flash - dt );

		const auto save_ha = xui::anim::lerp( xui::fnv1a( "cfg_switch_save" ), save_hov ? 1.0f : 0.0f, 16.0f );
		const auto drop_ha = xui::anim::lerp( xui::fnv1a( "cfg_switch_drop" ), ( drop_hov || list_open ) ? 1.0f : 0.0f, 16.0f );

		dl.rect_filled( pill.x, pill.y, pill.w, pill.h, tokens::col_text.alpha( 26 ), xdraw::corner_radius{ rr } );
		if ( save_ha > 0.01f )
		{
			dl.rect_filled( save_r.x, save_r.y, save_r.w, save_r.h, tokens::col_text.alpha( static_cast< std::uint8_t >( 16.0f * save_ha ) ),
				xdraw::corner_radius{ rr, 0.0f, 0.0f, rr } );
		}
		if ( drop_ha > 0.01f )
		{
			dl.rect_filled( drop_r.x, drop_r.y, drop_r.w, drop_r.h, tokens::col_text.alpha( static_cast< std::uint8_t >( 16.0f * drop_ha ) ),
				xdraw::corner_radius{ 0.0f, rr, rr, 0.0f } );
		}
		dl.rect_filled( drop_r.x, y + 11.0f, 1.0f, h - 22.0f, tokens::col_text.alpha( 30 ) );

		const auto scx = save_r.x + save_r.w * 0.5f + 2.0f;
		const auto scy = save_r.y + h * 0.5f;
		const auto icon_col = xui::lerp( tokens::col_text_dim, tokens::col_text, save_ha );
		if ( cfg_switch::save_flash > 0.0f )
		{
			const auto f = std::clamp( cfg_switch::save_flash / 0.4f, 0.0f, 1.0f );
			const auto ok_col = cfg_switch::save_ok ? xdraw::color{ 120, 220, 150, 255 } : xdraw::color{ 235, 90, 100, 255 };
			cfg_switch::draw_check( dl, scx, scy, ok_col.alpha( static_cast< std::uint8_t >( 255.0f * f ) ) );
			if ( f < 1.0f )
			{
				cfg_switch::draw_floppy( dl, scx, scy, icon_col.alpha( static_cast< std::uint8_t >( icon_col.a * ( 1.0f - f ) ) ) );
			}
		}
		else
		{
			cfg_switch::draw_floppy( dl, scx, scy, icon_col );
		}

		const std::string name = widgets::s_config_name.empty( ) ? std::string{ "no config" } : widgets::s_config_name;
		const auto name_col = widgets::s_config_name.empty( ) ? tokens::col_text_dim : tokens::col_text;
		const std::string label{ xui::truncate( name, name_w - 38.0f ) };
		const auto [ tw, th ] = xdraw::measure_text( label );
		dl.text( std::floor( drop_r.x + 10.0f ), std::floor( y + ( h - th ) * 0.5f ), label, name_col );

		// seta (vira pra cima com a lista aberta)
		{
			const auto ax = drop_r.right( ) - 17.0f;
			const auto ay = y + h * 0.5f;
			const auto dir = list_open ? -1.0f : 1.0f;
			const auto ac = xui::lerp( tokens::col_text_dim, tokens::col_text, drop_ha );
			dl.line( ax - 3.5f, ay - 1.5f * dir, ax, ay + 2.0f * dir, ac, 1.3f );
			dl.line( ax, ay + 2.0f * dir, ax + 3.5f, ay - 1.5f * dir, ac, 1.3f );
		}

		return x;
	}

} // namespace rendering
