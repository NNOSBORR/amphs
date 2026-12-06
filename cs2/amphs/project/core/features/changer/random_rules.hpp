#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cctype>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
namespace features::changer::random_loadout {
inline std::optional<std::pair<float,float>> wear_range(float lo, float hi, int condition) {
    if (!std::isfinite(lo) || !std::isfinite(hi) || lo < 0 || hi > 1 || hi < lo) return {};
    constexpr std::array<float,6> bounds{0.f,.07f,.15f,.38f,.45f,1.f};
    if (condition > 0 && condition <= 5) {
        const float end = condition == 5 ? 1.f : std::nextafter(bounds[condition], 0.f);
        lo = std::max(lo, bounds[condition-1]); hi = std::min(hi, end);
    }
    if (hi < lo) return {};
    return std::pair{lo,hi};
}
inline std::string lower(std::string text) {
    for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}
// Explicit name tags, not an inferred dominant color from a weapon thumbnail.
inline bool name_matches(std::string text, int theme, std::string_view tag) {
    text = lower(std::move(text));
    if (!tag.empty() && text.find(lower(std::string(tag))) == std::string::npos) return false;
    if (!theme) return true;
    constexpr std::array<std::string_view,8> red{"red", "crimson", "blood", "ruby", "slaughter", "vermelh", "carmesi", "rubi"};
    constexpr std::array<std::string_view,8> blue{"blue", "cobalt", "sapphire", "aqua", "azul", "safira", "cobalto", "cerulean"};
    const auto& tags = theme == 1 ? red : blue;
    return std::any_of(tags.begin(), tags.end(), [&](auto word){ return text.find(word) != std::string::npos; });
}
}
