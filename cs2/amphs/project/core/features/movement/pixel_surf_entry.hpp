#pragma once
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <optional>
#include "pixel_surf_prediction.hpp"
#include "movement_wish_keys.hpp"

namespace features::movement::detail {
    // W/A/S/D encoding (encode_world_wish / encode_coast) and the sent-button
    // edge tracker live in movement_wish_keys.hpp, shared with Edge Bug.

    // ----------------------------------------------------------------- hold
    // Wall hold heading for Pixel mode. Same world wish as find_texture_slide
    // (into the wall, or out of it while slipping, leaning towards the along-
    // wall velocity by 90-turn degrees so v.wish == magic), with fixes for the
    // "weird turns"/legs seen in game:
    //  - the lean side came from the VIEW yaw ("reversed" = velocity > 90 deg
    //    from the camera). Looking near the wall normal with a little outward
    //    drift flipped it: the wish leaned against the motion, v.wish went
    //    negative and a full 47 u/s air add braked the slide (110-176 deg
    //    heading flips in old telemetry). Now it follows the actual tangential
    //    velocity whenever there is some (>= 5 u/s).
    //  - the reference tangent (fallback lean at low tangential speed) is
    //    sticky while it stays within 120 deg of the camera.
    //  - the wish is sent on the W/A/S/D combination nearest the camera
    //    instead of always A/D at the wall tangent (up to 90+ deg of body turn).
    struct pixel_hold_state {
        std::uintptr_t pawn{};
        std::intptr_t command{};
        math::vector3 normal{};
        bool side{}, valid{};
        int key{-1};
    };
    struct pixel_hold_heading {
        float wish_yaw{};           // world wish heading (degrees)
        float forward{}, left{}, yaw_delta{};
        int key{-1};
        bool side{}, side_held{}, lean_fixed{};
    };
    inline constexpr float pixel_hold_side_keep=120.f;

    [[nodiscard]] inline std::optional<pixel_hold_heading> pixel_hold(math::vector3 normal,math::vector3 velocity,
        float view_yaw,float magic,const pixel_hold_state* previous=nullptr) {
        const float length=std::hypot(normal.x,normal.y);
        if(!surf_finite(normal) || !surf_finite(velocity) || !std::isfinite(view_yaw) || length<.1f) return {};
        if(!std::isfinite(magic) || magic<=0.f) magic=27.866333f;
        constexpr float degrees=180.f/std::numbers::pi_v<float>;
        const float yaw=std::remainder(view_yaw,360.f);
        const float speed=std::hypot(velocity.x,velocity.y);
        const bool slipping=velocity.z>=-7.f && velocity.z<=-6.f;
        // Same turn rule as find_texture_slide in the air (slow_turn 10, max 90).
        const float turn=std::min(90.f,speed>=60.f ? std::asin(std::clamp(magic/speed,-1.f,1.f))*degrees : 10.f);
        const float normal_yaw=std::atan2(normal.y,normal.x)*degrees;
        const float first=std::remainder(normal_yaw+90.f,360.f),second=std::remainder(normal_yaw-90.f,360.f);
        pixel_hold_heading out{};
        out.side=std::fabs(std::remainder(second-yaw,360.f))<std::fabs(std::remainder(first-yaw,360.f));
        const bool same_wall=previous && previous->valid
            && (normal.x*previous->normal.x+normal.y*previous->normal.y)>.99f*length;
        if(same_wall && previous->side!=out.side) {
            const float kept=previous->side ? second : first;
            if(std::fabs(std::remainder(kept-yaw,360.f))<=pixel_hold_side_keep) {out.side=previous->side;out.side_held=true;}
        }
        const float base=out.side ? second : first;
        const float base_rad=base/degrees;
        const float along=velocity.x*std::cos(base_rad)+velocity.y*std::sin(base_rad);
        const bool view_reversed=speed>=5.f
            && std::fabs(std::remainder(std::atan2(velocity.y,velocity.x)*degrees-yaw,360.f))>90.f;
        const bool reversed=std::fabs(along)>=5.f ? along<0.f : view_reversed;
        out.lean_fixed=std::fabs(along)>=5.f && reversed!=view_reversed;
        // Reference encoding: heading `target` with A (left=+1) or D (left=-1).
        const float target=std::remainder(base+((slipping^reversed^out.side) ? turn : -turn),360.f);
        const float reference_left=(out.side^slipping) ? -1.f : 1.f;
        out.wish_yaw=std::remainder(target+90.f*reference_left,360.f);
        const auto key=encode_world_wish(out.wish_yaw,yaw,same_wall ? previous->key : -1);
        if(key.index<0) return {};
        out.forward=key.forward;out.left=key.left;out.yaw_delta=key.yaw_delta;out.key=key.index;
        return out;
    }

