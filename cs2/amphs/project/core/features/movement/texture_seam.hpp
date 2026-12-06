#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <optional>

// Texture Bug v33 - air stuck on a FLAT wall (2026-10-16).
//
// RE (Solace.dll texture bug 0x1801F97B0 + the vphysics2 simulator in
// D:\ida_work\cs2_20261014\vphys_re, scripts seam1..11):
//   * A wall triangle whose TOP edge is horizontal and OPEN (no wing: the
//     triangle above belongs to another collision mesh - a texture/material
//     boundary) acts like a zero-width ledge: the SAT without wings
//     (vphysics2 0x244380) gives the hull a +z contact at seam + 1/32 and
//     TryPlayerMove's `vz < 0 && standable && |v_xy| < 1 => v = 0` holds it.
//     Welded seams (wings) never catch in the simulator - but in game
//     (2026-10-16 08:25) every row of the tested walls was welded, so rows are
//     also confirmed by a hull radar (Solace "seam ahead ... sweep meeting
//     the face"): a sweep down the face inside the reject skin that stops with
//     a +z normal is a seam the engine holds, wings or not.
//   * Sliding along a flat face the gap never drops below 0.0273 (the hull
//     bounces back to ~0.06). The catch happens in the SAME tick the feet
//     cross the seam AND the hull enters the reject skin: gap ~0.0274-0.029
//     at the start of the tick, inward speed in a narrow window (~0.07-0.09
//     u/s at vz -60, ~0.09-0.1 at vz -200).
//   * After the catch v = 0 at seam + 1/32; with no input it falls. A 1/64
//     key slice at the START of the tick (press when 0, release 1/64) a degree
//     or so into the face holds it, but the input must be chosen tick by tick
//     (2-tick lookahead held 120+ ticks; any fixed sequence fell in <= 25).
//   * The server snaps `when` to 1/64: the smallest pulse is accel/64 (~0.73
//     u/s with 250 maxspeed); precision comes from the pulse direction.
namespace features::movement::detail {
    struct seam_vec { float x{}, y{}, z{}; };

    // ------------------------------------------------------------- mesh rows
    // One collision-mesh triangle in world space. open bit e = edge
    // (v[e], v[(e+1)%3]) has no wing (no welded neighbour).
    struct seam_triangle { std::array<seam_vec,3> v{}; std::uint8_t open{}; };

    inline constexpr float seam_flat_tolerance=.05f;    // |dz| of a level edge (Solace)
    inline constexpr float seam_min_edge=.5f;           // shorter edges are ignored
    inline constexpr float seam_plane_tolerance=.1f;    // triangle vertices off the wall plane
    inline constexpr float seam_normal_match=.98f;      // |n_tri . n_wall|
    inline constexpr int seam_max_rows=8, seam_max_spans=6;

    struct seam_span { float a0{}, a1{}; };             // along-wall interval of open top edges
    struct seam_row {
        float z{};
        int open{}, welded{};
        // Confirmed by the hull radar (a sweep down the face inside the reject
        // skin stops on it with a +z normal): catches whatever the wings say.
        bool catches{};
        std::array<seam_span,seam_max_spans> spans{};
        int span_count{};
    };
    struct seam_rows { std::array<seam_row,seam_max_rows> rows{}; int count{}; int triangles{}, on_wall{}; };

    [[nodiscard]] inline float seam_dot2(seam_vec a,seam_vec b) { return a.x*b.x+a.y*b.y; }

