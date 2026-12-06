#pragma once
#include <algorithm>
#include <cmath>

namespace features::world::postfx_detail {
    // Short exposure, expressed in seconds instead of a history weight per
    // frame. At maximum strength the old image decays below 1% in 150ms.
    inline float history_weight( float amount, float elapsed )
    {
        if ( !std::isfinite( amount ) || !std::isfinite( elapsed ) || elapsed <= 0.0f || elapsed > 0.1f )
            return 0.0f;
        const float strength = std::clamp( amount / 0.95f, 0.0f, 1.0f );
        const float persistence = 0.032f * strength * strength;
        return persistence > 0.0001f ? std::exp( -elapsed / persistence ) : 0.0f;
    }
}
