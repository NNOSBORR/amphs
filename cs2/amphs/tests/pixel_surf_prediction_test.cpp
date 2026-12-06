#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <optional>
namespace math {
    struct vector3 {
        float x{},y{},z{};
        vector3 operator+(vector3 v) const {return {x+v.x,y+v.y,z+v.z};}
        vector3 operator*(float f) const {return {x*f,y*f,z*f};}
    };
}
#include "../project/core/features/movement/pixel_surf_prediction.hpp"
namespace d=features::movement::detail;
struct hit {float fraction{1}; math::vector3 normal{}; std::uint8_t all_solid{};};

int main() {
    _set_error_mode(_OUT_TO_STDERR);
    _set_abort_behavior(0,_WRITE_ABORT_MSG|_CALL_REPORTFAULT);
    const d::surf_physics physics{800,12,250,30,1,0.7f};
    const d::surf_control along{0,0.4f,0,0};
    // Constructed seam: only the outside of the player hull overlaps the
    // shelf. This tests the forecast, not CS2's manifold/ground classification.
    int calls=0;
    auto seam=[&](math::vector3 from,math::vector3 to,bool inner)->std::optional<hit> {
        ++calls;
        hit h;
        if (!inner && to.z<from.z && to.z<=-0.01f) {
            h.fraction=std::clamp((-0.01f-from.z)/(to.z-from.z),0.0f,1.0f);
            h.normal={0,0,1};
        }
        return h;
    };
    auto caught=d::forecast_surf({0,0,0},{0,80,-60},along,0,physics,seam);
    assert(caught.valid && caught.catchable && caught.contacts>=2);
    assert(std::fabs(caught.origin.z+0.01f)<0.000001f && caught.origin.y>0);
    assert(calls<=18);
    auto open=[](math::vector3,math::vector3,bool)->std::optional<hit>{return hit{};};
    auto falling=d::forecast_surf({0,0,0},{0,80,-60},along,0,physics,open);
    assert(falling.valid && !falling.catchable && falling.contacts==0);
    assert(std::fabs(falling.origin.z-(-60.0f/32-400.0f/(32*32)))<0.000001f);
    assert(falling.velocity.z==-85.0f);
    // An apex or an isolated vel.z matching half gravity is not a catch.
    for (float z:{0.0f,-6.25f,-1.0f})
        assert(!d::forecast_surf({},{0,80,z},along,0,physics,open).catchable);
    auto ground=[&](math::vector3 from,math::vector3 to,bool inner)->std::optional<hit> {
        if (inner) return hit{0.5f,{0,0,1},0};
        return seam(from,to,false);
    };
    assert(!d::forecast_surf({},{0,80,-60},along,0,physics,ground).catchable);
    // An initial collision followed by an ordinary fall must not latch.
    int contacts=0;
    auto single=[&](math::vector3 from,math::vector3 to,bool inner)->std::optional<hit> {
        if (!inner && contacts++==0) return seam(from,to,false);
        return hit{};
    };
    assert(!d::forecast_surf({},{0,80,-60},along,0,physics,single).catchable);
    // Reject interrupted forecasts at every possible call boundary.
    for (int limit=0;limit<6;++limit) {
        int count=0;
        auto interrupted=[&](math::vector3 from,math::vector3 to,bool inner)->std::optional<hit> {
            if (count++>=limit) return std::nullopt;
            return seam(from,to,inner);
        };
        assert(!d::forecast_surf({},{0,80,-60},along,0,physics,interrupted).valid);
    }
    for (int mode=0;mode<5;++mode) {
        auto invalid=[&](math::vector3,math::vector3,bool)->std::optional<hit> {
            if (mode==0) return hit{0,{},1};
            if (mode==1) return hit{std::numeric_limits<float>::quiet_NaN(),{},0};
            if (mode==2) return hit{0,{},0};
            if (mode==3) return hit{0,{-1,0,0},0}; // tangent, zero progress
            return hit{2,{},0};
        };
        assert(!d::forecast_surf({},{0,80,-60},along,0,physics,invalid).valid);
    }
    // Neutral portions of digital pulses still receive gravity and collision.
    auto pulse=d::make_surf_control(0,0.4f,0,true);
    auto pulse_fall=d::forecast_surf({},{0,80,-60},pulse,0,physics,open);
    assert(pulse_fall.valid && !pulse_fall.catchable);
    assert(std::fabs(pulse_fall.origin.z-falling.origin.z)<0.000001f);
    assert(pulse_fall.velocity.z==falling.velocity.z);
    std::cout<<"PASS: seam forecast, broad floor rejection, freefall/apex, interrupted/invalid sweeps, digital pulse gravity\n";
}
