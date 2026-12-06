#pragma once
#include <algorithm>
#include <cmath>
#include "slowwalk_control.hpp"
namespace features::movement::detail {
    // Grounded acceleration goal (CS Accelerate): max(250, m_flMaxspeed) scaled
    // by the weapon (sv_accelerate_use_weapon_speed), duck and scope. Does not
    // depend on the analog magnitude — that is why quick stop brakes with a
    // pulse DURATION and never with a fractional axis (the analog -1/+1 of the
    // usual "counter key" snippet overshoots and jitters around zero).
    inline float quickstop_accel_goal(float max_speed,float weapon_speed,bool use_weapon_speed,bool ducking,bool scoped) {
        float scale=1.f;
        if (use_weapon_speed && !ducking && !scoped) scale=std::min(1.f,weapon_speed/250.f);
        if (ducking) scale=std::min(.34f,scale);
        float goal=std::max(250.f,max_speed)*scale;
        if (scoped && !ducking) goal*=.52f;
        return goal;
    }

    // Two-stage command in the COMMAND frame: press for [0, release_when),
    // rest for [release_when, 1). release_when 0 = press for the whole tick.
    struct quickstop_plan {
        bool active{};
        float press_forward{},press_left{};
        float rest_forward{},rest_left{};
        float release_when{};
    };

    // Brakes only the axes the player is not driving (free_forward/free_left);
    // a held axis keeps hold_* (the user's own input) through the whole tick.
    // velocity is in the command frame (forward, left) BEFORE this tick's
    // friction; accel_tick = sv_accelerate * goal * surface * dt.
    inline quickstop_plan quickstop_control(float v_forward,float v_left,bool free_forward,bool free_left,
        float hold_forward,float hold_left,float accel_tick,float friction,float stop_speed,float surface,bool quantized) {
        const float values[]={v_forward,v_left,hold_forward,hold_left,accel_tick,friction,stop_speed,surface};
        for (float v:values) if (!std::isfinite(v)) return {};
        if ((!free_forward && !free_left) || accel_tick<=0 || friction<0 || stop_speed<0 || surface<=0) return {};
        constexpr float dt=1.f/64.f,min_slice=.5f/64.f;
        // Friction runs before acceleration: whatever it stops by itself needs no
        // input (natural deadband, ~6 u/s at sv_friction 5.2 — no jitter at rest).
        const float speed=std::hypot(v_forward,v_left);
        const float after=std::max(0.f,speed-std::max(speed,stop_speed)*friction*surface*dt);
        const float keep=speed>.001f?after/speed:0.f;
        const float vf=v_forward*keep,vl=v_left*keep;
        quickstop_plan plan{};
        if (free_forward && free_left) {
            const float need_f=-vf/accel_tick,need_l=-vl/accel_tick;
            const float need=std::hypot(need_f,need_l);
            if (need<min_slice) return {};
            if (quantized) {
                // 8 keys + duration (the server reads digital keys there).
                const auto keys=slowwalk_key_control(need_f,need_l);
                if (keys.forward==0.f && keys.left==0.f) return {};
                plan.press_forward=keys.forward;plan.press_left=keys.left;plan.release_when=keys.release_when;
            } else {
                const float slices=std::clamp(std::round(std::min(need,1.f)*64.f),1.f,64.f);
                plan.press_forward=need_f/need;plan.press_left=need_l/need;
                plan.release_when=slices>=64.f?0.f:slices/64.f;
            }
            plan.active=true;
            return plan;
        }
        // One axis held: counter-key on the free one. The combined wishdir is
        // normalized, so the free axis only gets |key|/|wish| of the accel; the
        // speed cap of the diagonal can only take more away (under-brake, which
        // converges over the next ticks instead of overshooting).
        const float held=free_forward?hold_left:hold_forward;
        const float held_key=quantized?(held>0.f?1.f:held<0.f?-1.f:0.f):std::clamp(held,-1.f,1.f);
        const float v_free=free_forward?vf:vl;
        const float share=1.f/std::hypot(1.f,held_key);
        const float duration=std::fabs(v_free)/(accel_tick*share);
        if (duration<min_slice) return {};
        const float slices=std::clamp(std::round(std::min(duration,1.f)*64.f),1.f,64.f);
        const float key=v_free>0.f?-1.f:1.f;
        if (free_forward) {
            plan.press_forward=key;plan.press_left=held_key;
            plan.rest_forward=0.f;plan.rest_left=held_key;
        } else {
            plan.press_forward=held_key;plan.press_left=key;
            plan.rest_forward=held_key;plan.rest_left=0.f;
        }
        plan.release_when=slices>=64.f?0.f:slices/64.f;
        plan.active=true;
        return plan;
    }
}
