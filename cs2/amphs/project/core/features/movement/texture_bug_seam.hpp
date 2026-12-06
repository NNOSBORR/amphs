#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <numbers>

// Texture Bug v2 (2026-10-01, experimental; v1 failed in game, see the
// controller notes below). Include after math::vector3.
//
// IDA of server.dll (2026-09-30, ida_work/cs2_20260930/movement_funcs.md):
// TryPlayerMove/WalkMove never look at startsolid; StepMove runs on every
// grounded tick that pushes a wall and ACCEPTS a startsolid down-trace when
// fraction>0. The physics reports that kind of trace at mesh junctions:
// seams, inner corners, baseboards. So the grounded controller runs along
// the wall at run speed (tangent wish, ~5 deg inward), finds the nearest
// seam ahead with a cached scan, and once the hull is over it (or the hull
// already overlaps the wall) pushes straight into the wall (-normal) with a
// small tangent component that centres the hull on the seam. When the origin
// is past the wall contact plane the user gets control back.
namespace features::movement::detail {
    // ------------------------------------------------------------- seam scan
    enum class tb_seam_kind : std::uint8_t { none, step, angle, corner, gap, solid };
    inline constexpr std::array<const char*,6> tb_seam_kind_names{"none","step","angle","corner","gap","solid"};
    [[nodiscard]] inline const char* tb_seam_kind_name(tb_seam_kind kind) {
        const auto i=static_cast<std::size_t>(kind);
        return i<tb_seam_kind_names.size() ? tb_seam_kind_names[i] : "?";
    }

    inline constexpr int tb_scan_half=32;                    // samples per side
    inline constexpr int tb_scan_count=2*tb_scan_half+1;     // +-64 u
    inline constexpr float tb_scan_step=2.f;
    inline constexpr int tb_scan_rows=2;
    inline constexpr std::array<float,tb_scan_rows> tb_scan_heights{4.f,36.f}; // above the feet
    inline constexpr float tb_scan_reach=8.f;                // thin trace +-8 u around the surface
    inline constexpr float tb_step_jump=.5f;                 // surface offset jump (u)
    inline constexpr float tb_angle_jump_cos=.99939083f;     // cos(2 deg)
    inline constexpr float tb_corner_cos=.8660254f;          // cos(30 deg): inner corner
    inline constexpr int tb_scan_budget=48;                  // traces per tick for the scanner
    inline constexpr int tb_tick_budget=62;                  // whole texture tick (slide + probes + scan)
    inline constexpr float tb_shift_after=16.f;              // re-anchor once the player is this far along
    inline constexpr float tb_blocked_radius=4.f;
    inline constexpr float tb_min_ahead=0.f;                 // seams at/behind the origin never engage

