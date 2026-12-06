#pragma once
#include <algorithm>
#include <cmath>
#include <optional>

namespace features::movement::detail {
    inline constexpr float texture_default_magic=27.866333f;
    // The angle formula targets this projected speed. At/above the air wish
    // cap, tangent motion can consume the entire acceleration allowance: the
    // command aligns with a wall but adds no inward correction.
    inline std::optional<float> texture_magic(float requested,float air_cap) {
        if(!std::isfinite(air_cap) || air_cap<=.001f || air_cap>1000.f) return {};
        if(std::isfinite(requested) && requested>0.f && requested<air_cap) return requested;
        return std::min(texture_default_magic,air_cap*(texture_default_magic/30.f));
    }
    // Grounded: keep the same wish-speed margin the air magic leaves below the air
    // cap, but against the run cap. The air value (27.87 of 250) points the wish
    // ~84 deg off the velocity - straight into the wall - and friction pins the
    // player (runtime 2026-09-24: speed ~10 u/s at the wall). The margin form
    // keeps the wish ~7 deg into the wall and the slide at run speed.
    inline constexpr float texture_ground_slow_turn=80.f,texture_ground_max_turn=85.f;
    inline float texture_ground_magic(float air_magic,float air_limit,float run_cap) {
        return std::max(0.f,run_cap-std::max(0.f,air_limit-air_magic));
    }
}
