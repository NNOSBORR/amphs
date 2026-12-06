#pragma once
#include <algorithm>
#include <cmath>
#include <optional>
#include "edge_contact.hpp"

namespace features::movement::detail {

    // How far ahead of the predicted impact to search for the end of the floor,
    // and at what resolution. 4-unit steps over 64 units: fine enough to place
    // the graze, short enough to stay well inside the trace budget.
    inline constexpr float corner_step = 4.0f;
    inline constexpr int corner_max_steps = 16;

    // Aim slightly short of the drop, so the hull catches the corner instead of
    // sailing past into free air where there is no contact to clip at all.
    inline constexpr float corner_margin = 2.0f;

    // CS2 standing hull is 72 tall, ducked 54. Ducking in the air lifts the feet
    // by the difference, which is the ONLY actuator with authority over where
    // along the path the contact happens: higher feet contact later, and later
    // means further along. Air acceleration cannot supply this - Source refuses
    // to add speed along a direction the player is already moving fast in.
    inline constexpr float corner_duck_hull_height = 54.0f;

    struct path_impact
    {
        bool valid{};
        math::vector3 point{};
        int ticks{};
    };

    // First standable contact along the ballistic path, with the feet raised by
    // `foot_offset` (0 = standing hull).
    template<class Trace>
    path_impact sweep_impact( math::vector3 origin, math::vector3 velocity, float gravity,
        float standable, float foot_offset, int max_ticks, Trace&& trace )
    {
        path_impact out{};
        constexpr float dt = 1.0f / 64.0f;
        auto position = origin;
        position.z += foot_offset;
        auto motion = velocity;
        for ( int tick = 1; tick <= max_ticks; ++tick )
        {
            auto step = motion;
            step.z -= gravity * dt * 0.5f;
            const auto end = position + step * dt;
            const auto hit = trace( position, end );
            if ( hit.all_solid || !std::isfinite( hit.fraction ) || hit.fraction < 0.0f )
                return out;
            if ( hit.fraction < 1.0f )
            {
                if ( !std::isfinite( hit.normal.z ) || hit.normal.z < standable )
                    return out;
                out.point = position + ( end + position * ( -1.0f ) ) * hit.fraction;
                out.point.z -= foot_offset;
                out.ticks = tick;
                out.valid = true;
                return out;
            }
            position = end;
            motion.z -= gravity * dt;
        }
        return out;
    }

    struct corner_target
    {
        bool valid{};           // a lip was found ahead of the predicted impact
        bool bracketed{};       // standing lands short of it, ducked at or past it
        math::vector3 impact{}; // where the standing hull first meets floor
        math::vector3 corner{}; // the lip to graze
        int ticks{};            // ticks of fall until the standing contact
        float along_track{};    // how far ahead of the impact the lip sits
        float duck_gain{};      // extra along-track distance the raised feet buy
    };

    // Find the lip on the predicted path and report whether the duck can place
    // the contact on it. `along_track` and `duck_gain` are the two numbers that
    // decide the whole feature: a lip inside the duck's reach is steerable, one
    // outside it is not reachable by any input this feature controls.
    template<class Trace, class GroundBelow>
    corner_target seek_corner( math::vector3 origin, math::vector3 velocity, float gravity,
        float standable, float standing_height, int max_ticks, Trace&& trace, GroundBelow&& ground_below )
    {
        corner_target out{};
        const float speed = std::sqrt( velocity.x * velocity.x + velocity.y * velocity.y );
        if ( !std::isfinite( speed ) || speed < 1.0f || !std::isfinite( gravity ) || gravity <= 0.0f )
            return out;

        const auto standing = sweep_impact( origin, velocity, gravity, standable, 0.0f, max_ticks, trace );
        if ( !standing.valid )
            return out;

        out.impact = standing.point;
        out.ticks = standing.ticks;

        const math::vector3 forward{ velocity.x / speed, velocity.y / speed, 0.0f };

        // Walk forward from the impact; the last sample with floor is the lip.
        float supported = -1.0f;
        for ( int i = 0; i <= corner_max_steps; ++i )
        {
            const float distance = static_cast< float >( i ) * corner_step;
            const auto at = out.impact + forward * distance + math::vector3{ 0.0f, 0.0f, 2.0f };
            if ( !ground_below( at, edge_clearance + 2.0f ) )
                break;
            supported = distance;
        }
        // No floor under the impact at all, or floor as far as we looked:
        // neither is a corner this feature can aim at.
        if ( supported < 0.0f || supported >= corner_max_steps * corner_step )
            return out;

        out.along_track = std::max( 0.0f, supported - corner_margin );
        out.corner = out.impact + forward * out.along_track;
        out.valid = true;

        const float rise = std::clamp( standing_height - corner_duck_hull_height, 0.0f, 32.0f );
        if ( rise <= 0.0f )
            return out;

        const auto ducked = sweep_impact( origin, velocity, gravity, standable, rise, max_ticks, trace );
        if ( !ducked.valid )
        {
            // Raised feet clear the ledge entirely: the duck overshoots rather
            // than reaching, so the lip is not bracketed.
            return out;
        }

        const auto gain = ducked.point + out.impact * ( -1.0f );
        out.duck_gain = gain.x * forward.x + gain.y * forward.y;
        out.bracketed = out.duck_gain >= out.along_track;
        return out;
    }
}
