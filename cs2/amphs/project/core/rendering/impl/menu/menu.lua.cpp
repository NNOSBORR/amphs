#include <pch/pch.hpp>
#include <utilities/session/session.hpp>
#include <core/lua/lua.hpp>
#include <external/nlohmann/json.hpp>

#include "../../rendering.hpp"
#include "island_ui.hpp"
#include "lua_editor.hpp"

#include <winhttp.h>
#include <atomic>
#include <ctime>
#include <mutex>
#include <thread>
#include <unordered_map>

#pragma comment( lib, "winhttp.lib" )

// Aba Lua: "my scripts" (arquivos em %APPDATA%\amphs.club\lua), "public scripts"
// (amphs.club/api/lua_*.php) e "console". O editor e uma janela flutuante
// propria desenhada depois do menu (menu::draw_lua_editor).

namespace rendering {

	namespace luatab {

		// ==================================================================
		// icones (SVG carregado na primeira vez, na thread do present)
		// ==================================================================

		enum icon_id : int { ic_trash, ic_cloud, ic_star, ic_edit, ic_refresh, ic_folder, ic_plus, ic_save, ic_play, ic_close, ic_book, ic_download, ic_eye, ic_check, ic_x, ic_code, ic_count };

		constexpr const char* k_icon_svg[ ic_count ]{
			// trash
			R"(<svg width="24" height="24" viewBox="0 0 24 24" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M4.75 7H19.25M10 11V16.5M14 11V16.5M6.5 7L7.25 18.5C7.3 19.4 8.05 20.25 9 20.25H15C15.95 20.25 16.7 19.4 16.75 18.5L17.5 7M9.25 7V4.75C9.25 4.2 9.7 3.75 10.25 3.75H13.75C14.3 3.75 14.75 4.2 14.75 4.75V7" stroke="white" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round"/></svg>)",
			// cloud
			R"(<svg width="24" height="24" viewBox="0 0 24 24" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M7.5 18.25H17C19.35 18.25 21.25 16.35 21.25 14C21.25 11.8 19.55 10 17.4 9.8C16.85 7 14.4 4.75 11.5 4.75C8.6 4.75 6.25 6.85 5.8 9.6C3.95 10.05 2.75 11.7 2.75 13.5C2.75 16.1 4.9 18.25 7.5 18.25Z" stroke="white" stroke-width="1.7" stroke-linejoin="round"/><path d="M12 15.5V10.5M9.75 12.5L12 10.25L14.25 12.5" stroke="white" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round"/></svg>)",
			// star
			R"(<svg width="24" height="24" viewBox="0 0 24 24" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M12 3.75L14.55 8.9L20.25 9.75L16.1 13.75L17.1 19.4L12 16.7L6.9 19.4L7.9 13.75L3.75 9.75L9.45 8.9L12 3.75Z" stroke="white" stroke-width="1.7" stroke-linejoin="round"/></svg>)",
			// edit
			R"(<svg width="24" height="24" viewBox="0 0 24 24" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M4.75 19.25L5.5 15.5L15.9 5.1C16.7 4.3 18 4.3 18.8 5.1C19.6 5.9 19.6 7.2 18.8 8L8.5 18.5L4.75 19.25Z" stroke="white" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round"/><path d="M14.25 6.75L17.25 9.75" stroke="white" stroke-width="1.7"/></svg>)",
			// refresh
			R"(<svg width="24" height="24" viewBox="0 0 24 24" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M19.25 12C19.25 16 16 19.25 12 19.25C8 19.25 4.75 16 4.75 12C4.75 8 8 4.75 12 4.75C14.4 4.75 16.5 5.9 17.8 7.7M18.25 4.75V8.25H14.75" stroke="white" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round"/></svg>)",
			// folder
			R"(<svg width="24" height="24" viewBox="0 0 24 24" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M4.25 7.25C4.25 6.42 4.92 5.75 5.75 5.75H9L11 7.75H18.25C19.08 7.75 19.75 8.42 19.75 9.25V17.25C19.75 18.08 19.08 18.75 18.25 18.75H5.75C4.92 18.75 4.25 18.08 4.25 17.25V7.25Z" stroke="white" stroke-width="1.7" stroke-linejoin="round"/></svg>)",
			// plus
			R"(<svg width="24" height="24" viewBox="0 0 24 24" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M12 5.75V18.25M5.75 12H18.25" stroke="white" stroke-width="1.8" stroke-linecap="round"/></svg>)",
			// save
			R"(<svg width="24" height="24" viewBox="0 0 24 24" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M5.75 4.75H15.5L19.25 8.5V18.25C19.25 18.8 18.8 19.25 18.25 19.25H5.75C5.2 19.25 4.75 18.8 4.75 18.25V5.75C4.75 5.2 5.2 4.75 5.75 4.75Z" stroke="white" stroke-width="1.7" stroke-linejoin="round"/><path d="M8.25 4.75V8.75H14.75V4.75M8.25 19.25V13.75H15.75V19.25" stroke="white" stroke-width="1.7" stroke-linejoin="round"/></svg>)",
			// play
			R"(<svg width="24" height="24" viewBox="0 0 24 24" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M7.75 5.5V18.5L18.25 12L7.75 5.5Z" stroke="white" stroke-width="1.7" stroke-linejoin="round"/></svg>)",
			// close
			R"(<svg width="24" height="24" viewBox="0 0 24 24" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M6.75 6.75L17.25 17.25M17.25 6.75L6.75 17.25" stroke="white" stroke-width="1.8" stroke-linecap="round"/></svg>)",
			// book
			R"(<svg width="24" height="24" viewBox="0 0 24 24" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M4.75 5.75C4.75 5.2 5.2 4.75 5.75 4.75H10C11.1 4.75 12 5.65 12 6.75V19.25C12 18.15 11.1 17.25 10 17.25H4.75V5.75Z" stroke="white" stroke-width="1.7" stroke-linejoin="round"/><path d="M19.25 5.75C19.25 5.2 18.8 4.75 18.25 4.75H14C12.9 4.75 12 5.65 12 6.75V19.25C12 18.15 12.9 17.25 14 17.25H19.25V5.75Z" stroke="white" stroke-width="1.7" stroke-linejoin="round"/></svg>)",
			// download
			R"(<svg width="24" height="24" viewBox="0 0 24 24" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M12 4.75V14.25M8.25 10.75L12 14.5L15.75 10.75M5.75 17.25V18.25C5.75 18.8 6.2 19.25 6.75 19.25H17.25C17.8 19.25 18.25 18.8 18.25 18.25V17.25" stroke="white" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round"/></svg>)",
			// eye
			R"(<svg width="24" height="24" viewBox="0 0 24 24" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M3.75 12C5.5 8.25 8.5 6.25 12 6.25C15.5 6.25 18.5 8.25 20.25 12C18.5 15.75 15.5 17.75 12 17.75C8.5 17.75 5.5 15.75 3.75 12Z" stroke="white" stroke-width="1.7" stroke-linejoin="round"/><circle cx="12" cy="12" r="2.75" stroke="white" stroke-width="1.7"/></svg>)",
			// check
			R"(<svg width="24" height="24" viewBox="0 0 24 24" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M5.75 12.75L9.75 16.75L18.25 7.25" stroke="white" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round"/></svg>)",
			// x
			R"(<svg width="24" height="24" viewBox="0 0 24 24" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M7.25 7.25L16.75 16.75M16.75 7.25L7.25 16.75" stroke="white" stroke-width="1.9" stroke-linecap="round"/></svg>)",
			// code
			R"(<svg width="24" height="24" viewBox="0 0 24 24" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M9.25 7.75L4.75 12L9.25 16.25M14.75 7.75L19.25 12L14.75 16.25" stroke="white" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"/></svg>)",
		};

		struct icon_tex
		{
			Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv{};
			bool tried{};
		};

		// um raster por tamanho: 32px reduzido pra 14px sem mipmap serrilhava
		// (igual os icones da sidebar, que ja rasterizam no tamanho exato)
		std::unordered_map<int, icon_tex> g_icons{};

		ID3D11ShaderResourceView* icon( icon_id id, int px )
		{
			auto& t = g_icons[ id * 256 + px ];
			if ( !t.tried )
			{
				t.tried = true;
				int w{}, h{};
				t.srv = xdraw::load_svg( k_icon_svg[ id ], static_cast< float >( px ) / 24.0f, &w, &h );
			}
			return t.srv.Get( );
		}

		void draw_icon( xdraw::draw_list& dl, icon_id id, float x, float y, float size, xdraw::color col )
		{
			const auto px = std::clamp( static_cast< int >( std::lround( size ) ), 8, 64 );
			if ( auto* srv = icon( id, px ) )
				dl.image( std::floor( x ), std::floor( y ), static_cast< float >( px ), static_cast< float >( px ), srv, col );
		}

		// ==================================================================
		// helpers de UI
		// ==================================================================

		constexpr xdraw::color k_red{ 235, 90, 100, 255 };
		constexpr xdraw::color k_green{ 110, 210, 140, 255 };
		constexpr xdraw::color k_yellow{ 230, 190, 90, 255 };

		// retangulo que "come" o mouse (popup aberto por cima da lista)
		xui::rect g_block_rect{};
		bool g_block_active{};

		bool mouse_in_clip( )
		{
			const auto& in = xui::ctx( ).input;
			const auto& clips = xui::draw::current( ).clip_stack;
			if ( clips.empty( ) ) return true;
			const auto& c = clips.back( );
			return in.mouse_x >= c.left && in.mouse_x < c.right && in.mouse_y >= c.top && in.mouse_y < c.bottom;
		}

		bool can_hover( const xui::rect& r )
		{
			const auto& c = xui::ctx( );
			if ( c.overlay_blocking( ) || !c.input.in_rect( r ) || !mouse_in_clip( ) ) return false;
			if ( g_block_active && g_block_rect.contains( c.input.mouse_x, c.input.mouse_y ) ) return false;
			return true;
		}

		// Botao desenhado a mao nao e widget do xui: o begin_window ja pegou o
		// clique pra arrastar o menu, e mexer o mouse com o botao apertado
		// levava a janela junto. Clicou num botao nosso = solta o arraste.
		bool claim_click( bool hovered )
		{
			auto& c = xui::ctx( );
			if ( !hovered || !c.input.mouse_clicked ) return false;
			c.active_window = 0;
			return true;
		}

		// tip = o que o icone faz, num tooltip com atraso curto (era uma legenda
		// em texto no card ao lado)
		bool icon_button( xdraw::draw_list& dl, const xui::rect& r, icon_id id, std::uintptr_t anim, xdraw::color idle, bool active = false, xdraw::color active_col = tokens::col_accent, std::string_view tip = {} )
		{
			const auto hovered = can_hover( r );
			const auto ha = xui::anim::lerp( anim, hovered ? 1.0f : 0.0f, 16.0f );
			if ( ha > 0.01f )
				dl.rect_filled( r.x, r.y, r.w, r.h, tokens::col_text.alpha( static_cast< std::uint8_t >( 26.0f * ha ) ), xdraw::corner_radius{ 8.0f } );
			const auto base = active ? active_col : idle;
			const auto col = xui::lerp( base, tokens::col_text, ha * 0.8f );
			const auto s = std::min( r.w, r.h ) - 8.0f;
			draw_icon( dl, id, r.x + ( r.w - s ) * 0.5f, r.y + ( r.h - s ) * 0.5f, s, col );
			if ( !tip.empty( ) )
			{
				const auto ta = xui::anim::lerp( anim ^ 0x71b5, hovered ? 1.0f : 0.0f, hovered ? 7.0f : 18.0f );
				island::tooltip( r, tip, std::clamp( ( ta - 0.35f ) / 0.5f, 0.0f, 1.0f ) );
			}
			return claim_click( hovered );
		}

		// rodape de status dentro do card (frase com a primeira letra maiuscula)
		void status_line( const xui::rect& r, std::string st, bool err )
		{
			if ( !st.empty( ) ) st[ 0 ] = static_cast< char >( std::toupper( static_cast< unsigned char >( st[ 0 ] ) ) );
			auto* f = g_fonts.inter_medium[ fonts::size::petite ];
			xdraw::push_font( f );
			const auto text = xui::truncate( st, r.w - 4.0f );
			const auto th = xdraw::measure_text( text ).second;
			xui::draw::current( ).text( r.x + 2.0f, std::floor( r.y + ( r.h - th ) * 0.5f ), text, err ? xdraw::color{ 235, 90, 100, 255 } : tokens::col_text_dim );
			xdraw::pop_font( );
		}

		bool pill_button( xdraw::draw_list& dl, const xui::rect& r, const char* label, std::uintptr_t anim, bool active, xdraw::color accent = tokens::col_accent )
		{
			const auto hovered = can_hover( r );
			const auto ha = xui::anim::lerp( anim, hovered ? 1.0f : 0.0f, 16.0f );
			// chip: branco 10% sem contorno; ativo = tinta da cor do estado
			const auto base = active ? accent.alpha( 60 ) : tokens::col_text.alpha( 26 );
			dl.rect_filled( r.x, r.y, r.w, r.h, xui::lerp( base, accent.alpha( 200 ), ha ), xdraw::corner_radius{ std::min( 10.0f, r.h * 0.5f ) } );
			const auto [ tw, th ] = xdraw::measure_text( label );
			const auto col = xui::lerp( active ? accent : tokens::col_text_dim, tokens::col_dark, ha );
			dl.text( std::floor( r.x + ( r.w - tw ) * 0.5f ), std::floor( r.y + ( r.h - th ) * 0.5f ), label, col );
			return claim_click( hovered );
		}

		std::string format_date( std::int64_t unix_seconds )
		{
			if ( unix_seconds <= 0 ) return "-";
			const auto t = static_cast< std::time_t >( unix_seconds );
			std::tm tm{};
			if ( localtime_s( &tm, &t ) != 0 ) return "-";
			char buf[ 32 ]{};
			std::snprintf( buf, sizeof( buf ), "%02d.%02d.%04d", tm.tm_mday, tm.tm_mon + 1, tm.tm_year + 1900 );
			return buf;
		}

		std::string lower( std::string s )
		{
			std::ranges::transform( s, s.begin( ), [ ]( unsigned char c ) { return static_cast< char >( std::tolower( c ) ); } );
			return s;
		}

		void clipboard_set( const std::string& s )
		{
			const auto n = MultiByteToWideChar( CP_UTF8, 0, s.data( ), static_cast< int >( s.size( ) ), nullptr, 0 );
			std::wstring w( static_cast< std::size_t >( std::max( n, 0 ) ), L'\0' );
			if ( n > 0 ) MultiByteToWideChar( CP_UTF8, 0, s.data( ), static_cast< int >( s.size( ) ), w.data( ), n );
			if ( !OpenClipboard( nullptr ) ) return;
			EmptyClipboard( );
			if ( const auto h = GlobalAlloc( GMEM_MOVEABLE, ( w.size( ) + 1 ) * sizeof( wchar_t ) ) )
			{
				if ( auto* p = static_cast< wchar_t* >( GlobalLock( h ) ) )
				{
					std::memcpy( p, w.c_str( ), ( w.size( ) + 1 ) * sizeof( wchar_t ) );
					GlobalUnlock( h );
					if ( !SetClipboardData( CF_UNICODETEXT, h ) ) GlobalFree( h );
				}
				else GlobalFree( h );
			}
			CloseClipboard( );
		}

		// primeira linha do erro "nome:12: msg" -> 12
		int error_line( const std::string& err, const std::string& name )
		{
			auto pos = err.find( name + ":" );
			if ( pos == std::string::npos ) return 0;
			pos += name.size( ) + 1;
			int line = 0;
			while ( pos < err.size( ) && std::isdigit( static_cast< unsigned char >( err[ pos ] ) ) )
				line = line * 10 + ( err[ pos++ ] - '0' );
			return line;
		}

		// ==================================================================
		// status (linha no rodape das paginas)
		// ==================================================================

		std::mutex g_status_mtx{};
		std::string g_status{};
		bool g_status_error{};
		std::chrono::steady_clock::time_point g_status_at{};

		void set_status( std::string s, bool error = false )
		{
			std::scoped_lock lock{ g_status_mtx };
			g_status = std::move( s );
			g_status_error = error;
			g_status_at = std::chrono::steady_clock::now( );
		}

		// ==================================================================
		// cliente HTTP (amphs.club/api/lua_*.php)
		// ==================================================================

		// Preview: AMPHS_LUA_API=127.0.0.1:3132 aponta pra um site local (http) e
		// AMPHS_LUA_TOKEN faz as vezes do token do loader. Na DLL nao existe.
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

		std::string api_token( )
		{
			if ( auto t = env_str( "AMPHS_LUA_TOKEN" ); !t.empty( ) ) return t;
			return session::api_token( );
		}

		std::string http_request( const wchar_t* verb, const std::wstring& path, const std::string& body, const std::string& token )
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
			const auto conn = WinHttpConnect( session_h, host.c_str( ), port, 0 );
			if ( conn )
			{
				const auto req = WinHttpOpenRequest( conn, verb, path.c_str( ), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags );
				if ( req )
				{
					std::wstring hdr{ L"Content-Type: application/json" };
					if ( !token.empty( ) )
					{
						hdr += L"\r\nAuthorization: Bearer ";
						hdr += std::wstring( token.begin( ), token.end( ) );
					}
					if ( WinHttpSendRequest( req, hdr.c_str( ), static_cast< DWORD >( -1 ),
							body.empty( ) ? WINHTTP_NO_REQUEST_DATA : const_cast< char* >( body.data( ) ),
							static_cast< DWORD >( body.size( ) ), static_cast< DWORD >( body.size( ) ), 0 )
						&& WinHttpReceiveResponse( req, nullptr ) )
					{
						DWORD avail{};
						do
						{
							avail = 0;
							if ( !WinHttpQueryDataAvailable( req, &avail ) || !avail ) break;
							std::vector<char> buf( avail );
							DWORD read{};
							if ( WinHttpReadData( req, buf.data( ), avail, &read ) && read ) result.append( buf.data( ), read );
							if ( result.size( ) > 2u * 1024 * 1024 ) break;
						} while ( avail > 0 );
					}
					WinHttpCloseHandle( req );
				}
				WinHttpCloseHandle( conn );
			}
			WinHttpCloseHandle( session_h );
			return result;
		}

		nlohmann::json parse_ok( const std::string& resp, std::string& err )
		{
			if ( resp.empty( ) ) { err = "no response from amphs.club"; return nullptr; }
			auto j = nlohmann::json::parse( resp, nullptr, false );
			if ( j.is_discarded( ) || !j.is_object( ) ) { err = "lua api not available on the server yet"; return nullptr; }
			if ( !( j.contains( "success" ) && j[ "success" ].is_boolean( ) && j[ "success" ].get<bool>( ) ) )
			{
				err = j.contains( "error" ) && j[ "error" ].is_string( ) ? j[ "error" ].get<std::string>( ) : "request failed";
				return nullptr;
			}
			return j;
		}

		int to_int( const nlohmann::json& j, const char* key )
		{
			if ( !j.contains( key ) ) return 0;
			const auto& v = j[ key ];
			if ( v.is_number( ) ) return static_cast< int >( v.get<double>( ) );
			if ( v.is_string( ) ) return std::atoi( v.get<std::string>( ).c_str( ) );
			return 0;
		}

		std::int64_t to_i64( const nlohmann::json& j, const char* key )
		{
			if ( !j.contains( key ) ) return 0;
			const auto& v = j[ key ];
			if ( v.is_number( ) ) return static_cast< std::int64_t >( v.get<double>( ) );
			if ( v.is_string( ) ) return std::atoll( v.get<std::string>( ).c_str( ) );
			return 0;
		}

		std::string to_str( const nlohmann::json& j, const char* key )
		{
			return j.contains( key ) && j[ key ].is_string( ) ? j[ key ].get<std::string>( ) : std::string{};
		}

		std::wstring url_encode( const std::string& s )
		{
			std::wstring out{};
			for ( const auto ch : s )
			{
				const auto c = static_cast< unsigned char >( ch );
				if ( std::isalnum( c ) || c == '-' || c == '_' || c == '.' || c == '~' ) out += static_cast< wchar_t >( c );
				else
				{
					wchar_t buf[ 4 ]{};
					swprintf_s( buf, L"%%%02X", c );
					out += buf;
				}
			}
			return out;
		}

		struct remote_script
		{
			int id{};
			std::string name{};
			std::string description{};
			std::string author{};
			int downloads{};
			std::int64_t updated{};
			std::string share_code{};
		};

		struct mine_entry
		{
			int id{};
			bool is_public{};
			bool approved{};
			std::string share_code{};
		};

		struct pending_open
		{
			std::string name{};
			std::string code{};
			std::string author{};
			int id{};
			bool review{};
			bool local{};
		};

		std::mutex g_net_mtx{};
		std::vector<remote_script> g_public{};        // guarded
		std::vector<remote_script> g_pending{};       // guarded (staff)
		std::unordered_map<std::string, mine_entry> g_mine{};  // guarded
		std::vector<pending_open> g_open_queue{};     // guarded
		bool g_is_staff{};                            // guarded
		std::atomic<bool> g_fetching_public{ false };
		std::atomic<bool> g_fetching_mine{ false };
		std::atomic<bool> g_busy{ false };
		bool g_public_fetched{};
		bool g_mine_fetched{};
		std::string g_public_query{};

		void fetch_public_async( std::string query )
		{
			if ( g_fetching_public.exchange( true ) ) return;
			std::thread( [ query = std::move( query ) ]
			{
				std::wstring path = L"/api/lua_public.php?page=1";
				if ( !query.empty( ) ) path += L"&q=" + url_encode( query );
				std::string err{};
				const auto j = parse_ok( http_request( L"GET", path, {}, {} ), err );
				std::vector<remote_script> out{};
				if ( !j.is_null( ) && j.contains( "scripts" ) && j[ "scripts" ].is_array( ) )
				{
					for ( const auto& s : j[ "scripts" ] )
					{
						if ( !s.is_object( ) ) continue;
						out.push_back( { to_int( s, "id" ), to_str( s, "name" ), to_str( s, "description" ), to_str( s, "username" ),
							to_int( s, "downloads" ), to_i64( s, "updated_at" ) / 1000, to_str( s, "share_code" ) } );
					}
				}
				{
					std::scoped_lock lock{ g_net_mtx };
					g_public = std::move( out );
				}
				if ( !err.empty( ) ) set_status( "public scripts: " + err, true );
				g_fetching_public = false;
			} ).detach( );
		}

		void fetch_mine_async( )
		{
			const auto token = api_token( );
			if ( token.empty( ) || g_fetching_mine.exchange( true ) ) return;
			std::thread( [ token ]
			{
				std::string err{};
				const auto j = parse_ok( http_request( L"POST", L"/api/lua_script.php", R"({"action":"list"})", token ), err );
				std::unordered_map<std::string, mine_entry> out{};
				bool staff = false;
				if ( !j.is_null( ) )
				{
					staff = to_int( j, "staff" ) != 0;
					if ( j.contains( "scripts" ) && j[ "scripts" ].is_array( ) )
						for ( const auto& s : j[ "scripts" ] )
							if ( s.is_object( ) )
								out[ to_str( s, "name" ) ] = { to_int( s, "id" ), to_int( s, "is_public" ) != 0, to_int( s, "approved" ) != 0, to_str( s, "share_code" ) };
				}
				std::vector<remote_script> pending{};
				if ( staff )
				{
					std::string err2{};
					const auto p = parse_ok( http_request( L"POST", L"/api/lua_script.php", R"({"action":"pending"})", token ), err2 );
					if ( !p.is_null( ) && p.contains( "scripts" ) && p[ "scripts" ].is_array( ) )
						for ( const auto& s : p[ "scripts" ] )
							if ( s.is_object( ) )
								pending.push_back( { to_int( s, "id" ), to_str( s, "name" ), to_str( s, "description" ), to_str( s, "username" ),
									to_int( s, "downloads" ), to_i64( s, "updated_at" ) / 1000, to_str( s, "share_code" ) } );
				}
				{
					std::scoped_lock lock{ g_net_mtx };
					if ( j.is_null( ) && !err.empty( ) && err != "Unauthorized." ) { /* mantem o estado anterior */ }
					else g_mine = std::move( out );
					g_is_staff = staff;
					g_pending = std::move( pending );
				}
				g_fetching_mine = false;
			} ).detach( );
		}

		// acao generica em /api/lua_script.php (Bearer)
		template<class F>
		void script_action_async( std::string body, std::string busy_msg, F&& on_ok )
		{
			const auto token = api_token( );
			if ( token.empty( ) ) { set_status( "not logged in (open the loader first)", true ); return; }
			if ( g_busy.exchange( true ) ) { set_status( "busy, wait..." ); return; }
			set_status( std::move( busy_msg ) );
			std::thread( [ token, body = std::move( body ), on_ok = std::forward<F>( on_ok ) ]( ) mutable
			{
				std::string err{};
				const auto j = parse_ok( http_request( L"POST", L"/api/lua_script.php", body, token ), err );
				if ( j.is_null( ) ) set_status( err, true );
				else on_ok( j );
				g_busy = false;
				fetch_mine_async( );
			} ).detach( );
		}

		void upload_async( const std::string& name, bool make_public )
		{
			const auto code = lua::read_source( name );
			if ( code.empty( ) ) { set_status( "script is empty", true ); return; }
			if ( code.size( ) > 256 * 1024 ) { set_status( "script too big (max 256 KB)", true ); return; }
			int id = 0;
			{
				std::scoped_lock lock{ g_net_mtx };
				if ( const auto it = g_mine.find( name ); it != g_mine.end( ) ) id = it->second.id;
			}
			nlohmann::json body = {
				{ "action", id ? "update" : "create" }, { "name", name }, { "description", "" },
				{ "code", code }, { "is_public", make_public ? 1 : 0 } };
			if ( id ) body[ "id" ] = id;
			script_action_async( body.dump( -1, ' ', false, nlohmann::json::error_handler_t::replace ), ( make_public ? "publishing " : "uploading " ) + name + "...",
				[ name, make_public ]( const nlohmann::json& j )
				{
					if ( !make_public ) set_status( "uploaded " + name + " (private)" );
					else if ( to_int( j, "approved" ) ) set_status( "published " + name );
					else set_status( name + " sent - waiting for staff review" );
				} );
		}

		void set_public_async( const std::string& name, int id, bool make_public )
		{
			const nlohmann::json body = { { "action", "set_public" }, { "id", id }, { "is_public", make_public ? 1 : 0 } };
			script_action_async( body.dump( -1, ' ', false, nlohmann::json::error_handler_t::replace ), "updating " + name + "...", [ name, make_public ]( const nlohmann::json& j )
			{
				if ( !make_public ) set_status( name + " is now private" );
				else if ( to_int( j, "approved" ) ) set_status( name + " is now public" );
				else set_status( name + " is public - waiting for staff review" );
			} );
		}

		void delete_cloud_async( const std::string& name, int id )
		{
			const nlohmann::json body = { { "action", "delete" }, { "id", id } };
			script_action_async( body.dump( -1, ' ', false, nlohmann::json::error_handler_t::replace ), "removing " + name + " from cloud...", [ name ]( const nlohmann::json& )
			{
				set_status( "removed " + name + " from cloud" );
				fetch_public_async( g_public_query );
			} );
		}

		void moderate_async( int id, const std::string& name, bool approve )
		{
			const nlohmann::json body = { { "action", "moderate" }, { "id", id }, { "approve", approve ? 1 : 0 } };
			script_action_async( body.dump( -1, ' ', false, nlohmann::json::error_handler_t::replace ), ( approve ? "approving " : "rejecting " ) + name + "...", [ name, approve ]( const nlohmann::json& )
			{
				set_status( approve ? ( name + " approved" ) : ( name + " rejected" ) );
				fetch_public_async( g_public_query );
			} );
		}

		// baixa o codigo: save=true grava na pasta local, senao abre so pra ler
		void fetch_code_async( int id, std::string name, std::string share_code, bool save, bool review )
		{
			if ( g_busy.exchange( true ) ) { set_status( "busy, wait..." ); return; }
			set_status( ( save ? "downloading " : "opening " ) + ( name.empty( ) ? share_code : name ) + "..." );
			const auto token = api_token( );
			std::thread( [ = ]
			{
				nlohmann::json body{};
				std::wstring path = L"/api/lua_load.php";
				std::string tok{};
				if ( review ) { body = { { "action", "review_load" }, { "id", id } }; path = L"/api/lua_script.php"; tok = token; }
				else if ( !share_code.empty( ) && id == 0 ) body = { { "action", "load_code" }, { "code", share_code }, { "count", save ? 1 : 0 } };
				else body = { { "action", "load_id" }, { "id", id }, { "count", save ? 1 : 0 } };

				std::string err{};
				const auto j = parse_ok( http_request( L"POST", path, body.dump( -1, ' ', false, nlohmann::json::error_handler_t::replace ), tok ), err );
				if ( j.is_null( ) || !j.contains( "script" ) || !j[ "script" ].is_object( ) )
				{
					set_status( err.empty( ) ? "download failed" : err, true );
					g_busy = false;
					return;
				}
				const auto& s = j[ "script" ];
				const auto code = to_str( s, "code" );
				const auto remote_name = to_str( s, "name" );
				const auto author = to_str( s, "username" );
				if ( save )
				{
					const auto local = lua::unique_name( remote_name.empty( ) ? "script" : remote_name );
					const auto header = "-- " + remote_name + " by " + author + " (amphs.club public scripts)\n";
					const auto body_code = code.rfind( "-- ", 0 ) == 0 ? code : header + code;
					if ( lua::write_source( local, body_code ) )
					{
						set_status( "saved as '" + local + "' in my scripts" );
						std::scoped_lock lock{ g_net_mtx };
						g_open_queue.push_back( { local, {}, author, 0, false, true } );
					}
					else set_status( "could not write script file", true );
				}
				else
				{
					std::scoped_lock lock{ g_net_mtx };
					g_open_queue.push_back( { remote_name, code, author, to_int( s, "id" ), review, false } );
					set_status( "opened " + remote_name + " (read only)" );
				}
				g_busy = false;
			} ).detach( );
		}

		// ==================================================================
		// editor (documentos abertos)
		// ==================================================================

		struct doc
		{
			std::string name{};
			bool remote{};          // script publico aberto so pra ler
			bool review{};          // staff revisando script pendente
			int remote_id{};
			std::string author{};
			std::string remote_code{};
			lua_editor::code_editor ed{};
			std::string saved{};
			bool dirty{};
		};

		std::vector<std::unique_ptr<doc>> g_docs{};
		int g_active{ -1 };
		bool g_editor_open{};
		float g_ex{ -1.0f }, g_ey{}, g_ew{ 600.0f }, g_eh{ 470.0f };
		bool g_drag{}, g_resize{};
		bool g_show_api{};
		float g_api_scroll{};
		std::string g_ed_status{};
		bool g_ed_status_error{};
		float g_ed_status_timer{};
		int g_confirm_close{ -1 };

		void ed_status( std::string s, bool error = false )
		{
			g_ed_status = std::move( s );
			g_ed_status_error = error;
			g_ed_status_timer = 6.0f;
		}

		doc* active_doc( )
		{
			return g_active >= 0 && g_active < static_cast< int >( g_docs.size( ) ) ? g_docs[ static_cast< std::size_t >( g_active ) ].get( ) : nullptr;
		}

		void open_local( const std::string& name )
		{
			for ( std::size_t i = 0; i < g_docs.size( ); ++i )
			{
				if ( !g_docs[ i ]->remote && g_docs[ i ]->name == name )
				{
					g_active = static_cast< int >( i );
					g_editor_open = true;
					return;
				}
			}
			auto d = std::make_unique<doc>( );
			d->name = name;
			d->saved = lua::read_source( name );
			d->ed.set_text( d->saved );
			d->saved = d->ed.text( );   // normalizado (\r\n, tabs)
			d->ed.set_focused( true );
			// erro conhecido (script carregado que quebrou) ja aparece marcado
			for ( const auto& s : lua::list( ) )
				if ( s.name == name && !s.error.empty( ) )
					if ( const auto l = error_line( s.error, name ) ) d->ed.set_error( l, s.error );
			g_docs.push_back( std::move( d ) );
			g_active = static_cast< int >( g_docs.size( ) ) - 1;
			g_editor_open = true;
		}

		void open_remote( const pending_open& p )
		{
			auto d = std::make_unique<doc>( );
			d->name = p.name;
			d->remote = true;
			d->review = p.review;
			d->remote_id = p.id;
			d->author = p.author;
			d->remote_code = p.code;
			d->ed.set_text( p.code );
			d->saved = d->ed.text( );
			g_docs.push_back( std::move( d ) );
			g_active = static_cast< int >( g_docs.size( ) ) - 1;
			g_editor_open = true;
		}

		bool save_doc( doc& d )
		{
			if ( d.remote ) return false;
			const auto text = d.ed.text( );
			if ( !lua::write_source( d.name, text ) )
			{
				ed_status( "could not save " + d.name, true );
				return false;
			}
			d.saved = text;
			d.dirty = false;
			return true;
		}

		// salva, checa sintaxe e (re)carrega
		void run_doc( doc& d )
		{
			if ( d.remote ) return;
			if ( !save_doc( d ) ) return;
			const auto err = lua::check_syntax( d.saved, d.name );
			if ( !err.empty( ) )
			{
				const auto line = error_line( err, d.name );
				d.ed.set_error( line, err );
				ed_status( err, true );
				if ( line ) d.ed.goto_line( line );
				return;
			}
			d.ed.clear_error( );
			const auto ok = lua::reload( d.name );
			if ( ok )
			{
				ed_status( "saved & loaded " + d.name );
				return;
			}
			for ( const auto& s : lua::list( true ) )
			{
				if ( s.name != d.name || s.error.empty( ) ) continue;
				const auto line = error_line( s.error, d.name );
				d.ed.set_error( line, s.error );
				ed_status( s.error, true );
				if ( line ) d.ed.goto_line( line );
			}
		}

		void close_doc( int i )
		{
			if ( i < 0 || i >= static_cast< int >( g_docs.size( ) ) ) return;
			g_docs.erase( g_docs.begin( ) + i );
			if ( g_docs.empty( ) ) { g_active = -1; g_editor_open = false; }
			else g_active = std::clamp( g_active >= i ? g_active - 1 : g_active, 0, static_cast< int >( g_docs.size( ) ) - 1 );
			g_confirm_close = -1;
		}

		// ==================================================================
		// scripts de exemplo (primeira vez que a pasta abre vazia)
		// ==================================================================

		constexpr const char* k_new_template = R"(-- %NAME%
