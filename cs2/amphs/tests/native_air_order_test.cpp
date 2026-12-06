#include <array>
#include <cassert>
#include <cmath>
#include <iostream>
namespace math {struct vector3 {float x{},y{},z{};vector3 operator+(vector3 b)const{return {x+b.x,y+b.y,z+b.z};}vector3 operator*(float f)const{return {x*f,y*f,z*f};}};}
#include "../project/core/features/movement/edgebug_forecast.hpp"
namespace d=features::movement::detail;
struct hit {float fraction{1};math::vector3 normal{};bool all_solid{};};
bool near(float a,float b){return std::fabs(a-b)<.00001f;}
int main() {
    // Expected numbers are transcribed from client.dll's native order, not
    // obtained from air_input: gain 46.875, first 23.4375, remainder capped
    // by the missing wishspeed. Native AirAccelerate 0x8bfc80 writes first
    // to velocity+0x38 and remainder to +0x114; 0x8e1b9b adds that after move.
    d::air_input air{{1,0,0},12,30,250,1};
    for(float vx:{-100.f,0.f,20.f,40.f}) {
        math::vector3 v{vx,7,0};
        const auto deferred=air.apply_before_move(v,1.f/64.f);
        if(vx==-100.f) {assert(near(v.x,-76.5625f));assert(near(deferred.x,23.4375f));}
        if(vx==0.f) {assert(near(v.x,23.4375f));assert(near(deferred.x,6.5625f));}
        if(vx==20.f) {assert(near(v.x,30.f));assert(near(deferred.x,0.f));}
        if(vx==40.f) {assert(near(v.x,40.f));assert(near(deferred.x,0.f));}
        assert(v.y==7.f && deferred.y==0.f);
    }
    const auto clear=[](auto,auto,float){return hit{};};
    const auto flight=d::forecast_slip({0,0,100},{0,0,0},800,.7f,{},2,16,clear,clear,air);
    assert(flight.path_count==3);
    assert(near(flight.path[1].x,.3662109375f)); // BEFORE gain, not 30/64.
    assert(near(flight.path[2].x,.8349609375f)); // Full final 30u/s carries over.
    assert(near(flight.path[1].z,99.90234375f));
    assert(near(flight.first_gain.x,30.f));
    // Wall is x=.2, no floor. First gain collides during the move; the
    // deferred gain is appended after clipping and is present next command.
    const auto wall=[](math::vector3 a,math::vector3 b,float){
        hit r;if(b.x>a.x && b.x>.2f) {r.fraction=std::clamp((.2f-a.x)/(b.x-a.x),0.f,1.f);r.normal={-1,0,0};}return r;
    };
    const auto clipped=d::forecast_slip({0,0,100},{0,0,0},800,.7f,{},1,16,wall,clear,air);
    const float separated=.2f-.03125f-.03125f*(1.f/64.f-.2f/23.4375f);
    assert(clipped.path_count==2 && near(clipped.path[1].x,separated));
    const auto bounced=d::native_move_clip({-100,20,-4},{1,0,0});
    assert(near(bounced.x,.03125f) && bounced.y==20.f && bounced.z==-4.f);
    // A hit within 1/32u of the initial origin is treated as fraction zero;
    // it cannot advance to the reported hitpoint before separating.
    const auto close_wall=[](math::vector3 a,math::vector3 b,float){
        hit r;if(b.x>a.x && b.x>.01f) {r.fraction=std::clamp((.01f-a.x)/(b.x-a.x),0.f,1.f);r.normal={-1,0,0};}return r;
    };
    const auto near_clip=d::forecast_slip({0,0,100},{0,0,0},800,.7f,{},1,16,close_wall,clear,air);
    assert(near_clip.path_count==2 && near(near_clip.path[1].x,-.03173828125f));
    // TryPlayerMove completes after four bumps with partial travel left.
    // Four half-fraction contacts consume 15/16 of this command: the native
    // loop keeps the last origin (0x8e9477), rather than rejecting the tick.
    int bumps=0;
    const auto partial=[&](auto,auto,float){++bumps;return hit{.5f,{0,1,0},false};};
    const auto four=d::forecast_slip({0,0,100},{100,0,0},800,.7f,{},1,16,partial,clear);
    assert(bumps==4 && four.path_count==2 && four.traces==5);
    assert(near(four.path[1].x,1.46484375f));
    assert(near(four.path[1].z,99.908447265625f));
    // Trace-budget exhaustion is still unknown, unlike native bump completion.
    bumps=0;
    const auto limited=d::forecast_slip({0,0,100},{100,0,0},800,.7f,{},1,3,partial,clear);
    assert(bumps==3 && limited.path_count==1 && !limited.hit && !limited.held);
    // With no fraction progress, native also clears deferred acceleration.
    // The next command therefore begins from rest before its opening gravity.
    bumps=0;
    const auto blocked=[&](auto,auto,float){return ++bumps<=4?hit{0,{0,1,0},false}:hit{};};
    const auto stopped=d::forecast_slip({0,0,100},{0,0,0},800,.7f,{},2,16,blocked,clear,air);
    assert(stopped.path_count==3 && near(stopped.path[1].x,0.f));
    assert(near(stopped.path[2].x,.3662109375f));
    assert(near(stopped.path[2].z,99.8046875f));
    // Fractional pulses split into active/neutral movement segments. Deferred
    // gain starts contributing only after the active segment has moved.
    air.duration=.5f;
    const auto pulse=d::forecast_slip({0,0,100},{0,0,0},800,.7f,{},1,16,clear,clear,air);
    assert(pulse.path_count==2 && near(pulse.path[1].x,.274658203125f));
    std::cout<<"PASS: native split acceleration, cap regimes, first/second tick positions, wall collision, fractional pulse\n";
}