    // Level top edges of the triangles lying on the wall plane (normal n out of
    // the face, horizontal unit; point p on the plane; tangent t = (-n.y, n.x)).
    template<class Range>
    [[nodiscard]] seam_rows collect_seam_rows(const Range& tris,seam_vec n,seam_vec p) {
        seam_rows out{};
        const seam_vec t{-n.y,n.x,0.f};
        for(const seam_triangle& tri:tris) {
            ++out.triangles;
            bool on=true;
            for(const auto& v:tri.v) on=on && std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z)
                && std::fabs((v.x-p.x)*n.x+(v.y-p.y)*n.y)<=seam_plane_tolerance;
            if(!on) continue;
            const seam_vec e0{tri.v[1].x-tri.v[0].x,tri.v[1].y-tri.v[0].y,tri.v[1].z-tri.v[0].z};
            const seam_vec e1{tri.v[2].x-tri.v[0].x,tri.v[2].y-tri.v[0].y,tri.v[2].z-tri.v[0].z};
            const seam_vec c{e0.y*e1.z-e0.z*e1.y,e0.z*e1.x-e0.x*e1.z,e0.x*e1.y-e0.y*e1.x};
            const float len=std::sqrt(c.x*c.x+c.y*c.y+c.z*c.z);
            if(!(len>1.e-6f) || std::fabs((c.x*n.x+c.y*n.y)/len)<seam_normal_match) continue;
            ++out.on_wall;
            for(int e=0;e<3;++e) {
                const auto& a=tri.v[e];
                const auto& b=tri.v[(e+1)%3];
                const auto& o=tri.v[(e+2)%3];
                if(std::fabs(a.z-b.z)>=seam_flat_tolerance) continue;
                const float da=(a.x-p.x)*t.x+(a.y-p.y)*t.y,db=(b.x-p.x)*t.x+(b.y-p.y)*t.y;
                if(std::fabs(db-da)<seam_min_edge) continue;
                const float z=(a.z+b.z)*.5f;
                if(!(o.z<z)) continue;                  // top edge only (triangle below it)
                const bool open=(tri.open>>e)&1;
                int r=0;
                for(;r<out.count;++r) if(std::fabs(out.rows[r].z-z)<seam_flat_tolerance) break;
                if(r==out.count) {
                    if(out.count>=seam_max_rows) continue;
                    out.rows[out.count++]=seam_row{z};
                }
                auto& row=out.rows[r];
                if(open) ++row.open; else ++row.welded;
                seam_span s{std::min(da,db),std::max(da,db)};
                // Merge touching spans (edges of neighbouring triangles).
                bool merged=false;
                for(int i=0;i<row.span_count && !merged;++i) {
                    auto& x=row.spans[i];
                    if(s.a0<=x.a1+seam_flat_tolerance && s.a1>=x.a0-seam_flat_tolerance) {
                        x.a0=std::min(x.a0,s.a0);x.a1=std::max(x.a1,s.a1);merged=true;
                    }
                }
                if(!merged && row.span_count<seam_max_spans) row.spans[row.span_count++]=s;
            }
        }
        return out;
    }

    // Row at z from the hull radar (no mesh row there, or a vertex/T-junction
    // the rows do not show): catches over the hull's own extent.
    inline void add_radar_row(seam_rows& rows,float z,float centre,float half) {
        for(int r=0;r<rows.count;++r) if(std::fabs(rows.rows[r].z-z)<seam_flat_tolerance) {
            auto& row=rows.rows[r];
            row.catches=true;
            if(row.span_count<seam_max_spans) row.spans[row.span_count++]={centre-half,centre+half};
            return;
        }
        if(rows.count>=seam_max_rows) return;
        auto& row=rows.rows[rows.count++];
        row=seam_row{z};
        row.catches=true;
        row.spans[row.span_count++]={centre-half,centre+half};
    }

    // Nearest catching row (open edges, or confirmed by the radar) below the
    // feet whose top-edge spans overlap the hull's along-wall extent
    // [centre-half, centre+half] by at least min_overlap.
    inline constexpr float seam_min_overlap=2.f;
    inline constexpr float seam_max_drop=160.f;
    struct seam_pick { float z{}; int row{-1}; float overlap{}; };
    [[nodiscard]] inline std::optional<seam_pick> pick_seam_row(const seam_rows& rows,float feet_z,float centre,float half,
        float min_above=1.f/64.f,float max_drop=seam_max_drop,bool allow_welded=false)
    {
        std::optional<seam_pick> best{};
        for(int r=0;r<rows.count;++r) {
            const auto& row=rows.rows[r];
            const float above=feet_z-row.z;
            if(!(above>=min_above) || above>max_drop || (row.open<=0 && !row.catches && !allow_welded)) continue;
            float overlap=0.f;
            for(int i=0;i<row.span_count;++i)
                overlap=std::max(overlap,std::min(row.spans[i].a1,centre+half)-std::max(row.spans[i].a0,centre-half));
            if(overlap<seam_min_overlap) continue;
            if(!best || row.z>best->z) best=seam_pick{row.z,r,overlap};
        }
        return best;
    }

    // ------------------------------------------------------------ approach
    inline constexpr float seam_reject_skin=.875f/32.f;  // 0.02734375
    inline constexpr float seam_catch_band=.02734375f;   // feet - seam after the crossing tick
    // Gap at the start of the crossing tick (just outside the reject skin) and
    // inward speed at the crossing: the engine search picks from these.
    inline constexpr std::array<float,5> seam_pre_gaps{.0280f,.0277f,.0285f,.0275f,.0292f};
    inline constexpr std::array<float,9> seam_cross_speeds{.08f,.065f,.095f,.05f,.11f,.04f,.13f,.16f,.2f};
    inline constexpr float seam_approach_limit=24.f;     // |vn| cap of the far approach (u/s)
    inline constexpr int seam_final_ticks=3;             // engine search from here to the crossing

    // Ticks until the feet pass seam + band (0 = this tick). Free fall, half
    // gravity before and after the move, z snapped to the 1/64 grid.
    [[nodiscard]] inline int seam_ticks_to_cross(float dz,float vz,float gravity,int limit=64) {
        if(!std::isfinite(dz) || !std::isfinite(vz) || !(gravity>0.f)) return -1;
        const float half=gravity/128.f;
        for(int t=0;t<limit;++t) {
            vz-=half;
            dz=std::round((dz+vz/64.f)*64.f)/64.f;
            vz-=half;
            if(dz<seam_catch_band) return t;
        }
        return -1;
    }

    // Inward speed (u/s, + = into the face) wanted at the end of this tick.
    // t >= 3: spread the gap error to g_pre over the ticks left; t == 2: land
    // exactly on g_pre at the start of the crossing tick knowing the next tick
    // sets v_cross (a pulse at the END of the tick acts for 1/64 of it);
    // t == 1: v_cross; t == 0: keep.
    [[nodiscard]] inline float seam_inward_target(int t,float gap,float vn_in,float g_pre,float v_cross) {
        if(t>=3) return std::clamp((gap-g_pre)*64.f/static_cast<float>(t-1),-seam_approach_limit,seam_approach_limit);
        if(t==2) return ((gap-g_pre)*4096.f-vn_in*63.f-v_cross)/64.f;
        if(t==1) return v_cross;
        return vn_in;
    }

    // One tick of input in the wall frame: k slices of a single key (k = 64 =
    // the whole tick) in direction (into, along) (unit, wall frame). first =
    // the slice is at the start of the tick (press when 0, release k/64),
    // otherwise at the end (press 1-k/64, release 1). k = 0 = no input.
    struct seam_input { int slices{}; float into{}, along{}; bool first{}; };

    // Pulse that moves the velocity (vn_in inward, va along) toward
    // (target_in, target_along): slices = ceil(|dv| / slice_gain), direction
    // = dv. Along is braked toward target_along with the leftover magnitude.
    [[nodiscard]] inline seam_input seam_pulse_for(float vn_in,float va,float target_in,float target_along,float slice_gain) {
        seam_input out{};
        if(!(slice_gain>0.f) || !std::isfinite(vn_in) || !std::isfinite(va) || !std::isfinite(target_in)) return out;
        const float din=target_in-vn_in,dal=target_along-va;
        const float mag=std::hypot(din,dal);
        if(!(mag>1.e-6f)) return out;
        // Inward error first: the along brake only fills the slices it needs.
        const int k_in=static_cast<int>(std::ceil(std::fabs(din)/slice_gain-1.e-4f));
        const int k_all=static_cast<int>(std::ceil(mag/slice_gain-1.e-4f));
        const int k=std::clamp(std::max(k_in,std::min(k_all,64)),1,64);
        const float step=slice_gain*static_cast<float>(k);
        float s=std::clamp(din/step,-1.f,1.f);
        float c=std::sqrt(std::max(0.f,1.f-s*s));
        // Along component sign: brake toward target_along (or keep it small).
        if(dal<0.f) c=-c;
        out={k,s,c,false};
        return out;
    }

    // World direction of a wall-frame input (n = outward normal, t = tangent).
    [[nodiscard]] inline seam_vec seam_world_dir(seam_vec n,const seam_input& in) {
        const seam_vec t{-n.y,n.x,0.f};
        return {-n.x*in.into+t.x*in.along,-n.y*in.into+t.y*in.along,0.f};
    }

    // ---------------------------------------------------------------- hold
    // Candidates of one hold tick (2-tick lookahead in the engine): start-of-
    // tick slice psi degrees from the tangent into the face, both along signs,
    // then the end-of-tick variants, then two slices, then nothing.
    struct seam_hold_option { int slices{}; float psi{}; float side{}; bool first{}; };
    inline constexpr std::array<float,11> seam_hold_psis{1.f,90.f,3.f,.5f,10.f,30.f,60.f,2.f,5.f,-1.f,20.f};
    template<class Out>
    inline int seam_hold_options(Out& out) {
        int n=0;
        for(const bool first:{true,false}) for(const int k:{1,2}) for(const float psi:seam_hold_psis) for(const float side:{1.f,-1.f}) {
            if(n<static_cast<int>(out.size())) out[n++]=seam_hold_option{k,psi,side,first};
        }
        if(n<static_cast<int>(out.size())) out[n++]=seam_hold_option{0,0.f,1.f,true};
        return n;
    }
    [[nodiscard]] inline seam_input seam_hold_input(const seam_hold_option& o) {
        if(o.slices<=0) return {};
        const float r=o.psi*(std::numbers::pi_v<float>/180.f);
        return {o.slices,std::sin(r),std::cos(r)*o.side,o.first};
    }

    // Slide hold (in game 2026-10-16 13:0x: the first real catch on a welded
    // seam came at 139 u/s along the face, vz -6.2 - the pixel surf hover on
    // the seam; the 1/64 pulses never held 2 ticks there). Pixel surf holds
    // with a full-tick key in the zero-accel cone (v24 magic 30.006) or a
    // tiny nudge in/out: the wish w with v.w = cap - add. add < 0 = coast.
    inline constexpr std::array<float,9> seam_slide_adds{-.006f,.02f,.05f,.1f,.01f,.2f,.005f,.4f,1.f};
    [[nodiscard]] inline std::optional<seam_input> seam_slide_input(seam_vec n,seam_vec v,float cap,float add,float side) {
        const float speed=std::hypot(v.x,v.y);
        if(!(cap>add) || !(speed>cap+1.f) || !std::isfinite(speed)) return std::nullopt;
        const float heading=std::atan2(v.y,v.x);
        const float a=std::acos(std::clamp((cap-add)/speed,-1.f,1.f));
        const float y1=heading+a,y2=heading-a;
        const float d1=std::cos(y1)*n.x+std::sin(y1)*n.y,d2=std::cos(y2)*n.x+std::sin(y2)*n.y;
        const float y=(d1>d2)==(side>0.f) ? y1 : y2;
        const seam_vec dir{std::cos(y),std::sin(y),0.f};
        const seam_vec t{-n.y,n.x,0.f};
        return seam_input{64,-(dir.x*n.x+dir.y*n.y),dir.x*t.x+dir.y*t.y,false};
    }

    // What the solver did to the command (pixel_surf.cpp sends the buttons:
    // replaced/wanted go through its sent-buttons edge tracking, changed =
    // a key toggled inside the tick by a pulse).
    struct seam_drive {
        bool drove{};
        std::uintptr_t replaced{}, wanted{}, changed{};
        seam_vec normal{};
        float gap{}, seam_z{};
        char phase{};               // A approach, F final search, H hold
        const char* reason{};
    };

    // ------------------------------------------------------------- tracker
    // A simulated run: catch = first tick that ends at seam + [0, 0.1] with
    // the fall stopped (vz in [-8, 0.5]) after falling; stuck = a following
    // tick at the same height with |v_xy| < 1.
    inline constexpr float seam_catch_dz_high=.1f;
    enum class seam_status : std::uint8_t { none, catched, missed, landed };
    struct seam_tracker {
        float seam_z{};
        int catch_tick{-1}, held{}, ticks{};
        float catch_z{};
        bool stuck_signature{};     // last held tick had vz ~ 0 / |v_xy| < 1
        seam_status status{seam_status::none};
        float prev_vz{};
        seam_tracker()=default;
        seam_tracker(float z,float vz_now) : seam_z{z},prev_vz{vz_now} {}
        // false = stop simulating this run.
        bool feed(int i,seam_vec origin,seam_vec velocity,bool grounded) {
            ticks=i+1;
            if(!std::isfinite(origin.z) || !std::isfinite(velocity.z)) {status=seam_status::missed;return false;}
            if(grounded) {status=seam_status::landed;return false;}
            const float dz=origin.z-seam_z;
            const bool band=dz>=-1.e-3f && dz<=seam_catch_dz_high;
            const bool slow=velocity.z>=-8.f && velocity.z<=.5f;
            if(catch_tick<0) {
                if(band && slow && prev_vz<-6.f) {catch_tick=i;catch_z=origin.z;held=1;status=seam_status::catched;}
                else if(dz<-1.f) {status=seam_status::missed;return false;}
            } else {
                if(band && slow && std::fabs(origin.z-catch_z)<.01f) ++held;
                else return false;
            }
            stuck_signature=catch_tick>=0 && std::hypot(velocity.x,velocity.y)<1.f;
            prev_vz=velocity.z;
            return true;
        }
    };
}
