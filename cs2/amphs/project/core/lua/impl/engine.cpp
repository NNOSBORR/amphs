#include <pch/pch.hpp>

#include "../lua.hpp"
#include "lua_internal.hpp"
#include "api_reference.inc"

#include <core/rendering/rendering.hpp>
#include <utilities/session/session.hpp>
#include <external/nlohmann/json.hpp>

#include <shellapi.h>
#include <shlobj.h>

#include <cstdlib>
#include <deque>
#include <map>
#include <set>

#pragma comment( lib, "shell32.lib" )

namespace lua {

	namespace {

		// ------------------------------------------------------------------
		// estado global
		// ------------------------------------------------------------------

		enum class cb : int { paint, create_move, frame_stage, level_init, level_shutdown, unload, count };

		constexpr const char* k_cb_names[ static_cast< int >( cb::count ) ]{
			"paint", "create_move", "frame_stage", "level_init", "level_shutdown", "unload"
		};

		// eventos de jogo aceitos em callbacks.add (o listener fica em
		// systems::events; o preview nunca dispara nenhum)
		constexpr const char* k_event_names[]{
			"player_death", "player_hurt", "player_spawn", "round_start", "round_end",
			"round_freeze_end", "bullet_impact", "weapon_fire", "bomb_planted",
			"bomb_defused", "bomb_exploded", "begin_new_match", "item_purchase",
			"player_footstep", "vote_cast"
		};

		constexpr std::size_t k_mem_limit = 64ull * 1024 * 1024;
		constexpr int k_budget_main_ms = 2000;
		constexpr int k_budget_paint_ms = 30;
		constexpr int k_budget_other_ms = 50;
		constexpr std::size_t k_console_max = 400;

		struct script;

		struct ui_item
		{
			enum class kind : int { checkbox, slider_f, slider_i, combo, color, button, input, label };

			kind type{};
			std::string label{};
			std::string id{};                        // label##lua.<script>.<n>
			std::unique_ptr<xui::setting> toggle{};  // checkbox (tem bind no badge)
			float f{}, f_min{}, f_max{};
			int i{}, i_min{}, i_max{};
			std::string fmt{};
			std::vector<std::string> items{};
			std::vector<const char*> items_c{};
			xdraw::color col{ 255, 255, 255, 255 };
			std::string text{};
			int fn_ref{ LUA_NOREF };
			bool visible{ true };
			int parent{ -1 };        // >=0: mora no popup (capsula) do item `parent`
			bool has_children{};
		};

		struct script
		{
			std::string name{};
			lua_State* L{};
			std::size_t mem{};
			std::int64_t deadline{};                  // QPC; 0 = sem prazo
			int budget_ms{};
			bool loading{};
			int popup_parent{ -1 };                   // ui.popup em andamento
			bool dead{};                              // reap no proximo frame (thread do present)
			bool call_unload{ true };
			bool corrupt{};                           // falha SEH: nunca mais tocar no L
			bool ui_dirty{};
			std::map<std::string, std::vector<int>> callbacks{};
			std::vector<std::unique_ptr<ui_item>> ui{};
			nlohmann::json saved_ui = nlohmann::json::object( );
			std::int64_t file_mtime{};
		};

		std::recursive_mutex g_mtx{};
		std::vector<std::unique_ptr<script>> g_scripts{};
		int g_dispatch_depth{};
		bool g_in_paint{};
		bool g_paint_top{};       // dentro de "menu_paint"
		std::atomic<int> g_loaded_count{ 0 };
		std::atomic<bool> g_initialized{ false };

		std::map<std::string, std::string> g_errors{};     // nome -> ultimo erro
		std::set<std::string> g_autoload{};

		std::mutex g_console_mtx{};
		std::deque<console_line> g_console{};
		std::atomic<std::uint64_t> g_console_rev{ 0 };

		std::vector<script_info> g_list_cache{};
		std::chrono::steady_clock::time_point g_list_at{};
		std::chrono::steady_clock::time_point g_poll_at{};
		std::chrono::steady_clock::time_point g_save_at{};
		const auto g_start = std::chrono::steady_clock::now( );

		std::array<bool, 256> g_keys_now{};
		std::array<bool, 256> g_keys_prev{};

		std::int64_t qpc_now( )
		{
			LARGE_INTEGER v{};
			QueryPerformanceCounter( &v );
			return v.QuadPart;
		}

		std::int64_t qpc_freq( )
		{
			static std::int64_t f = [ ] { LARGE_INTEGER v{}; QueryPerformanceFrequency( &v ); return v.QuadPart; }( );
			return f;
		}

		double seconds_since_start( )
		{
			return std::chrono::duration<double>( std::chrono::steady_clock::now( ) - g_start ).count( );
		}

		// ------------------------------------------------------------------
		// strings / arquivos
		// ------------------------------------------------------------------

		std::wstring widen( std::string_view s )
		{
			if ( s.empty( ) ) return {};
			const auto n = MultiByteToWideChar( CP_UTF8, 0, s.data( ), static_cast< int >( s.size( ) ), nullptr, 0 );
			std::wstring w( static_cast< std::size_t >( std::max( n, 0 ) ), L'\0' );
			if ( n > 0 ) MultiByteToWideChar( CP_UTF8, 0, s.data( ), static_cast< int >( s.size( ) ), w.data( ), n );
			return w;
		}

		std::string narrow( std::wstring_view w )
		{
			if ( w.empty( ) ) return {};
			const auto n = WideCharToMultiByte( CP_UTF8, 0, w.data( ), static_cast< int >( w.size( ) ), nullptr, 0, nullptr, nullptr );
			std::string s( static_cast< std::size_t >( std::max( n, 0 ) ), '\0' );
			if ( n > 0 ) WideCharToMultiByte( CP_UTF8, 0, w.data( ), static_cast< int >( w.size( ) ), s.data( ), n, nullptr, nullptr );
			return s;
		}

		std::wstring g_dir{};

		const std::wstring& dir( )
		{
			if ( g_dir.empty( ) )
			{
				wchar_t buf[ MAX_PATH ]{};
#ifdef AMPHS_PREVIEW
				// testes offline: AMPHS_LUA_DIR aponta pra uma pasta descartavel
				if ( const auto o = GetEnvironmentVariableW( L"AMPHS_LUA_DIR", buf, MAX_PATH ); o > 0 && o < MAX_PATH )
				{
					g_dir = buf;
					CreateDirectoryW( g_dir.c_str( ), nullptr );
					CreateDirectoryW( ( g_dir + L"\\.data" ).c_str( ), nullptr );
					CreateDirectoryW( ( g_dir + L"\\images" ).c_str( ), nullptr );
					return g_dir;
				}
#endif
				const auto n = GetEnvironmentVariableW( L"APPDATA", buf, MAX_PATH );
				std::wstring base = ( n > 0 && n < MAX_PATH ) ? std::wstring{ buf } : std::wstring{ L"." };
				base += L"\\amphs.club";
				CreateDirectoryW( base.c_str( ), nullptr );
				base += L"\\lua";
				CreateDirectoryW( base.c_str( ), nullptr );
				CreateDirectoryW( ( base + L"\\.data" ).c_str( ), nullptr );
				CreateDirectoryW( ( base + L"\\images" ).c_str( ), nullptr );   // render.load_image
				g_dir = base;
			}
			return g_dir;
		}

		std::wstring script_path( const std::string& name )
		{
			return dir( ) + L"\\" + widen( name ) + L".lua";
		}

		std::wstring data_path( const std::string& file )
		{
			return dir( ) + L"\\.data\\" + widen( file );
		}

		std::int64_t file_mtime( const std::wstring& path )
		{
			WIN32_FILE_ATTRIBUTE_DATA a{};
			if ( !GetFileAttributesExW( path.c_str( ), GetFileExInfoStandard, &a ) ) return 0;
			ULARGE_INTEGER t{};
			t.LowPart = a.ftLastWriteTime.dwLowDateTime;
			t.HighPart = a.ftLastWriteTime.dwHighDateTime;
			// FILETIME (100 ns desde 1601) -> unix
			return static_cast< std::int64_t >( t.QuadPart / 10000000ull ) - 11644473600ll;
		}

		bool read_file( const std::wstring& path, std::string& out, std::size_t max_bytes = 4u * 1024 * 1024 )
		{
			const auto h = CreateFileW( path.c_str( ), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
				nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr );
			if ( h == INVALID_HANDLE_VALUE ) return false;
			LARGE_INTEGER size{};
			if ( !GetFileSizeEx( h, &size ) || static_cast< std::uint64_t >( size.QuadPart ) > max_bytes )
			{
				CloseHandle( h );
				return false;
			}
			out.resize( static_cast< std::size_t >( size.QuadPart ) );
			DWORD read{};
			const auto ok = out.empty( ) || ( ReadFile( h, out.data( ), static_cast< DWORD >( out.size( ) ), &read, nullptr ) && read == out.size( ) );
			CloseHandle( h );
			// BOM UTF-8 do Notepad
			if ( ok && out.size( ) >= 3 && static_cast< unsigned char >( out[ 0 ] ) == 0xEF
				&& static_cast< unsigned char >( out[ 1 ] ) == 0xBB && static_cast< unsigned char >( out[ 2 ] ) == 0xBF )
				out.erase( 0, 3 );
			return ok;
		}

