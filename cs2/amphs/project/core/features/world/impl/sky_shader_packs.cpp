// Shader sky: lista de packs + sliders (sem D3D; entra tambem no preview).
// Visao geral em ../sky_shader.hpp.
#include <pch/pch.hpp>
#include <core/settings.hpp>
#include <utilities/diag.hpp>
#include <core/features/world/sky_shader.hpp>
#include "postfx/sky_embedded.inc"

#include <shellapi.h>
#include <shlobj.h>

namespace features::world::sky_shader {

    namespace {

        std::vector<pack_info> g_packs{};
        bool g_loaded{};
        std::uint64_t g_revision{ 1 };
        int g_index{ -1 };
        std::array<float, k_max_params> g_values{};
        std::array<float, k_max_params> g_values_seen{};
        std::string g_applied_pack{};
        std::string g_applied_values{};
        std::string g_status{};
        bool g_status_error{};
        // Pastas do usuario: assinatura (nome/tamanho/data dos .json/.hlsl) conferida
        // a cada 2 s; mudou = relê tudo (pack novo/editado sem reinjetar e sem botao).
        std::uint64_t g_folder_sig{};
        std::chrono::steady_clock::time_point g_next_poll{};

        auto& cfg( ) { return settings::g_world.m_scene.skybox; }

        std::string trim( std::string_view s )
        {
            while ( !s.empty( ) && ( s.front( ) == ' ' || s.front( ) == '\t' || s.front( ) == '\r' ) ) s.remove_prefix( 1 );
            while ( !s.empty( ) && ( s.back( ) == ' ' || s.back( ) == '\t' || s.back( ) == '\r' ) ) s.remove_suffix( 1 );
            return std::string{ s };
        }

        std::string narrow( const std::wstring& w )
        {
            if ( w.empty( ) ) return {};
            const int n = WideCharToMultiByte( CP_UTF8, 0, w.c_str( ), static_cast< int >( w.size( ) ), nullptr, 0, nullptr, nullptr );
            std::string out( static_cast< std::size_t >( std::max( n, 0 ) ), '\0' );
            if ( n > 0 ) WideCharToMultiByte( CP_UTF8, 0, w.c_str( ), static_cast< int >( w.size( ) ), out.data( ), n, nullptr, nullptr );
            return out;
        }

        bool read_file( const std::wstring& path, std::string& out )
        {
            const HANDLE f = CreateFileW( path.c_str( ), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr );
            if ( f == INVALID_HANDLE_VALUE ) return false;
            LARGE_INTEGER size{};
            bool ok = GetFileSizeEx( f, &size ) && size.QuadPart >= 0 && size.QuadPart < 4 * 1024 * 1024;
            if ( ok )
            {
                out.assign( static_cast< std::size_t >( size.QuadPart ), '\0' );
                DWORD got{};
                ok = out.empty( ) || ( ReadFile( f, out.data( ), static_cast< DWORD >( out.size( ) ), &got, nullptr ) && got == out.size( ) );
            }
            CloseHandle( f );
            return ok;
        }

        // Ids viram chave no texto dos valores: sem separadores.
        bool clean_id( const std::string& s )
        {
            if ( s.empty( ) || s.size( ) > 96 ) return false;
            for ( const char c : s )
                if ( c == ':' || c == ';' || c == ',' || c == '=' || static_cast< unsigned char >( c ) < 0x20 ) return false;
            return true;
        }