-- api: botao do livro no editor

local enabled = ui.checkbox("enabled", true)
local text_color = ui.color("text color", color(255, 255, 255))

callbacks.add("paint", function()
    if not enabled:get() then return end
    local w, h = render.screen_size()
    render.text(w / 2, 40, "hello from lua", text_color:get(), "Cs")
end)
)";

		constexpr const char* k_example_esp = R"(-- example esp
-- caixa + vida + nome nos inimigos (ESP simples, so pra mostrar a API)

local enabled  = ui.checkbox("enabled", true)

-- popup: a capsula ao lado do checkbox abre as opcoes dele
local box_col, style
local show_box = ui.checkbox("box", true)
show_box:popup(function()
    box_col = ui.color("box color", color(240, 98, 146))
    style   = ui.combo("box style", { "full", "corners" }, 2)
end)

local hp_full, hp_low
local show_hp = ui.checkbox("health bar", true)
show_hp:popup(function()
    hp_full = ui.color("full hp", color(110, 230, 120))
    hp_low  = ui.color("low hp", color(255, 80, 80))
end)

local show_nm = ui.checkbox("name", true)

local function corners(x1, y1, x2, y2, col)
    local lw, lh = (x2 - x1) / 4, (y2 - y1) / 5
    render.line(x1, y1, x1 + lw, y1, col) render.line(x1, y1, x1, y1 + lh, col)
    render.line(x2, y1, x2 - lw, y1, col) render.line(x2, y1, x2, y1 + lh, col)
    render.line(x1, y2, x1 + lw, y2, col) render.line(x1, y2, x1, y2 - lh, col)
    render.line(x2, y2, x2 - lw, y2, col) render.line(x2, y2, x2, y2 - lh, col)
