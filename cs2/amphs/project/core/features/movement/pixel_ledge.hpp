#pragma once
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <limits>
#include <optional>
#include "pixel_surf_prediction.hpp"

// Pixel Surf v32 - ledge solver (port of the Solace.dll pixel surf, RE
// 2026-10-14: features::movement::pixelsurf::on_create_move 0x1801ede70).
//
// Physics (RE 2026-10-08, Mirage mureta): the pixel is the hull hanging
// OUTSIDE a convex ledge whose top is walkable, 0 < gap < 0.0273 from the
// ledge's side face, while the feet come down to the top's height. The
// engine clips the fall there (vz closes at -6.2031) and the hover lasts
// while the gap stays inside the skin.
//
// So instead of a fixed magic yaw the solver:
//   1. finds the ledge from its TOP (thin vertical traces past the hull,
//      bisection of the lip, side trace for the face and the gap);
//   2. searches one continuous push p in [-1,1] (sign: into / out of the
//      face, magnitude: the air-accel cone between "no accel" and "full
//      accel"), constant over the horizon, with the game's own movement;
//   3. classifies each run by the top height (catch / off / over), brackets
//      the off<->over boundary by bisection (the catch lives exactly there)
//      and commits the centre of the catching interval;
//   4. without a predicted catch, steers the gap to 0.013 (P control on the
//      normal velocity, solved with one-tick predictions).
namespace features::movement::detail {
    // RE 2026-10-14 (vphys_re/REPORT.md): the lateral catch window is
    // 0 < g+dn < 0.875/32 = 0.02734; 1/32 sits ON the rejection boundary
    // (v32 never caught). Aim the hull at ~0.013 (window centre), and keep the
    // inward speed tiny (0.05-0.8 u/s) - the engine search verifies it.
    inline constexpr float ledge_gap_target=.013f;
    inline constexpr float ledge_gap_window=.875f/32.f;
    inline constexpr float ledge_thin=.125f;            // thin trace box half size
    // Engine traces stop 1/32 short of the surface (the SAT skin, vphysics2
    // 0x244380): a raw end point puts the face 1/32 toward the player and the
    // top 1/32 high. In game (2026-10-15 21:17) the "gap 0.013" controllers
    // crossed the top band at a real gap of ~0.044 - outside the 0.0273 window.
    inline constexpr float ledge_trace_skin=1.f/32.f;
    inline constexpr float ledge_inner_back=4.f;        // inner sample: hull face - 4
    // Top samples past the hull face, nearest first: the first top the
    // outward walk meets is the lip next to the player. 12 alone (until
    // 2026-10-16) stepped over thin walls/rails (it landed on the floor behind
    // them) and 1-2 u lips. The far pass runs only when nothing is near, so
    // the solver can steer onto a ledge from ~26 u out.
    inline constexpr std::array<float,4> ledge_outer_near{.5f,2.f,5.f,12.f};
    inline constexpr std::array<float,2> ledge_outer_far{20.f,28.f};
    inline constexpr float ledge_trace_up=12.f;         // vertical samples: origin+12 ..
    inline constexpr float ledge_trace_down=128.f;      // .. origin-128
    inline constexpr float ledge_step=3.f;              // top above the inner floor by more than this
    inline constexpr float ledge_min_height=-8.f;       // feet - top
    inline constexpr float ledge_max_height=128.f;
    inline constexpr float ledge_max_gap=26.f;
    inline constexpr float ledge_brake_safety=.7f;          // braking curve margin (fast law, corner wish)
    inline constexpr int ledge_bisections=7;
    inline constexpr float ledge_top_tolerance=2.f;
    // Side face just under the top, shallow first: a trim thinner than 1 u
    // (the "tiny pixel" lips) put the 1 u sample on the wall behind it and
    // the gap off by the trim depth. A bevel fails the flat test and falls
    // through to the deeper samples.
    // 2 and 4 (2026-10-17): top found but no face within 1 u under it in
    // 130-214 directions per window (beveled/overhung lips, rail bars).
    inline constexpr std::array<float,5> ledge_side_depths{.25f,.5f,1.f,2.f,4.f};
    inline constexpr float ledge_face_flat=.2f;         // |n.z| below this is a side face
    inline constexpr float ledge_face_facing=.75f;      // -dot(dir, n)
    inline constexpr int ledge_directions=16;
    // Catch window (Solace classifier 0x1801F83F0).
    inline constexpr float ledge_catch_dz_low=-8.f, ledge_catch_dz_high=2.f;
    inline constexpr float ledge_catch_gap=2.f;
    inline constexpr float ledge_catch_vz_low=-8.f, ledge_catch_vz_high=.5f;
    inline constexpr float ledge_fall_vz=-15.f;         // the tick before the clip
    inline constexpr float ledge_hang_step=1.f;         // |dz| per tick while hanging
    inline constexpr int ledge_required=4, ledge_required_hanging=12;
    inline constexpr int ledge_min_horizon=6, ledge_horizon_tail=6, ledge_max_horizon=32;
    inline constexpr float ledge_early_height=26.f;     // top still this far below in 0.5 s = too early
    // Budget per command (Solace: 320 simulated ticks / 3 ms).
    inline constexpr int ledge_tick_budget=320;
    inline constexpr float ledge_time_budget_us=3000.f;
    inline constexpr int ledge_max_samples=40;
    inline constexpr int ledge_expand_steps=6, ledge_bracket_steps=12;
    // P control of the gap without a catch: target vn = k (gap_target - gap).
    inline constexpr float ledge_p_gain=16.f, ledge_p_limit=16.f;
    inline constexpr int ledge_p_steps=9;
    // Commands after the solver last drove during which it keeps the command
    // (the v24 hold does not take over on a single miss).
    inline constexpr int ledge_keep_commands=8;
    // Ticks before the crossing where only the off/over bisection runs.
    inline constexpr int ledge_final_ticks=3;
    // Degrees past the zero-accel angle at |p| = 0. Solace used 0.25, but that
    // makes the smallest push change vn by ~0.87 u/s per tick - the catch needs
    // 0.05-0.8 (RE 10-14), so the map must pass continuously through zero.
    inline constexpr float ledge_cone_margin=0.f;

    [[nodiscard]] inline bool ledge_finite(const math::vector3& v) {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    }

    struct ledge_target {
        math::vector3 normal{};     // horizontal unit, out of the face (toward the player)
        math::vector3 face{};       // point on the side face plane
        float top{};                // walkable top z
        float gap{};                // hull side to face (0..0.0273 = pixel)
        float height{};             // feet - top
        float edge{};               // distance along the search direction to the lip
        float score{};
        bool valid{};
    };

    // Hull extent along a horizontal normal (axis-aligned box).
    [[nodiscard]] inline float ledge_extent(math::vector3 n,float ext_x,float ext_y) {
        return std::fabs(n.x)*ext_x+std::fabs(n.y)*ext_y;
    }
    [[nodiscard]] inline float ledge_gap_at(const ledge_target& l,const math::vector3& origin,float ext_x,float ext_y) {
        return (origin.x-l.face.x)*l.normal.x+(origin.y-l.face.y)*l.normal.y-ledge_extent(l.normal,ext_x,ext_y);
    }
    [[nodiscard]] inline bool ledge_same(const ledge_target& a,const ledge_target& b) {
        return a.valid && b.valid && a.normal.x*b.normal.x+a.normal.y*b.normal.y>.96f
            && std::fabs(a.top-b.top)<=ledge_top_tolerance;
    }

    // Thin trace answer (only what the search reads).
    struct ledge_hit { bool hit{}, solid{}; math::vector3 end{}, normal{}; };

    struct ledge_search_stats {
        int traces{}, candidates{}, far_hits{};  // not "far": Windows macro
        // Per direction, why it gave no candidate (search telemetry).
        int no_top{}, top_rejected{}, top_height{}, no_face{}, face_rejected{}, gap_far{};
    };

    // thin(start, end) -> ledge_hit with a box of +-ledge_thin. 16 directions;
    // top samples nearest first (ledge_outer_near, then ledge_outer_far only
    // when nothing is near) plus one inner floor sample; the lip/face work only
    // runs for directions that see a top. lock (optional) is preferred while it holds.
    template<class Thin>
    // alt (optional): the best candidate on another face (normals > 60 deg
    // apart) - the next lip around a corner (ledge_corner_*).
    [[nodiscard]] std::optional<ledge_target> find_ledge(const Thin& thin,math::vector3 origin,float ext_x,float ext_y,
        float standable,const ledge_target* lock=nullptr,ledge_search_stats* stats=nullptr,ledge_target* alt=nullptr)
    {
        if(alt) *alt={};
        if(!ledge_finite(origin) || !(ext_x>0.f) || !(ext_y>0.f) || !std::isfinite(standable)) return std::nullopt;
        ledge_search_stats local{};
        auto& s=stats ? *stats : local;
        s={};
        const auto floor_at=[&](float x,float y,float from,float to,float& z) {
            ++s.traces;
            const auto h=thin(math::vector3{x,y,from},math::vector3{x,y,to});
            if(h.solid || !h.hit || !ledge_finite(h.end) || !ledge_finite(h.normal) || h.normal.z<standable) return false;
            z=h.end.z-ledge_trace_skin;
            return true;
        };
        std::optional<ledge_target> best{};
        std::array<ledge_target,ledge_directions> cands{};
        int cand_count=0;
        // Inner floor per direction (traced once, lazily, shared by both passes).
        std::array<signed char,ledge_directions> inner_state{};
        std::array<float,ledge_directions> inner_z{};
        for(int pass=0;pass<2 && !best;++pass)
        for(int k=0;k<ledge_directions;++k) {
            const float a=static_cast<float>(k)*(2.f*std::numbers::pi_v<float>/ledge_directions);
            const math::vector3 d{std::cos(a),std::sin(a),0.f};
            const float e=ledge_extent(d,ext_x,ext_y);
            float inner=e-ledge_inner_back,outer{},top{};
            bool found_top=false,saw_floor=false,saw_height=false;
            const auto try_reach=[&](float reach) {
                float z_out{};
                if(!floor_at(origin.x+d.x*(e+reach),origin.y+d.y*(e+reach),origin.z+ledge_trace_up,origin.z-ledge_trace_down,z_out)) return false;
                saw_floor=true;
                if(!inner_state[k]) {
                    float z{};
                    inner_state[k]=floor_at(origin.x+d.x*inner,origin.y+d.y*inner,origin.z+ledge_trace_up,origin.z-ledge_trace_down,z) ? 1 : -1;
                    inner_z[k]=z;
                }
                if(inner_state[k]>0 && !(z_out>inner_z[k]+ledge_step)) return false;
                const float h=origin.z-z_out;
                if(h<ledge_min_height || h>ledge_max_height) {saw_height=true;return false;}
                outer=e+reach;top=z_out;
                return true;
            };
            if(pass==0) {for(const float r:ledge_outer_near) if(try_reach(r)) {found_top=true;break;}}
            else for(const float r:ledge_outer_far) if(try_reach(r)) {found_top=true;break;}
            if(!found_top) {++(saw_height ? s.top_height : saw_floor ? s.top_rejected : s.no_top);continue;}
            const float height=origin.z-top;
            // Lip: last point along d without the top -> first with it.
            for(int i=0;i<ledge_bisections;++i) {
                const float mid=(inner+outer)*.5f;
                float z{};
                const bool on=floor_at(origin.x+d.x*mid,origin.y+d.y*mid,top+4.f,top-4.f,z) && std::fabs(z-top)<=ledge_top_tolerance;
                (on ? outer : inner)=mid;
            }
            // Side face just under the top, from the hull centre toward the lip.
            bool face_hit=false,face_ok=false;
            for(const float depth:ledge_side_depths) {
                const float z=top-depth;
                ++s.traces;
                const auto h=thin(math::vector3{origin.x,origin.y,z},math::vector3{origin.x+d.x*(outer+2.f),origin.y+d.y*(outer+2.f),z});
                if(h.solid || !h.hit || !ledge_finite(h.end) || !ledge_finite(h.normal)) continue;
                face_hit=true;
                if(std::fabs(h.normal.z)>=ledge_face_flat) continue;
                const float flat=std::hypot(h.normal.x,h.normal.y);
                if(!(flat>.5f)) continue;
                math::vector3 n{h.normal.x/flat,h.normal.y/flat,0.f};
                if(std::fabs(n.x)<1.e-4f) n={0.f,n.y>=0.f ? 1.f : -1.f,0.f};
                else if(std::fabs(n.y)<1.e-4f) n={n.x>=0.f ? 1.f : -1.f,0.f,0.f};
                if(-(d.x*n.x+d.y*n.y)<ledge_face_facing) continue;
                const float skin=ledge_thin*(std::fabs(n.x)+std::fabs(n.y))+ledge_trace_skin;
                ledge_target l{};
                l.normal=n;
                l.face={h.end.x-n.x*skin,h.end.y-n.y*skin,z};
                l.top=top;l.height=height;l.edge=outer;l.valid=true;
                l.gap=ledge_gap_at(l,origin,ext_x,ext_y);
                if(!std::isfinite(l.gap) || std::fabs(l.gap)>ledge_max_gap) {++s.gap_far;face_ok=true;break;}
                face_ok=true;
                l.score=std::fabs(l.gap-ledge_gap_target)+.005f*std::max(height,0.f);
                if(lock && ledge_same(l,*lock)) l.score-=1.f;
                ++s.candidates;s.far_hits+=pass;
                if(cand_count<ledge_directions) cands[cand_count++]=l;
                if(!best || l.score<best->score) best=l;
                break;
            }
            if(!face_ok) ++(face_hit ? s.face_rejected : s.no_face);
        }
        if(alt && best) for(int i=0;i<cand_count;++i) {
            const auto& c=cands[i];
            if(c.normal.x*best->normal.x+c.normal.y*best->normal.y>.5f) continue;
            if(!alt->valid || c.score<alt->score) *alt=c;
        }
        return best;
    }

