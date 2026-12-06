#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <core/systems/systems.hpp>
#include <core/features/features.hpp>
#include <core/settings.hpp>
#include <core/rendering/rendering.hpp>
#include <protection/game_addresses.hpp>
#include "../contact_probe.hpp"
#include "../pixel_surf_spots.hpp"
#include "../pixel_surf_forecast.hpp"
#include "../pixel_hunt.hpp"
#include "../mesh_spots.hpp"

namespace features::movement::pixel_surf_spots {

    namespace {

        using clock_type = std::chrono::steady_clock;

        // Handed from create_move to render under g_mutex. Plain values only.
        struct snapshot
        {
            std::optional<detail::surf_spot> contact{};
            bool predicted{};
            clock_type::time_point time{};
        };
        // v31 spot finder results (separate copy: drawn without a contact).
        struct spot_marker { math::vector3 point{}; bool head{}; bool edge{}; };
        struct spot_snapshot
        {
            std::array<spot_marker, 64> spots{};
            int count{};
            clock_type::time_point time{};
        };
        spot_snapshot g_spots_published{};
        struct catch_snapshot { math::vector3 a{}, b{}; bool hanging{}; bool valid{}; clock_type::time_point time{}; };
        catch_snapshot g_catch{};

        std::mutex g_mutex{};
        snapshot g_published{};

        // Create-move thread only.
        detail::surf_spot_scan g_scan{};
        std::uintptr_t g_ground_pawn{};
        float g_ground_z{};
        bool g_have_ground{};

        // level_shutdown runs on another thread: it only raises this flag and
        // clears the published copy; the scanner is reset by its own thread.
        std::atomic_bool g_reset_requested{};

        constexpr int scan_budget = 32;


        // ------------------------------------------------ v31 spot finder
        // botox pixel_finder, on the game's own movement: the hull is placed
        // flush against a nearby face (scanner faces / Edge Bug ledge edges),
        // a little above, falling and pushing into it; where the simulation
        // pins (2 ticks, feet or head) there is a pixel / texture spot. The
        // column then continues below the catch. Create-move thread only;
        // a bounded slice per command.
        struct finder_column
        {
            math::vector3 base{};     // hull origin x/y flush with the face
            math::vector3 normal{};   // horizontal, from the face toward the hull
            float top{}, bottom{}, next{};
            bool done{}, edge{};
            int variant{};            // 0 straight in, 1/-1 sliding along the face
        };
        struct found_spot
        {
            math::vector3 origin{};   // hull origin while pinned
            math::vector3 normal{};
            bool head{}, edge{};
        };
        constexpr int finder_columns_max = 128;
        constexpr int finder_spots_max = 64;
        constexpr int finder_batch = 6;
        constexpr int finder_horizon = 48;
        constexpr float finder_budget_us = 1200.f;

        std::array<finder_column, finder_columns_max> g_columns{};
        int g_column_count{};
        int g_column_cursor{};
        math::vector3 g_columns_center{};
        clock_type::time_point g_columns_built{};
        std::array<found_spot, finder_spots_max> g_found{};
        int g_found_count{};
        std::uintptr_t g_finder_pawn{};

        struct finder_stats
        {
            unsigned commands{}, sims{}, ticks{}, moved{}, held{}, feet{}, head{}, edge_spots{}, columns_built{}, budget{};
            float us{}, us_peak{};
            clock_type::time_point next{};
        } g_finder_stats{};

        // Published for drawing.
        std::array<found_spot, finder_spots_max> g_found_published{};
        int g_found_published_count{};
        float g_hull_half{ 16.f }, g_hull_height{ 72.f };

        void finder_clear( )
        {
            g_column_count = g_column_cursor = 0;
            g_found_count = 0;
            g_finder_pawn = 0;
            g_columns_built = {};
        }

