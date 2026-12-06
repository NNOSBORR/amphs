#pragma once
#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>

namespace features::esp::indicator_layout {
struct point { float x, y; };
inline std::optional<float> bearing(float dx,float dy,float yaw_degrees)
{
    if(!std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(yaw_degrees) ||
        dx*dx+dy*dy<1.0f) return std::nullopt;
    return yaw_degrees*std::numbers::pi_v<float>/180.0f-std::atan2(dy,dx)-std::numbers::pi_v<float>*.5f;
}
inline point offscreen(float width, float height, float angle, float radius_x,
    float radius_y, float size, float arrow_length)
{
    const float margin=std::clamp(size,12.0f,40.0f)+std::clamp(arrow_length,6.0f,26.0f)+32.0f;
    const float rx=std::max(0.0f,std::min(radius_x,width*.5f-margin));
    const float ry=std::max(0.0f,std::min(radius_y,height*.5f-margin-20.0f));
    return {width*.5f+std::cos(angle)*rx,height*.5f+std::sin(angle)*ry};
}
struct damage { int hp; bool primary_self; bool secondary_self; };
inline damage select_damage(int self, int enemy)
{
    const bool primary_self=self>=0 && (enemy<0 || (enemy==0 && self>0));
    return {std::max(0,primary_self?self:enemy),primary_self,!primary_self && self>0};
}
}