    // ---------------------------------------------------------------- corner
    // 2026-10-16 "fazer curva": hanging on a lip and moving toward the face
    // of another lip (a corner), the engine is asked whether braking along
    // the current lip onto the other one's catch window holds there. Fast law
    // on the other lip (deadbeat on its gap, braking curve), gap targets x
    // biases below. Only taken when the engine predicts the catch.
    inline constexpr std::array<float,3> ledge_corner_gaps{.013f,.009f,.018f};
    inline constexpr std::array<float,2> ledge_corner_biases{-.15f,-.6f};
    inline constexpr float ledge_corner_min_approach=4.f;   // u/s toward the other face
    // Is alt a corner transfer target from this state? Its top in the hang
    // band, the hull in reach and moving toward its face.
    [[nodiscard]] inline bool ledge_corner_target(const ledge_target& alt,math::vector3 origin,math::vector3 velocity,
        float ext_x,float ext_y)
    {
        if(!alt.valid) return false;
        const float dz=origin.z-alt.top;
        if(dz<-8.f || dz>2.f) return false;
        const float gap=ledge_gap_at(alt,origin,ext_x,ext_y);
        if(!std::isfinite(gap) || gap<-1.f || gap>ledge_max_gap) return false;
        const float vn=velocity.x*alt.normal.x+velocity.y*alt.normal.y;
        return vn<-ledge_corner_min_approach;
    }

    // Convex corner ahead (a box corner): hanging on l and moving along it, the
    // next lip is on the face that turns away from the hull - the regular
    // search never sees it (the hull is on the wrong side of the block). Walk
    // the top of l ahead of the hull to its end, then trace back at the
    // corner, just under the top, from inside l's face plane: that hits the
    // turned face. Its normal points along the motion.
    inline constexpr float ledge_corner_look=40.f;          // lip ahead to search
    template<class Thin>
    [[nodiscard]] std::optional<ledge_target> find_corner(const Thin& thin,const ledge_target& l,math::vector3 origin,
        math::vector3 velocity,float ext_x,float ext_y,float standable,int* traces=nullptr)
    {
        if(!l.valid || !ledge_finite(origin) || !ledge_finite(velocity)) return std::nullopt;
        const float vn=velocity.x*l.normal.x+velocity.y*l.normal.y;
        math::vector3 t{velocity.x-l.normal.x*vn,velocity.y-l.normal.y*vn,0.f};
        const float along=std::hypot(t.x,t.y);
        if(!(along>5.f)) return std::nullopt;
        t={t.x/along,t.y/along,0.f};
        int local=0;
        int& count=traces ? *traces : local;
        const float en=ledge_extent(l.normal,ext_x,ext_y),et=ledge_extent(t,ext_x,ext_y);
        const float gap=ledge_gap_at(l,origin,ext_x,ext_y);
        if(!std::isfinite(gap)) return std::nullopt;
        // On l's top, 0.5 inside the lip, abreast of the hull centre.
        const float in=en+gap+.5f;
        const math::vector3 q{origin.x-l.normal.x*in,origin.y-l.normal.y*in,0.f};
        const auto on_top=[&](float s) {
            ++count;
            const math::vector3 p{q.x+t.x*s,q.y+t.y*s,0.f};
            const auto h=thin(math::vector3{p.x,p.y,l.top+4.f},math::vector3{p.x,p.y,l.top-4.f});
            if(h.solid || !h.hit || !ledge_finite(h.end) || h.normal.z<standable) return false;
            return std::fabs(h.end.z-ledge_trace_skin-l.top)<=ledge_top_tolerance;
        };
        float on=0.f,off=-1.f;
        for(float s=et;s<=et+ledge_corner_look;s+=2.f) {if(!on_top(s)) {off=s;break;} on=s;}
        if(off<0.f) return std::nullopt;
        for(int i=0;i<5;++i) {const float m=(on+off)*.5f;(on_top(m) ? on : off)=m;}
        // Back toward the corner from beyond it, inside l's face plane.
        const float z=l.top-.25f;
        const math::vector3 start{q.x+t.x*(off+2.f),q.y+t.y*(off+2.f),z};
        const math::vector3 end{start.x-t.x*4.f,start.y-t.y*4.f,z};
        ++count;
        const auto h=thin(start,end);
        if(h.solid || !h.hit || !ledge_finite(h.end) || !ledge_finite(h.normal) || std::fabs(h.normal.z)>=ledge_face_flat) return std::nullopt;
        const float flat=std::hypot(h.normal.x,h.normal.y);
        if(!(flat>.5f)) return std::nullopt;
        math::vector3 n{h.normal.x/flat,h.normal.y/flat,0.f};
        if(std::fabs(n.x)<1.e-4f) n={0.f,n.y>=0.f ? 1.f : -1.f,0.f};
        else if(std::fabs(n.y)<1.e-4f) n={n.x>=0.f ? 1.f : -1.f,0.f,0.f};
        if(n.x*t.x+n.y*t.y<.75f) return std::nullopt;
        const float skin=ledge_thin*(std::fabs(n.x)+std::fabs(n.y))+ledge_trace_skin;
        ledge_target b{};
        b.normal=n;
        b.face={h.end.x-n.x*skin,h.end.y-n.y*skin,z};
        // Its top, 0.5 inside the turned lip.
        ++count;
        const math::vector3 tp{b.face.x-n.x*.5f,b.face.y-n.y*.5f,0.f};
        const auto th=thin(math::vector3{tp.x,tp.y,l.top+4.f},math::vector3{tp.x,tp.y,l.top-4.f});
        if(th.solid || !th.hit || !ledge_finite(th.end) || th.normal.z<standable) return std::nullopt;
        b.top=th.end.z-ledge_trace_skin;
        b.height=origin.z-b.top;b.edge=off;b.valid=true;
        b.gap=ledge_gap_at(b,origin,ext_x,ext_y);
        b.score=std::fabs(b.gap-ledge_gap_target);
        return b;
    }

    // Convex corner wish (ledge_policy::hold == 4, gap_target = b's window
    // target, gain = how far to slide into a's face plane once past the
    // corner). Two axes at once: b's gap (trapezoid deadbeat, braking cap)
    // and a's gap (keep holding a until the hull clears the corner, then cross
    // its plane by `gain` so the hull overlaps b's lip). The wish angle whose
    // air accel lands closest to that velocity change.
    [[nodiscard]] inline std::optional<float> ledge_corner_wish(const ledge_target& a,const ledge_target& b,float gap_target,
        float overlap,math::vector3 origin,math::vector3 velocity,float ext_x,float ext_y,float air_wish,float accel)
    {
        if(!a.valid || !b.valid || !ledge_finite(origin) || !ledge_finite(velocity) || !(accel>0.f)) return std::nullopt;
        const auto law=[&](float error,float v) {
            float out=2.f*error*64.f-v;
            const float braking=ledge_brake_safety*std::sqrt(2.f*accel*64.f*std::fabs(error));
            if(out*error>0.f && std::fabs(out)>braking) out=error>=0.f ? braking : -braking;
            return out;
        };
        const float gb=ledge_gap_at(b,origin,ext_x,ext_y),ga=ledge_gap_at(a,origin,ext_x,ext_y);
        const float vb=velocity.x*b.normal.x+velocity.y*b.normal.y,va=velocity.x*a.normal.x+velocity.y*a.normal.y;
        const float tb=law(gap_target-gb,vb);
        const float ta=law((gb<0.f ? ledge_gap_target : -overlap)-ga,va);
        const float dx=(tb-vb)*b.normal.x+(ta-va)*a.normal.x,dy=(tb-vb)*b.normal.y+(ta-va)*a.normal.y;
        float best=-1.f,best_err=std::numeric_limits<float>::infinity();
        constexpr int steps=128;
        for(int i=0;i<steps;++i) {
            const float th=static_cast<float>(i)*(2.f*std::numbers::pi_v<float>/steps);
            const float wx=std::cos(th),wy=std::sin(th);
            const float add=std::clamp(air_wish-(velocity.x*wx+velocity.y*wy),0.f,accel);
            const float ex=add*wx-dx,ey=add*wy-dy;
            const float err=ex*ex+ey*ey;
            if(err<best_err) {best_err=err;best=th;}
        }
        if(best<0.f) return std::nullopt;
        return best*(180.f/std::numbers::pi_v<float>);
    }
    inline constexpr std::array<float,2> ledge_corner_overlaps{.25f,1.f};

