#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <optional>

// Include after core/systems/systems.hpp (systems::input::usercmd is nested).
namespace xdraw { struct draw_list; }

// Nearby wall candidates for entry searches. Geometry alone does not prove
// that the engine can sustain a pixel surf here. Only an observed slide at
// the actual pawn may produce a visible contact marker.
namespace features::movement::detail {
    struct surf_spot
    {
        math::vector3 contact{}; // hull origin touching the wall (feet)
        math::vector3 face{};    // point on the wall face, mid hull height
        math::vector3 normal{};  // wall normal, horizontal
        float distance{};        // from the scan origin when found
    };

    // A confirmed runtime slide supplies the evidence; this trace only locates
    // its wall. Never promote scanner candidates to visible surf markers.
    template<class Trace>
    [[nodiscard]] std::optional<surf_spot> observed_surf_marker(bool confirmed,
        math::vector3 origin, math::vector3 mins, math::vector3 maxs,
        math::vector3 normal, Trace&& trace)
    {
        const auto finite=[](math::vector3 v) {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        };
        if (!confirmed || !finite(origin) || !finite(mins) || !finite(maxs)
            || !finite(normal) || std::fabs(normal.z)>.05f
            || mins.x>=maxs.x || mins.y>=maxs.y || mins.z>=maxs.z)
            return {};
        const float flat=std::hypot(normal.x,normal.y);
        if (flat<.95f || flat>1.05f) return {};
        normal={normal.x/flat,normal.y/flat,0.f};
        const auto from=origin+normal*.125f;
        const auto to=origin-normal*5.f;
        const auto hit=trace(from,to);
        if (hit.all_solid || !std::isfinite(hit.fraction) || hit.fraction<0.f || hit.fraction>=1.f
            || !finite(hit.normal) || std::fabs(hit.normal.z)>.05f
            || hit.normal.x*normal.x+hit.normal.y*normal.y<.99f)
            return {};
        surf_spot marker{};
        marker.normal=normal;
        marker.contact=from+(to-from)*hit.fraction;
        const float support=(normal.x>=0.f ? mins.x : maxs.x)*normal.x
            +(normal.y>=0.f ? mins.y : maxs.y)*normal.y;
        marker.face=marker.contact+normal*support+math::vector3{0.f,0.f,(mins.z+maxs.z)*.5f};
        return marker;
    }

    inline constexpr int surf_spot_capacity = 16;
    // v22: every vertical wall the rays hit (no air-below / face-below proof),
    // one per plane. Pixel Surf entry candidates when the Edge Bug world-edge
    // scan is not running (it only runs with Edge Bug enabled); the entry does
    // its own face checks.
    inline constexpr int surf_face_capacity = 24;

    struct surf_spot_list
    {
        std::array<surf_spot, surf_spot_capacity> items{};
        int count{};
        std::array<surf_spot, surf_face_capacity> faces{};
        int face_count{};
    };

    // Incremental scanner. Plain values only: no engine pointers, filters or
    // probes survive a command. Trace = callable(from, to) -> hit with
    // fraction / normal / all_solid, i.e. contact_probe::trace (player hull).
    class surf_spot_scan
    {
    public:
        static constexpr int directions = 36;
        static constexpr int levels = 2;
        static constexpr int rays = directions * levels;
        static constexpr float cell_xy = 64.f, cell_z = 32.f;
        // Above the quantized cell floor: low catches a wall during a jump,
        // high one above jump apex (falling onto it from a ledge).
        static constexpr std::array<float, levels> lift{ 24.f, 64.f };
        // Pixel surf entry accepts |normal.z| <= .05; keep the same bar.
        static constexpr float max_normal_z = .05f;
        static constexpr float min_air_below = 8.f;
        static constexpr float merge_distance = 56.f;

        surf_spot_list result{};
        int last_traces{};

        void clear( ) { *this = {}; }

