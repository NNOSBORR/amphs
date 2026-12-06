#pragma once
// Pixel surf hover telemetry: "[surf trace]" / "[surf trace end]" lines in
// %TEMP%\amphs_init.log (tests/PIXEL_SURF_PHYSICS_RE.md, section 5 "o que fica
// em aberto"). TELEMETRY ONLY: never writes to the command or the pawn.
//
// Runs from a guard declared first in pixel_surf::on_create_move, so it is
// destroyed last and sees the command exactly as the pixel surf left it (later
// producers in create_move - strafers, bhop - may still change it).
//
// The state logged on command N is pre(): the predicted pawn AFTER command
// N-1. btn/fm/lm/yaw/drive are the input of command N (the move FROM that
// state); dn/b0 are traces from that state.
//
// Cost: only airborne with a known wall normal (pixel surf's own 5 u scan,
// its target normal, or the episode's wall): 1 hull trace to measure the gap.
// Inside an episode: 3 hull traces per tick (gap, down 1/16, bump-0 replica).
// Lines are buffered per episode and written a few per command after it ends.
// Create-move thread only; plain namespace state, no TLS, no exceptions.
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <utilities/diag.hpp>

namespace features::movement::detail {

    // Filled by the pixel surf body (plain assignments, no control effect).
    struct surf_trace_frame
    {
        systems::input::usercmd* cmd{};
        char path{ '-' };           // h = hold v24 drove, u = hunt commit, e = entry, w = wall jump (ground), - = none
        bool wall_valid{};          // the hold's 5 u scan at the pawn (find_texture_slide) found a wall
        math::vector3 wall{};
        float magic{ std::numeric_limits<float>::quiet_NaN( ) };
    };

    namespace surf_trace {
        inline constexpr float nan = std::numeric_limits<float>::quiet_NaN( );
        inline constexpr int capacity = 256;        // ticks per episode (hover seen up to ~145)
        inline constexpr int preroll = 6;           // cheap ticks before the episode (the jump)
        inline constexpr int drain_per_tick = 12;   // lines written per command while dumping
        inline constexpr int quiet_end = 3;         // non-qualifying airborne ticks that end an episode
        inline constexpr float near_gap = 2.f;      // u to the wall plane
        inline constexpr float band_lo = -8.3f, band_hi = -5.6f;
        inline constexpr float slip_lo = -6.30f, slip_hi = -6.15f;
        inline constexpr float gap_back = .5f, gap_reach = 2.5f;
        inline constexpr float skin = 1.f / 32.f;
        inline constexpr float down_depth = 1.f / 16.f;
        inline constexpr int window_seconds = 60, window_max = 6, window_plain = 2;
        // Server offset from the RE (server.dll schema). Used only if the
        // client schema lookup fails, and labelled "raw" in the log.
        inline constexpr int raw_jump_error_offset = 0x6B4;

        struct hit
        {
            float fraction{};
            math::vector3 normal{}, position{};
            std::uint8_t solid{};
            bool valid{};
        };

        struct record
        {
            std::int64_t command{};
            char kind{};                // p = preroll (no traces), t = traced, l = landing tick
            char path{};
            bool drove{}, wall_valid{};
            std::uint8_t move_type{};
            std::uint8_t ducked{};      // 2 = unknown (set by fresh())
            std::uint8_t apex{};
            std::uint32_t flags{};
            std::uint64_t buttons{};
            math::vector3 origin{}, velocity{}, abs_velocity{}, wall{};
            // Zero defaults keep the buffers in .bss (no 100+ KB of NaN in
            // .data); fresh() marks the "unknown" fields.
            float err{}, height_at_jump{}, surf_ticks{}, duck_amount{};
            float fmove{}, lmove{}, yaw{}, magic{};
            float wish_dot{}, wish_add{}, wish_inc{};
            float gap{};                // f*L - back: how far the hull moves toward the wall before the trace stops
            float b0_end_z{}, b0_err{};
            math::vector3 b0_move{};
            hit side{}, down{}, bump{};
        };

