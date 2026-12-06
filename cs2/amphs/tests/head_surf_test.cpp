// Headsurf (head_surf.hpp): player-box slab trace, one air tick, hover
// tracker and the overlap servo. Pure math; numbers checked against the
// python model (cs2_move_sim + sub_18146F150 slab, scratchpad head/pbox.py).
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
namespace math {
    struct vector3 {
        float x{},y{},z{};
        vector3 operator+(vector3 v) const {return {x+v.x,y+v.y,z+v.z};}
        vector3 operator*(float f) const {return {x*f,y*f,z*f};}
    };
}
#include "../project/core/features/movement/head_surf.hpp"
namespace d=features::movement::detail;

static const d::head_hull hull{};
static const d::head_physics ph{};

static d::head_box box_at(math::vector3 o) { return d::head_box_at(o,{-16.f,-16.f,0.f},{16.f,16.f,72.f}); }

struct result { int best{}; int ticks{}; bool grounded{}; float dz{}, vz{}, relx{}; };
// No input: the target moves u per second along x (after our move unless target_first).
static result coast(float relx,float dz0,float vx,float vz,float u,int ticks,bool target_first=false) {
    math::vector3 t{1000.f,-500.f,0.f};
    d::head_body b{{t.x+relx,t.y,72.f+dz0},{vx,0.f,vz}};
    result r{};
    int streak=0;
    for(int k=0;k<ticks;++k) {
        if(target_first) t.x+=u*d::head_dt;
        const auto s=d::head_air_step(b,hull,box_at(t),{},0.f,ph);
        if(!target_first) t.x+=u*d::head_dt;
        const float dz=b.origin.z-72.f;
        const bool hover=!s.grounded && b.velocity.z>=-7.f && b.velocity.z<=-6.f && std::fabs(dz)<.1f;
        streak=hover ? streak+1 : 0;
        r.best=std::max(r.best,streak);
        r.ticks=k+1;r.grounded=s.grounded;r.dz=dz;r.vz=b.velocity.z;r.relx=b.origin.x-t.x;
        if(s.grounded || dz<-10.f) break;
    }
    return r;
}

static void test_slab() {
    // Ray from inside the x-slab leaving, z entering: hit on +z.
    const auto r=d::head_slab_test({1031.5f,-500.f,36.3f},{1.5625f,0.f,-.98f},{968.f,-532.f,-36.f},{1032.f,-468.f,108.f});
    assert(r.hit);
    // Both ends outside one plane = miss, whatever the eps.
    const auto m=d::head_slab_test({1032.01f,-500.f,40.f},{1.f,0.f,-1.f},{968.f,-532.f,-36.f},{1032.f,-468.f,108.f});
    assert(!m.hit);
    // Falling straight onto the top: +z normal, stop 1/32 above.
    const auto tr=d::head_trace({1000.f,-500.f,73.f},{1000.f,-500.f,71.f},hull,box_at({1000.f,-500.f,0.f}));
    assert(tr.hit && !tr.start_solid && tr.normal.z==1.f);
    assert(std::fabs((73.f-2.f*tr.fraction)-(72.f+d::head_eps))<1.e-4f);
    std::puts("PASS: slab / player trace");
}

static void test_hover_physics() {
    // Matched 250 u/s over the front edge: python 400/400 ticks, dz 1/16, vz -6.21875.
    const auto a=coast(30.f,.3f,250.f,-50.f,250.f,400);
    std::printf("  matched: best=%d dz=%.5f vz=%.5f\n",a.best,a.dz,a.vz);
    assert(a.best>=395 && !a.grounded);
    assert(std::fabs(a.dz-1.f/16.f)<.01f && std::fabs(a.vz+6.21875f)<.01f);
    // Mismatch: python dv -1 -> 121 ticks, dv +1 -> 86 ticks (both end grounded).
    const auto slow=coast(30.f,.3f,249.f,-50.f,250.f,400);
    const auto fast=coast(30.f,.3f,251.f,-50.f,250.f,400);
    std::printf("  dv-1: best=%d grounded=%d  dv+1: best=%d grounded=%d\n",slow.best,slow.grounded,fast.best,fast.grounded);
    assert(slow.best>=100 && slow.best<=140 && slow.grounded);
    assert(fast.best>=70 && fast.best<=100);
    // Slow target, window at 30 u/s.
    assert(coast(32.f-30.f/64.f*.5f,.3f,30.f,-50.f,30.f,300).best>=290);
    // Standing target: at most one tick.
    int most=0;
    for(float relx=28.f;relx<=32.5f;relx+=.25f) for(const float vx:{5.f,20.f,60.f,150.f,250.f})
        for(const float dz0:{.05f,.3f,1.f}) for(const float vz:{-10.f,-50.f,-200.f})
            most=std::max(most,coast(relx,dz0,vx,vz,0.f,10).best);
    std::printf("  standing target max hover=%d\n",most);
    assert(most==1);
    std::puts("PASS: hover physics (moving / mismatch / standing)");
}

static void test_window() {
    const auto w=d::head_overlap_window(250.f);
    assert(std::fabs(w.high-250.f/64.f)<1.e-5f && w.low>d::head_eps && w.valid());
    // Overlap along +x of a hull 2 u over the box's +x face.
    const auto box=box_at({0.f,0.f,0.f});
    assert(std::fabs(d::head_overlap(0,{30.f,0.f,72.f},hull,box)-2.f)<1.e-5f);
    assert(std::fabs(d::head_overlap(1,{-31.f,0.f,72.f},hull,box)-1.f)<1.e-5f);
    assert(d::head_pick_face({0.f,-200.f,0.f},{},box)==3);
    assert(d::head_pick_face({},{-40.f,5.f,0.f},box)==1);
    std::puts("PASS: overlap window / faces");
}

