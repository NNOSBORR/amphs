#pragma once
#include <algorithm>
#include <cmath>
#include <numbers>

namespace features::movement::detail {
    struct surf_control
    {
        float forward{};
        float left{};
        float yaw_delta{};
        float release_when{}; // zero for analog; otherwise neutralize and restore yaw here
    };

    [[nodiscard]] inline surf_control make_surf_control( float world_x, float world_y, float view_yaw, bool quantized )
    {
        const auto radians = view_yaw * ( std::numbers::pi_v<float> / 180.0f );
        if ( !quantized )
            return { std::clamp( std::cos( radians ) * world_x + std::sin( radians ) * world_y, -1.0f, 1.0f ),
                std::clamp( -std::sin( radians ) * world_x + std::cos( radians ) * world_y, -1.0f, 1.0f ), 0.0f, 0.0f };

        const auto magnitude = std::hypot( world_x, world_y );
        if (magnitude < 0.000001f) return {};
        const auto target_yaw = std::atan2( world_y, world_x ) * ( 180.0f / std::numbers::pi_v<float> );
        // A digital forward input, oriented by a subtick yaw, represents the
        // desired world direction. Pulse its duration for small inward pressure;
        // never rely on the server preserving fractional analog axes.
        return { 1.0f, 0.0f, std::remainder( target_yaw - view_yaw, 360.0f ),
            std::clamp( std::round( magnitude * 64.0f ), 1.0f, 63.0f ) / 64.0f };
    }
}