        [[nodiscard]] inline record fresh( )
        {
            record r{};
            r.path = '-';
            r.ducked = r.apex = 2;
            r.err = r.height_at_jump = r.surf_ticks = r.duck_amount = nan;
            r.fmove = r.lmove = r.yaw = r.magic = nan;
            r.wish_dot = r.wish_add = r.wish_inc = nan;
            r.gap = r.b0_end_z = r.b0_err = nan;
            r.b0_move = { nan, nan, nan };
            return r;
        }

        struct episode
        {
            unsigned id{};
            int count{}, pre{};
            std::array<record, capacity> ticks{};
            const char* reason{};       // nullptr keeps the whole state zero-initialized (.bss)
            unsigned dropped{}, suppressed{};
            int err_offset{};
            bool err_raw{};
        };

        struct state
        {
            // recording
            bool active{};
            std::uintptr_t pawn{};
            std::int64_t last_command{};
            int quiet{};
            bool wall_valid{};
            math::vector3 wall{};
            episode rec{};
            std::array<record, preroll> ring{};
            int ring_count{}, ring_at{};
            unsigned next_id{};
            // dumping
            bool dumping{};
            int dump_at{};
            episode dump{};
            unsigned dropped{}, suppressed{};
            // rate limit
            std::chrono::steady_clock::time_point window{};
            int window_count{}, window_plain_count{};
        };

        inline state g{};

        [[nodiscard]] inline bool finite3( const math::vector3& v )
        {
            return std::isfinite( v.x ) && std::isfinite( v.y ) && std::isfinite( v.z );
        }

        [[nodiscard]] inline hit sample( const systems::tracing::result& r )
        {
            hit h{};
            h.fraction = r.fraction;
            h.normal = r.normal;
            h.position = r.position;
            h.solid = r.all_solid;
            h.valid = true;
            return h;
        }

        [[nodiscard]] inline bool in_slip( float vz ) { return vz >= slip_lo && vz <= slip_hi; }

        // Bump 0 of TryPlayerMove at the end of a hold: fraction 0 and n = +z.
        [[nodiscard]] inline bool phantom_floor( const hit& h )
        {
            return h.valid && !h.solid && h.fraction == 0.f && h.normal.z > .999f;
        }

        inline void format_hit( char* out, std::size_t size, const hit& h, bool with_position )
        {
            if ( !h.valid ) { _snprintf_s( out, size, _TRUNCATE, "-" ); return; }
            if ( with_position )
                _snprintf_s( out, size, _TRUNCATE, "(f=%.7f,n=(%.5f,%.5f,%.5f),ss=%u,p=(%.6f,%.6f,%.6f))",
                    h.fraction, h.normal.x, h.normal.y, h.normal.z, static_cast<unsigned>( h.solid ),
                    h.position.x, h.position.y, h.position.z );
            else
                _snprintf_s( out, size, _TRUNCATE, "(f=%.7f,n=(%.5f,%.5f,%.5f),ss=%u)",
                    h.fraction, h.normal.x, h.normal.y, h.normal.z, static_cast<unsigned>( h.solid ) );
        }