    // ---------------------------------------------------------------- vertex
    // 2026-10-17 "pixel surf fazendo curva" (simulator, D:\ida_work\
    // cs2_20261017\sim\REPORT.md par. 1, exp1_vertex.py / exp1c_turn.py): hanging on
    // a lip whose edge is a polyline, the hang survives a vertex of angle a only
    // when, on the tick the hull changes segment, g2 = g1 cos a +- s sin a is in
    // (0, 0.0273) (+ convex, - concave; s = the contact corner of the hull past
    // the vertex) AND the velocity is already within 0.4 deg of the new segment.
    // Window at the vertex = 0.0273 / sin a (0.31 u at 5 deg, 0.16 at 10). The
    // bisector / mean normal never holds (0/336). With real input the velocity
    // turns between the end of tick N and the start of N+1: a k1/64 key pulse at
    // the END of N (wish at 90+d deg from the velocity toward the turn) and k2/64
    // at the START of N+1; the contact corner at the start of N is 0.6-1.1 ticks
    // short of the vertex. OK up to 5 deg, 10 marginal, 45 never.
    // find_vertex detects the next segment ahead, ledge_vertex_plans lays out the
    // pulse pair and the phase (brake along the lip so a tick lands in the
    // window); the engine verifies each plan and the lock moves to the new
    // segment on the tick of the start pulse.
    inline constexpr float ledge_vertex_min_deg=.3f;       // below: straight (the holds cope)
    inline constexpr float ledge_vertex_max_deg=25.f;      // 22.5 marginal at 150 u/s, 45 never
    inline constexpr std::array<float,8> ledge_vertex_look{1.f,3.f,6.f,10.f,15.f,22.f,30.f,40.f};  // past the hull's leading side
    inline constexpr float ledge_vertex_depth=.25f;        // side samples just under the top
    // Ticks from the contact corner to the vertex at the START of the k1 tick.
    inline constexpr float ledge_vertex_window_low=.55f, ledge_vertex_window_high=1.15f, ledge_vertex_phase_target=.85f;
    inline constexpr int ledge_vertex_max_lead=8;          // ticks ahead the phase is planned
    inline constexpr int ledge_vertex_hold=10;             // hang ticks on the new segment to accept a plan
    inline constexpr int ledge_vertex_max_plans=12;

    struct ledge_vertex {
        ledge_target next{};        // the segment past the vertex
        math::vector3 point{};      // vertex (xy) on the face lines
        math::vector3 tangent{};    // motion along the current lip
        math::vector3 turn{};       // unit, perpendicular to tangent, toward the new segment's direction
        float angle{};              // degrees between the segments
        float ahead{};              // vertex along tangent from the hull centre
        bool convex{};              // the lip turns away from the hull
        bool valid{};
    };

    // Next segment of the lip ahead of the hull, moving along l: side traces just
    // under the top, from outside toward the face, abreast of points ahead along
    // the motion; the first one whose face normal turned by > ledge_vertex_min_deg
    // is the new segment, the vertex the crossing of both face lines.
    template<class Thin>
    [[nodiscard]] std::optional<ledge_vertex> find_vertex(const Thin& thin,const ledge_target& l,math::vector3 origin,
        math::vector3 velocity,float ext_x,float ext_y,float standable,int* traces=nullptr)
    {
        if(!l.valid || !ledge_finite(origin) || !ledge_finite(velocity) || !ledge_finite(l.face)) return std::nullopt;
        const float vn=velocity.x*l.normal.x+velocity.y*l.normal.y;
        math::vector3 t{velocity.x-l.normal.x*vn,velocity.y-l.normal.y*vn,0.f};
        const float along=std::hypot(t.x,t.y);
        if(!(along>5.f)) return std::nullopt;
        t={t.x/along,t.y/along,0.f};
        int local=0;
        int& count=traces ? *traces : local;
        const float en=ledge_extent(l.normal,ext_x,ext_y),et=ledge_extent(t,ext_x,ext_y);
        const float gap=ledge_gap_at(l,origin,ext_x,ext_y);
        if(!std::isfinite(gap)) return std::nullopt;
        constexpr float degrees=180.f/std::numbers::pi_v<float>;
        const float min_cos=std::cos(ledge_vertex_min_deg/degrees),max_cos=std::cos(ledge_vertex_max_deg/degrees);
        // On l's face plane, abreast of the hull centre.
        const math::vector3 q{origin.x-l.normal.x*(en+gap),origin.y-l.normal.y*(en+gap),0.f};
        const float z=l.top-ledge_vertex_depth;
        const float reach_slope=std::tan(ledge_vertex_max_deg/degrees);
        // The vertex may already be under the hull (convex: the trailing corner
        // still on l): not behind the hull's trailing side.
        float last_same=-et;
        for(const float look:ledge_vertex_look) {
            const float s=et+look;
            const math::vector3 p{q.x+t.x*s,q.y+t.y*s,z};
            const float reach=2.f+s*reach_slope;
            ++count;
            const auto h=thin(math::vector3{p.x+l.normal.x*reach,p.y+l.normal.y*reach,z},math::vector3{p.x-l.normal.x*reach,p.y-l.normal.y*reach,z});
            // Nothing within reach (end of the lip / a gap): no next segment.
            if(h.solid || !h.hit || !ledge_finite(h.end) || !ledge_finite(h.normal)) return std::nullopt;
            if(std::fabs(h.normal.z)>=ledge_face_flat) return std::nullopt;
            const float flat=std::hypot(h.normal.x,h.normal.y);
            if(!(flat>.5f)) return std::nullopt;
            const math::vector3 n{h.normal.x/flat,h.normal.y/flat,0.f};
            const float c=n.x*l.normal.x+n.y*l.normal.y;
            if(c>=min_cos) {last_same=s;continue;}
            if(c<max_cos) return std::nullopt;
            const float skin=ledge_thin*(std::fabs(n.x)+std::fabs(n.y))+ledge_trace_skin;
            const math::vector3 f{h.end.x-n.x*skin,h.end.y-n.y*skin,z};
            // Same walkable top behind the new face (not another object).
            ++count;
            const math::vector3 tp{f.x-n.x*.5f,f.y-n.y*.5f,0.f};
            const auto th=thin(math::vector3{tp.x,tp.y,l.top+4.f},math::vector3{tp.x,tp.y,l.top-4.f});
            if(th.solid || !th.hit || !ledge_finite(th.end) || th.normal.z<standable) return std::nullopt;
            const float top=th.end.z-ledge_trace_skin;
            if(std::fabs(top-l.top)>ledge_top_tolerance) return std::nullopt;
            // Vertex: (X - l.face).n1 = 0 and (X - f).n2 = 0.
            const float det=l.normal.x*n.y-l.normal.y*n.x;
            if(std::fabs(det)<1.e-6f) return std::nullopt;
            const float c1=l.face.x*l.normal.x+l.face.y*l.normal.y,c2=f.x*n.x+f.y*n.y;
            const math::vector3 v{(c1*n.y-l.normal.y*c2)/det,(l.normal.x*c2-c1*n.x)/det,l.top};
            const float ahead=(v.x-origin.x)*t.x+(v.y-origin.y)*t.y;
            // Between the last sample on l and this one (2 u slack: rounded joints).
            if(!std::isfinite(ahead) || ahead<last_same-2.f || ahead>s+2.f) return std::nullopt;
            ledge_vertex out{};
            out.next.normal=n;out.next.face=f;out.next.top=top;out.next.height=origin.z-top;out.next.edge=s;out.next.valid=true;
            out.next.gap=ledge_gap_at(out.next,origin,ext_x,ext_y);
            out.next.score=std::fabs(out.next.gap-ledge_gap_target);
            out.point=v;out.tangent=t;out.ahead=ahead;
            out.angle=std::acos(std::clamp(c,-1.f,1.f))*degrees;
            out.convex=n.x*t.x+n.y*t.y>0.f;
            // New segment direction along the motion; turn = its part across t.
            const float tn=t.x*n.x+t.y*n.y;
            math::vector3 d2{t.x-n.x*tn,t.y-n.y*tn,0.f};
            const float dl=std::hypot(d2.x,d2.y);
            if(!(dl>.5f)) return std::nullopt;
            d2={d2.x/dl,d2.y/dl,0.f};
            const float dt=d2.x*t.x+d2.y*t.y;
            math::vector3 u{d2.x-t.x*dt,d2.y-t.y*dt,0.f};
            const float ul=std::hypot(u.x,u.y);
            if(!(ul>1.e-6f)) return std::nullopt;
            out.turn={u.x/ul,u.y/ul,0.f};
            out.valid=true;
            return out;
        }
        return std::nullopt;
    }

    // Contact corner of the hull relative to the vertex along the motion (u,
    // negative = short of it): the hull corners on l's face (within 0.05 of the
    // closest); convex = the trailing one (the hull leaves l when it passes),
    // concave = the leading one (it meets the new face first).
    [[nodiscard]] inline float ledge_vertex_offset(const ledge_target& l,const ledge_vertex& vx,math::vector3 origin,float ext_x,float ext_y) {
        std::array<math::vector3,4> corners{{{origin.x-ext_x,origin.y-ext_y,0.f},{origin.x+ext_x,origin.y-ext_y,0.f},
            {origin.x+ext_x,origin.y+ext_y,0.f},{origin.x-ext_x,origin.y+ext_y,0.f}}};
        float closest=std::numeric_limits<float>::infinity();
        for(const auto& c:corners) closest=std::min(closest,(c.x-l.face.x)*l.normal.x+(c.y-l.face.y)*l.normal.y);
        float out=vx.convex ? std::numeric_limits<float>::infinity() : -std::numeric_limits<float>::infinity();
        for(const auto& c:corners) {
            if((c.x-l.face.x)*l.normal.x+(c.y-l.face.y)*l.normal.y>closest+.05f) continue;
            const float s=(c.x-vx.point.x)*vx.tangent.x+(c.y-vx.point.y)*vx.tangent.y;
            out=vx.convex ? std::min(out,s) : std::max(out,s);
        }
        return out;
    }
    // Ticks until the contact corner reaches the vertex (-1 = moving away).
    [[nodiscard]] inline float ledge_vertex_ticks(const ledge_target& l,const ledge_vertex& vx,math::vector3 origin,
        math::vector3 velocity,float ext_x,float ext_y)
    {
        const float va=velocity.x*vx.tangent.x+velocity.y*vx.tangent.y;
        const float s=ledge_vertex_offset(l,vx,origin,ext_x,ext_y);
        if(!(va>1.f) || !std::isfinite(s)) return -1.f;
        return -s/(va/64.f);
    }
    // Pulse wish: at 90+d deg from the velocity, toward the turn (sim: v angle
    // + sigma (90 + d)). d > 0 leans back against the motion.
    [[nodiscard]] inline std::optional<math::vector3> ledge_vertex_wish(math::vector3 velocity,math::vector3 turn,float d_deg) {
        const float speed=std::hypot(velocity.x,velocity.y);
        if(!ledge_finite(velocity) || !ledge_finite(turn) || !(speed>1.f)) return std::nullopt;
        const math::vector3 v{velocity.x/speed,velocity.y/speed,0.f};
        const float tv=turn.x*v.x+turn.y*v.y;
        math::vector3 u{turn.x-v.x*tv,turn.y-v.y*tv,0.f};
        const float ul=std::hypot(u.x,u.y);
        if(!(ul>1.e-4f)) return std::nullopt;
        u={u.x/ul,u.y/ul,0.f};
        const float d=d_deg*(std::numbers::pi_v<float>/180.f);
        return math::vector3{-std::sin(d)*v.x+std::cos(d)*u.x,-std::sin(d)*v.y+std::cos(d)*u.y,0.f};
    }