		bool write_file( const std::wstring& path, std::string_view data )
		{
			// grava num .tmp e troca: editor externo nunca le arquivo pela metade
			const auto tmp = path + L".tmp";
			const auto h = CreateFileW( tmp.c_str( ), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr );
			if ( h == INVALID_HANDLE_VALUE ) return false;
			DWORD written{};
			const auto ok = data.empty( ) || ( WriteFile( h, data.data( ), static_cast< DWORD >( data.size( ) ), &written, nullptr ) && written == data.size( ) );
			CloseHandle( h );
			if ( !ok )
			{
				DeleteFileW( tmp.c_str( ) );
				return false;
			}
			return MoveFileExW( tmp.c_str( ), path.c_str( ), MOVEFILE_REPLACE_EXISTING ) != FALSE;
		}

		void save_state( )
		{
			nlohmann::json j = nlohmann::json::object( );
			j[ "autoload" ] = nlohmann::json::array( );
			for ( const auto& n : g_autoload ) j[ "autoload" ].push_back( n );
			write_file( data_path( "state.json" ), j.dump( 1, ' ', false, nlohmann::json::error_handler_t::replace ) );
		}

		void load_state( )
		{
			std::string raw{};
			if ( !read_file( data_path( "state.json" ), raw ) ) return;
			const auto j = nlohmann::json::parse( raw, nullptr, false );
			if ( j.is_discarded( ) || !j.contains( "autoload" ) || !j[ "autoload" ].is_array( ) ) return;
			for ( const auto& v : j[ "autoload" ] )
				if ( v.is_string( ) ) g_autoload.insert( v.get<std::string>( ) );
		}

		// ------------------------------------------------------------------
		// console
		// ------------------------------------------------------------------

		void push_console( log_level level, std::string text )
		{
			// uma entrada por linha (tracebacks chegam com \n)
			std::scoped_lock lock{ g_console_mtx };
			std::size_t start = 0;
			const auto t = seconds_since_start( );
			while ( start <= text.size( ) )
			{
				auto end = text.find( '\n', start );
				if ( end == std::string::npos ) end = text.size( );
				auto line = text.substr( start, end - start );
				if ( !line.empty( ) && line.back( ) == '\r' ) line.pop_back( );
				for ( auto& ch : line ) if ( ch == '\t' ) ch = ' ';
				if ( !line.empty( ) || start == 0 )
					g_console.push_back( { std::move( line ), level, t } );
				start = end + 1;
			}
			while ( g_console.size( ) > k_console_max ) g_console.pop_front( );
			++g_console_rev;
		}

		// ------------------------------------------------------------------
		// alocador / prazo
		// ------------------------------------------------------------------

		script* owner( lua_State* L )
		{
			return *static_cast< script** >( lua_getextraspace( L ) );
		}

		void* script_alloc( void* ud, void* ptr, std::size_t osize, std::size_t nsize )
		{
			auto* s = static_cast< script* >( ud );
			const auto old = ptr ? osize : 0;
			if ( nsize == 0 )
			{
				std::free( ptr );
				s->mem -= std::min( s->mem, old );
				return nullptr;
			}
			if ( nsize > old && s->mem - old + nsize > k_mem_limit )
				return nullptr;
			auto* p = std::realloc( ptr, nsize );
			if ( !p ) return nullptr;
			s->mem = s->mem - old + nsize;
			return p;
		}

		void count_hook( lua_State* L, lua_Debug* )
		{
			const auto* s = owner( L );
			if ( s && s->deadline && qpc_now( ) > s->deadline )
				luaL_error( L, "script timed out (took more than %d ms)", s->budget_ms );
		}

		int traceback_handler( lua_State* L )
		{
			const char* msg = lua_tostring( L, 1 );
			if ( !msg )
			{
				if ( luaL_callmeta( L, 1, "__tostring" ) && lua_type( L, -1 ) == LUA_TSTRING )
					return 1;
				msg = lua_pushfstring( L, "(error object is a %s value)", luaL_typename( L, 1 ) );
			}
			luaL_traceback( L, L, msg, 1 );
			return 1;
		}

		// Rede de seguranca: se algo dentro do script estourar como excecao de
		// sistema (AV numa binding, excecao C++ perdida), o jogo nao cai — o
		// script e descartado. Funcao sem objetos C++ (exigencia do __try).
		constexpr int k_seh_failure = -1000;

		int seh_pcall( lua_State* L, int nargs, int nresults, int msgh, DWORD* code )
		{
			__try
			{
				return lua_pcall( L, nargs, nresults, msgh );
			}
			__except ( *code = GetExceptionCode( ), EXCEPTION_EXECUTE_HANDLER )
			{
				return k_seh_failure;
			}
		}

		void fail( script& s, const std::string& where, const std::string& msg )
		{
			const auto text = "[" + s.name + "] " + where + ": " + msg;
			push_console( log_level::error, text );
			// so a primeira linha fica no rotulo da lista
			g_errors[ s.name ] = msg.substr( 0, msg.find( '\n' ) );
			s.dead = true;
			s.call_unload = false;
		}

		// funcao + nargs no topo; devolve false (e marca o script morto) em erro
		bool protected_call( script& s, int nargs, int nresults, int budget_ms, const std::string& where )
		{
			auto* L = s.L;
			const auto base = lua_gettop( L ) - nargs;
			lua_pushcfunction( L, traceback_handler );
			lua_insert( L, base );

			const auto prev_deadline = s.deadline;
			const auto prev_budget = s.budget_ms;
			// chamada aninhada (evento disparado de dentro de outro callback)
			// herda o prazo de fora em vez de estender
			if ( !s.deadline )
			{
				s.deadline = qpc_now( ) + qpc_freq( ) * budget_ms / 1000;
				s.budget_ms = budget_ms;
			}

			++g_dispatch_depth;
			DWORD seh_code{};
			const auto r = seh_pcall( L, nargs, nresults, base, &seh_code );
			--g_dispatch_depth;

			s.deadline = prev_deadline;
			s.budget_ms = prev_budget;

			if ( r == k_seh_failure )
			{
				// estado interno do Lua ficou pela metade: nunca mais tocar nele
				// (nem lua_close — vaza o estado, mas o jogo segue de pe)
				char buf[ 96 ]{};
				std::snprintf( buf, sizeof( buf ), "internal fault 0x%08lX (script disabled to protect the game)", seh_code );
				s.corrupt = true;
				fail( s, where, buf );
				return false;
			}

			if ( r != LUA_OK )
			{
				const char* m = lua_tostring( L, -1 );
				std::string msg = m ? m : "unknown error";
				lua_pop( L, 1 );
				lua_remove( L, base );
				fail( s, where, msg );
				return false;
			}
			lua_remove( L, base );
			return true;
		}

		// ------------------------------------------------------------------
		// helpers de argumentos
		// ------------------------------------------------------------------

		float num( lua_State* L, int idx ) { return static_cast< float >( luaL_checknumber( L, idx ) ); }
		float opt_num( lua_State* L, int idx, float def ) { return static_cast< float >( luaL_optnumber( L, idx, def ) ); }

		std::uint8_t clamp_byte( lua_Number v )
		{
			if ( !std::isfinite( v ) ) return 0;
			return static_cast< std::uint8_t >( std::clamp( v, 0.0, 255.0 ) );
		}

		int hex_digit( char c )
		{
			if ( c >= '0' && c <= '9' ) return c - '0';
			if ( c >= 'a' && c <= 'f' ) return c - 'a' + 10;
			if ( c >= 'A' && c <= 'F' ) return c - 'A' + 10;
			return -1;
		}

		bool parse_hex( std::string_view s, xdraw::color& out )
		{
			if ( !s.empty( ) && s[ 0 ] == '#' ) s.remove_prefix( 1 );
			if ( s.size( ) != 6 && s.size( ) != 8 ) return false;
			std::uint8_t v[ 4 ]{ 0, 0, 0, 255 };
			for ( std::size_t i = 0; i < s.size( ) / 2; ++i )
			{
				const auto hi = hex_digit( s[ i * 2 ] ), lo = hex_digit( s[ i * 2 + 1 ] );
				if ( hi < 0 || lo < 0 ) return false;
				v[ i ] = static_cast< std::uint8_t >( hi * 16 + lo );
			}
			out = { v[ 0 ], v[ 1 ], v[ 2 ], v[ 3 ] };
			return true;
		}