        inline void write_record( const episode& e, int index )
        {
            const auto& r = e.ticks[ static_cast<std::size_t>( index ) ];
            const record* previous = index > 0 ? &e.ticks[ static_cast<std::size_t>( index - 1 ) ] : nullptr;
            const double z = r.origin.z;
            const double z64 = z - std::floor( z * 64.0 ) / 64.0;
            const double z32 = z - std::floor( z * 32.0 ) / 32.0;
            const double dz64 = previous && r.command - previous->command == 1
                ? ( z - static_cast<double>( previous->origin.z ) ) * 64.0 : std::nan( "" );
            char buttons[ 8 ]{};
            {
                const auto b = r.buttons;
                buttons[ 0 ] = ( b & cstypes::command_buttons::in_jump ) ? 'J' : '.';
                buttons[ 1 ] = ( b & cstypes::command_buttons::in_duck ) ? 'C' : '.';
                buttons[ 2 ] = ( b & cstypes::command_buttons::in_forward ) ? 'W' : '.';
                buttons[ 3 ] = ( b & cstypes::command_buttons::in_moveleft ) ? 'A' : '.';
                buttons[ 4 ] = ( b & cstypes::command_buttons::in_back ) ? 'S' : '.';
                buttons[ 5 ] = ( b & cstypes::command_buttons::in_moveright ) ? 'D' : '.';
            }
            char abs_text[ 96 ]{ "=" };
            {
                const auto d = r.abs_velocity - r.velocity;
                if ( !( std::fabs( d.x ) <= 1e-6f && std::fabs( d.y ) <= 1e-6f && std::fabs( d.z ) <= 1e-6f ) )
                    _snprintf_s( abs_text, sizeof( abs_text ), _TRUNCATE, "(%.6f,%.6f,%.6f)",
                        r.abs_velocity.x, r.abs_velocity.y, r.abs_velocity.z );
            }
            char side[ 160 ]{}, down[ 160 ]{}, bump[ 200 ]{};
            format_hit( side, sizeof( side ), r.side, true );
            format_hit( down, sizeof( down ), r.down, true );
            format_hit( bump, sizeof( bump ), r.bump, true );
            const bool ground = ( r.flags & cstypes::entity_flags::on_ground ) != 0;
            const bool ducking_flag = ( r.flags & cstypes::entity_flags::ducking ) != 0;
            diag::writef( diag::level::info,
                "[surf trace] ep=%u i=%d cmd=%lld k=%c gnd=%d mt=%u duck=(fl=%d,b=%d,amt=%.3f)"
                " o=(%.6f,%.6f,%.6f) v=(%.6f,%.6f,%.6f) vxy=%.6f vabs=%s dz64=%.6f"
                " zmod64=%.6f zmod32=%.6f err%s=%.7f apex=%d hjs=%.6f surf_ticks=%.1f"
                " in=(btn=%s,fm=%.3f,lm=%.3f,yaw=%.4f,drive=%c%c,magic=%.4f,dot=%.4f,add=%.4f,inc=%.4f)"
                " wall=%c(%.5f,%.5f,%.5f) gap=%.6f gap_plane=%.6f side=%s dn=%s"
                " b0=(move=(%.4f,%.4f,%.4f),end_z=%.6f,err1=%.7f,hit=%s,phantom=%d)",
                e.id, index - e.pre, static_cast<long long>( r.command ), r.kind, ground ? 1 : 0,
                static_cast<unsigned>( r.move_type ), ducking_flag ? 1 : 0, static_cast<int>( r.ducked ) == 2 ? -1 : r.ducked,
                r.duck_amount,
                r.origin.x, r.origin.y, r.origin.z, r.velocity.x, r.velocity.y, r.velocity.z,
                std::hypot( r.velocity.x, r.velocity.y ), abs_text, dz64,
                z64, z32, e.err_raw ? "_raw" : "", r.err, static_cast<int>( r.apex ) == 2 ? -1 : r.apex, r.height_at_jump,
                r.surf_ticks,
                buttons, r.fmove, r.lmove, r.yaw, r.path, r.drove ? '!' : '_', r.magic, r.wish_dot, r.wish_add, r.wish_inc,
                r.wall_valid ? 'y' : 'n', r.wall.x, r.wall.y, r.wall.z,
                r.gap, std::isfinite( r.gap ) ? r.gap + skin : nan, side, down,
                r.b0_move.x, r.b0_move.y, r.b0_move.z, r.b0_end_z, r.b0_err, bump, phantom_floor( r.bump ) ? 1 : 0 );
        }

