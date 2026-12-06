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
bool upstream_floor=false; bool groove=true; bool ground=false;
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
 if(groove) solve(std::array<plane,4>{{{{-1,0,0},-7.5f},{c,d::surf_dot(c,{8,0,top})},{{0,0,-1},-top+4},{{1,0,0},9}}});
 if(upstream_floor) solve(std::array<plane,4>{{{{-1,0,0},0},{{1,0,0},1},{{0,0,1},0},{{0,0,-1},4}}});
 if(ground) solve(std::array<plane,1>{{{{0,0,1},0}}}); r.all_solid=solid;if(best<=1)r.fraction=best;return r;
}
int main() {
    top=0;
    const d::surf_physics physics{800,12,250,30,1,.7f};
    d::pixel_target contact{{-1,0,0},-8,{8,0,.1f},false};
    d::pixel_plan_inputs in{};
    in.origin={7.96875f,0,.1f};in.velocity={-1,177.2658f,-100};
    in.physics=physics;in.magic=27.866333f;in.local_contact=&contact;
    in.targets=&contact;in.target_count=1;
    // Fixed convex solids represent the Minkowski-expanded full player hull.
    // Native contact skin is 1/32. The prior approach target filter discards
    // this already touched face (gap <= .05), leaving generic camera keys.
    // Neutral predicts a later catch; the wall-relative, velocity-dependent
    // control catches now and is evaluated before spending the search budget.
    const auto neutral=d::simulate_pixel_hold(in.origin,in.velocity,physics,{},8,96,sweep,
        [](int,auto,auto){return math::vector3{};});
    assert(neutral.held && neutral.ticks==2);
    for(float yaw:{0.f,17.f,90.f,177.f,270.f}) {
        in.view_yaw=yaw;
        d::pixel_planner_memory memory{};
        const auto chosen=d::find_pixel_hold_plan(in,memory,1,1,sweep);
        assert(chosen.best.valid && chosen.best.option.local);
        assert(chosen.best.forecast.ticks==1 && chosen.best.forecast.next_valid);
        assert(chosen.traces<=in.budget && chosen.evaluated==1);
        const auto expected=d::pixel_approach_wish(contact,1,.5f,1,in.origin,in.velocity,physics,yaw,in.magic);
        assert(std::hypot(chosen.best.wish.x-expected.x,chosen.best.wish.y-expected.y)<1.e-5f);
        // Cached contact never licenses a command after the supporting groove
        // disappears. A plain vertical wall must fail the same hold rule.
        groove=false;
        const auto lost=d::find_pixel_hold_plan(in,memory,1,2,sweep);
        assert(!lost.best.valid && !memory.has_last && lost.traces<=in.budget);
        groove=true;
    }
    // A nearby wall and a grounded floor are not an airborne Texture slide.
    ground=true;groove=false;
    d::pixel_planner_memory memory{};
    const auto landed=d::find_pixel_hold_plan(in,memory,1,1,sweep);
    assert(!landed.best.valid);
    ground=false;groove=true;
    // Budget too small to prove two consecutive clips cannot emit a wish.
    in.budget=1;memory={};
    const auto short_budget=d::find_pixel_hold_plan(in,memory,1,1,sweep);
    assert(!short_budget.best.valid && short_budget.traces<=1);
    std::cout<<"PASS: Texture dynamic native-skin contact precedes later neutral; camera-independent wish; lost groove, grounded floor, insufficient budget reject\n";
}