        // Returns true when `result` changed (new cell finished or cache hit).
        template<class Trace>
        bool advance( std::uintptr_t pawn, math::vector3 origin, math::vector3 mins, math::vector3 maxs,
            float radius, Trace&& trace, int budget = 32 )
        {
            last_traces = 0;
            if ( !pawn || !finite( origin ) || !finite( mins ) || !finite( maxs ) || !std::isfinite( radius ) )
            {
                clear( );
                return true;
            }
            radius = std::clamp( radius, 64.f, 1024.f );
            if ( pawn != m_pawn || std::fabs( radius - m_radius ) > .5f
                || std::fabs( maxs.z - m_hull_height ) > .5f )
            {
                // Hull height (duck) changes contact geometry: re-scan.
                clear( );
                m_pawn = pawn;
                m_radius = radius;
                m_hull_height = maxs.z;
            }
            const auto key = cell_key( origin );
            bool changed = false;
            if ( !m_scanning || key != m_key )
            {
                // Teleport / far move: the old spots are no longer "nearby".
                if ( result.count && length2d( origin - m_origin ) > radius * radius )
                {
                    result = {};
                    changed = true;
                }
                for ( const auto& cell : m_cache )
                {
                    if ( cell.valid && cell.key == key )
                    {
                        result = cell.spots;
                        m_origin = origin;
                        m_scanning = true;
                        m_done = true;
                        m_key = key;
                        return true;
                    }
                }
                begin( key, origin );
            }
            if ( m_done )
                return changed;

            budget = std::clamp( budget, 0, 96 );
            const float hx = ( maxs.x - mins.x ) * .5f, hy = ( maxs.y - mins.y ) * .5f;
            const float mid = mins.z + ( maxs.z - mins.z ) * .5f;
            while ( last_traces < budget )
            {
                if ( m_ray == rays )
                {
                    finish( );
                    return true;
                }
                if ( m_step == 0 )
                {
                    const int level = m_ray / directions, index = m_ray % directions;
                    const float angle = ( static_cast<float>( index ) + ( level ? .5f : 0.f ) )
                        * 2.f * std::numbers::pi_v<float> / directions;
                    const math::vector3 direction{ std::cos( angle ), std::sin( angle ), 0.f };
                    const math::vector3 from{ m_origin.x, m_origin.y, m_base_z + lift[ level ] };
                    const auto hit = trace( from, from + direction * m_radius );
                    ++last_traces;
                    if ( !usable( hit ) || hit.fraction >= 1.f || std::fabs( hit.normal.z ) > max_normal_z )
                    {
                        next_ray( );
                        continue;
                    }
                    const float flat = std::hypot( hit.normal.x, hit.normal.y );
                    if ( flat < .95f || flat > 1.05f )
                    {
                        next_ray( );
                        continue;
                    }
                    m_candidate = {};
                    m_candidate.normal = { hit.normal.x / flat, hit.normal.y / flat, 0.f };
                    m_candidate.contact = from + direction * ( m_radius * hit.fraction );
                    m_candidate.distance = m_radius * hit.fraction;
                    add_face( m_candidate );
                    // A nearer ray already covers this patch of the same wall.
                    const int duplicate = find_duplicate( m_candidate );
                    if ( duplicate >= 0 && m_found[ duplicate ].distance <= m_candidate.distance )
                    {
                        next_ray( );
                        continue;
                    }
                    m_step = 1;
                }
                else if ( m_step == 1 )
                {
                    // Must be airborne there: support within a few units would
                    // make it a landing, not a surf.
                    const auto& c = m_candidate.contact;
                    const auto hit = trace( c, c + math::vector3{ 0.f, 0.f, -64.f } );
                    ++last_traces;
                    if ( !usable( hit ) )
                    {
                        next_ray( );
                        continue;
                    }
                    m_air_below = hit.fraction * 64.f;
                    if ( m_air_below < min_air_below )
                    {
                        next_ray( );
                        continue;
                    }
                    m_step = 2;
                }
                else
                {
                    // The wall must continue below the contact, or the slide
                    // ends on the first tick. Same 5-unit inward scan as the
                    // controller's local wall search.
                    const auto& n = m_candidate.normal;
                    const float drop = std::min( 16.f, m_air_below - 1.f );
                    const auto from = m_candidate.contact + math::vector3{ 0.f, 0.f, -drop } + n * .125f;
                    const auto hit = trace( from, from + n * -5.f );
                    ++last_traces;
                    if ( usable( hit ) && hit.fraction < 1.f && finite( hit.normal )
                        && hit.normal.x * n.x + hit.normal.y * n.y + hit.normal.z * n.z > .99f )
                    {
                        auto spot = m_candidate;
                        const float support = std::fabs( n.x ) * hx + std::fabs( n.y ) * hy;
                        spot.face = spot.contact + n * -support + math::vector3{ 0.f, 0.f, mid };
                        const int duplicate = find_duplicate( spot );
                        if ( duplicate >= 0 )
                            m_found[ duplicate ] = spot; // nearer, checked above
                        else if ( m_found_count < static_cast<int>( m_found.size( ) ) )
                            m_found[ m_found_count++ ] = spot;
                    }
                    next_ray( );
                }
            }
            return changed;
        }

        [[nodiscard]] bool scanning( ) const { return m_scanning && !m_done; }

    private:
        struct cell
        {
            std::uint64_t key{};
            surf_spot_list spots{};
            bool valid{};
        };

        std::array<cell, 8> m_cache{};
        int m_cache_next{};
        std::array<surf_spot, 48> m_found{};
        int m_found_count{};
        std::array<surf_spot, surf_face_capacity> m_faces{};
        int m_face_count{};
        surf_spot m_candidate{};
        math::vector3 m_origin{};
        std::uintptr_t m_pawn{};
        std::uint64_t m_key{};
        float m_radius{}, m_hull_height{}, m_base_z{}, m_air_below{};
        int m_ray{}, m_step{};
        bool m_scanning{}, m_done{};

