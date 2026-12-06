#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <iostream>
namespace math {struct vector3 {float x{},y{},z{}; vector3 operator+(vector3 b)const{return {x+b.x,y+b.y,z+b.z};} vector3 operator*(float f)const{return {x*f,y*f,z*f};}};}
#include "../project/core/features/movement/pixel_surf_forecast.hpp"
namespace d=features::movement::detail;
struct hit {float fraction{1}; math::vector3 normal{}; bool all_solid{};};
float top=-10;
bool upstream_floor=true;
hit sweep(math::vector3 s,math::vector3 e,float) {
 struct plane {math::vector3 n;float c;};
 hit r; float best=2; bool solid=false;
 auto solve=[&](auto planes) {float t0=0,t1=1;math::vector3 n{};bool entered=false;
  for(auto p:planes) {float ds=d::surf_dot(s,p.n)-p.c,de=d::surf_dot(e,p.n)-p.c;
   if(ds>=-1e-4f&&de>=-1e-4f)return;if(ds< -1e-4f&&de< -1e-4f)continue;
   float t=std::clamp(ds/(ds-de),0.f,1.f);if(ds>=-1e-4f){if(t>=t0){t0=t;n=p.n;entered=true;}}else t1=std::min(t1,t);}
  if(!entered){solid=true;return;}if(t0>t1)return;if(t0<best){best=t0;r.normal=n;}
 };
 solve(std::array<plane,1>{{{{-1,0,0},-8}}});
 float len=std::sqrt(5.f); math::vector3 c{2/len,0,1/len};
 solve(std::array<plane,4>{{{{-1,0,0},-7.5f},{c,d::surf_dot(c,{8,0,top})},{{0,0,-1},-top+4},{{1,0,0},9}}});
 if(upstream_floor) solve(std::array<plane,4>{{{{-1,0,0},0},{{1,0,0},1},{{0,0,1},0},{{0,0,-1},4}}});
 r.all_solid=solid;if(best<=1)r.fraction=best;return r;
}
int main() {
    const d::surf_physics physics{800,12,250,30,1,.7f};
    const math::vector3 origin{-.5f,0,1.2f},velocity{56,0,-5};
    const auto control=[](int,auto,auto){return math::vector3{1,0,0};};
    // All hits come from intersections with fixed convex solids. The tiny
    // upstream platform never intersects a coarse four-command movement
    // chord, but the FIRST actual command ends inside its ground-snap range.
    // A later groove can hold the airborne path, only if that floor is absent.
    const auto forecast=[&](int budget=256) {
        return d::simulate_pixel_hold(origin,velocity,physics,{},64,budget,sweep,control);
    };
    upstream_floor=false;
    // Native 1/32 clip separation consumes four bumps at the first impact.
    // The residual fall is arrested on the following command, giving the
    // first sustained hold at 12 (zero-skin projection previously gave 11).
    const auto reachable=forecast();
    assert(reachable.held && !reachable.landed && reachable.ticks==12);
    assert(reachable.traces<=256 && reachable.next_valid);
    assert(std::fabs(reachable.next_position.x-.375f)<.00001f);
    assert(std::fabs(reachable.next_position.z-1.02421875f)<.00001f);
    upstream_floor=true;
    const auto grounded=forecast();
    assert(!grounded.held && grounded.landed && grounded.ticks==1);
    assert(grounded.traces<=256);
    // Budget exhaustion must never keep the coarse false positive. A fully
    // verified valid hold may still be returned whenever it fits the budget.
    for(int budget=1;budget<=256;++budget) {
        const auto rejected=forecast(budget);
        assert(!rejected.held && rejected.traces<=budget);
    }
    // The user's current key reaches this lower groove in 58 commands,
    // beyond the 48-command constant-input commit window. That forecast is
    // pending, so it must not monopolize the search before approach options.
    upstream_floor=false;top=-100;
    d::pixel_plan_inputs in{};
    in.physics=physics;in.origin={-35,0,1.2f};in.velocity={56,0,240};in.user_wish={1,0,0};
    d::pixel_planner_memory memory{};
    const auto pending=d::find_pixel_hold_plan(in,memory,1,1,sweep);
    assert(pending.pending.valid && pending.pending.forecast.ticks==58);
    assert(!pending.self && pending.evaluated>1 && pending.traces<=in.budget);
    std::cout<<"PASS: airborne lip accepted; prior ground snap rejects coarse false hold; trace budget enforced; pending user path continues search; next position verified\n";
}

