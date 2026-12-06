#pragma once
#include <array>
#include <cstdint>

namespace world_weather {
    // Retired IDs (3/4 and 16..18) stay invalid; old saves fall back to snow.
    enum class type : std::uint8_t { snow = 0, rain = 1, stars = 2, sakura = 32, ash = 33, butterflies = 34, amphetamine = 35, fireflies = 36, autumn_leaves = 37, shooting_stars = 38, hearts = 39 };
    struct descriptor { type id; const char* name; const char* path; };
    inline constexpr std::array effects{
        descriptor{type::snow, "snow", "particles/embedded/snow_controlled.vpcf"},
        // rain_fx_v4 = rings born high above the player + collision splash/ripple children
        // (tools/rainfx); CP layout in generate.py / weather.cpp. v3 stays embedded, unused.
        descriptor{type::rain, "rain", "particles/embedded/rain_fx_v4.vpcf"},
        descriptor{type::stars, "stars", "particles/embedded/stars_controlled.vpcf"},
        descriptor{type::sakura, "sakura", "particles/embedded/sakura_v2.vpcf"},
        descriptor{type::ash, "ash", "particles/embedded/ash_v2.vpcf"},
        descriptor{type::butterflies, "butterflies", "particles/embedded/butterflies_v2.vpcf"},
        descriptor{type::amphetamine, "amphetamine", "particles/embedded/amphetamine_v2.vpcf"},
        descriptor{type::fireflies, "fireflies", "particles/embedded/fireflies_v2.vpcf"},
        descriptor{type::autumn_leaves, "autumn leaves", "particles/embedded/autumn_leaves_v2.vpcf"},
        descriptor{type::shooting_stars, "shooting stars", "particles/embedded/shooting_stars_v2.vpcf"},
        descriptor{type::hearts, "hearts", "particles/embedded/hearts_v2.vpcf"},
    };
    inline constexpr auto names = [] {
        std::array<const char*, effects.size()> result{};
        for (std::size_t i = 0; i < effects.size(); ++i) result[i] = effects[i].name;
        return result;
    }();
    constexpr int index(type value) {
        for (std::size_t i = 0; i < effects.size(); ++i)
            if (effects[i].id == value) return static_cast<int>(i);
        return -1;
    }
    // The marker distinguishes a deliberately empty mix from an older single-effect save.
    inline void migrate_selection(type legacy, bool& initialized, bool* selected) {
        if (initialized) return;
        for (std::size_t i = 0; i < effects.size(); ++i) selected[i] = false;
        const int legacy_index = index(legacy);
        selected[legacy_index < 0 ? 0 : legacy_index] = true;
        initialized = true;
    }
}