    // One pulse pair: k1/64 at the end of the k1 tick, k2/64 at the start of the
    // next (0 = no key, 64 = the whole tick), d1/d2 the lean of each wish.
    struct ledge_vertex_pair { int k1{}; float d1{}; int k2{}; float d2{}; };
    // Winners of exp1c_turn.py per angle band (both speeds, convex first), then
    // one scaled to the velocity change the turn needs (2 V sin(a/2), split 3:1).
    [[nodiscard]] inline int ledge_vertex_pairs(float angle,float speed,float slice_gain,std::array<ledge_vertex_pair,8>& out) {
        int n=0;
        const auto push=[&](ledge_vertex_pair p) {
            p.k1=std::clamp(p.k1,0,64);p.k2=std::clamp(p.k2,0,64);
            if(p.k1+p.k2<=0 || n>=static_cast<int>(out.size())) return;
            for(int i=0;i<n;++i) if(out[i].k1==p.k1 && out[i].k2==p.k2 && out[i].d1==p.d1 && out[i].d2==p.d2) return;
            out[n++]=p;
        };
        if(!std::isfinite(angle) || !std::isfinite(speed) || angle<ledge_vertex_min_deg || angle>ledge_vertex_max_deg) return 0;
        if(angle<=3.5f) {
            push({8,0.f,4,0.f});push({4,0.f,4,30.f});push({8,10.f,4,0.f});push({8,30.f,0,0.f});push({0,0.f,8,30.f});
        } else if(angle<=7.5f) {
            push({12,30.f,8,30.f});push({16,30.f,4,30.f});push({24,30.f,8,0.f});push({16,30.f,16,10.f});push({12,10.f,48,-4.f});
        } else if(angle<=15.f) {
            push({32,10.f,4,0.f});push({48,30.f,16,30.f});push({32,10.f,4,10.f});
        } else {
            push({64,30.f,16,0.f});push({64,10.f,16,0.f});
        }
        if(slice_gain>0.f && speed>1.f) {
            // Across component of a wish leaning d = 30: cos 30.
            const float dv=2.f*speed*std::sin(angle*(std::numbers::pi_v<float>/360.f));
            const int k=std::clamp(static_cast<int>(std::lround(dv/(slice_gain*.866f))),2,96);
            const int k1=std::min(64,(3*k+2)/4);
            push({k1,30.f,std::min(64,k-k1),30.f});
        }
        return n;
    }

    // A vertex plan from the current command: lead ticks (0 = k1 now) with an
    // optional brake pulse along -tangent at the end of tick 0 (shifts the phase:
    // a lower along speed arrives later), then the pair, then the hold on the
    // new segment. stage 1 = the k1 tick already went out (warm): tick 0 is the
    // start pulse k2.
    struct ledge_vertex_plan { int lead{}; int brake{}; ledge_vertex_pair pair{}; int stage{}; float phase{}; };
    // Phase at the start of the k1 tick with a brake of k slices at the end of
    // tick 0 (along speed v, ticks tau to the vertex now).
    [[nodiscard]] inline float ledge_vertex_phase(float tau,float along,int lead,int brake,float slice_gain) {
        if(!(along>1.f) || lead<=0 || brake<=0) return tau-static_cast<float>(lead);
        const float dv=std::min(static_cast<float>(brake)*slice_gain,along-1.f);
        // Tick 0: the last k/64 runs slower by dv/2 on average.
        const float frac=static_cast<float>(brake)/64.f;
        const float d0=1.f-frac*dv*.5f/along;         // tick 0 progress in "old ticks"
        const float per=(along-dv)/along;               // later ticks
        return (tau-d0-per*static_cast<float>(lead-1))/per;
    }
    // Plans in preference order: k1 now (when the phase is in the window), the
    // lead that lands in it, a brake that moves the nearest lead into it.
    [[nodiscard]] inline int ledge_vertex_plans(const ledge_vertex& vx,float tau,float along,float slice_gain,float speed,
        std::array<ledge_vertex_plan,ledge_vertex_max_plans>& out)
    {
        int n=0;
        if(!vx.valid || !std::isfinite(tau) || tau<ledge_vertex_window_low-.25f || !(along>1.f)) return 0;
        std::array<ledge_vertex_pair,8> pairs{};
        const int pair_count=ledge_vertex_pairs(vx.angle,speed,slice_gain,pairs);
        if(pair_count<=0) return 0;
        const auto in_window=[](float phase) { return phase>=ledge_vertex_window_low && phase<=ledge_vertex_window_high; };
        const auto add=[&](int lead,int brake,int pairs_to_add,float phase) {
            for(int i=0;i<pairs_to_add && i<pair_count && n<static_cast<int>(out.size());++i) out[n++]={lead,brake,pairs[i],0,phase};
        };
        // Brake now so the phase at `lead` lands on the target. Braking only
        // delays the arrival (the air wish cap stops along gain), so it lifts a
        // phase that is short of the window.
        const auto brake_to=[&](int lead,int pairs_to_add) {
            const float plain=tau-static_cast<float>(lead);
            int best=0;float best_err=std::fabs(plain-ledge_vertex_phase_target);
            for(int k=1;k<=63;++k) {
                const float err=std::fabs(ledge_vertex_phase(tau,along,lead,k,slice_gain)-ledge_vertex_phase_target);
                if(err<best_err) {best_err=err;best=k;}
            }
            if(!best) return;
            const float ph=ledge_vertex_phase(tau,along,lead,best,slice_gain);
            if(in_window(ph)) add(lead,best,pairs_to_add,ph);
        };
        // Now: tau itself in the (slightly widened: the sim only scanned
        // 0.5-1.1) window; past it, a brake and the k1 one tick later.
        if(tau<=ledge_vertex_window_high+.25f) {
            add(0,0,pair_count,tau);
            if(tau>ledge_vertex_window_high) brake_to(1,2);
            return n;
        }
        // The lead whose plain phase is in [low, low+1).
        const int lead=static_cast<int>(std::floor(tau-ledge_vertex_window_low));
        if(lead>ledge_vertex_max_lead) return 0;
        const float plain=tau-static_cast<float>(lead);
        if(in_window(plain)) {add(lead,0,2,plain);return n;}
        // Past the window: one more lead tick, braked up to the target; the
        // plain lead last (the real window may reach past 1.1).
        if(lead+1<=ledge_vertex_max_lead) brake_to(lead+1,2);
        add(lead,0,1,plain);
        return n;
    }

    // Steer along the lip while hanging (2026-10-16, lust.rip video: forward
    // and back along the edge on the keys). The wish is the lip tangent itself:
    // zero normal component, so the hang's normal speed is untouched; along it
    // the air accel brakes / reverses (up to the 30 u/s wish cap). User keys
    // in the world -> +1 / -1 along tangent (-n.y, n.x), 0 when they do not
    // point along the lip (|projection| < ledge_steer_min).
    inline constexpr float ledge_steer_min=.35f;
    // [pixel lab] research (pixel_surf.cpp): 36 wish directions + no keys,
    // 64 ticks each, at most 6 labs per game session.
    inline constexpr int ledge_lab_count=37, ledge_lab_horizon=64, ledge_lab_max=6;
    // Lean hold (hold == 7, gain = degrees from the motion along the lip,
    // bias = +1 into the face / -1 away). [pixel lab] 2026-10-17 19:5x: keys at
    // 10-70 deg from the motion on one side held 45-64 ticks where no keys held
    // 16-43 and the other side 17-23, every one of them zero-accel (v.w > 30).
    // Into-side first; the engine picks per tick.
    // Lab 21:52 (4 labs): the bigger the lean, the faster the gap creeps in
    // (gap_end 0.0016 at 10 deg -> 0.0001 at 70 deg over 64 ticks; at the 0.027
    // entry 10 deg held 36, 70 deg 30); 0 deg held longest where it was tested.
    // The first run that catches 12 ticks wins, so the order is smallest first
    // (30 deg first cut the hangs to <= 79 ticks in game).
    inline constexpr std::array<float,4> ledge_lean_degrees{0.f,10.f,20.f,30.f};
    [[nodiscard]] inline std::optional<float> ledge_lean_yaw(math::vector3 normal,math::vector3 velocity,float degrees,float side) {
        if(!ledge_finite(normal) || !ledge_finite(velocity)) return std::nullopt;
        const float vn=velocity.x*normal.x+velocity.y*normal.y;
        math::vector3 t{velocity.x-normal.x*vn,velocity.y-normal.y*vn,0.f};
        const float along=std::hypot(t.x,t.y);
        if(!(along>5.f)) return std::nullopt;
        t={t.x/along,t.y/along,0.f};
        const float b=degrees*(std::numbers::pi_v<float>/180.f);
        const float s=side>=0.f ? -1.f : 1.f;     // into the face = -normal
        const float wx=t.x*std::cos(b)+s*normal.x*std::sin(b),wy=t.y*std::cos(b)+s*normal.y*std::sin(b);
        return std::atan2(wy,wx)*(180.f/std::numbers::pi_v<float>);
    }

