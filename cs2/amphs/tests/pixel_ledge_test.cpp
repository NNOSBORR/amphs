// Pixel Surf v32 ledge solver (pixel_ledge.hpp): ledge search from the top,
// push map, catch classifier and the adaptive planner. Pure math, mocked trace.
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <string>
#include <vector>
namespace math {
    struct vector3 {
        float x{},y{},z{};
        vector3 operator+(vector3 v) const {return {x+v.x,y+v.y,z+v.z};}
        vector3 operator*(float f) const {return {x*f,y*f,z*f};}
    };
}
namespace diag {
    enum class level {info};
    inline std::vector<std::string> records;
    template<class... T> void writef(level,const char* format,T... args) {
        char buffer[2048]{};std::snprintf(buffer,sizeof(buffer),format,args...);records.emplace_back(buffer);
    }
}
#include "../project/core/features/movement/pixel_ledge.hpp"
#include "../project/core/features/movement/pixel_ledge_trace.hpp"
namespace d=features::movement::detail;

// World: floor z=0 everywhere; a ledge block x >= 100 with its top at z=24.
// The thin box is +-0.125 wide, 0.125 tall (mins z = 0). Like the engine,
// traces stop 1/32 short of a surface (SAT skin).
static int traces=0;
static d::ledge_hit thin(math::vector3 a,math::vector3 b) {
    ++traces;
    constexpr float wall=100.f,top=24.f,box=d::ledge_thin;
    d::ledge_hit h{};
    const bool start_in=a.x+box>wall && a.z<top;
    if(start_in || a.z<0.f) {h.solid=true;return h;}
    if(std::fabs(a.x-b.x)<1.e-6f && std::fabs(a.y-b.y)<1.e-6f) {
        // vertical (down): lands on the top over the block, else on the floor.
        const float surface=a.x+box>wall ? top : 0.f;
        if(b.z>surface) return h;
        h.hit=true;h.end={a.x,a.y,surface+d::ledge_trace_skin};h.normal={0,0,1};
        return h;
    }
    // horizontal toward +x below the top: the side face.
    if(b.x+box>wall && a.z<top && b.z<top) {
        const float f=(wall-box-d::ledge_trace_skin-a.x)/(b.x-a.x);
        h.hit=true;h.end={a.x+(b.x-a.x)*f,a.y+(b.y-a.y)*f,a.z};h.normal={-1,0,0};
        return h;
    }
    return h;
}