    // ---------------------------------------------------------------- entry
    // v19 limits. The route is simulated free (no traces) first and then
    // verified with chunked sweeps, so a 64-command horizon costs about the
    // same traces as the old 32-command per-tick sweep.
    inline constexpr int pixel_entry_trace_limit=256;
    inline constexpr int pixel_entry_horizon=64;
    inline constexpr float pixel_entry_scan=16.f;          // probe, any direction
    inline constexpr float pixel_entry_reach=128.f;        // probe along the current motion
    inline constexpr float pixel_entry_target_reach=256.f; // cached surf spot, plane distance
    inline constexpr float pixel_entry_min_vz=-800.f;
    inline constexpr float pixel_entry_max_vz=350.f;        // includes the jump impulse (301.99)
    inline constexpr int pixel_entry_max_walls=16;
    inline constexpr int pixel_entry_routed_walls=4;        // ranked walls routed per command
    inline constexpr int pixel_entry_chunk=4;               // free-flight commands per verifying sweep
    inline constexpr int pixel_entry_slow_keep=40;          // keep route slower than this: try turning first
    // v21 Pixel entry (hold mode): the route's goal is the hold controller's
    // engagement state, not a natural pixel. 2.5 u off the face is inside the
    // cardinal 5-unit scan for any wall yaw (5*cos45 = 3.5). Budget: ranking
    // is trace free; at most 3 walls are verified, 64 traces / 0.3 ms.
    inline constexpr float pixel_hold_gap=2.5f;
    inline constexpr float pixel_arrive_max_vz=64.f;
    inline constexpr float pixel_below_check=8.f;
    inline constexpr int pixel_entry_v21_traces=64;
    inline constexpr int pixel_entry_v21_walls=3;
    inline constexpr int pixel_entry_v21_chunk=6;
    // Wall-clock cap (create-move thread only). Not constexpr: the unoptimized
    // fixture build sets it to 0 so its results do not depend on machine load.
    inline constexpr int pixel_entry_edge_faces=12;
    // v22 Pixel entry ("apex" mode). In-game v21 telemetry: every hold that
    // reached the hover (slip ticks, vz -6.2) STARTED RISING (vz 286 after a
    // jump next to the wall); none that started falling ever slipped, and the
    // entry handed the player over 2.5 u off the face falling at -300/-400 u/s
    // (holds of 4-7 ticks). The hold's magic wish adds ~0.07 u/s, so it never
    // closes a gap by itself and cannot bring vz back up: the pixel has to be
    // touched BEFORE the apex. The route therefore ends in contact (not in the
    // hold range), at least pixel_apex_lead_ticks commands before the apex,
    // with the inward speed bled to ~pixel_contact_max_in, the face present at
    // the apex height and pixel_contact_below units under the contact.
    inline constexpr int pixel_apex_lead_ticks=2;
    inline constexpr float pixel_contact_max_in=10.f;
    inline constexpr float pixel_contact_in_tolerance=6.f;
    inline constexpr float pixel_contact_below=32.f;
    // Handover: inside the hold scan but not touching yet (and still rising),
    // the entry keeps driving until the hull touches the face (the hold does
    // not brake: handing over earlier lets the inward speed hit the face).
    inline constexpr float pixel_contact_gap=.03125f;
    inline constexpr int pixel_entry_v22_traces=64;
    inline constexpr int pixel_entry_v22_walls=4;
    inline constexpr int pixel_entry_v22_chunk=8;
    inline constexpr int pixel_entry_face_targets=24;   // raw scanner faces (edge-free source)
    // v23: in-game v21/v22 telemetry - every hold that reached the hover
    // started at vz 286.766 (the jump command itself, already touching); a
    // v22 entry contact at vz ~122 held 27 commands without a single slip.
    // Mid-air entries therefore only steer when the predicted contact is
    // still high in the rise (vz >= this); otherwise `entry-low-vz` and the
    // input is not touched. The ground "wall jump assist" is the main path.
    // Not constexpr: the v18-v22 entry-mechanics fixtures set it to 0 (the
    // contact-before-apex rule alone); production and the v23 fixtures use 200.
    inline float pixel_entry_min_contact_vz=200.f;
    // Wall-clock cap (create-move thread only). Not constexpr: the unoptimized
    // fixture build sets it to 0 so its results do not depend on machine load.
    inline float pixel_entry_deadline_us=300.f;

    // v22: why a search found no route (telemetry; one per search).
    enum class pixel_entry_fail : std::uint8_t {
        none, no_wall, filtered, out_of_reach, past_apex, late_apex, blocked, lands,
        short_below, short_above, hidden, brake, budget, low_vz, count };
    inline constexpr std::array<const char*,static_cast<int>(pixel_entry_fail::count)> pixel_entry_fail_names{
        "none","no_wall","filtered","reach","past_apex","late","blocked","lands","below","above","hidden","brake","budget","low_vz"};

    struct pixel_entry {
        float forward{},left{},distance{};
        math::vector3 normal{};
        int ticks{};                // predicted command of wall contact
        float yaw_delta{};          // command yaw rotation carrying the wish
        int encoding{-1};           // W/A/S/D combination index, -1 = keys released
        bool coasting{};            // keys held inside the no-accel cone
        math::vector3 wish{};       // world wish of this command (zero = no accel)
        math::vector3 contact{};    // predicted hull origin at contact
        float plane{};              // dot(origin,normal) of the contact plane
        float tangent_gain{};       // predicted along-wall speed change until contact
        int candidates{};           // reachable walls ranked this command
        int horizon{};              // commands searched
        bool turning{};             // route strafes the velocity round toward the wall
        bool from_spot{};           // target came from the surf-spot scanner cache
        bool from_edge{};           // target was the side face of an Edge Bug world edge
        bool arrival{};             // v21 hold mode: route ends inside the hold range (no contact)
        bool from_face{};           // v22: raw scanner face (no Edge Bug world edges)
        bool cached{};              // v22: the route cached last command was re-verified
        float contact_vz{};         // v22: predicted vz at contact (> 0: before the apex)
        float contact_in{};         // v22: predicted inward speed at contact (before the clip)
    };
    // Lock on the wall planned last command, so two equally near faces (a
    // corner) do not alternate and swing the heading every tick.
    struct pixel_entry_lock {
        std::uintptr_t pawn{};
        std::intptr_t command{};
        math::vector3 normal{};
        float plane{};
        int encoding{-1};
        bool valid{};
        math::vector3 wish{};       // last emitted accelerating wish (heading continuity)
    };
    // Extra candidate wall (surf-spot scanner): horizontal outward normal, the
    // hull-origin contact plane dot(origin,normal), and a point on that face.
    struct pixel_entry_target {
        math::vector3 normal{};
        float plane{};
        math::vector3 anchor{};
        bool edge{};                // side face of a world edge (else a surf spot)
        bool face{};                // v22: raw scanner wall hit (no air/below proof)
    };
    // v22: search state carried across commands (caller-owned plain values,
    // reset by the caller on a pawn change or a command gap). The chosen route
    // is re-verified first (one aim) instead of re-ranking and re-routing every
    // wall; a wall cut by the budget resumes at the aim where it stopped.
    struct pixel_entry_cache {
        bool valid{};
        math::vector3 normal{};
        float plane{};
        std::intptr_t contact_command{};   // command in which the contact happens
        float fraction{.5f};
        bool turning{};
        bool resume{};
        math::vector3 resume_normal{};
        float resume_plane{};
        int resume_aim{};
    };
    // Amortization: walls whose route failed are skipped for a few commands
    // (the scanner keeps offering them; re-routing each command would burn
    // the whole trace budget on the same miss). Plain values, caller-owned,
    // aged once per command by the caller.
    struct pixel_entry_memory {
        struct entry { math::vector3 normal{}; float plane{}; int ttl{}; };
        std::array<entry,8> failed{};
        int next{};
        void age() { for(auto& e:failed) if(e.ttl>0) --e.ttl; }
        [[nodiscard]] bool blocked(math::vector3 n,float plane) const {
            for(const auto& e:failed)
                if(e.ttl>0 && surf_dot(e.normal,n)>.99f && std::fabs(e.plane-plane)<2.f) return true;
            return false;
        }
        void fail(math::vector3 n,float plane,int ttl=6) {
            failed[static_cast<std::size_t>(next)]={n,plane,ttl};
            next=(next+1)%static_cast<int>(failed.size());
        }
    };
    // v21 (Pixel): what one search did, for telemetry and the budget rule.
    struct pixel_entry_stats {
        int candidates{};           // walls ranked reachable (trace free)
        int routed{};               // walls verified with traces
        int traces{};
        bool exhausted{};           // trace cap or deadline cut the search
        pixel_entry_fail fail{};    // v22: dominant reason when no route was found
        int filtered{};             // v22: far faces dropped by the heading/camera rule
        bool cached{};              // v22: answered by re-verifying the cached route
    };
    struct pixel_entry_options {
        bool speed_gain{};
        const pixel_entry_lock* lock{};
        const pixel_entry_target* targets{};
        int target_count{};
        int horizon{pixel_entry_horizon};
        pixel_entry_memory* memory{};
        // ---- v21 Pixel "hold" mode (defaults = the v19 contact route, Texture).
        // hold_gap > 0: the route succeeds when the hull is within hold_gap
        // units of the face (the hold controller's engagement state: its
        // cardinal 5-unit scan sees the face), falling or near the apex
        // (vz <= arrive_max_vz) with the face continuing below (below_check)
        // and no standable floor - not when it clips into the face.
        float hold_gap{};
        float arrive_max_vz{pixel_entry_max_vz};
        float below_check{};        // > 0: same face must also be seen this far below the arrival
        int trace_limit{pixel_entry_trace_limit};
        int routed_walls{pixel_entry_routed_walls};
        int chunk{pixel_entry_chunk};
        float deadline_us{};        // > 0: wall-clock cap of the whole search
        pixel_entry_stats* stats{};
        // ---- v22 Pixel "apex" mode: contact route (no hold gap) that touches
        // the face >= pixel_apex_lead_ticks before the apex with the inward
        // speed bled to pixel_contact_max_in, face above (apex) and below
        // (below_check). Ignores hold_gap/arrive_max_vz.
        bool apex{};
        // v23 (apex mode): the contact must happen with vz >= this (0 = only
        // the pixel_apex_lead_ticks rule). Reachable only lower in the rise
        // -> pixel_entry_fail::low_vz instead of late_apex.
        float min_contact_vz{};
        pixel_entry_cache* cache{};
        std::intptr_t command{};
    };

