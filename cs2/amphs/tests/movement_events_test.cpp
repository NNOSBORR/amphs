#include <cassert>
#include <cstdlib>
#include <iostream>
#include "../project/core/features/movement/movement_events.hpp"
#include "../project/core/features/movement/pixel_surf_feedback.hpp"
using namespace features::movement::detail;
int main() {
    _set_error_mode(_OUT_TO_STDERR);_set_abort_behavior(0,_WRITE_ABORT_MSG|_CALL_REPORTFAULT);
    using kind=movement_event_kind;
    movement_event_tracker tracker;
    movement_event_sample s{1,1,3,100,100,-200,false,false,true,false};
    auto tick=[&] {auto b=tracker.observe(s);++s.command;return b;};
    assert(tick().count==0);s.edge_attempt=false;s.vz=-6.25f;
    assert(tick().count==0);
    for(int i=0;i<7;++i) assert(tick().count==0);
    auto done=tick();assert(done.count==1 && done.entries[0].kind==kind::edge_bug);
    for(int i=0;i<20;++i) {s.edge_attempt=true;assert(tick().count==0);}
    // A second ordinary jump passes through a descending apex; comparing
    // that apex with the old fall used to announce a fabricated Edge Bug.
    for (int sequence=0;sequence<5;++sequence) {
        tracker.reset();s={1,1,3,100,100,-200,false,false,true,false};tick();
        s.edge_attempt=false;
        if(sequence==0) {s.vz=250;assert(tick().count==0);}
        if(sequence==1) {s.grounded=true;s.vz=0;assert(tick().count==0);s.grounded=false;}
        if(sequence==2) {s.vz=-100;assert(tick().count==0);}
        if(sequence==3) s.jump_input=true;
        if(sequence==4) s.z+=1.f;
        s.vz=-6.25f;
        for(int i=0;i<15;++i) assert(tick().count==0);
    }
    // Delayed damage invalidates an otherwise matching motion result.
    tracker.reset();s={1,1,3,100,100,-200,false,false,true,false};tick();
    s.edge_attempt=false;s.vz=-6.25f;tick();s.health=95;
    for(int i=0;i<15;++i) assert(tick().count==0);
    // A scheduled duck or normal landing alone must never produce success.
    tracker.reset();s={1,1,3,100,100,-200,false,false,true,false};tick();
    s.edge_attempt=false;s.grounded=true;s.vz=0;
    for(int i=0;i<20;++i) assert(tick().count==0);
    tracker.reset();s={1,1,3,100,100,-200,false,false,false,true};tick();
    s.jump_attempt=false;s.vz=250;tick();
    for(int i=0;i<7;++i) assert(tick().count==0);
    done=tick();assert(done.count==1 && done.entries[0].kind==kind::jump_bug);
    tracker.reset();s={1,1,3,100,100,-6.25f,false,true,false,false};
    done=tick();assert(done.count==1 && done.entries[0].kind==kind::pixel_start);
    auto duplicate=s;--duplicate.command;assert(tracker.observe(duplicate).count==0);
    for(int i=0;i<63;++i) assert(tick().count==0);
    s.pixel_confirmed=false;
    assert(tick().count==0);assert(tick().count==0);
    done=tick();assert(done.count==1 && done.entries[0].kind==kind::pixel_end && done.entries[0].duration==1.f);
    // Chain: a 1-tick drop and re-catch is the next link (x2); landing resets.
    tracker.reset();s={1,1,3,100,100,-6.25f,false,true,false,false};
    done=tick();assert(done.count==1 && done.entries[0].kind==kind::pixel_start && done.entries[0].chain==1);
    for(int i=0;i<10;++i) tick();
    s.pixel_confirmed=false;assert(tick().count==0);
    s.pixel_confirmed=true;done=tick();
    assert(done.count==1 && done.entries[0].kind==kind::pixel_start && done.entries[0].chain==2);
    s.pixel_confirmed=false;tick();tick();tick();
    // A short landing keeps the chain (x3); a second on the ground ends it.
    s.grounded=true;tick();s.grounded=false;s.pixel_confirmed=true;
    done=tick();assert(done.count==1 && done.entries[0].chain==3);
    s.pixel_confirmed=false;tick();tick();tick();
    s.grounded=true;for(int i=0;i<70;++i) tick();s.grounded=false;s.pixel_confirmed=true;
    done=tick();assert(done.count==1 && done.entries[0].chain==1);
    // No stale achievements after death, pawn/team changes or skipped commands.
    for(int reset_reason=0;reset_reason<4;++reset_reason) {
        tracker.reset();s={1,1,3,100,100,-200,false,false,false,true};tick();
        s.vz=250;s.jump_attempt=false;tick();
        if(reset_reason==0)s.health=0;
        if(reset_reason==1)s.pawn=2;
        if(reset_reason==2)s.team=2;
        if(reset_reason==3)s.command+=10;
        for(int i=0;i<12;++i)assert(tick().count==0);
    }
    pixel_feedback_observer feedback;
    // Ordinary wall-aligned jumping/freefall crosses the slow band only once,
    // including low gravity. Scheduled alignment alone is never a success.
    for(float gravity:{10.f,100.f,800.f,1600.f}) {
        feedback.reset();float z=100.f,vz=gravity/16.f;
        for(int tick=1;tick<=40;++tick) {
            z+=vz/64.f;vz-=gravity/64.f;
            assert(!feedback.observe({1,tick,3,0,0,z,vz,gravity,true,true}));
        }
        feedback.reset();z=100.f;
        for(int tick=1;tick<=20;++tick) {
            z-=gravity/128.f/64.f;
            assert(feedback.observe({1,tick,3,0,static_cast<float>(tick),z,-gravity/128.f,gravity,true,true})==(tick>=4));
        }
    }
    // Stationary height from runtime, duplicate commands, no controller contact,
    // pawn/team changes, skipped commands and horizontal/vertical teleports.
    for(int cause=0;cause<6;++cause) {
        feedback.reset();pixel_feedback_sample p{1,1,3,0,0,-112.9375f,-6.2031f,800,true,true};
        for(int i=0;i<20;++i)assert(!feedback.observe(p));
        for(int tick=2;tick<=4;++tick){p.command=tick;assert(feedback.observe(p)==(tick==4));}
        ++p.command;
        if(cause==0)p.pawn=2;
        if(cause==1)p.team=2;
        if(cause==2)p.command+=5;
        if(cause==3)p.x+=100;
        if(cause==4)p.z-=1;
        if(cause==5)p.eligible=false;
        assert(!feedback.observe(p));
    }
    feedback.reset();
    for(int tick=1;tick<=20;++tick)assert(!feedback.observe({1,tick,3,0,0,100,-6.25f,800,true,false}));
    std::cout<<"PASS: observed movement outcomes, delayed damage, failed attempts, surf duration, duplicate commands, cooldown and lifecycle resets; Pixel feedback hold/freefall/gravity/identity guards\n";
}
