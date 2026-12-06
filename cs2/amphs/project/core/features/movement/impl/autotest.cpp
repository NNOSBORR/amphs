#include <pch/pch.hpp>

// Whole file is AMPHS_AUTOTEST only: in the ship build this translation unit
// is empty (no code, no strings). See autotest.hpp.
#ifdef AMPHS_AUTOTEST

#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <core/systems/systems.hpp>
#include <core/features/features.hpp>
#include <core/settings.hpp>
#include <core/rendering/rendering.hpp>
#include <protection/game_addresses.hpp>
#include "../contact_probe.hpp"
#include "../pixel_surf_spots.hpp"
#include "../autotest.hpp"

namespace features::movement::autotest {

    namespace {

        using clock_type = std::chrono::steady_clock;

        // ------------------------------------------------------------ setup
        // Listen server for the test: no bots, no rounds ending, no fall damage.
        constexpr const char* k_server_setup =
            "sv_cheats 1;bot_kick;bot_quota 0;mp_warmup_end;mp_freezetime 0;mp_roundtime 60;"
            "mp_roundtime_defuse 60;mp_ignore_round_win_conditions 1;mp_respawn_on_death_ct 1;"
            "mp_respawn_on_death_t 1;sv_falldamage_scale 0;mp_autokick 0";

        constexpr int k_settle_ticks = 96;
        constexpr int k_scan_ticks = 192;
        constexpr int k_observe_ticks = 320;
        constexpr int k_hang_success = 16;   // ticks holding height in the air
        constexpr int k_ignore_first = 6;    // free fall from rest is slow for ~5 ticks
        constexpr float k_lip_above = 20.f;  // start: hull feet this far above the lip

        enum class mode : int { control, pixel, texture, count };
        constexpr const char* k_mode_names[] = { "control", "pixel_surf", "texture_bug" };

        enum class phase
        {
            idle, setup, wait_alive,                 // on_frame
            settle, go_base, wait_base, scan,        // on_create_move
            prepare_trial, wait_rest, teleport, wait_teleport, observe,
            finish, done
        };

        struct candidate
        {
            math::vector3 start{};
            math::vector3 normal{};
            float lip{};
        };

        struct trial
        {
            int base{}, cand{};
            mode m{};
            math::vector3 start{};
            float lip{};
            int ticks{}, hang_max{}, hang_total{}, active{}, confirmed{}, planned{};
            float min_z_rel{ 1e9f }, end_z_rel{}, start_speed{}, end_speed{};
            const char* end{ "?" };
        };

        // Saved user toggles, restored when the run ends.
        struct saved_setting
        {
            xui::setting* s{};
            bool value{}, armed{}, active{};
            int key{};
        };

        struct run_state
        {
            std::atomic<phase> ph{ phase::idle };
            bool quit{};
            int max_candidates{ 12 };
            std::vector<math::vector3> bases{};   // [0] = spawn, filled at settle
            int base_index{};
            float setpos_dz{};                     // measured setpos -> origin offset
            bool dz_calibrated{};

            clock_type::time_point next_check{}, next_join{}, started{}, quit_at{}, next_map{};
            int join_attempts{};

            int ticks{};                           // ticks in the current phase
            int rest_ticks{};
            std::vector<candidate> cands{};
            int cand_index{};
            int mode_index{};
            math::vector3 target{};
            float prev_z{};
            int hang_run{};
            trial cur{};
            std::vector<trial> results{};
            std::vector<saved_setting> saved{};
            std::string error{};
            std::string map{};
        };

        run_state g{};

        std::wstring temp_path( const wchar_t* name )
        {
            wchar_t dir[ MAX_PATH ]{};
            const auto n = GetTempPathW( MAX_PATH, dir );
            if ( n == 0 || n >= MAX_PATH ) return {};
            return std::wstring( dir ) + name;
        }

        void exec( const char* command )
        {
            if ( const auto fn = PATTERN( patterns::engine_client_cmd ) )
                memory::call<void>( fn, addresses::globals::source2engine_to_client, 0, command, 0x7ffef001 );
        }