		// aceita color(), {r,g,b,a}, {r=,g=,b=,a=} ou "#rrggbb[aa]"
		xdraw::color check_color( lua_State* L, int idx )
		{
			xdraw::color c{ 255, 255, 255, 255 };
			if ( lua_type( L, idx ) == LUA_TSTRING )
			{
				if ( !parse_hex( lua_tostring( L, idx ), c ) )
					luaL_argerror( L, idx, "invalid hex color" );
				return c;
			}
			if ( !lua_istable( L, idx ) )
			{
				luaL_typeerror( L, idx, "color" );
				return c;
			}
			idx = lua_absindex( L, idx );
			auto field = [ & ]( const char* key, int arr, lua_Number def ) -> lua_Number
			{
				lua_getfield( L, idx, key );
				if ( lua_isnumber( L, -1 ) ) { const auto v = lua_tonumber( L, -1 ); lua_pop( L, 1 ); return v; }
				lua_pop( L, 1 );
				lua_rawgeti( L, idx, arr );
				const auto v = lua_isnumber( L, -1 ) ? lua_tonumber( L, -1 ) : def;
				lua_pop( L, 1 );
				return v;
			};
			c.r = clamp_byte( field( "r", 1, 255 ) );
			c.g = clamp_byte( field( "g", 2, 255 ) );
			c.b = clamp_byte( field( "b", 3, 255 ) );
			c.a = clamp_byte( field( "a", 4, 255 ) );
			return c;
		}

		void push_color( lua_State* L, const xdraw::color& c )
		{
			lua_createtable( L, 0, 4 );
			lua_pushinteger( L, c.r ); lua_setfield( L, -2, "r" );
			lua_pushinteger( L, c.g ); lua_setfield( L, -2, "g" );
			lua_pushinteger( L, c.b ); lua_setfield( L, -2, "b" );
			lua_pushinteger( L, c.a ); lua_setfield( L, -2, "a" );
			if ( lua_getfield( L, LUA_REGISTRYINDEX, "amphs.color_mt" ) == LUA_TTABLE )
				lua_setmetatable( L, -2 );
			else
				lua_pop( L, 1 );
		}

		// ------------------------------------------------------------------
		// base: print / load seguro
		// ------------------------------------------------------------------

		std::string concat_args( lua_State* L, int first )
		{
			std::string out{};
			const auto n = lua_gettop( L );
			for ( int i = first; i <= n; ++i )
			{
				std::size_t len{};
				const char* s = luaL_tolstring( L, i, &len );
				if ( i > first ) out += "  ";
				out.append( s, len );
				lua_pop( L, 1 );
				if ( out.size( ) > 4096 ) { out.resize( 4096 ); out += "..."; break; }
			}
			return out;
		}

		int l_print( lua_State* L )
		{
			push_console( log_level::script, "[" + owner( L )->name + "] " + concat_args( L, 1 ) );
			return 0;
		}

		int l_print_error( lua_State* L )
		{
			push_console( log_level::error, "[" + owner( L )->name + "] " + concat_args( L, 1 ) );
			return 0;
		}

		// load() seguro: sandbox.cpp

		// ------------------------------------------------------------------
		// callbacks
		// ------------------------------------------------------------------

		bool valid_callback_name( std::string_view n )
		{
			for ( const auto* c : k_cb_names ) if ( n == c ) return true;
			for ( const auto* e : k_event_names ) if ( n == e ) return true;
			return false;
		}

		int l_callbacks_add( lua_State* L )
		{
			const std::string name = luaL_checkstring( L, 1 );
			luaL_checktype( L, 2, LUA_TFUNCTION );
			if ( !valid_callback_name( name ) )
				return luaL_error( L, "unknown callback '%s'", name.c_str( ) );
			auto* s = owner( L );
			lua_pushvalue( L, 2 );
			s->callbacks[ name ].push_back( luaL_ref( L, LUA_REGISTRYINDEX ) );
			return 0;
		}

		int l_callbacks_remove( lua_State* L )
		{
			const std::string name = luaL_checkstring( L, 1 );
			luaL_checktype( L, 2, LUA_TFUNCTION );
			auto* s = owner( L );
			auto it = s->callbacks.find( name );
			if ( it == s->callbacks.end( ) ) return 0;
			auto& refs = it->second;
			for ( auto r = refs.begin( ); r != refs.end( ); ++r )
			{
				lua_rawgeti( L, LUA_REGISTRYINDEX, *r );
				const auto same = lua_rawequal( L, -1, 2 );
				lua_pop( L, 1 );
				if ( same )
				{
					luaL_unref( L, LUA_REGISTRYINDEX, *r );
					refs.erase( r );
					break;
				}
			}
			return 0;
		}

		// render.*: api_render.cpp (detail::open_render_api)

		// ------------------------------------------------------------------
		// ui
		// ------------------------------------------------------------------

		struct ui_handle
		{
			script* owner{};
			int index{};
		};

		constexpr const char* k_ui_mt = "amphs.ui";

		ui_item& check_ui( lua_State* L, int idx )
		{
			auto* h = static_cast< ui_handle* >( luaL_checkudata( L, idx, k_ui_mt ) );
			auto* s = owner( L );
			if ( h->owner != s || h->index < 0 || h->index >= static_cast< int >( s->ui.size( ) ) )
				luaL_error( L, "invalid ui element" );
			return *s->ui[ static_cast< std::size_t >( h->index ) ];
		}

		ui_item& new_ui( lua_State* L, ui_item::kind kind, const char* label )
		{
			auto* s = owner( L );
			if ( !s->loading )
				luaL_error( L, "ui elements must be created while the script loads (top level)" );
			if ( s->ui.size( ) >= 128 )
				luaL_error( L, "too many ui elements (max 128)" );
			auto item = std::make_unique<ui_item>( );
			item->type = kind;
			item->label = label;
			if ( item->label.size( ) > 64 ) item->label.resize( 64 );
			item->id = item->label + "##lua." + s->name + "." + std::to_string( s->ui.size( ) );
			item->parent = s->popup_parent;
			if ( s->popup_parent >= 0 ) s->ui[ static_cast< std::size_t >( s->popup_parent ) ]->has_children = true;
			s->ui.push_back( std::move( item ) );

			auto* h = static_cast< ui_handle* >( lua_newuserdatauv( L, sizeof( ui_handle ), 0 ) );
			h->owner = s;
			h->index = static_cast< int >( s->ui.size( ) - 1 );
			luaL_setmetatable( L, k_ui_mt );
			return *s->ui.back( );
		}

		const nlohmann::json* saved_value( lua_State* L, const std::string& label )
		{
			auto* s = owner( L );
			const auto it = s->saved_ui.find( label );
			return it == s->saved_ui.end( ) ? nullptr : &*it;
		}

		int l_ui_checkbox( lua_State* L )
		{
			const char* label = luaL_checkstring( L, 1 );
			const bool def = lua_toboolean( L, 2 );
			auto& it = new_ui( L, ui_item::kind::checkbox, label );
			// setting sem categoria: nunca entra no config do cheat (config::initialize
			// ja rodou e ignora category vazia), mas o badge de bind funciona
			it.toggle = std::make_unique<xui::setting>( def );
			if ( const auto* v = saved_value( L, it.label ); v && v->is_object( ) )
			{
				// sem value()/try: excecao C++ nao funciona na DLL manual-mapped
				const auto b = v->find( "v" );
				if ( b != v->end( ) && b->is_boolean( ) ) it.toggle->value = it.toggle->armed = b->get<bool>( );
				const auto k = v->find( "k" );
				if ( k != v->end( ) && k->is_number( ) ) it.toggle->bind.key = std::clamp( static_cast< int >( k->get<double>( ) ), 0, 255 );
				const auto m = v->find( "m" );
				if ( m != v->end( ) && m->is_number( ) ) it.toggle->bind.mode = static_cast< xui::bind_mode >( std::clamp( static_cast< int >( m->get<double>( ) ), 0, 3 ) );
			}
			return 1;
		}

		int l_ui_slider( lua_State* L )
		{
			const char* label = luaL_checkstring( L, 1 );
			const auto is_int = lua_isinteger( L, 2 ) && lua_isinteger( L, 3 ) && ( lua_isnoneornil( L, 4 ) || lua_isinteger( L, 4 ) );
			auto min_v = luaL_checknumber( L, 2 );
			auto max_v = luaL_checknumber( L, 3 );
			if ( max_v < min_v ) std::swap( min_v, max_v );
			const auto def = std::clamp( luaL_optnumber( L, 4, min_v ), min_v, max_v );
			const char* fmt = luaL_optstring( L, 5, nullptr );
			auto& it = new_ui( L, is_int ? ui_item::kind::slider_i : ui_item::kind::slider_f, label );
			const auto* v = saved_value( L, it.label );
			if ( is_int )
			{
				it.i_min = static_cast< int >( min_v );
				it.i_max = static_cast< int >( max_v );
				it.i = static_cast< int >( def );
				if ( v && v->is_number( ) ) it.i = std::clamp( static_cast< int >( v->get<double>( ) ), it.i_min, it.i_max );
				it.fmt = fmt ? fmt : "%d";
			}
			else
			{
				it.f_min = static_cast< float >( min_v );
				it.f_max = static_cast< float >( max_v );
				it.f = static_cast< float >( def );
				if ( v && v->is_number( ) ) it.f = std::clamp( static_cast< float >( v->get<double>( ) ), it.f_min, it.f_max );
				it.fmt = fmt ? fmt : "%.2f";
			}
			// formato vem do script: so aceita um especificador numerico simples
			if ( it.fmt.find( "%s" ) != std::string::npos || it.fmt.find( "%n" ) != std::string::npos || std::count( it.fmt.begin( ), it.fmt.end( ), '%' ) > 1 )
				it.fmt = is_int ? "%d" : "%.2f";
			return 1;
		}

