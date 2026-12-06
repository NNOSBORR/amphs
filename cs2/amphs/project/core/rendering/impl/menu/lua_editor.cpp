#include <pch/pch.hpp>

#include "../../rendering.hpp"
#include "lua_editor.hpp"

#include <algorithm>
#include <cstring>

namespace rendering::lua_editor {

	namespace {

		// paleta estilo VS Code dark+ (bate com o print de referencia)
		constexpr xdraw::color k_col_text{ 212, 212, 212, 255 };
		constexpr xdraw::color k_col_keyword{ 197, 134, 192, 255 };
		constexpr xdraw::color k_col_constant{ 86, 156, 214, 255 };
		constexpr xdraw::color k_col_string{ 206, 145, 120, 255 };
		constexpr xdraw::color k_col_comment{ 106, 153, 85, 255 };
		constexpr xdraw::color k_col_number{ 181, 206, 168, 255 };
		constexpr xdraw::color k_col_function{ 220, 220, 170, 255 };
		constexpr xdraw::color k_col_builtin{ 78, 201, 176, 255 };
		constexpr xdraw::color k_col_op{ 180, 180, 190, 255 };

		constexpr const char* k_keywords[]{
			"and", "break", "do", "else", "elseif", "end", "for", "function", "goto", "if", "in",
			"local", "not", "or", "repeat", "return", "then", "until", "while" };
		constexpr const char* k_constants[]{ "true", "false", "nil" };
		constexpr const char* k_builtins[]{
			"render", "ui", "entity", "callbacks", "engine", "globals", "input", "client", "json", "script",
			"vector", "color", "math", "string", "table", "utf8", "coroutine", "os", "print", "print_error",
			"pairs", "ipairs", "type", "tostring", "tonumber", "select", "error", "assert", "pcall", "xpcall",
			"setmetatable", "getmetatable", "rawget", "rawset", "rawequal", "rawlen", "next", "load", "self",
			"IN_ATTACK", "IN_JUMP", "IN_DUCK", "IN_FORWARD", "IN_BACK", "IN_USE", "IN_MOVELEFT", "IN_MOVERIGHT",
			"IN_ATTACK2", "IN_RELOAD", "IN_SPEED" };

		struct lib_members
		{
			const char* lib;
			std::vector<const char*> members;
		};

		const std::vector<lib_members>& completion_table( )
		{
			static const std::vector<lib_members> t{
				{ "render", { "line", "rect", "rect_filled", "gradient", "circle", "circle_filled", "triangle", "polyline", "text", "measure_text", "blur", "push_clip", "pop_clip", "screen_size", "world_to_screen" } },
				{ "ui", { "checkbox", "slider", "combo", "color", "button", "input", "label", "popup" } },
				{ "entity", { "get_local", "get_players" } },
				{ "callbacks", { "add", "remove" } },
				{ "engine", { "exec", "is_in_game", "get_map_name" } },
				{ "globals", { "curtime", "tickcount", "realtime", "frametime" } },
				{ "input", { "is_key_down", "is_key_pressed", "mouse_pos", "is_menu_open" } },
				{ "client", { "username", "time", "frametime", "fps" } },
				{ "json", { "encode", "decode" } },
				{ "script", { "name", "unload" } },
				{ "color", { "hsv" } },
				{ "math", { "abs", "ceil", "floor", "max", "min", "sqrt", "sin", "cos", "tan", "atan", "exp", "log", "fmod", "modf", "random", "randomseed", "pi", "huge", "clamp", "lerp", "round", "tointeger", "type" } },
				{ "string", { "format", "sub", "gsub", "find", "match", "gmatch", "len", "lower", "upper", "rep", "reverse", "byte", "char" } },
				{ "table", { "insert", "remove", "concat", "sort", "unpack", "pack", "move" } },
				{ "os", { "time", "clock", "date", "difftime" } },
			};
			return t;
		}

		const std::vector<const char*>& method_names( )
		{
			static const std::vector<const char*> m{
				"get", "set", "set_visible", "popup",
				"get_name", "get_health", "get_armor", "get_team", "get_money", "get_ping", "is_alive", "is_local",
				"is_enemy", "is_scoped", "get_weapon", "get_origin", "get_eye_pos", "get_velocity", "get_bbox",
				"get_index", "get_steamid",
				"get_buttons", "has_button", "get_move", "set_move", "get_viewangles",
				"get_int", "get_float", "get_bool", "get_player",
				"length", "length2d", "dist", "dist2d", "dot", "cross", "normalized", "lerp", "clone", "unpack", "to_screen",
				"alpha", "alpha_mul", "to_hex",
				"format", "sub", "gsub", "find", "match", "len", "lower", "upper", "rep" };
			return m;
		}

		bool is_ident_start( unsigned char c ) { return std::isalpha( c ) || c == '_'; }
		bool is_ident( unsigned char c ) { return std::isalnum( c ) || c == '_'; }

		template<std::size_t N>
		bool in_list( std::string_view w, const char* const ( &list )[ N ] )
		{
			for ( const auto* k : list ) if ( w == k ) return true;
			return false;
		}

		enum class tk : std::uint8_t { text, keyword, constant, string, comment, number, function, builtin, op };

		xdraw::color tok_color( tk t )
		{
			switch ( t )
			{
			case tk::keyword: return k_col_keyword;
			case tk::constant: return k_col_constant;
			case tk::string: return k_col_string;
			case tk::comment: return k_col_comment;
			case tk::number: return k_col_number;
			case tk::function: return k_col_function;
			case tk::builtin: return k_col_builtin;
			case tk::op: return k_col_op;
			default: return k_col_text;
			}
		}

		// nivel de colchete longo "[==[" em s[i]; -1 se nao for
		int long_bracket_level( std::string_view s, std::size_t i )
		{
			if ( i >= s.size( ) || s[ i ] != '[' ) return -1;
			std::size_t j = i + 1;
			int lvl = 0;
			while ( j < s.size( ) && s[ j ] == '=' ) { ++lvl; ++j; }
			return ( j < s.size( ) && s[ j ] == '[' ) ? lvl : -1;
		}

		// procura "]==]" de nivel `lvl` a partir de i; devolve indice apos o fecho ou npos
		std::size_t find_long_close( std::string_view s, std::size_t i, int lvl )
		{
			while ( i < s.size( ) )
			{
				const auto p = s.find( ']', i );
				if ( p == std::string_view::npos ) return std::string_view::npos;
				std::size_t j = p + 1;
				int n = 0;
				while ( j < s.size( ) && s[ j ] == '=' ) { ++n; ++j; }
				if ( n == lvl && j < s.size( ) && s[ j ] == ']' ) return j + 1;
				i = p + 1;
			}
			return std::string_view::npos;
		}