    // Speed gain while hanging (hold == 6, gain = f in (0,1]): the wish leans
    // from the zero-accel angle toward the max along-gain angle cos b = W/2v
    // by f, on the INTO-the-face side. Hanging below the lip (the re-catch 1/8
    // down) the face takes the normal part; only the along gain is left
    // (lust.rip: +~25 u/s per 0.5 s while hanging). Nothing in the engine said
    // it holds yet - the engine decides per tick.
    inline constexpr std::array<float,3> ledge_gain_fractions{1.f,.5f,.25f};
    [[nodiscard]] inline std::optional<float> ledge_gain_wish_yaw(math::vector3 normal,math::vector3 velocity,float air_wish,float f) {
        if(!ledge_finite(normal) || !ledge_finite(velocity) || !(air_wish>0.f)) return std::nullopt;
        const float vn=velocity.x*normal.x+velocity.y*normal.y;
        math::vector3 t{velocity.x-normal.x*vn,velocity.y-normal.y*vn,0.f};
        const float along=std::hypot(t.x,t.y);
        if(!(along>air_wish+5.f)) return std::nullopt;
        t={t.x/along,t.y/along,0.f};
        const float zero=std::acos(std::clamp(air_wish/along,-1.f,1.f));
        const float best=std::acos(std::clamp(air_wish/(2.f*along),-1.f,1.f));
        const float b=zero+(best-zero)*std::clamp(f,0.f,1.f);
        const float wx=t.x*std::cos(b)-normal.x*std::sin(b),wy=t.y*std::cos(b)-normal.y*std::sin(b);
        return std::atan2(wy,wx)*(180.f/std::numbers::pi_v<float>);
    }
    [[nodiscard]] inline int ledge_steer_desire(math::vector3 normal,float view_yaw,float forward,float left) {
        if(!ledge_finite(normal) || !std::isfinite(view_yaw) || (forward==0.f && left==0.f)) return 0;
        const float y=view_yaw*(std::numbers::pi_v<float>/180.f);
        float ux=forward*std::cos(y)-left*std::sin(y),uy=forward*std::sin(y)+left*std::cos(y);
        const float len=std::hypot(ux,uy);
        if(!(len>0.f)) return 0;
        ux/=len;uy/=len;
        const float s=ux*-normal.y+uy*normal.x;
        return s>ledge_steer_min ? 1 : s<-ledge_steer_min ? -1 : 0;
    }
    // p in [-1,1]: sign = into (+) / out of (-) the face, |p| = angle inside
    // the air-accel cone around the along-wall velocity: 0 -> just past the
    // zero-accel angle acos(W/v), 1 -> the full-accel angle acos((W-A)/v).
    struct ledge_frame {
        math::vector3 normal{}, tangent{};
        float along{}, hi{}, lo{};  // radians (along-only cone: gain push)
        float hi_in{}, lo_in{}, hi_out{}, lo_out{};  // per side, with the normal speed (push map)
        bool valid{};
    };
    [[nodiscard]] inline ledge_frame make_ledge_frame(math::vector3 normal,math::vector3 velocity,float view_yaw,
        float air_wish,float accel)
    {
        ledge_frame f{};
        if(!ledge_finite(normal) || !ledge_finite(velocity) || !std::isfinite(view_yaw) || !(air_wish>0.f) || !(accel>0.f)) return f;
        const float vn=velocity.x*normal.x+velocity.y*normal.y;
        math::vector3 t{velocity.x-normal.x*vn,velocity.y-normal.y*vn,0.f};
        float along=std::hypot(t.x,t.y);
        if(along>1.f) t={t.x/along,t.y/along,0.f};
        else {
            const float y=view_yaw*(std::numbers::pi_v<float>/180.f);
            t={-normal.y,normal.x,0.f};
            if(t.x*std::cos(y)+t.y*std::sin(y)<0.f) t={-t.x,-t.y,0.f};
            along=std::max(along,0.f);
        }
        constexpr float margin=ledge_cone_margin*(std::numbers::pi_v<float>/180.f);
        const float hi=std::acos(std::clamp(along>1.e-3f ? air_wish/along : 1.f,-1.f,1.f))+margin;
        const float lo=std::acos(std::clamp(along>1.e-3f ? (air_wish-accel)/along : -1.f,-1.f,1.f));
        f.normal=normal;f.tangent=t;f.along=along;f.hi=std::min(hi,std::numbers::pi_v<float>);f.lo=std::max(lo,f.hi);
        // Per side with the normal speed (trace 23:07): w.v = R cos(b +- phi).
        // The along-only cone put the zero-accel edge in the wrong place when
        // leaving a top at ~49 u/s outward: any inward push braked all of it
        // at once (49 -> 2 u/s), no partial brake to land in the window.
        const float radius=std::hypot(along,vn);
        const float phi=std::atan2(vn,std::max(along,1.e-3f));
        const float h0=std::acos(std::clamp(radius>1.e-3f ? air_wish/radius : 1.f,-1.f,1.f))+margin;
        const float l0=std::acos(std::clamp(radius>1.e-3f ? (air_wish-accel)/radius : -1.f,-1.f,1.f));
        constexpr float pi=std::numbers::pi_v<float>;
        f.hi_in=std::clamp(h0-phi,0.f,pi);f.lo_in=std::clamp(l0-phi,f.hi_in,pi);
        f.hi_out=std::clamp(h0+phi,0.f,pi);f.lo_out=std::clamp(l0+phi,f.hi_out,pi);
        f.valid=true;
        return f;
    }
    [[nodiscard]] inline math::vector3 ledge_push_direction(const ledge_frame& f,float p) {
        p=std::clamp(std::isfinite(p) ? p : 0.f,-1.f,1.f);
        const float hi=p>=0.f ? f.hi_in : f.hi_out,lo=p>=0.f ? f.lo_in : f.lo_out;
        const float beta=hi+(lo-hi)*std::fabs(p);
        const float side=p>=0.f ? -1.f : 1.f;     // into the face = -normal
        return {f.tangent.x*std::cos(beta)+f.normal.x*side*std::sin(beta),
                f.tangent.y*std::cos(beta)+f.normal.y*side*std::sin(beta),0.f};
    }
    // Speed gain while hanging (lust.rip "pixelsurf 2.0" devlog, 2026-10-14:
    // 168 -> 217 u/s over ~2 s of hold). Along-wall gain per tick of a wish at
    // beta from the tangent is (W - v cos b) cos b (accel below the A cap):
    // maximal at cos b = W / 2v, i.e. ~+1.1 u/s per tick at 200 u/s. Returns
    // |p| of that angle (0 when slower than W: there the tangent itself is best).
    [[nodiscard]] inline float ledge_gain_push(const ledge_frame& f,float air_wish) {
        if(!f.valid || !(f.along>air_wish) || !(f.lo_in>f.hi_in)) return 0.f;
        const float best=std::acos(std::clamp(air_wish/(2.f*f.along),-1.f,1.f));
        return std::clamp((best-f.hi_in)/(f.lo_in-f.hi_in),0.f,1.f);
    }
    // ------------------------------------------------------- air stuck (v32c)
    // RE 2026-10-14 (server TryPlayerMove 0xadf030): falling onto a standable
    // contact with |v_xy| < 1 sets v = 0 (accel and deferred too): the step
    // ends with vz = 0.0 and xy = 0 - on the lip it repeats every tick (air
    // stuck / texture bug). Getting there: brake the along-wall speed with a
    // small inward angle (planner p -> angle), then sub-tick key pulses (keys
    // are -1/0/1 per slice with sv_quantize_movement_input, a 1/64 slice of a
    // full key adds ~0.73 u/s in the air).
    inline constexpr float ledge_brake_inward_max_deg=3.f;
    [[nodiscard]] inline math::vector3 ledge_brake_direction(const ledge_frame& f,float p) {
        p=std::clamp(std::isfinite(p) ? p : 0.f,-1.f,1.f);
        const float phi=p*ledge_brake_inward_max_deg*(std::numbers::pi_v<float>/180.f);
        // -tangent (brake), rotated toward the face (-normal) for p > 0.
        return {-f.tangent.x*std::cos(phi)-f.normal.x*std::sin(phi),-f.tangent.y*std::cos(phi)-f.normal.y*std::sin(phi),0.f};
    }
    // Pulse direction: psi from -tangent (0) to straight into the face (90).
    [[nodiscard]] inline math::vector3 ledge_pulse_direction(const ledge_frame& f,float psi_deg) {
        const float psi=psi_deg*(std::numbers::pi_v<float>/180.f);
        return {-f.tangent.x*std::cos(psi)-f.normal.x*std::sin(psi),-f.tangent.y*std::cos(psi)-f.normal.y*std::sin(psi),0.f};
    }
    // Speed change of one 1/64 slice of a full key in the air (capped by the
    // air wish cap as the full tick is).
    [[nodiscard]] inline float ledge_slice_gain(float accel_per_tick) { return std::max(accel_per_tick,0.f)/64.f; }
    // Slices that bring |v_xy| down to < 1 with a brake pulse (1..63).
    [[nodiscard]] inline int ledge_pulse_slices(float speed_xy,float accel_per_tick) {
        const float g=ledge_slice_gain(accel_per_tick);
        if(!(g>0.f) || !std::isfinite(speed_xy)) return 1;
        return std::clamp(static_cast<int>(std::lround(speed_xy/g)),1,63);
    }
    // One key (W/A/S/D) whose direction, with the returned command yaw
    // offset, is the world direction: a pulse is one press/release pair.
    // Buttons: IN_FORWARD 8, IN_MOVELEFT 512, IN_BACK 16, IN_MOVERIGHT 1024.
    struct ledge_single_key { std::uint64_t button{}; float forward{}, left{}, yaw_delta{}; bool valid{}; };
    // Concave corner brake (2026-10-18, lust.rip clip: around the corners of
    // the Nuke B pit). Hanging on lip A and running into lip B (B's face
    // toward the hull): brake ALONG A only - a pure-tangent push keeps A's
    // hang (pixel lab: 180 deg held 3-64 ticks) - and stop with B's gap in its
    // window. The full-tick brake is ~47 u/s, too coarse for a 0.027 u window,
    // so the brake is a key pulse of k/64 of the tick (trapezoid deadbeat on
    // B's gap). Returns the slices (0 = coast, 64 = whole tick).
    inline constexpr std::array<float,3> ledge_brake_gaps{.013f,.018f,.009f};
    [[nodiscard]] inline int ledge_corner_brake_slices(const ledge_target& b,math::vector3 origin,math::vector3 velocity,
        float ext_x,float ext_y,float gap_target,float accel)
    {
        if(!b.valid || !(accel>0.f)) return 0;
        const float gap=ledge_gap_at(b,origin,ext_x,ext_y);
        const float toward=-(velocity.x*b.normal.x+velocity.y*b.normal.y);   // > 0: closing on B
        if(!std::isfinite(gap) || !(toward>0.f)) return 0;
        const float d=std::max(gap-gap_target,0.f);
        const float after=std::clamp(2.f*d*64.f-toward,0.f,toward);
        const float brake=toward-after;
        return std::clamp(static_cast<int>(std::lround(brake/accel*64.f)),0,64);
    }
    [[nodiscard]] inline ledge_single_key ledge_encode_single_key(math::vector3 dir,float view_yaw) {
        ledge_single_key out{};
        if(!ledge_finite(dir) || std::hypot(dir.x,dir.y)<1.e-4f || !std::isfinite(view_yaw)) return out;
        const float wish=std::atan2(dir.y,dir.x)*(180.f/std::numbers::pi_v<float>);
        struct key { std::uint64_t button; float angle, forward, left; };
        constexpr std::array<key,4> keys{{{8,0.f,1.f,0.f},{512,90.f,0.f,1.f},{16,180.f,-1.f,0.f},{1024,-90.f,0.f,-1.f}}};
        float best=1.e9f;
        for(const auto& k:keys) {
            const float delta=std::remainder(wish-k.angle-view_yaw,360.f);
            if(std::fabs(delta)<std::fabs(best)) {best=delta;out={k.button,k.forward,k.left,delta,true};}
        }
        return out;
    }

    // Predicted along-wall gain per tick of push p (diagnostics / tests).
    [[nodiscard]] inline float ledge_push_gain(const ledge_frame& f,float p,float air_wish,float accel) {
        if(!f.valid) return 0.f;
        const auto w=ledge_push_direction(f,p);
        const float wt=w.x*f.tangent.x+w.y*f.tangent.y;
        const float add=std::clamp(air_wish-f.along*wt,0.f,accel);
        return add*wt;
    }