    [[nodiscard]] inline float tb_dot(const math::vector3& a,const math::vector3& b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
    [[nodiscard]] inline bool tb_finite(const math::vector3& v) {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    }
    // Horizontal unit normal, zero vector when degenerate.
    [[nodiscard]] inline math::vector3 tb_flat(const math::vector3& n) {
        const float length=std::hypot(n.x,n.y);
        if(!std::isfinite(length) || length<1.e-3f) return {};
        return {n.x/length,n.y/length,0.f};
    }

    enum class tb_sample_state : std::uint8_t { unscanned, hit, gap, solid, invalid };
    struct tb_sample { float depth{}; math::vector3 normal{}; tb_sample_state state{}; };

    struct tb_seam {
        bool found{};
        tb_seam_kind kind{};
        float ahead{};          // distance along the travel direction, player origin -> seam (always > 0)
        float along{};          // tangent coordinate relative to the player (sign of `tangent`)
        math::vector3 position{};
        int row{};
        math::vector3 normal_near{},normal_far{}; // surface normals before / past the seam (zero: gap/solid)
    };

    [[nodiscard]] inline tb_seam_kind tb_classify(const tb_sample& a,const tb_sample& b) {
        using s=tb_sample_state;
        if(a.state==s::unscanned || b.state==s::unscanned || a.state==s::invalid || b.state==s::invalid) return tb_seam_kind::none;
        if((a.state==s::solid)!=(b.state==s::solid)) return tb_seam_kind::solid;
        if(a.state==s::solid) return tb_seam_kind::none;
        if((a.state==s::gap)!=(b.state==s::gap)) return tb_seam_kind::gap;
        if(a.state==s::gap) return tb_seam_kind::none;
        const float cosine=tb_dot(a.normal,b.normal);
        if(!std::isfinite(cosine) || cosine<tb_corner_cos) return tb_seam_kind::corner;
        if(cosine<tb_angle_jump_cos) return tb_seam_kind::angle;
        if(std::fabs(a.depth-b.depth)>tb_step_jump) return tb_seam_kind::step;
        return tb_seam_kind::none;
    }

    // Samples the wall surface along its tangent with thin traces through the
    // SAME path as the pixel surf contact probe (Probe::trace with a shrunken
    // bbox, as find_texture_slide's floor probe does). Cached per wall and
    // shifted by whole samples as the player moves; at most `budget` traces
    // per call, nearest-first and ahead-first. Plain values, create-move only.
    struct tb_seam_scanner {
        std::uintptr_t pawn{};
        bool valid{};
        math::vector3 normal{},tangent{},anchor{}; // anchor: on the surface plane, feet height
        float surface{};                           // n . p of the wall surface
        std::array<std::array<tb_sample,tb_scan_count>,tb_scan_rows> rows{};
        int filled{};

        void reset() { *this={}; }

        void start(std::uintptr_t who,const math::vector3& origin,const math::vector3& n,float plane) {
            reset();
            pawn=who;valid=true;normal=n;tangent={-n.y,n.x,0.f};surface=plane;
            anchor=origin-n*(tb_dot(origin,n)-plane);
        }

        // Same wall (normal within 2 deg, surface within 1 u, height within
        // 4 u) keeps the samples; anything else starts over.
        void sync(std::uintptr_t who,const math::vector3& origin,const math::vector3& wall_normal,float plane) {
            const auto n=tb_flat(wall_normal);
            if(!tb_finite(origin) || !std::isfinite(plane) || tb_dot(n,n)<.5f) { reset(); return; }
            const bool same=valid && pawn==who && tb_dot(normal,n)>=tb_angle_jump_cos
                && std::fabs(surface-plane)<=1.f && std::fabs(origin.z-anchor.z)<=4.f;
            if(!same) { start(who,origin,n,plane); return; }
            const float along=tb_dot(origin-anchor,tangent);
            if(std::fabs(along)<tb_shift_after) return;
            const int shift=static_cast<int>(std::lround(along/tb_scan_step));
            if(std::abs(shift)>=tb_scan_count) { start(who,origin,n,plane); return; }
            for(auto& row:rows) {
                std::array<tb_sample,tb_scan_count> moved{};
                for(int i=0;i<tb_scan_count;++i) {
                    const int from=i+shift;
                    if(from>=0 && from<tb_scan_count) moved[i]=row[from];
                }
                row=moved;
            }
            anchor=anchor+tangent*(static_cast<float>(shift)*tb_scan_step);
            filled=0;
            for(const auto& row:rows) for(const auto& sample:row) filled+=sample.state!=tb_sample_state::unscanned;
        }

        [[nodiscard]] math::vector3 point(int index,int row) const {
            return anchor+tangent*(static_cast<float>(index-tb_scan_half)*tb_scan_step)
                +math::vector3{0.f,0.f,tb_scan_heights[static_cast<std::size_t>(row)]};
        }

        template<class Probe>
        int scan(const Probe& probe,float direction,int budget) {
            if(!valid || budget<=0) return 0;
            auto thin=probe;
            thin.bbox.mins=math::vector3{-.5f,-.5f,0.f};
            thin.bbox.maxs=math::vector3{.5f,.5f,1.f};
            const int sign=direction<0.f ? -1 : 1;
            int used=0;
            for(int d=0;d<=tb_scan_half && used<budget;++d) for(int side=0;side<(d ? 2 : 1) && used<budget;++side) {
                const int index=tb_scan_half+(side ? -d : d)*sign;
                for(int row=0;row<tb_scan_rows && used<budget;++row) {
                    auto& sample=rows[static_cast<std::size_t>(row)][static_cast<std::size_t>(index)];
                    if(sample.state!=tb_sample_state::unscanned) continue;
                    const auto at=point(index,row);
                    const auto hit=thin.trace(at+normal*tb_scan_reach,at-normal*tb_scan_reach);
                    ++used;++filled;
                    if(hit.all_solid) sample.state=tb_sample_state::solid;
                    else if(!std::isfinite(hit.fraction) || hit.fraction<0.f) sample.state=tb_sample_state::invalid;
                    else if(hit.fraction>=1.f) sample.state=tb_sample_state::gap;
                    else if(!tb_finite(hit.normal)) sample.state=tb_sample_state::invalid;
                    else {
                        sample.state=tb_sample_state::hit;
                        // Positive = surface behind the cached plane (recess).
                        sample.depth=hit.fraction*2.f*tb_scan_reach-tb_scan_reach;
                        sample.normal=hit.normal;
                    }
                }
            }
            return used;
        }

        // Nearest seam AHEAD in the travel direction (sign of `direction` on
        // the tangent): ahead > tb_min_ahead only. v1 also accepted seams the
        // hull still covered (ahead >= -hull_half), so a seam right behind or
        // under a stopped player kept re-engaging the push (runtime 2026-10-01:
        // ahead_avg=-7.9, the player pinned at ~10 u/s). Positions near a
        // blocked (failed) seam are skipped.
        template<std::size_t N>
        [[nodiscard]] tb_seam nearest(const math::vector3& origin,float direction,float hull_half,
            const std::array<math::vector3,N>& blocked,const std::array<bool,N>& blocked_live) const {
            (void)hull_half;
            tb_seam best{};
            if(!valid || !tb_finite(origin)) return best;
            const float sign=direction<0.f ? -1.f : 1.f;
            const float player=tb_dot(origin-anchor,tangent);
            for(int row=0;row<tb_scan_rows;++row) for(int i=0;i+1<tb_scan_count;++i) {
                const auto& line=rows[static_cast<std::size_t>(row)];
                const auto& a=line[static_cast<std::size_t>(i)];
                const auto& b=line[static_cast<std::size_t>(i+1)];
                const auto kind=tb_classify(a,b);
                if(kind==tb_seam_kind::none) continue;
                const float at=(static_cast<float>(i-tb_scan_half)+.5f)*tb_scan_step;
                const float ahead=(at-player)*sign;
                if(!(ahead>tb_min_ahead)) continue;
                if(best.found && ahead>=best.ahead) continue;
                const auto position=anchor+tangent*at+math::vector3{0.f,0.f,tb_scan_heights[static_cast<std::size_t>(row)]};
                bool skip=false;
                for(std::size_t k=0;k<N;++k) if(blocked_live[k]
                    && std::hypot(blocked[k].x-position.x,blocked[k].y-position.y)<=tb_blocked_radius) skip=true;
                if(skip) continue;
                const auto& near_side=sign>0.f ? a : b;
                const auto& far_side=sign>0.f ? b : a;
                best={true,kind,ahead,at-player,position,row,
                    near_side.state==tb_sample_state::hit ? tb_flat(near_side.normal) : math::vector3{},
                    far_side.state==tb_sample_state::hit ? tb_flat(far_side.normal) : math::vector3{}};
            }
            return best;
        }
    };

    // ------------------------------------------------------------ controller
    //
    // v2 (2026-10-01, after the first in-game test of v1 failed):
    //  - push was only reported with a live overlap, and the overlap probe
    //    never fired, so the controller sat in "seam" for 8 ticks, gave up and
    //    instantly re-engaged on a seam that was BEHIND the player (accepted
    //    down to -hull_half). Each re-engage pushed straight into the wall for
    //    8 more ticks: friction pinned the player at ~10 u/s.
    //  - now: approach keeps run speed (tangent wish, small inward bias, pure
    //    tangent below tb_recover_speed); seam = a seam ahead (>0) inside the
    //    look-ahead window; push = engaged (seam reaching the hull within one
    //    tick at >= tb_engage_speed, or a hull overlap) and holds -normal at
    //    full strength for push_limit ticks; a failed push blocks that seam and
    //    leaves a short cooldown so the approach recovers speed.
    //  - inner corner seams push along the bisector into the corner ("wedge").
    enum class tb_mode : std::uint8_t { none, approach, seam, push, inside, released, air };
    inline constexpr std::array<const char*,7> tb_mode_names{"none","approach","seam","push","inside","released","air"};
    [[nodiscard]] inline const char* tb_mode_name(tb_mode mode) {
        const auto i=static_cast<std::size_t>(mode);
        return i<tb_mode_names.size() ? tb_mode_names[i] : "?";
    }
    inline constexpr float tb_inside_depth=1.f;      // origin past the engaged contact plane (u)
    inline constexpr float tb_leave_depth=-2.f;      // released latch clears once this far out
    inline constexpr float tb_align_per_unit=1.f;    // deg of tangent lean per unit of seam offset
    inline constexpr float tb_align_max=15.f;
    inline constexpr int tb_wall_memory=32;          // ticks a cached wall survives without a live trace
    inline constexpr int tb_block_ticks=128;
    inline constexpr int tb_frozen_ticks=4;
    inline constexpr int tb_release_memory=128;      // air path stays out this long after a release
    inline constexpr int tb_min_push_ticks=8;
    inline constexpr int tb_cooldown_ticks=24;       // approach only after a failed push (speed recovery)
    inline constexpr float tb_engage_speed=100.f;    // along-wall speed needed to engage a seam
    inline constexpr float tb_recover_speed=150.f;   // below this the approach wish is pure tangent
    inline constexpr float tb_approach_bias=5.f;     // deg inward while sliding along the wall
    inline constexpr float tb_close_bias=12.f;       // deg inward while the hull is off the wall
    inline constexpr float tb_close_gap=1.f;         // u off the contact plane that counts as "off"
    inline constexpr float tb_seam_window=48.f;      // look-ahead past the trigger reported as "seam"

    enum class tb_push_kind : std::uint8_t { none, straight, wedge };
    inline constexpr std::array<const char*,3> tb_push_kind_names{"none","straight","wedge"};

    struct tb_state {
        std::uintptr_t pawn{};
        std::intptr_t command{};
        bool wall_valid{};
        math::vector3 normal{};
        float contact{};                // n . origin when the hull touches the wall
        std::intptr_t wall_command{};
        bool engaged{};
        int push_ticks{};
        math::vector3 seam{};
        tb_seam_kind seam_kind{};
        math::vector3 wedge{};          // horizontal unit push direction for an inner corner (zero = straight)
        bool released{};
        std::intptr_t released_command{};
        std::array<math::vector3,4> blocked{};
        std::array<std::intptr_t,4> blocked_until{};
        int blocked_next{};
        std::intptr_t cooldown_until{};
        int duck_left{};
        bool duck_used{};
        math::vector3 last_origin{};
        bool have_last{};
        int frozen{};
        int key{-1};
        float travel{1.f};              // last travel sign along the wall tangent

        [[nodiscard]] std::array<bool,4> blocked_live(std::intptr_t now) const {
            std::array<bool,4> live{};
            for(std::size_t i=0;i<live.size();++i) live[i]=blocked_until[i]>now;
            return live;
        }
        [[nodiscard]] bool recently_released(std::uintptr_t who,std::intptr_t now) const {
            return released && pawn==who && now>=released_command && now-released_command<=tb_release_memory;
        }
        void end_episode() { engaged=false;push_ticks=0;duck_left=0;duck_used=false;frozen=0;seam_kind={};wedge={}; }
    };

    struct tb_inputs {
        std::uintptr_t pawn{};
        std::intptr_t command{};
        math::vector3 origin{},velocity{};
        bool live_wall{};
        math::vector3 normal{};          // horizontal unit, valid with live_wall
        float contact{};                 // valid with live_wall
        bool overlap{};
        tb_seam seam{};
        float travel{1.f};               // travel sign along the wall tangent (tb_travel_sign)
        int push_limit{32};
        bool duck{};
        int duck_ticks{1};
        float hull_half{16.f};
    };

    struct tb_decision {
        tb_mode mode{};
        bool control{};
        float wish_yaw{};
        bool duck{};
        float depth{};
        bool has_depth{};
        float seam_offset{};
        bool frozen{};
        const char* event{};             // transition, nullptr when none
        // v2 telemetry
        int push_tick{};                 // 1..push_limit while pushing
        int push_limit{};
        tb_push_kind push_kind{};
        float step_in{};                 // origin displacement into the wall since the previous command (u)
        float along_speed{};             // velocity along the travel tangent
        float bias{};                    // approach inward bias (deg)
        bool cooling{};
    };

    // Seam window: the hull's leading edge reaches the seam within one tick.
    [[nodiscard]] inline float tb_trigger_distance(const math::vector3& velocity,float hull_half) {
        const float speed=std::hypot(velocity.x,velocity.y);
        return hull_half+(std::isfinite(speed) ? speed/64.f : 0.f)+1.f;
    }

    // Inner (concave) corner past the seam: the far wall faces back against the
    // travel direction. The wedge pushes along the bisector of both inward
    // directions, into the corner.
    [[nodiscard]] inline math::vector3 tb_wedge_direction(const math::vector3& normal,const tb_seam& seam,float travel) {
        if(seam.kind!=tb_seam_kind::corner) return {};
        const auto far_n=tb_flat(seam.normal_far);
        if(tb_dot(far_n,far_n)<.5f) return {};
        const math::vector3 along{-normal.y*travel,normal.x*travel,0.f};
        if(tb_dot(far_n,along)>=-.05f) return {};          // convex / outer corner: no wedge
        return tb_flat(normal*-1.f+far_n*-1.f);
    }

    [[nodiscard]] inline tb_decision texture_bug_step(tb_state& state,const tb_inputs& in) {
        constexpr float degrees=180.f/std::numbers::pi_v<float>;
        constexpr float radians=std::numbers::pi_v<float>/180.f;
        tb_decision out{};
        if(state.pawn!=in.pawn || in.command<state.command || in.command-state.command>8) {
            state={};state.pawn=in.pawn;
        }
        state.command=in.command;
        if(!tb_finite(in.origin) || !tb_finite(in.velocity)) { state.end_episode(); return out; }
        for(std::size_t i=0;i<state.blocked_until.size();++i) if(state.blocked_until[i]<=in.command) state.blocked_until[i]=0;

        const bool had_last=state.have_last;
        const auto last=state.last_origin;
        const float moved=had_last ? std::hypot(std::hypot(in.origin.x-last.x,in.origin.y-last.y),in.origin.z-last.z) : 1.e9f;
        state.last_origin=in.origin;state.have_last=true;

        const auto live_normal=tb_flat(in.normal);
        const bool live=in.live_wall && tb_dot(live_normal,live_normal)>.5f && std::isfinite(in.contact);
        if(live) {
            // The engaged plane stays frozen: penetration is measured from the
            // contact the push started at, not from wherever a trace lands now.
            if(!state.engaged || !state.wall_valid || tb_dot(state.normal,live_normal)<tb_corner_cos) {
                state.normal=live_normal;state.contact=in.contact;
            }
            state.wall_valid=true;state.wall_command=in.command;
        } else if(state.wall_valid && in.command-state.wall_command>tb_wall_memory) {
            state.wall_valid=false;
        }
        if(!state.wall_valid) {
            if(state.engaged) out.event="lost-wall";
            state.end_episode();state.released=false;
            return out;
        }
        out.depth=state.contact-tb_dot(in.origin,state.normal);
        out.has_depth=true;
        if(had_last) out.step_in=tb_dot(last,state.normal)-tb_dot(in.origin,state.normal);

        if(state.released) {
            // Control stays with the user until they step back off the wall.
            if(out.depth>tb_leave_depth) {
                out.mode=tb_mode::released;
                return out;
            }
            state.released=false;
            out.event="left-wall";
        }
        if(out.depth>tb_inside_depth) {
            state.end_episode();
            state.released=true;state.released_command=in.command;
            out.mode=tb_mode::inside;out.event="entered-inside";
            return out;
        }

        const float travel=in.travel<0.f ? -1.f : 1.f;
        state.travel=travel;
        const auto into=state.normal*-1.f;
        const math::vector3 tangent{-state.normal.y,state.normal.x,0.f};
        const auto along=tangent*travel;
        out.along_speed=in.velocity.x*along.x+in.velocity.y*along.y;
        if(!std::isfinite(out.along_speed)) out.along_speed=0.f;
        out.cooling=in.command<state.cooldown_until;
        const int limit=std::max(in.push_limit,tb_min_push_ticks);
        out.push_limit=limit;
        const float trigger=tb_trigger_distance(in.velocity,in.hull_half);
        const bool seam_ahead=in.seam.found && in.seam.ahead>tb_min_ahead;
        const bool seam_close=seam_ahead && in.seam.ahead<=trigger
            && out.along_speed>=tb_engage_speed && !out.cooling;
        // An overlap spot that already failed is not retried until it expires.
        bool overlap_blocked=false;
        for(std::size_t i=0;i<state.blocked.size();++i) if(state.blocked_until[i]>in.command
            && std::hypot(state.blocked[i].x-in.origin.x,state.blocked[i].y-in.origin.y)<=tb_blocked_radius) overlap_blocked=true;
        const bool overlap_ready=in.overlap && !overlap_blocked && !out.cooling;
        if(!state.engaged && (overlap_ready || seam_close)) {
            state.engaged=true;state.push_ticks=0;state.duck_used=false;state.duck_left=0;state.frozen=0;
            state.seam=seam_close ? in.seam.position : in.origin;
            state.seam_kind=seam_close ? in.seam.kind : tb_seam_kind::solid;
            state.wedge=seam_close ? tb_wedge_direction(state.normal,in.seam,travel) : math::vector3{};
            out.event=!seam_close ? "engage-overlap" : tb_dot(state.wedge,state.wedge)>.5f ? "engage-wedge" : "engage-seam";
        }
        if(state.engaged) {
            if(++state.push_ticks>limit) {
                const auto slot=static_cast<std::size_t>(state.blocked_next++%static_cast<int>(state.blocked.size()));
                state.blocked[slot]=state.seam;state.blocked_until[slot]=in.command+tb_block_ticks;
                state.end_episode();
                state.cooldown_until=in.command+tb_cooldown_ticks;
                out.cooling=true;
                out.event="failed";
            } else {
                out.mode=tb_mode::push;
                out.push_tick=state.push_ticks;
                out.seam_offset=tb_dot(state.seam-in.origin,tangent);
                if(tb_dot(state.wedge,state.wedge)>.5f) {
                    // Inner corner: along the bisector, no lean (the corner centres the hull).
                    out.push_kind=tb_push_kind::wedge;
                    out.wish_yaw=std::remainder(std::atan2(state.wedge.y,state.wedge.x)*degrees,360.f);
                } else {
                    out.push_kind=tb_push_kind::straight;
                    const float lean=std::clamp(out.seam_offset*tb_align_per_unit,-tb_align_max,tb_align_max);
                    // Positive lean turns the wish from -normal toward +tangent.
                    out.wish_yaw=std::remainder(std::atan2(into.y,into.x)*degrees-lean,360.f);
                }
                if(moved<.01f) {
                    if(++state.frozen==tb_frozen_ticks && !out.event) out.event="frozen";
                } else state.frozen=0;
                out.frozen=state.frozen>=tb_frozen_ticks;
                if(in.duck && in.overlap && !state.duck_used) {
                    state.duck_used=true;state.duck_left=std::clamp(in.duck_ticks,1,8);
                    if(!out.event) out.event="duck";
                }
                out.duck=state.duck_left>0;
                if(state.duck_left>0) --state.duck_left;
                out.control=true;
                return out;
            }
        }
        state.frozen=0;
        if(!live) return out;
        // Approach / seam: run along the wall. Friction must never win: below
        // tb_recover_speed the wish is pure tangent until the speed is back.
        const float speed=std::hypot(in.velocity.x,in.velocity.y);
        out.bias=!(speed>=tb_recover_speed) ? 0.f : -out.depth>tb_close_gap ? tb_close_bias : tb_approach_bias;
        const auto wish=along*std::cos(out.bias*radians)+into*std::sin(out.bias*radians);
        out.mode=seam_ahead && in.seam.ahead<=trigger+tb_seam_window ? tb_mode::seam : tb_mode::approach;
        out.wish_yaw=std::remainder(std::atan2(wish.y,wish.x)*degrees,360.f);
        out.control=true;
        return out;
    }

    // Travel sign along the wall tangent: the velocity when moving, otherwise
    // the user's own keys (world wish yaw, NaN = none), otherwise the camera,
    // otherwise the previous sign.
    [[nodiscard]] inline float tb_travel_sign(const math::vector3& normal,const math::vector3& velocity,
        float user_wish_yaw,float view_yaw,float previous=1.f) {
        constexpr float radians=std::numbers::pi_v<float>/180.f;
        const math::vector3 tangent{-normal.y,normal.x,0.f};
        const float along=velocity.x*tangent.x+velocity.y*tangent.y;
        if(std::isfinite(along) && std::fabs(along)>20.f) return along<0.f ? -1.f : 1.f;
        for(const float yaw:{user_wish_yaw,view_yaw}) {
            if(!std::isfinite(yaw)) continue;
            const float wish=std::cos(yaw*radians)*tangent.x+std::sin(yaw*radians)*tangent.y;
            if(std::fabs(wish)>.05f) return wish<0.f ? -1.f : 1.f;
        }
        return previous<0.f ? -1.f : 1.f;
    }

    // Hull extent along a horizontal normal (axis-aligned box).
    template<class Box>
    [[nodiscard]] inline float tb_support(const Box& box,const math::vector3& normal) {
        const float hx=std::max(std::fabs(box.mins.x),std::fabs(box.maxs.x));
        const float hy=std::max(std::fabs(box.mins.y),std::fabs(box.maxs.y));
        return std::fabs(normal.x)*hx+std::fabs(normal.y)*hy;
    }

    // Overlap probe (v2). v1 used ONE 1/32 u sweep into the wall and read only
    // all_solid: it never fired in game. Three full-hull traces through the
    // same Probe::trace path at the current origin:
    //   zero: zero-length (what TestPlayerPosition/CheckStuck use),
    //   in:   1/32 u into the wall,
    //   out:  1/16 u away from the wall - a hull that does not overlap always
    //         moves freely away from the wall it touches.
    // overlap = any all_solid or a blocked outward move. The zero-length hit
    // is logged only until a log shows how the client trace reports it.
    // Raw values (fractions, all_solid, the +0xB7 byte the server's
    // CGameTrace uses as startsolid) go to the [tb v2] telemetry.
    struct tb_overlap_probe {
        bool ran{},overlap{};
        float zero_fraction{-1.f},in_fraction{-1.f},out_fraction{-1.f};
        int zero_solid{-1},in_solid{-1},out_solid{-1};
        int zero_hit{-1};
        int start_byte{-1};              // raw byte +0xB7 of the inward trace (layout unconfirmed on the client)
    };
    template<class Result>
    [[nodiscard]] inline int tb_raw_byte(const Result& result,std::size_t offset) {
        if(offset>=sizeof(Result)) return -1;
        return static_cast<int>(reinterpret_cast<const unsigned char*>(&result)[offset]);
    }
    template<class Probe>
    [[nodiscard]] inline tb_overlap_probe tb_probe_overlap(const Probe& probe,const math::vector3& origin,
        const math::vector3& wall_normal,int* traces=nullptr) {
        tb_overlap_probe out{};
        const auto n=tb_flat(wall_normal);
        if(!tb_finite(origin) || tb_dot(n,n)<.5f) return out;
        out.ran=true;
        const auto zero=probe.trace(origin,origin);
        const auto in=probe.trace(origin,origin-n*.03125f);
        const auto away=probe.trace(origin,origin+n*.0625f);
        if(traces) *traces+=3;
        out.zero_fraction=zero.fraction;out.in_fraction=in.fraction;out.out_fraction=away.fraction;
        out.zero_solid=zero.all_solid ? 1 : 0;out.in_solid=in.all_solid ? 1 : 0;out.out_solid=away.all_solid ? 1 : 0;
        out.zero_hit=zero.hit_entity ? 1 : 0;
        out.start_byte=tb_raw_byte(in,0xB7);
        const bool out_blocked=std::isfinite(away.fraction) && away.fraction<1.e-3f;
        out.overlap=out.zero_solid==1 || out.in_solid==1 || out.out_solid==1 || out_blocked;
        return out;
    }
}