        void finder_add_spot( const found_spot& spot )
        {
            for ( int i = 0; i < g_found_count; ++i )
            {
                const auto d = g_found[ i ].origin - spot.origin;
                if ( g_found[ i ].head == spot.head && std::fabs( d.x ) < 4.f && std::fabs( d.y ) < 4.f && std::fabs( d.z ) < 2.f )
                    return;
            }
            if ( g_found_count < finder_spots_max ) g_found[ g_found_count++ ] = spot;
            else
            {
                std::rotate( g_found.begin( ), g_found.begin( ) + 1, g_found.end( ) );
                g_found[ finder_spots_max - 1 ] = spot;
            }
        }

        void finder_build( const math::vector3& origin, float ground, float radius )
        {
            g_column_count = g_column_cursor = 0;
            g_columns_center = origin;
            g_columns_built = clock_type::now( );
            ++g_finder_stats.columns_built;
            const auto add = [ & ]( math::vector3 base, math::vector3 normal, float top, float bottom, bool edge ) {
                if ( g_column_count >= finder_columns_max ) return;
                const float flat = std::hypot( normal.x, normal.y );
                if ( !std::isfinite( flat ) || flat < .5f ) return;
                normal = { normal.x / flat, normal.y / flat, 0.f };
                for ( int i = 0; i < g_column_count; ++i )
                {
                    const auto& c = g_columns[ i ];
                    if ( std::hypot( c.base.x - base.x, c.base.y - base.y ) < 6.f && c.normal.x * normal.x + c.normal.y * normal.y > .95f )
                        return;
                }
                // In-game holds start SLIDING along the face (~230 u/s, the v24
                // hold's near-parallel lean); pushing straight in never pinned
                // (v31: held=0 over ~2k probes, also where the player pinned).
                for ( int variant : { 1, -1, 0 } )
                {
                    if ( g_column_count >= finder_columns_max ) return;
                    g_columns[ g_column_count++ ] = { base, normal, top, bottom, top, false, edge, variant };
                }
            };
            // Ledge edges first: the lip is where a pixel surf usually sits.
            std::array<detail::world_edge_segment, 48> edges{};
            const int edge_count = copy_world_edges( edges.data( ), static_cast< int >( edges.size( ) ) );
            for ( int e = 0; e < edge_count; ++e )
            {
                const auto& seg = edges[ e ];
                const float len = std::hypot( seg.b.x - seg.a.x, seg.b.y - seg.a.y );
                const int steps = std::clamp( static_cast< int >( len / 24.f ), 0, 8 );
                for ( int k = 0; k <= steps; ++k )
                {
                    const float t = steps ? static_cast< float >( k ) / steps : .5f;
                    const math::vector3 p{ seg.a.x + ( seg.b.x - seg.a.x ) * t, seg.a.y + ( seg.b.y - seg.a.y ) * t,
                        seg.a.z + ( seg.b.z - seg.a.z ) * t };
                    if ( std::hypot( p.x - origin.x, p.y - origin.y ) > radius ) continue;
                    const float flat = std::hypot( seg.outward.x, seg.outward.y );
                    if ( !std::isfinite( flat ) || flat < .5f ) continue;
                    const math::vector3 out{ seg.outward.x / flat, seg.outward.y / flat, 0.f };
                    add( { p.x + out.x * ( g_hull_half + .05f ), p.y + out.y * ( g_hull_half + .05f ), 0.f }, out,
                        p.z + 20.f, p.z - 48.f, true );
                }
            }
            // Wall faces of the scanner, three columns each.
            const auto& found = g_scan.result;
            for ( int i = 0; i < std::min( found.face_count, detail::surf_face_capacity ); ++i )
            {
                const auto& f = found.faces[ i ];
                const math::vector3 tangent{ -f.normal.y, f.normal.x, 0.f };
                for ( float lateral : { 0.f } )
                    add( { f.contact.x + tangent.x * lateral + f.normal.x * .05f, f.contact.y + tangent.y * lateral + f.normal.y * .05f, 0.f },
                        f.normal, ground + 64.f, ground - 96.f, false );
            }
        }