    // ------------------------------------------- closed-loop catch policy (v32d)
    // In game (2026-10-15) the constant-push search never predicted a catch
    // (status catch=0 over ~1400 engine runs): a push held over the whole fall
    // accumulates normal speed, so at the crossing |dn| is far above the gap
    // (0..0.0273) - the run lands on the top or falls past. The catch needs the
    // gap steered to ~0.013 with almost no normal speed left. So the candidates
    // are CONTROLLERS, simulated tick by tick with the engine: each simulated
    // tick re-solves the push for vn_target = gain*(gap_target-gap) + bias.
    // Air accel model for the solve: add = clamp(W - v.w, 0, A) along w.
    [[nodiscard]] inline float ledge_push_dvn(const ledge_frame& f,math::vector3 velocity,float p,float air_wish,float accel) {
        if(!f.valid) return 0.f;
        const auto w=ledge_push_direction(f,p);
        const float add=std::clamp(air_wish-(velocity.x*w.x+velocity.y*w.y),0.f,accel);
        return add*(w.x*f.normal.x+w.y*f.normal.y);
    }
    // Push whose one-tick normal velocity change is closest to dvn_target
    // (dvn falls monotonically as p goes from -1 (out) to +1 (in)).
    [[nodiscard]] inline float ledge_solve_push(const ledge_frame& f,math::vector3 velocity,float dvn_target,float air_wish,float accel) {
        if(!f.valid || !std::isfinite(dvn_target)) return 0.f;
        const float out=ledge_push_dvn(f,velocity,-1.f,air_wish,accel),in=ledge_push_dvn(f,velocity,1.f,air_wish,accel);
        if(dvn_target>=out) return -1.f;
        if(dvn_target<=in) return 1.f;
        float a=-1.f,b=1.f;
        for(int i=0;i<20;++i) {
            const float m=(a+b)*.5f;
            if(ledge_push_dvn(f,velocity,m,air_wish,accel)>dvn_target) a=m; else b=m;
        }
        return (a+b)*.5f;
    }
    // fast: deadbeat (the gap error in one tick) capped by a braking curve
    // sqrt(2*a*|e|) with a = the air accel per second, so it arrives quickly
    // and can still stop at the target. In game (12:38) the slow law (16/s,
    // +-16 u/s) needed ~20 ticks from 3-5 u - longer than the fall to the top.
    // bang: hold controller - |vn| = |bias| toward the gap target (in when the
    // gap is above it, out when below). Hanging, the normal speed moves in
    // 1/64 u/s steps (~2.4e-4 u per tick) and the hold survives drifting either
    // way inside the window (trace 22:03: pushing in at 3/64 used up the gap
    // in ~20 ticks; drifting out at +1/64 kept catching).
    // Trace 22:11: the window is not fixed - first hang (dz 1/16) held at gap
    // ~0.003..0.0085 drifting in, the re-catch 3/16 lower at ~0.0136..0.017
    // drifting out at +1/32 u/s with every controller; +-1/64 around 0.0137
    // could not turn either drift. Hanging, the engine picks from targets
    // across the window x steps up to 8/64 (small step first).
    // hold (trace 22:21): 1 = coast (a key inside the zero-accel cone - no
    // air accel at all), 2 = the v24 hold command (magic 30.006 slipping /
    // 29.933), the one that hovered 100-146 ticks in game (10-04, 10-13). Every
    // v32 hang drifted to the window edge (in at dz 1/16, out at -1/8) under
    // the push controllers. Not a push: the caller sends these keys directly.
    // 3 = nudge (trace 22:29): the v24 command held 44-70 ticks but the gap
    // still crept ~1e-4 u/tick to the window edge. Same zero-accel geometry,
    // wish projection on the velocity = 30 - add (add = ledge_nudge_adds),
    // tilted out of (bias +1) or into (bias -1) the face: |dvn| ~ add per tick.
    // gain carries add.
    struct ledge_policy { float gap_target{ledge_gap_target}; float bias{-.3f}; float gain{ledge_p_gain}; bool fast{}; bool bang{}; int hold{}; };
    inline constexpr std::array<float,3> ledge_hold_gaps{.0055f,.0155f,.0105f};
    inline constexpr std::array<float,2> ledge_hold_steps{1.f/64.f,2.f/64.f};
    // Nuke roof parapet (2026-10-16 12:3x): a rounded lip pushed the hull out
    // ~0.3-1.5 u/s per tick after the catch (vz -6.23..-6.58, not -6.203);
    // 0.2 u/s was the strongest correction and every hold died in 3-5 ticks.
    // Trace 23:03: 14 nudges + corner runs ate the budget (cut in ~1/3 of the
    // commands) and the drop/re-catch policies were never simulated; nudges won
    // 11 times in the whole session. Four magnitudes are enough.
    inline constexpr std::array<float,4> ledge_nudge_adds{.02f,.1f,.5f,2.f};
    // Wish yaw (degrees) whose projection on the horizontal velocity is
    // cap - add, on the out (+1) or in (-1) side of the face normal.
    [[nodiscard]] inline std::optional<float> ledge_nudge_yaw(math::vector3 normal,math::vector3 velocity,float cap,float add,float side) {
        const float speed=std::hypot(velocity.x,velocity.y);
        if(!ledge_finite(normal) || !ledge_finite(velocity) || !(cap>add) || !(speed>cap+1.f)) return std::nullopt;
        constexpr float degrees=180.f/std::numbers::pi_v<float>;
        const float heading=std::atan2(velocity.y,velocity.x);
        const float a=std::acos(std::clamp((cap-add)/speed,-1.f,1.f));
        const float y1=heading+a,y2=heading-a;
        const float d1=std::cos(y1)*normal.x+std::sin(y1)*normal.y;
        const float d2=std::cos(y2)*normal.x+std::sin(y2)*normal.y;
        return ((d1>d2)==(side>0.f) ? y1 : y2)*degrees;
    }
    // Candidate grid: gap targets across the window, small inward biases.
    // Order is the preference (the first catching run wins). Trace 12:51 Nuke:
    // hanging at dz +1/16 the gap creeps IN ~1.2e-4 u/tick whatever the input,
    // so the hold lasts about catch_gap / 1.2e-4 ticks (0.027 -> 100, 0.004 ->
    // 26): entries prefer the outer side of the window. The re-catch 1/8 lower
    // creeps OUT (~5e-4 u/tick): from a hang, small gaps first.
    inline constexpr std::array<float,6> ledge_policy_gaps{.024f,.021f,.018f,.013f,.009f,.005f};
    inline constexpr std::array<float,6> ledge_policy_gaps_hanging{.005f,.009f,.013f,.018f,.021f,.024f};
    inline constexpr std::array<float,3> ledge_policy_biases{-.15f,-.6f,-1.5f};
    // Approach grid order (2026-11-15): law + bias outer, gap inner, by the
    // controllers that caught in game (511 approach catches 11-15: slow -0.15
    // 427, fast -0.15 33, slow -0.6 32, fast -1.5 19, slow -1.5 5, fast -0.6 2).
    // The 3 ms budget fits ~3-10 of the 36 runs per command; the old gap-outer
    // order spent a third of them on the -1.5 bias. Hanging keeps its order.
    struct ledge_law_slot { bool fast{}; float bias{}; };
    inline constexpr std::array<ledge_law_slot,6> ledge_approach_law_order{{
        {false,-.15f},{true,-.15f},{false,-.6f},{true,-1.5f},{false,-1.5f},{true,-.6f}}};
    static_assert(ledge_approach_law_order.size()==2*ledge_policy_biases.size());
    // Grid slot of run g: the first `head` slots always run first, the tail
    // resumes at `start` (where the budget cut the last command) and wraps.
    [[nodiscard]] constexpr int ledge_grid_slot(int g,int head,int start,int total) {
        if(total<=0) return 0;
        if(g<head || start<=head || head>=total) return g%total;
        const int tail=total-head;
        return head+((start-head)+(g-head))%tail;
    }
    // Approach ticks before the top where the controller sends only its
    // inward bias: P + bias settles at vn = 0 (the gap equilibrium shifts by
    // bias/gain), and the SAT needs |dn| >= gap*|dz|/(height+...) at the
    // crossing (in game 21:33 the closest runs crossed in the window at vn ~ 0).
    inline constexpr int ledge_entry_ticks=2;
    // Ticks until the feet come down into the top band (dz <= 2), counting a
    // climb first; 0 = already in it, never within 64 ticks, or no gravity.
    [[nodiscard]] inline int ledge_ticks_to_band(float dz,float vz,float gravity) {
        if(!(gravity>0.f) || !std::isfinite(dz) || !std::isfinite(vz) || dz<=2.f) return 0;
        for(int i=1;i<=64;++i) {
            vz-=gravity/128.f;dz+=vz/64.f;vz-=gravity/128.f;
            if(dz<=2.f) return i;
        }
        return 0;
    }
    // 2026-10-31: the P law decays exponentially (time constant 1/gain = 4
    // ticks). Falling at 300+ u/s the top comes 3-6 ticks after the lock and
    // the gap crossed at 0.06-0.09 (in game 21:5x, attempt 77; the window is
    // < 0.0273): the law needs an arrival term (ledge_cruise_vn below; the
    // first one, error*64/(ticks-lead), counted the tick's motion as the speed
    // AFTER the accel and is gone - see there).
    // 2026-11-13: the engine moves the hull by the MEAN of the normal speed
    // before and after the accel of the tick. In game (Mirage, attempt 26) the
    // gap went 11.90302 -> 12.44281 while vn went 57.672 -> 11.422: 0.5398 =
    // (57.672+11.422)/2/64 (the fast law already knew it, trace 23:07).
    // The first arrival term planned "speed after x dt": cruising in at 35-41 u/s
    // (jump off the top, lock at the apex 11-12 u out) the one-tick brake of
    // the entry still moved |v|/128 = 0.27-0.32 u past the target - ten times
    // the 0.0273 window. Every simulated controller landed ON the top (500
    // runs, 0 catches, no crossing recorded), and the fallback ran into the
    // lip at -33 u/s: the face stopped it 0.0626 out, after the feet had
    // passed the top. Cruise speed that puts the gap error at 0 at the END of
    // the brake tick: this tick moves (vn+v)/128, the next ticks-1 move v/64,
    // the brake tick (v+after)/128  =>  v = (128 e - vn - after) / (2 ticks).
    [[nodiscard]] inline float ledge_cruise_vn(float error,float vn,float after,int ticks) {
        if(!std::isfinite(error) || !std::isfinite(vn) || !std::isfinite(after) || ticks<1) return 0.f;
        return (128.f*error-vn-after)/(2.f*static_cast<float>(ticks));
    }
    // The cruise must stop in ONE tick (the brake tick): fraction of the
    // per-tick air accel it may ask for. Faster than that arrives late (the
    // run reads "off"), which the closest-run steer still uses.
    inline constexpr float ledge_cruise_brake=.85f;
    // Controller of the fallback steer (no simulated catch): middle of the
    // window, the smallest inward bias of the grid.
    inline constexpr float ledge_fallback_gap=.018f, ledge_fallback_bias=-.15f;
    // Normal speed the closed-loop law wants after this tick (bang excluded).
    [[nodiscard]] inline float ledge_policy_target_vn(const ledge_target& l,const ledge_policy& policy,math::vector3 origin,
        math::vector3 velocity,float ext_x,float ext_y,float accel,float gravity=0.f)
    {
        const float gap=ledge_gap_at(l,origin,ext_x,ext_y);
        const float vn=velocity.x*l.normal.x+velocity.y*l.normal.y;
        const float error=policy.gap_target-gap;
        // Entry: falling onto the top band within ledge_entry_ticks (not hanging).
        bool entry=false;
        if(gravity>0.f && std::isfinite(origin.z) && std::isfinite(velocity.z)) {
            float dz=origin.z-l.top,v=velocity.z;
            if(dz>.1f) for(int i=1;i<=ledge_entry_ticks && !entry;++i) {
                v-=gravity/128.f;dz+=v/64.f;v-=gravity/128.f;
                entry=dz<=2.f;
            }
        }
        if(entry) return policy.bias;
        if(policy.fast) {
            // Deadbeat = the speed after that lands the error in one tick of
            // mean motion (trace 23:07: brake 48.9 -> 2.2 moved 0.399 u). The
            // braking curve only caps the speed TOWARD the target.
            float v=2.f*error*64.f-vn;
            const float braking=ledge_brake_safety*std::sqrt(2.f*std::max(accel,0.f)*64.f*std::fabs(error));
            if(v*error>0.f && std::fabs(v)>braking) v=(error>=0.f ? braking : -braking);
            return v+policy.bias;
        }
        float steer=std::clamp(policy.gain*error,-ledge_p_limit,ledge_p_limit)+policy.bias;
        // Late / far lock: at least the cruise that lands the gap by the end
        // of the brake tick (the first entry tick), capped to what one tick
        // of air accel can stop.
        const int cruise=ledge_ticks_to_band(origin.z-l.top,velocity.z,gravity)-ledge_entry_ticks;
        if(cruise>=1) {
            const float cap=ledge_cruise_brake*std::max(accel,0.f);
            const float arrive=std::clamp(ledge_cruise_vn(error,vn,policy.bias,cruise),-cap,cap);
            if(std::fabs(arrive)>std::fabs(steer)) steer=arrive;
        }
        return steer;
    }
    // Approach only (the feet more than ledge_entry_ticks from the top band,
    // not hanging): a correction below this is not sent - the push idles on
    // the zero-accel edge of the cone. In game 2026-11-13 the approach
    // alternated p = +-0.002 tick to tick (attempts 26/27/37: key A, D, A, D...
    // for 20 commands): the two sides of the cone are ~166 deg apart, so the
    // W/A/S/D combination and the command yaw flipped on every command for a
    // change of 0.09 u/s. The entry and the hang keep the exact solve.
    inline constexpr float ledge_idle_dvn=.12f;
    inline constexpr float ledge_idle_push=1.e-6f;
    [[nodiscard]] inline bool ledge_approaching(const ledge_target& l,math::vector3 origin,math::vector3 velocity,float gravity) {
        return ledge_ticks_to_band(origin.z-l.top,velocity.z,gravity)>ledge_entry_ticks;
    }
    [[nodiscard]] inline float ledge_policy_push(const ledge_target& l,const ledge_policy& policy,math::vector3 origin,
        math::vector3 velocity,float view_yaw,float ext_x,float ext_y,float air_wish,float accel,float gravity=0.f)
    {
        const float vn=velocity.x*l.normal.x+velocity.y*l.normal.y;
        if(policy.bang) {
            const float gap=ledge_gap_at(l,origin,ext_x,ext_y);
            const float target=(gap>policy.gap_target ? -1.f : 1.f)*std::fabs(policy.bias);
            const auto frame=make_ledge_frame(l.normal,velocity,view_yaw,air_wish,accel);
            return ledge_solve_push(frame,velocity,target-vn,air_wish,accel);
        }
        const float wanted=ledge_policy_target_vn(l,policy,origin,velocity,ext_x,ext_y,accel,gravity)-vn;
        const auto law_frame=make_ledge_frame(l.normal,velocity,view_yaw,air_wish,accel);
        if(std::fabs(wanted)<ledge_idle_dvn && ledge_approaching(l,origin,velocity,gravity)) return ledge_idle_push;
        return ledge_solve_push(law_frame,velocity,wanted,air_wish,accel);
    }