		int l_ui_combo( lua_State* L )
		{
			const char* label = luaL_checkstring( L, 1 );
			luaL_checktype( L, 2, LUA_TTABLE );
			const auto n = std::min<lua_Integer>( luaL_len( L, 2 ), 64 );
			if ( n <= 0 ) return luaL_argerror( L, 2, "combo needs at least one item" );
			std::vector<std::string> items{};
			for ( lua_Integer i = 1; i <= n; ++i )
			{
				lua_rawgeti( L, 2, i );
				std::size_t len{};
				const char* s = luaL_tolstring( L, -1, &len );
				items.emplace_back( s, std::min<std::size_t>( len, 48 ) );
				lua_pop( L, 2 );
			}
			const auto def = static_cast< int >( std::clamp<lua_Integer>( luaL_optinteger( L, 3, 1 ), 1, n ) ) - 1;
			auto& it = new_ui( L, ui_item::kind::combo, label );
			it.items = std::move( items );
			for ( const auto& s : it.items ) it.items_c.push_back( s.c_str( ) );
			it.i = def;
			if ( const auto* v = saved_value( L, it.label ); v && v->is_number( ) )
				it.i = std::clamp( static_cast< int >( v->get<double>( ) ), 0, static_cast< int >( it.items.size( ) ) - 1 );
			return 1;
		}

		int l_ui_color( lua_State* L )
		{
			const char* label = luaL_checkstring( L, 1 );
			const auto def = lua_isnoneornil( L, 2 ) ? xdraw::color{ 255, 255, 255, 255 } : check_color( L, 2 );
			auto& it = new_ui( L, ui_item::kind::color, label );
			it.col = def;
			if ( const auto* v = saved_value( L, it.label ); v && v->is_array( ) && v->size( ) == 4
				&& ( *v )[ 0 ].is_number( ) && ( *v )[ 1 ].is_number( ) && ( *v )[ 2 ].is_number( ) && ( *v )[ 3 ].is_number( ) )
				it.col = { clamp_byte( ( *v )[ 0 ].get<double>( ) ), clamp_byte( ( *v )[ 1 ].get<double>( ) ),
					clamp_byte( ( *v )[ 2 ].get<double>( ) ), clamp_byte( ( *v )[ 3 ].get<double>( ) ) };
			return 1;
		}

		int l_ui_button( lua_State* L )
		{
			const char* label = luaL_checkstring( L, 1 );
			luaL_checktype( L, 2, LUA_TFUNCTION );
			lua_pushvalue( L, 2 );
			const auto ref = luaL_ref( L, LUA_REGISTRYINDEX );
			auto& it = new_ui( L, ui_item::kind::button, label );
			it.fn_ref = ref;
			return 1;
		}

		int l_ui_input( lua_State* L )
		{
			const char* label = luaL_checkstring( L, 1 );
			const char* def = luaL_optstring( L, 2, "" );
			auto& it = new_ui( L, ui_item::kind::input, label );
			it.text = def;
			if ( const auto* v = saved_value( L, it.label ); v && v->is_string( ) )
				it.text = v->get<std::string>( );
			if ( it.text.size( ) > 256 ) it.text.resize( 256 );
			return 1;
		}

		int l_ui_label( lua_State* L )
		{
			const char* label = luaL_checkstring( L, 1 );
			auto& it = new_ui( L, ui_item::kind::label, label );
			if ( !lua_isnoneornil( L, 2 ) ) it.col = check_color( L, 2 );
			else it.col = { 0, 0, 0, 0 };
			return 1;
		}

		int l_ui_get( lua_State* L )
		{
			auto& it = check_ui( L, 1 );
			switch ( it.type )
			{
			case ui_item::kind::checkbox: lua_pushboolean( L, it.toggle && it.toggle->value ); return 1;
			case ui_item::kind::slider_f: lua_pushnumber( L, it.f ); return 1;
			case ui_item::kind::slider_i: lua_pushinteger( L, it.i ); return 1;
			case ui_item::kind::combo:
				lua_pushinteger( L, it.i + 1 );
				lua_pushstring( L, it.items[ static_cast< std::size_t >( it.i ) ].c_str( ) );
				return 2;
			case ui_item::kind::color: push_color( L, it.col ); return 1;
			case ui_item::kind::input: lua_pushlstring( L, it.text.data( ), it.text.size( ) ); return 1;
			case ui_item::kind::label: lua_pushstring( L, it.label.c_str( ) ); return 1;
			default: lua_pushnil( L ); return 1;
			}
		}

		int l_ui_set( lua_State* L )
		{
			auto& it = check_ui( L, 1 );
			auto* s = owner( L );
			switch ( it.type )
			{
			case ui_item::kind::checkbox:
				if ( it.toggle ) it.toggle->value = it.toggle->armed = lua_toboolean( L, 2 );
				break;
			case ui_item::kind::slider_f: it.f = std::clamp( num( L, 2 ), it.f_min, it.f_max ); break;
			case ui_item::kind::slider_i: it.i = std::clamp( static_cast< int >( luaL_checkinteger( L, 2 ) ), it.i_min, it.i_max ); break;
			case ui_item::kind::combo:
				it.i = std::clamp( static_cast< int >( luaL_checkinteger( L, 2 ) ) - 1, 0, static_cast< int >( it.items.size( ) ) - 1 );
				break;
			case ui_item::kind::color: it.col = check_color( L, 2 ); break;
			case ui_item::kind::input: it.text = luaL_checkstring( L, 2 ); if ( it.text.size( ) > 256 ) it.text.resize( 256 ); break;
			case ui_item::kind::label:
				it.label = luaL_checkstring( L, 2 );
				if ( it.label.size( ) > 128 ) it.label.resize( 128 );
				break;
			default: break;
			}
			s->ui_dirty = true;
			return 0;
		}

		// ui.popup(el, fn) / el:popup(fn): o que fn criar vai pra capsula de
		// configuracoes ao lado de `el` (igual "box" > cores/estilo no ESP do menu)
		int l_ui_popup( lua_State* L )
		{
			auto* h = static_cast< ui_handle* >( luaL_checkudata( L, 1, k_ui_mt ) );
			luaL_checktype( L, 2, LUA_TFUNCTION );
			auto* s = owner( L );
			if ( h->owner != s || h->index < 0 || h->index >= static_cast< int >( s->ui.size( ) ) )
				return luaL_error( L, "invalid ui element" );
			if ( !s->loading )
				return luaL_error( L, "ui.popup must be used while the script loads (top level)" );
			if ( s->popup_parent >= 0 )
				return luaL_error( L, "popups can't be nested" );
			const auto kind = s->ui[ static_cast< std::size_t >( h->index ) ]->type;
			if ( kind == ui_item::kind::button || kind == ui_item::kind::label )
				return luaL_error( L, "popup needs a checkbox, slider, combo, color or input as parent" );

			s->popup_parent = h->index;
			lua_pushvalue( L, 2 );
			const auto r = lua_pcall( L, 0, 0, 0 );
			s->popup_parent = -1;
			if ( r != LUA_OK ) return lua_error( L );
			lua_pushvalue( L, 1 );
			return 1;
		}

		int l_ui_visible( lua_State* L )
		{
			auto& it = check_ui( L, 1 );
			it.visible = lua_toboolean( L, 2 );
			return 0;
		}

		int l_ui_tostring( lua_State* L )
		{
			auto& it = check_ui( L, 1 );
			lua_pushfstring( L, "ui(%s)", it.label.c_str( ) );
			return 1;
		}

		// ------------------------------------------------------------------
		// input / client / script / json
		// ------------------------------------------------------------------

		int check_vk( lua_State* L, int idx )
		{
			if ( lua_type( L, idx ) == LUA_TSTRING )
			{
				std::size_t len{};
				const char* s = lua_tolstring( L, idx, &len );
				if ( len == 1 )
				{
					const auto c = static_cast< char >( std::toupper( static_cast< unsigned char >( s[ 0 ] ) ) );
					if ( ( c >= 'A' && c <= 'Z' ) || ( c >= '0' && c <= '9' ) ) return c;
				}
				luaL_argerror( L, idx, "expected a virtual-key code or a single letter/digit" );
			}
			const auto vk = static_cast< int >( luaL_checkinteger( L, idx ) );
			if ( vk <= 0 || vk > 255 ) luaL_argerror( L, idx, "virtual-key out of range" );
			return vk;
		}

		int l_input_down( lua_State* L )
		{
			lua_pushboolean( L, g_keys_now[ static_cast< std::size_t >( check_vk( L, 1 ) ) ] );
			return 1;
		}

		int l_input_pressed( lua_State* L )
		{
			const auto vk = static_cast< std::size_t >( check_vk( L, 1 ) );
			lua_pushboolean( L, g_keys_now[ vk ] && !g_keys_prev[ vk ] );
			return 1;
		}

		int l_input_mouse( lua_State* L )
		{
			POINT p{};
			GetCursorPos( &p );
			if ( const auto wnd = rendering::g_context.get_window( ) ) ScreenToClient( wnd, &p );
			lua_pushinteger( L, p.x );
			lua_pushinteger( L, p.y );
			return 2;
		}