    // Earliest command the plane can be crossed holding a plain inward wish
    // (tangential speed kept): inward speed rises to the air cap and stays.
    [[nodiscard]] inline int entry_keep_estimate(float inward,float gap,float accel_tick,float cap,int horizon) {
        constexpr float dt=1.f/64.f;
        float covered=0.f;
        for(int tick=1;tick<=horizon;++tick) {
            inward=std::max(inward,std::min(inward+accel_tick,cap));
            covered+=inward*dt;
            if(covered>=gap) return tick;
        }
        return 0;
    }
    // Earliest command when the velocity itself is turned toward the wall
    // (air strafing): every command takes the heading whose capped add
    // leaves the most inward speed. A wish nearly perpendicular to a fast
    // velocity adds the full step, so inward speed is NOT limited to the 30
    // u/s cap - this is how players reach walls they are not falling at.
    [[nodiscard]] inline int entry_turn_estimate(math::vector3 velocity,math::vector3 normal,float gap,
        float accel_tick,float cap,int horizon) {
        constexpr float dt=1.f/64.f;
        constexpr int count=32;
        const float step=2.f*std::numbers::pi_v<float>/count;
        const float cs=std::cos(step),sn=std::sin(step);
        math::vector3 v{velocity.x,velocity.y,0.f};
        float covered=0.f;
        for(int tick=1;tick<=horizon;++tick) {
            math::vector3 best=v;
            float best_in=-surf_dot(v,normal);
            float wx=1.f,wy=0.f;
            for(int i=0;i<count;++i) {
                const float add=cap-(v.x*wx+v.y*wy);
                if(add>0.f) {
                    const float gain=std::min(add,accel_tick);
                    const math::vector3 r{v.x+wx*gain,v.y+wy*gain,0.f};
                    const float in=-surf_dot(r,normal);
                    if(in>best_in) {best_in=in;best=r;}
                }
                const float nx=wx*cs-wy*sn;wy=wx*sn+wy*cs;wx=nx;
            }
            v=best;
            covered+=best_in*dt;
            if(covered>=gap) return tick;
        }
        return 0;
    }

