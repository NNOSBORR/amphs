#include <cassert>
#include <cstdlib>
#include <iostream>
namespace math {
struct vector3 { float x{},y{},z{}; vector3 operator+(vector3 v) const {return {x+v.x,y+v.y,z+v.z};} vector3 operator*(float s) const {return {x*s,y*s,z*s};} };
}
#include "../project/core/features/movement/edgebug_state.hpp"
using namespace features::movement::detail;
struct hit { bool all_solid{}; float fraction{1}; math::vector3 normal{}; };
int main() {
    _set_error_mode(_OUT_TO_STDERR); _set_abort_behavior(0,_WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    // Landing is the end of this fall. end() must not re-arm a cooldown after
    // begin() cleared it, even when an automatic action ran in the previous tick.
    edgebug_machine machine;
    machine.begin(false,false); machine.end(true,8);
    machine.begin(false,true); machine.end(false,8);
    assert(!machine.muted());
    machine.begin(false,false); assert(!machine.muted());
    // Live origin/hull already contain the current crouch amount. A forecast
    // starts at that position; only the remaining change may lift it again.
    const duck_ramp partial{9.f,.5f,8.f};
    assert(partial.offset_at(0)==0.f);
    assert(partial.offset_at(4)==9.f);
    const duck_ramp done{0.f,1.f,8.f};
    assert(done.offset_at(20)==0.f);
    // A natural slip before this assist touched a command is not its success.
    machine={}; machine.begin(true,false); machine.end(true,8);
    assert(machine.hits==0);
    machine={};
    assert(!machine.observe(1,1,10.f,false,0.f)); machine.begin(false,false);
    assert(!machine.observe(1,2,-6.25f,false,0.f));
    assert(!machine.observe(1,3,-100.f,false,0.f)); machine.begin(false,false);
    assert(machine.observe(1,4,-6.25f,false,0.f));
    assert(!machine.observe(2,5,-6.25f,false,0.f));
    assert(!machine.observe(2,10,-6.25f,false,0.f));
    // A sweep and its support query share one hard trace budget.
    int calls=0;
    const auto floor=[&](math::vector3 a, math::vector3 b) {
        ++calls; hit h;
        if(b.z<a.z && b.z<=0.f) {h.fraction=std::clamp(a.z/(a.z-b.z),0.f,1.f);h.normal={0,0,1};}
        return h;
    };
    forecast_slip({0,0,.1f},{20,0,-100},800,.7f,{},8,1,floor,floor);
    assert(calls<=1);
    // A sweep can miss the floor while the ground categorization reaches it.
    // Waiting for a move collision used to forecast a later, impossible slip.
    const auto snap=forecast_slip({0,0,3.f},{20,0,-100},800,.7f,{},8,96,floor,floor);
    assert(snap.landed && !snap.hit && snap.ticks==1);
    // Invalid normals and zero-progress tangent traces are unknown geometry.
    for(const math::vector3 normal : {math::vector3{0,0,0},math::vector3{0,0,2},math::vector3{0,1,0}}) {
        const auto invalid=[&](auto,auto){return hit{false,0,normal};};
        const auto forecast=forecast_slip({0,0,3},{20,0,-100},800,.7f,{},8,96,invalid,floor);
        assert(!forecast.hit && !forecast.landed);
    }
    // Three contacts must not exhaust a two-bump model. The third contact is
    // an inclined plane; the path then clears the floor, without false support.
    int bumps=0;
    const auto three=[&](auto,auto) {
        switch(bumps++) {
        case 0:return hit{false,.2f,{-1,0,0}};
        case 1:return hit{false,.2f,{0,-1,0}};
        case 2:return hit{false,.2f,{0,0,1}};
        default:return hit{};
        }
    };
    const auto clear=[](auto,auto){return hit{};};
    const auto multi=forecast_slip({0,0,3},{20,20,-100},800,.7f,{},1,96,three,clear);
    assert(bumps==4 && multi.hit && multi.ticks==1);
    // A wall at a jump apex does not constitute an arrested fall.
    int wall_calls=0;
    const auto wall=[&](auto,auto){return wall_calls++==0 ? hit{false,.5f,{-1,0,0}} : hit{};};
    const auto apex=forecast_slip({0,0,100},{20,0,6.25f},800,.7f,{},1,96,wall,clear);
    assert(!apex.hit && !apex.landed);
    // A digital yaw pulse and its neutral tail use identical time integration.
    air_input pulse{};pulse.wish_dir={1,0,0};pulse.accelerate=1; pulse.max_speed=250;
    pulse.duration=63.f/64.f;
    const auto pulsed=forecast_slip({0,0,100},{0,0,-100},800,.7f,{},1,96,clear,clear,pulse);
    assert(pulsed.path_count==2);
    assert(std::fabs(pulsed.path[1].x-250.f/64.f*pulse.duration/64.f*(1.f-.5f*pulse.duration))<.00001f);
    assert(std::fabs(pulsed.path[1].z-(100.f-106.25f/64.f))<.00001f);
    for(int budget=0;budget<12;++budget) {
        int total=0;const auto trace=[&](auto a,auto b){++total;return floor(a,b);};
        forecast_slip({0,0,3},{20,0,-100},800,.7f,{},8,budget,trace,trace,pulse);
        assert(total<=budget);
    }
    // A target has a fixed region, normal and deadline, not just a wish direction.
    edgebug_candidate plan{};plan.valid=plan.steered=plan.target_valid=true;
    plan.planned_command=10;plan.deadline=14;plan.next_position={10,20,30};
    plan.target_position={12,20,0};plan.target_normal={0,0,1};
    assert(edge_lock_live(plan,11,{10,20,30}));
    assert(!edge_lock_live(plan,12,{10,20,30})); // sequence gap
    assert(!edge_lock_live(plan,11,{100,20,30})); // teleport/model divergence
    plan.deadline=10;assert(!edge_lock_live(plan,11,{10,20,30}));
    slip_forecast target{};target.hit=target.contact_valid=true;
    target.contact_position={13,20,0};target.contact_normal={0,0,1};
    assert(same_edge_target(plan,target));
    target.contact_position.z=2;assert(!same_edge_target(plan,target));
    target.contact_position={30,20,0};assert(!same_edge_target(plan,target));
    target.contact_position=plan.target_position;target.contact_normal={1,0,0};
    assert(!same_edge_target(plan,target));
    std::cout<<"PASS: forecast contacts, ground categorization, strict budgets and bounded target lifetime\n";
}