		int l_input_menu_open( lua_State* L )
		{
			lua_pushboolean( L, rendering::g_menu.is_open( ) );
			return 1;
		}

		int l_client_username( lua_State* L )
		{
			const auto u = session::get( ).username;
			lua_pushstring( L, u.empty( ) ? "user" : u.c_str( ) );
			return 1;
		}

		int l_client_time( lua_State* L )
		{
			lua_pushnumber( L, seconds_since_start( ) );
			return 1;
		}

		int l_client_frametime( lua_State* L )
		{
			lua_pushnumber( L, xdraw::delta_time( ) );
			return 1;
		}

		int l_client_fps( lua_State* L )
		{
			// inteiro: string.format("%d", client.fps()) com float dava erro de script
			lua_pushinteger( L, static_cast< lua_Integer >( std::lround( std::max( 0.0f, xdraw::framerate( ) ) ) ) );
			return 1;
		}

		int l_script_unload( lua_State* L )
		{
			auto* s = owner( L );
			s->dead = true;
			push_console( log_level::info, "[" + s->name + "] requested unload" );
			return 0;
		}

		// json: tabelas sem ciclo, profundidade <= 32
		nlohmann::json to_json( lua_State* L, int idx, int depth )
		{
			if ( depth > 32 ) luaL_error( L, "json.encode: nesting too deep" );
			idx = lua_absindex( L, idx );
			switch ( lua_type( L, idx ) )
			{
			case LUA_TNIL: return nullptr;
			case LUA_TBOOLEAN: return static_cast< bool >( lua_toboolean( L, idx ) );
			case LUA_TNUMBER:
				if ( lua_isinteger( L, idx ) ) return static_cast< std::int64_t >( lua_tointeger( L, idx ) );
				return lua_tonumber( L, idx );
			case LUA_TSTRING: { std::size_t len{}; const char* s = lua_tolstring( L, idx, &len ); return std::string{ s, len }; }
			case LUA_TTABLE:
			{
				const auto len = luaL_len( L, idx );
				bool is_array = len > 0;
				if ( is_array )
				{
					// so e array se todas as chaves forem 1..len
					lua_pushnil( L );
					lua_Integer count = 0;
					while ( lua_next( L, idx ) )
					{
						lua_pop( L, 1 );
						++count;
						if ( !lua_isinteger( L, -1 ) ) is_array = false;
					}
					if ( count != len ) is_array = false;
				}
				if ( is_array )
				{
					auto arr = nlohmann::json::array( );
					for ( lua_Integer i = 1; i <= len; ++i )
					{
						lua_rawgeti( L, idx, i );
						arr.push_back( to_json( L, -1, depth + 1 ) );
						lua_pop( L, 1 );
					}
					return arr;
				}
				auto obj = nlohmann::json::object( );
				lua_pushnil( L );
				while ( lua_next( L, idx ) )
				{
					lua_pushvalue( L, -2 );
					std::size_t klen{};
					const char* k = luaL_tolstring( L, -1, &klen );
					obj[ std::string{ k, klen } ] = to_json( L, -3, depth + 1 );
					lua_pop( L, 3 );
				}
				return obj;
			}
			default:
				luaL_error( L, "json.encode: cannot encode %s", luaL_typename( L, idx ) );
				return nullptr;
			}
		}

		void push_json( lua_State* L, const nlohmann::json& j, int depth )
		{
			if ( depth > 64 ) { lua_pushnil( L ); return; }
			luaL_checkstack( L, 4, "json too deep" );
			if ( j.is_null( ) ) lua_pushnil( L );
			else if ( j.is_boolean( ) ) lua_pushboolean( L, j.get<bool>( ) );
			else if ( j.is_number_integer( ) ) lua_pushinteger( L, j.get<std::int64_t>( ) );
			else if ( j.is_number( ) ) lua_pushnumber( L, j.get<double>( ) );
			else if ( j.is_string( ) ) { const auto& s = j.get_ref<const std::string&>( ); lua_pushlstring( L, s.data( ), s.size( ) ); }
			else if ( j.is_array( ) )
			{
				lua_createtable( L, static_cast< int >( std::min<std::size_t>( j.size( ), 1u << 16 ) ), 0 );
				lua_Integer i = 1;
				for ( const auto& v : j ) { push_json( L, v, depth + 1 ); lua_rawseti( L, -2, i++ ); }
			}
			else
			{
				lua_createtable( L, 0, static_cast< int >( std::min<std::size_t>( j.size( ), 1u << 16 ) ) );
				for ( auto it = j.begin( ); it != j.end( ); ++it )
				{
					push_json( L, it.value( ), depth + 1 );
					lua_setfield( L, -2, it.key( ).c_str( ) );
				}
			}
		}

		int l_json_encode( lua_State* L )
		{
			luaL_checkany( L, 1 );
			const auto s = to_json( L, 1, 0 ).dump( lua_toboolean( L, 2 ) ? 2 : -1, ' ', false, nlohmann::json::error_handler_t::replace );
			lua_pushlstring( L, s.data( ), s.size( ) );
			return 1;
		}

		int l_json_decode( lua_State* L )
		{
			std::size_t len{};
			const char* s = luaL_checklstring( L, 1, &len );
			const auto j = nlohmann::json::parse( std::string_view{ s, len }, nullptr, false );
			if ( j.is_discarded( ) ) { lua_pushnil( L ); lua_pushstring( L, "invalid json" ); return 2; }
			push_json( L, j, 0 );
			return 1;
		}

		// ------------------------------------------------------------------
		// prelude: vector / color / utilidades em Lua puro
		// ------------------------------------------------------------------

#include "prelude.inc"

		int l_register_prelude( lua_State* L )
		{
			lua_pushvalue( L, 1 );
			lua_setfield( L, LUA_REGISTRYINDEX, "amphs.vector_mt" );
			lua_pushvalue( L, 2 );
			lua_setfield( L, LUA_REGISTRYINDEX, "amphs.color_mt" );
			return 0;
		}

		// ------------------------------------------------------------------
		// montagem do estado
		// ------------------------------------------------------------------

		void set_funcs( lua_State* L, const char* table, const luaL_Reg* funcs )
		{
			if ( lua_getglobal( L, table ) != LUA_TTABLE )
			{
				lua_pop( L, 1 );
				lua_newtable( L );
			}
			luaL_setfuncs( L, funcs, 0 );
			lua_setglobal( L, table );
		}

		// open_sandbox: sandbox.cpp (detail::open_sandbox)

		void open_api( lua_State* L, script& s )
		{
			static const luaL_Reg callbacks_f[]{
				{ "add", l_callbacks_add }, { "remove", l_callbacks_remove }, { nullptr, nullptr } };
			set_funcs( L, "callbacks", callbacks_f );

			lua_pushcfunction( L, l_print );
			lua_setglobal( L, "print" );
			lua_pushcfunction( L, l_print_error );
			lua_setglobal( L, "print_error" );

			// render.* + client.notify (api_render.cpp)
			detail::open_render_api( L );

			static const luaL_Reg ui_f[]{
				{ "checkbox", l_ui_checkbox }, { "slider", l_ui_slider }, { "combo", l_ui_combo },
				{ "color", l_ui_color }, { "button", l_ui_button }, { "input", l_ui_input },
				{ "label", l_ui_label }, { "popup", l_ui_popup }, { nullptr, nullptr } };
			set_funcs( L, "ui", ui_f );

			luaL_newmetatable( L, k_ui_mt );
			static const luaL_Reg ui_m[]{
				{ "get", l_ui_get }, { "set", l_ui_set }, { "set_visible", l_ui_visible }, { "popup", l_ui_popup }, { nullptr, nullptr } };
			luaL_newlib( L, ui_m );
			lua_setfield( L, -2, "__index" );
			lua_pushcfunction( L, l_ui_tostring );
			lua_setfield( L, -2, "__tostring" );
			lua_pop( L, 1 );

			static const luaL_Reg input_f[]{
				{ "is_key_down", l_input_down }, { "is_key_pressed", l_input_pressed },
				{ "mouse_pos", l_input_mouse }, { "is_menu_open", l_input_menu_open }, { nullptr, nullptr } };
			set_funcs( L, "input", input_f );

			static const luaL_Reg client_f[]{
				{ "username", l_client_username }, { "time", l_client_time },
				{ "frametime", l_client_frametime }, { "fps", l_client_fps }, { nullptr, nullptr } };
			set_funcs( L, "client", client_f );

			static const luaL_Reg json_f[]{ { "encode", l_json_encode }, { "decode", l_json_decode }, { nullptr, nullptr } };
			set_funcs( L, "json", json_f );

			lua_newtable( L );
			lua_pushstring( L, s.name.c_str( ) );
			lua_setfield( L, -2, "name" );
			lua_pushcfunction( L, l_script_unload );
			lua_setfield( L, -2, "unload" );
			lua_setglobal( L, "script" );
		}

