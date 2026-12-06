#pragma once
#include <cmath>
#include <cstdint>

namespace features::esp::player_visibility {
inline bool enabled(bool master,bool known)
{
    return master && known;
}
inline bool trace_visible(std::uintptr_t hit,std::uintptr_t target,float fraction,bool all_solid)
{
    // An obstruction near the target is still an obstruction, not a clear ray.
    return !all_solid && std::isfinite(fraction) && fraction>=0 && fraction<=1 &&
        ((target && hit==target) || fraction>=0.9999f);
}
template<class Color> Color color(bool visible,const Color& visible_color,const Color& invisible_color)
{
    return visible?visible_color:invisible_color;
}
}
