#pragma once
#include <cstdint>
#include "mesh_spot_classify.hpp"

// Include after core/systems/systems.hpp (systems::input::usercmd is nested).
namespace xdraw { struct draw_list; }

// Mesh spots (2026-10-17): scanner of "spots where the legs catch" on walls
// that look flat to hull traces - recessed micro-steps, thin strips, concave
// folds (mesh_spot_classify.hpp) - read from the collision RnMesh of up to 4
// shapes around the player (rn_mesh.hpp). Runs with Pixel Surf on.
namespace features::movement::mesh_spots {
    // Scan (throttled, read-only) + the micro-step climb prototype (edits the
    // command only while it climbs). Create-move thread, after pixel surf.
    void on_create_move( systems::input::usercmd* cmd );
    // Lip lines on the pixel surf marker (called from pixel_surf_spots::draw).
    void draw( xdraw::draw_list& draw_list );
    // Map change / unload.
    void reset( );

    // Current list (nearest first). Create-move thread only; plain values.
    [[nodiscard]] const detail::mesh_spot_list& spots( );
    // Optional targets for the ledge solver: spots having every bit of `caps`
    // (mesh_cap_*; 0 = all), nearest first. Returns the count written.
    int copy_targets( detail::mesh_spot* out, int max, std::uint8_t caps = detail::mesh_cap_pixel );

    // The climb drove this command: strafers / bhop stay out.
    [[nodiscard]] bool climb_active_this_tick( );
}