		bool run_prelude( lua_State* L )
		{
			if ( luaL_loadbufferx( L, k_prelude, std::strlen( k_prelude ), "=prelude", "t" ) != LUA_OK )
			{
				push_console( log_level::error, std::string{ "prelude: " } + lua_tostring( L, -1 ) );
				lua_pop( L, 1 );
				return false;
			}
			lua_pushcfunction( L, l_register_prelude );
			if ( lua_pcall( L, 1, 0, 0 ) != LUA_OK )
			{
				push_console( log_level::error, std::string{ "prelude: " } + lua_tostring( L, -1 ) );
				lua_pop( L, 1 );
				return false;
			}
			return true;
		}

		// ------------------------------------------------------------------
		// persistencia da UI do script
		// ------------------------------------------------------------------

		void save_ui( script& s )
		{
			if ( s.ui.empty( ) ) return;
			nlohmann::json j = nlohmann::json::object( );
			for ( const auto& p : s.ui )
			{
				const auto& it = *p;
				switch ( it.type )
				{
				case ui_item::kind::checkbox:
					if ( it.toggle )
						j[ it.label ] = { { "v", it.toggle->value }, { "k", it.toggle->bind.key }, { "m", static_cast< int >( it.toggle->bind.mode ) } };
					break;
				case ui_item::kind::slider_f: j[ it.label ] = it.f; break;
				case ui_item::kind::slider_i: j[ it.label ] = it.i; break;
				case ui_item::kind::combo: j[ it.label ] = it.i; break;
				case ui_item::kind::color: j[ it.label ] = { it.col.r, it.col.g, it.col.b, it.col.a }; break;
				case ui_item::kind::input: j[ it.label ] = it.text; break;
				default: break;
				}
			}
			write_file( data_path( s.name + ".json" ), j.dump( 1, ' ', false, nlohmann::json::error_handler_t::replace ) );
			s.ui_dirty = false;
		}

		// ------------------------------------------------------------------
		// ciclo de vida
		// ------------------------------------------------------------------

		script* find( const std::string& name )
		{
			for ( auto& s : g_scripts ) if ( s->name == name ) return s.get( );
			return nullptr;
		}

		void call_named( script& s, const char* name, int budget, const std::function<int( lua_State* )>& push_args )
		{
			if ( s.dead || s.corrupt ) return;
			const auto it = s.callbacks.find( name );
			if ( it == s.callbacks.end( ) || it->second.empty( ) ) return;
			// empilhar funcao/args acontece FORA do pcall: sem folga de memoria,
			// um erro de alocacao ali vira panic (abort do jogo). Script colado
			// no teto de 64 MB e descarregado antes.
			if ( s.mem + 1024 * 1024 > k_mem_limit || !lua_checkstack( s.L, 8 ) )
			{
				fail( s, std::string{ "callback '" } + name + "'", "not enough memory (64 MB limit)" );
				return;
			}
			// copia: o callback pode registrar/remover callbacks
			const auto refs = it->second;
			for ( const auto ref : refs )
			{
				if ( s.dead ) return;
				lua_rawgeti( s.L, LUA_REGISTRYINDEX, ref );
				const auto nargs = push_args ? push_args( s.L ) : 0;
				if ( !protected_call( s, nargs, 0, budget, std::string{ "callback '" } + name + "'" ) )
					return;
			}
		}

		void destroy( script& s )
		{
			if ( s.L )
			{
				if ( s.call_unload && !s.loading && !s.corrupt )
				{
					s.dead = false;   // deixa o unload rodar
					call_named( s, "unload", k_budget_other_ms, nullptr );
				}
				save_ui( s );
				for ( auto& it : s.ui )
				{
					if ( it->toggle ) xui::binds::unregister_setting( it->toggle.get( ) );
				}
				// estado corrompido por falha SEH: vaza de proposito (lua_close
				// andaria em estruturas pela metade)
				if ( !s.corrupt ) lua_close( s.L );
				s.L = nullptr;
			}
			s.ui.clear( );
		}

		void reap( )
		{
			if ( g_dispatch_depth > 0 ) return;
			for ( auto it = g_scripts.begin( ); it != g_scripts.end( ); )
			{
				if ( ( *it )->dead )
				{
					auto name = ( *it )->name;
					destroy( **it );
					it = g_scripts.erase( it );
					push_console( log_level::info, "unloaded " + name );
				}
				else
				{
					++it;
				}
			}
			g_loaded_count = static_cast< int >( g_scripts.size( ) );
		}

		bool load_locked( const std::string& name )
		{
			if ( find( name ) ) return true;

			std::string src{};
			if ( !read_file( script_path( name ), src ) )
			{
				g_errors[ name ] = "could not read file";
				push_console( log_level::error, "[" + name + "] could not read " + narrow( script_path( name ) ) );
				return false;
			}

			auto s = std::make_unique<script>( );
			s->name = name;
			s->file_mtime = file_mtime( script_path( name ) );
			{
				std::string raw{};
				if ( read_file( data_path( name + ".json" ), raw ) )
				{
					auto j = nlohmann::json::parse( raw, nullptr, false );
					if ( !j.is_discarded( ) && j.is_object( ) ) s->saved_ui = std::move( j );
				}
			}

			auto* L = lua_newstate( script_alloc, s.get( ) );
			if ( !L )
			{
				g_errors[ name ] = "out of memory";
				return false;
			}
			s->L = L;
			*static_cast< script** >( lua_getextraspace( L ) ) = s.get( );
			lua_sethook( L, count_hook, LUA_MASKCOUNT, 1000 );

			detail::open_sandbox( L );
			open_api( L, *s );
			if ( !run_prelude( L ) )
			{
				lua_close( L );
				g_errors[ name ] = "internal error (prelude)";
				return false;
			}
			detail::open_game_api( L );

			// chunkname "=nome" -> erros saem como "nome:12: ..." (o editor le a linha)
			const auto chunk = "=" + name;
			if ( luaL_loadbufferx( L, src.data( ), src.size( ), chunk.c_str( ), "t" ) != LUA_OK )
			{
				const std::string msg = lua_tostring( L, -1 ) ? lua_tostring( L, -1 ) : "syntax error";
				push_console( log_level::error, "[" + name + "] " + msg );
				g_errors[ name ] = msg;
				s->call_unload = false;
				destroy( *s );
				return false;
			}

			s->loading = true;
			g_scripts.push_back( std::move( s ) );
			auto& ref = *g_scripts.back( );
			const auto ok = protected_call( ref, 0, 0, k_budget_main_ms, "load" );
			ref.loading = false;

			if ( !ok || ref.dead )
			{
				// erro no top level (ou script.unload() durante o load)
				const auto errored = !ok;
				destroy( ref );
				g_scripts.pop_back( );
				g_loaded_count = static_cast< int >( g_scripts.size( ) );
				if ( !errored ) push_console( log_level::info, "[" + name + "] unloaded during load" );
				return false;
			}

			g_errors.erase( name );
			g_loaded_count = static_cast< int >( g_scripts.size( ) );
			push_console( log_level::info, "loaded " + name );
			return true;
		}

		void poll_files( )
		{
			const auto now = std::chrono::steady_clock::now( );
			if ( now - g_poll_at < std::chrono::seconds{ 1 } ) return;
			g_poll_at = now;

			// hot reload: arquivo de script carregado mudou no disco (VS Code etc.)
			std::vector<std::string> changed{};
			for ( const auto& s : g_scripts )
			{
				if ( s->dead ) continue;
				const auto m = file_mtime( script_path( s->name ) );
				if ( m && m != s->file_mtime ) changed.push_back( s->name );
			}
			for ( const auto& n : changed )
			{
				push_console( log_level::info, "[" + n + "] file changed, reloading" );
				if ( auto* s = find( n ) ) { s->dead = true; }
				reap( );
				load_locked( n );
			}

			if ( now - g_save_at > std::chrono::seconds{ 5 } )
			{
				g_save_at = now;
				for ( const auto& s : g_scripts )
					if ( s->ui_dirty && !s->dead ) save_ui( *s );
			}
		}

		void ensure_initialized( )
		{
			if ( g_initialized.exchange( true ) ) return;
			dir( );
			load_state( );
			push_console( log_level::info, "lua " LUA_VERSION_MAJOR "." LUA_VERSION_MINOR " ready - scripts in " + narrow( dir( ) ) );
			const auto autoload = g_autoload;
			for ( const auto& n : autoload )
			{
				if ( GetFileAttributesW( script_path( n ).c_str( ) ) == INVALID_FILE_ATTRIBUTES )
				{
					g_autoload.erase( n );
					continue;
				}
				load_locked( n );
			}
		}

		template<class F>
		void dispatch( const char* name, int budget, F&& push_args )
		{
			for ( std::size_t i = 0; i < g_scripts.size( ); ++i )
			{
				auto& s = *g_scripts[ i ];
				call_named( s, name, budget, push_args );
			}
		}

	} // namespace

	// ======================================================================
	// detail (usado por game_api.cpp)
	// ======================================================================

	namespace detail {

		void push_handle( lua_State* L, void* ptr, int kind, const char* mt )
		{
			auto* h = static_cast< handle* >( lua_newuserdatauv( L, sizeof( handle ), 0 ) );
			h->ptr = ptr;
			h->kind = kind;
			luaL_setmetatable( L, mt );
		}