        // "// [N] Nome  (from x.hlsl)" abre a secao N; dentro dela,
        // "PackSlider(K, ...); // Rotulo" da nome ao Setting K.
        void parse_sections( pack_info& p )
        {
            int current = -1;
            std::size_t pos = 0;
            const std::string& s = p.source;
            while ( pos < s.size( ) )
            {
                std::size_t end = s.find( '\n', pos );
                if ( end == std::string::npos ) end = s.size( );
                const std::string_view line{ s.data( ) + pos, end - pos };
                pos = end + 1;

                const auto first = line.find_first_not_of( " \t" );
                if ( first == std::string_view::npos ) continue;
                const auto body = line.substr( first );
                if ( body.starts_with( "// [" ) )
                {
                    const auto close = body.find( ']' );
                    if ( close == std::string_view::npos || close <= 4 ) continue;
                    int n = 0;
                    bool digits = true;
                    for ( std::size_t i = 4; i < close; ++i )
                    {
                        const char c = body[ i ];
                        if ( c < '0' || c > '9' ) { digits = false; break; }
                        n = n * 10 + ( c - '0' );
                    }
                    if ( !digits || n > 63 ) continue;
                    auto name = body.substr( close + 1 );
                    if ( const auto from = name.find( "(from" ); from != std::string_view::npos ) name = name.substr( 0, from );
                    current = n;
                    if ( static_cast< int >( p.sky_names.size( ) ) <= n )
                    {
                        p.sky_names.resize( n + 1 );
                        p.sky_labels.resize( n + 1 );
                    }
                    p.sky_names[ n ] = trim( name );
                    continue;
                }
                if ( current < 0 ) continue;
                const auto call = body.find( "PackSlider(" );
                const auto comment = body.find( "//" );
                if ( call == std::string_view::npos || comment == std::string_view::npos || comment < call ) continue;
                int slot = 0;
                std::size_t i = call + 11;
                while ( i < body.size( ) && body[ i ] == ' ' ) ++i;
                bool any = false;
                while ( i < body.size( ) && body[ i ] >= '0' && body[ i ] <= '9' ) { slot = slot * 10 + ( body[ i ] - '0' ); ++i; any = true; }
                if ( !any || slot <= 0 || slot >= k_max_params ) continue;
                p.sky_labels[ current ][ slot ] = trim( body.substr( comment + 2 ) );
            }
            // Secao faltando no meio = nome generico.
            for ( std::size_t i = 0; i < p.sky_names.size( ); ++i )
                if ( p.sky_names[ i ].empty( ) ) p.sky_names[ i ] = "sky " + std::to_string( i );
        }

        bool parse_pack( const std::string& json_text, std::string hlsl, const std::string& origin, pack_info& out, std::string& why )
        {
            const auto j = nlohmann::json::parse( json_text, nullptr, false );
            if ( j.is_discarded( ) || !j.is_object( ) ) { why = "invalid json"; return false; }
            const auto str = [ & ]( const char* k ) -> std::string
                {
                    const auto it = j.find( k );
                    return it != j.end( ) && it->is_string( ) ? it->get_ref<const std::string&>( ) : std::string{};
                };
            if ( const auto type = str( "type" ); !type.empty( ) && type != "sky" ) { why = type == "material" ? "" : "type is not sky"; return false; }
            out = {};
            out.key = str( "id" );
            if ( !clean_id( out.key ) ) { why = "missing/invalid id"; return false; }
            out.name = str( "name" );
            if ( out.name.empty( ) ) out.name = out.key;
            out.origin = origin;
            out.source = std::move( hlsl );
            if ( const auto it = j.find( "resolution" ); it != j.end( ) && it->is_number( ) )
            {
                const int r = static_cast< int >( it->get<double>( ) );
                out.resolution = r <= 512 ? 512 : r <= 1024 ? 1024 : 2048;
            }
            if ( const auto it = j.find( "animated" ); it != j.end( ) && it->is_boolean( ) ) out.animated = it->get<bool>( );
            if ( const auto it = j.find( "parameters" ); it != j.end( ) && it->is_array( ) )
            {
                for ( const auto& e : *it )
                {
                    if ( !e.is_object( ) || out.params.size( ) >= k_max_params ) continue;
                    param_info p{};
                    const auto get_s = [ & ]( const char* k ) -> std::string
                        {
                            const auto f = e.find( k );
                            return f != e.end( ) && f->is_string( ) ? f->get_ref<const std::string&>( ) : std::string{};
                        };
                    const auto get_f = [ & ]( const char* k, float def ) -> float
                        {
                            const auto f = e.find( k );
                            if ( f == e.end( ) || !f->is_number( ) ) return def;
                            const double v = f->get<double>( );
                            return std::isfinite( v ) ? static_cast< float >( v ) : def;
                        };
                    p.id = get_s( "id" );
                    if ( !clean_id( p.id ) ) p.id = "p" + std::to_string( out.params.size( ) );
                    p.label = get_s( "label" );
                    if ( p.label.empty( ) ) p.label = p.id;
                    p.min = get_f( "min", 0.0f );
                    p.max = get_f( "max", 1.0f );
                    if ( !( p.max > p.min ) ) p.max = p.min + 1.0f;
                    p.def = std::clamp( get_f( "default", p.min ), p.min, p.max );
                    out.params.push_back( std::move( p ) );
                }
            }
            if ( !out.params.empty( ) && out.params[ 0 ].id == "sky" ) parse_sections( out );
            return true;
        }