		// lexer de uma linha. state: 0 normal, >0 string longa nivel state-1,
		// <0 comentario longo nivel -state-1. Devolve o estado no fim da linha.
		int lex_line( std::string_view s, int state, std::vector<std::pair<int, tk>>* out )
		{
			auto emit = [ & ]( std::size_t pos, tk t ) { if ( out ) out->emplace_back( static_cast< int >( pos ), t ); };
			std::size_t i = 0;

			if ( state != 0 )
			{
				const auto lvl = state > 0 ? state - 1 : -state - 1;
				emit( 0, state > 0 ? tk::string : tk::comment );
				const auto close = find_long_close( s, 0, lvl );
				if ( close == std::string_view::npos ) return state;
				i = close;
				state = 0;
			}

			while ( i < s.size( ) )
			{
				const auto c = static_cast< unsigned char >( s[ i ] );
				if ( c == '-' && i + 1 < s.size( ) && s[ i + 1 ] == '-' )
				{
					emit( i, tk::comment );
					const auto lvl = long_bracket_level( s, i + 2 );
					if ( lvl >= 0 )
					{
						const auto close = find_long_close( s, i + 2 + static_cast< std::size_t >( lvl ) + 2, lvl );
						if ( close == std::string_view::npos ) return -( lvl + 1 );
						i = close;
						continue;
					}
					return 0;   // comentario de linha vai ate o fim
				}
				if ( c == '[' )
				{
					const auto lvl = long_bracket_level( s, i );
					if ( lvl >= 0 )
					{
						emit( i, tk::string );
						const auto close = find_long_close( s, i + static_cast< std::size_t >( lvl ) + 2, lvl );
						if ( close == std::string_view::npos ) return lvl + 1;
						i = close;
						continue;
					}
				}
				if ( c == '"' || c == '\'' )
				{
					emit( i, tk::string );
					std::size_t j = i + 1;
					while ( j < s.size( ) && s[ j ] != static_cast< char >( c ) )
					{
						if ( s[ j ] == '\\' ) ++j;
						++j;
					}
					i = std::min( j + 1, s.size( ) );
					continue;
				}
				if ( std::isdigit( c ) || ( c == '.' && i + 1 < s.size( ) && std::isdigit( static_cast< unsigned char >( s[ i + 1 ] ) ) ) )
				{
					emit( i, tk::number );
					std::size_t j = i;
					if ( c == '0' && j + 1 < s.size( ) && ( s[ j + 1 ] == 'x' || s[ j + 1 ] == 'X' ) )
					{
						j += 2;
						while ( j < s.size( ) && ( std::isxdigit( static_cast< unsigned char >( s[ j ] ) ) || s[ j ] == '.' ) ) ++j;
					}
					else
					{
						while ( j < s.size( ) && ( std::isdigit( static_cast< unsigned char >( s[ j ] ) ) || s[ j ] == '.' ) ) ++j;
						if ( j < s.size( ) && ( s[ j ] == 'e' || s[ j ] == 'E' ) )
						{
							++j;
							if ( j < s.size( ) && ( s[ j ] == '+' || s[ j ] == '-' ) ) ++j;
							while ( j < s.size( ) && std::isdigit( static_cast< unsigned char >( s[ j ] ) ) ) ++j;
						}
					}
					i = j;
					continue;
				}
				if ( is_ident_start( c ) )
				{
					std::size_t j = i;
					while ( j < s.size( ) && is_ident( static_cast< unsigned char >( s[ j ] ) ) ) ++j;
					const auto w = s.substr( i, j - i );
					auto t = tk::text;
					if ( in_list( w, k_keywords ) ) t = tk::keyword;
					else if ( in_list( w, k_constants ) ) t = tk::constant;
					else
					{
						std::size_t k = j;
						while ( k < s.size( ) && s[ k ] == ' ' ) ++k;
						const auto after_dot = i > 0 && ( s[ i - 1 ] == '.' || s[ i - 1 ] == ':' );
						if ( k < s.size( ) && ( s[ k ] == '(' || ( s[ k ] == '"' && after_dot ) || ( s[ k ] == '{' && after_dot ) ) ) t = tk::function;
						else if ( !after_dot && in_list( w, k_builtins ) ) t = tk::builtin;
					}
					emit( i, t );
					i = j;
					continue;
				}
				if ( c == ' ' )
				{
					++i;
					continue;
				}
				emit( i, c >= 0x80 ? tk::text : tk::op );
				++i;
				// continuacao UTF-8 fica no mesmo span
				while ( i < s.size( ) && ( static_cast< unsigned char >( s[ i ] ) & 0xC0 ) == 0x80 ) ++i;
			}
			return 0;
		}

		std::string utf16_to_utf8( std::wstring_view w )
		{
			if ( w.empty( ) ) return {};
			const auto n = WideCharToMultiByte( CP_UTF8, 0, w.data( ), static_cast< int >( w.size( ) ), nullptr, 0, nullptr, nullptr );
			std::string s( static_cast< std::size_t >( std::max( n, 0 ) ), '\0' );
			if ( n > 0 ) WideCharToMultiByte( CP_UTF8, 0, w.data( ), static_cast< int >( w.size( ) ), s.data( ), n, nullptr, nullptr );
			return s;
		}

		std::wstring utf8_to_utf16( std::string_view s )
		{
			if ( s.empty( ) ) return {};
			const auto n = MultiByteToWideChar( CP_UTF8, 0, s.data( ), static_cast< int >( s.size( ) ), nullptr, 0 );
			std::wstring w( static_cast< std::size_t >( std::max( n, 0 ) ), L'\0' );
			if ( n > 0 ) MultiByteToWideChar( CP_UTF8, 0, s.data( ), static_cast< int >( s.size( ) ), w.data( ), n );
			return w;
		}

		std::string clipboard_get( )
		{
			std::string out{};
			if ( !OpenClipboard( nullptr ) ) return out;
			if ( const auto h = GetClipboardData( CF_UNICODETEXT ) )
			{
				if ( const auto* p = static_cast< const wchar_t* >( GlobalLock( h ) ) )
				{
					out = utf16_to_utf8( p );
					GlobalUnlock( h );
				}
			}
			CloseClipboard( );
			return out;
		}

		void clipboard_set( std::string_view s )
		{
			// \n -> \r\n pro Notepad/Discord
			std::string crlf{};
			for ( const auto ch : s ) { if ( ch == '\n' ) crlf += '\r'; crlf += ch; }
			const auto w = utf8_to_utf16( crlf );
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
				else
				{
					GlobalFree( h );
				}
			}
			CloseClipboard( );
		}

		double now_s( )
		{
			return std::chrono::duration<double>( std::chrono::steady_clock::now( ).time_since_epoch( ) ).count( );
		}

		std::uintptr_t editor_id( const void* self )
		{
			return reinterpret_cast< std::uintptr_t >( self ) ^ 0x6c75615fu;
		}