        void execf( const char* format, float a, float b, float c, float d )
        {
            char buffer[ 192 ]{};
            _snprintf_s( buffer, sizeof( buffer ), _TRUNCATE, format, a, b, c, d );
            exec( buffer );
        }

        // ------------------------------------------------------- go file
        // "map <name>" line, read without consuming the file: issued from the
        // main menu so the normal loader flow (launch + inject) is enough.
        std::string peek_map( )
        {
            const auto path = temp_path( L"amphs_autotest.go" );
            if ( path.empty( ) ) return {};
            const auto handle = CreateFileW( path.c_str( ), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr );
            if ( handle == INVALID_HANDLE_VALUE ) return {};
            char text[ 4096 ]{};
            DWORD read{};
            ReadFile( handle, text, sizeof( text ) - 1, &read, nullptr );
            CloseHandle( handle );
            char name[ 64 ]{};
            const char* at = strstr( text, "map " );
            if ( !at || sscanf_s( at, "map %63s", name, static_cast< unsigned >( sizeof( name ) ) ) != 1 ) return {};
            for ( const char* c = name; *c; ++c )
                if ( !isalnum( static_cast< unsigned char >( *c ) ) && *c != '_' ) return {};
            return name;
        }

        bool read_go_file( )
        {
            const auto path = temp_path( L"amphs_autotest.go" );
            if ( path.empty( ) ) return false;
            const auto handle = CreateFileW( path.c_str( ), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr );
            if ( handle == INVALID_HANDLE_VALUE ) return false;
            char text[ 4096 ]{};
            DWORD read{};
            ReadFile( handle, text, sizeof( text ) - 1, &read, nullptr );
            CloseHandle( handle );
            DeleteFileW( path.c_str( ) );

            g.quit = false;
            g.max_candidates = 12;
            g.bases.clear( );
            std::string_view all{ text, read };
            while ( !all.empty( ) )
            {
                const auto eol = all.find_first_of( "\r\n" );
                const std::string line{ all.substr( 0, eol ) };
                all = eol == std::string_view::npos ? std::string_view{} : all.substr( eol + 1 );
                float x{}, y{}, z{};
                int n{};
                if ( line == "quit" ) g.quit = true;
                else if ( sscanf_s( line.c_str( ), "max %d", &n ) == 1 ) g.max_candidates = std::clamp( n, 1, 64 );
                else if ( sscanf_s( line.c_str( ), "base %f %f %f", &x, &y, &z ) == 3 ) g.bases.push_back( { x, y, z } );
            }
            return true;
        }

        // ------------------------------------------------- user toggles
        void save_and_clear( xui::setting& s )
        {
            g.saved.push_back( { &s, s.value, s.armed, s.bind.active, s.bind.key } );
            s.value = s.armed = s.bind.active = false;
            s.bind.key = 0;   // no key can turn it back on during the run
        }

        void isolate_movement( )
        {
            if ( !g.saved.empty( ) ) return;
            auto& mov = settings::g_movement;
            for ( auto* s : { &mov.pixel_surf, &mov.texture_bug, &mov.bhop, &mov.jumpbug, &mov.fastladder, &mov.edgejump,
                      &mov.edgestop, &mov.edgebug, &mov.slowwalk, &mov.m_test_strafer.enabled, &mov.m_blockbot.enabled } )
                save_and_clear( *s );
        }

        void restore_movement( )
        {
            for ( const auto& s : g.saved )
            {
                s.s->value = s.value;
                s.s->armed = s.armed;
                s.s->bind.active = s.active;
                s.s->bind.key = s.key;
            }
            g.saved.clear( );
        }

        void set_mode( mode m )
        {
            auto& mov = settings::g_movement;
            mov.pixel_surf.value = mov.pixel_surf.armed = m == mode::pixel;
            mov.texture_bug.value = mov.texture_bug.armed = mov.texture_bug.bind.active = m == mode::texture;
        }

        // ------------------------------------------------------- output
        void append( std::string& out, const char* format, ... )
        {
            char buffer[ 1024 ]{};
            va_list args;
            va_start( args, format );
            _vsnprintf_s( buffer, sizeof( buffer ), _TRUNCATE, format, args );
            va_end( args );
            out += buffer;
        }

