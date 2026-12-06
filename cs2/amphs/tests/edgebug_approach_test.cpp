#include <cassert>
#include <cstdlib>
#include <iostream>
namespace math {
struct vector3 {float x{},y{},z{};vector3 operator+(vector3 v)const{return{x+v.x,y+v.y,z+v.z};}vector3 operator*(float s)const{return{x*s,y*s,z*s};}};
}
#include "../project/core/features/movement/edgebug_approach.hpp"
namespace d=features::movement::detail;
struct hit {bool all_solid{};float fraction{1.f};math::vector3 normal{};};
int main() {
    _set_error_mode(_OUT_TO_STDERR);_set_abort_behavior(0,_WRITE_ABORT_MSG|_CALL_REPORTFAULT);
    const d::world_edge_segment edge{{0,-128,.25f},{0,128,.25f},{1,0,0}};
    const d::surf_physics physics{800,12,250,30,1,.7f};
    const auto plane=[](math::vector3 a,math::vector3 b,float) {
        hit out;
        if(a.z<0 || b.z>=a.z || b.z>0) return out;
        const float t=a.z/(a.z-b.z);
        const auto point=a+d::surf_sub(b,a)*t;
        if(point.x<=16 && std::fabs(point.y)<144) {out.fraction=t;out.normal={0,0,1};}
        return out;
    };
    for(bool digital:{false,true}) {
        const math::vector3 origin{10,0,64},velocity{0,100,-100};
        const auto neutral=d::forecast_slip(origin,velocity,800,.7f,{},32,192,plane,plane);
        assert(neutral.landed && !neutral.hit);
        const auto plan=d::approach_edge(origin,velocity,{-16,-16,0},{16,16,72},edge,
            37,digital,physics,32,256,plane);
        if(!plan.valid) std::cerr<<"No approach digital="<<digital<<" traces="<<plan.traces<<'\n';
        assert(plan.valid && plan.forecast.ticks>8 && plan.forecast.hit);
        assert(plan.forecast.path[1].x>origin.x && plan.forecast.position.x>16.f);
        assert(plan.traces<=256);
        // Execute the emitted commands through an independent swept-floor step,
        // then replan from the resulting state until contact. No predicted point
        // is copied back into the actual position.
        auto at=origin,vel=velocity;bool caught=false;
        for(int command=1;command<=32 && !caught;++command) {
            const float camera=command%2 ? 37.f : -121.f;
            const auto next=d::approach_edge(at,vel,{-16,-16,0},{16,16,72},edge,
                camera,digital,physics,32,256,plane);
            if(!next.valid) std::cerr<<"lost route at command "<<command<<" digital="<<digital<<" pos="<<at.x<<","<<at.z<<'\n';
            assert(next.valid);
            const auto c=next.control;
            const float angle=(camera+c.yaw_delta)*std::numbers::pi_v<float>/180.f;
            math::vector3 wish{std::cos(angle)*c.forward-std::sin(angle)*c.left,
                std::sin(angle)*c.forward+std::cos(angle)*c.left,0};
            const float mag=std::hypot(wish.x,wish.y);
            vel.z-=6.25f;
            bool touched=false;
            for(int segment=0;segment<(c.release_when>0?2:1);++segment) {
                const float time=(segment==0?(c.release_when>0?c.release_when:1.f):1.f-c.release_when)/64.f;
                if(segment==0 && mag>.00001f) {
                    const auto direction=wish*(1.f/mag);
                    const float max_speed=250.f*std::min(1.f,mag); // engine: wishspeed clamps diagonals
                    const float add=std::max(0.f,std::min(30.f,max_speed)-d::surf_dot(vel,direction));
                    vel=vel+direction*std::min(add,12.f*max_speed*time);
                }
                const auto end=at+vel*time;
                if(at.z>=0 && end.z<=0 && vel.z<0) {
                    const float fraction=at.z/(at.z-end.z);
                    const auto contact=at+vel*(time*fraction);
                    if(contact.x<=16 && std::fabs(contact.y)<144) {
                        at=contact;vel.z=0;at=at+vel*(time*(1.f-fraction));touched=true;
                    } else at=end;
                } else at=end;
            }
            vel.z-=6.25f;
            const bool grounded=at.x<=16 && std::fabs(at.y)<144 && at.z>=0 && at.z<=2;
            assert(!grounded);
            caught=touched && at.x>16 && std::fabs(vel.z+6.25f)<.0001f;
        }
        assert(caught && at.x>origin.x+6.f);
    }
    // v19 reach: an edge 76 units across the platform, ~42 commands of fall
    // away (> the v18 32-command horizon). v18 rejected it (at most 64 units off the ballistic path);
    // strafing toward it closes the distance. Quantized commands use the
    // W/A/S/D combination nearest the camera (<= 22.5 deg command yaw).
    {
        const math::vector3 far_origin{-60,-120,200},far_velocity{0,250,-50};
        assert(d::approach_edge_rank(far_origin,far_velocity,{-16,-16,0},{16,16,72},edge,800,30,48)>=0.f);
        // v18 cap: the hull boundary (x=16) is 76 units off the ballistic path (>64).
        assert(16.f-far_origin.x>64.f);
        assert(d::approach_edge_rank(far_origin,far_velocity,{-16,-16,0},{16,16,72},edge,800,30,32)<0.f); // fall needs ~42 commands (> v18 horizon 32)
        auto at=far_origin,vel=far_velocity;bool caught=false;int commands=0;
        for(int command=1;command<=48 && !caught;++command) {
            const float camera=command%2 ? 37.f : 52.f;
            const auto next=d::approach_edge(at,vel,{-16,-16,0},{16,16,72},edge,camera,true,physics,48,384,plane);
            if(!next.valid) std::cerr<<"far route lost at command "<<command<<" pos="<<at.x<<","<<at.z<<'\n';
            assert(next.valid);
            ++commands;
            const auto c=next.control;
            assert(c.release_when==0.f && std::fabs(c.yaw_delta)<=22.5f+.001f);
            assert((c.forward==0.f && c.left==0.f) || std::fabs(c.forward)==1.f || std::fabs(c.left)==1.f); // neutral or full keys
            const float angle=(camera+c.yaw_delta)*std::numbers::pi_v<float>/180.f;
            math::vector3 wish{std::cos(angle)*c.forward-std::sin(angle)*c.left,
                std::sin(angle)*c.forward+std::cos(angle)*c.left,0};
            const float mag=std::hypot(wish.x,wish.y);
            vel.z-=6.25f;
            bool touched=false;
            const float time=1.f/64.f;
            if(mag>.00001f) {
                const auto direction=wish*(1.f/mag);
                const float add=std::max(0.f,30.f-d::surf_dot(vel,direction));
                vel=vel+direction*std::min(add,12.f*250.f*time);
            }
            const auto end=at+vel*time;
            if(at.z>=0 && end.z<=0 && vel.z<0) {
                const float fraction=at.z/(at.z-end.z);
                const auto contact=at+vel*(time*fraction);
                if(contact.x<=16 && std::fabs(contact.y)<144) {
                    at=contact;vel.z=0;at=at+vel*(time*(1.f-fraction));touched=true;
                } else at=end;
            } else at=end;
            vel.z-=6.25f;
            const bool grounded=at.x<=16 && std::fabs(at.y)<144 && at.z>=0 && at.z<=2;
            assert(!grounded);
            caught=touched && at.x>16 && std::fabs(vel.z+6.25f)<.0001f;
        }
        assert(caught && commands>32);
    }
    // Free yaw (2026-10-16): the mouse turn rotates the travel left until
    // contact, sliding the spot along the SAME edge the same way; the spread
    // pass offers spots beside the arrival one.
    for(bool digital:{false,true}) {
        const math::vector3 origin{-10,0,64},velocity{100,0,-100};
        const auto base=d::approach_edge(origin,velocity,{-16,-16,0},{16,16,72},edge,0,digital,physics,32,384,plane);
        assert(base.valid && base.along_shift==0.f);
        int slid=0;
        for(float turn:{15.f,-15.f,8.f,-8.f}) {
            const auto turned=d::approach_edge(origin,velocity,{-16,-16,0},{16,16,72},edge,0,digital,physics,32,384,plane,turn,
                false,&base.forecast.contact_position);
            assert(turned.valid);
            if(turned.along_shift==0.f) continue;
            ++slid;
            // +yaw (left) rotates +x travel toward +y: the spot moves +y.
            assert(turned.along_shift*turn>0.f);
            assert((turned.forecast.contact_position.y-base.forecast.contact_position.y)*turn>0.f);
            assert(std::fabs(turned.forecast.contact_position.z-base.forecast.contact_position.z)<=1.f);
        }
        assert(slid>0);
        const auto spread=d::approach_edge(origin,velocity,{-16,-16,0},{16,16,72},edge,0,digital,physics,32,384,plane,0.f,true);
        assert(spread.valid);
        bool offset=false;
        for(const float o:d::approach_spot_offsets) offset|=std::fabs(spread.along_shift-o)<.001f;
        // No plan yet: extra spots sit beside the ballistic arrival (y=0) and
        // the controller lands on the one it chose.
        assert(offset && std::fabs(spread.forecast.contact_position.y-spread.along_shift)<2.f);
    }
    {
        // Telemetry: a broad floor lands, an unreachable edge is a precheck.
        const auto broad_floor=[](math::vector3 a,math::vector3 b,float) {
            hit out;if(a.z>=0 && b.z<a.z && b.z<=0) {out.fraction=a.z/(a.z-b.z);out.normal={0,0,1};}return out;
        };
        const auto landed=d::approach_edge({10,0,64},{0,100,-100},{-16,-16,0},{16,16,72},edge,0,false,physics,32,256,broad_floor);
        assert(!landed.valid && landed.fail==d::approach_fail::landed);
        const auto far=d::approach_edge({-100,0,64},{0,100,-100},{-16,-16,0},{16,16,72},edge,0,false,physics,32,256,plane);
        assert(!far.valid && far.fail==d::approach_fail::precheck);
    }
    // Vanished/broad floors, distant edges and exhausted work budgets must
    // never create a route merely because a cached contour exists.
    const auto broad=[](math::vector3 a,math::vector3 b,float) {
        hit out;if(a.z>=0 && b.z<a.z && b.z<=0) {out.fraction=a.z/(a.z-b.z);out.normal={0,0,1};}return out;
    };
    const auto empty=[](auto,auto,float){return hit{};};
    assert(!d::approach_edge({10,0,64},{0,100,-100},{-16,-16,0},{16,16,72},edge,0,false,physics,32,256,broad).valid);
    assert(!d::approach_edge({10,0,64},{0,100,-100},{-16,-16,0},{16,16,72},edge,0,false,physics,32,256,empty).valid);
    assert(!d::approach_edge({-100,0,64},{0,100,-100},{-16,-16,0},{16,16,72},edge,0,false,physics,32,256,plane).valid);
    for(int budget=0;budget<80;++budget) {
        int calls=0;const auto limited=[&](auto a,auto b,float r){++calls;return plane(a,b,r);};
        const auto result=d::approach_edge({10,0,64},{0,100,-100},{-16,-16,0},{16,16,72},edge,0,true,physics,32,budget,limited);
        assert(calls<=budget && result.traces==calls);
    }
    // Entry presim (2026-11-15): aims that cannot enter cost no traces, so a
    // list of edges is no longer starved by the first one. The chosen entry
    // is the most centred one and a traced plan still verifies it.
    {
        int calls=0;const auto counted=[&](auto a,auto b,float r){++calls;return plane(a,b,r);};
        const auto plan=d::approach_edge({10,0,64},{0,100,-100},{-16,-16,0},{16,16,72},edge,0,true,physics,32,384,counted);
        assert(plan.valid && plan.entry_slack>0.f);
        // One traced forecast (move + support per command), not six.
        assert(calls<=2*(plan.forecast.ticks+1)+8);
        // Slow walk-off far behind the lip: no aim can enter, nothing is traced.
        calls=0;
        const auto hopeless=d::approach_edge({-40,0,8},{0,0,-300},{-16,-16,0},{16,16,72},edge,0,true,physics,32,384,counted);
        assert(!hopeless.valid && calls==0);
        // Shared presim counter exhausted: aims are traced blind, as before.
        int none=0;calls=0;
        const auto blind=d::approach_edge({10,0,64},{0,100,-100},{-16,-16,0},{16,16,72},edge,0,true,physics,32,384,counted,0.f,false,nullptr,&none);
        assert(blind.valid && blind.entry_slack<0.f && calls>0);
        int shared=d::approach_presim_ticks;
        (void)d::approach_edge({10,0,64},{0,100,-100},{-16,-16,0},{16,16,72},edge,0,true,physics,32,384,counted,0.f,false,nullptr,&shared);
        assert(shared<d::approach_presim_ticks && shared>=0);
    }
    std::cout<<"PASS: autonomous approach changes a landing path into a predicted edge catch\n";
}