        void finder_flush( )
        {
            auto& st = g_finder_stats;
            const auto now = clock_type::now( );
            if ( now < st.next ) return;
            st.next = now + std::chrono::seconds( 5 );
            if ( !st.commands ) return;
            int head = 0;
            for ( int i = 0; i < g_found_count; ++i ) head += g_found[ i ].head ? 1 : 0;
            diag::writef( diag::level::info,
                "[surf spots] commands=%u sims=%u ticks=%u moved=%u held=%u new=(feet=%u,head=%u,edge=%u) known=(total=%d,head=%d)"
                " columns=(count=%d,cursor=%d,builds=%u) us_avg=%.1f us_peak=%.1f budget_cut=%u",
                st.commands, st.sims, st.ticks, st.moved, st.held, st.feet, st.head, st.edge_spots, g_found_count, head,
                g_column_count, g_column_cursor, st.columns_built, st.us / st.commands, st.us_peak, st.budget );
            const auto keep = st.next;
            st = {};
            st.next = keep;
        }

        void finder_step( systems::input::usercmd* cmd, const systems::local::snapshot& local, const detail::contact_probe& probe,
            const math::vector3& origin, float ground, bool busy )
        {
            if ( local.pawn != g_finder_pawn ) { finder_clear( ); g_finder_pawn = local.pawn; }
            g_hull_half = std::max( std::fabs( probe.bbox.mins.x ), std::fabs( probe.bbox.maxs.x ) );
            g_hull_height = probe.bbox.maxs.z - probe.bbox.mins.z;
            const float radius = std::clamp( settings::g_movement.pixel_surf_spots_radius.value, 128.f, 600.f );
            // Forget what is out of range.
            for ( int i = 0; i < g_found_count; )
            {
                if ( std::hypot( g_found[ i ].origin.x - origin.x, g_found[ i ].origin.y - origin.y ) > radius * 1.5f )
                {
                    g_found[ i ] = g_found[ --g_found_count ];
                    continue;
                }
                ++i;
            }
            const auto now = clock_type::now( );
            const bool moved_away = std::hypot( origin.x - g_columns_center.x, origin.y - g_columns_center.y ) > 96.f;
            if ( g_column_count == 0 || moved_away
                || ( g_column_cursor >= g_column_count && now - g_columns_built > std::chrono::seconds( 4 ) ) )
                finder_build( origin, ground, radius );
            if ( busy || g_column_cursor >= g_column_count ) return;

            ++g_finder_stats.commands;
            const auto t0 = clock_type::now( );
            constexpr float dt = 1.f / 64.f;
            // A batch of pending columns from the cursor.
            std::array<int, finder_batch> pick{};
            int picked = 0;
            for ( int i = g_column_cursor; i < g_column_count && picked < finder_batch; ++i )
                if ( !g_columns[ i ].done ) pick[ picked++ ] = i;
            if ( !picked ) { g_column_cursor = g_column_count; return; }

            std::array<detail::hunt_pin_tracker, finder_batch> trackers{};
            std::array<math::vector3, finder_batch> starts{};
            std::array<bool, finder_batch> ran{};
            const std::function<bool( int, systems::prediction::chain_tick& )> start = [ & ]( int c, systems::prediction::chain_tick& t ) {
                const auto& col = g_columns[ pick[ c ] ];
                t.origin = { col.base.x, col.base.y, col.next };
                const math::vector3 along{ -col.normal.y * col.variant, col.normal.x * col.variant, 0.f };
                t.velocity = col.variant
                    ? math::vector3{ along.x * 250.f - col.normal.x * 4.f, along.y * 250.f - col.normal.y * 4.f, -40.f }
                    : math::vector3{ -col.normal.x * 30.f, -col.normal.y * 30.f, -40.f };
                starts[ c ] = t.origin;
                trackers[ c ] = detail::hunt_pin_tracker{ detail::hunt_tick{ t.origin, t.velocity, false, false }, true };
                return true;
            };
            const int run = systems::g_prediction.simulate_batch( cmd, local, picked, finder_horizon,
                [ & ]( int c, int ) {
                    const auto& col = g_columns[ pick[ c ] ];
                    // Straight in, or 86 deg off straight-in toward the slide
                    // (along the face, a hair into it).
                    const float yaw = std::atan2( -col.normal.y, -col.normal.x ) * ( 180.f / std::numbers::pi_v<float> )
                        + 86.f * static_cast< float >( col.variant );
                    return systems::prediction::chain_input{ yaw, 1.f, 0.f, false, false };
                },
                [ & ]( int c, int i, const systems::prediction::chain_tick& t ) {
                    const auto& col = g_columns[ pick[ c ] ];
                    ++g_finder_stats.ticks;
                    if ( i == 0 && t.origin.z < starts[ c ].z - .001f ) ++g_finder_stats.moved;
                    if ( t.origin.z < col.bottom ) return false;
                    // Off the face plane (pushed away / past its end).
                    if ( ( t.origin.x - col.base.x ) * col.normal.x + ( t.origin.y - col.base.y ) * col.normal.y > 8.f ) return false;
                    const detail::hunt_tick h{ t.origin, t.velocity, ( t.flags & cstypes::entity_flags::on_ground ) != 0, t.ducked };
                    return trackers[ c ].feed( i, h );
                },
                [ & ]( int c ) {
                    const float spent = std::chrono::duration<float, std::micro>( clock_type::now( ) - t0 ).count( );
                    if ( c > 0 && spent >= finder_budget_us ) { ++g_finder_stats.budget; return false; }
                    ran[ c ] = true;
                    ++g_finder_stats.sims;
                    return true;
                },
                &start );
            const float spent = std::chrono::duration<float, std::micro>( clock_type::now( ) - t0 ).count( );
            g_finder_stats.us += spent;
            g_finder_stats.us_peak = std::max( g_finder_stats.us_peak, spent );
            if ( run < 0 ) return;
            for ( int c = 0; c < picked; ++c )
            {
                if ( !ran[ c ] ) continue;
                auto& col = g_columns[ pick[ c ] ];
                const auto& tr = trackers[ c ];
                if ( tr.held( ) )
                {
                    ++g_finder_stats.held;
                    const bool head = tr.last.velocity.z > 0.f;
                    finder_add_spot( { tr.last.origin, col.normal, head, col.edge } );
                    if ( head ) ++g_finder_stats.head; else ++g_finder_stats.feet;
                    if ( col.edge ) ++g_finder_stats.edge_spots;
                    col.next = tr.last.origin.z - 3.f;
                    if ( col.next < col.bottom ) col.done = true;
                }
                else col.done = true;
            }
            (void)dt;
            while ( g_column_cursor < g_column_count && g_columns[ g_column_cursor ].done ) ++g_column_cursor;
        }