        void write_results( )
        {
            std::string out;
            append( out, "{\n  \"map\": \"%s\",\n  \"error\": \"%s\",\n  \"setpos_dz\": %.2f,\n  \"seconds\": %.1f,\n",
                g.map.c_str( ), g.error.c_str( ), g.setpos_dz,
                std::chrono::duration<float>( clock_type::now( ) - g.started ).count( ) );
            append( out, "  \"criteria\": \"hang = airborne with |dz| < 0.25 per tick after tick %d; success = hang_max >= %d\",\n",
                k_ignore_first, k_hang_success );

            // Per-mode summary.
            out += "  \"summary\": {";
            for ( int m = 0; m < static_cast< int >( mode::count ); ++m )
            {
                int total = 0, ok = 0, active = 0;
                for ( const auto& r : g.results )
                {
                    if ( static_cast< int >( r.m ) != m ) continue;
                    ++total;
                    ok += r.hang_max >= k_hang_success ? 1 : 0;
                    active += r.active > 0 ? 1 : 0;
                }
                append( out, "%s\"%s\": {\"trials\": %d, \"held\": %d, \"feature_active\": %d}", m ? ", " : " ",
                    k_mode_names[ m ], total, ok, active );
            }
            out += " },\n  \"trials\": [\n";
            for ( std::size_t i = 0; i < g.results.size( ); ++i )
            {
                const auto& r = g.results[ i ];
                append( out,
                    "    {\"base\": %d, \"cand\": %d, \"mode\": \"%s\", \"start\": [%.1f, %.1f, %.1f], \"lip\": %.2f,"
                    " \"held\": %s, \"hang_max\": %d, \"hang_total\": %d, \"ticks\": %d, \"active\": %d, \"confirmed\": %d,"
                    " \"planned\": %d, \"min_z_rel\": %.2f, \"end_z_rel\": %.2f, \"start_speed\": %.2f, \"end_speed\": %.2f,"
                    " \"end\": \"%s\"}%s\n",
                    r.base, r.cand, k_mode_names[ static_cast< int >( r.m ) ], r.start.x, r.start.y, r.start.z, r.lip,
                    r.hang_max >= k_hang_success ? "true" : "false", r.hang_max, r.hang_total, r.ticks, r.active,
                    r.confirmed, r.planned, r.min_z_rel, r.end_z_rel, r.start_speed, r.end_speed, r.end,
                    i + 1 < g.results.size( ) ? "," : "" );
            }
            out += "  ]\n}\n";

            const auto path = temp_path( L"amphs_autotest.json" );
            if ( path.empty( ) ) return;
            const auto handle = CreateFileW( path.c_str( ), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                FILE_ATTRIBUTE_NORMAL, nullptr );
            if ( handle == INVALID_HANDLE_VALUE ) return;
            DWORD written{};
            WriteFile( handle, out.data( ), static_cast< DWORD >( out.size( ) ), &written, nullptr );
            CloseHandle( handle );
        }

        void finish( const char* error )
        {
            if ( error ) g.error = error;
            restore_movement( );
            write_results( );
            diag::writef( diag::level::info, "[autotest] finished: %zu trials, error='%s'", g.results.size( ), g.error.c_str( ) );
            g.quit_at = clock_type::now( ) + std::chrono::seconds( 2 );
            g.ph = phase::done;
        }