int main() {
    _set_error_mode(_OUT_TO_STDERR);
    _set_abort_behavior(0,_WRITE_ABORT_MSG|_CALL_REPORTFAULT);
    // ---------------------------------------------------------------- search
    {
        // Hull 16 wide, side 0.02 off the face (pixel range), feet 40 above the top.
        const math::vector3 origin{100.f-16.f-.02f,0.f,64.f};
        d::ledge_search_stats s{};
        const auto l=d::find_ledge(thin,origin,16.f,16.f,.7f,nullptr,&s);
        assert(l && l->valid);
        assert(std::fabs(l->normal.x+1.f)<1.e-5f && std::fabs(l->normal.y)<1.e-5f);
        assert(std::fabs(l->top-24.f)<1.e-4f);
        assert(std::fabs(l->gap-.02f)<1.e-3f);
        assert(std::fabs(l->height-40.f)<1.e-4f);
        assert(std::fabs(l->edge-16.02f)<.2f);
        assert(s.traces>0 && s.traces<=200 && s.candidates>=1 && s.far_hits==0);
        assert(std::fabs(d::ledge_gap_at(*l,origin,16.f,16.f)-.02f)<1.e-3f);
        // Same ledge from 6 units out; preferred while locked.
        const auto far=d::find_ledge(thin,math::vector3{100.f-16.f-6.f,0.f,40.f},16.f,16.f,.7f,&*l);
        assert(far && std::fabs(far->gap-6.f)<1.e-3f && d::ledge_same(*far,*l));
        // 20 units off the face: only the far pass sees it (steer from afar).
        {
            d::ledge_search_stats fs{};
            const auto f20=d::find_ledge(thin,math::vector3{100.f-16.f-20.f,0.f,40.f},16.f,16.f,.7f,nullptr,&fs);
            assert(f20 && std::fabs(f20->gap-20.f)<1.e-3f && fs.far_hits>=1);
        }
        // Out of reach: 30 units off the face.
        assert(!d::find_ledge(thin,math::vector3{100.f-16.f-30.f,0.f,40.f},16.f,16.f,.7f));
        // Thin wall (1 u thick, floor behind it): the 12 u sample lands behind
        // the wall; the near samples find its top.
        {
            const auto rail=[](math::vector3 a,math::vector3 b) {
                constexpr float wall=100.f,back=101.f,top=24.f,box=d::ledge_thin;
                d::ledge_hit h{};
                const bool over=a.x+box>wall && a.x-box<back;
                if((over && a.z<top) || a.z<0.f) {h.solid=true;return h;}
                if(std::fabs(a.x-b.x)<1.e-6f && std::fabs(a.y-b.y)<1.e-6f) {
                    const float surface=over ? top : 0.f;
                    if(b.z>surface) return h;
                    h.hit=true;h.end={a.x,a.y,surface+d::ledge_trace_skin};h.normal={0,0,1};return h;
                }
                if(b.x+box>wall && a.x<wall && a.z<top && b.z<top) {
                    const float f=(wall-box-d::ledge_trace_skin-a.x)/(b.x-a.x);
                    h.hit=true;h.end={a.x+(b.x-a.x)*f,a.y+(b.y-a.y)*f,a.z};h.normal={-1,0,0};
                }
                return h;
            };
            const auto r=d::find_ledge(rail,math::vector3{100.f-16.f-.02f,0.f,64.f},16.f,16.f,.7f);
            assert(r && std::fabs(r->top-24.f)<1.e-3f && std::fabs(r->gap-.02f)<1.e-3f && r->normal.x<-.99f);
        }
        // Tiny trim: a 0.5 u lip sticking 0.4 u out of the wall below it. The
        // face is the trim's (x=99.6), not the wall's 1 u under the top.
        {
            const auto trim=[](math::vector3 a,math::vector3 b) {
                constexpr float wall=100.f,lip=99.6f,lip_low=23.5f,top=24.f,box=d::ledge_thin;
                d::ledge_hit h{};
                const auto solid_at=[&](float x,float z){return z<0.f || (x+box>wall && z<top) || (x+box>lip && z<top && z+box>lip_low);};
                if(solid_at(a.x,a.z)) {h.solid=true;return h;}
                if(std::fabs(a.x-b.x)<1.e-6f && std::fabs(a.y-b.y)<1.e-6f) {
                    const float surface=a.x+box>lip ? top : 0.f;
                    if(b.z>surface) return h;
                    h.hit=true;h.end={a.x,a.y,surface+d::ledge_trace_skin};h.normal={0,0,1};return h;
                }
                const float face=(a.z+box>lip_low) ? lip : wall;
                if(b.x+box>face && a.z<top) {
                    const float f=(face-box-d::ledge_trace_skin-a.x)/(b.x-a.x);
                    h.hit=true;h.end={a.x+(b.x-a.x)*f,a.y+(b.y-a.y)*f,a.z};h.normal={-1,0,0};
                }
                return h;
            };
            const auto r=d::find_ledge(trim,math::vector3{99.6f-16.f-.02f,0.f,64.f},16.f,16.f,.7f);
            assert(r && std::fabs(r->gap-.02f)<1.e-3f);
        }
        // Top too far below the feet / feet already below the top - 8.
        assert(!d::find_ledge(thin,math::vector3{100.f-16.f-.02f,0.f,24.f+130.f},16.f,16.f,.7f));
        assert(!d::find_ledge(thin,math::vector3{100.f-16.f-.02f,0.f,24.f-9.f},16.f,16.f,.7f));
    }
    // ------------------------------------------------------------ gain hold
    {
        // Face normal -x (wall at +x), sliding +y at 200 u/s: the gain wish
        // points along +y and INTO the wall (+x), v.w below the 30 cap.
        const math::vector3 n{-1.f,0.f,0.f},v{0.f,200.f,-6.2f};
        const auto y=d::ledge_gain_wish_yaw(n,v,30.f,1.f);
        assert(y);
        const float r=*y*std::numbers::pi_v<float>/180.f;
        assert(std::cos(r)>0.f && std::sin(r)>0.f);
        assert(std::fabs(std::sin(r)*200.f-15.f)<.1f);   // max gain: v.w = W/2
        const auto z=d::ledge_gain_wish_yaw(n,v,30.f,0.f);
        assert(z && std::fabs(std::sin(*z*std::numbers::pi_v<float>/180.f)*200.f-30.f)<.1f);   // f=0: zero-accel edge
        assert(!d::ledge_gain_wish_yaw(n,math::vector3{0.f,20.f,-6.2f},30.f,1.f));
    }
    // ------------------------------------------------------ corner brake
    {
        // Lip B face at y = 100 facing -y (the hull south of it), hull closing at 150 u/s.
        d::ledge_target b{};b.valid=true;b.normal={0.f,-1.f,0.f};b.face={0.f,100.f,24.f};b.top=24.f;
        const math::vector3 v{0.f,150.f,-6.2f};
        assert(d::ledge_corner_brake_slices(b,math::vector3{0.f,100.f-16.f-1.f,24.06f},v,16.f,16.f,.013f,46.875f)==64);  // 1 u: full brake
        const int k=d::ledge_corner_brake_slices(b,math::vector3{0.f,100.f-16.f-2.f,24.06f},v,16.f,16.f,.013f,46.875f);
        assert(k>55 && k<64);                                                                                        // 2 u: partial pulse
        assert(d::ledge_corner_brake_slices(b,math::vector3{0.f,100.f-16.f-3.f,24.06f},v,16.f,16.f,.013f,46.875f)==0);   // 3 u: coast
        assert(d::ledge_corner_brake_slices(b,math::vector3{0.f,100.f-16.f-1.f,24.06f},math::vector3{0.f,-50.f,-6.2f},16.f,16.f,.013f,46.875f)==0);  // moving away
    }
    // ------------------------------------------------------------ lean hold
    {
        // Wall at +x (normal -x), sliding +y: into-side lean leans toward +x.
        const math::vector3 n{-1.f,0.f,0.f},v{0.f,200.f,-6.2f};
        const auto in=d::ledge_lean_yaw(n,v,30.f,1.f),out=d::ledge_lean_yaw(n,v,30.f,-1.f);
        assert(in && out);
        const float ri=*in*std::numbers::pi_v<float>/180.f,ro=*out*std::numbers::pi_v<float>/180.f;
        assert(std::fabs(std::cos(ri)-.5f)<1.e-3f && std::sin(ri)>.86f);
        assert(std::fabs(std::cos(ro)+.5f)<1.e-3f && std::sin(ro)>.86f);
        assert(!d::ledge_lean_yaw(n,math::vector3{0.f,2.f,-6.2f},30.f,1.f));
    }
    // ----------------------------------------------------------------- steer
    {
        // Face normal -x: tangent (-n.y, n.x) = (0,-1). Looking +y (yaw 90):
        // W points along -tangent, S along +tangent, A/D into/out of the wall.
        const math::vector3 n{-1.f,0.f,0.f};
        assert(d::ledge_steer_desire(n,90.f,1.f,0.f)==-1);
        assert(d::ledge_steer_desire(n,90.f,-1.f,0.f)==1);
        assert(d::ledge_steer_desire(n,90.f,0.f,1.f)==0);
        assert(d::ledge_steer_desire(n,90.f,0.f,0.f)==0);
        // Looking at the wall (yaw 0): A (left = +y) is -tangent.
        assert(d::ledge_steer_desire(n,0.f,0.f,1.f)==-1);
    }
    // ---------------------------------------------------------------- corner
    {
        // Block x >= 100, y >= 0, top 24: a convex corner at (100, 0).
        const auto box_corner=[](math::vector3 a,math::vector3 b) {
            constexpr float top=24.f,box=d::ledge_thin;
            d::ledge_hit h{};
            const auto inside=[&](float x,float y){return x+box>100.f && y+box>0.f;};
            if((inside(a.x,a.y) && a.z<top) || a.z<0.f) {h.solid=true;return h;}
            if(std::fabs(a.x-b.x)<1.e-6f && std::fabs(a.y-b.y)<1.e-6f) {
                const float surface=inside(a.x,a.y) ? top : 0.f;
                if(b.z>surface) return h;
                h.hit=true;h.end={a.x,a.y,surface+d::ledge_trace_skin};h.normal={0,0,1};return h;
            }
            if(a.z>=top) return h;
            const auto enter=[](float a0,float b0,float thr) {
                if(a0>thr) return 0.f;
                if(b0<=a0) return 2.f;
                return (thr-a0)/(b0-a0);
            };
            const float fx=enter(a.x,b.x,100.f-box),fy=enter(a.y,b.y,-box);
            const float f=std::max(fx,fy);
            if(f>1.f) return h;
            h.hit=true;
            if(fx>=fy) {const float g=(100.f-box-d::ledge_trace_skin-a.x)/(b.x-a.x);h.end={a.x+(b.x-a.x)*g,a.y+(b.y-a.y)*g,a.z};h.normal={-1,0,0};}
            else {const float g=(-box-d::ledge_trace_skin-a.y)/(b.y-a.y);h.end={a.x+(b.x-a.x)*g,a.y+(b.y-a.y)*g,a.z};h.normal={0,-1,0};}
            return h;
        };
        // Hanging on the x = 100 face, sliding toward -y at 200 u/s.
        const math::vector3 o{100.f-16.f-.013f,10.f,24.f+.0625f},v{0.f,-200.f,-6.2f};
        const auto a=d::find_ledge(box_corner,o,16.f,16.f,.7f);
        assert(a && a->normal.x<-.99f && std::fabs(a->top-24.f)<1.e-3f);
        int traces=0;
        const auto b=d::find_corner(box_corner,*a,o,v,16.f,16.f,.7f,&traces);
        assert(b && b->normal.y<-.99f && std::fabs(b->top-24.f)<1.e-3f && std::fabs(b->face.y)<1.e-3f && traces>0);
        // Hull north side 10+16 = 26 past the y = 0 plane: gap -26.
        assert(std::fabs(b->gap+26.f)<1.e-3f);
        // Slow along the lip: no corner search.
        assert(!d::find_corner(box_corner,*a,o,math::vector3{0.f,-2.f,-6.2f},16.f,16.f,.7f));
        // Far from the turned lip (gap -26) the wish keeps sliding; 1 u short
        // of its window at 200 u/s it brakes the -y motion (+y component).
        const auto run=d::ledge_corner_wish(*a,*b,.013f,.25f,o,v,16.f,16.f,30.f,46.875f);
        // (it cannot add speed along a 200 u/s slide: a zero-accel wish)
        assert(run);
        const auto yaw=d::ledge_corner_wish(*a,*b,.013f,.25f,math::vector3{o.x,-15.f,o.z},v,16.f,16.f,30.f,46.875f);
        assert(yaw && std::sin(*yaw*std::numbers::pi_v<float>/180.f)>.5f);
        // Concave helper: a lip facing the hull that the hull moves toward.
        d::ledge_target c{};c.valid=true;c.normal={0,1,0};c.face={0,-30,24};c.top=24.f;
        assert(d::ledge_corner_target(c,math::vector3{0,-10,24.f+.0625f},v,16.f,16.f));
        assert(!d::ledge_corner_target(c,math::vector3{0,-10,24.f+.0625f},math::vector3{0,200,-6.2f},16.f,16.f));
    }
    // -------------------------------------------------------------- push map
    {
        const math::vector3 n{-1.f,0.f,0.f};
        const auto f=d::make_ledge_frame(n,math::vector3{0.f,250.f,-200.f},90.f,30.f,46.875f);
        assert(f.valid && std::fabs(f.tangent.y-1.f)<1.e-5f && std::fabs(f.along-250.f)<1.e-3f);
        assert(f.hi<f.lo);
        // p=0: exactly the zero-accel angle (v.w = 30, no push; margin 0).
        const auto w0=d::ledge_push_direction(f,0.f);
        const float dot0=w0.y*250.f;
        assert(std::fabs(dot0-30.f)<.01f);
        // into (+) points at the face (+x here), out (-) away, |p|=1 = full accel.
        const auto in=d::ledge_push_direction(f,1.f),out=d::ledge_push_direction(f,-1.f);
        assert(in.x>.99f && out.x<-.99f);
        assert(std::fabs(30.f-in.y*250.f-46.875f)<.05f);
        // Slow along the wall: the tangent follows the camera.
        const auto slow=d::make_ledge_frame(n,math::vector3{0.f,0.f,-50.f},-90.f,30.f,46.875f);
        assert(slow.valid && slow.tangent.y<-.99f);
    }
    // ------------------------------------------------------------ classifier
    {
        d::ledge_target l{};l.normal={-1,0,0};l.face={100,0,23};l.top=24.f;l.valid=true;
        const d::ledge_tick now{{84.f-.02f,0,30.f},{0,250,-200.f},false};
        // Falls, clips at the top (vz -200 -> -6.2), hangs 4 ticks -> catch.
        d::ledge_tracker t{l,16,16,d::ledge_required,12,now,false};
        float z=30.f;
        int i=0;
        for(;i<3;++i) {z-=200.f/64.f;assert(t.feed(i,{{84.f-.02f,0,z},{0,250,-200.f},false}));}
        bool going=true;
        for(int k=0;k<4 && going;++k,++i) {z-=6.2f/64.f;going=t.feed(i,{{84.f-.02f,0,24.0625f-k*.1f},{0,250,-6.2f},false});}
        assert(!going && t.status==d::ledge_status::catched && t.first_catch==3);
        // Lands on the top -> over; falls past -> off.
        d::ledge_tracker over{l,16,16,4,12,now,false};
        assert(!over.feed(0,{{90,0,24},{0,0,0},true}) && over.status==d::ledge_status::over);
        d::ledge_tracker off{l,16,16,4,12,now,false};
        assert(!off.feed(0,{{60,0,10},{0,0,-300},false}) && off.status==d::ledge_status::off);
        // Too wide (gap 3) never catches: falls past.
        d::ledge_tracker wide{l,16,16,4,12,now,false};
        assert(wide.feed(0,{{81,0,25},{0,0,-200},false}));
        assert(wide.feed(1,{{81,0,24.05f},{0,0,-6.2f},false}) && wide.streak==0);
        // Held to the horizon with two catch ticks.
        d::ledge_tracker held{l,16,16,12,2,{{83.98f,0,24.1f},{0,250,-6.2f},false},true};
        assert(held.feed(0,{{83.98f,0,24.0f},{0,250,-6.2f},false}));
        assert(held.feed(1,{{83.98f,0,23.9f},{0,250,-6.2f},false}));
        held.finish();
        assert(held.status==d::ledge_status::catched);
        // Horizon / timing helpers.
        assert(d::ledge_ticks_to_top(0.f,-6.f,800.f)==0);
        const int k=d::ledge_ticks_to_top(40.f,-200.f,800.f);
        assert(k>=10 && k<=14);
        assert(d::ledge_horizon(k,4)==std::min(4+k+6,32));
        assert(d::ledge_too_early(140.f,0.f,800.f) && !d::ledge_too_early(120.f,0.f,800.f) && !d::ledge_too_early(20.f,-100.f,800.f));
    }
    // --------------------------------------------------------------- planner
    {
        // Scripted world: catch only for p in [0.30, 0.42]; below = off (falls
        // past), above = over (pushed onto the top).
        const auto world=[](float p) {
            if(p>=.30f && p<=.42f) return d::ledge_status::catched;
            return p<.30f ? d::ledge_status::off : d::ledge_status::over;
        };
        d::ledge_planner pl{};
        pl.seed(nullptr,nullptr,nullptr);
        float p{};int sims=0;
        while(pl.next(p)) {pl.result(p,world(p));++sims;}
        // Sweep hits .375; the interval converges on [.30,.42].
        assert(pl.found && !pl.warm_hit);
        assert(std::fabs(pl.ok_low-.30f)<.02f && std::fabs(pl.ok_high-.42f)<.02f);
        assert(std::fabs(pl.answer()-.336f)<.02f && sims<=d::ledge_max_samples);
        // Warm start: the live command still catches -> one simulation.
        d::ledge_planner warm{};
        const float last=.35f,low=.30f,high=.42f;
        warm.seed(&last,&low,&high);
        int n=0;
        while(warm.next(p)) {warm.result(p,world(p));++n;}
        assert(warm.found && warm.warm_hit && n==1 && warm.answer()==.35f);
        // Narrow catch between sweep samples: found by the off/over bracket.
        const auto narrow=[](float p) {
            if(p>=.2001f && p<=.2005f) return d::ledge_status::catched;
            return p<.2001f ? d::ledge_status::off : d::ledge_status::over;
        };
        d::ledge_planner br{};
        br.seed(nullptr,nullptr,nullptr);
        while(br.next(p)) br.result(p,narrow(p));
        assert(br.found && br.bracket_win && std::fabs(br.answer()-.2003f)<.001f);
        // Nothing catches, no off/over pair: done without an answer.
        d::ledge_planner none{};
        none.seed(nullptr,nullptr,nullptr);
        int m=0;
        while(none.next(p)) {none.result(p,d::ledge_status::off);++m;}
        assert(!none.found && m==9);
        // v32b speed gain: the gain push inside a fresh interval is verified
        // (20% margin) and wins; outside the margin it is clamped.
        d::ledge_planner g{};
        g.prefer_gain(.33f);
        g.seed(nullptr,nullptr,nullptr);
        while(g.next(p)) g.result(p,world(p));
        assert(g.found && g.gain_ok && std::fabs(g.answer()-.33f)<1.e-6f);
        d::ledge_planner gc{};
        gc.prefer_gain(.9f);
        gc.seed(nullptr,nullptr,nullptr);
        while(gc.next(p)) gc.result(p,world(p));
        assert(gc.found && gc.gain_ok && gc.answer()<.42f && gc.answer()>.38f);
        // The gain push does not catch: the interval centre stays.
        const auto holed=[&](float p) { return std::fabs(p-.33f)<.005f ? d::ledge_status::off : world(p); };
        d::ledge_planner gr{};
        gr.prefer_gain(.33f);
        gr.seed(nullptr,nullptr,nullptr);
        while(gr.next(p)) gr.result(p,holed(p));
        assert(gr.found && !gr.gain_ok && gr.gain_rejected && std::fabs(gr.answer()-.336f)<.02f);
        // Warm: the gain push inside the last interval goes first.
        d::ledge_planner gw{};
        gw.prefer_gain(.33f);
        const float lp=.40f;
        gw.seed(&lp,&low,&high);
        int k=0;
        while(gw.next(p)) {gw.result(p,world(p));++k;}
        assert(gw.warm_hit && k==1 && gw.answer()==.33f);
    }
    // ------------------------------------------------------- air stuck (v32c)
    {
        const auto f=d::make_ledge_frame(math::vector3{-1.f,0.f,0.f},math::vector3{0.f,200.f,-6.2f},90.f,30.f,46.875f);
        // Brake: against the along-wall motion, tilted into the face for p > 0.
        const auto b0=d::ledge_brake_direction(f,0.f),bin=d::ledge_brake_direction(f,1.f);
        assert(b0.y<-.999f && std::fabs(b0.x)<1.e-5f);
        assert(bin.y<-.99f && bin.x>0.f && bin.x<.06f);
        // Pulse 90 = straight into the face (+x here).
        const auto in=d::ledge_pulse_direction(f,90.f);
        assert(in.x>.999f);
        // Slices: 0.732 u/s per 1/64 of a full air tick (46.875 u/s).
        assert(std::fabs(d::ledge_slice_gain(46.875f)-.732421875f)<1.e-6f);
        assert(d::ledge_pulse_slices(.3f,46.875f)==1 && d::ledge_pulse_slices(7.3f,46.875f)==10);
        assert(d::ledge_pulse_slices(200.f,46.875f)==63);
        // Single key: camera yaw 90 (+y). +x is to the right -> D (1024) with no turn;
        // -y is behind -> S (16).
        const auto right=d::ledge_encode_single_key(math::vector3{1.f,0.f,0.f},90.f);
        assert(right.valid && right.button==1024 && std::fabs(right.yaw_delta)<1.e-4f && right.left==-1.f);
        const auto back=d::ledge_encode_single_key(math::vector3{0.f,-1.f,0.f},90.f);
        assert(back.valid && back.button==16 && back.forward==-1.f);
        const auto tilted=d::ledge_encode_single_key(math::vector3{1.f,.1f,0.f},90.f);
        assert(tilted.button==1024 && tilted.yaw_delta>5.f && tilted.yaw_delta<6.f);
        // Stuck signature: caught ticks with vz exactly 0 and |v_xy| < 1.
        d::ledge_target l{};l.normal={-1,0,0};l.face={100,0,23};l.top=24.f;l.valid=true;
        d::ledge_tracker t{l,16,16,12,8,{{83.98f,0,24.05f},{0,.5f,-6.2f},false},true};
        assert(t.feed(0,{{83.98f,0,24.03125f},{0,.4f,0.f},false}));
        assert(t.feed(1,{{83.98f,0,24.03125f},{0,0.f,0.f},false}));
        assert(t.stuck_ticks==2 && t.streak==2);
    }
    // ------------------------------------------- closed-loop catch policy (v32d)
    {
        const math::vector3 n{-1.f,0.f,0.f};
        const math::vector3 v{0.f,200.f,-120.f};
        const auto f=d::make_ledge_frame(n,v,90.f,30.f,46.875f);
        // dvn falls monotonically from out (-1) to in (+1); into the face = toward
        // +x here = negative along the outward normal.
        float prev=d::ledge_push_dvn(f,v,-1.f,30.f,46.875f);
        assert(prev>40.f);
        for(int i=-9;i<=10;++i) {
            const float cur=d::ledge_push_dvn(f,v,static_cast<float>(i)/10.f,30.f,46.875f);
            assert(cur<=prev+1.e-4f);
            prev=cur;
        }
        assert(prev<-40.f);
        // The solve hits small targets exactly (the catch needs |dn| tiny).
        for(const float target:{-.3f,.0f,.5f,-5.f,12.f}) {
            const float q=d::ledge_solve_push(f,v,target,30.f,46.875f);
            assert(std::fabs(d::ledge_push_dvn(f,v,q,30.f,46.875f)-target)<.02f);
        }
        assert(d::ledge_solve_push(f,v,1000.f,30.f,46.875f)==-1.f && d::ledge_solve_push(f,v,-1000.f,30.f,46.875f)==1.f);
        // Policy: too far (gap 2) -> push in; gap at target with no normal speed ->
        // only the small inward bias.
        d::ledge_target l{};l.normal=n;l.face={100,0,23};l.top=24.f;l.valid=true;
        const d::ledge_policy pol{.013f,-.3f,16.f};
        const float far=d::ledge_policy_push(l,pol,math::vector3{100.f-16.f-2.f,0,40},v,90.f,16,16,30.f,46.875f);
        assert(far>0.f);
        const float hold=d::ledge_policy_push(l,pol,math::vector3{100.f-16.f-.013f,0,40},v,90.f,16,16,30.f,46.875f);
        const auto hf=d::make_ledge_frame(n,v,90.f,30.f,46.875f);
        assert(std::fabs(d::ledge_push_dvn(hf,v,hold,30.f,46.875f)-(-.3f))<.02f);
        // Already drifting in at 3 u/s with the gap on target: push back out.
        const math::vector3 vin{3.f,200.f,-120.f};
        const float brake=d::ledge_policy_push(l,pol,math::vector3{100.f-16.f-.013f,0,40},vin,90.f,16,16,30.f,46.875f);
        assert(brake<0.f);
        // Fast law: deadbeat near the target, braking curve far from it.
        const d::ledge_policy fast{.013f,0.f,16.f,true};
        const auto vt=math::vector3{0.f,200.f,-120.f};
        const float near_q=d::ledge_policy_push(l,fast,math::vector3{100.f-16.f-.113f,0,40},vt,90.f,16,16,30.f,46.875f);
        assert(std::fabs(d::ledge_push_dvn(hf,vt,near_q,30.f,46.875f)-(-12.8f))<.05f);  // 0.1 u error: mean 6.4 u/s in -> 12.8 after, one tick
        // Jump-off approach (trace 23:07): 0.413 u short at 48.9 u/s out -> brake
        // to 3.9 u/s (the tick moves the mean, 26.4 u/s = 0.413 u).
        {
            const auto vo=math::vector3{-48.9f,200.f,-200.f};
            const auto of=d::make_ledge_frame(n,vo,90.f,30.f,46.875f);
            const float q=d::ledge_policy_push(l,fast,math::vector3{100.f-16.f+.4f,0,40},vo,90.f,16,16,30.f,46.875f);
            // The cone counts the normal speed: a partial brake exists (the
            // along-only cone jumped from 0 to the full -46.7 u/s).
            assert(std::fabs(d::ledge_push_dvn(of,vo,q,30.f,46.875f)-(-44.94f))<.5f);
        }
        const float far_q=d::ledge_policy_push(l,fast,math::vector3{100.f-16.f-5.f,0,40},vt,90.f,16,16,30.f,46.875f);
        assert(far_q>0.f && d::ledge_push_dvn(hf,vt,far_q,30.f,46.875f)<-40.f);          // far: full push in
        // Entry: 3 u above the top falling at 200 u/s (crossing within 2 ticks):
        // only the bias, whatever the gap error (here 0.5 u too far out).
        const d::ledge_policy entry_pol{.013f,-.6f,16.f,false};
        const auto vfall=math::vector3{0.f,200.f,-200.f};
        const auto ef=d::make_ledge_frame(n,vfall,90.f,30.f,46.875f);
        const float entry_q=d::ledge_policy_push(l,entry_pol,math::vector3{100.f-16.f-.5f,0,24.f+3.f},vfall,90.f,16,16,30.f,46.875f,800.f);
        assert(std::fabs(d::ledge_push_dvn(ef,vfall,entry_q,30.f,46.875f)-(-.6f))<.02f);
        // Same state 40 u above: the P term still steers the gap.
        const float approach_q=d::ledge_policy_push(l,entry_pol,math::vector3{100.f-16.f-.5f,0,24.f+40.f},vfall,90.f,16,16,30.f,46.875f,800.f);
        assert(d::ledge_push_dvn(ef,vfall,approach_q,30.f,46.875f)<-7.f);
        // 2026-10-31 late lock: 4 ticks above the band falling at 300 u/s, 0.18 u
        // out. P alone asks 16*0.167+0.6 = 3.3 u/s (crosses ~0.07 out). The
        // cruise term (2026-11-13, mean motion of the tick) lands the gap at the
        // end of the brake tick: 2 ticks of travel, the first from rest and the
        // brake down to the bias -> (128*-0.167 - 0 + 0.6)/(2*2) = -5.19 u/s.
        {
            const auto v3=math::vector3{0.f,200.f,-300.f};
            const auto f3=d::make_ledge_frame(n,v3,90.f,30.f,46.875f);
            const int band=d::ledge_ticks_to_band(19.f,-300.f,800.f);
            assert(band==4);
            const float late_q=d::ledge_policy_push(l,entry_pol,math::vector3{100.f-16.f-.18f,0,24.f+19.f},v3,90.f,16,16,30.f,46.875f,800.f);
            const float want=d::ledge_cruise_vn(.013f-.18f,0.f,-.6f,band-d::ledge_entry_ticks);
            assert(std::fabs(want-(-5.19f))<.05f);
            assert(std::fabs(d::ledge_push_dvn(f3,v3,late_q,30.f,46.875f)-want)<.05f);
            assert(std::fabs(d::ledge_policy_target_vn(l,entry_pol,math::vector3{100.f-16.f-.18f,0,24.f+19.f},v3,16,16,46.875f,800.f)-want)<1.e-3f);
            assert(d::ledge_cruise_vn(-.1f,0.f,0.f,0)==0.f && d::ledge_ticks_to_band(1.f,-300.f,800.f)==0);
            // The plan closes: T ticks at v (the first one from vn), then the
            // brake tick to `after`, moves exactly the error (mean motion).
            for(const int ticks:{1,3,20}) for(const float vn0:{57.7f,-12.f}) {
                const float e=-11.9f,after=-.15f;
                const float v=d::ledge_cruise_vn(e,vn0,after,ticks);
                const float moved=(vn0+v)/128.f+v*static_cast<float>(ticks-1)/64.f+(v+after)/128.f;
                assert(std::fabs(moved-e)<1.e-3f);
            }
        }
        // Closed loop with the engine's tick (2026-11-13, Mirage attempts 26/27:
        // jump off the top, lock at the apex ~12 u out and 57 u/s outward). Half
        // gravity, air accel along the push, the hull moves by the MEAN of the
        // normal speed before/after, the SAT window at the top. The speed-after
        // arrival landed 0.29 u past the face - on the top - with every gap/bias
        // of the grid; the cruise term catches on the first controller.
        {
            struct sim_state { float gap,vn,along,dz,vz; };
            enum class sim_end { fell, landed, caught };
            const auto fly=[&](sim_state s,const d::ledge_policy& pol,bool speed_after,int* idle_ticks=nullptr,int* key_flips=nullptr) {
                int hang=0,last_side=0;
                for(int i=0;i<90;++i) {
                    const math::vector3 origin{100.f-16.f-s.gap,0.f,24.f+s.dz};
                    math::vector3 v{-s.vn,s.along,s.vz};
                    float q=d::ledge_policy_push(l,pol,origin,v,90.f,16,16,30.f,46.875f,800.f);
                    if(speed_after) {
                        // the law before 2026-11-13
                        const int band=d::ledge_ticks_to_band(s.dz,s.vz,800.f);
                        const float e=pol.gap_target-s.gap;
                        bool entry=false;
                        {
                            float dz=s.dz,vv=s.vz;
                            if(dz>.1f) for(int k=1;k<=d::ledge_entry_ticks && !entry;++k) {vv-=800.f/128.f;dz+=vv/64.f;vv-=800.f/128.f;entry=dz<=2.f;}
                        }
                        float steer=std::clamp(pol.gain*e,-d::ledge_p_limit,d::ledge_p_limit);
                        const float arrive=band>d::ledge_entry_ticks ? e*64.f/static_cast<float>(band-d::ledge_entry_ticks) : 0.f;
                        if(std::fabs(arrive)>std::fabs(steer)) steer=arrive;
                        const float target=entry ? pol.bias : steer+pol.bias;
                        q=d::ledge_solve_push(d::make_ledge_frame(n,v,90.f,30.f,46.875f),v,target-s.vn,30.f,46.875f);
                    }
                    if(idle_ticks && q==d::ledge_idle_push) ++*idle_ticks;
                    if(key_flips && !hang) {
                        const int side=q>=0.f ? 1 : -1;
                        if(last_side && side!=last_side) ++*key_flips;
                        last_side=side;
                    }
                    const auto w=d::ledge_push_direction(d::make_ledge_frame(n,v,90.f,30.f,46.875f),q);
                    const float vz=s.vz-800.f/128.f;
                    const float add=std::clamp(30.f-(v.x*w.x+v.y*w.y),0.f,46.875f);
                    const float vn0=s.vn;
                    v.x+=add*w.x;v.y+=add*w.y;
                    s.vn=-v.x;s.along=v.y;
                    const float dn=(vn0+s.vn)*.5f/64.f;
                    const float g_end=s.gap+dn,dz_end=s.dz+vz/64.f;
                    if(s.dz>=1.f/16.f-1.e-4f && dz_end<1.f/16.f) {
                        const float frac=std::clamp((s.dz-1.f/16.f)/std::max(s.dz-dz_end,1.e-6f),0.f,1.f);
                        const float g_cross=s.gap+dn*frac;
                        if(g_cross>0.f && g_cross<d::ledge_gap_window && g_end>0.f && g_end<d::ledge_gap_window) {
                            if(++hang>=d::ledge_required) return sim_end::caught;
                            s.gap=g_end;s.dz=1.f/16.f;s.vz=-6.21875f;
                            continue;
                        }
                        if(g_cross<=0.f || g_end<=0.f) return sim_end::landed;
                        return sim_end::fell;
                    }
                    s.gap=g_end;s.dz=dz_end;s.vz=vz-800.f/128.f;
                }
                return sim_end::fell;
            };
            const sim_state apex26{11.90302f,57.672f,233.9f,55.8594f,-.734f};
            const sim_state apex27{11.20392f,57.484f,228.4f,55.8594f,-.734f};
            const sim_state inside25{-3.13269f,89.891f,283.9f,22.2031f,-174.516f};
            const d::ledge_policy first{d::ledge_policy_gaps[0],d::ledge_policy_biases[0],d::ledge_p_gain,false};
            for(const auto& s:{apex26,apex27}) {
                assert(fly(s,first,true)==sim_end::landed);
                for(const float gap:d::ledge_policy_gaps) for(const float bias:d::ledge_policy_biases)
                    assert(fly(s,d::ledge_policy{gap,bias,d::ledge_p_gain,false},true)==sim_end::landed);
                assert(fly(s,first,false)==sim_end::caught);
            }
            assert(fly(inside25,first,true)!=sim_end::caught);
            assert(fly(inside25,first,false)==sim_end::caught);
            // The fallback steer's controller catches the same starts.
            const d::ledge_policy fallback{d::ledge_fallback_gap,d::ledge_fallback_bias,d::ledge_p_gain,false};
            for(const auto& s:{apex26,apex27,inside25}) assert(fly(s,fallback,false)==sim_end::caught);
            // Idle push: the cruise is held on the zero-accel edge instead of
            // +-0.002 dithering (in game: A, D, A, D... for 20 commands).
            int idle=0,flips=0;
            assert(fly(apex26,first,false,&idle,&flips)==sim_end::caught);
            assert(idle>=12 && flips<=2);
            const auto fi=d::make_ledge_frame(n,math::vector3{35.f,240.f,-100.f},90.f,30.f,46.875f);
            assert(std::fabs(d::ledge_push_dvn(fi,math::vector3{35.f,240.f,-100.f},d::ledge_idle_push,30.f,46.875f))<1.e-3f);
            // Entry and hang keep the exact solve (no idle there).
            assert(!d::ledge_approaching(l,math::vector3{83.9f,0,24.f+3.f},math::vector3{0.f,200.f,-200.f},800.f));
            assert(!d::ledge_approaching(l,math::vector3{83.9f,0,24.0625f},math::vector3{0.f,200.f,-6.2f},800.f));
            assert(d::ledge_approaching(l,math::vector3{83.9f,0,24.f+40.f},math::vector3{0.f,200.f,-100.f},800.f));
        }
        // Classifier: a run that ends standing on the top without a catch is
        // flagged (telemetry law=(landed=)); a catch that later lands is not.
        {
            d::ledge_tracker t{l,16,16,d::ledge_required,32,{{83.5f,0,30.f},{0,200.f,-250.f},false},false};
            assert(t.feed(0,{{83.9f,0,26.f},{0,200.f,-262.5f},false}));
            assert(!t.feed(1,{{84.3f,0,24.03125f},{0,200.f,0.f},true}));
            assert(t.status==d::ledge_status::over && t.landed);
        }
        // Nudge: projection on the velocity = cap - add, tilted out/in of the face.
        for(const float side:{1.f,-1.f}) {
            const auto vv=math::vector3{0.f,200.f,-6.2f};
            const auto y=d::ledge_nudge_yaw(n,vv,30.f,.05f,side);
            assert(y);
            const float r=*y*std::numbers::pi_v<float>/180.f;
            assert(std::fabs(std::cos(r)*vv.x+std::sin(r)*vv.y-29.95f)<.01f);
            assert((std::cos(r)*n.x+std::sin(r)*n.y)*side>0.f);
        }
        // Bang-bang hold: 1/64 u/s in above the target gap, out below it.
        const d::ledge_policy bang{.0137f,1.f/64.f,0.f,false,true};
        const auto vh=math::vector3{0.f,66.f,-6.2f};
        const auto bf=d::make_ledge_frame(n,vh,90.f,30.f,46.875f);
        const float in_q=d::ledge_policy_push(l,bang,math::vector3{100.f-16.f-.02f,0,24.06f},vh,90.f,16,16,30.f,46.875f,800.f);
        assert(std::fabs(d::ledge_push_dvn(bf,vh,in_q,30.f,46.875f)-(-1.f/64.f))<.002f);
        const float out_q=d::ledge_policy_push(l,bang,math::vector3{100.f-16.f-.005f,0,24.06f},vh,90.f,16,16,30.f,46.875f,800.f);
        assert(std::fabs(d::ledge_push_dvn(bf,vh,out_q,30.f,46.875f)-(1.f/64.f))<.002f);
    }
    // ------------------------------------------------------------ speed gain
    {
        const auto f=d::make_ledge_frame(math::vector3{-1.f,0.f,0.f},math::vector3{0.f,200.f,-6.2f},90.f,30.f,46.875f);
        const float m=d::ledge_gain_push(f,30.f);
        assert(m>0.f && m<1.f);
        const float best=d::ledge_push_gain(f,m,30.f,46.875f);
        assert(std::fabs(best-1.125f)<.01f);                 // (W - W/2) * W/2v
        for(const float q:{0.f,m-.1f,m+.1f,1.f}) assert(d::ledge_push_gain(f,q,30.f,46.875f)<=best+1.e-4f);
        assert(std::fabs(d::ledge_push_gain(f,-m,30.f,46.875f)-best)<1.e-4f);   // same gain on the far side
        // ~+36 u/s per half second at 200 u/s (devlog: ~+25).
        assert(best*32.f>25.f && best*32.f<45.f);
        const auto slow=d::make_ledge_frame(math::vector3{-1.f,0.f,0.f},math::vector3{0.f,20.f,-6.2f},90.f,30.f,46.875f);
        assert(d::ledge_gain_push(slow,30.f)==0.f);
    }
    // ------------------------------------------------------------- telemetry
    {
        d::ledge_stats s{};
        s.cmds=10;s.locks=4;s.commits=2;s.found=1;
        d::flush_ledge_stats(s);
        assert(diag::records.size()==1 && diag::records[0].rfind("[surf v32 ledge] cmds=10",0)==0);
        assert(s.cmds==0);
    }
    // ------------------------------------------------- per-attempt trace
    {
        diag::records.clear();
        d::ledge_target l{};l.normal={-1,0,0};l.face={100,0,23};l.top=24.f;l.valid=true;
        d::ledge_trace tr{};
        tr.begin(7,100,l,math::vector3{83.98f,0,30},math::vector3{0,200,-200},16,16);
        assert(tr.active && tr.current && std::fabs(tr.current->gap-.02f)<1.e-3f && std::fabs(tr.current->dz-6.f)<1.e-4f);
        tr.current->decision='P';
        tr.predict(d::ledge_tick{{83.99f,0,26.875f},{0,200,-212.5f},false},16,16);
        tr.begin(7,101,l,math::vector3{83.985f,0,26.9f},math::vector3{0,200,-212.f},16,16);
        tr.current->decision='S';
        // A command gap ends the attempt and starts a new one.
        tr.begin(7,105,l,math::vector3{83.98f,0,25},math::vector3{0,200,-6.2f},16,16);
        assert(tr.id==2 && tr.count==1);
        tr.end("landed");
        assert(!tr.active);
        // attempt 1: header + 2 rows, attempt 2: header + 1 row.
        assert(diag::records.size()==5);
        assert(diag::records[0].rfind("[pixel attempt 1] end=broken rows=2",0)==0);
        assert(diag::records[2].find(" S")!=std::string::npos && diag::records[2].find("err_prev=(gap=0.00500")!=std::string::npos);
        assert(diag::records[3].rfind("[pixel attempt 2] end=landed rows=1",0)==0);
        diag::records.clear();
    }
    // ------------------------------------------------- vertex (curve, 10-17)
    {
        // Polyline lip, top 24, the player on -x: face x = 100 for y <= 0, past
        // the vertex (100, 0) the face turns by `deg` - away from the hull
        // (convex, x = 100 + y tan a) or toward it (concave, x = 100 - y tan a).
        struct lip {
            float deg{}; bool convex{};
            float face_x(float y) const {
                const float t=std::tan(deg*std::numbers::pi_v<float>/180.f);
                return y<=0.f ? 100.f : convex ? 100.f+y*t : 100.f-y*t;
            }
            math::vector3 normal(float y) const {
                const float a=deg*std::numbers::pi_v<float>/180.f;
                return y<=0.f ? math::vector3{-1,0,0} : convex ? math::vector3{-std::cos(a),std::sin(a),0} : math::vector3{-std::cos(a),-std::sin(a),0};
            }
            d::ledge_hit operator()(math::vector3 a,math::vector3 b) const {
                constexpr float top=24.f;
                d::ledge_hit h{};
                if(a.z<0.f || (a.z<top && a.x>=face_x(a.y))) {h.solid=true;return h;}
                if(std::fabs(a.x-b.x)<1.e-6f && std::fabs(a.y-b.y)<1.e-6f) {
                    const float surface=a.x>=face_x(a.y) ? top : 0.f;
                    if(b.z>surface) return h;
                    h.hit=true;h.end={a.x,a.y,surface+d::ledge_trace_skin};h.normal={0,0,1};return h;
                }
                // Horizontal rays at constant y (find_vertex traces along -+x).
                if(a.z>=top || std::fabs(a.y-b.y)>1.e-4f) return h;
                const float fx=face_x(a.y);
                if(!(b.x>=fx)) return h;
                const auto n=normal(a.y);
                const float skin=d::ledge_thin*(std::fabs(n.x)+std::fabs(n.y))+d::ledge_trace_skin;
                h.hit=true;h.end={fx+n.x*skin,a.y+n.y*skin,a.z};h.normal=n;
                return h;
            }
        };
        d::ledge_target l{};l.normal={-1,0,0};l.face={100,0,23.75f};l.top=24.f;l.valid=true;
        const math::vector3 v{0.f,200.f,-6.2f};
        // Convex 5 deg, the hull 20 u short of the vertex.
        {
            const lip w{5.f,true};
            const math::vector3 o{100.f-16.f-.013f,-20.f,24.f+.0625f};
            int traces=0;
            const auto vx=d::find_vertex(w,l,o,v,16.f,16.f,.7f,&traces);
            assert(vx && vx->valid && vx->convex && traces>0 && traces<=12);
            assert(std::fabs(vx->angle-5.f)<.05f);
            assert(std::fabs(vx->point.x-100.f)<.02f && std::fabs(vx->point.y)<.05f);
            assert(std::fabs(vx->ahead-20.f)<.05f);
            assert(vx->turn.x>.99f && std::fabs(vx->tangent.y-1.f)<1.e-5f);
            assert(vx->next.normal.y>0.f && std::fabs(vx->next.top-24.f)<1.e-3f && d::ledge_same(vx->next,l));
            // Convex: the trailing corner (y = -36) is the contact one.
            assert(std::fabs(d::ledge_vertex_offset(l,*vx,o,16.f,16.f)+36.f)<.01f);
            assert(std::fabs(d::ledge_vertex_ticks(l,*vx,o,v,16.f,16.f)-36.f/(200.f/64.f))<.01f);
            assert(d::ledge_vertex_ticks(l,*vx,o,math::vector3{0,-200,-6.2f},16.f,16.f)<0.f);
            // Straddling it (the hull centre 13 u past, trailing corner 3 u short):
            // every sample is on the next segment, still found.
            const math::vector3 on{o.x,13.f,o.z};
            const auto under=d::find_vertex(w,l,on,v,16.f,16.f,.7f);
            assert(under && std::fabs(under->point.y)<.05f && std::fabs(d::ledge_vertex_offset(l,*under,on,16.f,16.f)+3.f)<.01f);
            // Moving the other way: the lip behind is straight - no vertex.
            assert(!d::find_vertex(w,l,math::vector3{o.x,-40.f,o.z},math::vector3{0,-200,-6.2f},16.f,16.f,.7f));
        }
        // Concave 5 deg: the leading corner (y = -4) meets the next face.
        {
            const lip w{5.f,false};
            const math::vector3 o{100.f-16.f-.013f,-20.f,24.f+.0625f};
            const auto vx=d::find_vertex(w,l,o,v,16.f,16.f,.7f);
            assert(vx && !vx->convex && std::fabs(vx->angle-5.f)<.05f && vx->turn.x<-.99f);
            assert(std::fabs(d::ledge_vertex_offset(l,*vx,o,16.f,16.f)+4.f)<.01f);
        }
        // Straight lip and a 0.1 deg kink: nothing; 40 deg: past the limit.
        assert(!d::find_vertex(lip{0.f,true},l,math::vector3{83.987f,-20.f,24.0625f},v,16.f,16.f,.7f));
        assert(!d::find_vertex(lip{.1f,true},l,math::vector3{83.987f,-20.f,24.0625f},v,16.f,16.f,.7f));
        assert(!d::find_vertex(lip{40.f,true},l,math::vector3{83.987f,-20.f,24.0625f},v,16.f,16.f,.7f));
        // Pulse wish: 90 + d from the velocity, toward the turn.
        {
            const auto w=d::ledge_vertex_wish(v,math::vector3{1,0,0},30.f);
            assert(w && std::fabs(w->x-.8660f)<1.e-3f && std::fabs(w->y+.5f)<1.e-3f);
            const float c=(w->x*v.x+w->y*v.y)/200.f;
            assert(std::fabs(std::acos(c)*180.f/std::numbers::pi_v<float>-120.f)<.01f);
            assert(!d::ledge_vertex_wish(math::vector3{0,0,-6.f},math::vector3{1,0,0},0.f));
        }
        // Pulse pairs per band (sim winners first) + the scaled one.
        {
            std::array<d::ledge_vertex_pair,8> p{};
            const float g=46.875f/64.f;
            assert(d::ledge_vertex_pairs(2.f,250.f,g,p)>=5 && p[0].k1==8 && p[0].k2==4);
            const int n5=d::ledge_vertex_pairs(5.f,150.f,g,p);
            assert(n5>=5 && p[0].k1==12 && p[0].d1==30.f && p[0].k2==8);
            // 2 V sin(a/2) = 13.1 u/s at 5 deg / 150 -> ~21 slices, split 3:1.
            assert(p[n5-1].k1+p[n5-1].k2>=18 && p[n5-1].k1+p[n5-1].k2<=23 && p[n5-1].k1>p[n5-1].k2);
            assert(d::ledge_vertex_pairs(10.f,150.f,g,p)>=3 && p[0].k1==32);
            assert(d::ledge_vertex_pairs(22.5f,150.f,g,p)>=2 && p[0].k1==64);
            assert(d::ledge_vertex_pairs(40.f,150.f,g,p)==0 && d::ledge_vertex_pairs(.1f,150.f,g,p)==0);
        }
        // Phase: a brake at the end of tick 0 delays the arrival.
        {
            const float g=46.875f/64.f;
            assert(std::fabs(d::ledge_vertex_phase(4.4f,200.f,4,0,g)-.4f)<1.e-5f);
            float prev=d::ledge_vertex_phase(4.4f,200.f,4,1,g);
            assert(prev>.4f);
            for(int k=2;k<=63;++k) {const float ph=d::ledge_vertex_phase(4.4f,200.f,4,k,g);assert(ph>prev);prev=ph;}
        }
        // Plans: k1 now / the lead in the window / brake into it / too far.
        {
            d::ledge_vertex vx{};vx.valid=true;vx.angle=5.f;vx.convex=true;vx.tangent={0,1,0};vx.turn={1,0,0};
            const float g=46.875f/64.f;
            std::array<d::ledge_vertex_plan,d::ledge_vertex_max_plans> p{};
            int n=d::ledge_vertex_plans(vx,.85f,200.f,g,200.f,p);
            assert(n>=5);
            for(int i=0;i<n;++i) assert(p[i].lead==0 && p[i].brake==0 && p[i].stage==0);
            // Just past the window: k1 now, then braked one tick later (slow:
            // at 200 u/s a full brake cannot move one tick by 0.3).
            n=d::ledge_vertex_plans(vx,1.3f,60.f,g,60.f,p);
            assert(n>=6 && p[0].lead==0 && p[n-1].lead==1 && p[n-1].brake>0
                && p[n-1].phase>=d::ledge_vertex_window_low && p[n-1].phase<=d::ledge_vertex_window_high);
            // 3.85 ticks: the 3rd tick lands on 0.85, no brake.
            n=d::ledge_vertex_plans(vx,3.85f,200.f,g,200.f,p);
            assert(n==2 && p[0].lead==3 && p[0].brake==0 && std::fabs(p[0].phase-.85f)<1.e-4f);
            // 4.4: lead 3 is at 1.4 (past) -> lead 4 at 0.4, braked to ~0.85.
            n=d::ledge_vertex_plans(vx,4.4f,200.f,g,200.f,p);
            assert(n==3 && p[0].lead==4 && p[0].brake>0 && std::fabs(p[0].phase-.85f)<.05f && p[2].lead==3 && p[2].brake==0);
            assert(d::ledge_vertex_plans(vx,20.f,200.f,g,200.f,p)==0);
            assert(d::ledge_vertex_plans(vx,.1f,200.f,g,200.f,p)==0);
        }
        // Tracker: the hang moves to the next segment mid-run.
        {
            d::ledge_target nxt=l;nxt.normal={-.9962f,.0872f,0};
            d::ledge_tracker t{l,16.f,16.f,4,8,d::ledge_tick{{83.987f,0,24.0625f},v,false},true};
            assert(t.feed(0,d::ledge_tick{{83.987f,3,24.0625f},{0,200,-6.25f},false}) && t.streak==1);
            t.retarget(nxt);
            assert(t.target.normal.y>0.f && t.feed(1,d::ledge_tick{{83.987f,6,24.0625f},{0,200,-6.25f},false}) && t.streak==2);
            t.retarget(d::ledge_target{});
            assert(t.target.normal.y>0.f);
        }
        // Telemetry: [surf v32 ledge] vertex=(...) and the attempt summary.
        {
            diag::records.clear();
            d::ledge_stats s{};
            s.cmds=3;s.vertex_seen=2;s.vertex_crossed=1;s.vertex_lost=1;s.vertex_angle_sum=10.f;s.vertex_k1=1;s.vertex_k2=1;
            d::flush_ledge_stats(s);
            assert(diag::records.size()==1 && diag::records[0].find(" vertex=(seen=2,crossed=1,lost=1,angle_avg=5.00,")!=std::string::npos);
            assert(diag::records[0].find("k1=1,k2=1)")!=std::string::npos);
            diag::records.clear();
            d::ledge_trace tr{};
            tr.begin(7,200,l,math::vector3{83.987f,-20,24.0625f},v,16,16);
            tr.current->decision='Y';tr.current->vertex_angle=5.f;tr.current->vertex_convex=true;tr.current->vertex_ticks=.85f;
            tr.current->vertex_lead=0;tr.current->vertex_k1=12;tr.current->vertex_k2=8;tr.current->vertex_step='1';
            tr.vertex_seen_event(5.f);
            d::ledge_target nxt=l;nxt.normal={-.9962f,.0872f,0};
            tr.begin(7,201,l,math::vector3{83.987f,-17,24.0625f},v,16,16);
            tr.current->decision='Z';
            tr.relock(nxt);
            assert(tr.ledge.normal.y>0.f);
            tr.vertex_outcome(true);
            tr.end("landed");
            assert(diag::records.size()==3);
            assert(diag::records[0].find("catch_cmds=2")!=std::string::npos);
            assert(diag::records[0].find("vertex=(seen=1,crossed=1,lost=0,angle_avg=5.00)")!=std::string::npos);
            assert(diag::records[1].find(" vertex=(a=5.00 cvx tau=0.85 plans=0 lead=0 brake=0 k=12/8 step=1)")!=std::string::npos);
            assert(diag::records[2].find(" Z")!=std::string::npos && diag::records[2].find("vertex=(a=")==std::string::npos);
            diag::records.clear();
        }
    }
    {
        // 2026-11-15 approach grid: law slots by in-game wins (slow -0.15 first,
        // then fast -0.15), every bias of both laws once.
        static_assert(!d::ledge_approach_law_order[0].fast && d::ledge_approach_law_order[0].bias==-.15f);
        static_assert(d::ledge_approach_law_order[1].fast && d::ledge_approach_law_order[1].bias==-.15f);
        for(const bool fast:{false,true}) for(const float bias:d::ledge_policy_biases) {
            int n=0;
            for(const auto& s:d::ledge_approach_law_order) n+=s.fast==fast && s.bias==bias;
            assert(n==1);
        }
        // Slot order: no resume = identity; a resume keeps the head (6) first
        // and rotates only the tail; every slot exactly once.
        constexpr int total=36,head=6;
        for(int g=0;g<total;++g) assert(d::ledge_grid_slot(g,head,0,total)==g);
        for(const int start:{7,20,35}) {
            std::vector<int> seen(total,0);
            for(int g=0;g<total;++g) {
                const int s=d::ledge_grid_slot(g,head,start,total);
                assert(s>=0 && s<total);
                ++seen[s];
                if(g<head) assert(s==g);
                if(g==head) assert(s==start);
            }
            for(const int c:seen) assert(c==1);
        }
        // Hanging: no head, plain rotation.
        assert(d::ledge_grid_slot(0,0,5,36)==5 && d::ledge_grid_slot(31,0,5,36)==0);
    }
    std::cout<<"PASS: v32 ledge solver (search from the top, push cone, catch classifier, planner warm/sweep/bracket/interval, v32b speed-gain push, v32c air stuck helpers, vertex curve plans, per-attempt trace, telemetry, approach grid order)\n";
}
