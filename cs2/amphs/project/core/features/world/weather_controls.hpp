#pragma once
#include <algorithm>
#include <cmath>

namespace world_weather {
    struct controls { float quantity; float speed; float size; };
    inline controls sanitize_controls(float quantity_percent, float speed, float size = 1.0f) {
        return {
            std::isfinite(quantity_percent) ? std::clamp(quantity_percent, 10.0f, 300.0f) / 100.0f : 1.0f,
            std::isfinite(speed) ? std::clamp(speed, 0.1f, 3.0f) : 1.0f,
            std::isfinite(size) ? std::clamp(size, 0.25f, 3.0f) : 1.0f
        };
    }
}
