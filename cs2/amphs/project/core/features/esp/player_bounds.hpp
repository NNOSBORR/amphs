#pragma once
#include "item_geometry.hpp"

namespace features::esp::player_bounds
{
    // A player hull is axis-aligned. Project all corners with a single immutable
    // camera/viewport snapshot; never query the live camera inside the loop.
    inline item_geometry::rect project(item_geometry::vec3 mins, item_geometry::vec3 maxs,
        item_geometry::vec3 origin, const item_geometry::matrix& camera, float width, float height)
    {
        if (!std::isfinite(width) || !std::isfinite(height) || width <= 0 || height <= 0 ||
            mins.x >= maxs.x || mins.y >= maxs.y || mins.z >= maxs.z) return {};

        const auto box = item_geometry::project(mins, maxs, origin, {}, camera, width, height);
        if (!box.valid) return {};

        const auto w = box.right - box.left, h = box.bottom - box.top;
        // Preserve the existing conservative render budget. These are safety
        // limits, not a claim about a player's physical perspective aspect ratio.
        if (!std::isfinite(w) || !std::isfinite(h) ||
            w > width * 3.0f || h > height * 3.0f || h > w * 6.0f || w > h * 6.0f)
            return {};
        if (box.right <= 0 || box.bottom <= 0 || box.left >= width || box.top >= height)
            return {};

        // Keep true endpoints for both the outline and attached labels. Clamping
        // endpoints relocates edges/corners and changes the label anchor. The
        // renderer clips the original geometry to the viewport instead.
        return box;
    }
}