        void clear_local( )
        {
            g_scan.clear( );
            g_ground_pawn = 0;
            g_have_ground = false;
            finder_clear( );
        }

        void clear_published( )
        {
            std::scoped_lock lock( g_mutex );
            g_published = {};
            g_spots_published = {};
            g_catch = {};
        }

    } // namespace

    const detail::surf_spot_list& entry_spots( )
    {
        return g_scan.result;
    }

    void reset( )
    {
        g_reset_requested.store( true, std::memory_order_release );
        clear_published( );
    }

    void on_create_move( systems::input::usercmd* cmd )
    {
        if ( g_reset_requested.exchange( false, std::memory_order_acq_rel ) )
            clear_local( );

        const auto stop = [] {
            clear_local( );
            clear_published( );
        };
        // The visual needs the scan, and so does the Pixel Surf auto-entry
        // (v19 candidate walls); drawing stays gated by the visual toggle.
        const bool wanted = settings::g_movement.pixel_surf_spots.value
            || settings::g_movement.pixel_surf.value || settings::g_movement.texture_bug.value;
        if ( !cmd || !wanted )
        {
            if ( g_scan.result.count || g_scan.result.face_count || g_scan.scanning( ) )
                stop( );
            return;
        }
        const auto local = systems::g_local.get( );
        if ( !local.pawn || !local.is_alive )
        {
            stop( );
            return;
        }
        const auto& state = systems::g_prediction.pre( );
        if ( !detail::finite_vector( state.networked_origin ) )
        {
            clear_published( );
            return;
        }
        // Geometry candidates share the controller hull and filter. They
        // remain internal until a runtime slide is actually observed.
        const auto probe = detail::make_contact_probe( local.pawn );
        if ( !probe )
        {
            clear_published( );
            return;
        }

        // Scan relative to the floor, not the jump arc: the cell (and so the
        // ball heights) must not change on every hop.
        const auto& origin = state.networked_origin;
        if ( local.pawn != g_ground_pawn )
        {
            g_ground_pawn = local.pawn;
            g_have_ground = false;
        }
        if ( ( state.flags & cstypes::entity_flags::on_ground ) != 0
            || !g_have_ground || std::fabs( origin.z - g_ground_z ) > 96.f )
        {
            g_ground_z = origin.z;
            g_have_ground = true;
        }
        const math::vector3 reference{ origin.x, origin.y, g_ground_z };

        // Never stack traces on a tick where a movement assist already spent
        // its own budget (pixel surf entry alone may use ~200).
        const bool busy = g_pixel_surf.active_this_tick( ) || g_edgebug.active_this_tick( )
            || g_jumpbug.active_this_tick( );
        const auto trace = [ & ]( const math::vector3& from, const math::vector3& to ) {
            return probe->trace( from, to );
        };
        g_scan.advance( local.pawn, reference, probe->bbox.mins, probe->bbox.maxs,
            settings::g_movement.pixel_surf_spots_radius.value, trace, busy ? 0 : scan_budget );

        // v31: the finder needs the validated game-movement simulation.
        if ( settings::g_movement.pixel_surf_spots.value && g_pixel_surf.engine_trusted( ) )
            finder_step( cmd, local, *probe, origin, g_ground_z, busy );
        finder_flush( );

        // Do not snap to a cached scan point: it may be 160 units along the
        // wall and 128 units above/below the player's real contact.
        auto contact=detail::observed_surf_marker(
            g_pixel_surf.active_this_tick( ) && g_pixel_surf.contact_confirmed( )
                && (state.flags & cstypes::entity_flags::on_ground)==0,
            origin,probe->bbox.mins,probe->bbox.maxs,g_pixel_surf.target_normal( ),trace);
        if(!contact && g_pixel_surf.route_planned() && g_pixel_surf.contact_confirmed()) {
            detail::surf_spot observed{};observed.face=observed.contact=origin;
            observed.normal=g_pixel_surf.target_normal();contact=observed;
        }
        const bool predicted=!contact && g_pixel_surf.route_planned();
        if(predicted) {
            detail::surf_spot marker{};
            marker.contact=marker.face=g_pixel_surf.route_position();
            marker.normal=g_pixel_surf.target_normal();
            if(detail::finite_vector(marker.face)) contact=marker;
        }
        std::scoped_lock lock( g_mutex );
        g_spots_published.count = 0;
        for ( int i = 0; i < g_found_count && i < static_cast< int >( g_spots_published.spots.size( ) ); ++i )
        {
            const auto& f = g_found[ i ];
            // The contact on the face: feet pins at the hull bottom, head pins at its top.
            const math::vector3 point{ f.origin.x - f.normal.x * g_hull_half, f.origin.y - f.normal.y * g_hull_half,
                f.origin.z + ( f.head ? g_hull_height : 0.f ) };
            g_spots_published.spots[ g_spots_published.count++ ] = { point, f.head, f.edge };
        }
        g_spots_published.time = clock_type::now( );
        g_published.predicted=predicted;
        g_published.contact = contact;
        g_published.time = clock_type::now( );
    }