    // ----------------------------------------------------------- classifier
    enum class ledge_status : std::uint8_t { none, catched, off, over };
    struct ledge_tick { math::vector3 origin{}, velocity{}; bool grounded{}; };

    struct ledge_tracker {
        ledge_target target{};
        float ext_x{}, ext_y{};
        int required{ledge_required};
        int horizon{};
        int streak{}, ticks{}, first_near{-1}, first_catch{-1};
        int stuck_ticks{};          // caught ticks with the air stuck signature (vz 0, |v_xy| < 1)
        // State at the first tick the feet reach the top band (dz <= 2): where a
        // missed run actually arrived (telemetry, closest-run steering).
        bool crossed{};
        float cross_gap{}, cross_vn{}, cross_dz{};
        // The run ended standing on the top without a catch (it overshot the
        // face). Not a crossing - telemetry only (`law=(landed=)`): before
        // 2026-11-13 this was every controller of a fast approach.
        bool landed{};
        bool hanging{};
        float prev_vz{}, prev_z{};
        ledge_status status{ledge_status::none};
        ledge_tick first{};

        ledge_tracker()=default;
        ledge_tracker(const ledge_target& l,float ex,float ey,int req,int hz,const ledge_tick& now,bool hanging_now)
            : target{l},ext_x{ex},ext_y{ey},required{req},horizon{hz},hanging{hanging_now},
              prev_vz{now.velocity.z},prev_z{now.origin.z} {}

        // Returns true to keep simulating.
        bool feed(int i,const ledge_tick& t) {
            ticks=i+1;
            if(i==0) first=t;
            if(!ledge_finite(t.origin) || !ledge_finite(t.velocity)) {status=ledge_status::off;return false;}
            const float dz=t.origin.z-target.top;
            const float vz=t.velocity.z;
            if(t.grounded) {
                status=dz>=-ledge_top_tolerance ? ledge_status::over : ledge_status::off;
                landed=status==ledge_status::over && first_catch<0;
                return false;
            }
            if(dz<ledge_catch_dz_low) {status=ledge_status::off;return false;}
            const float gap_now=ledge_gap_at(target,t.origin,ext_x,ext_y);
            // The crossing that matters is on the way down (2026-10-31: runs
            // start rising too; a climb past the top is not an arrival).
            if(!crossed && dz<=ledge_catch_dz_high && vz<=0.f) {
                crossed=true;cross_gap=gap_now;cross_dz=dz;
                cross_vn=t.velocity.x*target.normal.x+t.velocity.y*target.normal.y;
            }
            const bool in_reach=dz<=ledge_catch_dz_high && std::fabs(gap_now)<=ledge_catch_gap;
            bool caught=false;
            if(in_reach) {
                if(first_near<0) first_near=i;
                caught=vz>=ledge_catch_vz_low && vz<=ledge_catch_vz_high
                    && (prev_vz<=ledge_fall_vz || (hanging && std::fabs(t.origin.z-prev_z)<=ledge_hang_step));
            }
            if(caught) {
                hanging=true;
                if(std::fabs(vz)<1.e-3f && std::hypot(t.velocity.x,t.velocity.y)<1.f) ++stuck_ticks;
                if(first_catch<0) first_catch=i;
                if(++streak>=required) {status=ledge_status::catched;return false;}
            } else {
                if(streak>0) {
                    status=vz>ledge_catch_vz_high || dz>ledge_catch_dz_high ? ledge_status::over : ledge_status::off;
                    return false;
                }
                hanging=false;
            }
            prev_vz=vz;prev_z=t.origin.z;
            return true;
        }
        // Vertex plans: the hang moves to the next segment mid-run (gap and dz
        // from it on); the streak carries over.
        void retarget(const ledge_target& l) { if(l.valid) target=l; }
        // Held to the end of the horizon with >= 2 catch ticks also counts.
        void finish() {
            if(status==ledge_status::none && streak>=2 && ticks>=horizon) status=ledge_status::catched;
        }
    };

    // Ticks until the feet come down to the top (free fall), -1 = never.
    [[nodiscard]] inline int ledge_ticks_to_top(float height,float vz,float gravity) {
        if(!std::isfinite(height) || !std::isfinite(vz) || !(gravity>0.f)) return -1;
        if(height<=ledge_catch_dz_high) return 0;
        constexpr float dt=1.f/64.f;
        float z=height,v=vz;
        for(int i=1;i<=64;++i) {
            v-=gravity*dt*.5f; z+=v*dt; v-=gravity*dt*.5f;
            if(z<=ledge_catch_dz_high) return i;
        }
        return -1;
    }
    [[nodiscard]] inline bool ledge_too_early(float height,float vz,float gravity) {
        return height+std::min(vz*.5f-gravity*.125f,0.f)>ledge_early_height;
    }
    [[nodiscard]] inline int ledge_horizon(int to_top,int required) {
        return std::clamp(std::max(ledge_min_horizon,required+std::max(to_top,0))+ledge_horizon_tail,ledge_min_horizon,ledge_max_horizon);
    }

    // -------------------------------------------------------------- planner
    // Adaptive choice of p, one candidate at a time (drives simulate_batch's
    // proceed callback). Order (Solace 0x1801ede70 solve): the live command,
    // p=0, the last catching interval (centre and both sides), a sweep of 8;
    // after the first catch, bisection toward the nearest non-catch on each
    // side (interval); without a catch, bisection of an adjacent off/over pair.
    // v32b speed gain: with prefer_gain(|p*|) set, the push of maximal along-
    // wall gain is tried first (inside the last interval) and, after a fresh
    // interval, verified inside it (20% margin from the edges); the centre
    // stays the answer when it does not catch.
    struct ledge_sample { float p{}; ledge_status status{}; };
    struct ledge_planner {
        enum class phase : std::uint8_t { seed, bracket, expand_low, expand_high, verify_gain, done };
        std::array<ledge_sample,ledge_max_samples> samples{};
        int count{};
        std::array<float,16> queue{};
        int queue_count{}, queue_at{};
        phase stage{phase::seed};
        bool found{}, warm{}, warm_hit{}, bracket_win{};
        float ok_low{}, ok_high{}, bad_low{-1.f}, bad_high{1.f};
        float br_a{}, br_b{}; ledge_status st_a{}, st_b{};
        int steps{};
        float pending{};
        float gain_mag{-1.f};           // |p| of maximal along gain, -1 = no preference
        int warm_count{};
        bool gain_ok{}, gain_rejected{};
        float gain_p{};

        void prefer_gain(float magnitude) { gain_mag=std::isfinite(magnitude) ? std::clamp(magnitude,0.f,1.f) : -1.f; }
        // Gain push inside [low,high], 20% away from the edges (either side of
        // the face gives the same along gain; the one inside wins).
        [[nodiscard]] float gain_target(float low,float high) const {
            const float m=.2f*(high-low);
            const float a=low+m,b=high-m;
            for(const float s:{1.f,-1.f}) if(s*gain_mag>=a && s*gain_mag<=b) return s*gain_mag;
            const float c=(low+high)*.5f;
            return std::clamp((c>=0.f ? 1.f : -1.f)*gain_mag,a,b);
        }

        void seed(const float* last,const float* interval_low,const float* interval_high) {
            const auto push=[&](float p) {
                p=std::clamp(p,-1.f,1.f);
                for(int i=0;i<queue_count;++i) if(std::fabs(queue[i]-p)<1.e-4f) return;
                if(queue_count<static_cast<int>(queue.size())) queue[queue_count++]=p;
            };
            if(gain_mag>=0.f && interval_low && interval_high) push(gain_target(*interval_low,*interval_high));
            if(last) push(*last);
            warm_count=queue_count;warm=warm_count>0;
            push(0.f);
            if(interval_low && interval_high) {
                const float w=std::max(*interval_high-*interval_low,.03f);
                push((*interval_low+*interval_high)*.5f);push(*interval_low-w);push(*interval_high+w);
            }
            for(const float p:{.125f,-.125f,.375f,-.375f,.625f,-.625f,.875f,-.875f}) push(p);
        }
        [[nodiscard]] bool full() const { return count>=ledge_max_samples; }
        // Next p to simulate; false = finished.
        bool next(float& p) {
            if(full()) stage=phase::done;
            switch(stage) {
            case phase::seed:
                if(queue_at<queue_count) {p=pending=queue[queue_at++];return true;}
                if(!enter_bracket()) {stage=phase::done;return false;}
                [[fallthrough]];
            case phase::bracket:
                if(steps>=ledge_bracket_steps) {stage=phase::done;return false;}
                p=pending=(br_a+br_b)*.5f;return true;
            case phase::expand_low:
                if(steps<ledge_expand_steps && ok_low-bad_low>1.e-3f) {p=pending=(ok_low+bad_low)*.5f;return true;}
                stage=phase::expand_high;steps=0;
                [[fallthrough]];
            case phase::expand_high:
                if(steps<ledge_expand_steps && bad_high-ok_high>1.e-3f) {p=pending=(ok_high+bad_high)*.5f;return true;}
                stage=phase::verify_gain;
                if(gain_mag>=0.f) {
                    const float g=gain_target(ok_low,ok_high);
                    if(std::fabs(g-(ok_low+ok_high)*.5f)>.01f) {p=pending=g;return true;}
                }
                stage=phase::done;
                [[fallthrough]];
            default: return false;
            }
        }
        void result(float p,ledge_status s) {
            if(count<ledge_max_samples) samples[count++]={p,s};
            switch(stage) {
            case phase::seed:
                if(s!=ledge_status::catched) return;
                // The gain push / live command still catches: keep it (the hold).
                if(warm && queue_at<=warm_count) {found=warm_hit=true;ok_low=ok_high=p;stage=phase::done;return;}
                start_expand(p);
                return;
            case phase::bracket:
                ++steps;
                if(s==ledge_status::catched) {bracket_win=true;start_expand(p);return;}
                if(s==ledge_status::none) {stage=phase::done;return;}
                if(s==st_a) br_a=p; else br_b=p;
                return;
            case phase::expand_low:
                ++steps;
                if(s==ledge_status::catched) ok_low=p; else bad_low=p;
                return;
            case phase::expand_high:
                ++steps;
                if(s==ledge_status::catched) ok_high=p; else bad_high=p;
                return;
            case phase::verify_gain:
                if(s==ledge_status::catched) {gain_ok=true;gain_p=p;} else gain_rejected=true;
                stage=phase::done;
                return;
            default: return;
            }
        }
        // Low p = outward = larger gap at the catch = longer first hang (see
        // ledge_policy_gaps): 30% in from the outer edge of the catching range.
        [[nodiscard]] float answer() const { return gain_ok ? gain_p : ok_low+.3f*(ok_high-ok_low); }