        void add_pack( pack_info&& p, bool override_same )
        {
            for ( auto& e : g_packs )
            {
                if ( e.key != p.key ) continue;
                if ( override_same )
                {
                    p.name += " (user)";
                    e = std::move( p );
                }
                return;
            }
            g_packs.push_back( std::move( p ) );
        }

        // *.json + .hlsl do mesmo nome numa pasta.
        void scan_folder( const std::wstring& dir, bool override_same )
        {
            WIN32_FIND_DATAW fd{};
            const HANDLE h = FindFirstFileW( ( dir + L"\\*.json" ).c_str( ), &fd );
            if ( h == INVALID_HANDLE_VALUE ) return;
            do
            {
                if ( fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ) continue;
                const std::wstring json_path = dir + L"\\" + fd.cFileName;
                std::wstring hlsl_path = json_path.substr( 0, json_path.size( ) - 5 ) + L".hlsl";
                std::string json_text, hlsl_text, why;
                if ( !read_file( json_path, json_text ) ) continue;
                if ( !read_file( hlsl_path, hlsl_text ) )
                {
                    diag::writef( diag::level::warning, "[sky shader] %s: missing .hlsl next to the .json", narrow( json_path ).c_str( ) );
                    continue;
                }
                pack_info p{};
                if ( !parse_pack( json_text, std::move( hlsl_text ), narrow( json_path ), p, why ) )
                {
                    if ( why.empty( ) ) continue;   // pack de material: nao e' ceu
                    diag::writef( diag::level::warning, "[sky shader] %s: %s", narrow( json_path ).c_str( ), why.c_str( ) );
                    continue;
                }
                add_pack( std::move( p ), override_same );
            } while ( FindNextFileW( h, &fd ) );
            FindClose( h );
        }

        std::wstring starline_folder( )
        {
            wchar_t docs[ MAX_PATH ]{};
            if ( FAILED( SHGetFolderPathW( nullptr, CSIDL_PERSONAL, nullptr, SHGFP_TYPE_CURRENT, docs ) ) ) return {};
            return std::wstring{ docs } + L"\\Starline\\shaders\\sky";
        }

        std::uint64_t folders_signature( );

        void load_all( )
        {
            g_packs.clear( );
            for ( int bi = 0; bi < static_cast< int >( std::size( sky_embedded::k_packs ) ); ++bi )
            {
                const auto& e = sky_embedded::k_packs[ bi ];
                const std::string json_text( reinterpret_cast< const char* >( e.json ), e.json_size );
                std::string hlsl( reinterpret_cast< const char* >( e.hlsl ), e.hlsl_size );
                pack_info p{};
                std::string why;
                if ( parse_pack( json_text, std::move( hlsl ), "builtin", p, why ) )
                {
                    p.builtin = bi;
                    add_pack( std::move( p ), false );
                }
                else if ( !why.empty( ) ) diag::writef( diag::level::warning, "[sky shader] builtin %s: %s", e.file, why.c_str( ) );
            }
            // Pasta nossa sobrepoe embutido de mesmo id (editar uma copia); a do
            // Starline so acrescenta.
            scan_folder( user_folder( ), true );
            if ( const auto sl = starline_folder( ); !sl.empty( ) ) scan_folder( sl, false );
            g_loaded = true;
            g_folder_sig = folders_signature( );
            g_next_poll = std::chrono::steady_clock::now( ) + std::chrono::seconds( 2 );
            ++g_revision;
            g_applied_pack.clear( );   // forca recarregar os sliders
            diag::writef( diag::level::info, "[sky shader] %zu packs", g_packs.size( ) );
        }