		std::string normalize_newlines( std::string_view s )
		{
			std::string out{};
			out.reserve( s.size( ) );
			for ( std::size_t i = 0; i < s.size( ); ++i )
			{
				if ( s[ i ] == '\r' ) { if ( i + 1 < s.size( ) && s[ i + 1 ] == '\n' ) continue; out += '\n'; continue; }
				if ( s[ i ] == '\t' ) { out += "    "; continue; }
				out += s[ i ];
			}
			return out;
		}

	} // namespace

	// ======================================================================
	// fonte
	// ======================================================================

	xdraw::font* code_font( )
	{
		static bool tried{};
		static xdraw::font* font{};
		static std::vector<std::byte> bytes{};   // FreeType le direto desse buffer pra sempre
		if ( !tried )
		{
			tried = true;
			wchar_t windir[ MAX_PATH ]{};
			GetWindowsDirectoryW( windir, MAX_PATH );
			const std::wstring path = std::wstring{ windir } + L"\\Fonts\\consola.ttf";
			const auto h = CreateFileW( path.c_str( ), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr );
			if ( h != INVALID_HANDLE_VALUE )
			{
				LARGE_INTEGER size{};
				if ( GetFileSizeEx( h, &size ) && size.QuadPart > 0 && size.QuadPart < 8 * 1024 * 1024 )
				{
					bytes.resize( static_cast< std::size_t >( size.QuadPart ) );
					DWORD read{};
					if ( !ReadFile( h, bytes.data( ), static_cast< DWORD >( bytes.size( ) ), &read, nullptr ) || read != bytes.size( ) )
						bytes.clear( );
				}
				CloseHandle( h );
			}
			if ( !bytes.empty( ) )
			{
				font = xdraw::load_font( { bytes.data( ), bytes.size( ) }, 14.0f );
				// glifo que a Consolas nao tem (emoji/CJK) cai na fonte do menu
				if ( font && g_fonts.inter_medium[ fonts::size::normal ] )
					font->fallback = g_fonts.inter_medium[ fonts::size::normal ];
			}
		}
		return font ? font : g_fonts.inter_medium[ fonts::size::normal ];
	}

	void draw_highlighted_line( xdraw::draw_list& dl, float x, float y, std::string_view line, std::uint8_t alpha )
	{
		auto* f = code_font( );
		std::vector<std::pair<int, tk>> spans{};
		lex_line( line, 0, &spans );
		for ( std::size_t i = 0; i < spans.size( ); ++i )
		{
			const auto start = static_cast< std::size_t >( spans[ i ].first );
			const auto end = i + 1 < spans.size( ) ? static_cast< std::size_t >( spans[ i + 1 ].first ) : line.size( );
			const auto piece = line.substr( start, end - start );
			const auto [ pw, ph ] = xdraw::measure_text( line.substr( 0, start ), f );
			( void ) ph;
			dl.text( std::floor( x + pw ), y, piece, tok_color( spans[ i ].second ).alpha( alpha ), f );
		}
	}

	// ======================================================================
	// texto
	// ======================================================================

	void code_editor::set_text( std::string_view text )
	{
		const auto norm = normalize_newlines( text );
		this->m_lines.clear( );
		std::size_t start = 0;
		while ( true )
		{
			const auto p = norm.find( '\n', start );
			if ( p == std::string::npos ) { this->m_lines.emplace_back( norm.substr( start ) ); break; }
			this->m_lines.emplace_back( norm.substr( start, p - start ) );
			start = p + 1;
		}
		if ( this->m_lines.empty( ) ) this->m_lines.emplace_back( );
		this->m_caret = this->m_anchor = {};
		this->m_scroll_x = this->m_scroll_y = 0.0f;
		this->m_undo.clear( );
		this->m_redo.clear( );
		this->m_states_dirty = true;
		this->m_completion_open = false;
		this->clear_error( );
	}

	std::string code_editor::text( ) const
	{
		std::string out{};
		std::size_t total = 0;
		for ( const auto& l : this->m_lines ) total += l.size( ) + 1;
		out.reserve( total );
		for ( std::size_t i = 0; i < this->m_lines.size( ); ++i )
		{
			if ( i ) out += '\n';
			out += this->m_lines[ i ];
		}
		return out;
	}

	void code_editor::set_error( int line, std::string message )
	{
		this->m_error_line = line;
		this->m_error_msg = std::move( message );
	}

	void code_editor::goto_line( int line )
	{
		line = std::clamp( line - 1, 0, static_cast< int >( this->m_lines.size( ) ) - 1 );
		this->m_caret = this->m_anchor = { line, 0 };
		this->m_scroll_x = 0.0f;
		// centraliza na proxima vez que desenhar
		this->m_scroll_y = std::max( 0.0f, static_cast< float >( line ) * this->m_line_h - this->m_last_area.h * 0.4f );
	}

	void code_editor::push_undo( bool coalesce )
	{
		const auto t = now_s( );
		if ( coalesce && !this->m_undo.empty( ) && t - this->m_last_edit_time < 0.8 )
		{
			this->m_last_edit_time = t;
			this->m_redo.clear( );
			return;
		}
		this->m_last_edit_time = coalesce ? t : 0.0;
		this->m_undo.push_back( { this->m_lines, this->m_caret, this->m_anchor } );
		if ( this->m_undo.size( ) > 200 ) this->m_undo.erase( this->m_undo.begin( ) );
		this->m_redo.clear( );
	}

	void code_editor::undo( )
	{
		if ( this->m_undo.empty( ) ) return;
		this->m_redo.push_back( { this->m_lines, this->m_caret, this->m_anchor } );
		auto s = std::move( this->m_undo.back( ) );
		this->m_undo.pop_back( );
		this->m_lines = std::move( s.lines );
		this->m_caret = s.caret;
		this->m_anchor = s.anchor;
		this->m_states_dirty = true;
		this->m_last_edit_time = 0.0;
	}

	void code_editor::redo( )
	{
		if ( this->m_redo.empty( ) ) return;
		this->m_undo.push_back( { this->m_lines, this->m_caret, this->m_anchor } );
		auto s = std::move( this->m_redo.back( ) );
		this->m_redo.pop_back( );
		this->m_lines = std::move( s.lines );
		this->m_caret = s.caret;
		this->m_anchor = s.anchor;
		this->m_states_dirty = true;
		this->m_last_edit_time = 0.0;
	}

	std::pair<text_pos, text_pos> code_editor::selection( ) const
	{
		return this->m_caret < this->m_anchor ? std::pair{ this->m_caret, this->m_anchor } : std::pair{ this->m_anchor, this->m_caret };
	}

	std::string code_editor::selected_text( ) const
	{
		const auto [ a, b ] = this->selection( );
		if ( a.line == b.line ) return this->m_lines[ a.line ].substr( a.col, b.col - a.col );
		std::string out = this->m_lines[ a.line ].substr( a.col );
		for ( int l = a.line + 1; l < b.line; ++l ) { out += '\n'; out += this->m_lines[ l ]; }
		out += '\n';
		out += this->m_lines[ b.line ].substr( 0, b.col );
		return out;
	}

	void code_editor::delete_selection( )
	{
		if ( !this->has_selection( ) ) return;
		const auto [ a, b ] = this->selection( );
		auto& first = this->m_lines[ a.line ];
		const auto tail = this->m_lines[ b.line ].substr( b.col );
		first.erase( a.col );
		first += tail;
		if ( b.line > a.line )
			this->m_lines.erase( this->m_lines.begin( ) + a.line + 1, this->m_lines.begin( ) + b.line + 1 );
		this->m_caret = this->m_anchor = a;
		this->m_states_dirty = true;
	}

	void code_editor::insert_raw( std::string_view text )
	{
		this->delete_selection( );
		const auto norm = normalize_newlines( text );
		auto& line = this->m_lines[ this->m_caret.line ];
		const auto tail = line.substr( this->m_caret.col );
		line.erase( this->m_caret.col );

		std::size_t start = 0;
		auto cur_line = this->m_caret.line;
		while ( true )
		{
			const auto p = norm.find( '\n', start );
			const auto piece = norm.substr( start, p == std::string::npos ? std::string::npos : p - start );
			this->m_lines[ cur_line ] += piece;
			if ( p == std::string::npos ) break;
			this->m_lines.insert( this->m_lines.begin( ) + cur_line + 1, std::string{} );
			++cur_line;
			start = p + 1;
		}
		this->m_caret = { cur_line, static_cast< int >( this->m_lines[ cur_line ].size( ) ) };
		this->m_lines[ cur_line ] += tail;
		this->m_anchor = this->m_caret;
		this->m_states_dirty = true;
	}

	void code_editor::insert_at_caret( std::string_view text )
	{
		this->push_undo( false );
		this->insert_raw( text );
	}

	void code_editor::clamp_pos( text_pos& p ) const
	{
		p.line = std::clamp( p.line, 0, static_cast< int >( this->m_lines.size( ) ) - 1 );
		const auto& l = this->m_lines[ p.line ];
		p.col = std::clamp( p.col, 0, static_cast< int >( l.size( ) ) );
		while ( p.col > 0 && p.col < static_cast< int >( l.size( ) ) && ( static_cast< unsigned char >( l[ p.col ] ) & 0xC0 ) == 0x80 ) --p.col;
	}

	text_pos code_editor::move_left( text_pos p, bool word ) const
	{
		if ( p.col == 0 )
		{
			if ( p.line == 0 ) return p;
			return { p.line - 1, static_cast< int >( this->m_lines[ p.line - 1 ].size( ) ) };
		}
		const auto& l = this->m_lines[ p.line ];
		if ( !word )
		{
			--p.col;
			while ( p.col > 0 && ( static_cast< unsigned char >( l[ p.col ] ) & 0xC0 ) == 0x80 ) --p.col;
			return p;
		}
		while ( p.col > 0 && l[ p.col - 1 ] == ' ' ) --p.col;
		const auto ident = p.col > 0 && is_ident( static_cast< unsigned char >( l[ p.col - 1 ] ) );
		while ( p.col > 0 && l[ p.col - 1 ] != ' ' && is_ident( static_cast< unsigned char >( l[ p.col - 1 ] ) ) == ident ) --p.col;
		return p;
	}

	text_pos code_editor::move_right( text_pos p, bool word ) const
	{
		const auto& l = this->m_lines[ p.line ];
		if ( p.col >= static_cast< int >( l.size( ) ) )
		{
			if ( p.line + 1 >= static_cast< int >( this->m_lines.size( ) ) ) return p;
			return { p.line + 1, 0 };
		}
		const auto n = static_cast< int >( l.size( ) );
		if ( !word )
		{
			++p.col;
			while ( p.col < n && ( static_cast< unsigned char >( l[ p.col ] ) & 0xC0 ) == 0x80 ) ++p.col;
			return p;
		}
		const auto ident = is_ident( static_cast< unsigned char >( l[ p.col ] ) );
		while ( p.col < n && l[ p.col ] != ' ' && is_ident( static_cast< unsigned char >( l[ p.col ] ) ) == ident ) ++p.col;
		while ( p.col < n && l[ p.col ] == ' ' ) ++p.col;
		return p;
	}

	float code_editor::col_to_x( int line, int col ) const
	{
		const auto& l = this->m_lines[ std::clamp( line, 0, static_cast< int >( this->m_lines.size( ) ) - 1 ) ];
		col = std::clamp( col, 0, static_cast< int >( l.size( ) ) );
		if ( this->m_mono )
		{
			// conta codepoints (bytes de continuacao nao andam)
			int cps = 0;
			for ( int i = 0; i < col; ++i ) if ( ( static_cast< unsigned char >( l[ i ] ) & 0xC0 ) != 0x80 ) ++cps;
			return static_cast< float >( cps ) * this->m_char_w;
		}
		return xdraw::measure_text( std::string_view{ l }.substr( 0, static_cast< std::size_t >( col ) ), code_font( ) ).first;
	}

	int code_editor::x_to_col( int line, float x ) const
	{
		const auto& l = this->m_lines[ std::clamp( line, 0, static_cast< int >( this->m_lines.size( ) ) - 1 ) ];
		int best = 0;
		float best_d = std::abs( x );
		int i = 0;
		while ( i < static_cast< int >( l.size( ) ) )
		{
			++i;
			while ( i < static_cast< int >( l.size( ) ) && ( static_cast< unsigned char >( l[ i ] ) & 0xC0 ) == 0x80 ) ++i;
			const auto d = std::abs( x - this->col_to_x( line, i ) );
			if ( d < best_d ) { best_d = d; best = i; }
			else if ( this->m_mono ) break;   // monoespacado: distancia so cresce daqui pra frente
		}
		return best;
	}

	void code_editor::rebuild_states( )
	{
		if ( !this->m_states_dirty ) return;
		this->m_states_dirty = false;
		this->m_line_state.resize( this->m_lines.size( ) );
		int st = 0;
		for ( std::size_t i = 0; i < this->m_lines.size( ); ++i )
		{
			this->m_line_state[ i ] = st;
			st = lex_line( this->m_lines[ i ], st, nullptr );
		}
	}

	void code_editor::tokenize_line( int line, std::vector<std::pair<int, tok>>& out ) const
	{
		std::vector<std::pair<int, tk>> tmp{};
		const auto st = line < static_cast< int >( this->m_line_state.size( ) ) ? this->m_line_state[ line ] : 0;
		lex_line( this->m_lines[ line ], st, &tmp );
		out.clear( );
		for ( const auto& [ p, t ] : tmp ) out.emplace_back( p, static_cast< tok >( t ) );
	}

	void code_editor::ensure_caret_visible( const xui::rect& area )
	{
		const auto cy = static_cast< float >( this->m_caret.line ) * this->m_line_h;
		if ( cy < this->m_scroll_y ) this->m_scroll_y = cy;
		if ( cy + this->m_line_h > this->m_scroll_y + area.h ) this->m_scroll_y = cy + this->m_line_h - area.h;
		const auto cx = this->col_to_x( this->m_caret.line, this->m_caret.col );
		const auto text_w = area.w - 8.0f;
		if ( cx < this->m_scroll_x ) this->m_scroll_x = std::max( 0.0f, cx - 40.0f );
		if ( cx > this->m_scroll_x + text_w - 10.0f ) this->m_scroll_x = cx - text_w + 40.0f;
	}

	void code_editor::indent_selection( bool outdent )
	{
		const auto [ a, b ] = this->selection( );
		const auto last = ( b.col == 0 && b.line > a.line ) ? b.line - 1 : b.line;
		for ( int l = a.line; l <= last; ++l )
		{
			auto& s = this->m_lines[ l ];
			if ( outdent )
			{
				int n = 0;
				while ( n < 4 && n < static_cast< int >( s.size( ) ) && s[ n ] == ' ' ) ++n;
				s.erase( 0, n );
				if ( l == this->m_caret.line ) this->m_caret.col = std::max( 0, this->m_caret.col - n );
				if ( l == this->m_anchor.line ) this->m_anchor.col = std::max( 0, this->m_anchor.col - n );
			}
			else
			{
				s.insert( 0, "    " );
				if ( l == this->m_caret.line && this->m_caret.col > 0 ) this->m_caret.col += 4;
				if ( l == this->m_anchor.line && this->m_anchor.col > 0 ) this->m_anchor.col += 4;
			}
		}
		this->m_states_dirty = true;
	}

	void code_editor::toggle_comment( )
	{
		const auto [ a, b ] = this->selection( );
		const auto last = ( b.col == 0 && b.line > a.line ) ? b.line - 1 : b.line;
		bool all_commented = true;
		for ( int l = a.line; l <= last; ++l )
		{
			const auto& s = this->m_lines[ l ];
			const auto p = s.find_first_not_of( ' ' );
			if ( p != std::string::npos && s.compare( p, 2, "--" ) != 0 ) all_commented = false;
		}
		for ( int l = a.line; l <= last; ++l )
		{
			auto& s = this->m_lines[ l ];
			const auto p = s.find_first_not_of( ' ' );
			if ( p == std::string::npos ) continue;
			if ( all_commented )
			{
				const auto n = ( s.compare( p, 3, "-- " ) == 0 ) ? 3 : 2;
				s.erase( p, n );
			}
			else
			{
				s.insert( p, "-- " );
			}
		}
		clamp_pos( this->m_caret );
		clamp_pos( this->m_anchor );
		this->m_states_dirty = true;
	}

	// ======================================================================
	// autocompletar
	// ======================================================================

	void code_editor::update_completion( )
	{
		this->m_completions.clear( );
		const auto& l = this->m_lines[ this->m_caret.line ];
		int end = this->m_caret.col;
		int start = end;
		while ( start > 0 && is_ident( static_cast< unsigned char >( l[ start - 1 ] ) ) ) --start;
		const auto prefix = std::string_view{ l }.substr( start, end - start );
		this->m_completion_prefix_len = end - start;

		const char sep = start > 0 ? l[ start - 1 ] : '\0';
		auto add = [ & ]( const char* cand )
		{
			const std::string_view c{ cand };
			if ( c.size( ) >= prefix.size( ) && c.substr( 0, prefix.size( ) ) == prefix && c != prefix )
				if ( std::find( this->m_completions.begin( ), this->m_completions.end( ), c ) == this->m_completions.end( ) )
					this->m_completions.emplace_back( c );
		};

		if ( sep == '.' )
		{
			int ls = start - 1;
			int le = ls;
			while ( ls > 0 && is_ident( static_cast< unsigned char >( l[ ls - 1 ] ) ) ) --ls;
			const auto lib = std::string_view{ l }.substr( ls, le - ls );
			for ( const auto& t : completion_table( ) )
				if ( lib == t.lib ) for ( const auto* m : t.members ) add( m );
		}
		else if ( sep == ':' )
		{
			for ( const auto* m : method_names( ) ) add( m );
		}
		else if ( prefix.size( ) >= 2 )
		{
			for ( const auto* k : k_keywords ) add( k );
			for ( const auto* k : k_builtins ) add( k );
			// identificadores ja usados no arquivo
			for ( const auto& line : this->m_lines )
			{
				if ( this->m_completions.size( ) > 40 ) break;
				std::size_t i = 0;
				while ( i < line.size( ) )
				{
					if ( is_ident_start( static_cast< unsigned char >( line[ i ] ) ) )
					{
						auto j = i;
						while ( j < line.size( ) && is_ident( static_cast< unsigned char >( line[ j ] ) ) ) ++j;
						if ( j - i >= 3 )
						{
							const std::string w = line.substr( i, j - i );
							if ( w.size( ) > prefix.size( ) && w.compare( 0, prefix.size( ), prefix ) == 0
								&& std::find( this->m_completions.begin( ), this->m_completions.end( ), w ) == this->m_completions.end( ) )
								this->m_completions.push_back( w );
						}
						i = j;
					}
					else ++i;
				}
			}
		}
		else
		{
			this->m_completion_open = false;
			return;
		}

		if ( this->m_completions.size( ) > 12 ) this->m_completions.resize( 12 );
		this->m_completion_open = !this->m_completions.empty( );
		this->m_completion_sel = std::clamp( this->m_completion_sel, 0, std::max( 0, static_cast< int >( this->m_completions.size( ) ) - 1 ) );
	}

	void code_editor::accept_completion( )
	{
		if ( !this->m_completion_open || this->m_completions.empty( ) ) return;
		const auto& word = this->m_completions[ static_cast< std::size_t >( this->m_completion_sel ) ];
		auto& l = this->m_lines[ this->m_caret.line ];
		const auto start = this->m_caret.col - this->m_completion_prefix_len;
		l.replace( static_cast< std::size_t >( start ), static_cast< std::size_t >( this->m_completion_prefix_len ), word );
		this->m_caret.col = start + static_cast< int >( word.size( ) );
		this->m_anchor = this->m_caret;
		this->m_completion_open = false;
		this->m_states_dirty = true;
	}

	// ======================================================================
	// teclado
	// ======================================================================

	void code_editor::handle_keys( const xui::rect& area, bool read_only, bool& changed )
	{
		auto& in = xui::ctx( ).input;
		const auto dt = xdraw::delta_time( );
		const auto ctrl = in.ctrl_held( );
		const auto shift = in.shift_held( );

		// teclas que repetem segurando (o xui so entrega o primeiro WM_KEYDOWN)
		static constexpr int k_repeat[]{ VK_LEFT, VK_RIGHT, VK_UP, VK_DOWN, VK_BACK, VK_DELETE, VK_RETURN, VK_PRIOR, VK_NEXT };
		std::vector<int> fired{};
		for ( const auto vk : in.key_presses( ) ) fired.push_back( vk );
		for ( const auto vk : k_repeat )
		{
			if ( !in.key_down( vk ) ) { this->m_key_held.erase( vk ); continue; }
			auto& held = this->m_key_held[ vk ];
			const auto before = held;
			held += dt;
			constexpr float delay = 0.42f, rate = 0.033f;
			if ( held > delay )
			{
				const auto n_before = before > delay ? static_cast< int >( ( before - delay ) / rate ) : -1;
				const auto n_now = static_cast< int >( ( held - delay ) / rate );
				for ( int k = n_before; k < n_now && k - n_before < 4; ++k ) fired.push_back( vk );
			}
		}

		auto move_caret = [ & ]( text_pos p, bool keep_x = false )
		{
			clamp_pos( p );
			this->m_caret = p;
			if ( !shift ) this->m_anchor = p;
			if ( !keep_x ) this->m_preferred_x = -1.0f;
			this->m_blink = 0.0f;
		};

		const auto page = std::max( 1, static_cast< int >( area.h / this->m_line_h ) - 1 );

		for ( const auto vk : fired )
		{
			// autocompletar consome navegacao
			if ( this->m_completion_open )
			{
				if ( vk == VK_UP ) { this->m_completion_sel = ( this->m_completion_sel + static_cast< int >( this->m_completions.size( ) ) - 1 ) % static_cast< int >( this->m_completions.size( ) ); continue; }
				if ( vk == VK_DOWN ) { this->m_completion_sel = ( this->m_completion_sel + 1 ) % static_cast< int >( this->m_completions.size( ) ); continue; }
				if ( ( vk == VK_TAB || vk == VK_RETURN ) && !read_only ) { this->push_undo( false ); this->accept_completion( ); changed = true; continue; }
				if ( vk == VK_ESCAPE ) { this->m_completion_open = false; continue; }
			}

			switch ( vk )
			{
			case VK_LEFT:
				if ( this->has_selection( ) && !shift ) move_caret( this->selection( ).first );
				else move_caret( this->move_left( this->m_caret, ctrl ) );
				this->m_completion_open = false;
				break;
			case VK_RIGHT:
				if ( this->has_selection( ) && !shift ) move_caret( this->selection( ).second );
				else move_caret( this->move_right( this->m_caret, ctrl ) );
				this->m_completion_open = false;
				break;
			case VK_UP:
			case VK_DOWN:
			case VK_PRIOR:
			case VK_NEXT:
			{
				if ( ctrl && ( vk == VK_UP || vk == VK_DOWN ) )
				{
					this->m_scroll_y += ( vk == VK_UP ? -1.0f : 1.0f ) * this->m_line_h;
					break;
				}
				if ( this->m_preferred_x < 0.0f ) this->m_preferred_x = this->col_to_x( this->m_caret.line, this->m_caret.col );
				const auto delta = vk == VK_UP ? -1 : vk == VK_DOWN ? 1 : vk == VK_PRIOR ? -page : page;
				auto p = this->m_caret;
				p.line = std::clamp( p.line + delta, 0, static_cast< int >( this->m_lines.size( ) ) - 1 );
				p.col = this->x_to_col( p.line, this->m_preferred_x );
				move_caret( p, true );
				break;
			}
			case VK_HOME:
			{
				// primeiro nao-espaco; de novo = coluna 0
				const auto& l = this->m_lines[ this->m_caret.line ];
				const auto first = static_cast< int >( std::min( l.find_first_not_of( ' ' ), l.size( ) ) );
				auto p = ctrl ? text_pos{ 0, 0 } : text_pos{ this->m_caret.line, this->m_caret.col == first ? 0 : first };
				move_caret( p );
				break;
			}
			case VK_END:
				move_caret( ctrl ? text_pos{ static_cast< int >( this->m_lines.size( ) ) - 1, static_cast< int >( this->m_lines.back( ).size( ) ) }
					: text_pos{ this->m_caret.line, static_cast< int >( this->m_lines[ this->m_caret.line ].size( ) ) } );
				break;
			case VK_BACK:
				if ( read_only ) break;
				this->push_undo( !this->has_selection( ) && !ctrl );
				if ( this->has_selection( ) ) this->delete_selection( );
				else
				{
					// backspace num recuo de espacos apaga ate a coluna multipla de 4
					const auto& l = this->m_lines[ this->m_caret.line ];
					auto target = this->move_left( this->m_caret, ctrl );
					if ( !ctrl && this->m_caret.col > 0 && l.find_first_not_of( ' ' ) >= static_cast< std::size_t >( this->m_caret.col ) )
					{
						const auto back = ( this->m_caret.col - 1 ) % 4 + 1;
						target = { this->m_caret.line, this->m_caret.col - back };
					}
					this->m_anchor = target;
					this->delete_selection( );
				}
				changed = true;
				if ( this->m_completion_open ) this->update_completion( );
				break;
			case VK_DELETE:
				if ( read_only ) break;
				this->push_undo( !this->has_selection( ) && !ctrl );
				if ( !this->has_selection( ) ) this->m_anchor = this->move_right( this->m_caret, ctrl );
				this->delete_selection( );
				changed = true;
				break;
			case VK_RETURN:
			{
				if ( read_only ) break;
				this->push_undo( false );
				this->delete_selection( );
				const auto& l = this->m_lines[ this->m_caret.line ];
				auto indent = l.substr( 0, std::min( l.find_first_not_of( ' ' ), static_cast< std::size_t >( this->m_caret.col ) ) );
				// abre bloco -> um nivel a mais
				auto before = std::string_view{ l }.substr( 0, static_cast< std::size_t >( this->m_caret.col ) );
				while ( !before.empty( ) && before.back( ) == ' ' ) before.remove_suffix( 1 );
				auto ends_with = [ & ]( std::string_view w )
				{
					if ( before.size( ) < w.size( ) || before.substr( before.size( ) - w.size( ) ) != w ) return false;
					return before.size( ) == w.size( ) || !is_ident( static_cast< unsigned char >( before[ before.size( ) - w.size( ) - 1 ] ) );
				};
				const auto opens_fn = before.find( "function" ) != std::string_view::npos && !before.empty( ) && before.back( ) == ')'
					&& before.find( " end" ) == std::string_view::npos;
				const auto opens_block = ends_with( "then" ) || ends_with( "do" );
				const auto opens = opens_block || opens_fn || ends_with( "else" ) || ends_with( "repeat" )
					|| ( !before.empty( ) && ( before.back( ) == '{' || before.back( ) == '(' ) );
				const auto rest = l.substr( static_cast< std::size_t >( this->m_caret.col ) );
				const auto closes_next = !rest.empty( ) && ( rest[ 0 ] == '}' || rest[ 0 ] == ')' );

				// bloco novo sem "end" ainda: fecha sozinho (estilo ZeroBrane). So
				// quando a proxima linha com codigo nao esta mais funda — ai o bloco
				// ja tem corpo e provavelmente ja tem end.
				auto needs_end = false;
				if ( ( opens_fn && ( rest.empty( ) || rest[ 0 ] == ')' ) ) || ( opens_block && rest.empty( ) ) )
				{
					needs_end = true;
					for ( int n = this->m_caret.line + 1; n < static_cast< int >( this->m_lines.size( ) ); ++n )
					{
						const auto& nl = this->m_lines[ n ];
						const auto ni = nl.find_first_not_of( ' ' );
						if ( ni == std::string::npos ) continue;
						if ( ni > indent.size( ) ) needs_end = false;
						break;
					}
				}

				if ( needs_end )
				{
					// "function(...)|)" vira: linha do corpo + "end)" embaixo
					this->insert_raw( "\n" + indent + "    \n" + indent + "end" );
					this->m_caret = { this->m_caret.line - 1, static_cast< int >( indent.size( ) ) + 4 };
					this->m_anchor = this->m_caret;
				}
				else if ( opens && closes_next )
				{
					this->insert_raw( "\n" + indent + "    \n" + indent );
					this->m_caret = { this->m_caret.line - 1, static_cast< int >( indent.size( ) ) + 4 };
					this->m_anchor = this->m_caret;
				}
				else
				{
					if ( opens ) indent += "    ";
					this->insert_raw( "\n" + indent );
				}
				this->m_completion_open = false;
				changed = true;
				break;
			}
			case VK_TAB:
				if ( read_only ) break;
				this->push_undo( false );
				if ( this->has_selection( ) && this->selection( ).first.line != this->selection( ).second.line ) this->indent_selection( shift );
				else if ( shift ) this->indent_selection( true );
				else
				{
					const auto n = 4 - this->m_caret.col % 4;
					this->insert_raw( std::string( static_cast< std::size_t >( n ), ' ' ) );
				}
				changed = true;
				break;
			case VK_ESCAPE:
				this->m_anchor = this->m_caret;
				break;
			default:
				break;
			}

			if ( !ctrl ) continue;
			switch ( vk )
			{
			case 'A':
				this->m_anchor = { 0, 0 };
				this->m_caret = { static_cast< int >( this->m_lines.size( ) ) - 1, static_cast< int >( this->m_lines.back( ).size( ) ) };
				break;
			case 'C':
				if ( this->has_selection( ) ) clipboard_set( this->selected_text( ) );
				else clipboard_set( this->m_lines[ this->m_caret.line ] + "\n" );
				break;
			case 'X':
				if ( read_only ) break;
				this->push_undo( false );
				if ( this->has_selection( ) )
				{
					clipboard_set( this->selected_text( ) );
					this->delete_selection( );
				}
				else
				{
					// sem selecao: recorta a linha inteira
					clipboard_set( this->m_lines[ this->m_caret.line ] + "\n" );
					if ( this->m_lines.size( ) > 1 ) this->m_lines.erase( this->m_lines.begin( ) + this->m_caret.line );
					else this->m_lines[ 0 ].clear( );
					this->m_caret.col = 0;
					clamp_pos( this->m_caret );
					this->m_anchor = this->m_caret;
					this->m_states_dirty = true;
				}
				changed = true;
				break;
			case 'V':
				if ( read_only ) break;
				{
					const auto clip = clipboard_get( );
					if ( !clip.empty( ) && clip.size( ) < 512 * 1024 )
					{
						this->push_undo( false );
						this->insert_raw( clip );
						changed = true;
					}
				}
				break;
			case 'Z':
				if ( read_only ) break;
				if ( shift ) this->redo( ); else this->undo( );
				changed = true;
				break;
			case 'Y':
				if ( read_only ) break;
				this->redo( );
				changed = true;
				break;
			case 'D':
				if ( read_only ) break;
				this->push_undo( false );
				this->m_lines.insert( this->m_lines.begin( ) + this->m_caret.line + 1, this->m_lines[ this->m_caret.line ] );
				++this->m_caret.line;
				this->m_anchor = this->m_caret;
				this->m_states_dirty = true;
				changed = true;
				break;
			case VK_OEM_2:   // Ctrl+/
				if ( read_only ) break;
				this->push_undo( false );
				this->toggle_comment( );
				changed = true;
				break;
			case VK_SPACE:
				this->update_completion( );
				break;
			default:
				break;
			}
		}

		// texto digitado (WM_CHAR ja vem com autorepeat do Windows). Um char por
		// vez: varios chegam no mesmo frame e o auto-fechar/pular precisa ver
		// cada um (senao '")' colado entrava cru e o par auto ia pra linha de baixo)
		if ( !read_only && !ctrl && in.char_count > 0 )
		{
			const auto chars = in.chars( );
			for ( std::size_t ci = 0; ci < chars.size( ); ++ci )
			{
				std::wstring w{ chars[ ci ] };
				if ( chars[ ci ] >= 0xD800 && chars[ ci ] <= 0xDBFF && ci + 1 < chars.size( ) ) w += chars[ ++ci ];
				auto utf8 = utf16_to_utf8( w );
				if ( utf8.empty( ) ) continue;
				this->type_char( utf8 );
				changed = true;
			}
		}

		if ( changed || !fired.empty( ) ) this->ensure_caret_visible( area );
	}

	void code_editor::type_char( std::string utf8 )
	{
		this->push_undo( utf8.size( ) == 1 && utf8[ 0 ] != ' ' );
		// fecha par automaticamente: ( [ { " '
		if ( utf8.size( ) == 1 && !this->has_selection( ) )
		{
			const auto ch = utf8[ 0 ];
			const auto& l = this->m_lines[ this->m_caret.line ];
			const char next = this->m_caret.col < static_cast< int >( l.size( ) ) ? l[ this->m_caret.col ] : '\0';
			// digitar o fecho que ja esta ali so pula por cima
			if ( ( ch == ')' || ch == ']' || ch == '}' || ch == '"' || ch == '\'' ) && next == ch )
			{
				++this->m_caret.col;
				this->m_anchor = this->m_caret;
				utf8.clear( );
			}
			else if ( ( ch == '(' || ch == '[' || ch == '{' ) && ( next == '\0' || next == ' ' || next == ')' || next == '}' || next == ']' || next == ',' ) )
			{
				const char close = ch == '(' ? ')' : ch == '[' ? ']' : '}';
				this->insert_raw( std::string{ ch, close } );
				--this->m_caret.col;
				this->m_anchor = this->m_caret;
				utf8.clear( );
			}
			else if ( ( ch == '"' || ch == '\'' ) && ( next == '\0' || next == ' ' || next == ')' || next == ',' ) )
			{
				const auto prev = this->m_caret.col > 0 ? l[ this->m_caret.col - 1 ] : ' ';
				if ( !is_ident( static_cast< unsigned char >( prev ) ) )
				{
					this->insert_raw( std::string{ ch, ch } );
					--this->m_caret.col;
					this->m_anchor = this->m_caret;
					utf8.clear( );
				}
			}
		}
		if ( !utf8.empty( ) ) this->insert_raw( utf8 );

		// "end"/"else"/"until"/"}" sozinhos na linha fecham o bloco: volta
		// um nivel (uma vez por linha, senao "else" -> "elseif" voltaria 2x)
		{
			auto& l = this->m_lines[ this->m_caret.line ];
			const auto first = l.find_first_not_of( ' ' );
			if ( first != std::string::npos && first >= 4 && this->m_caret.line > 0
				&& this->m_caret.col == static_cast< int >( l.size( ) ) && this->m_dedent_line != this->m_caret.line )
			{
				const auto word = std::string_view{ l }.substr( first );
				if ( word == "end" || word == "else" || word == "elseif" || word == "until" || word == "}" )
				{
					int p = this->m_caret.line - 1;
					while ( p > 0 && this->m_lines[ p ].find_first_not_of( ' ' ) == std::string::npos ) --p;
					const auto& prev = this->m_lines[ p ];
					const auto prev_indent = std::min( prev.find_first_not_of( ' ' ), prev.size( ) );
					if ( first >= prev_indent )
					{
						l.erase( 0, 4 );
						this->m_caret.col -= 4;
						this->m_anchor = this->m_caret;
						this->m_dedent_line = this->m_caret.line;
					}
				}
			}
		}

		// abre/atualiza sugestoes enquanto digita identificador ou apos '.'/':'
		const auto last = this->m_caret.col > 0 ? this->m_lines[ this->m_caret.line ][ this->m_caret.col - 1 ] : ' ';
		if ( is_ident( static_cast< unsigned char >( last ) ) || last == '.' || last == ':' ) this->update_completion( );
		else this->m_completion_open = false;
	}

	// ======================================================================
	// desenho
	// ======================================================================

	bool code_editor::draw( xdraw::draw_list& dl, const xui::rect& r, bool read_only )
	{
		auto& c = xui::ctx( );
		auto& in = c.input;
		auto* f = code_font( );
		const auto id = editor_id( this );
		bool changed = false;

		{
			const auto [ mw, mh ] = xdraw::measure_text( "M", f );
			const auto iw = xdraw::measure_text( "i", f ).first;
			this->m_char_w = mw > 0.0f ? mw : 7.0f;
			this->m_mono = std::abs( mw - iw ) < 0.01f;
			this->m_line_h = std::floor( std::max( mh, f ? f->line_height : 14.0f ) + 2.0f );
		}
		const auto digits = std::max( 2, static_cast< int >( std::to_string( this->m_lines.size( ) ).size( ) ) );
		this->m_gutter_w = static_cast< float >( digits ) * this->m_char_w + 22.0f;
		this->m_last_area = r;
		this->rebuild_states( );

		// foco: clique dentro foca, fora (ou outro campo de texto) desfoca
		const auto hovered = in.in_rect( r ) && !c.overlay_blocking( );
		if ( in.mouse_clicked )
		{
			if ( hovered ) this->m_focused = true;
			else if ( !this->m_completion_open ) this->m_focused = false;
		}
		if ( this->m_focused && c.active_text_input != 0 && c.active_text_input != id ) this->m_focused = false;
		if ( this->m_focused ) c.active_text_input = id;
		else if ( c.active_text_input == id ) c.active_text_input = 0;

		const xui::rect text_area{ r.x + this->m_gutter_w, r.y + 4.0f, r.w - this->m_gutter_w - 10.0f, r.h - 8.0f };
		const auto content_h = static_cast< float >( this->m_lines.size( ) ) * this->m_line_h;
		const auto max_scroll = std::max( 0.0f, content_h - text_area.h + this->m_line_h * 2.0f );

		// scrollbar (antes do clique no texto pra ter prioridade)
		const auto bar_visible = content_h > text_area.h;
		const auto bar_h = bar_visible ? std::max( 24.0f, text_area.h * text_area.h / ( content_h + this->m_line_h * 2.0f ) ) : 0.0f;
		const xui::rect bar_track{ r.right( ) - 8.0f, r.y + 3.0f, 5.0f, r.h - 6.0f };
		const auto bar_y = bar_track.y + ( max_scroll > 0.0f ? ( this->m_scroll_y / max_scroll ) * ( bar_track.h - bar_h ) : 0.0f );
		const xui::rect bar_thumb{ bar_track.x - 2.0f, bar_y, bar_track.w + 4.0f, bar_h };
		if ( bar_visible && in.mouse_clicked && in.in_rect( bar_thumb ) )
		{
			this->m_scrollbar_drag = true;
			this->m_scrollbar_grab = in.mouse_y - bar_y;
		}
		if ( this->m_scrollbar_drag )
		{
			if ( !in.mouse_down ) this->m_scrollbar_drag = false;
			else if ( bar_track.h - bar_h > 0.0f )
				this->m_scroll_y = ( in.mouse_y - this->m_scrollbar_grab - bar_track.y ) / ( bar_track.h - bar_h ) * max_scroll;
		}

		// mouse no texto
		auto pos_from_mouse = [ & ]( ) -> text_pos
		{
			const auto line = std::clamp( static_cast< int >( std::floor( ( in.mouse_y - text_area.y + this->m_scroll_y ) / this->m_line_h ) ), 0, static_cast< int >( this->m_lines.size( ) ) - 1 );
			return { line, this->x_to_col( line, in.mouse_x - text_area.x - 4.0f + this->m_scroll_x ) };
		};

		if ( hovered && !this->m_scrollbar_drag && !in.in_rect( bar_thumb ) )
		{
			if ( in.mouse_double_clicked )
			{
				// seleciona a palavra
				auto p = pos_from_mouse( );
				const auto& l = this->m_lines[ p.line ];
				int a = p.col, b = p.col;
				while ( a > 0 && is_ident( static_cast< unsigned char >( l[ a - 1 ] ) ) ) --a;
				while ( b < static_cast< int >( l.size( ) ) && is_ident( static_cast< unsigned char >( l[ b ] ) ) ) ++b;
				this->m_anchor = { p.line, a };
				this->m_caret = { p.line, b };
				this->m_dragging = false;
			}
			else if ( in.mouse_clicked && in.mouse_x >= text_area.x - 4.0f )
			{
				this->m_caret = pos_from_mouse( );
				if ( !in.shift_held( ) ) this->m_anchor = this->m_caret;
				this->m_dragging = true;
				this->m_preferred_x = -1.0f;
				this->m_blink = 0.0f;
				this->m_completion_open = false;
			}
			else if ( in.mouse_clicked )
			{
				// clique no gutter seleciona a linha
				auto p = pos_from_mouse( );
				this->m_anchor = { p.line, 0 };
				this->m_caret = p.line + 1 < static_cast< int >( this->m_lines.size( ) ) ? text_pos{ p.line + 1, 0 } : text_pos{ p.line, static_cast< int >( this->m_lines[ p.line ].size( ) ) };
			}
			if ( in.scroll_delta != 0.0f )
			{
				if ( in.shift_held( ) ) this->m_scroll_x = std::max( 0.0f, this->m_scroll_x - in.scroll_delta * this->m_char_w * 8.0f );
				else this->m_scroll_y -= in.scroll_delta * this->m_line_h * 3.0f;
				in.scroll_delta = 0.0f;
			}
		}
		if ( this->m_dragging )
		{
			if ( !in.mouse_down ) this->m_dragging = false;
			else
			{
				this->m_caret = pos_from_mouse( );
				// arrastar pra fora rola
				if ( in.mouse_y < text_area.y ) this->m_scroll_y -= this->m_line_h * 0.5f;
				if ( in.mouse_y > text_area.bottom( ) ) this->m_scroll_y += this->m_line_h * 0.5f;
			}
		}

		if ( this->m_focused ) this->handle_keys( text_area, read_only, changed );
		this->m_scroll_y = std::clamp( this->m_scroll_y, 0.0f, max_scroll );
		this->m_scroll_x = std::max( 0.0f, this->m_scroll_x );
		if ( changed ) this->rebuild_states( );
		this->m_blink += xdraw::delta_time( );

		// ---- fundo
		dl.rect_filled( r.x, r.y, r.w, r.h, xdraw::color{ 13, 13, 16, 245 }, xdraw::corner_radius{ 6.0f } );
		dl.rect_filled( r.x, r.y, this->m_gutter_w - 6.0f, r.h, xdraw::color{ 17, 17, 21, 255 }, xdraw::corner_radius{ 6.0f, 0.0f, 0.0f, 6.0f } );
		dl.push_clip( r.x, r.y, r.w, r.h );

		const auto first = std::max( 0, static_cast< int >( this->m_scroll_y / this->m_line_h ) );
		const auto last = std::min( static_cast< int >( this->m_lines.size( ) ) - 1, static_cast< int >( ( this->m_scroll_y + text_area.h ) / this->m_line_h ) + 1 );
		const auto [ sel_a, sel_b ] = this->selection( );
		std::vector<std::pair<int, tok>> spans{};

		for ( int ln = first; ln <= last; ++ln )
		{
			const auto y = std::floor( text_area.y + static_cast< float >( ln ) * this->m_line_h - this->m_scroll_y );
			const auto tx = text_area.x + 4.0f - this->m_scroll_x;

			if ( ln == this->m_error_line - 1 )
				dl.rect_filled( r.x, y, r.w, this->m_line_h, xdraw::color{ 190, 50, 60, 55 } );
			else if ( ln == this->m_caret.line && this->m_focused && !this->has_selection( ) )
				dl.rect_filled( text_area.x, y, text_area.w, this->m_line_h, xdraw::color{ 255, 255, 255, 9 } );

			// numero da linha
			{
				const auto num = std::to_string( ln + 1 );
				const auto nw = xdraw::measure_text( num, f ).first;
				const auto col = ln == this->m_caret.line ? xdraw::color{ 200, 200, 210, 230 } : xdraw::color{ 95, 98, 110, 200 };
				dl.text( std::floor( r.x + this->m_gutter_w - 14.0f - nw ), y + 1.0f, num, ln == this->m_error_line - 1 ? xdraw::color{ 240, 90, 100, 255 } : col, f );
			}

			dl.push_clip( text_area.x, text_area.y - 2.0f, text_area.w, text_area.h + 4.0f );

			// selecao
			if ( this->has_selection( ) && ln >= sel_a.line && ln <= sel_b.line )
			{
				const auto a = ln == sel_a.line ? this->col_to_x( ln, sel_a.col ) : 0.0f;
				auto b = ln == sel_b.line ? this->col_to_x( ln, sel_b.col ) : this->col_to_x( ln, static_cast< int >( this->m_lines[ ln ].size( ) ) ) + this->m_char_w * 0.6f;
				if ( b <= a ) b = a + 3.0f;
				dl.rect_filled( tx + a, y, b - a, this->m_line_h, xdraw::color{ 70, 110, 190, 110 } );
			}

			// texto
			const auto& line = this->m_lines[ ln ];
			if ( !line.empty( ) )
			{
				this->tokenize_line( ln, spans );
				for ( std::size_t i = 0; i < spans.size( ); ++i )
				{
					const auto start = spans[ i ].first;
					const auto end = i + 1 < spans.size( ) ? spans[ i + 1 ].first : static_cast< int >( line.size( ) );
					const auto sx = tx + this->col_to_x( ln, start );
					if ( sx > text_area.right( ) ) break;
					const auto ex = tx + this->col_to_x( ln, end );
					if ( ex < text_area.x ) continue;
					dl.text( std::floor( sx ), y + 1.0f, std::string_view{ line }.substr( static_cast< std::size_t >( start ), static_cast< std::size_t >( end - start ) ),
						tok_color( static_cast< tk >( spans[ i ].second ) ), f );
				}
			}

			// sublinhado ondulado no erro
			if ( ln == this->m_error_line - 1 && !line.empty( ) )
			{
				const auto w = this->col_to_x( ln, static_cast< int >( line.size( ) ) );
				for ( float x = 0.0f; x < w; x += 4.0f )
					dl.line( tx + x, y + this->m_line_h - 1.0f, tx + x + 2.0f, y + this->m_line_h - 2.5f, xdraw::color{ 240, 80, 90, 220 }, 1.0f );
			}

			// cursor
			if ( ln == this->m_caret.line && this->m_focused && std::fmod( this->m_blink, 1.0f ) < 0.6f )
			{
				const auto cx = std::floor( tx + this->col_to_x( ln, this->m_caret.col ) );
				dl.rect_filled( cx, y + 1.0f, 1.5f, this->m_line_h - 2.0f, xdraw::color{ 230, 230, 240, 255 } );
			}

			dl.pop_clip( );
		}

		// scrollbar
		if ( bar_visible )
		{
			const auto hot = this->m_scrollbar_drag || in.in_rect( bar_thumb );
			dl.rect_filled( bar_track.x, bar_y, bar_track.w, bar_h, xdraw::color{ 255, 255, 255, static_cast< std::uint8_t >( hot ? 70 : 32 ) }, xdraw::corner_radius{ 2.5f } );
			// marca de erro na trilha
			if ( this->m_error_line > 0 && content_h > 0.0f )
			{
				const auto ey = bar_track.y + ( static_cast< float >( this->m_error_line - 1 ) * this->m_line_h / ( content_h + this->m_line_h * 2.0f ) ) * bar_track.h;
				dl.rect_filled( bar_track.x - 1.0f, ey, bar_track.w + 2.0f, 3.0f, xdraw::color{ 240, 80, 90, 230 } );
			}
		}

		dl.pop_clip( );

		// popup de autocompletar (fora do clip do texto, por cima de tudo)
		if ( this->m_completion_open && this->m_focused && !this->m_completions.empty( ) )
		{
			const auto cy = std::floor( text_area.y + static_cast< float >( this->m_caret.line + 1 ) * this->m_line_h - this->m_scroll_y ) + 2.0f;
			const auto cx = std::floor( text_area.x + 4.0f - this->m_scroll_x + this->col_to_x( this->m_caret.line, this->m_caret.col - this->m_completion_prefix_len ) );
			float w = 120.0f;
			for ( const auto& s : this->m_completions ) w = std::max( w, xdraw::measure_text( s, f ).first + 20.0f );
			const auto row_h = this->m_line_h + 2.0f;
			const auto h = row_h * static_cast< float >( this->m_completions.size( ) ) + 6.0f;
			// abre pra cima se nao couber embaixo
			const auto py = ( cy + h > r.bottom( ) && cy - h - this->m_line_h > r.y ) ? cy - h - this->m_line_h - 4.0f : cy;
			auto& top = xdraw::get( xdraw::layer::top );
			top.rect_filled( cx, py, w, h, xdraw::color{ 22, 22, 28, 250 }, xdraw::corner_radius{ 5.0f } );
			top.rect( cx, py, w, h, xdraw::color{ 255, 255, 255, 28 }, xdraw::corner_radius{ 5.0f }, 1.0f );
			for ( std::size_t i = 0; i < this->m_completions.size( ); ++i )
			{
				const auto iy = py + 3.0f + row_h * static_cast< float >( i );
				const xui::rect item{ cx + 3.0f, iy, w - 6.0f, row_h };
				if ( in.in_rect( item ) && in.mouse_clicked && !read_only )
				{
					this->m_completion_sel = static_cast< int >( i );
					this->push_undo( false );
					this->accept_completion( );
					changed = true;
					in.mouse_clicked = false;
					break;
				}
				if ( static_cast< int >( i ) == this->m_completion_sel )
					top.rect_filled( item.x, item.y, item.w, item.h, xdraw::color{ 70, 110, 190, 140 }, xdraw::corner_radius{ 3.0f } );
				top.text( item.x + 6.0f, iy + 2.0f, this->m_completions[ i ], k_col_text, f );
			}
		}

		return changed;
	}

} // namespace rendering::lua_editor