        inline void write_end( const episode& e )
        {
            int ticks = 0, slip = 0, slip_run = 0, slip_run_max = 0, hold = 0, drove = 0, phantom = 0, near_wall = 0, band = 0;
            float start_vz = nan, jump_vz = nan, min_gap = nan;
            for ( int i = 0; i < e.count; ++i )
            {
                const auto& r = e.ticks[ static_cast<std::size_t>( i ) ];
                // Jump: the first airborne preroll tick right after a grounded one.
                if ( i > 0 && !std::isfinite( jump_vz ) && !( r.flags & cstypes::entity_flags::on_ground )
                    && ( e.ticks[ static_cast<std::size_t>( i - 1 ) ].flags & cstypes::entity_flags::on_ground ) )
                    jump_vz = r.velocity.z;
                if ( i < e.pre ) continue;
                ++ticks;
                if ( !std::isfinite( start_vz ) ) start_vz = r.velocity.z;
                if ( in_slip( r.velocity.z ) ) { ++slip; slip_run_max = std::max( slip_run_max, ++slip_run ); }
                else slip_run = 0;
                band += r.velocity.z >= band_lo && r.velocity.z <= band_hi ? 1 : 0;
                hold += r.path == 'h' ? 1 : 0;
                drove += r.drove ? 1 : 0;
                phantom += phantom_floor( r.bump ) ? 1 : 0;
                if ( std::isfinite( r.gap ) )
                {
                    near_wall += r.gap + skin <= near_gap ? 1 : 0;
                    min_gap = std::isfinite( min_gap ) ? std::min( min_gap, r.gap + skin ) : r.gap + skin;
                }
            }
            const auto first = e.count ? e.ticks[ 0 ].command : 0;
            const auto last = e.count ? e.ticks[ static_cast<std::size_t>( e.count - 1 ) ].command : 0;
            diag::writef( diag::level::info,
                "[surf trace end] ep=%u ticks=%d preroll=%d cmds=%lld..%lld start_vz=%.6f jump_vz=%.6f"
                " slip(-6.30..-6.15)=%d slip_run_max=%d band(-8.3..-5.6)=%d near=%d min_gap_plane=%.6f"
                " hold_v24=%d drove=%d phantom_b0=%d reason=%s dropped=%u suppressed=%u err_offset=0x%X%s",
                e.id, ticks, e.pre, static_cast<long long>( first ), static_cast<long long>( last ), start_vz, jump_vz,
                slip, slip_run_max, band, near_wall, min_gap, hold, drove, phantom, e.reason ? e.reason : "-", e.dropped, e.suppressed,
                static_cast<unsigned>( e.err_offset ), e.err_raw ? "(raw)" : "(schema)" );
        }

        inline void drain( )
        {
            auto& s = g;
            if ( !s.dumping ) return;
            for ( int n = 0; n < drain_per_tick && s.dump_at < s.dump.count; ++n )
                write_record( s.dump, s.dump_at++ );
            if ( s.dump_at < s.dump.count ) return;
            write_end( s.dump );
            s.dumping = false;
        }

        inline void end( const char* reason )
        {
            auto& s = g;
            if ( !s.active ) return;
            s.active = false;
            s.quiet = 0;
            s.wall_valid = false;
            s.ring_count = s.ring_at = 0;
            auto& e = s.rec;
            e.reason = reason;
            int ticks = 0, slip = 0, hold = 0;
            for ( int i = e.pre; i < e.count; ++i )
            {
                const auto& r = e.ticks[ static_cast<std::size_t>( i ) ];
                ++ticks;
                slip += in_slip( r.velocity.z ) ? 1 : 0;
                hold += r.path == 'h' ? 1 : 0;
            }
            if ( ticks < 2 ) return;    // a single grazing tick is not an episode
            bool phantom = false;
            for ( int i = e.pre; i < e.count && !phantom; ++i ) phantom = phantom_floor( e.ticks[ static_cast<std::size_t>( i ) ].bump );
            const bool interesting = slip >= 3 || hold >= 3 || phantom;
            const auto now = std::chrono::steady_clock::now( );
            if ( now - s.window >= std::chrono::seconds( window_seconds ) )
            {
                s.window = now;
                s.window_count = s.window_plain_count = 0;
            }
            if ( s.window_count >= window_max || ( !interesting && s.window_plain_count >= window_plain ) )
            {
                ++s.suppressed;
                return;
            }
            if ( s.dumping )
            {
                ++s.dropped;
                return;
            }
            ++s.window_count;
            s.window_plain_count += interesting ? 0 : 1;
            e.dropped = s.dropped;
            e.suppressed = s.suppressed;
            s.dump = e;
            s.dump_at = 0;
            s.dumping = true;
        }