    // Approach a surfable wall like the edge-bug approach: plan the contact
    // time first, then every simulated command picks the full-strength
    // heading (32 coarse + fine refinement) whose air-accel result best
    // matches the inward speed needed to reach the hull boundary at a fraction
    // of that contact tick. Each command replans from the live state; only
    // command 1 is emitted.
    //
    // v19 (more catches, lust.rip benchmark):
    //  - candidates: the 16-unit probe ring, a probe up to 128 units along the
    //    motion, and the surf-spot scanner cache (walls up to 256 units).
    //    Ranked by the earliest reachable contact (trace free), routed best first.
    //  - two strategies: "keep" (only the normal component, along-wall speed
    //    kept or gained - the v18 route) and "turn" (strafe the velocity round
    //    toward the wall; the cap no longer limits inward speed to 30 u/s).
    //  - 64-command horizon: the route is integrated free, then verified with
    //    one sweep per 4 commands; only the last commands before contact are
    //    simulated with exact clipping (same face, support, 5-unit hold scan).
    // The live hold (find_texture_slide) still takes over inside its 5-unit scan.
    //
    // v21 (Pixel, options.hold_gap > 0): the goal is the HOLD controller's
    // engagement state - hull hold_gap units off the face, its cardinal scan
    // seeing the same face, falling/near apex, face continuing below, no
    // standable floor. The far route is verified with sweeps every `chunk`
    // commands (no per-chunk support trace), under a trace cap and deadline.
    //
    // v22 (Pixel, options.apex): see pixel_apex_lead_ticks. Contact route that
    // touches the face before the apex with the inward speed bled off (brake
    // profile in the controller), face above/below checked once per wall from
    // the free-flight crossing, trace-free rejections (vz/inward at crossing)
    // before any sweep, route cached across commands, failure reason tallied.
    template<class Probe>
    std::optional<pixel_entry> find_pixel_entry(const Probe& probe,math::vector3 origin,
        math::vector3 velocity,float yaw,const surf_physics& physics,int* trace_count=nullptr,
        const pixel_entry_options& options={})
    {
        if(options.stats) *options.stats={};
        // Rising is allowed: the hold already runs while rising, and the
        // route sweep handles ceilings/landings like any other collision.
        if(!surf_finite(origin) || !surf_finite(velocity) || velocity.z>pixel_entry_max_vz
            || velocity.z<pixel_entry_min_vz
            || !std::isfinite(yaw) || !std::isfinite(physics.gravity) || physics.gravity<=0.f
            || !std::isfinite(physics.acceleration) || physics.acceleration<=0.f
            || !std::isfinite(physics.max_speed) || physics.max_speed<=0.f || physics.max_speed>1000.f
            || !std::isfinite(physics.air_wish) || physics.air_wish<=0.f
            || !std::isfinite(physics.friction) || physics.friction<=0.f
            || !std::isfinite(physics.standable) || physics.standable<=0.f || physics.standable>1.f) return {};
        using hit_type=decltype(probe.trace(origin,origin));
        constexpr float dt=1.f/64.f;
        constexpr float degrees=180.f/std::numbers::pi_v<float>;
        const bool apex=options.apex;
        int horizon=std::clamp(options.horizon,1,pixel_entry_horizon);
        // v22 failure tally (dominant reason reported when nothing routes).
        std::array<int,static_cast<int>(pixel_entry_fail::count)> fails{};
        const auto tally=[&](pixel_entry_fail f) {++fails[static_cast<int>(f)];};
        bool succeeded=false;
        int used=0;
        const int trace_limit=std::clamp(options.trace_limit,1,pixel_entry_trace_limit);
        const int chunk=std::clamp(options.chunk,1,16);
        const bool hold_mode=!apex && std::isfinite(options.hold_gap) && options.hold_gap>0.f;
        const float hold_gap=hold_mode ? std::min(options.hold_gap,4.f) : 0.f;
        const auto started=std::chrono::steady_clock::now();
        bool late=false;
        // Out of budget: trace cap or (in game) the wall-clock deadline.
        const auto spent=[&]() -> bool {
            if(used>=trace_limit) return true;
            if(options.deadline_us>0.f && !late)
                late=std::chrono::duration<float,std::micro>(std::chrono::steady_clock::now()-started).count()>options.deadline_us;
            return late;
        };
        struct stats_out {
            pixel_entry_stats* s;const int& used;const bool& late;int limit;
            const std::array<int,static_cast<int>(pixel_entry_fail::count)>& fails;const bool& ok;
            ~stats_out(){
                if(!s) return;
                s->traces=used;s->exhausted=s->exhausted || used>=limit || late;
                if(ok) {s->fail=pixel_entry_fail::none;return;}
                int best=0;
                for(int i=1;i<static_cast<int>(fails.size());++i) if(fails[i]>fails[best]) best=i;
                s->fail=fails[best]>0 ? static_cast<pixel_entry_fail>(best) : pixel_entry_fail::no_wall;
                // A cut search is a budget miss whatever the partial tally says.
                if(s->exhausted && s->fail!=pixel_entry_fail::past_apex && s->fail!=pixel_entry_fail::low_vz) s->fail=pixel_entry_fail::budget;
            }
        } stats_copy{options.stats,used,late,trace_limit,fails,succeeded};
        // v22 apex window: commands whose end vz stays >= min_vz (contact at
        // least pixel_apex_lead_ticks before the apex). Nothing to plan when
        // the apex has passed: no hold started falling ever reached the hover.
        const float gravity_tick=physics.gravity*dt;
        const float lead_vz=apex ? static_cast<float>(pixel_apex_lead_ticks)*gravity_tick : -1.e9f;
        const bool high_contact=apex && std::isfinite(options.min_contact_vz) && options.min_contact_vz>lead_vz;
        const float min_vz=high_contact ? options.min_contact_vz : lead_vz;
        // v23: too late in the rise for the hover is its own reason.
        const auto late_fail=high_contact ? pixel_entry_fail::low_vz : pixel_entry_fail::late_apex;
        int window=horizon;
        if(apex) {
            if(std::floor((velocity.z-lead_vz)/gravity_tick)<1.f) {tally(pixel_entry_fail::past_apex);return {};}
            window=static_cast<int>(std::floor((velocity.z-min_vz)/gravity_tick));
            if(window<1) {tally(pixel_entry_fail::low_vz);return {};}
            horizon=std::min(horizon,window);
        }
        const auto trace=[&](auto a,auto b)->std::optional<hit_type> {
            if(spent()) return {};
            ++used;if(trace_count) ++*trace_count;
            const auto hit=probe.trace(a,b);
            if(hit.all_solid || !std::isfinite(hit.fraction) || hit.fraction<0.f || hit.fraction>1.f
                || (hit.fraction<1.f && !surf_finite(hit.normal))) return {};
            return hit;
        };
        constexpr std::array<math::vector3,8> directions{{
            {1,0,0},{0,1,0},{-1,0,0},{0,-1,0},
            {.70710678f,.70710678f,0},{-.70710678f,.70710678f,0},
            {.70710678f,-.70710678f,0},{-.70710678f,-.70710678f,0}}};
        const float accel_tick=physics.acceleration*physics.max_speed*physics.friction*dt;
        const float cap=std::min(physics.max_speed,physics.air_wish);
        const float flat_speed=std::hypot(velocity.x,velocity.y);
        const math::vector3 view_dir{std::cos(yaw/degrees),std::sin(yaw/degrees),0.f};
        const math::vector3 heading=flat_speed>30.f
            ? math::vector3{velocity.x/flat_speed,velocity.y/flat_speed,0.f} : view_dir;

        // ---- candidate walls
        struct wall_type {
            math::vector3 normal{},anchor{};
            float plane{},gap{},score{};
            int keep{},turn{};
            bool spot{},locked{},edge{},face{},cached{},resume{};
        };
        std::array<wall_type,pixel_entry_max_walls> walls{};
        int wall_count=0;
        int filtered=0;
        const auto add_wall=[&](math::vector3 n,float plane,math::vector3 anchor,bool spot,bool edge=false,bool face=false) {
            // Hold mode: the route ends hold_gap units off the face.
            const float gap=surf_dot(origin,n)-plane-hold_gap;
            if(!std::isfinite(gap) || gap<=0.f) return;
            // Leaving the wall on purpose (> 30 u/s away): not a surf entry.
            if(-surf_dot(velocity,n)<-30.f) return;
            // Far faces only ahead of the motion or the camera: never yank the
            // player sideways to a wall it is not heading for. v22 (apex):
            // wider - side walls reachable by strafing count too (the reach
            // rank below still has to find a route before the apex).
            const float ahead=apex ? 0.f : .2f,looked=apex ? .25f : .5f;
            if(gap>pixel_entry_scan && -surf_dot(heading,n)<ahead && -surf_dot(view_dir,n)<looked) {++filtered;return;}
            for(int i=0;i<wall_count;++i) {
                auto& other=walls[i];
                if(surf_dot(other.normal,n)>.99f && std::fabs(other.plane-plane)<2.f) {
                    other.spot=other.spot && spot;
                    other.edge=other.edge && edge;
                    other.face=other.face && face;
                    return;
                }
            }
            if(wall_count>=pixel_entry_max_walls) return;
            const bool locked=options.lock && options.lock->valid && surf_dot(n,options.lock->normal)>.99f
                && std::fabs(plane-options.lock->plane)<2.f;
            walls[wall_count++]={n,anchor,plane,gap,0.f,0,0,spot,locked,edge,face};
        };
        const auto consider=[&](math::vector3 direction,float range) -> bool {
            const auto hit=trace(origin,origin+direction*range);
            if(!hit) return false;
            if(hit->fraction>=1.f || std::fabs(hit->normal.z)>.05f) return true;
            const float length=std::hypot(hit->normal.x,hit->normal.y);
            if(length<.95f || length>1.05f) return true;
            const math::vector3 n{hit->normal.x/length,hit->normal.y/length,0.f};
            const float g=-surf_dot(direction*(hit->fraction*range),n);
            if(g<=0.f) return true;
            add_wall(n,surf_dot(origin,n)-g,origin+direction*(hit->fraction*range),false);
            return true;
        };
        // v22: the cached route's wall first (it may lie beyond the probes).
        auto* cache=apex ? options.cache : nullptr;
        if(cache && cache->valid && surf_finite(cache->normal) && std::isfinite(cache->plane))
            add_wall(cache->normal,cache->plane,surf_sub(origin,cache->normal*(surf_dot(origin,cache->normal)-cache->plane)),false);
        for(const auto direction:directions) if(!consider(direction,pixel_entry_scan)) {tally(pixel_entry_fail::blocked);return {};}
        if(flat_speed>30.f) {
            const float reach=std::clamp(flat_speed*(48.f/64.f),pixel_entry_scan,pixel_entry_reach);
            if(!consider(heading,reach)) {tally(pixel_entry_fail::blocked);return {};}
        }
        if(options.targets) {
            for(int i=0;i<std::clamp(options.target_count,0,64);++i) {
                const auto& t=options.targets[i];
                if(!surf_finite(t.normal) || !surf_finite(t.anchor) || !std::isfinite(t.plane)
                    || std::fabs(t.normal.z)>.05f) continue;
                const float length=std::hypot(t.normal.x,t.normal.y);
                if(length<.95f || length>1.05f) continue;
                const math::vector3 n{t.normal.x/length,t.normal.y/length,0.f};
                const float plane=t.plane/length;
                const float gap=surf_dot(origin,n)-plane;
                if(gap>pixel_entry_target_reach || std::fabs(t.anchor.z-origin.z)>160.f
                    || std::hypot(t.anchor.x-origin.x,t.anchor.y-origin.y)>pixel_entry_target_reach*1.5f) continue;
                add_wall(n,plane,t.anchor,true,t.edge,t.face);
            }
        }
        if(options.stats) options.stats->filtered=filtered;
        // ---- rank by earliest reachable contact (no traces)
        int reachable=0;
        for(int i=0;i<wall_count;++i) {
            auto& w=walls[i];
            if(cache && cache->valid && surf_dot(w.normal,cache->normal)>.99f && std::fabs(w.plane-cache->plane)<2.f) w.cached=true;
            if(cache && cache->resume && surf_dot(w.normal,cache->resume_normal)>.99f && std::fabs(w.plane-cache->resume_plane)<2.f) w.resume=true;
            // v22 apex: estimate over the full horizon, then tell "never"
            // (out of reach) from "only after the apex" (late).
            const int estimate_horizon=apex ? pixel_entry_horizon : horizon;
            w.keep=entry_keep_estimate(-surf_dot(velocity,w.normal),w.gap,accel_tick,cap,estimate_horizon);
            if(!w.keep || w.keep>6) w.turn=entry_turn_estimate(velocity,w.normal,w.gap,accel_tick,cap,estimate_horizon);
            bool any=w.keep || w.turn;
            if(apex) {
                if(w.keep>window) w.keep=0;
                if(w.turn>window) w.turn=0;
            }
            const int best=w.keep && (!w.turn || w.keep<=w.turn+2) ? w.keep : w.turn;
            if(!best) {
                w.score=1.e9f;
                if(apex) tally(any ? late_fail : pixel_entry_fail::out_of_reach);
                continue;
            }
            ++reachable;
            w.score=static_cast<float>(best)+(1.f+surf_dot(heading,w.normal))*4.f;
            if(w.spot) {
                // The cached point proves the face only near it.
                const math::vector3 tangent{-w.normal.y,w.normal.x,0.f};
                const auto predicted=origin+math::vector3{velocity.x,velocity.y,0.f}*(static_cast<float>(best)*dt);
                const float off=std::fabs(surf_dot(surf_sub(predicted,w.anchor),tangent));
                w.score+=std::max(0.f,off-48.f)/16.f;
            }
            if(w.locked) w.score-=1000.f;
            if(w.resume) w.score-=1500.f;
            if(w.cached) w.score-=2000.f;
        }
        if(options.stats) options.stats->candidates=reachable;
        if(!reachable) {
            if(!wall_count) tally(filtered ? pixel_entry_fail::filtered : pixel_entry_fail::no_wall);
            else if(!apex) tally(pixel_entry_fail::out_of_reach);
            if(cache) cache->valid=false;
            return {};
        }
        std::sort(walls.begin(),walls.begin()+wall_count,[](const wall_type& a,const wall_type& b){return a.score<b.score;});

        const auto accelerate=[&](math::vector3& vel,math::vector3 wish) {
            const float add=cap-(vel.x*wish.x+vel.y*wish.y);
            if(add<=0.f) return;
            const float gain=std::min(add,accel_tick);
            vel.x+=wish.x*gain;vel.y+=wish.y*gain;
        };
        // v22 apex brake profile: largest inward speed at distance d from the
        // contact plane from which the remaining commands can still bleed it
        // to pixel_contact_max_in (half the air add per command as decel: a
        // wish across the velocity takes ~30 u/s of normal speed per command
        // without braking the slide; the band search in steer finds it - and
        // the last approach command leaves the hull inside one contact step).
        const float max_in=pixel_contact_max_in;
        const float brake_decel=accel_tick*.5f/dt;
        const auto brake_cap=[&](float d) {
            const float last=max_in*dt;
            if(d<=last) return max_in;
            return std::max(max_in,std::min(std::sqrt(max_in*max_in+2.f*brake_decel*(d-last)),(d-.5f*last)/dt));
        };
        constexpr float margin=.0625f; // cross the boundary: contact, not a near miss
        std::array<math::vector3,32> coarse_dirs{};
        for(int i=0;i<32;++i) {
            const float angle=static_cast<float>(i)*(std::numbers::pi_v<float>/16.f);
            coarse_dirs[i]={std::cos(angle),std::sin(angle),0.f};
        }
        struct aim {int tick;float fraction;};
        int routed=0;
        const int routed_limit=std::clamp(options.routed_walls,1,pixel_entry_max_walls);
        const int overrun=apex ? 8 : 4;   // the brake can delay the crossing
        // "Keep" never brakes the slide by more than this. v22 apex: bleeding
        // the inward speed before contact costs a little along-wall speed.
        const float slide_keep=apex ? 20.f : 5.f;
        for(int index=0;index<wall_count && routed<routed_limit && !spent();++index) {
            const auto& w=walls[index];
            if(w.score>=1.e8f) break;
            if(!w.locked && !w.cached && options.memory && options.memory->blocked(w.normal,w.plane)) continue;
            ++routed;
            if(options.stats) options.stats->routed=routed;
            const auto normal=w.normal;
            // Contact plane (lock/telemetry) and the plane the route must cross:
            // hold mode stops hold_gap units before the face.
            const float contact_plane=w.plane;
            const float plane=w.plane+hold_gap;
            const math::vector3 tangent{-normal.y,normal.x,0};
            const float along=surf_dot(velocity,tangent);
            float lean=along>=0.f ? 1.f : -1.f;
            if(std::fabs(along)<5.f) lean=surf_dot(view_dir,tangent)>=0.f ? 1.f : -1.f;
            // Controller: full-strength heading whose air-accel result best
            // matches the inward speed needed for the remaining time.
            const auto steer=[&](math::vector3 at,math::vector3 vel,int tick,float crossing,bool turning) {
                const float remaining=std::max(dt*.125f,crossing-static_cast<float>(tick-1)*dt);
                const float to_wall=surf_dot(at,normal)-plane;
                float desired_in=(to_wall+margin)/remaining;
                if(apex) desired_in=std::min(desired_in,brake_cap(to_wall));
                const float now_along=surf_dot(vel,tangent);
                const float desired_along=(!turning && options.speed_gain) ? now_along+lean*cap : now_along;
                const float weight=turning ? .0005f : options.speed_gain ? .002f : .01f;
                const math::vector3 flat{vel.x,vel.y,0.f};
                const auto cost=[&](math::vector3 result) {
                    const float n_err=-desired_in-surf_dot(result,normal);
                    const float t_err=desired_along-surf_dot(result,tangent);
                    return n_err*n_err+weight*t_err*t_err;
                };
                float best=cost(flat);
                math::vector3 wish{};
                // Heading continuity for the emitted command only: among nearly
                // equal results prefer the heading sent last tick (no yaw hop).
                const bool continuity=tick==1 && options.lock && options.lock->valid
                    && surf_dot(options.lock->wish,options.lock->wish)>.5f;
                const auto consider_result=[&](math::vector3 direction,float error) {
                    if(continuity) error+=.5f*(1.f-surf_dot(direction,options.lock->wish));
                    if(error+.0001f<best) {best=error;wish=direction;}
                };
                constexpr float step=std::numbers::pi_v<float>/16.f;
                // The cost has several basins (the add cap makes gain depend
                // steeply on the angle to the velocity): refine around the
                // best coarse headings (three for the emitted command).
                std::array<float,32> coarse{};
                for(int i=0;i<32;++i) {
                    auto result=flat;accelerate(result,coarse_dirs[i]);
                    coarse[i]=cost(result);
                    consider_result(coarse_dirs[i],coarse[i]);
                }
                std::array<int,3> seeds{-1,-1,-1};
                for(int i=0;i<32;++i) for(auto& seed:seeds) {
                    if(seed<0 || coarse[i]<coarse[seed]) {
                        for(auto* later=&seeds.back();later!=&seed;--later) *later=*(later-1);
                        seed=i;break;
                    }
                }
                const int seed_count=tick==1 ? 3 : 1;
                for(int s=0;s<seed_count;++s) {
                    const int seed=seeds[s];
                    if(seed<0) continue;
                    float local=static_cast<float>(seed)*step,local_best=coarse[seed];
                    const auto refine=[&](float center,float width,int count) {
                        for(int i=-count;i<=count;++i) {
                            const float angle=center+static_cast<float>(i)*width;
                            const math::vector3 direction{std::cos(angle),std::sin(angle),0.f};
                            auto result=flat;accelerate(result,direction);
                            const float error=cost(result);
                            if(error<local_best) {local_best=error;local=angle;}
                            consider_result(direction,error);
                        }
                    };
                    // Only the emitted command needs the fine angle; later ones
                    // are replanned every command (CPU: ~40 evaluations each).
                    refine(local,step/16.f,tick==1 ? 16 : 4);
                    if(tick==1) refine(local,step/128.f,8);
                }
                // v22 apex: small changes of the normal speed (the brake) live
                // in a thin band just past the no-add cone (v.wish slightly
                // below the cap: the add is small, mostly across the velocity).
                // The coarse grid misses it at high speed; sample it directly
                // (only while the plan has to brake).
                if(apex && desired_in<-surf_dot(flat,normal)-1.f) {
                    const float speed=std::hypot(flat.x,flat.y);
                    if(speed>cap+1.f) {
                        const float heading_angle=std::atan2(flat.y,flat.x);
                        const float edge=std::acos(std::clamp(cap/speed,-1.f,1.f));
                        // 0.5 deg steps near the cone edge (tiny adds), then 2 deg
                        // steps out to ~36 deg past it (adds up to the cap).
                        for(const float side:{-1.f,1.f}) for(int i=0;i<=27;++i) {
                            const float past=i<=12 ? static_cast<float>(i)*.5f : 6.f+static_cast<float>(i-12)*2.f;
                            const float angle=heading_angle+side*(edge+past/degrees);
                            const math::vector3 direction{std::cos(angle),std::sin(angle),0.f};
                            auto result=flat;accelerate(result,direction);
                            consider_result(direction,cost(result));
                        }
                    }
                }
                return wish;
            };
            // Free flight (no traces) until the plane is crossed.
            struct free_path {
                int crossing{};
                math::vector3 cross_at{},cross_vel{};
                std::array<math::vector3,pixel_entry_horizon+1> at{},vel{};
            };
            free_path path{};
            const auto fly=[&](int contact_tick,float fraction,bool turning) -> pixel_entry_fail {
                const float crossing=(static_cast<float>(contact_tick-1)+fraction)*dt;
                auto at=origin,vel=velocity;
                path.at[0]=at;path.vel[0]=vel;
                for(int tick=1;tick<=std::min(horizon,contact_tick+overrun);++tick) {
                    const auto wish=steer(at,vel,tick,crossing,turning);
                    vel.z-=physics.gravity*dt*.5f;
                    if(surf_dot(wish,wish)>.5f) accelerate(vel,wish);
                    if(!turning && (surf_dot(vel,tangent)-along)*lean<-slide_keep) return pixel_entry_fail::out_of_reach; // never brake the slide
                    const auto next=at+vel*dt;
                    const float before=surf_dot(at,normal)-plane,after=surf_dot(next,normal)-plane;
                    if(after<=0.f) {
                        path.crossing=tick;
                        const float t=before>0.f && before-after>1.e-6f ? before/(before-after) : 0.f;
                        path.cross_at=at+vel*(dt*t);path.cross_vel=vel;
                        if(apex) {
                            // Trace-free rejections first: too late for the
                            // apex, or too fast into the face to bleed.
                            if(vel.z-physics.gravity*dt*.5f<min_vz) return late_fail;
                            if(-surf_dot(vel,normal)>max_in+pixel_contact_in_tolerance) return pixel_entry_fail::brake;
                        }
                        return pixel_entry_fail::none;
                    }
                    vel.z-=physics.gravity*dt*.5f;
                    at=next;path.at[tick]=at;path.vel[tick]=vel;
                }
                return apex && horizon<pixel_entry_horizon ? late_fail : pixel_entry_fail::out_of_reach;
            };
            // v22 apex: the face must be there at the apex height (the hover)
            // and below_check (default pixel_contact_below) under the contact
            // (the slip descends), seen by the hold's own hull. Once per wall,
            // from the first crossing (0 = not checked, 1 = ok, 2 = failed).
            int faces_state=0;
            pixel_entry_fail faces_fail{};
            const auto check_faces=[&]() -> pixel_entry_fail {
                if(faces_state==1) return pixel_entry_fail::none;
                if(faces_state==2) return faces_fail;
                const float vz=path.cross_vel.z;
                const float rise=vz>0.f ? vz*vz/(2.f*physics.gravity) : 0.f;
                const auto face_at=[&](float dz) -> int {
                    const auto from=path.cross_at+normal*1.f+math::vector3{0,0,dz};
                    const auto hit=trace(from,from+normal*(-3.f));
                    if(!hit) return spent() ? -1 : 0;
                    return hit->fraction<1.f && surf_dot(hit->normal,normal)>.99f ? 1 : 0;
                };
                const int above=face_at(rise);
                if(above<0) return pixel_entry_fail::budget;
                if(!above) {faces_state=2;return faces_fail=pixel_entry_fail::short_above;}
                const float below_depth=options.below_check>0.f && std::isfinite(options.below_check)
                    ? std::min(options.below_check,64.f) : pixel_contact_below;
                const int below=face_at(-below_depth);
                if(below<0) return pixel_entry_fail::budget;
                if(!below) {faces_state=2;return faces_fail=pixel_entry_fail::short_below;}
                faces_state=1;
                return pixel_entry_fail::none;
            };
            pixel_entry_fail route_fail{};
            // Verify the free part, then simulate the last commands exactly.
            const auto route=[&](int contact_tick,float fraction,bool turning) -> std::optional<pixel_entry> {
                const auto fail=[&](pixel_entry_fail f) -> std::optional<pixel_entry> {route_fail=spent() ? pixel_entry_fail::budget : f;return {};};
                const auto sweep_fail=[&](const std::optional<hit_type>& hit) {
                    return hit && hit->fraction<1.f && hit->normal.z>=physics.standable ? pixel_entry_fail::lands : pixel_entry_fail::blocked;
                };
                const float crossing=(static_cast<float>(contact_tick-1)+fraction)*dt;
                const int start=std::max(0,path.crossing-3);
                for(int a=0;a<start;) {
                    const int b=std::min(a+chunk,start);
                    const auto hit=trace(path.at[a],path.at[b]);
                    if(!hit || hit->fraction<1.f) return fail(sweep_fail(hit));
                    // Hold/apex mode: a floor on the way is already a hit of
                    // the sweep; standable support is checked once, at arrival.
                    if(!hold_mode && !apex) {
                        const auto support=trace(path.at[b],path.at[b]+math::vector3{0,0,-2});
                        if(!support || (support->fraction<1.f && support->normal.z>=physics.standable)) return fail(pixel_entry_fail::lands);
                    }
                    a=b;
                }
                math::vector3 first_wish{};
                auto at=path.at[start],vel=path.vel[start];
                for(int tick=start+1;tick<=std::min(horizon,contact_tick+overrun);++tick) {
                    const auto wish=steer(at,vel,tick,crossing,turning);
                    if(tick==1) first_wish=wish;
                    // Movement, same order as forecast_surf/forecast_slip.
                    vel.z-=physics.gravity*dt*.5f;
                    if(surf_dot(wish,wish)>.5f) accelerate(vel,wish);
                    if(!turning && (surf_dot(vel,tangent)-along)*lean<-slide_keep) return fail(pixel_entry_fail::out_of_reach);
                    float left_time=dt;
                    bool contact=false,failed=false;
                    float entering_in=0.f;
                    pixel_entry_fail why=pixel_entry_fail::blocked;
                    for(int bump=0;bump<4 && left_time>1.e-7f;++bump) {
                        const auto hit=trace(at,at+vel*left_time);
                        if(!hit) {failed=true;break;}
                        at=at+vel*(left_time*hit->fraction);
                        if(hit->fraction>=1.f) {left_time=0.f;break;}
                        if(surf_dot(hit->normal,normal)<.99f) {
                            // floor/other face: not this entry
                            failed=true;why=hit->normal.z>=physics.standable ? pixel_entry_fail::lands : pixel_entry_fail::blocked;break;
                        }
                        if(hit->fraction==0.f && surf_dot(vel,hit->normal)>=-.00001f) {failed=true;break;}
                        left_time*=1.f-hit->fraction;
                        if(!contact) entering_in=-surf_dot(vel,normal);
                        vel=surf_clip(vel,hit->normal);
                        contact=true;
                    }
                    if(failed || left_time>1.e-7f) return fail(why);
                    vel.z-=physics.gravity*dt*.5f;
                    const bool arrived=contact || (hold_mode && surf_dot(at,normal)-plane<=0.f);
                    if(hold_mode && !arrived) continue;
                    const auto support=trace(at,at+math::vector3{0,0,-2});
                    if(!support || (support->fraction<1.f && support->normal.z>=physics.standable)) return fail(pixel_entry_fail::lands);
                    if(!arrived) continue;
                    // Hold-catchable: falling or near the apex at arrival.
                    if(hold_mode && vel.z>options.arrive_max_vz) return fail(pixel_entry_fail::late_apex);
                    if(apex) {
                        if(vel.z<min_vz) return fail(late_fail);
                        if(entering_in>max_in+pixel_contact_in_tolerance) return fail(pixel_entry_fail::brake);
                    }
                    // The live hold uses a cardinal 5-unit scan: it must see this
                    // exact face from the predicted contact position.
                    bool visible=false;
                    for(int axis=0;axis<4 && !visible;++axis) {
                        const auto wall=trace(at,at+directions[axis]*5.f);
                        if(!wall) break;
                        visible=wall->fraction<1.f && surf_dot(wall->normal,normal)>.99f;
                    }
                    if(!visible) return fail(pixel_entry_fail::hidden);
                    // The hold slides down the face: it must continue below.
                    if(hold_mode && options.below_check>0.f && std::isfinite(options.below_check)) {
                        const auto low=at+math::vector3{0,0,-std::min(options.below_check,32.f)};
                        const auto below=trace(low,low+normal*(-(hold_gap+2.f)));
                        if(!below || below->fraction>=1.f || surf_dot(below->normal,normal)<.99f) return fail(pixel_entry_fail::short_below);
                    }
                    if(start>0) first_wish=steer(origin,velocity,1,crossing,turning);
                    pixel_entry out{};
                    out.distance=w.gap;out.normal=normal;out.ticks=tick;out.wish=first_wish;
                    out.contact=at;out.plane=contact_plane;out.tangent_gain=surf_dot(vel,tangent)*lean-along*lean;
                    out.turning=turning;out.from_spot=w.spot && !w.edge && !w.face;out.from_edge=w.edge;
                    out.from_face=w.face && !w.edge;out.arrival=hold_mode && !contact;
                    out.contact_vz=vel.z;out.contact_in=entering_in;
                    return out;
                }
                return fail(apex && horizon<pixel_entry_horizon ? late_fail : pixel_entry_fail::out_of_reach);
            };
            int aim_used=-1;
            bool cut=false;
            const auto attempt=[&](const aim* aims,int count,bool turning,int first=0) -> std::optional<pixel_entry> {
                for(int i=first;i<count;++i) {
                    if(spent()) {cut=true;aim_used=i;return {};}
                    const auto [contact_tick,fraction]=aims[i];
                    if(contact_tick<1 || contact_tick>horizon) continue;
                    const auto flown=fly(contact_tick,fraction,turning);
                    if(flown!=pixel_entry_fail::none) {tally(flown);continue;}
                    if(apex) {
                        const auto faces=check_faces();
                        if(faces==pixel_entry_fail::budget) {cut=true;aim_used=i;return {};}
                        if(faces!=pixel_entry_fail::none) {tally(faces);return {};} // the wall itself, not this aim
                    }
                    if(auto found=route(contact_tick,fraction,turning)) {aim_used=i;return found;}
                    if(route_fail==pixel_entry_fail::budget) {cut=true;aim_used=i;return {};}
                    tally(route_fail);
                }
                return {};
            };
            std::optional<pixel_entry> found;
            bool from_cache=false;
            // v22: the cached route first - one aim, normally the only work.
            if(w.cached && cache && options.command>0) {
                const int tick=static_cast<int>(cache->contact_command-options.command)+1;
                const std::array<aim,2> aims{{{tick,cache->fraction},{tick+1,.5f}}};
                found=attempt(aims.data(),static_cast<int>(aims.size()),cache->turning);
                from_cache=found.has_value();
            }
            const auto turn_route=[&](int first=0) {
                const int earliest=w.turn;
                const std::array<aim,5> aims{{{earliest,.5f},{earliest,.9f},{earliest+1,.5f},{earliest+2,.5f},{earliest+4,.5f}}};
                return attempt(aims.data(),static_cast<int>(aims.size()),true,first);
            };
            // Keep (never brake the slide) first; turning first only when the
            // plain inward route is far slower (> 40 commands, i.e. from near
            // standstill: strafing also builds inward speed past the 30 cap).
            // v22 apex: keep first while it fits the window with room for the
            // brake (it keeps the slide speed); turning first otherwise.
            const bool turn_first=w.turn && (apex ? (!w.keep || w.keep+3>window)
                : (w.keep>pixel_entry_slow_keep && w.turn+8<w.keep));
            const int resume_at=w.resume && cache ? std::clamp(cache->resume_aim,0,4) : 0;
            if(!found && !cut && turn_first) found=turn_route(resume_at);
            if(!found && !cut && w.keep) {
                const int earliest=w.keep;
                // Speed gain needs slack: arriving a few commands after the
                // earliest possible contact lets the controller strafe outward-
                // perpendicular (more along-wall speed, less inward) and back.
                // Without gain (or before the apex, v22): earliest first.
                const int slack=std::clamp(earliest/3,2,8);
                const std::array<aim,5> aims=options.speed_gain && !apex
                    ? std::array<aim,5>{{{earliest+slack,.5f},{earliest+slack/2,.5f},{earliest,.5f},{earliest,.9f},{earliest+1,.5f}}}
                    : std::array<aim,5>{{{earliest,.5f},{earliest,.9f},{earliest+1,.5f},{earliest+2,.5f},{earliest+4,.5f}}};
                found=attempt(aims.data(),static_cast<int>(aims.size()),false,turn_first ? 0 : resume_at);
            }
            if(!found && !cut && w.turn && !turn_first) found=turn_route();
            if(!found) {
                if(cut) {
                    // Budget: resume this wall at the same aim next command.
                    if(cache) {cache->resume=true;cache->resume_normal=w.normal;cache->resume_plane=w.plane;cache->resume_aim=std::max(aim_used,0);}
                    break;
                }
                if(cache && w.cached) cache->valid=false;
                if(cache && w.resume) cache->resume=false;
                // A real miss (not a budget cut): skip this wall for a few commands.
                if(options.memory && !spent()) options.memory->fail(w.normal,w.plane);
                continue;
            }
            auto out=*found;
            out.candidates=reachable;out.horizon=horizon;out.cached=from_cache;
            if(options.stats) options.stats->cached=from_cache;
            if(cache) {
                cache->valid=true;cache->normal=out.normal;cache->plane=out.plane;
                cache->contact_command=options.command+out.ticks-1;cache->fraction=.5f;cache->turning=out.turning;
                cache->resume=false;
            }
            const int previous=options.lock && options.lock->valid ? options.lock->encoding : -1;
            wish_encoding key{};
            if(surf_dot(out.wish,out.wish)>.5f) key=encode_world_direction(out.wish,yaw,previous);
            else {
                // No acceleration wanted: keep a key held inside the
                // no-add cone (same physics as neutral, no leg toggling).
                key=encode_coast(velocity,yaw,cap,previous);
                out.coasting=key.index>=0;
            }
            out.forward=key.forward;out.left=key.left;out.yaw_delta=key.yaw_delta;out.encoding=key.index;
            succeeded=true;
            return out;
        }
        if(cache && !spent()) cache->valid=false;
        return {};
    }
}
