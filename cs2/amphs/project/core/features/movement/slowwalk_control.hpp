#pragma once
#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>
#include <utility>
#include "pixel_surf_control.hpp"
namespace features::movement::detail {
    // Solve one grounded acceleration slice after friction. A digital pulse
    // represents its duration, so input quantization cannot turn 33% into 100%.
    inline std::optional<std::pair<float,float>> slowwalk_correction(float wish_x,float wish_y,
        float vx,float vy,float max_speed,float accel,float friction,float stop_speed,float surface) {
        const float values[]={wish_x,wish_y,vx,vy,max_speed,accel,friction,stop_speed,surface};
        for (float v:values) if (!std::isfinite(v)) return {};
        if (max_speed<=0 || accel<=0 || friction<0 || stop_speed<0 || surface<=0) return {};
        constexpr float dt=1.f/64.f;
        const float speed=std::hypot(vx,vy);
        const float after=std::max(0.f,speed-std::max(speed,stop_speed)*friction*surface*dt);
        const float keep=speed>.001f?after/speed:0.f;
        const float acceleration=accel*max_speed*surface*dt;
        float x=(wish_x*max_speed-vx*keep)/acceleration;
        float y=(wish_y*max_speed-vy*keep)/acceleration;
        const float length=std::hypot(x,y);
        if (length>1.f) {x/=length;y/=length;}
        return std::pair{x,y};
    }

    // sv_quantize_movement_input=1 encoding for a grounded wish expressed in
    // the COMMAND frame (forward, left). The server ignores subtick yaw_delta
    // for direction (measured on Edge Bug 2026-09-25) — encoding "forward key +
    // yaw_delta" made slowwalk walk forward whatever W/A/S/D was held. So the
    // direction is the nearest of the 8 key combinations, with no rotation (the
    // command yaw is the aim and must not move), and the size is the pulse
    // duration: the wish projected on that key direction, in 1/64 of a tick.
    inline surf_control slowwalk_key_control(float forward,float left) {
        if (!std::isfinite(forward) || !std::isfinite(left)) return {};
        if (std::hypot(forward,left)<.000001f) return {};
        // index: 0 W, 1 W+A, 2 A, 3 S+A, 4 S, 5 S+D, 6 D, 7 W+D
        constexpr float keys[8][2]={{1,0},{1,1},{0,1},{-1,1},{-1,0},{-1,-1},{0,-1},{1,-1}};
        const float angle=std::atan2(left,forward)/(std::numbers::pi_v<float>/4.f);
        const int index=(static_cast<int>(std::lround(angle))%8+8)%8;
        const float kf=keys[index][0],kl=keys[index][1];
        const float projection=(forward*kf+left*kl)/std::hypot(kf,kl);
        const float slices=std::clamp(std::round(projection*64.f),1.f,64.f);
        return {kf,kl,0.f,slices>=64.f ? 0.f : slices/64.f};
    }
}