// Closed loop: re-plan every tick with the solver, apply the first wish to
// the true model, target moving at u (direction yaw0, turning turn deg/tick).
struct loop_result { int best{}; int first{-1}; bool landed{}; int ticks{}; };
static loop_result closed_loop(math::vector3 start_rel,math::vector3 v0,float u,float yaw0_deg,float turn_deg,int ticks,bool target_first,bool solver_first) {
    math::vector3 t{0.f,0.f,0.f};
    d::head_body b{{t.x+start_rel.x,t.y+start_rel.y,72.f+start_rel.z},v0};
    loop_result r{};
    int streak=0;
    float yaw=yaw0_deg*3.14159265f/180.f;
    d::head_policy warm{};bool has_warm=false;
    for(int k=0;k<ticks;++k) {
        const math::vector3 tv{u*std::cos(yaw),u*std::sin(yaw),0.f};
        // Solver sees the box where it is at our trace (target_first known).
        auto box=box_at(t);
        const float height=b.origin.z-box.maxs.z;
        const int to_top=d::head_ticks_to_top(height,b.velocity.z,ph.gravity);
        const bool hovering=streak>0;
        const int required=hovering ? d::head_required_hovering : d::head_required;
        const int horizon=d::head_horizon(to_top,required);
        const auto plan=d::head_solve(b,hull,box,tv,solver_first,ph,horizon,required,has_warm ? &warm : nullptr);
        math::vector3 w{};
        float ws=0.f;
        if(plan.valid && plan.best.first_keys) {w={std::cos(plan.best.first_yaw),std::sin(plan.best.first_yaw),0.f};ws=ph.max_speed;}
        if(plan.valid) {warm=plan.best.policy;has_warm=true;}
        if(target_first) {t.x+=tv.x*d::head_dt;t.y+=tv.y*d::head_dt;}
        const auto s=d::head_air_step(b,hull,box_at(t),w,ws,ph);
        if(!target_first) {t.x+=tv.x*d::head_dt;t.y+=tv.y*d::head_dt;}
        yaw+=turn_deg*3.14159265f/180.f;
        const float dz=b.origin.z-72.f;
        const bool hover=!s.grounded && b.velocity.z>=-7.f && b.velocity.z<=-6.f && std::fabs(dz)<.1f && s.clipped;
        if(hover && r.first<0) r.first=k;
        streak=hover ? streak+1 : 0;
        r.best=std::max(r.best,streak);
        r.ticks=k+1;
        if(s.grounded) {r.landed=true;break;}
        if(dz<-10.f) break;
    }
    return r;
}

static void test_controller() {
    // Bhop over a teammate running 250 +x: 40 u above, 70 u/s faster, centre
    // 8 u ahead of theirs; the servo brakes onto the front edge. In the air vn
    // only goes up ~0.9 u/s a tick, so a slower start cannot be caught.
    const auto a=closed_loop({8.f,4.f,40.f},{320.f,0.f,0.f},250.f,0.f,0.f,400,false,false);
    std::printf("  entry from above: first=%d best=%d landed=%d ticks=%d\n",a.first,a.best,a.landed,a.ticks);
    assert(a.first>=0 && a.best>=300);
    // Same with the target processed before us (solver told so).
    const auto b=closed_loop({8.f,4.f,40.f},{320.f,0.f,0.f},250.f,0.f,0.f,400,true,true);
    std::printf("  target first:     first=%d best=%d landed=%d\n",b.first,b.best,b.landed);
    assert(b.first>=0 && b.best>=300);
    // Wrong order belief: a tick of phase error is the whole window at 250 u/s.
    const auto w=closed_loop({8.f,4.f,40.f},{320.f,0.f,0.f},250.f,0.f,0.f,200,true,false);
    std::printf("  wrong order:      first=%d best=%d landed=%d\n",w.first,w.best,w.landed);
    // Diagonal run and a slow turn (0.3 deg/tick: the +x face holds until the
    // target has turned ~70 deg and its x speed no longer carries the window).
    const auto c=closed_loop({20.f,20.f,30.f},{205.f,205.f,0.f},230.f,45.f,0.f,300,false,false);
    const auto e=closed_loop({14.f,0.f,30.f},{300.f,0.f,0.f},240.f,0.f,.3f,300,false,false);
    std::printf("  diagonal: first=%d best=%d  turning: first=%d best=%d\n",c.first,c.best,e.first,e.best);
    assert(c.first>=0 && c.best>=200);
    assert(e.first>=0 && e.best>=150);
    // Standing target: one-tick catch (headbug) from a fall onto the edge.
    const auto s=closed_loop({20.f,0.f,24.f},{60.f,0.f,-100.f},0.f,0.f,0.f,60,false,false);
    std::printf("  standing: first=%d best=%d landed=%d\n",s.first,s.best,s.landed);
    assert(s.first>=0 && s.best==1);
    std::puts("PASS: overlap servo (entry, order, diagonal, turning, standing)");
}

int main() {
    std::setvbuf(stdout,nullptr,_IONBF,0);
    test_slab();
    test_window();
    test_hover_physics();
    test_controller();
    std::puts("PASS: head_surf_test");
    return 0;
}