    void publish_catch( math::vector3 a, math::vector3 b, bool hanging )
    {
        std::scoped_lock lock( g_mutex );
        g_catch = { a, b, hanging, true, clock_type::now( ) };
    }

    namespace {
        // Lip line + chevron pointing down at it. Green: the engine predicts the
        // catch; cyan: hanging (the hold keeps catching).
        void draw_catch( xdraw::draw_list& draw_list )
        {
            catch_snapshot c{};
            {
                std::scoped_lock lock( g_mutex );
                c = g_catch;
            }
            const auto now = clock_type::now( );
            const auto age = now - c.time;
            if ( !c.valid || age > std::chrono::milliseconds( 250 ) )
                return;
            const float fade = 1.f - std::chrono::duration<float>( age ).count( ) / .25f;
            const auto sa = systems::g_view.project( c.a );
            const auto sb = systems::g_view.project( c.b );
            const auto mid = ( c.a + c.b ) * .5f;
            const auto sm = systems::g_view.project( mid );
            if ( !systems::g_view.projection_valid( sa ) || !systems::g_view.projection_valid( sb ) || !systems::g_view.projection_valid( sm ) )
                return;
            static const auto epoch = clock_type::now( );
            const float seconds = std::chrono::duration<float>( now - epoch ).count( );
            const float pulse = .5f + .5f * std::sin( seconds * 9.f );
            const xdraw::color base = c.hanging ? xdraw::color{ 90, 205, 255, 255 } : xdraw::color{ 110, 255, 140, 255 };
            const auto a8 = [ & ]( float s ) { return static_cast<std::uint8_t>( std::clamp( 255.f * fade * s, 0.f, 255.f ) ); };
            draw_list.line( sa.x, sa.y, sb.x, sb.y, xdraw::color{ 8, 10, 16, a8( .6f ) }, 5.f );
            draw_list.line( sa.x, sa.y, sb.x, sb.y, base.alpha( a8( 1.f ) ), 2.6f );
            draw_list.circle_filled( sa.x, sa.y, 2.5f, base.alpha( a8( 1.f ) ), 10 );
            draw_list.circle_filled( sb.x, sb.y, 2.5f, base.alpha( a8( 1.f ) ), 10 );
            // Chevron 10 u above the lip, bouncing.
            const auto top = systems::g_view.project( mid + math::vector3{ 0.f, 0.f, 10.f + 3.f * pulse } );
            if ( systems::g_view.projection_valid( top ) )
            {
                const float r = std::clamp( std::fabs( sa.x - sb.x ) * .18f, 4.f, 10.f );
                draw_list.line( top.x - r, top.y - r, top.x, top.y, base.alpha( a8( 1.f ) ), 2.2f );
                draw_list.line( top.x + r, top.y - r, top.x, top.y, base.alpha( a8( 1.f ) ), 2.2f );
            }
            draw_list.circle( sm.x, sm.y, 4.f + 6.f * pulse, base.alpha( a8( .8f * ( 1.f - pulse ) + .2f ) ), 1.6f, 20 );
        }
    }