end

callbacks.add("paint", function()
    if not enabled:get() then return end
    for _, p in ipairs(entity.get_players(true)) do
        local x1, y1, x2, y2 = p:get_bbox()
        if x1 then
            if show_box:get() then
                local col = box_col:get()
                if style:get() == 1 then
                    render.rect(x1, y1, x2 - x1, y2 - y1, col)
                else
                    corners(x1, y1, x2, y2, col)
                end
            end
            if show_hp:get() then
                local hp = math.clamp(p:get_health() / 100, 0, 1)
                local bar_h = (y2 - y1) * hp
                render.rect_filled(x1 - 5, y1 - 1, 3, y2 - y1 + 2, color(0, 0, 0, 160))
                render.rect_filled(x1 - 4, y2 - bar_h, 1, bar_h, hp_low:get():lerp(hp_full:get(), hp))
            end
            if show_nm:get() then
                render.text((x1 + x2) / 2, y1 - 16, p:get_name(), color(255, 255, 255), "cs")
            end
        end
    end
end)
)";

		constexpr const char* k_example_watermark = R"(-- example watermark
-- caixinha no canto com nome, fps e hora; exemplo de ui.slider/ui.input

local pos_x = ui.slider("x", 0, 1920, 20)
local pos_y = ui.slider("y", 0, 1080, 20)
local label = ui.input("label", "amphs.club")
local accent = ui.color("accent", color(240, 98, 146))