        // ---------------------------------------------------- geometry
        // Lip of the wall behind a scanner face: the highest hull-feet height
        // where the hull, 1 unit off the face, still hits the wall moving in.
        std::optional<candidate> make_candidate( const detail::contact_probe& probe, const detail::surf_spot& face )
        {
            const float flat = std::hypot( face.normal.x, face.normal.y );
            if ( !std::isfinite( flat ) || flat < .9f || std::fabs( face.normal.z ) > .1f ) return {};
            const math::vector3 n{ face.normal.x / flat, face.normal.y / flat, 0.f };
            const math::vector3 base{ face.contact.x + n.x, face.contact.y + n.y, face.contact.z };
            const auto hits_wall = [ & ]( float z ) {
                const math::vector3 from{ base.x, base.y, z };
                const math::vector3 to{ base.x - n.x * 4.f, base.y - n.y * 4.f, z };
                const auto hit = probe.trace( from, to );
                return !hit.all_solid && std::isfinite( hit.fraction ) && hit.fraction < 1.f
                    && hit.normal.x * n.x + hit.normal.y * n.y > .9f;
            };
            const auto free_at = [ & ]( float z ) {
                const math::vector3 at{ base.x, base.y, z };
                const auto hit = probe.trace( at + math::vector3{ 0.f, 0.f, 2.f }, at );
                return !hit.all_solid && std::isfinite( hit.fraction ) && hit.fraction >= 1.f;
            };
            float lo = face.contact.z, hi = face.contact.z + 320.f;
            if ( !hits_wall( lo ) || hits_wall( hi ) ) return {};
            for ( int i = 0; i < 14; ++i )
            {
                const float mid = ( lo + hi ) * .5f;
                ( hits_wall( mid ) ? lo : hi ) = mid;
            }
            const float lip = lo;
            const math::vector3 start{ base.x, base.y, lip + k_lip_above };
            if ( !free_at( start.z ) || !free_at( lip + 1.f ) ) return {};
            return candidate{ start, n, lip };
        }

        void build_candidates( const detail::contact_probe& probe )
        {
            g.cands.clear( );
            const auto& spots = pixel_surf_spots::entry_spots( );
            const auto consider = [ & ]( const detail::surf_spot& s ) {
                if ( static_cast< int >( g.cands.size( ) ) >= g.max_candidates ) return;
                const auto c = make_candidate( probe, s );
                if ( !c ) return;
                for ( const auto& o : g.cands )
                    if ( std::hypot( o.start.x - c->start.x, o.start.y - c->start.y ) < 24.f && std::fabs( o.lip - c->lip ) < 8.f )
                        return;
                g.cands.push_back( *c );
            };
            for ( int i = 0; i < std::min( spots.face_count, detail::surf_face_capacity ); ++i ) consider( spots.faces[ i ] );
            for ( int i = 0; i < std::min( spots.count, detail::surf_spot_capacity ); ++i ) consider( spots.items[ i ] );
            diag::writef( diag::level::info, "[autotest] base %d: faces=%d spots=%d candidates=%zu", g.base_index,
                spots.face_count, spots.count, g.cands.size( ) );
        }

        float yaw_into( const math::vector3& n )
        {
            return std::atan2( -n.y, -n.x ) * ( 180.f / std::numbers::pi_v<float> );
        }

        void enter( phase p )
        {
            g.ph = p;
            g.ticks = 0;
        }

        void next_trial( )
        {
            if ( ++g.mode_index >= static_cast< int >( mode::count ) )
            {
                g.mode_index = 0;
                ++g.cand_index;
            }
            if ( g.cand_index >= static_cast< int >( g.cands.size( ) ) )
            {
                g.cand_index = g.mode_index = 0;
                if ( ++g.base_index >= static_cast< int >( g.bases.size( ) ) )
                {
                    enter( phase::finish );
                    return;
                }
                enter( phase::go_base );
                return;
            }
            enter( phase::prepare_trial );
        }

    } // namespace