		void expire_handle( lua_State* L, int idx )
		{
			if ( auto* h = static_cast< handle* >( lua_touserdata( L, idx ) ) ) h->ptr = nullptr;
		}

		void* check_handle( lua_State* L, int idx, const char* mt )
		{
			auto* h = static_cast< handle* >( luaL_checkudata( L, idx, mt ) );
			if ( !h->ptr ) luaL_error( L, "this object is only valid inside its callback" );
			return h->ptr;
		}

		void push_vector( lua_State* L, float x, float y, float z )
		{
			lua_createtable( L, 0, 3 );
			lua_pushnumber( L, x ); lua_setfield( L, -2, "x" );
			lua_pushnumber( L, y ); lua_setfield( L, -2, "y" );
			lua_pushnumber( L, z ); lua_setfield( L, -2, "z" );
			if ( lua_getfield( L, LUA_REGISTRYINDEX, "amphs.vector_mt" ) == LUA_TTABLE )
				lua_setmetatable( L, -2 );
			else
				lua_pop( L, 1 );
		}

		bool read_vector( lua_State* L, int idx, float out[ 3 ] )
		{
			if ( !lua_istable( L, idx ) ) return false;
			idx = lua_absindex( L, idx );
			const char* keys[ 3 ]{ "x", "y", "z" };
			for ( int i = 0; i < 3; ++i )
			{
				lua_getfield( L, idx, keys[ i ] );
				if ( !lua_isnumber( L, -1 ) )
				{
					lua_pop( L, 1 );
					lua_rawgeti( L, idx, i + 1 );
					if ( !lua_isnumber( L, -1 ) ) { lua_pop( L, 1 ); return false; }
				}
				out[ i ] = static_cast< float >( lua_tonumber( L, -1 ) );
				lua_pop( L, 1 );
			}
			return true;
		}

		const char* script_name( lua_State* L )
		{
			auto* s = owner( L );
			return s ? s->name.c_str( ) : "?";
		}

		void log_script( lua_State* L, const std::string& text )
		{
			push_console( log_level::script, std::string{ "[" } + script_name( L ) + "] " + text );
		}

		bool paint_active( )
		{
			return g_in_paint;
		}

		bool paint_on_top( )
		{
			return g_in_paint && g_paint_top;
		}

		bool script_loading( lua_State* L )
		{
			const auto* s = owner( L );
			return s && s->loading;
		}

		xdraw::color check_color( lua_State* L, int idx )
		{
			return ::lua::check_color( L, idx );
		}

		void push_color( lua_State* L, const xdraw::color& c )
		{
			::lua::push_color( L, c );
		}

		void set_funcs( lua_State* L, const char* table, const luaL_Reg* funcs )
		{
			::lua::set_funcs( L, table, funcs );
		}

		const std::wstring& lua_dir( )
		{
			return ::lua::dir( );
		}

		bool read_binary( const std::wstring& path, std::string& out, std::size_t max_bytes )
		{
			return ::lua::read_file( path, out, max_bytes );
		}

		bool write_binary( const std::wstring& path, std::string_view data )
		{
			return ::lua::write_file( path, data );
		}

	} // namespace detail

	// ======================================================================
	// API publica
	// ======================================================================

	void initialize( )
	{
		std::scoped_lock lock{ g_mtx };
		ensure_initialized( );
	}

	void shutdown( )
	{
		std::scoped_lock lock{ g_mtx };
		for ( auto& s : g_scripts ) destroy( *s );
		g_scripts.clear( );
		g_loaded_count = 0;
	}

	std::wstring directory( )
	{
		return dir( );
	}

	void open_directory( )
	{
		ShellExecuteW( nullptr, L"open", dir( ).c_str( ), nullptr, nullptr, SW_SHOWNORMAL );
	}

	std::vector<script_info> list( bool force_rescan )
	{
		std::scoped_lock lock{ g_mtx };
		ensure_initialized( );
		const auto now = std::chrono::steady_clock::now( );
		if ( force_rescan || g_list_cache.empty( ) || now - g_list_at > std::chrono::seconds{ 1 } )
		{
			g_list_at = now;
			std::vector<script_info> out{};
			WIN32_FIND_DATAW fd{};
			const auto h = FindFirstFileW( ( dir( ) + L"\\*.lua" ).c_str( ), &fd );
			if ( h != INVALID_HANDLE_VALUE )
			{
				do
				{
					if ( fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ) continue;
					std::wstring w = fd.cFileName;
					if ( w.size( ) < 5 ) continue;
					w.resize( w.size( ) - 4 );
					script_info info{};
					info.name = narrow( w );
					ULARGE_INTEGER t{};
					t.LowPart = fd.ftLastWriteTime.dwLowDateTime;
					t.HighPart = fd.ftLastWriteTime.dwHighDateTime;
					info.modified = static_cast< std::int64_t >( t.QuadPart / 10000000ull ) - 11644473600ll;
					out.push_back( std::move( info ) );
				} while ( FindNextFileW( h, &fd ) && out.size( ) < 500 );
				FindClose( h );
			}
			std::sort( out.begin( ), out.end( ), [ ]( const script_info& a, const script_info& b ) { return a.modified > b.modified; } );
			g_list_cache = std::move( out );
		}

		auto result = g_list_cache;
		for ( auto& info : result )
		{
			const auto* s = find( info.name );
			info.loaded = s && !s->dead;
			info.autoload = g_autoload.contains( info.name );
			if ( const auto e = g_errors.find( info.name ); e != g_errors.end( ) ) info.error = e->second;
		}
		return result;
	}

	bool load( const std::string& name )
	{
		std::scoped_lock lock{ g_mtx };
		ensure_initialized( );
		return load_locked( name );
	}

	void unload( const std::string& name )
	{
		std::scoped_lock lock{ g_mtx };
		if ( auto* s = find( name ) )
		{
			s->dead = true;
			s->call_unload = true;
			reap( );
		}
		g_errors.erase( name );
	}

	bool reload( const std::string& name )
	{
		std::scoped_lock lock{ g_mtx };
		if ( auto* s = find( name ) )
		{
			s->dead = true;
			s->call_unload = true;
			reap( );
		}
		return load_locked( name );
	}

	bool is_loaded( const std::string& name )
	{
		std::scoped_lock lock{ g_mtx };
		const auto* s = find( name );
		return s && !s->dead;
	}

	void set_autoload( const std::string& name, bool on )
	{
		std::scoped_lock lock{ g_mtx };
		if ( on ) g_autoload.insert( name );
		else g_autoload.erase( name );
		save_state( );
	}

	bool exists( const std::string& name )
	{
		return !name.empty( ) && GetFileAttributesW( script_path( name ).c_str( ) ) != INVALID_FILE_ATTRIBUTES;
	}

	std::string read_source( const std::string& name )
	{
		std::string out{};
		read_file( script_path( name ), out );
		return out;
	}

	bool write_source( const std::string& name, std::string_view code )
	{
		if ( name.empty( ) ) return false;
		const auto ok = write_file( script_path( name ), code );
		std::scoped_lock lock{ g_mtx };
		g_list_at = {};
		// quem salvou pelo editor recarrega explicitamente: nao deixa o
		// poll de arquivo recarregar de novo por causa do mtime novo
		if ( auto* s = find( name ) ) s->file_mtime = file_mtime( script_path( name ) );
		return ok;
	}

	bool remove( const std::string& name )
	{
		unload( name );
		std::scoped_lock lock{ g_mtx };
		g_autoload.erase( name );
		save_state( );
		g_errors.erase( name );
		DeleteFileW( data_path( name + ".json" ).c_str( ) );
		g_list_at = {};
		return DeleteFileW( script_path( name ).c_str( ) ) != FALSE;
	}

	std::string sanitize_name( std::string_view name )
	{
		std::string out{};
		for ( const auto ch : name )
		{
			const auto c = static_cast< unsigned char >( ch );
			if ( c < 32 || std::strchr( "<>:\"/\\|?*", ch ) ) continue;
			out += ch;
		}
		// sem espacos/pontos nas pontas (Windows nao gosta)
		while ( !out.empty( ) && ( out.back( ) == ' ' || out.back( ) == '.' ) ) out.pop_back( );
		while ( !out.empty( ) && ( out.front( ) == ' ' || out.front( ) == '.' ) ) out.erase( 0, 1 );
		if ( out.size( ) > 48 ) out.resize( 48 );
		// nomes reservados do Windows
		static const char* reserved[]{ "con", "prn", "aux", "nul", "com1", "com2", "com3", "lpt1", "lpt2", "lpt3" };
		std::string lower = out;
		std::ranges::transform( lower, lower.begin( ), [ ]( unsigned char c ) { return static_cast< char >( std::tolower( c ) ); } );
		for ( const auto* r : reserved ) if ( lower == r ) out += "_";
		return out;
	}

	std::string unique_name( const std::string& base_in )
	{
		auto base = sanitize_name( base_in );
		if ( base.empty( ) ) base = "script";
		if ( !exists( base ) ) return base;
		for ( int i = 2; i < 1000; ++i )
		{
			auto n = base + " (" + std::to_string( i ) + ")";
			if ( !exists( n ) ) return n;
		}
		return base + " (new)";
	}