        std::uint64_t folder_signature( const std::wstring& dir, std::uint64_t h )
        {
            if ( dir.empty( ) ) return h;
            WIN32_FIND_DATAW fd{};
            const HANDLE f = FindFirstFileW( ( dir + L"\*.*" ).c_str( ), &fd );
            if ( f == INVALID_HANDLE_VALUE ) return h;
            do
            {
                if ( fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ) continue;
                const std::wstring_view name{ fd.cFileName };
                if ( !name.ends_with( L".json" ) && !name.ends_with( L".hlsl" ) ) continue;
                // Ordem do FindFirstFile pode variar: soma (comutativa) dos hashes por arquivo.
                std::uint64_t fh = 1469598103934665603ull;
                const auto mix = [ &fh ]( const void* p, std::size_t n )
                    {
                        const auto* b = static_cast< const unsigned char* >( p );
                        for ( std::size_t i = 0; i < n; ++i ) { fh ^= b[ i ]; fh *= 1099511628211ull; }
                    };
                mix( name.data( ), name.size( ) * sizeof( wchar_t ) );
                mix( &fd.nFileSizeLow, sizeof( fd.nFileSizeLow ) );
                mix( &fd.ftLastWriteTime, sizeof( fd.ftLastWriteTime ) );
                h += fh;
            } while ( FindNextFileW( f, &fd ) );
            FindClose( f );
            return h;
        }

        std::uint64_t folders_signature( )
        {
            return folder_signature( starline_folder( ), folder_signature( user_folder( ), 0 ) );
        }

        int find_pack( const std::string& key )
        {
            for ( std::size_t i = 0; i < g_packs.size( ); ++i )
                if ( g_packs[ i ].key == key ) return static_cast< int >( i );
            return -1;
        }

        // Entrada "pack:p=v,p=v" do texto de valores (vazio se nao houver).
        std::string_view find_entry( std::string_view all, const std::string& key )
        {
            std::size_t pos = 0;
            while ( pos < all.size( ) )
            {
                std::size_t end = all.find( ';', pos );
                if ( end == std::string_view::npos ) end = all.size( );
                const auto entry = all.substr( pos, end - pos );
                const auto colon = entry.find( ':' );
                if ( colon != std::string_view::npos && entry.substr( 0, colon ) == key ) return entry.substr( colon + 1 );
                pos = end + 1;
            }
            return {};
        }

        void load_values( const pack_info& p, const std::string& all )
        {
            g_values.fill( 0.0f );
            for ( std::size_t i = 0; i < p.params.size( ); ++i ) g_values[ i ] = p.params[ i ].def;
            const auto entry = find_entry( all, p.key );
            std::size_t pos = 0;
            while ( pos < entry.size( ) )
            {
                std::size_t end = entry.find( ',', pos );
                if ( end == std::string_view::npos ) end = entry.size( );
                const auto kv = entry.substr( pos, end - pos );
                pos = end + 1;
                const auto eq = kv.find( '=' );
                if ( eq == std::string_view::npos ) continue;
                const std::string id{ kv.substr( 0, eq ) };
                const std::string num{ kv.substr( eq + 1 ) };
                char* stop{};
                const float v = std::strtof( num.c_str( ), &stop );
                if ( stop == num.c_str( ) || !std::isfinite( v ) ) continue;
                for ( std::size_t i = 0; i < p.params.size( ); ++i )
                    if ( p.params[ i ].id == id ) g_values[ i ] = std::clamp( v, p.params[ i ].min, p.params[ i ].max );
            }
        }

        std::string store_values( const std::string& all, const pack_info& p )
        {
            std::string out;
            std::size_t pos = 0;
            while ( pos < all.size( ) )
            {
                std::size_t end = all.find( ';', pos );
                if ( end == std::string::npos ) end = all.size( );
                const std::string_view entry{ all.data( ) + pos, end - pos };
                pos = end + 1;
                const auto colon = entry.find( ':' );
                if ( entry.empty( ) || colon == std::string_view::npos || entry.substr( 0, colon ) == p.key ) continue;
                out.append( entry );
                out.push_back( ';' );
            }
            out += p.key;
            out.push_back( ':' );
            for ( std::size_t i = 0; i < p.params.size( ); ++i )
            {
                char num[ 32 ]{};
                std::snprintf( num, sizeof( num ), "%.4g", g_values[ i ] );
                if ( i ) out.push_back( ',' );
                out += p.params[ i ].id;
                out.push_back( '=' );
                out += num;
            }
            return out;
        }

    } // namespace