    void on_frame( )
    {
        const auto now = clock_type::now( );
        const auto local = systems::g_local.get( );
        switch ( g.ph.load( ) )
        {
        case phase::idle:
            if ( now < g.next_check ) return;
            g.next_check = now + std::chrono::seconds( 1 );
            if ( !local.controller )                  // main menu / loading
            {
                if ( now < g.next_map ) return;
                g.next_map = now + std::chrono::seconds( 45 );
                if ( const auto map = peek_map( ); !map.empty( ) )
                {
                    diag::writef( diag::level::info, "[autotest] loading map %s", map.c_str( ) );
                    exec( ( "map " + map ).c_str( ) );
                }
                return;
            }
            if ( !read_go_file( ) ) return;
            g.results.clear( );
            g.cands.clear( );
            g.error.clear( );
            g.saved.clear( );
            g.base_index = g.cand_index = g.mode_index = 0;
            g.dz_calibrated = false;
            g.setpos_dz = 0.f;
            g.join_attempts = 0;
            g.started = now;
            g.map = rendering::g_widgets.s_map_name;
            diag::writef( diag::level::info, "[autotest] armed on map '%s' (max=%d bases=%zu quit=%d)", g.map.c_str( ),
                g.max_candidates, g.bases.size( ), g.quit ? 1 : 0 );
            g.ph = phase::setup;
            return;

        case phase::setup:
            exec( k_server_setup );
            g.next_join = now + std::chrono::seconds( 2 );
            g.ph = phase::wait_alive;
            return;

        case phase::wait_alive:
            if ( local.is_alive && local.pawn )
            {
                enter( phase::settle );
                return;
            }
            if ( now < g.next_join ) return;
            if ( ++g.join_attempts > 20 )
            {
                finish( "never spawned (jointeam failed)" );
                return;
            }
            exec( g.join_attempts % 2 ? "jointeam 3 1" : "jointeam 2 1" );
            g.next_join = now + std::chrono::seconds( 3 );
            return;

        case phase::done:
            if ( g.quit && g.quit_at.time_since_epoch( ).count( ) && now >= g.quit_at )
            {
                g.quit_at = {};
                exec( "quit" );
            }
            return;

        default:
            return;
        }
    }