	std::string check_syntax( std::string_view code, const std::string& chunk_name )
	{
		auto* L = luaL_newstate( );
		if ( !L ) return "out of memory";
		const auto chunk = "=" + chunk_name;
		std::string err{};
		if ( luaL_loadbufferx( L, code.data( ), code.size( ), chunk.c_str( ), "t" ) != LUA_OK )
			err = lua_tostring( L, -1 ) ? lua_tostring( L, -1 ) : "syntax error";
		lua_close( L );
		return err;
	}

	void log( log_level level, std::string text )
	{
		push_console( level, std::move( text ) );
	}

	std::vector<console_line> console( std::size_t max_lines )
	{
		std::scoped_lock lock{ g_console_mtx };
		const auto n = std::min( max_lines, g_console.size( ) );
		return { g_console.end( ) - static_cast< std::ptrdiff_t >( n ), g_console.end( ) };
	}

	void console_clear( )
	{
		std::scoped_lock lock{ g_console_mtx };
		g_console.clear( );
		++g_console_rev;
	}

	std::uint64_t console_revision( )
	{
		return g_console_rev.load( );
	}

	int loaded_count( )
	{
		return g_loaded_count.load( );
	}

	// ----------------------------------------------------------------------
	// hooks
	// ----------------------------------------------------------------------

	void on_paint( )
	{
		std::scoped_lock lock{ g_mtx };
		ensure_initialized( );

		detail::render_begin_frame( );
		reap( );
		poll_files( );
		if ( g_scripts.empty( ) )
		{
			detail::render_draw_overlay( );
			return;
		}

		g_keys_prev = g_keys_now;
		for ( int vk = 1; vk < 256; ++vk )
			g_keys_now[ static_cast< std::size_t >( vk ) ] = ( GetAsyncKeyState( vk ) & 0x8000 ) != 0;

		g_in_paint = true;
		for ( std::size_t i = 0; i < g_scripts.size( ); ++i )
		{
			auto& s = *g_scripts[ i ];
			detail::render_begin_script( s.L );
			call_named( s, "paint", k_budget_paint_ms, nullptr );
			// script esqueceu pop_clip (ou deu erro no meio): fecha aqui
			detail::render_end_script( );
		}
		g_in_paint = false;
		detail::render_draw_overlay( );
	}

	void on_create_move( void* usercmd )
	{
		if ( g_loaded_count.load( std::memory_order_relaxed ) == 0 || !usercmd ) return;
		std::scoped_lock lock{ g_mtx };
		for ( std::size_t i = 0; i < g_scripts.size( ); ++i )
		{
			auto& s = *g_scripts[ i ];
			int handle_idx = 0;
			call_named( s, "create_move", k_budget_other_ms, [ & ]( lua_State* L )
			{
				// um handle so por script (varios callbacks recebem o mesmo);
				// a copia no registry serve pra expirar depois da chamada
				if ( handle_idx ) { lua_rawgeti( L, LUA_REGISTRYINDEX, handle_idx ); return 1; }
				detail::push_handle( L, usercmd, detail::k_cmd, detail::k_cmd_mt );
				lua_pushvalue( L, -1 );
				handle_idx = luaL_ref( L, LUA_REGISTRYINDEX );
				return 1;
			} );
			if ( handle_idx && s.L && !s.corrupt )
			{
				lua_rawgeti( s.L, LUA_REGISTRYINDEX, handle_idx );
				detail::expire_handle( s.L, -1 );
				lua_pop( s.L, 1 );
				luaL_unref( s.L, LUA_REGISTRYINDEX, handle_idx );
			}
		}
	}

	void on_frame_stage( int stage )
	{
		if ( g_loaded_count.load( std::memory_order_relaxed ) == 0 ) return;
		std::scoped_lock lock{ g_mtx };
		dispatch( "frame_stage", k_budget_other_ms, [ stage ]( lua_State* L ) { lua_pushinteger( L, stage ); return 1; } );
	}

	void on_game_event( const char* name, std::uintptr_t event )
	{
		if ( g_loaded_count.load( std::memory_order_relaxed ) == 0 || !name || !event ) return;
		std::scoped_lock lock{ g_mtx };
		for ( std::size_t i = 0; i < g_scripts.size( ); ++i )
		{
			auto& s = *g_scripts[ i ];
			int handle_idx = 0;
			call_named( s, name, k_budget_other_ms, [ & ]( lua_State* L )
			{
				if ( handle_idx ) { lua_rawgeti( L, LUA_REGISTRYINDEX, handle_idx ); return 1; }
				detail::push_handle( L, reinterpret_cast< void* >( event ), detail::k_event, detail::k_event_mt );
				lua_pushvalue( L, -1 );
				handle_idx = luaL_ref( L, LUA_REGISTRYINDEX );
				return 1;
			} );
			if ( handle_idx && s.L && !s.corrupt )
			{
				lua_rawgeti( s.L, LUA_REGISTRYINDEX, handle_idx );
				detail::expire_handle( s.L, -1 );
				lua_pop( s.L, 1 );
				luaL_unref( s.L, LUA_REGISTRYINDEX, handle_idx );
			}
		}
	}

	void on_level_init( const char* map )
	{
		if ( g_loaded_count.load( std::memory_order_relaxed ) == 0 ) return;
		std::scoped_lock lock{ g_mtx };
		const std::string m = map ? map : "";
		dispatch( "level_init", k_budget_other_ms, [ & ]( lua_State* L ) { lua_pushstring( L, m.c_str( ) ); return 1; } );
	}

	void on_level_shutdown( )
	{
		if ( g_loaded_count.load( std::memory_order_relaxed ) == 0 ) return;
		std::scoped_lock lock{ g_mtx };
		dispatch( "level_shutdown", k_budget_other_ms, nullptr );
	}

	void on_override_view( view_override& )
	{
		// TODO(api): dispatch "override_view"
	}

	void on_menu_paint( )
	{
		// TODO(api): dispatch "menu_paint"
	}

	// ----------------------------------------------------------------------
	// UI dos scripts
	// ----------------------------------------------------------------------

	bool has_script_ui( )
	{
		std::scoped_lock lock{ g_mtx };
		for ( const auto& s : g_scripts )
			if ( !s->dead && !s->ui.empty( ) ) return true;
		return false;
	}

	void draw_script_ui( float width )
	{
		std::scoped_lock lock{ g_mtx };
		std::vector<std::pair<script*, int>> pressed{};

		for ( auto& sp : g_scripts )
		{
			auto& s = *sp;
			if ( s.dead || s.ui.empty( ) ) continue;

			xui::text( s.name, tokens::col_accent );

			auto draw_item = [ & ]( std::size_t i, float w )
			{
				auto& it = *s.ui[ i ];
				bool changed = false;
				switch ( it.type )
				{
				case ui_item::kind::checkbox: changed = it.toggle && xui::checkbox( it.id, *it.toggle ); break;
				case ui_item::kind::slider_f: changed = xui::slider_float( it.id, it.f, it.f_min, it.f_max, it.fmt ); break;
				case ui_item::kind::slider_i: changed = xui::slider_int( it.id, it.i, it.i_min, it.i_max, it.fmt ); break;
				case ui_item::kind::combo:
					changed = xui::combo( it.id, it.i, it.items_c.data( ), static_cast< int >( it.items_c.size( ) ) );
					break;
				case ui_item::kind::color: changed = xui::color_picker( it.id, it.col ); break;
				case ui_item::kind::input: changed = xui::text_input( it.id, it.text, 256 ); break;
				case ui_item::kind::button:
					if ( xui::button( it.id, w, 24.0f ) ) pressed.emplace_back( &s, static_cast< int >( i ) );
					break;
				case ui_item::kind::label:
					xui::text( it.label, it.col.a ? it.col : tokens::col_text_dim );
					break;
				}
				if ( changed ) s.ui_dirty = true;
			};

			for ( std::size_t i = 0; i < s.ui.size( ); ++i )
			{
				auto& it = *s.ui[ i ];
				if ( !it.visible || it.parent >= 0 ) continue;
				draw_item( i, width );

				// capsula na mesma linha (begin_popup logo depois do widget dono)
				if ( it.has_children )
				{
					const auto popup_id = "##luapop." + s.name + "." + std::to_string( i );
					if ( xui::begin_popup( popup_id, 220.0f ) )
					{
						for ( std::size_t c = i + 1; c < s.ui.size( ); ++c )
						{
							const auto& child = *s.ui[ c ];
							if ( child.parent == static_cast< int >( i ) && child.visible )
								draw_item( c, 196.0f );
						}
						xui::end_popup( );
					}
				}
			}
		}

		// botoes rodam depois do desenho (o callback pode mexer na propria UI)
		for ( const auto& [ s, idx ] : pressed )
		{
			if ( s->dead || !s->L || s->corrupt ) continue;
			const auto ref = s->ui[ static_cast< std::size_t >( idx ) ]->fn_ref;
			lua_rawgeti( s->L, LUA_REGISTRYINDEX, ref );
			protected_call( *s, 0, 0, k_budget_other_ms, "ui button" );
		}
	}

	// ----------------------------------------------------------------------

	const char* api_reference( )
	{
		return
			detail::k_api_reference;
	}

} // namespace lua
