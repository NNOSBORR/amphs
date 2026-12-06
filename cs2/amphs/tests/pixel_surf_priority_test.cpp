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
 for(float level:{top,-80.f}) solve(std::array<plane,4>{{{{-1,0,0},-7.5f},{c,d::surf_dot(c,{8,0,level})},{{0,0,-1},-level+4},{{1,0,0},9}}});
 if(upstream_floor) solve(std::array<plane,4>{{{{-1,0,0},0},{{1,0,0},1},{{0,0,1},0},{{0,0,-1},4}}});
 r.all_solid=solid;if(best<=1)r.fraction=best;return r;
}
int main(){
    upstream_floor=false;top=0;
    const d::surf_physics physics{800,12,250,30,1,.7f};
    d::pixel_plan_inputs in{};
    in.origin={-3,0,30};in.velocity={21,30,0};in.physics=physics;
    d::pixel_target target{{-1,0,0},-8,{8,-128,1},true,true,{8,128,1}};
    in.targets=&target;in.target_count=1;
    const auto neutral=[](int,auto,auto){return math::vector3{};};
    // Two actual grooves share a wall. Coasting misses the upper groove,
    // then catches the lower one much later; steering reaches the upper one.
    const auto user=d::simulate_pixel_hold(in.origin,in.velocity,physics,{},64,256,sweep,neutral);
    assert(user.held && user.ticks==34);
    for(bool previous_constant:{false,true}) {
        d::pixel_planner_memory memory{};
        if(previous_constant) {memory.pawn=1;memory.command=1;memory.has_last=true;}
        const auto plan=d::find_pixel_hold_plan(in,memory,1,previous_constant?2:1,sweep);
        assert(plan.best.valid && plan.best.option.kind==d::pixel_option_kind::approach);
        assert(plan.best.forecast.ticks==18 && !plan.locked && plan.traces<=256);
    }
    // If the budget ends after verifying coasting, retain that valid fallback
    // instead of emitting a partially checked approach or dropping all input.
    in.budget=user.traces;
    d::pixel_planner_memory fallback_memory{};
    const auto fallback=d::find_pixel_hold_plan(in,fallback_memory,1,1,sweep);
    assert(fallback.best.valid && fallback.best.option.kind==d::pixel_option_kind::constant);
    assert(fallback.best.forecast.ticks==34 && fallback.traces<=in.budget);

    // A floor blocking command one must not trigger 64 expensive future
    // steering calculations before the very first collision trace.
    int controls=0;
    const auto control=[&](int,auto,auto){++controls;return math::vector3{};};
    const auto floor=[](math::vector3 a,math::vector3 b,float) {
        if(a.z<0) return hit{0,{},true};
        if(b.z<0) return hit{a.z/(a.z-b.z),{0,0,1},false};
        return hit{};
    };
    const auto landed=d::simulate_pixel_hold({0,0,1},{0,0,-100},physics,{},64,256,floor,control);
    assert(landed.landed && !landed.held && landed.ticks==1 && landed.traces==4);
    assert(controls<=5);
    std::cout<<"PASS: steer to upper hold18 over coasting lower hold34; last constant re-ranked; verified fallback retained; near collision evaluates5 controls instead of65\n";
}