    void on_create_move( systems::input::usercmd* cmd )
    {
        const auto ph = g.ph.load( );
        if ( ph == phase::idle || ph == phase::setup || ph == phase::wait_alive || ph == phase::done ) return;
        (void)cmd;

        const auto local = systems::g_local.get( );
        if ( !local.pawn || !local.is_alive ) return;
        const auto& st = systems::g_prediction.pre( );
        const auto& origin = st.networked_origin;
        const auto& vel = st.networked_velocity;
        const bool on_ground = ( st.flags & cstypes::entity_flags::on_ground ) != 0;
        const float speed = std::hypot( vel.x, vel.y, vel.z );
        ++g.ticks;

        switch ( ph )
        {
        case phase::settle:
            isolate_movement( );
            if ( !on_ground || speed > 2.f ) { g.ticks = 0; return; }
            if ( g.ticks < k_settle_ticks ) return;
            g.bases.insert( g.bases.begin( ), origin );   // spawn = base 0
            g.base_index = 0;
            enter( phase::go_base );
            return;

        case phase::go_base:
        {
            const auto& b = g.bases[ g.base_index ];
            g.target = b;
            execf( "setpos %.2f %.2f %.2f;setang 0 %.1f 0", b.x, b.y, b.z - g.setpos_dz, 0.f );
            enter( phase::wait_base );
            return;
        }

        case phase::wait_base:
            if ( !g.dz_calibrated && std::hypot( origin.x - g.target.x, origin.y - g.target.y ) < 2.f )
            {
                // setpos may place the eye, not the feet: measure once at the
                // first tick on the target and compensate afterwards.
                g.setpos_dz = origin.z - g.target.z;
                if ( std::fabs( g.setpos_dz ) < 1.f ) g.setpos_dz = 0.f;
                g.dz_calibrated = true;
                diag::writef( diag::level::info, "[autotest] setpos dz=%.2f", g.setpos_dz );
            }
            if ( g.ticks > 256 ) { finish( "base teleport never settled" ); return; }
            if ( !on_ground || speed > 2.f || std::hypot( origin.x - g.target.x, origin.y - g.target.y ) > 8.f ) return;
            if ( g.ticks < 48 ) return;
            set_mode( mode::pixel );   // the wall scanner runs only with a surf toggle on
            enter( phase::scan );
            return;

        case phase::scan:
        {
            if ( g.ticks < k_scan_ticks ) return;
            set_mode( mode::control );
            const auto probe = detail::make_contact_probe( local.pawn );
            if ( !probe ) { finish( "contact probe unavailable" ); return; }
            build_candidates( *probe );
            g.cand_index = g.mode_index = 0;
            if ( g.cands.empty( ) )
            {
                g.cand_index = 0;
                g.mode_index = static_cast< int >( mode::count ) - 1;
                next_trial( );   // jumps to the next base or finishes
                return;
            }
            enter( phase::prepare_trial );
            return;
        }

        case phase::prepare_trial:
        {
            // From rest on the base so the drop starts with no velocity.
            set_mode( mode::control );
            const auto& b = g.bases[ g.base_index ];
            g.target = b;
            execf( "setpos %.2f %.2f %.2f;setang 0 %.1f 0", b.x, b.y, b.z - g.setpos_dz, 0.f );
            g.rest_ticks = 0;
            enter( phase::wait_rest );
            return;
        }

        case phase::wait_rest:
            if ( g.ticks > 256 ) { finish( "could not return to base" ); return; }
            if ( on_ground && speed < 2.f && std::hypot( origin.x - g.target.x, origin.y - g.target.y ) < 8.f ) ++g.rest_ticks;
            else g.rest_ticks = 0;
            if ( g.rest_ticks >= 8 ) enter( phase::teleport );
            return;

        case phase::teleport:
        {
            const auto& c = g.cands[ g.cand_index ];
            const auto m = static_cast< mode >( g.mode_index );
            set_mode( m );
            g.target = c.start;
            g.cur = {};
            g.cur.base = g.base_index;
            g.cur.cand = g.cand_index;
            g.cur.m = m;
            g.cur.start = c.start;
            g.cur.lip = c.lip;
            execf( "setpos %.3f %.3f %.3f;setang 5 %.2f 0", c.start.x, c.start.y, c.start.z - g.setpos_dz, yaw_into( c.normal ) );
            enter( phase::wait_teleport );
            return;
        }

        case phase::wait_teleport:
            if ( std::hypot( origin.x - g.target.x, origin.y - g.target.y ) < 2.f
                && std::fabs( origin.z - g.target.z ) < 8.f )
            {
                g.prev_z = origin.z;
                g.hang_run = 0;
                g.cur.start_speed = speed;
                enter( phase::observe );
                return;
            }
            if ( g.ticks > 64 )
            {
                g.cur.end = "teleport-failed";
                g.results.push_back( g.cur );
                next_trial( );
            }
            return;

        case phase::observe:
        {
            auto& r = g.cur;
            const auto& c = g.cands[ g.cand_index ];
            ++r.ticks;
            const float dz = origin.z - g.prev_z;
            g.prev_z = origin.z;
            if ( r.ticks > k_ignore_first && !on_ground && std::fabs( dz ) < .25f ) { ++g.hang_run; ++r.hang_total; }
            else g.hang_run = 0;
            r.hang_max = std::max( r.hang_max, g.hang_run );
            r.active += g_pixel_surf.active_this_tick( ) ? 1 : 0;
            r.confirmed += g_pixel_surf.contact_confirmed( ) ? 1 : 0;
            r.planned += g_pixel_surf.route_planned( ) ? 1 : 0;
            r.min_z_rel = std::min( r.min_z_rel, origin.z - c.lip );

            const char* end = nullptr;
            if ( on_ground ) end = "landed";
            else if ( origin.z < c.lip - 160.f ) end = "fell";
            else if ( r.ticks >= k_observe_ticks ) end = "timeout";
            if ( !end ) return;

            r.end = end;
            r.end_z_rel = origin.z - c.lip;
            r.end_speed = speed;
            g.results.push_back( r );
            diag::writef( diag::level::info,
                "[autotest] base=%d cand=%d mode=%s lip=%.2f held=%d hang_max=%d hang_total=%d ticks=%d active=%d"
                " confirmed=%d planned=%d min_z_rel=%.2f end=%s",
                r.base, r.cand, k_mode_names[ static_cast< int >( r.m ) ], r.lip, r.hang_max >= k_hang_success ? 1 : 0,
                r.hang_max, r.hang_total, r.ticks, r.active, r.confirmed, r.planned, r.min_z_rel, r.end );
            write_results( );   // partial results survive a crash
            next_trial( );
            return;
        }

        case phase::finish:
            finish( nullptr );
            return;

        default:
            return;
        }
    }

} // namespace features::movement::autotest

#endif // AMPHS_AUTOTEST
