#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include "pixel_surf_control.hpp"

namespace features::movement::detail {
    // A bounded geometric forecast, not a replay of CS2's prediction state.
    // Trace is supplied by the caller so every sweep shares the same budget.
    struct surf_physics {
        float gravity{}, acceleration{}, max_speed{}, air_wish{}, friction{}, standable{0.7f};
    };
    struct surf_forecast {
        bool valid{}, catchable{};
        math::vector3 origin{}, velocity{};
        float score{};
        int contacts{};
    };
    inline float surf_dot( math::vector3 a, math::vector3 b ) {
        return a.x*b.x + a.y*b.y + a.z*b.z;
    }
    inline math::vector3 surf_sub( math::vector3 a, math::vector3 b ) {
        return {a.x-b.x,a.y-b.y,a.z-b.z};
    }
    inline math::vector3 surf_clip( math::vector3 velocity, math::vector3 normal ) {
        const float into = std::min( surf_dot( velocity, normal ), 0.0f );
        return surf_sub( velocity, normal * into );
    }
    inline bool surf_finite( math::vector3 v ) {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    }

    // Correct cross-edge drift without cancelling velocity/input along a
    // straight lip. At a corner both axes need control to avoid overshooting.
    inline math::vector3 surf_target_input(math::vector3 error, math::vector3 velocity,
        math::vector3 normal, math::vector3 wish, bool corner, const surf_physics& physics) {
        constexpr float horizon=2.f/64.f;
        const float acceleration=physics.acceleration*physics.max_speed*physics.friction/64.f;
        math::vector3 input{};
        if (corner) {
            input.x=(std::clamp(error.x/horizon,-physics.air_wish,physics.air_wish)-velocity.x)/acceleration;
            input.y=(std::clamp(error.y/horizon,-physics.air_wish,physics.air_wish)-velocity.y)/acceleration;
        } else {
            const float correction=(std::clamp(surf_dot(error,normal)/horizon,-physics.air_wish,physics.air_wish)
                -surf_dot(velocity,normal))/acceleration;
            input=surf_sub(wish,normal*surf_dot(wish,normal))+normal*correction;
            // Air acceleration is capped along the entire wish direction.
            // With high along-edge speed, mixing in forward intent can make
            // add-speed <= 0 and suppress the lateral correction altogether.
            // A perpendicular input changes cross-edge speed while existing
            // tangential momentum continues through the collision sweep.
            const float length=std::hypot(input.x,input.y);
            if (std::fabs(correction)>1.e-6f && length>1.e-6f
                && surf_dot(velocity,input)*(1.f/length)>=physics.air_wish)
                input=normal*correction;
        }
        input.z=0.f;
        return input*(1.f/std::max(std::hypot(input.x,input.y),1.f));
    }