        static bool finite( math::vector3 v ) { return std::isfinite( v.x ) && std::isfinite( v.y ) && std::isfinite( v.z ); }
        static float length2d( math::vector3 v ) { return v.x * v.x + v.y * v.y; }
        template<class Hit>
        static bool usable( const Hit& hit )
        {
            return !hit.all_solid && std::isfinite( hit.fraction ) && hit.fraction >= 0.f && hit.fraction <= 1.f
                && ( hit.fraction >= 1.f || finite( hit.normal ) );
        }
        static std::uint64_t cell_key( math::vector3 origin )
        {
            const auto q = []( float v, float size ) {
                return static_cast<std::uint64_t>( static_cast<std::int64_t>( std::floor( v / size ) ) & 0x1fffff );
            };
            return q( origin.x, cell_xy ) | ( q( origin.y, cell_xy ) << 21 ) | ( q( origin.z, cell_z ) << 42 );
        }
        int find_duplicate( const surf_spot& spot ) const
        {
            for ( int i = 0; i < m_found_count; ++i )
            {
                const auto& other = m_found[ i ];
                const auto d = spot.contact - other.contact;
                if ( d.x * d.x + d.y * d.y + d.z * d.z < merge_distance * merge_distance
                    && spot.normal.x * other.normal.x + spot.normal.y * other.normal.y > .95f )
                    return i;
            }
            return -1;
        }
        // One entry per wall plane (same facing, plane within 2 units); the
        // nearest hit wins. Full list: the farthest is replaced by a nearer one.
        void add_face( const surf_spot& face )
        {
            const float plane = face.contact.x * face.normal.x + face.contact.y * face.normal.y;
            int farthest = -1;
            for ( int i = 0; i < m_face_count; ++i )
            {
                auto& other = m_faces[ i ];
                const float other_plane = other.contact.x * other.normal.x + other.contact.y * other.normal.y;
                if ( face.normal.x * other.normal.x + face.normal.y * other.normal.y > .99f
                    && std::fabs( plane - other_plane ) < 2.f )
                {
                    if ( face.distance < other.distance )
                        other = face;
                    return;
                }
                if ( farthest < 0 || other.distance > m_faces[ farthest ].distance )
                    farthest = i;
            }
            if ( m_face_count < static_cast<int>( m_faces.size( ) ) )
                m_faces[ m_face_count++ ] = face;
            else if ( farthest >= 0 && m_faces[ farthest ].distance > face.distance )
                m_faces[ farthest ] = face;
        }
        void begin( std::uint64_t key, math::vector3 origin )
        {
            m_key = key;
            m_origin = origin;
            m_base_z = std::floor( origin.z / cell_z ) * cell_z;
            m_ray = m_step = m_found_count = m_face_count = 0;
            m_scanning = true;
            m_done = false;
        }
        void next_ray( )
        {
            ++m_ray;
            m_step = 0;
        }
        void finish( )
        {
            std::sort( m_found.begin( ), m_found.begin( ) + m_found_count,
                []( const surf_spot& a, const surf_spot& b ) { return a.distance < b.distance; } );
            surf_spot_list list{};
            list.count = std::min( m_found_count, surf_spot_capacity );
            std::copy_n( m_found.begin( ), list.count, list.items.begin( ) );
            std::sort( m_faces.begin( ), m_faces.begin( ) + m_face_count,
                []( const surf_spot& a, const surf_spot& b ) { return a.distance < b.distance; } );
            list.face_count = m_face_count;
            std::copy_n( m_faces.begin( ), m_face_count, list.faces.begin( ) );
            result = list;
            m_cache[ m_cache_next ] = { m_key, list, true };
            m_cache_next = ( m_cache_next + 1 ) % static_cast<int>( m_cache.size( ) );
            m_done = true;
        }
    };
}

namespace features::movement::pixel_surf_spots {
    void on_create_move( systems::input::usercmd* cmd );
    void draw( xdraw::draw_list& draw_list );
    // Map change / unload: drop the per-cell cache and the published spots.
    void reset( );
    // v32 ledge solver: the engine predicts a catch (or the hold keeps
    // catching). a-b = the lip under the hull at the catch, hanging = already
    // hanging. Drawn while fresh ("pixel surf marker").
    void publish_catch( math::vector3 a, math::vector3 b, bool hanging );
    // Pixel Surf auto-entry candidates (v19): the scanner's current list.
    // Create-move thread only (same thread as the scanner); plain values.
    // The scanner also runs while Pixel Surf/Texture Bug is enabled with the
    // ball visual off, so the entry always has the cache.
    [[nodiscard]] const detail::surf_spot_list& entry_spots( );
}