    void ensure_packs( )
    {
        if ( !g_loaded ) load_all( );
    }

    void rescan( ) { load_all( ); }

    const std::vector<pack_info>& packs( )
    {
        ensure_packs( );
        return g_packs;
    }

    int selected_index( ) { return g_index; }

    const pack_info* selected( )
    {
        return g_index >= 0 && g_index < static_cast< int >( g_packs.size( ) ) ? &g_packs[ g_index ] : nullptr;
    }

    void select( int index )
    {
        ensure_packs( );
        if ( index < 0 || index >= static_cast< int >( g_packs.size( ) ) ) return;
        cfg( ).shader_sky_pack.value = g_packs[ index ].key;
        sync_params( );
    }

    float* param_values( ) { return g_values.data( ); }

    void sync_params( )
    {
        ensure_packs( );
        if ( const auto now = std::chrono::steady_clock::now( ); now >= g_next_poll )
        {
            g_next_poll = now + std::chrono::seconds( 2 );
            if ( folders_signature( ) != g_folder_sig )
            {
                diag::writef( diag::level::info, "[sky shader] user pack folder changed, reloading packs" );
                load_all( );
            }
        }
        auto& c = cfg( );
        if ( g_packs.empty( ) ) { g_index = -1; return; }
        int idx = find_pack( c.shader_sky_pack.value );
        if ( idx < 0 )
        {
            idx = 0;
            c.shader_sky_pack.value = g_packs[ 0 ].key;
        }
        const auto& p = g_packs[ idx ];
        // Troca de pack, config carregada ou rescan: sliders saem do texto.
        if ( idx != g_index || p.key != g_applied_pack || c.shader_sky_values.value != g_applied_values )
        {
            g_index = idx;
            g_applied_pack = p.key;
            load_values( p, c.shader_sky_values.value );
            g_values_seen = g_values;
            g_applied_values = c.shader_sky_values.value;
            return;
        }
        for ( std::size_t i = 0; i < p.params.size( ); ++i )
            g_values[ i ] = std::clamp( std::isfinite( g_values[ i ] ) ? g_values[ i ] : p.params[ i ].def, p.params[ i ].min, p.params[ i ].max );
        // Slider mexido: grava so a entrada deste pack.
        if ( g_values != g_values_seen )
        {
            c.shader_sky_values.value = store_values( c.shader_sky_values.value, p );
            g_applied_values = c.shader_sky_values.value;
            g_values_seen = g_values;
        }
    }

    void reset_params( )
    {
        const auto* p = selected( );
        if ( !p ) return;
        for ( std::size_t i = 0; i < p->params.size( ); ++i ) g_values[ i ] = p->params[ i ].def;
        sync_params( );
    }

    std::uint64_t packs_revision( ) { return g_revision; }

    std::wstring user_folder( )
    {
        static std::wstring dir{};
        if ( dir.empty( ) )
        {
            wchar_t app[ MAX_PATH ]{};
            const auto n = GetEnvironmentVariableW( L"APPDATA", app, MAX_PATH );
            if ( n == 0 || n >= MAX_PATH ) return {};
            const std::wstring base = std::wstring{ app } + L"\\amphs.club";
            CreateDirectoryW( base.c_str( ), nullptr );
            dir = base + L"\\sky";
            CreateDirectoryW( dir.c_str( ), nullptr );
        }
        return dir;
    }

    void open_user_folder( )
    {
        const auto dir = user_folder( );
        if ( !dir.empty( ) ) ShellExecuteW( nullptr, L"open", dir.c_str( ), nullptr, nullptr, SW_SHOWNORMAL );
    }

    void set_status( std::string text, bool error )
    {
        g_status = std::move( text );
        g_status_error = error;
    }

    const std::string& status( ) { return g_status; }
    bool status_is_error( ) { return g_status_error; }

} // namespace features::world::sky_shader