    template<class Trace>
    surf_forecast forecast_surf( math::vector3 origin, math::vector3 velocity,
        const surf_control& control, float view_yaw, const surf_physics& physics, Trace&& trace )
    {
        surf_forecast out{};
        if (!surf_finite(origin) || !surf_finite(velocity) || velocity.z > 0.0f
            || !std::isfinite(physics.gravity) || physics.gravity <= 0.0f
            || !std::isfinite(physics.acceleration) || physics.acceleration <= 0.0f
            || !std::isfinite(physics.max_speed) || physics.max_speed <= 0.0f
            || !std::isfinite(physics.air_wish) || physics.air_wish <= 0.0f
            || !std::isfinite(physics.friction) || physics.friction <= 0.0f
            || !std::isfinite(physics.standable) || physics.standable<=0.0f || physics.standable>1.0f)
            return out;
        constexpr float dt = 1.0f / 64.0f;
        const float initial_z = origin.z;
        const float initial_vz = velocity.z;
        const float radians = (view_yaw + control.yaw_delta) * std::numbers::pi_v<float> / 180.0f;
        const float wx = std::cos(radians)*control.forward - std::sin(radians)*control.left;
        const float wy = std::sin(radians)*control.forward + std::cos(radians)*control.left;
        const float magnitude = std::hypot(wx,wy);
        if (!std::isfinite(magnitude) || !std::isfinite(control.release_when)
            || control.release_when < 0.0f || control.release_when >= 1.0f) return out;
        const float wish_speed = physics.max_speed * std::min(magnitude,1.0f);
        const math::vector3 wish = magnitude > 0.000001f ? math::vector3{wx/magnitude,wy/magnitude,0} : math::vector3{};
        bool arrested = false;
        for (int tick=0; tick<2; ++tick) {
            const float previous_z = origin.z;
            velocity.z -= physics.gravity * dt * 0.5f;
            const int segments = control.release_when > 0.0f ? 2 : 1;
            for (int segment=0; segment<segments; ++segment) {
                float remaining = dt * (segments == 1 ? 1.0f : segment == 0 ? control.release_when : 1.0f-control.release_when);
                if (segment == 0 && magnitude > 0.000001f) {
                    const float add = std::min(wish_speed,physics.air_wish) - surf_dot(velocity,wish);
                    if (add > 0.0f)
                        velocity = velocity + wish * std::min(add,physics.acceleration*wish_speed*physics.friction*remaining);
                }
                std::array<math::vector3,4> planes{};
                int plane_count=0;
                for (int bump=0; bump<4 && remaining>0.0000001f; ++bump) {
                    const auto end = origin + velocity*remaining;
                    const auto hit = trace(origin,end,false);
                    if (!hit || hit->all_solid || !std::isfinite(hit->fraction)
                        || hit->fraction<0.0f || hit->fraction>1.0f) return out;
                    origin = origin + velocity*(remaining*hit->fraction);
                    if (hit->fraction == 1.0f) { remaining=0.0f; break; }
                    const auto normal = hit->normal;
                    const float length2 = surf_dot(normal,normal);
                    if (!surf_finite(normal) || length2<0.9f || length2>1.1f) return out;
                    // A zero-progress trace with no entering velocity must not
                    // turn a stuck/ambiguous hull into a fabricated catch.
                    if (hit->fraction == 0.0f && surf_dot(velocity,normal)>=-0.00001f) return out;
                    remaining *= 1.0f-hit->fraction;
                    if (hit->fraction>0.0f) plane_count=0;
                    planes[plane_count++]=normal;
                    const auto entering = velocity;
                    velocity = surf_clip(velocity,normal);
                    for (int i=0;i<plane_count;++i) {
                        if (surf_dot(velocity,planes[i])>=-0.00001f) continue;
                        velocity=surf_clip(velocity,planes[i]);
                        if (surf_dot(velocity,normal)<-0.00001f) {
                            const auto a=planes[i];
                            math::vector3 crease{a.y*normal.z-a.z*normal.y,a.z*normal.x-a.x*normal.z,a.x*normal.y-a.y*normal.x};
                            const float size=std::sqrt(surf_dot(crease,crease));
                            if (size<0.00001f) return out;
                            crease=crease*(1.0f/size);
                            velocity=crease*surf_dot(entering,crease);
                        }
                    }
                    for (int i=0;i<plane_count;++i)
                        if (surf_dot(velocity,planes[i])<-0.0001f) return out;
                    ++out.contacts;
                    arrested |= entering.z < -0.1f && velocity.z-entering.z > physics.gravity*dt*0.25f;
                }
                // Reaching the bump limit is not evidence of support.
                if (remaining>0.0000001f) return out;
            }
            velocity.z -= physics.gravity*dt*0.5f;
            const auto floor = trace(origin,origin+math::vector3{0,0,-2},true);
            if (!floor || floor->all_solid || !std::isfinite(floor->fraction)
                || floor->fraction<0.0f || floor->fraction>1.0f) return out;
            // The callback uses an inset hull. Broad support is a landing.
            if (floor->fraction<1.0f && (!surf_finite(floor->normal) || floor->normal.z>=physics.standable)) return out;
            if (!surf_finite(origin) || !surf_finite(velocity)) return out;
            if (tick == 1) {
                const float drift=origin.z-previous_z;
                out.catchable = arrested && out.contacts>=2 && std::fabs(drift)<=0.5f
                    && velocity.z<=physics.gravity*dt && velocity.z>=-physics.gravity*dt*4.0f
                    && origin.z<=initial_z+0.5f;
            }
        }
        out.valid=true;
        out.origin=origin;
        out.velocity=velocity;
        const float ballistic=initial_z+initial_vz*(2*dt)-0.5f*physics.gravity*(2*dt)*(2*dt);
        out.score=origin.z-ballistic;
        return out;
    }

    // Confirm from distinct consecutive commands, never from a fixed vel.z.
    // Scalar identity only; it is never dereferenced or used as an engine cache.
    struct surf_contact_history {
        std::uintptr_t identity{};
        std::intptr_t command{};
        math::vector3 origin{},normal{};
        unsigned stable{};
        bool observe(std::uintptr_t pawn, std::intptr_t sequence, math::vector3 position,
            math::vector3 wall, math::vector3 velocity, bool airborne, float gravity=800.f) {
            const auto delta=surf_sub(position,origin);
            // A held pixel may descend by half-gravity each command. Requiring
            // identical height rejected the normal -6.25 u/s -> -0.0977 u/tick
            // sequence. Require sustained slow descent and a matching wall;
            // freefall crosses this speed band for only one command.
            const float max_descent=gravity/128.f+2.f;
            const bool held=airborne && surf_finite(position) && surf_finite(velocity)
                && surf_finite(wall) && std::isfinite(gravity) && gravity>0.f
                && velocity.z<=0.f && velocity.z>=-max_descent
                && delta.z<=.03125f && delta.z>=-max_descent/64.f-.03125f;
            if (pawn==identity && sequence==command) {
                if (!held
                    || surf_dot(delta,delta)>0.000001f || surf_dot(wall,normal)<=0.99f) stable=0;
                return stable>=3;
            }
            const bool continuous=pawn==identity && command>0 && sequence>command && sequence-command==1
                && surf_dot(delta,delta)<4096.0f && surf_dot(wall,normal)>0.99f;
            stable=continuous && held ? std::min(stable+1,64u) : 0;
            identity=pawn;command=sequence;origin=position;normal=wall;
            return stable>=3;
        }
    };
}