        inline void push_ring( const record& r )
        {
            auto& s = g;
            s.ring[ static_cast<std::size_t>( s.ring_at ) ] = r;
            s.ring_at = ( s.ring_at + 1 ) % preroll;
            s.ring_count = std::min( s.ring_count + 1, preroll );
        }
    }

    // One call per create-move (also for a null command = reset).
    inline void surf_trace_tick( const surf_trace_frame& frame, bool drove, const math::vector3& target_normal )
    {
        namespace st = surf_trace;
        auto& s = st::g;
        st::drain( );
        if ( !frame.cmd ) { st::end( "reset" ); return; }
        if ( !settings::g_movement.pixel_surf.value && !settings::g_movement.texture_bug.value ) { st::end( "disabled" ); return; }
        const auto local = systems::g_local.get( );
        if ( !local.pawn ) { st::end( "no-pawn" ); return; }
        const auto& pre = systems::g_prediction.pre( );
        if ( !st::finite3( pre.networked_origin ) || !st::finite3( pre.networked_velocity ) ) { st::end( "invalid-state" ); return; }
        const auto command = static_cast<std::int64_t>( frame.cmd->command_number );
        // Same command built again: already recorded once.
        if ( s.pawn == local.pawn && command == s.last_command ) return;
        if ( s.active && ( s.pawn != local.pawn || command - s.last_command != 1 ) )
            st::end( s.pawn != local.pawn ? "pawn" : "command-gap" );
        if ( s.pawn != local.pawn || command - s.last_command != 1 ) s.ring_count = s.ring_at = 0;
        s.pawn = local.pawn;
        s.last_command = command;

        // ---------------------------------------------------------------- cheap state
        st::record r = st::fresh( );
        r.command = command;
        r.kind = 'p';
        r.path = frame.path;
        r.drove = drove;
        r.flags = pre.flags;
        r.origin = pre.networked_origin;
        r.velocity = pre.networked_velocity;     // m_vecVelocity of the predicted pawn
        r.abs_velocity = pre.velocity;           // m_vecAbsVelocity
        r.buttons = frame.cmd->buttons.value;
        r.magic = frame.magic;
        if ( const auto move_type = memory::safe_read<std::uint8_t>( local.pawn + SCHEMA( "C_BaseEntity", "m_nActualMoveType"_hash ) ) )
            r.move_type = *move_type;
        const auto base = frame.cmd->csgo_user_cmd.mutable_base( );
        if ( base )
        {
            r.fmove = base->forwardmove( );
            r.lmove = base->leftmove( );
            if ( const auto angles = base->viewangles( ) ) r.yaw = angles->y( );
        }
        std::uintptr_t services{};
        if ( const auto value = memory::safe_read<std::uintptr_t>( local.pawn + SCHEMA( "C_BasePlayerPawn", "m_pMovementServices"_hash ) ) )
            services = *value;
        int err_offset = SCHEMA( "CCSPlayer_MovementServices", "m_flAccumulatedJumpError"_hash );
        const bool err_raw = err_offset == 0;
        if ( err_raw ) err_offset = st::raw_jump_error_offset;
        if ( services )
        {
            const auto read_float = [ & ]( int offset ) -> float {
                if ( offset <= 0 ) return st::nan;
                const auto value = memory::safe_read<float>( services + static_cast<std::uintptr_t>( offset ) );
                return value ? *value : st::nan;
            };
            r.err = read_float( err_offset );
            r.height_at_jump = read_float( SCHEMA( "CCSPlayer_MovementServices", "m_flHeightAtJumpStart"_hash ) );
            r.surf_ticks = read_float( SCHEMA( "CCSPlayer_MovementServices", "m_flTicksSinceLastSurfingDetected"_hash ) );
            r.duck_amount = read_float( SCHEMA( "CCSPlayer_MovementServices", "m_flDuckAmount"_hash ) );
            const auto read_bool = [ & ]( int offset ) -> std::uint8_t {
                if ( offset <= 0 ) return 2;
                const auto value = memory::safe_read<std::uint8_t>( services + static_cast<std::uintptr_t>( offset ) );
                return value ? static_cast<std::uint8_t>( *value ? 1 : 0 ) : 2;
            };
            r.apex = read_bool( SCHEMA( "CCSPlayer_MovementServices", "m_bJumpApexPending"_hash ) );
            // schemas::lookup does not walk base classes: try both owners.
            const int ducked_cs = SCHEMA( "CCSPlayer_MovementServices", "m_bDucked"_hash );
            r.ducked = read_bool( ducked_cs ? ducked_cs : SCHEMA( "CPlayer_MovementServices_Humanoid", "m_bDucked"_hash ) );
        }

        const bool grounded = ( pre.flags & cstypes::entity_flags::on_ground ) != 0;
        // Unknown (failed read = 0) counts as walking; ladder/noclip/observer do not.
        const bool walking = r.move_type != cstypes::move_type::ladder && r.move_type != cstypes::move_type::noclip
            && r.move_type != cstypes::move_type::observer;
        if ( grounded || !walking )
        {
            if ( s.active )
            {
                // The landing tick closes the episode.
                if ( s.rec.count < st::capacity ) { r.kind = 'l'; s.rec.ticks[ static_cast<std::size_t>( s.rec.count++ ) ] = r; }
                st::end( grounded ? "landed" : "movetype" );
            }
            st::push_ring( r );
            return;
        }

        // ---------------------------------------------------------------- wall gap
        // Wall normal: the hold's own scan this tick, else the surf target,
        // else the wall of the running episode.
        math::vector3 wall{};
        bool wall_valid = false;
        const auto flat = [ & ]( const math::vector3& n ) {
            const float length = std::hypot( n.x, n.y );
            if ( !std::isfinite( length ) || length < .5f ) return false;
            wall = { n.x / length, n.y / length, 0.f };
            return true;
        };
        if ( frame.wall_valid ) wall_valid = flat( frame.wall );
        if ( !wall_valid && st::finite3( target_normal ) ) wall_valid = flat( target_normal );
        if ( !wall_valid && s.active && s.wall_valid ) { wall = s.wall; wall_valid = true; }
        r.wall_valid = wall_valid;
        r.wall = wall;

        const float vz = pre.networked_velocity.z;
        const bool band = vz >= st::band_lo && vz <= st::band_hi;
        const bool hold = frame.path == 'h';
        if ( !wall_valid && !band && !hold && !s.active ) { st::push_ring( r ); return; }

        const auto probe = make_contact_probe( local.pawn );
        if ( !probe ) { if ( s.active ) st::end( "probe" ); st::push_ring( r ); return; }

        bool near_wall = false;
        if ( wall_valid )
        {
            const auto start = pre.networked_origin + wall * st::gap_back;
            const auto stop = pre.networked_origin - wall * st::gap_reach;
            const auto tr = probe->trace( start, stop );
            r.side = st::sample( tr );
            if ( !tr.all_solid && std::isfinite( tr.fraction ) && tr.fraction >= 0.f && tr.fraction < 1.f )
            {
                r.gap = tr.fraction * ( st::gap_back + st::gap_reach ) - st::gap_back;
                near_wall = r.gap + st::skin <= st::near_gap;
            }
        }
        const bool qualifies = near_wall || band || hold;
        if ( !s.active )
        {
            if ( !qualifies ) { st::push_ring( r ); return; }
            // New episode: preroll (oldest first), then this tick.
            auto& e = s.rec;
            e.id = ++s.next_id;
            e.count = 0;
            e.reason = nullptr;
            e.err_offset = err_offset;
            e.err_raw = err_raw;
            for ( int i = 0; i < s.ring_count; ++i )
            {
                const int at = ( s.ring_at - s.ring_count + i + st::preroll ) % st::preroll;
                e.ticks[ static_cast<std::size_t>( e.count++ ) ] = s.ring[ static_cast<std::size_t>( at ) ];
            }
            e.pre = e.count;
            s.active = true;
            s.quiet = 0;
        }
        s.quiet = qualifies ? 0 : s.quiet + 1;
        if ( wall_valid ) { s.wall = wall; s.wall_valid = true; }

        // ---------------------------------------------------------------- floor / bump 0
        r.kind = 't';
        {
            const auto tr = probe->trace( pre.networked_origin, pre.networked_origin + math::vector3{ 0.f, 0.f, -st::down_depth } );
            r.down = st::sample( tr );
        }
        {
            // Replica of TryPlayerMove bump 0 (RE section 3/8.1): xy after the
            // first half of AirAccelerate, vz after half gravity, z quantized
            // with m_flAccumulatedJumpError on the absolute 1/64 grid. The
            // apex split (m_bJumpApexPending) is not modelled.
            constexpr float dt = 1.f / 64.f;
            float vx = pre.networked_velocity.x, vy = pre.networked_velocity.y;
            if ( std::isfinite( r.fmove ) && std::isfinite( r.lmove ) && std::isfinite( r.yaw ) && ( r.fmove != 0.f || r.lmove != 0.f ) )
            {
                const float yaw = r.yaw * ( 3.14159265358979f / 180.f );
                const float fx = std::cos( yaw ), fy = std::sin( yaw );
                const float wx = fx * r.fmove - fy * r.lmove, wy = fy * r.fmove + fx * r.lmove;
                const float length = std::hypot( wx, wy );
                const auto max_speed = memory::safe_read<float>( probe->services + SCHEMA( "CPlayer_MovementServices", "m_flMaxspeed"_hash ) );
                const auto accel_var = CONVAR( "sv_airaccelerate" );
                const auto cap_var = CONVAR( "sv_air_max_wishspeed" );
                if ( length > 1e-4f && max_speed && std::isfinite( *max_speed ) && accel_var && cap_var )
                {
                    const float dx = wx / length, dy = wy / length;
                    const float wishspeed = std::min( length, 1.f ) * *max_speed;
                    const float wishspd = std::min( wishspeed, cap_var->get<float>( ) );
                    r.wish_dot = vx * dx + vy * dy;
                    r.wish_add = wishspd - r.wish_dot;
                    const float friction = std::isfinite( pre.surface_friction ) && pre.surface_friction > 0.f ? pre.surface_friction : 1.f;
                    const float half = wishspeed * accel_var->get<float>( ) * friction * dt * .5f;
                    r.wish_inc = r.wish_add > 0.f ? std::min( half, r.wish_add ) : 0.f;
                    vx += dx * r.wish_inc;
                    vy += dy * r.wish_inc;
                }
            }
            const float vzm = pre.networked_velocity.z - probe->gravity * dt * .5f;
            r.b0_move = { vx, vy, vzm };
            const float error = std::isfinite( r.err ) ? r.err : 0.f;
            const float move = vzm * dt;
            const float a = move + error;
            const float q = ( move + 196608.f ) - 196608.f;
            const float end_z = ( ( a - q ) + ( q + 196608.f ) + pre.networked_origin.z ) - 196608.f;
            r.b0_end_z = end_z;
            r.b0_err = a - ( end_z - pre.networked_origin.z );
            const math::vector3 stop{ pre.networked_origin.x + vx * dt, pre.networked_origin.y + vy * dt, end_z };
            r.bump = st::sample( probe->trace( pre.networked_origin, stop ) );
        }
        s.rec.ticks[ static_cast<std::size_t>( s.rec.count++ ) ] = r;
        if ( s.quiet >= st::quiet_end ) st::end( "left-wall" );
        else if ( s.rec.count >= st::capacity ) st::end( "full" );
    }

    // Declared first in on_create_move: runs after every other guard.
    struct surf_trace_guard
    {
        surf_trace_frame frame{};
        const bool& drove;
        const math::vector3& target;
        ~surf_trace_guard( ) { surf_trace_tick( frame, drove, target ); }
    };
}