    void draw( xdraw::draw_list& draw_list )
    {
        // Catch marker: always on (option removed from the menu 2026-10-16).
        draw_catch( draw_list );
        // Mesh spots (micro-steps / strips / folds): lip lines, own gate.
        mesh_spots::draw( draw_list );
        if ( !settings::g_movement.pixel_surf_spots.value )
            return;

        snapshot snap{};
        spot_snapshot spots{};
        {
            std::scoped_lock lock( g_mutex );
            snap = g_published;
            spots = g_spots_published;
        }
        const auto now = clock_type::now( );
        // v31 found spots: green = pixel (feet pin), purple = texture (head pin).
        if ( spots.count && now - spots.time <= std::chrono::milliseconds( 500 ) )
        {
            const auto eye = systems::g_view.origin( );
            for ( int i = 0; i < spots.count; ++i )
            {
                const auto& m = spots.spots[ i ];
                const auto screen = systems::g_view.project( m.point );
                if ( !systems::g_view.projection_valid( screen ) ) continue;
                const auto d = m.point - eye;
                const float distance = std::sqrt( d.x * d.x + d.y * d.y + d.z * d.z );
                if ( !std::isfinite( distance ) ) continue;
                const float r = std::clamp( 1400.f / std::max( distance, 1.f ), 2.f, 6.f );
                const xdraw::color base = m.head ? xdraw::color{ 196, 120, 255, 235 }
                    : static_cast< xdraw::color >( settings::g_movement.pixel_surf_spots_color.value );
                draw_list.line( screen.x - r, screen.y, screen.x, screen.y - r, base, 1.6f );
                draw_list.line( screen.x, screen.y - r, screen.x + r, screen.y, base, 1.6f );
                draw_list.line( screen.x + r, screen.y, screen.x, screen.y + r, base, 1.6f );
                draw_list.line( screen.x, screen.y + r, screen.x - r, screen.y, base, 1.6f );
                draw_list.circle_filled( screen.x, screen.y, r * .45f, base, 10 );
            }
        }
        // No create_move for a while (pause, spectating, menu): stale.
        if ( !snap.contact || now - snap.time > std::chrono::milliseconds( 200 ) )
            return;

        const auto camera = systems::g_view.origin( );
        const xdraw::color tint = settings::g_movement.pixel_surf_spots_color.value;
        const float range = std::max( 64.f, settings::g_movement.pixel_surf_spots_radius.value );
        static const auto epoch = clock_type::now( );
        const float seconds = std::chrono::duration<float>( now - epoch ).count( );
        const float pulse = seconds * 1.6f - std::floor( seconds * 1.6f );

        // One selected route target or observed contact. Never raw wall candidates.
        {
            const auto& spot = *snap.contact;
            const auto screen = systems::g_view.project( spot.face );
            if ( !systems::g_view.projection_valid( screen ) )
                return;
            const auto delta = spot.face - camera;
            const float distance = std::sqrt( delta.x * delta.x + delta.y * delta.y + delta.z * delta.z );
            if ( !std::isfinite( distance ) )
                return;
            const float fade = std::clamp( 1.25f - distance / ( range * 1.5f ), 0.2f, 1.f );
            float radius = std::clamp( 1800.f / std::max( distance, 1.f ), 2.5f, 8.f );
            radius *= 1.45f;
            const auto alpha = [ & ]( float scale ) {
                return static_cast<std::uint8_t>( std::clamp( tint.a * fade * scale, 0.f, 255.f ) );
            };
            draw_list.circle_filled( screen.x, screen.y, radius + 1.6f, xdraw::color{ 8, 10, 16, alpha( .55f ) }, 20 );
            draw_list.circle_filled( screen.x, screen.y, radius, tint.alpha( alpha( 1.f ) ), 20 );
            // Small specular dot: reads as a ball instead of a flat disc.
            draw_list.circle_filled( screen.x - radius * .3f, screen.y - radius * .3f, radius * .32f,
                xdraw::color{ 255, 255, 255, alpha( .45f ) }, 12 );
            draw_list.circle( screen.x, screen.y, radius, xdraw::color{ 10, 12, 18, alpha( .85f ) }, 1.2f, 20 );
            {
                const xdraw::color ring=snap.predicted ? xdraw::color{255,210,90,255} : xdraw::color{126,232,168,255};
                draw_list.circle( screen.x, screen.y, radius + 3.f + pulse * 6.f,
                    ring.alpha( static_cast<std::uint8_t>( 230.f * ( 1.f - pulse ) ) ), 1.6f, 28 );
            }
        }
    }

} // namespace features::movement::pixel_surf_spots