    private:
        void start_expand(float p) {
            found=true;ok_low=ok_high=p;bad_low=-1.f-1.e-3f;bad_high=1.f+1.e-3f;
            for(int i=0;i<count;++i) {
                const auto& x=samples[i];
                if(x.status==ledge_status::catched) continue;
                if(x.p<p && x.p>bad_low) bad_low=x.p;
                if(x.p>p && x.p<bad_high) bad_high=x.p;
            }
            // Untested bounds stay just outside [-1,1]: bisection tests inside.
            bad_low=std::max(bad_low,-1.f-1.e-3f);bad_high=std::min(bad_high,1.f+1.e-3f);
            stage=phase::expand_low;steps=0;
        }
        bool enter_bracket() {
            std::array<ledge_sample,ledge_max_samples> sorted{};
            std::copy(samples.begin(),samples.begin()+count,sorted.begin());
            std::sort(sorted.begin(),sorted.begin()+count,[](const auto& a,const auto& b){return a.p<b.p;});
            int best=-1;float width=1.e9f;
            for(int i=0;i+1<count;++i) {
                const auto a=sorted[i].status,b=sorted[i+1].status;
                const bool pair=(a==ledge_status::off && b==ledge_status::over) || (a==ledge_status::over && b==ledge_status::off);
                const float w=sorted[i+1].p-sorted[i].p;
                if(pair && w<width) {best=i;width=w;}
            }
            if(best<0) return false;
            br_a=sorted[best].p;st_a=sorted[best].status;br_b=sorted[best+1].p;st_b=sorted[best+1].status;
            stage=phase::bracket;steps=0;
            return true;
        }
    };

    // ------------------------------------------------------------ telemetry
    struct ledge_stats {
        unsigned cmds{}, no_ledge{}, early{}, rising{}, rising_runs{}, hold_riding{}, unavailable{};
        unsigned sims{}, ticks{}, found{}, warm_hits{}, bracket_wins{}, cut{}, commits{}, p_control{}, p_unavailable{};
        unsigned locks{}, lock_changes{}, hits{}, hang_ticks{};
        unsigned far_locks{};   // ledge only seen by the far pass (> 12 u out)
        unsigned lock_held{};   // hanging: kept the locked lip the search missed/swapped
        // No-ledge commands: directions without a top / top below the step or
        // out of height / no side face / face not vertical or not facing / too far.
        unsigned miss_no_top{}, miss_top_rejected{}, miss_top_height{}, miss_no_face{}, miss_face_rejected{}, miss_gap_far{};
        unsigned gain_picks{}, gain_rejects{}, gain_ticks{};
        unsigned stuck_cmds{}, stuck_pulses{}, stuck_brakes{}, stuck_seen{}, stuck_no_steps{};
        unsigned policy_runs{}, policy_wins{}, policy_warm{}, policy_fast{}, policy_hold{}, final_cmds{}, final_wins{}, hold_coast{}, hold_ride{}, hold_nudge{};
        unsigned corner_cmds{}, corner_runs{}, corner_wins{};
        unsigned steer_cmds{}, steer_wins{};   // hanging with W/A/S/D along the lip
        unsigned gain_hold_wins{};             // hanging on the along-gain wish (hold 6)
        unsigned lean_in_wins{}, lean_out_wins{};   // lean hold (hold 7) per side
        unsigned brake_cmds{}, brake_wins{};          // concave corner brake (pulse)
        // Vertex ahead (curve): episodes seen / crossed (hanging on the next
        // segment after the switch) / lost, commands with one in range, plans
        // simulated, commands a plan caught, commits (brake, k1, k2 = switch).
        unsigned vertex_seen{}, vertex_crossed{}, vertex_lost{}, vertex_cmds{}, vertex_plans{}, vertex_wins{};
        unsigned vertex_brakes{}, vertex_k1{}, vertex_k2{};
        float vertex_angle_sum{};
        // Commands without a catch: where the closest controller crossed the
        // top band (gap < 0 inside the ledge, in the window, near, mid, far).
        unsigned cross_cmds{}, cross_inside{}, cross_window{}, cross_near{}, cross_mid{}, cross_far{}, closest_steer{};
        float cross_vn_sum{}, cross_dz_sum{};
        // 2026-11-13 arrival law: controller runs that ended standing on the
        // top, commands whose grid resumed where the budget cut the last one,
        // commands sent on the idle push (no W/A/S/D flip for < 0.12 u/s).
        unsigned law_landed{}, law_resumed{}, law_idle{};
        float gain_sum{}, gain_pred_sum{};
        std::array<unsigned,4> by_status{};
        float us_sum{}, us_peak{}, gap_sum{}, height_sum{}, p_abs_sum{}, interval_sum{};
        unsigned verified{};
        float err_xy_sum{}, err_vz_sum{}, err_xy_peak{};
        unsigned traces{};
        std::chrono::steady_clock::time_point next{};
    };

    // [surf v32 ledge] every 5 s while Pixel Surf runs. Include after diag.
    inline void flush_ledge_stats(ledge_stats& s) {
        const auto now=std::chrono::steady_clock::now();
        if(now<s.next) return;
        const auto next=now+std::chrono::seconds(5);
        if(!s.cmds) {s.next=next;return;}
        const float runs=static_cast<float>(std::max(1u,s.locks-s.early));
        const float commits=static_cast<float>(std::max(1u,s.commits));
        diag::writef(diag::level::info,
            "[surf v32 ledge] cmds=%u rising=%u rising_runs=%u hold_riding=%u no_ledge=%u locks=%u far_locks=%u lock_held=%u lock_changes=%u early=%u unavailable=%u"
            " sims=%u ticks=%u us_avg=%.1f us_peak=%.1f cut=%u status(none/catch/off/over)=%u/%u/%u/%u"
            " found=%u warm=%u bracket=%u interval_avg=%.4f steer=%u steer_unavailable=%u commits=%u"
            " commit=(gap_avg=%.4f,height_avg=%.2f,p_avg=%.3f) verify=(n=%u,err_xy=%.4f,err_vz=%.3f,peak_xy=%.4f)"
            " hang=(hits=%u,ticks=%u) gain=(picks=%u,rejects=%u,per_tick=%.3f,predicted=%.3f)"
            " stuck=(cmds=%u,pulses=%u,brakes=%u,seen=%u,no_steps=%u) policy=(runs=%u,wins=%u,warm=%u,fast=%u,hold=%u,final=%u,final_wins=%u,coast=%u,ride=%u,nudge=%u) corner=(cmds=%u,runs=%u,wins=%u) steer=(cmds=%u,wins=%u) gain_hold=%u lean=(in=%u,out=%u) corner_brake=(cmds=%u,wins=%u)"
            " vertex=(seen=%u,crossed=%u,lost=%u,angle_avg=%.2f,cmds=%u,plans=%u,wins=%u,brake=%u,k1=%u,k2=%u)"
            " miss=(no_top=%u,top_step=%u,top_height=%u,no_face=%u,face_rej=%u,gap_far=%u) cross=(cmds=%u,inside=%u,window=%u,lt0.1=%u,lt1=%u,far=%u,vn_avg=%.3f,dz_avg=%.2f,steer=%u) traces=%u"
            " law=(landed=%u,resumed=%u,idle=%u)",
            s.cmds,s.rising,s.rising_runs,s.hold_riding,s.no_ledge,s.locks,s.far_locks,s.lock_held,s.lock_changes,s.early,s.unavailable,
            s.sims,s.ticks,s.us_sum/runs,s.us_peak,s.cut,s.by_status[0],s.by_status[1],s.by_status[2],s.by_status[3],
            s.found,s.warm_hits,s.bracket_wins,s.found ? s.interval_sum/static_cast<float>(s.found) : 0.f,
            s.p_control,s.p_unavailable,s.commits,
            static_cast<double>(s.gap_sum/commits),static_cast<double>(s.height_sum/commits),static_cast<double>(s.p_abs_sum/commits),
            s.verified,s.verified ? s.err_xy_sum/static_cast<float>(s.verified) : 0.f,
            s.verified ? s.err_vz_sum/static_cast<float>(s.verified) : 0.f,s.err_xy_peak,
            s.hits,s.hang_ticks,s.gain_picks,s.gain_rejects,
            s.gain_ticks ? s.gain_sum/static_cast<float>(s.gain_ticks) : 0.f,
            s.commits ? s.gain_pred_sum/static_cast<float>(s.commits) : 0.f,
            s.stuck_cmds,s.stuck_pulses,s.stuck_brakes,s.stuck_seen,s.stuck_no_steps,
            s.policy_runs,s.policy_wins,s.policy_warm,s.policy_fast,s.policy_hold,s.final_cmds,s.final_wins,s.hold_coast,s.hold_ride,s.hold_nudge,s.corner_cmds,s.corner_runs,s.corner_wins,s.steer_cmds,s.steer_wins,s.gain_hold_wins,s.lean_in_wins,s.lean_out_wins,s.brake_cmds,s.brake_wins,
            s.vertex_seen,s.vertex_crossed,s.vertex_lost,s.vertex_seen ? s.vertex_angle_sum/static_cast<float>(s.vertex_seen) : 0.f,
            s.vertex_cmds,s.vertex_plans,s.vertex_wins,s.vertex_brakes,s.vertex_k1,s.vertex_k2,
            s.miss_no_top,s.miss_top_rejected,s.miss_top_height,s.miss_no_face,s.miss_face_rejected,s.miss_gap_far,
            s.cross_cmds,s.cross_inside,s.cross_window,s.cross_near,s.cross_mid,s.cross_far,
            s.cross_cmds ? s.cross_vn_sum/static_cast<float>(s.cross_cmds) : 0.f,
            s.cross_cmds ? s.cross_dz_sum/static_cast<float>(s.cross_cmds) : 0.f,s.closest_steer,s.traces,
            s.law_landed,s.law_resumed,s.law_idle);
        s={};
        s.next=next;
    }
}