local fps_smooth = 0

callbacks.add("paint", function()
    local fps = client.fps()
    fps_smooth = fps_smooth + (fps - fps_smooth) * 0.05
    local text = string.format("%s  |  %s  |  %d fps  |  %s", label:get(), client.username(), math.floor(fps_smooth), os.date("%H:%M"))
    local w, h = render.measure_text(text)
    local x, y = pos_x:get(), pos_y:get()
    render.blur(x, y, w + 20, h + 12, 5)
    render.rect_filled(x, y, w + 20, h + 12, color(10, 10, 12, 170), 5)
    render.rect_filled(x + 6, y, w + 8, 2, accent:get())
    render.text(x + 10, y + 6, text, color(235, 235, 240))
end)

callbacks.add("player_death", function(e)
    local attacker = e:get_player("attacker")
    local victim = e:get_player("userid")
    if attacker and victim and attacker:is_local() then
        print("killed " .. victim:get_name())
    end
end)
)";

		bool g_seeded{};

		void seed_examples( )
		{
			if ( g_seeded ) return;
			g_seeded = true;
			if ( !lua::list( true ).empty( ) ) return;
			// so na primeira vez (marcador em .data): apagar os exemplos nao recria
			const auto marker = lua::directory( ) + L"\\.data\\seeded";
			if ( GetFileAttributesW( marker.c_str( ) ) != INVALID_FILE_ATTRIBUTES ) return;
			lua::write_source( "example esp", k_example_esp );
			lua::write_source( "example watermark", k_example_watermark );
			const auto h = CreateFileW( marker.c_str( ), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr );
			if ( h != INVALID_HANDLE_VALUE ) CloseHandle( h );
			( void ) lua::list( true );
		}

		// ==================================================================
		// estado das paginas
		// ==================================================================

		std::string g_search{};
		std::string g_public_search{};
		std::string g_share_code{};
		std::string g_confirm_delete{};
		float g_confirm_timer{};
		bool g_show_pending{};

		// menu de nuvem de uma linha (popup proprio)
		std::string g_cloud_menu_for{};
		float g_cloud_menu_x{}, g_cloud_menu_y{};

		// console
		float g_console_scroll{};     // linhas a partir do fim (0 = segue o fim)

	} // namespace luatab

	// ======================================================================
	// paginas
	// ======================================================================

	void menu::draw_lua( float group_w )
	{
		( void ) group_w;

		// scripts baixados / "view" chegam por thread de rede
		{
			std::vector<luatab::pending_open> queue{};
			{
				std::scoped_lock lock{ luatab::g_net_mtx };
				queue.swap( luatab::g_open_queue );
			}
			for ( const auto& p : queue )
			{
				if ( p.local ) luatab::open_local( p.name );
				else luatab::open_remote( p );
			}
			if ( !queue.empty( ) ) ( void ) lua::list( true );
		}

		switch ( this->m_subtab )
		{
		case 1: this->draw_lua_public( ); break;
		case 2: this->draw_lua_console( ); break;
		default: this->draw_lua_scripts( ); break;
		}
	}

	void menu::draw_lua_scripts( )
	{
		using namespace luatab;
		seed_examples( );

		if ( !g_mine_fetched && !api_token( ).empty( ) )
		{
			g_mine_fetched = true;
			fetch_mine_async( );
		}

		const auto dt = xdraw::delta_time( );
		if ( !g_confirm_delete.empty( ) && ( g_confirm_timer += dt ) > 3.0f ) g_confirm_delete.clear( );

		const auto scripts = lua::list( );
		std::unordered_map<std::string, mine_entry> mine{};
		{
			std::scoped_lock lock{ g_net_mtx };
			mine = g_mine;
		}

		// Island: dois cards de vidro (o mesmo begin_child das outras paginas, com
		// o titulo dentro). "Scripts" leva a busca, a lista e o rodape de status;
		// "Script Settings" as opcoes criadas pelos scripts carregados. Nada de
		// painel proprio por baixo: so as linhas tem um fundo sutil.
		const auto body_w = island::body_width( this->m_body_x, this->m_body_w, this->m_x, this->m_w );
		const auto left_w = std::floor( ( body_w - tokens::gap ) * 0.64f );
		const auto right_w = body_w - tokens::gap - left_w;
		constexpr float status_h = 18.0f;

		// popup de nuvem aberto: a lista embaixo nao recebe o clique
		g_block_active = !g_cloud_menu_for.empty( );

		std::string open_request{};
		std::string cloud_menu_request{};
		float cloud_menu_x{}, cloud_menu_y{};

		xui::layout::set_cursor( this->m_body_x - this->m_x, this->m_body_y - this->m_y );
		if ( xui::begin_child( "Scripts##lua_scripts_card", left_w, this->m_body_h, false ) )
		{
			auto& dl = xui::draw::current( );
			const island::chip_style chips;
			const auto inner_w = xui::layout::avail( ).first;

			// busca + [atualizar] [pasta] [novo]
			{
				constexpr float btn = 26.0f;
				xui::text_input( "##lua_search", g_search, 64, "Search scripts...", inner_w - ( btn + 4.0f ) * 3.0f );
				const auto* cw = xui::layout::current_window( );
				const auto by = cw->bounds.y + cw->last_item.y;
				const xui::rect r_new{ cw->bounds.x + cw->last_item.x + inner_w - btn, by, btn, 26.0f };
				const xui::rect r_folder{ r_new.x - 4.0f - btn, by, btn, 26.0f };
				const xui::rect r_refresh{ r_folder.x - 4.0f - btn, by, btn, 26.0f };
				if ( icon_button( dl, r_refresh, ic_refresh, xui::fnv1a( "lua_refresh" ), tokens::col_text_dim, false, tokens::col_accent, "Refresh" ) )
				{
					( void ) lua::list( true );
					fetch_mine_async( );
					set_status( "refreshed" );
				}
				if ( icon_button( dl, r_folder, ic_folder, xui::fnv1a( "lua_folder" ), tokens::col_text_dim, false, tokens::col_accent, "Open scripts folder" ) )
					lua::open_directory( );
				if ( icon_button( dl, r_new, ic_plus, xui::fnv1a( "lua_new" ), tokens::col_text_dim, false, tokens::col_accent, "New script" ) )
				{
					const auto name = lua::unique_name( "new script" );
					std::string code = k_new_template;
					code.replace( code.find( "%NAME%" ), 6, name );
					if ( lua::write_source( name, code ) )
					{
						( void ) lua::list( true );
						open_request = name;
						set_status( "created " + name );
					}
					else set_status( "could not create script file", true );
				}
			}

			const auto rows_h = std::max( 40.0f, xui::layout::avail( ).second - status_h - xui::ctx( ).style.item_spacing_y );
			if ( xui::begin_column( "##lua_rows", inner_w, rows_h ) )
			{
				const auto needle = lower( g_search );
				// largura da coluna inteira: no card de vidro a scrollbar cai no pad do card
				const auto row_w = std::min( xui::layout::current_window( )->bounds.w, inner_w );
				int shown = 0;

				for ( const auto& s : scripts )
				{
					if ( !needle.empty( ) && lower( s.name ).find( needle ) == std::string::npos ) continue;
					++shown;
					const auto key = xui::fnv1a( s.name.c_str( ) );
					const auto row = xui::layout::item( row_w, 50.0f );
					const auto hovered = can_hover( row );
					const auto ha = xui::anim::lerp( key ^ 0x1111, hovered ? 1.0f : 0.0f, 14.0f );
					const auto la = xui::anim::lerp( key ^ 0x2222, s.loaded ? 1.0f : 0.0f, 10.0f );

					// linha: fundo sutil, sem contorno; carregado = leve tinta verde
					dl.rect_filled( row.x, row.y, row.w, row.h - 4.0f, xui::lerp( tokens::col_text.alpha( 10 ), tokens::col_text.alpha( 20 ), ha ), xdraw::corner_radius{ 12.0f } );
					if ( la > 0.01f )
						dl.rect_filled( row.x, row.y, row.w, row.h - 4.0f, k_green.alpha( static_cast< std::uint8_t >( 14.0f * la ) ), xdraw::corner_radius{ 12.0f } );

					// miniatura
					const xui::rect thumb{ row.x + 7.0f, row.y + 7.0f, 32.0f, 32.0f };
					dl.rect_filled( thumb.x, thumb.y, thumb.w, thumb.h, tokens::col_text.alpha( 16 ), xdraw::corner_radius{ 9.0f } );
					draw_icon( dl, ic_code, thumb.x + 6.0f, thumb.y + 6.0f, 20.0f, xui::lerp( tokens::col_text_dim, k_green, la ) );

					// Acoes, da direita pra esquerda: [lixeira] | [Load] [editar] [estrela]
					// [nuvem]. A lixeira fica sozinha na ponta, longe do nome e do Load, e
					// so acende no hover da linha; o nome ganha o espaco que sobra.
					constexpr float ib = 24.0f;   // icone 16px (ib - 8), raster 1:1
					constexpr float gap = 2.0f;
					const auto ay = std::floor( row.y + ( row.h - 4.0f - ib ) * 0.5f );
					const xui::rect r_trash{ row.right( ) - 6.0f - ib, ay, ib, ib };
					const xui::rect r_toggle{ r_trash.x - 8.0f - 56.0f, ay - 1.0f, 56.0f, ib + 2.0f };
					const xui::rect r_edit{ r_toggle.x - 6.0f - ib, ay, ib, ib };
					const xui::rect r_star{ r_edit.x - gap - ib, ay, ib, ib };
					const xui::rect r_cloud{ r_star.x - gap - ib, ay, ib, ib };

					const auto it_mine = mine.find( s.name );
					const auto on_cloud = it_mine != mine.end( );
					const auto confirming = g_confirm_delete == s.name;

					const auto trash_idle = tokens::col_text_dim.alpha( static_cast< std::uint8_t >( 90.0f + 130.0f * ha ) );
					if ( icon_button( dl, r_trash, ic_trash, key ^ 0x3333, confirming ? k_red : trash_idle, confirming, k_red, confirming ? "Click again to delete" : "Delete script" ) )
					{
						if ( confirming )
						{
							for ( int i = 0; i < static_cast< int >( g_docs.size( ) ); ++i )
								if ( !g_docs[ static_cast< std::size_t >( i ) ]->remote && g_docs[ static_cast< std::size_t >( i ) ]->name == s.name ) { close_doc( i ); break; }
							lua::remove( s.name );
							g_confirm_delete.clear( );
							set_status( "deleted " + s.name );
						}
						else
						{
							g_confirm_delete = s.name;
							g_confirm_timer = 0.0f;
							set_status( "click the trash again to delete " + s.name );
						}
					}
					const auto cloud_col = !on_cloud ? tokens::col_text_dim : it_mine->second.is_public ? ( it_mine->second.approved ? k_green : k_yellow ) : tokens::col_accent;
					const auto* cloud_tip = !on_cloud ? "Upload or publish" : it_mine->second.is_public ? ( it_mine->second.approved ? "Public - cloud options" : "In review - cloud options" ) : "Private cloud copy - options";
					if ( icon_button( dl, r_cloud, ic_cloud, key ^ 0x4444, cloud_col, on_cloud, cloud_col, cloud_tip ) )
					{
						cloud_menu_request = s.name;
						cloud_menu_x = r_cloud.x;
						cloud_menu_y = r_cloud.bottom( ) + 4.0f;
					}
					if ( icon_button( dl, r_star, ic_star, key ^ 0x5555, tokens::col_text_dim, s.autoload, k_yellow, s.autoload ? "Loads on start - click to stop" : "Load automatically on start" ) )
					{
						lua::set_autoload( s.name, !s.autoload );
						set_status( s.autoload ? ( s.name + " won't load on start" ) : ( s.name + " loads automatically on start" ) );
					}
					if ( icon_button( dl, r_edit, ic_edit, key ^ 0x6666, tokens::col_text_dim, false, tokens::col_accent, "Edit" ) )
						open_request = s.name;

					if ( pill_button( dl, r_toggle, s.loaded ? "Unload" : "Load", key ^ 0x7777, s.loaded, k_green ) )
					{
						if ( s.loaded ) { lua::unload( s.name ); set_status( "unloaded " + s.name ); }
						else if ( lua::load( s.name ) ) set_status( "loaded " + s.name );
						else set_status( "error in " + s.name + " - see console", true );
					}

					// textos
					const auto text_x = thumb.right( ) + 9.0f;
					const auto text_w = std::max( 20.0f, r_cloud.x - text_x - 6.0f );
					dl.text( text_x, row.y + 8.0f, xui::truncate( s.name, text_w - ( s.loaded ? 14.0f : 0.0f ) ), tokens::col_text );
					if ( s.loaded )
					{
						const auto nw = xdraw::measure_text( xui::truncate( s.name, text_w - 14.0f ) ).first;
						dl.circle_filled( text_x + nw + 8.0f, row.y + 15.0f, 3.0f, k_green );
					}
					std::string sub{};
					xdraw::color sub_col = tokens::col_text_dim;
					if ( !s.error.empty( ) ) { sub = s.error; sub_col = k_red; }
					else
					{
						sub = format_date( s.modified );
						if ( on_cloud ) sub += it_mine->second.is_public ? ( it_mine->second.approved ? "  Public" : "  In review" ) : "  Cloud";
					}
					{
						auto* f_sub = g_fonts.inter_medium[ fonts::size::petite ];
						xdraw::push_font( f_sub );
						dl.text( text_x, row.y + 26.0f, xui::truncate( sub, text_w ), sub_col );
						xdraw::pop_font( );
					}

					// clique duplo na linha (fora dos botoes) = editar
					if ( hovered && xui::ctx( ).input.mouse_double_clicked && xui::ctx( ).input.mouse_x < r_cloud.x )
						open_request = s.name;
				}

				if ( !shown )
				{
					xui::text( scripts.empty( ) ? "No scripts yet - press + to create one" : "No scripts match the search", tokens::col_text_dim );
				}
				xui::end_column( );
			}

			// rodape de status, dentro do card
			{
				std::string st{};
				bool err{};
				{
					std::scoped_lock lock{ g_status_mtx };
					if ( std::chrono::steady_clock::now( ) - g_status_at < std::chrono::seconds{ 8 } ) { st = g_status; err = g_status_error; }
				}
				if ( st.empty( ) )
				{
					const auto n = lua::loaded_count( );
					st = std::to_string( scripts.size( ) ) + " scripts  -  " + std::to_string( n ) + " loaded  -  double-click a row to edit";
				}
				status_line( xui::layout::item( inner_w, status_h ), std::move( st ), err );
			}
			xui::end_child( );
		}

		// card da direita: opcoes criadas pelos scripts carregados
		xui::layout::set_cursor( this->m_body_x + left_w + tokens::gap - this->m_x, this->m_body_y - this->m_y );
		if ( xui::begin_child( "script settings##lua_ui", right_w, this->m_body_h, true ) )
		{
			if ( lua::has_script_ui( ) )
				lua::draw_script_ui( xui::layout::avail( ).first );
			else
			{
				// (o que cada icone da lista faz virou tooltip no proprio icone)
				xui::text( "Options of loaded scripts", tokens::col_text_dim );
				xui::text( "will show up here.", tokens::col_text_dim );
			}
			xui::end_child( );
		}

		// popup de nuvem
		if ( !cloud_menu_request.empty( ) )
		{
			g_cloud_menu_for = g_cloud_menu_for == cloud_menu_request ? std::string{} : cloud_menu_request;
			g_cloud_menu_x = cloud_menu_x;
			g_cloud_menu_y = cloud_menu_y;
			xui::ctx( ).input.mouse_clicked = false;
		}
		if ( !g_cloud_menu_for.empty( ) )
		{
			const auto name = g_cloud_menu_for;
			const auto it = mine.find( name );
			const auto on_cloud = it != mine.end( );
			std::vector<std::pair<std::string, int>> items{};
			if ( !on_cloud )
			{
				items = { { "Upload (private)", 1 }, { "Publish (public)", 2 } };
			}
			else
			{
				items.push_back( { "Update cloud copy", 3 } );
				items.push_back( { it->second.is_public ? "Make private" : "Make public", 4 } );
				items.push_back( { "Copy share code", 5 } );
				items.push_back( { "Remove from cloud", 6 } );
			}
			constexpr float item_h = 24.0f;
			const auto w = 160.0f;
			const auto h = item_h * static_cast< float >( items.size( ) ) + 8.0f;
			auto x = std::min( g_cloud_menu_x, this->m_body_x + island::body_width( this->m_body_x, this->m_body_w, this->m_x, this->m_w ) - w );
			auto y = g_cloud_menu_y;
			if ( y + h > this->m_y + this->m_h - 6.0f ) y = g_cloud_menu_y - h - 32.0f;
			g_block_rect = { x, y, w, h };

			auto& top = xdraw::get( xdraw::layer::top );
			top.rect_filled( x, y, w, h, tokens::col_elevated.alpha( 250 ), xdraw::corner_radius{ 12.0f } );
			top.rect( x, y, w, h, tokens::col_text.alpha( 36 ), xdraw::corner_radius{ 12.0f }, 1.0f );
			auto& in = xui::ctx( ).input;
			int chosen = 0;
			for ( std::size_t i = 0; i < items.size( ); ++i )
			{
				const xui::rect r{ x + 4.0f, y + 4.0f + item_h * static_cast< float >( i ), w - 8.0f, item_h };
				const auto hv = in.in_rect( r );
				if ( hv ) top.rect_filled( r.x, r.y, r.w, r.h, tokens::col_text.alpha( 26 ), xdraw::corner_radius{ 8.0f } );
				const auto th = xdraw::measure_text( items[ i ].first ).second;
				top.text( r.x + 8.0f, std::floor( r.y + ( r.h - th ) * 0.5f ), items[ i ].first, items[ i ].second == 6 ? k_red : ( hv ? tokens::col_text : tokens::col_text_dim ) );
				if ( hv && in.mouse_clicked ) chosen = items[ i ].second;
			}
			if ( chosen )
			{
				switch ( chosen )
				{
				case 1: upload_async( name, false ); break;
				case 2: upload_async( name, true ); break;
				case 3: upload_async( name, it->second.is_public ); break;
				case 4: set_public_async( name, it->second.id, !it->second.is_public ); break;
				case 5: clipboard_set( it->second.share_code ); set_status( "share code copied: " + it->second.share_code ); break;
				case 6: delete_cloud_async( name, it->second.id ); break;
				}
				g_cloud_menu_for.clear( );
				in.mouse_clicked = false;
			}
			else if ( in.mouse_clicked && !g_block_rect.contains( in.mouse_x, in.mouse_y ) )
			{
				g_cloud_menu_for.clear( );
			}
		}
		else
		{
			g_block_active = false;
		}

		if ( !open_request.empty( ) )
		{
			open_local( open_request );
			// o mesmo clique nao pode cair no editor que acabou de abrir
			xui::ctx( ).input.mouse_clicked = false;
		}
	}

	void menu::draw_lua_public( )
	{
		using namespace luatab;

		if ( !g_public_fetched )
		{
			g_public_fetched = true;
			fetch_public_async( g_public_query );
			fetch_mine_async( );
		}

		std::vector<remote_script> list{};
		std::vector<remote_script> pending{};
		bool staff{};
		{
			std::scoped_lock lock{ g_net_mtx };
			list = g_public;
			pending = g_pending;
			staff = g_is_staff;
		}
		if ( !staff ) g_show_pending = false;

		const auto scripts_local = lua::list( );
		auto has_local = [ & ]( const std::string& n ) { return std::any_of( scripts_local.begin( ), scripts_local.end( ), [ & ]( const auto& s ) { return s.name == n; } ); };

		constexpr float status_h = 18.0f;
		// Island: um card de vidro com a busca, a lista e o rodape de status
		xui::layout::set_cursor( this->m_body_x - this->m_x, this->m_body_y - this->m_y );
		if ( xui::begin_child( "Public Scripts##lua_public_card", island::body_width( this->m_body_x, this->m_body_w, this->m_x, this->m_w ), this->m_body_h, false ) )
		{
			auto& dl = xui::draw::current( );
			const island::chip_style chips;
			const auto avail = xui::layout::avail( ).first;
			constexpr float btn = 26.0f;

			// busca + refresh | codigo + import
			const auto code_w = 120.0f;
			const auto import_w = 62.0f;
			const auto search_w = avail - btn - code_w - import_w - 16.0f - ( staff ? 104.0f : 0.0f );
			const auto before = g_public_search;
			xui::text_input( "##lua_pub_search", g_public_search, 48, "Search public scripts...", search_w );
			xui::layout::same_line( 4.0f );
			const auto r_refresh = xui::layout::item( btn, 26.0f );
			if ( icon_button( dl, r_refresh, ic_refresh, xui::fnv1a( "lua_pub_refresh" ), tokens::col_text_dim, false, tokens::col_accent, "Refresh" ) || before != g_public_search )
			{
				g_public_query = g_public_search;
				// digitar busca so dispara quando para (refresh manual e imediato)
				if ( before == g_public_search )
				{
					fetch_public_async( g_public_query );
					fetch_mine_async( );
				}
			}
			static std::string s_last_sent{};
			static float s_typing{};
			if ( g_public_query != s_last_sent )
			{
				s_typing += xdraw::delta_time( );
				if ( s_typing > 0.5f && !g_fetching_public )
				{
					s_last_sent = g_public_query;
					s_typing = 0.0f;
					fetch_public_async( g_public_query );
				}
			}
			xui::layout::same_line( 8.0f );
			xui::text_input( "##lua_code", g_share_code, 12, "Share code", code_w );
			xui::layout::same_line( 4.0f );
			const auto r_import = xui::layout::item( import_w, 26.0f );
			if ( pill_button( dl, r_import, "Import", xui::fnv1a( "lua_import" ), false ) )
			{
				auto code = g_share_code;
				code.erase( std::remove_if( code.begin( ), code.end( ), [ ]( unsigned char c ) { return std::isspace( c ); } ), code.end( ) );
				if ( code.empty( ) ) set_status( "paste a share code first", true );
				else fetch_code_async( 0, {}, code, true, false );
			}
			if ( staff )
			{
				xui::layout::same_line( 8.0f );
				const auto r_pend = xui::layout::item( 96.0f, 26.0f );
				const auto label = "Pending (" + std::to_string( pending.size( ) ) + ")";
				if ( pill_button( dl, r_pend, label.c_str( ), xui::fnv1a( "lua_pending" ), g_show_pending, k_yellow ) )
				{
					g_show_pending = !g_show_pending;
					fetch_mine_async( );
				}
			}
			xui::layout::new_line( );

			const auto rows_h = std::max( 40.0f, xui::layout::avail( ).second - status_h - xui::ctx( ).style.item_spacing_y );
			if ( xui::begin_column( "##lua_pub_rows", avail, rows_h ) )
			{
				const auto& rows = g_show_pending ? pending : list;
				// largura da coluna inteira: no card de vidro a scrollbar cai no pad do card
				const auto row_w = std::min( xui::layout::current_window( )->bounds.w, avail );
				auto* f_small = g_fonts.inter_medium[ fonts::size::petite ];
				for ( const auto& s : rows )
				{
					const auto key = xui::fnv1a( ( "pub" + std::to_string( s.id ) ).c_str( ) );
					const auto row = xui::layout::item( row_w, 54.0f );
					const auto hovered = can_hover( row );
					const auto ha = xui::anim::lerp( key ^ 0x1111, hovered ? 1.0f : 0.0f, 14.0f );
					dl.rect_filled( row.x, row.y, row.w, row.h - 4.0f, xui::lerp( tokens::col_text.alpha( 10 ), tokens::col_text.alpha( 20 ), ha ), xdraw::corner_radius{ 12.0f } );

					const xui::rect thumb{ row.x + 8.0f, row.y + 9.0f, 32.0f, 32.0f };
					dl.rect_filled( thumb.x, thumb.y, thumb.w, thumb.h, tokens::col_text.alpha( 16 ), xdraw::corner_radius{ 9.0f } );
					draw_icon( dl, ic_code, thumb.x + 6.0f, thumb.y + 6.0f, 20.0f, g_show_pending ? k_yellow : tokens::col_accent );

					constexpr float ib = 26.0f;
					const auto ay = row.y + ( row.h - 4.0f - ib ) * 0.5f;
					xui::rect r_a{ row.right( ) - 8.0f - ib, ay, ib, ib };
					xui::rect r_b{ r_a.x - 4.0f - ib, ay, ib, ib };
					xui::rect r_c{ r_b.x - 4.0f - ib, ay, ib, ib };
					auto text_right = r_c.x;

					if ( g_show_pending )
					{
						if ( icon_button( dl, r_a, ic_x, key ^ 0x2, k_red, false, tokens::col_accent, "Reject" ) ) moderate_async( s.id, s.name, false );
						if ( icon_button( dl, r_b, ic_check, key ^ 0x3, k_green, false, tokens::col_accent, "Approve" ) ) moderate_async( s.id, s.name, true );
						if ( icon_button( dl, r_c, ic_eye, key ^ 0x4, tokens::col_text_dim, false, tokens::col_accent, "View code" ) ) fetch_code_async( s.id, s.name, {}, false, true );
					}
					else
					{
						// [ver] [baixar] e, pra staff, a lixeira sozinha na ponta (como em
						// My Scripts): longe do nome e apagada ate o hover da linha
						const xui::rect r_trash = r_a;
						const xui::rect r_save = staff ? xui::rect{ r_a.x - 10.0f - ib, ay, ib, ib } : r_a;
						const xui::rect r_view{ r_save.x - 4.0f - ib, ay, ib, ib };
						text_right = r_view.x;

						const auto saved = has_local( s.name );
						if ( icon_button( dl, r_save, saved ? ic_check : ic_download, key ^ 0x2, saved ? k_green : tokens::col_text_dim, saved, k_green, saved ? "Saved - download again" : "Save to My Scripts" ) )
							fetch_code_async( s.id, s.name, {}, true, false );
						if ( icon_button( dl, r_view, ic_eye, key ^ 0x3, tokens::col_text_dim, false, tokens::col_accent, "View code" ) )
							fetch_code_async( s.id, s.name, {}, false, false );
						const auto confirming = g_confirm_delete == "pub" + std::to_string( s.id );
						const auto trash_idle = tokens::col_text_dim.alpha( static_cast< std::uint8_t >( 90.0f + 130.0f * ha ) );
						if ( staff && icon_button( dl, r_trash, ic_trash, key ^ 0x4, confirming ? k_red : trash_idle, confirming, k_red, confirming ? "Click again to remove" : "Remove from public" ) )
						{
							if ( confirming )
							{
								g_confirm_delete.clear( );
								delete_cloud_async( s.name, s.id );
							}
							else
							{
								g_confirm_delete = "pub" + std::to_string( s.id );
								g_confirm_timer = 0.0f;
								set_status( "staff: click the trash again to remove " + s.name + " from public", true );
							}
						}
					}

					const auto text_x = thumb.right( ) + 10.0f;
					const auto text_w = std::max( 20.0f, text_right - text_x - 6.0f );
					const auto title = s.name + "   by " + ( s.author.empty( ) ? "?" : s.author );
					dl.text( text_x, row.y + 6.0f, xui::truncate( title, text_w ), tokens::col_text );
					const auto meta = std::to_string( s.downloads ) + " downloads  -  " + format_date( s.updated );
					xdraw::push_font( f_small );
					dl.text( text_x, row.y + 23.0f, xui::truncate( s.description.empty( ) ? meta : s.description, text_w ), tokens::col_text_dim );
					if ( !s.description.empty( ) )
						dl.text( text_x, row.y + 35.0f, xui::truncate( meta, text_w ), tokens::col_text_dim.alpha( 140 ) );
					xdraw::pop_font( );
				}
				if ( rows.empty( ) )
				{
					if ( g_fetching_public ) xui::text( "Loading public scripts, one moment...", tokens::col_text_dim );
					else if ( g_show_pending ) xui::text( "Nothing waiting for review", tokens::col_text_dim );
					else xui::text( g_public_query.empty( ) ? "No public scripts yet - publish yours from My Scripts (cloud icon)" : "No scripts match the search", tokens::col_text_dim );
				}
				xui::end_column( );
			}

			// rodape de status, dentro do card
			{
				std::string st{};
				bool err{};
				{
					std::scoped_lock lock{ g_status_mtx };
					if ( std::chrono::steady_clock::now( ) - g_status_at < std::chrono::seconds{ 8 } ) { st = g_status; err = g_status_error; }
				}
				if ( st.empty( ) ) st = "Public scripts are reviewed by staff before showing up here  -  view before you load";
				status_line( xui::layout::item( avail, status_h ), std::move( st ), err );
			}
			xui::end_child( );
		}

		const auto dt = xdraw::delta_time( );
		if ( !g_confirm_delete.empty( ) && ( g_confirm_timer += dt ) > 3.0f ) g_confirm_delete.clear( );
	}

	void menu::draw_lua_console( )
	{
		using namespace luatab;

		// Island: um card de vidro; o miolo do console e so um rebaixo mais escuro
		// (nao um painel opaco proprio)
		xui::layout::set_cursor( this->m_body_x - this->m_x, this->m_body_y - this->m_y );
		if ( !xui::begin_child( "Console##lua_console", island::body_width( this->m_body_x, this->m_body_w, this->m_x, this->m_w ), this->m_body_h, false ) ) return;

		auto& dl = xui::draw::current( );
		auto& in = xui::ctx( ).input;
		const auto lines = lua::console( 400 );

		const auto bar = xui::layout::item( xui::layout::avail( ).first, 26.0f );
		if ( pill_button( dl, { bar.x, bar.y, 60.0f, 26.0f }, "Clear", xui::fnv1a( "lua_con_clear" ), false ) )
		{
			lua::console_clear( );
			g_console_scroll = 0.0f;
		}
		if ( pill_button( dl, { bar.x + 66.0f, bar.y, 60.0f, 26.0f }, "Copy", xui::fnv1a( "lua_con_copy" ), false ) )
		{
			std::string all{};
			for ( const auto& l : lines ) { all += l.text; all += '\n'; }
			clipboard_set( all );
		}
		{
			auto* f_note = g_fonts.inter_medium[ fonts::size::petite ];
			xdraw::push_font( f_note );
			const auto note = std::to_string( lua::loaded_count( ) ) + " scripts loaded  -  print() output and errors show up here";
			const auto note_t = xui::truncate( note, bar.w - 140.0f );
			dl.text( bar.x + 138.0f, std::floor( bar.y + ( bar.h - xdraw::measure_text( note_t ).second ) * 0.5f ), note_t, tokens::col_text_dim );
			xdraw::pop_font( );
		}

		const auto [ aw, ah ] = xui::layout::avail( );
		const auto area = xui::layout::item( aw, ah );
		dl.rect_filled( area.x, area.y, area.w, area.h, xdraw::color{ 0, 0, 0, 96 }, xdraw::corner_radius{ 12.0f } );
		dl.rect( area.x, area.y, area.w, area.h, tokens::col_text.alpha( 16 ), xdraw::corner_radius{ 12.0f }, 1.0f );

		auto* f = lua_editor::code_font( );
		const auto line_h = std::floor( xdraw::measure_text( "Mg", f ).second + 3.0f );
		const auto visible = std::max( 1, static_cast< int >( ( area.h - 10.0f ) / line_h ) );
		const auto total = static_cast< int >( lines.size( ) );
		const auto max_scroll = static_cast< float >( std::max( 0, total - visible ) );
		if ( in.in_rect( area ) && in.scroll_delta != 0.0f )
		{
			g_console_scroll = std::clamp( g_console_scroll + in.scroll_delta * 3.0f, 0.0f, max_scroll );
			in.scroll_delta = 0.0f;
		}
		g_console_scroll = std::clamp( g_console_scroll, 0.0f, max_scroll );

		dl.push_clip( area.x + 4.0f, area.y + 4.0f, area.w - 8.0f, area.h - 8.0f );
		const auto end = total - static_cast< int >( g_console_scroll );
		const auto start = std::max( 0, end - visible );
		for ( int i = start; i < end; ++i )
		{
			const auto& l = lines[ static_cast< std::size_t >( i ) ];
			const auto y = area.y + 5.0f + static_cast< float >( i - start ) * line_h;
			char ts[ 16 ]{};
			const auto secs = static_cast< int >( l.time );
			std::snprintf( ts, sizeof( ts ), "%02d:%02d", ( secs / 60 ) % 100, secs % 60 );
			dl.text( area.x + 10.0f, y, ts, tokens::col_text_dim.alpha( 150 ), f );
			const auto col = l.level == lua::log_level::error ? k_red
				: l.level == lua::log_level::warn ? k_yellow
				: l.level == lua::log_level::script ? tokens::col_text
				: tokens::col_text_dim;
			dl.text( area.x + 54.0f, y, l.text, col, f );
		}
		if ( lines.empty( ) )
			dl.text( area.x + 12.0f, area.y + 9.0f, "Console is empty", tokens::col_text_dim, f );
		dl.pop_clip( );

		xui::end_child( );
	}

	// ======================================================================
	// janela do editor
	// ======================================================================

	void menu::draw_lua_editor( float reveal )
	{
		using namespace luatab;

		if ( !this->m_open || !g_editor_open || g_docs.empty( ) || reveal < 0.02f )
		{
			this->m_lua_editor_visible = false;
			// menu fechado: editor perde o foco (teclas voltam pro jogo)
			for ( auto& d : g_docs ) d->ed.set_focused( false );
			if ( xui::ctx( ).active_text_input && !this->m_open ) xui::ctx( ).active_text_input = 0;
			return;
		}
		g_active = std::clamp( g_active, 0, static_cast< int >( g_docs.size( ) ) - 1 );
		auto& d = *g_docs[ static_cast< std::size_t >( g_active ) ];

		auto& in = xui::ctx( ).input;
		auto& dl = xdraw::get( xdraw::layer::top );
		const auto dt = xdraw::delta_time( );

		// posicao inicial: a esquerda do menu (igual o print), ou por cima se nao couber
		const auto [ vw, vh ] = xdraw::viewport_size( );
		const auto lw = static_cast< float >( vw ) / this->m_ui_scale;
		const auto lh = static_cast< float >( vh ) / this->m_ui_scale;
		if ( g_ex < 0.0f )
		{
			g_ex = this->m_x - g_ew - 14.0f;
			g_ey = this->m_y + 10.0f;
			if ( g_ex < 8.0f ) { g_ex = this->m_x + 30.0f; g_ey = this->m_y + 40.0f; }
		}
		g_ew = std::clamp( g_ew, 380.0f, std::max( 380.0f, lw - 20.0f ) );
		g_eh = std::clamp( g_eh, 260.0f, std::max( 260.0f, lh - 20.0f ) );
		g_ex = std::clamp( g_ex, 40.0f - g_ew, std::max( 0.0f, lw - 40.0f ) );
		g_ey = std::clamp( g_ey, 0.0f, std::max( 0.0f, lh - 40.0f ) );

		const xui::rect win{ g_ex, g_ey, g_ew, g_eh };
		this->m_lua_editor_rect = win;
		this->m_lua_editor_visible = true;

		const auto alpha = static_cast< std::uint8_t >( 255.0f * std::clamp( reveal, 0.0f, 1.0f ) );
		constexpr float title_h = 34.0f;
		constexpr float tabs_h = 26.0f;
		constexpr float status_h = 22.0f;

		// ---- fundo
		xdraw::get_glow( xdraw::layer::top ).rect( win.x, win.y, win.w, win.h, tokens::col_text.alpha( static_cast< std::uint8_t >( 60 * reveal ) ), xdraw::corner_radius{ 8.0f }, 1.6f );
		dl.rect_filled( win.x, win.y, win.w, win.h, xdraw::color{ 9, 9, 11, alpha }, xdraw::corner_radius{ 8.0f } );
		dl.rect( win.x, win.y, win.w, win.h, tokens::col_text.alpha( static_cast< std::uint8_t >( 40 * reveal ) ), xdraw::corner_radius{ 8.0f }, 1.0f );

		// ---- barra de titulo (arrasta)
		const xui::rect title{ win.x, win.y, win.w, title_h };
		const auto title_text = d.remote ? ( d.name + "  (" + ( d.review ? "review - " : "public - " ) + d.author + ")" ) : d.name;
		dl.text( win.x + 14.0f, win.y + 10.0f, xui::truncate( title_text, win.w - 190.0f ), tokens::col_text );

		constexpr float ib = 26.0f;
		const auto by = win.y + ( title_h - ib ) * 0.5f;
		const xui::rect r_close{ win.right( ) - 8.0f - ib, by, ib, ib };
		const xui::rect r_run{ r_close.x - 4.0f - ib, by, ib, ib };
		const xui::rect r_save{ r_run.x - 4.0f - ib, by, ib, ib };
		const xui::rect r_api{ r_save.x - 4.0f - ib, by, ib, ib };

		auto top_button = [ & ]( const xui::rect& r, icon_id id, std::uintptr_t anim, xdraw::color idle, bool active = false )
		{
			const auto hovered = in.in_rect( r );
			const auto ha = xui::anim::lerp( anim, hovered ? 1.0f : 0.0f, 16.0f );
			if ( ha > 0.01f || active )
				dl.rect_filled( r.x, r.y, r.w, r.h, tokens::col_text.alpha( static_cast< std::uint8_t >( active ? 26 : 22.0f * ha ) ), xdraw::corner_radius{ 5.0f } );
			const auto col = xui::lerp( idle, tokens::col_text, ha );
			draw_icon( dl, id, r.x + 4.0f, r.y + 4.0f, r.w - 8.0f, col.alpha( alpha ) );
			return hovered && in.mouse_clicked;
		};

		bool consumed = false;
		if ( top_button( r_close, ic_close, xui::fnv1a( "led_close" ), tokens::col_text_dim ) )
		{
			g_editor_open = false;
			d.ed.set_focused( false );
			consumed = true;
		}
		if ( d.remote )
		{
			// publico: baixar pra pasta local (vira editavel) / staff aprova
			if ( d.review )
			{
				if ( top_button( r_run, ic_check, xui::fnv1a( "led_approve" ), k_green ) ) { moderate_async( d.remote_id, d.name, true ); consumed = true; }
				if ( top_button( r_save, ic_x, xui::fnv1a( "led_reject" ), k_red ) ) { moderate_async( d.remote_id, d.name, false ); consumed = true; }
			}
			else if ( top_button( r_run, ic_download, xui::fnv1a( "led_dl" ), tokens::col_text_dim ) )
			{
				fetch_code_async( d.remote_id, d.name, {}, true, false );
				consumed = true;
			}
		}
		else
		{
			if ( top_button( r_run, ic_play, xui::fnv1a( "led_run" ), k_green ) ) { run_doc( d ); consumed = true; }
			if ( top_button( r_save, ic_save, xui::fnv1a( "led_save" ), tokens::col_text_dim ) )
			{
				if ( save_doc( d ) ) ed_status( "saved " + d.name + ( lua::is_loaded( d.name ) ? "  (Ctrl+R / play to reload)" : "" ) );
				consumed = true;
			}
		}
		if ( top_button( r_api, ic_book, xui::fnv1a( "led_api" ), tokens::col_text_dim, g_show_api ) )
		{
			g_show_api = !g_show_api;
			consumed = true;
		}

		// arrastar pela barra
		if ( !consumed && in.mouse_clicked && in.in_rect( title ) && !in.in_rect( r_api ) && in.mouse_x < r_api.x )
		{
			g_drag = true;
			consumed = true;
		}
		if ( g_drag )
		{
			if ( !in.mouse_down ) g_drag = false;
			else { g_ex += in.mouse_delta_x( ); g_ey += in.mouse_delta_y( ); }
		}

		// ---- abas
		const xui::rect tabs{ win.x + 8.0f, win.y + title_h, win.w - 16.0f, tabs_h };
		{
			float tx = tabs.x;
			for ( int i = 0; i < static_cast< int >( g_docs.size( ) ); ++i )
			{
				auto& td = *g_docs[ static_cast< std::size_t >( i ) ];
				const auto label = std::string{ td.remote ? "@ " : "" } + td.name;
				const auto tw = std::min( 150.0f, xdraw::measure_text( label ).first ) + 38.0f;
				if ( tx + tw > tabs.right( ) ) break;
				const xui::rect tr{ tx, tabs.y, tw, tabs_h - 2.0f };
				const xui::rect tx_close{ tr.right( ) - 20.0f, tr.y + 4.0f, 16.0f, 16.0f };
				const auto is_active = i == g_active;
				dl.rect_filled( tr.x, tr.y, tr.w, tr.h, is_active ? tokens::col_text.alpha( 24 ) : tokens::col_text.alpha( 8 ), xdraw::corner_radius{ 5.0f, 5.0f, 0.0f, 0.0f } );
				if ( is_active ) dl.rect_filled( tr.x + 6.0f, tr.bottom( ) - 2.0f, tr.w - 12.0f, 2.0f, tokens::col_accent );
				dl.text( tr.x + 10.0f, tr.y + 5.0f, xui::truncate( label, tw - 38.0f ), is_active ? tokens::col_text : tokens::col_text_dim );

				const auto confirm = g_confirm_close == i;
				if ( td.dirty && !in.in_rect( tx_close ) && !confirm )
					dl.circle_filled( tx_close.center_x( ), tx_close.center_y( ), 3.5f, k_yellow );
				else
					draw_icon( dl, ic_close, tx_close.x, tx_close.y, 16.0f, confirm ? k_red : ( in.in_rect( tx_close ) ? tokens::col_text : tokens::col_text_dim ) );

				if ( in.mouse_clicked && !consumed )
				{
					if ( in.in_rect( tx_close ) )
					{
						if ( td.dirty && !confirm )
						{
							g_confirm_close = i;
							ed_status( "unsaved changes - click x again to discard", true );
						}
						else
						{
							close_doc( i );
							consumed = true;
							break;
						}
						consumed = true;
					}
					else if ( in.in_rect( tr ) )
					{
						g_active = i;
						g_confirm_close = -1;
						consumed = true;
					}
				}
				tx += tw + 3.0f;
			}
		}
		if ( g_docs.empty( ) ) { this->m_lua_editor_visible = false; return; }
		auto& cur = *g_docs[ static_cast< std::size_t >( std::clamp( g_active, 0, static_cast< int >( g_docs.size( ) ) - 1 ) ) ];

		// ---- area do codigo (+ painel de api)
		const auto body_y = win.y + title_h + tabs_h + 2.0f;
		const auto body_h = win.h - title_h - tabs_h - status_h - 6.0f;
		const auto api_w = g_show_api ? std::floor( win.w * 0.42f ) : 0.0f;
		const xui::rect code_r{ win.x + 8.0f, body_y, win.w - 16.0f - ( api_w > 0.0f ? api_w + 6.0f : 0.0f ), body_h };

		// clique consumido pela barra/abas nao pode posicionar cursor
		const auto saved_click = in.mouse_clicked;
		if ( consumed ) in.mouse_clicked = false;
		const auto changed = cur.ed.draw( dl, code_r, cur.remote );
		in.mouse_clicked = saved_click;
		if ( changed )
		{
			cur.dirty = cur.ed.text( ) != cur.saved;
			cur.ed.clear_error( );
		}

		if ( g_show_api )
		{
			const xui::rect api_r{ code_r.right( ) + 6.0f, body_y, api_w, body_h };
			dl.rect_filled( api_r.x, api_r.y, api_r.w, api_r.h, xdraw::color{ 13, 13, 16, alpha }, xdraw::corner_radius{ 6.0f } );
			auto* f = lua_editor::code_font( );
			const auto line_h = std::floor( xdraw::measure_text( "Mg", f ).second + 2.0f );
			std::vector<std::string_view> api_lines{};
			{
				std::string_view ref = lua::api_reference( );
				std::size_t p = 0;
				while ( p <= ref.size( ) )
				{
					const auto e = ref.find( '\n', p );
					api_lines.push_back( ref.substr( p, e == std::string_view::npos ? std::string_view::npos : e - p ) );
					if ( e == std::string_view::npos ) break;
					p = e + 1;
				}
			}
			const auto content = static_cast< float >( api_lines.size( ) ) * line_h;
			if ( in.in_rect( api_r ) && in.scroll_delta != 0.0f )
			{
				g_api_scroll -= in.scroll_delta * line_h * 3.0f;
				in.scroll_delta = 0.0f;
			}
			g_api_scroll = std::clamp( g_api_scroll, 0.0f, std::max( 0.0f, content - api_r.h + 12.0f ) );
			dl.push_clip( api_r.x + 4.0f, api_r.y + 4.0f, api_r.w - 8.0f, api_r.h - 8.0f );
			for ( std::size_t i = 0; i < api_lines.size( ); ++i )
			{
				const auto y = std::floor( api_r.y + 6.0f + static_cast< float >( i ) * line_h - g_api_scroll );
				if ( y < api_r.y - line_h || y > api_r.bottom( ) ) continue;
				lua_editor::draw_highlighted_line( dl, api_r.x + 8.0f, y, api_lines[ i ], alpha );
				// clique numa linha da api insere o texto dela no cursor
				const xui::rect lr{ api_r.x, y, api_r.w, line_h };
				if ( !cur.remote && in.in_rect( lr ) && in.mouse_double_clicked )
				{
					auto text = std::string{ api_lines[ i ] };
					while ( !text.empty( ) && text.front( ) == ' ' ) text.erase( 0, 1 );
					if ( !text.starts_with( "--" ) )
					{
						// so a assinatura (ate o primeiro espaco duplo)
						if ( const auto cut = text.find( "  " ); cut != std::string::npos ) text.resize( cut );
						cur.ed.insert_at_caret( text );
						cur.dirty = true;
						cur.ed.set_focused( true );
					}
				}
			}
			dl.pop_clip( );
		}

		// ---- atalhos (editor focado)
		if ( cur.ed.focused( ) && in.ctrl_held( ) )
		{
			for ( const auto vk : in.key_presses( ) )
			{
				if ( vk == 'S' && !cur.remote ) { if ( save_doc( cur ) ) ed_status( "saved " + cur.name ); }
				else if ( vk == 'R' && !cur.remote ) run_doc( cur );
				else if ( vk == 'W' ) { close_doc( g_active ); return; }
			}
		}
		if ( cur.ed.focused( ) )
			for ( const auto vk : in.key_presses( ) )
				if ( vk == VK_F5 && !cur.remote ) run_doc( cur );

		// ---- status
		const xui::rect st{ win.x + 10.0f, win.bottom( ) - status_h, win.w - 20.0f, status_h };
		if ( g_ed_status_timer > 0.0f ) g_ed_status_timer -= dt;
		const auto pos = cur.ed.caret( );
		const auto right = "Ln " + std::to_string( pos.line + 1 ) + ", Col " + std::to_string( pos.col + 1 ) + "   " + std::to_string( cur.ed.line_count( ) ) + " lines";
		const auto rw = xdraw::measure_text( right, g_fonts.inter_medium[ fonts::size::petite ] ).first;
		dl.text( st.right( ) - rw, st.y + 4.0f, right, tokens::col_text_dim.alpha( alpha ), g_fonts.inter_medium[ fonts::size::petite ] );
		std::string left{};
		auto left_col = tokens::col_text_dim;
		if ( g_ed_status_timer > 0.0f && !g_ed_status.empty( ) )
		{
			left = g_ed_status.substr( 0, g_ed_status.find( '\n' ) );
			left_col = g_ed_status_error ? k_red : k_green;
		}
		else if ( cur.remote ) left = cur.review ? "review: check approve / x reject" : "read only - download to edit and load";
		else left = std::string{ cur.dirty ? "unsaved  -  " : "" } + "Ctrl+S save  -  Ctrl+R / F5 run  -  Ctrl+/ comment  -  Ctrl+Space complete";
		dl.text( st.x, st.y + 4.0f, xui::truncate( left, st.w - rw - 16.0f ), left_col.alpha( alpha ), g_fonts.inter_medium[ fonts::size::petite ] );

		// ---- redimensionar (canto)
		const xui::rect grip{ win.right( ) - 14.0f, win.bottom( ) - 14.0f, 14.0f, 14.0f };
		for ( int i = 0; i < 3; ++i )
		{
			const auto o = 4.0f + static_cast< float >( i ) * 3.5f;
			dl.line( grip.right( ) - o, grip.bottom( ) - 2.0f, grip.right( ) - 2.0f, grip.bottom( ) - o, tokens::col_text_dim.alpha( 120 ), 1.0f );
		}
		if ( in.mouse_clicked && in.in_rect( grip ) ) g_resize = true;
		if ( g_resize )
		{
			if ( !in.mouse_down ) g_resize = false;
			else { g_ew += in.mouse_delta_x( ); g_eh += in.mouse_delta_y( ); }
		}

		// clique dentro do editor nao atravessa pro que vier depois
		if ( in.in_rect( win ) )
		{
			in.mouse_clicked = false;
			in.scroll_delta = 0.0f;
		}
	}

} // namespace rendering
