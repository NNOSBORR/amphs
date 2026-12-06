#include <cassert>
#include <cstdlib>
#include <iostream>
#include <limits>
namespace math {
struct vector3 {float x{},y{},z{};vector3 operator+(vector3 v) const{return {x+v.x,y+v.y,z+v.z};} vector3 operator*(float v) const{return {x*v,y*v,z*v};}};
}
#include "../project/core/features/movement/edge_contact.hpp"
#include "../project/core/features/movement/edgebug_forecast.hpp"
#include "../project/core/features/movement/edgebug_state.hpp"
#include "../project/core/features/movement/slowwalk_control.hpp"
#include "../project/core/features/movement/pixel_surf_control.hpp"
#include "../project/core/features/movement/quickstop_control.hpp"
using namespace features::movement::detail;
struct hit {bool all_solid{};float fraction{1};math::vector3 normal{};};
int main() {
    _set_error_mode(_OUT_TO_STDERR);_set_abort_behavior(0,_WRITE_ABORT_MSG|_CALL_REPORTFAULT);
    // Player over a platform whose lip is at x=-16, travelling straight off it.
    // The edge test now probes forward along the velocity with a thin downward
    // ray; a platform that extends everywhere ("broad") must not report a corner.
    auto solid_at=[](bool broad,bool corner,float x,float y){
        return broad || (x>=-16.f && (!corner || y>=-16.f));
    };
    for(bool corner:{false,true}) for(bool broad:{false,true}) {
        int traces=0,probes=0;
        auto trace=[&](math::vector3 a,math::vector3 b) {
            ++traces;hit h;
            if(b.z>=a.z || b.z>0) return h;
            const float t=-a.z/(b.z-a.z);auto at=a+(b+a*(-1.f))*t;
            if(solid_at(broad,corner,at.x,at.y)) {h.fraction=t;h.normal={0,0,1};}
            return h;
        };
        auto ground=[&](math::vector3 at,float depth){
            ++probes;
            return at.z-depth<=0.f && solid_at(broad,corner,at.x,at.y);
        };
        const auto contact=edge_contact({-15.f,-15.f,.5f},{-20.f,0,-60.f},800.f,.7f,20.f,true,trace,ground);
        assert(contact.has_value()==!broad && traces==1 && probes<=2);
        if(contact) assert(std::fabs(*contact-.5f/((60.f+6.25f)/64.f))<=1.f/64.f);
    }
    // Floor still under the player but no drop ahead is a landing, not an edgebug.
    {
        auto trace=[](math::vector3 a,math::vector3 b){hit h;if(b.z<a.z&&b.z<=0){h.fraction=-a.z/(b.z-a.z);h.normal={0,0,1};}return h;};
        assert(!edge_contact({-15.f,-15.f,.5f},{-20.f,0,-60.f},800.f,.7f,20.f,true,trace,
            [](math::vector3,float){return true;}));
    }
    // Falling straight down has no direction to leave the surface in.
    {
        auto trace=[](math::vector3 a,math::vector3 b){hit h;if(b.z<a.z&&b.z<=0){h.fraction=-a.z/(b.z-a.z);h.normal={0,0,1};}return h;};
        assert(!edge_contact({0,0,.5f},{0,0,-60.f},800.f,.7f,20.f,true,trace,
            [](math::vector3,float){return false;}));
    }
    // A floor reached only by the old extra two-unit probe isn't a contact
    // in this command, so it must not schedule an early duck release.
    auto always=[](math::vector3,float){return true;};
    auto floor=[](math::vector3 a,math::vector3 b){hit h;if(b.z<0){h.fraction=-a.z/(b.z-a.z);h.normal={0,0,1};}return h;};
    assert(!edge_contact({0,0,2.f},{0,0,-60.f},800.f,.7f,20.f,false,floor,always));
    assert(!edge_contact({0,0,.5f},{0,0,-60.f},800.f,.7f,20.f,false,[](auto,auto){return hit{true,0,{0,0,1}};},always));
    // The slipping window IS the edgebug: a corner clip zeroes vz during the
    // move; native clip adds 1/32 separation speed and closing half-gravity
    // leaves it at -6.21875 while the feet have
    // no support. An ordinary landing keeps support and must be rejected.
    //
    // The swept HULL clips a ledge while the player's centre is already past the
    // lip, so the trace surface reaches further than the thin support probe.
    // That asymmetry is what lets a duck turn a landing into a slip.
    {
        // The landing check now runs through the same trace as the sweep, so the
        // world lambda answers both: a short downward probe from the resting
        // hull only reports support while the centre is still over the platform.
        auto world_with_support=[](float clip_from){
            return [clip_from](math::vector3 a,math::vector3 b){
                hit h;
                const bool probe=(a.x==b.x && a.y==b.y);
                if(b.z>=a.z) return h;
                if(probe){
                    if(a.z>=0.f && b.z<=0.f && a.x>=0.f){h.fraction=a.z/(a.z-b.z);h.normal={0,0,1};}
                    return h;
                }
                if(b.z>0 || a.z<0) return h;
                const float t=a.z/(a.z-b.z);
                const auto at=a+(b+a*(-1.f))*t;
                if(at.x>=clip_from){h.fraction=t;h.normal={0,0,1};}
                return h;
            };
        };
        using features::movement::detail::forecast_slip;
        // Feet end past the lip: clip with no support underneath.
        const auto slip=forecast_slip({2.f,2.f,.5f},{-200.f,0.f,-100.f},800.f,.7f,features::movement::detail::duck_ramp{},64,4096,world_with_support(-30.f),world_with_support(-30.f));
        assert(slip.hit && !slip.landed && slip.ticks==1);
        // Native flat-normal clip: vz = 1/32 - 800/(2*64).
        assert(std::fabs(slip.vz-(.03125f-6.25f))<=.01f);
        // Feet end on the platform: a landing, never reported as a slip.
        const auto land=forecast_slip({40.f,2.f,.5f},{-200.f,0.f,-100.f},800.f,.7f,features::movement::detail::duck_ramp{},64,4096,world_with_support(-30.f),world_with_support(-30.f));
        assert(land.landed && !land.hit);
        // Nothing within the horizon at all.
        const auto air=forecast_slip({2.f,2.f,4000.f},{-200.f,0.f,-100.f},800.f,.7f,features::movement::detail::duck_ramp{},64,4096,world_with_support(-30.f),world_with_support(-30.f));
        assert(!air.hit && !air.landed);
        // Same start, feet already fully raised: the extra fall carries the
        // player past the lip, so the duck converts the landing into a slip.
        // This is the whole decision the feature makes.
        const auto standing=forecast_slip({4.f,2.f,.5f},{-200.f,0.f,-100.f},800.f,.7f,features::movement::detail::duck_ramp{},64,4096,world_with_support(-30.f),world_with_support(-30.f));
        const auto ducked=forecast_slip({4.f,2.f,.5f},{-200.f,0.f,-100.f},800.f,.7f,features::movement::detail::duck_ramp{18.f,0.f,64.f},64,4096,world_with_support(-30.f),world_with_support(-30.f));
        assert(standing.landed && !standing.hit);
        assert(ducked.hit && !ducked.landed);
        // Velocity outside the window is not a slip however the path resolves.
        assert(!features::movement::detail::in_slip_window(-4.f));
        assert(!features::movement::detail::in_slip_window(-9.f));
        assert(features::movement::detail::in_slip_window(-6.25f));
        // The ramp is the point: CS2 interpolates the hull, so feet that have not
        // risen yet must not be forecast as if they had. A duck starting from
        // zero with a slow ramp cannot reach what a fully raised hull reaches.
        using features::movement::detail::duck_ramp;
        const duck_ramp cold{18.f,0.f,.5f};
        assert(cold.offset_at(0)==0.f);
        assert(cold.offset_at(64)>cold.offset_at(8));
        const duck_ramp warm{0.f,1.f,8.f};
        assert(warm.offset_at(0)==0.f);
        const auto ramping=forecast_slip({4.f,2.f,.5f},{-200.f,0.f,-100.f},800.f,.7f,
            cold,64,4096,world_with_support(-30.f),world_with_support(-30.f));
        assert(ramping.landed && !ramping.hit);
    }
    // Confidence has to separate the forecasts the feature acts on from the ones
    // it only reports. Sooner beats later, centred vz beats an edge of the window,
    // and a ducked slip is worth no more than the ramp that can reach it.
    {
        using features::movement::detail::slip_confidence;
        using features::movement::detail::slip_forecast;
        using features::movement::detail::duck_ramp;
        const duck_ramp warm{18.f,1.f,8.f};
        assert(slip_confidence(slip_forecast{},warm,32,false)==0.f);
        const slip_forecast soon{true,false,2,-6.96f};
        const slip_forecast late{true,false,30,-6.96f};
        assert(slip_confidence(soon,warm,32,false)>slip_confidence(late,warm,32,false));
        const slip_forecast edge_of_window{true,false,2,-8.29f};
        assert(slip_confidence(soon,warm,32,false)>slip_confidence(edge_of_window,warm,32,false));
        const duck_ramp cold{18.f,0.f,.5f};
        assert(slip_confidence(soon,cold,32,true)<slip_confidence(soon,warm,32,true));
        // A standing hit needs no hull movement, so the ramp cannot hold it back.
        assert(slip_confidence(soon,cold,32,false)>slip_confidence(soon,cold,32,true));
        assert(slip_confidence(soon,warm,32,false)<=1.f);
    }
    // A transient prediction loss keeps the fall open: immediate reacquisition,
    // one observed hit, or one miss only when the player actually lands.
    {
        using features::movement::detail::edgebug_machine;
        edgebug_machine machine{};
        machine.begin(false,false);machine.end(true,2);
        machine.begin(false,false);machine.end(false,2);
        assert(!machine.muted() && machine.misses==0 && machine.attempt_open);
        machine.begin(false,false);machine.end(true,2);
        assert(machine.attempt_open && machine.hits==0);
        machine.begin(true,false);machine.end(true,2);
        assert(machine.hits==1 && machine.misses==0 && machine.cooldown==2);
        machine.begin(true,false);machine.end(false,2);
        assert(machine.hits==1 && machine.cooldown==1);
        machine.begin(false,true);machine.end(false,2);
        assert(!machine.muted());
        machine.begin(false,false);machine.end(true,2);
        machine.begin(false,false);machine.end(false,2);
        assert(machine.misses==0 && !machine.muted());
        machine.begin(false,true);machine.end(false,2);
        assert(machine.misses==1 && !machine.muted());
        machine.begin(false,true);machine.end(false,2);
        assert(machine.misses==1);
    }
    // One-step model error is observable without a debug setting, and stale
    // forecasts cannot be compared across pawn changes, gaps or teleports.
    {
        features::movement::detail::edgebug_prediction_check check;
        check.expect(1,1,{10,20,30});
        assert(!check.observe(1,1,{10,20,30}).valid);
        const auto error=check.observe(1,2,{13,24,45});
        assert(error.valid && error.xy==5.f && error.z==15.f);
        assert(!check.observe(1,2,{13,24,45}).valid);
        check.expect(1,2,{10,20,30});assert(!check.observe(2,3,{10,20,30}).valid);
        check.expect(1,3,{10,20,30});assert(!check.observe(1,5,{10,20,30}).valid);
        check.expect(1,5,{10,20,30});assert(!check.observe(1,6,{1010,20,30}).valid);
    }
    // Air input is what lets a pass ask "where would I land holding this strafe".
    // No direction means the ballistic sweep the feature has always run.
    {
        using features::movement::detail::air_input;
        math::vector3 velocity{0,0,-100};
        air_input idle{};idle.accelerate=12.f;idle.max_speed=250.f;
        assert(!idle.active());
        idle.apply(velocity,1.f/64.f);
        assert(velocity.x==0.f && velocity.y==0.f);
        air_input push{};push.wish_dir={1,0,0};push.accelerate=12.f;push.max_speed=250.f;
        push.max_wishspeed=30.f;push.friction=1.f;
        assert(push.active());
        push.apply(velocity,1.f/64.f);
        // Gain is capped by the missing speed along the wish direction, so it can
        // never push past the wish speed however long the input is held.
        assert(velocity.x>0.f && velocity.x<=30.f);
        for(int tick=0;tick<64;++tick) push.apply(velocity,1.f/64.f);
        assert(velocity.x<=30.f+.001f && velocity.y==0.f && velocity.z==-100.f);
        // Padding widens the slipping window symmetrically and is clamped.
        using features::movement::detail::in_slip_window;
        assert(!in_slip_window(-9.f));
        assert(in_slip_window(-9.f,1.f));
        assert(!in_slip_window(-100.f,1000.f));
    }
    // Simulate digital grounded acceleration, including braking and diagonal
    // steering. The old 0.33 analog axis becomes 1 on this input path.
    for(float max_speed:{180.f,250.f}) for(float ratio:{.15f,.33f,.65f}) for(float angle:{0.f,1.f,2.5f}) {
        float vx=max_speed,vy=0;
        const float wx=std::cos(angle)*ratio,wy=std::sin(angle)*ratio;
        for(int tick=0;tick<240;++tick) {
            auto correction=slowwalk_correction(wx,wy,vx,vy,max_speed,5.5f,4.f,80.f,1.f);assert(correction);
            // Yaw 0: command frame == world frame. Keys only, never a yaw.
            auto control=slowwalk_key_control(correction->first,correction->second);
            assert(control.yaw_delta==0.f);
            assert(control.forward==0.f || std::fabs(control.forward)==1.f);
            assert(control.left==0.f || std::fabs(control.left)==1.f);
            const float speed=std::hypot(vx,vy),after=std::max(0.f,speed-std::max(speed,80.f)*4.f/64.f);
            const float keep=speed>.001f?after/speed:0;
            vx*=keep;vy*=keep;
            const float key=std::hypot(control.forward,control.left);
            if(key>0.f) {
                const float duration=control.release_when>0?control.release_when:1.f;
                const float step=5.5f*max_speed/64.f*duration;
                vx+=control.forward/key*step;vy+=control.left/key*step;
            }
        }
        // 8 key directions: the wish is held to a few u/s around the target.
        assert(std::hypot(vx-wx*max_speed,vy-wy*max_speed)<6.f);
    }
    // The held key decides the direction: S walks back, D walks right, A+S
    // back-left — never "forward + rotate" (the old subtick yaw encoding).
    {
        const auto back=slowwalk_key_control(-.3f,0.f);
        assert(back.forward==-1.f && back.left==0.f && back.yaw_delta==0.f);
        assert(back.release_when*64.f==std::round(.3f*64.f));
        const auto right=slowwalk_key_control(0.f,-.5f);
        assert(right.forward==0.f && right.left==-1.f && right.release_when==.5f);
        const auto back_left=slowwalk_key_control(-.4f,.4f);
        assert(back_left.forward==-1.f && back_left.left==1.f);
        assert(slowwalk_key_control(1.f,0.f).release_when==0.f);
        assert(slowwalk_key_control(0.f,0.f).forward==0.f && slowwalk_key_control(0.f,0.f).release_when==0.f);
    }
    // Quick stop: friction, then the press stage for release_when of the tick
    // and the rest stage after it (CS Accelerate with addspeed cap, 250 wish).
    // user_*: the player's own keys, run for the whole tick when quick stop idles.
    auto quickstop_tick=[](float& vf,float& vl,const quickstop_plan& plan,float accel_tick,float user_f=0.f,float user_l=0.f) {
        const float speed=std::hypot(vf,vl),after=std::max(0.f,speed-std::max(speed,80.f)*5.2f/64.f);
        const float keep=speed>.001f?after/speed:0;
        vf*=keep;vl*=keep;
        const float press=plan.active?(plan.release_when>0?plan.release_when:1.f):0.f;
        auto stage=[&](float f,float l,float duration) {
            const float len=std::hypot(f,l);
            if(len<=0.f || duration<=0.f) return;
            const float df=f/len,dl=l/len,add=250.f*std::min(len,1.f)-(vf*df+vl*dl);
            if(add<=0.f) return;
            const float a=std::min(accel_tick*duration,add);
            vf+=df*a;vl+=dl*a;
        };
        if(!plan.active) {stage(user_f,user_l,1.f);return;}
        stage(plan.press_forward,plan.press_left,press);
        stage(plan.rest_forward,plan.rest_left,1.f-press);
    };
    {
        const float accel_tick=5.5f*quickstop_accel_goal(250.f,250.f,true,false,false)/64.f;
        for(bool quantized:{false,true}) for(float angle:{0.f,.4f,1.f,2.2f,3.9f}) for(float start:{250.f,120.f,40.f}) {
            float vf=std::cos(angle)*start,vl=std::sin(angle)*start;
            int ticks=0;
            for(;ticks<16 && std::hypot(vf,vl)>.5f;++ticks) {
                const float before_f=vf,before_l=vl;
                const auto plan=quickstop_control(vf,vl,true,true,0,0,accel_tick,5.2f,80.f,1.f,quantized);
                if(!quantized) assert(plan.active || std::hypot(vf,vl)<7.f);
                if(quantized && plan.active) {
                    assert(plan.press_forward==0.f || std::fabs(plan.press_forward)==1.f);
                    assert(plan.press_left==0.f || std::fabs(plan.press_left)==1.f);
                }
                assert(plan.rest_forward==0.f && plan.rest_left==0.f);
                quickstop_tick(vf,vl,plan,accel_tick);
                // Never pushed back through zero (no W/S ping-pong at rest):
                // speed only shrinks and the direction never reverses.
                assert(std::hypot(vf,vl)<=std::hypot(before_f,before_l)+.001f);
                assert(vf*before_f+vl*before_l>=-.5f);
            }
            // 250 u/s: ~8 ticks, the floor for a full counter key every tick.
            assert(std::hypot(vf,vl)<=.5f && ticks<=10);
        }
        // Natural friction already stops a slow drift: no input at all.
        assert(!quickstop_control(4.f,0,true,true,0,0,accel_tick,5.2f,80.f,1.f,true).active);
        // W held, sideways drift left over from A: only the side gets braked,
        // forward stays on the user's key through the whole tick.
        for(bool quantized:{false,true}) {
            float vf=200.f,vl=90.f;
            for(int tick=0;tick<12;++tick) {
                const float before=vl;
                const auto plan=quickstop_control(vf,vl,false,true,1.f,0,accel_tick,5.2f,80.f,1.f,quantized);
                if(plan.active) {
                    assert(plan.press_forward==1.f && plan.rest_forward==1.f && plan.rest_left==0.f);
                    assert(plan.press_left==-1.f);
                }
                quickstop_tick(vf,vl,plan,accel_tick,1.f,0.f);
                assert(vl*before>=-1.f);
            }
            assert(std::fabs(vl)<1.f && vf>150.f);
        }
        // Both axes held or invalid physics: nothing.
        assert(!quickstop_control(100,0,false,false,1,1,accel_tick,5.2f,80,1,true).active);
        assert(!quickstop_control(std::numeric_limits<float>::quiet_NaN(),0,true,true,0,0,accel_tick,5.2f,80,1,true).active);
        assert(quickstop_accel_goal(250,215,true,true,false)==250.f*.34f);
        assert(quickstop_accel_goal(250,215,true,false,false)==215.f);
    }
    assert(!slowwalk_correction(1,0,0,0,0,5.5f,4,80,1));
    assert(!slowwalk_correction(1,0,std::numeric_limits<float>::quiet_NaN(),0,250,5.5f,4,80,1));
    std::cout<<"PASS: actual sweep timing, straight edges/corners, broad-floor rejection, quantized slowwalk convergence and invalid physics\n";
}
