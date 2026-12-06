#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace features::preview {
    struct viewport_size { std::uint32_t width, height; };

    // Quantize the long edge only; independent axis rounding changes the
    // vertical-FOV framing and makes a wide weapon preview visibly stretch.
    [[nodiscard]] inline viewport_size render_viewport(std::uint32_t w, std::uint32_t h, float factor) {
        if (w < 32 || h < 32) { w = 1024; h = 768; }
        if (!std::isfinite(factor)) factor = 1.f;
        factor = std::clamp(factor, 1.f, 4.f);
        const float longest = static_cast<float>(std::max(w, h));
        const auto edge = std::clamp(static_cast<std::uint32_t>(
            std::min(longest * factor, 2048.f) + 16.f) / 32u * 32u, 128u, 2048u);
        const auto scale = static_cast<float>(edge) / longest;
        return {std::max(1u, static_cast<std::uint32_t>(std::lround(w * scale))),
                std::max(1u, static_cast<std::uint32_t>(std::lround(h * scale)))};
    }
}
