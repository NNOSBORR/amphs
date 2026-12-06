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
 solve(std::array<plane,2>{{{{-1,0,0},-8},{{0,0,1},0}}});
 float len=std::sqrt(5.f); math::vector3 c{2/len,0,1/len};
 solve(std::array<plane,4>{{{{-1,0,0},-7.5f},{c,d::surf_dot(c,{8,0,top})},{{0,0,-1},-top+4},{{1,0,0},9}}});
 if(upstream_floor) solve(std::array<plane,4>{{{{-1,0,0},0},{{1,0,0},1},{{0,0,1},0},{{0,0,-1},4}}});
 r.all_solid=solid;if(best<=1)r.fraction=best;return r;
}
int main() {
    upstream_floor=false;top=-1;
    const d::surf_physics physics{800,12,250,30,1,.7f};
    d::pixel_target target{{-1,0,0},-8,{8,-128,0},true,true,{8,128,0}};
    d::pixel_plan_inputs in{};
    in.origin={14,0,4};in.velocity={100,60,286.766f};in.physics=physics;
    in.targets=&target;in.target_count=1;in.budget=256;in.deadline_us=0;
    // A jump toward the groove is reachable from exactly the same live state
    // regardless of which generic key the previous command last considered.
    // Previously cursors 1, 2 and 3 spent all 256 traces on generic options
    // before getting back to the validated ledge option at array index zero.
    for(int cursor=0;cursor<11;++cursor) {
        d::pixel_planner_memory memory{};memory.cursor=cursor;
        const auto plan=d::find_pixel_hold_plan(in,memory,1,1,sweep);
        assert(plan.best.valid && plan.best.option.kind==d::pixel_option_kind::approach);
        assert(plan.best.option.target.ledge && plan.traces<=in.budget);
    }
    // Search rotation must remain well-defined when no ledge group exists.
    in.targets=nullptr;in.target_count=0;
    d::pixel_planner_memory memory{};memory.cursor=7;
    const auto generic=d::find_pixel_hold_plan(in,memory,1,1,sweep);
    assert(generic.traces<=in.budget && generic.evaluated>0);
    // Contact halfway through THIS command must use only the before-move
    // acceleration portion. The deferred half cannot improve that arrival.
    // Evaluate emitted steering against an independent native-order oracle,
    // without calling air_input or copying the controller's cost helper.
    const d::pixel_target immediate{{1,0,0},0,{0,0,0},false};
    const auto wish=d::pixel_approach_wish(immediate,1,.5f,1,{.2f,0,1},{0,100,0},physics,0,29.933001f);
    const auto arrival_cost=[](math::vector3 w) {
        const float add=30.f-100.f*w.y;
        const float before=std::min(std::max(0.f,add),23.4375f);
        const float error_x=-33.6f-w.x*before,error_y=-w.y*before;
        return error_x*error_x+.01f*error_y*error_y;
    };
    float coarse_best=1.e9f;
    for(int i=0;i<32;++i) {
        const float angle=static_cast<float>(i)*std::numbers::pi_v<float>/16.f;
        coarse_best=std::min(coarse_best,arrival_cost({std::cos(angle),std::sin(angle),0}));
    }
    assert(arrival_cost(wish)<=coarse_best+.01f);
    std::cout<<"PASS: every search cursor considers reachable ledge; native before-move arrival steering; budget unchanged\n";
}
