#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <optional>
#include "pixel_surf_prediction.hpp"
#include "pixel_surf_entry.hpp"

// Pixel Surf v23 - "wall jump assist" (ground entry).
//
// In-game v21/v22 telemetry: EVERY long hold that reached the hover (slip
// ticks, vz -6.2) started on the first airborne command after a jump made
// while the hull was already touching the wall (vz 286.766 = jump impulse
// minus one tick of gravity): hold lengths 117-158, slip 52-117. Holds that
// started later in the rise (v22 entry contact at vz ~122) or falling never
// slipped. So the catch window is "touch the wall at the START of the jump".
//
// When the player is on the ground near a vertical face that continues up to
// the jump apex and presses jump (or holds it with bhop on), this steers the
// ground movement into the face (full-strength W/A/S/D nearest the camera,
// heading in the command viewangle - quantize=1 rule, never subtick yaw or
// partial pulses) and, while the hull is still a few units off, holds the
// jump back until the command in which it touches (max_delay commands at
// most; past that, or when the wall/ground disappears, the jump goes out
// anyway - the jump is never dropped). The first airborne command belongs to
// the existing hold controller (unchanged).
namespace features::movement::detail {
    inline constexpr float wall_jump_reach=48.f;        // hull gap to the face, ground search
    inline constexpr float wall_jump_touch=.0625f;       // hull on the face (collision leaves ~1/32)
    // On the jump command the engine skips ground friction and runs AIR
    // movement: the hull keeps its inward speed, or gets ~30 u/s of it from
    // a wish into the face (air cap). Jump now if that closes the gap.
    inline constexpr float wall_jump_air_inward=25.f;
    inline constexpr float wall_jump_reach_margin=.03125f;
    inline constexpr float wall_jump_lift=2.f;           // horizontal ground traces start this far up
    inline constexpr float wall_jump_impulse=301.993377f; // sv_jump_impulse default
    inline constexpr float wall_jump_face_below=24.f;    // face also checked this far under the apex
    inline constexpr int wall_jump_targets=4;            // cached scanner faces verified per search
    inline constexpr int wall_jump_walls=3;              // walls whose faces are verified per search
    inline constexpr int wall_jump_default_delay=16;     // menu default (commands)
    inline constexpr int wall_jump_max_delay=32;         // menu maximum
    // v24: ground speed while crouched (CS duck speed modifier), lerped by
    // m_flDuckAmount. The plan used 250 u/s crouched too: it promised contact
    // commands earlier than the hull could get there (delay ran out = gave up).
    inline constexpr float wall_jump_duck_speed=.34f;
    // v24: a face whose normal leans more than this off horizontal is not a
    // hover wall (telemetry counts it as "tilted" so the next test tells us).
    inline constexpr float wall_jump_max_tilt=.05f;

    struct wall_jump_physics {
        float accelerate{5.5f}, friction{5.2f}, stop_speed{80.f}, max_speed{250.f};
        float surface_friction{1.f}, gravity{800.f}, jump_impulse{wall_jump_impulse};
        [[nodiscard]] bool valid() const {
            return std::isfinite(accelerate) && accelerate>0.f && std::isfinite(friction) && friction>=0.f
                && std::isfinite(stop_speed) && stop_speed>=0.f && std::isfinite(max_speed) && max_speed>0.f && max_speed<1000.f
                && std::isfinite(surface_friction) && surface_friction>0.f
                && std::isfinite(gravity) && gravity>0.f && std::isfinite(jump_impulse) && jump_impulse>0.f;
        }
        // Height the hull rises above the takeoff point (the hover is there).
        [[nodiscard]] float rise() const { return jump_impulse*jump_impulse/(2.f*gravity); }
    };

    // Ground friction (Source/CS2 Friction()).
    inline math::vector3 wall_jump_friction(math::vector3 v,const wall_jump_physics& p) {
        constexpr float dt=1.f/64.f;
        const float speed=std::hypot(v.x,v.y);
        if(speed<.1f) return {0.f,0.f,v.z};
        const float control=std::max(speed,p.stop_speed);
        const float next=std::max(speed-control*p.friction*p.surface_friction*dt,0.f);
        const float scale=next/speed;
        return {v.x*scale,v.y*scale,v.z};
    }
    // Ground Accelerate() with a full-strength wish (wishspeed = max speed).
    inline math::vector3 wall_jump_accelerate(math::vector3 v,math::vector3 wish,const wall_jump_physics& p) {
        constexpr float dt=1.f/64.f;
        const float add=p.max_speed-(v.x*wish.x+v.y*wish.y);
        if(add<=0.f) return v;
        const float gain=std::min(p.accelerate*p.max_speed*p.surface_friction*dt,add);
        return {v.x+wish.x*gain,v.y+wish.y*gain,v.z};
    }
    // World wish for one ground command: steer the horizontal velocity to a
    // target that keeps the along-wall speed (as far as the speed cap allows)
    // and moves into the face fast enough to touch it within `aim` commands;
    // touching, it keeps pressing in gently (the clip zeroes it).
    inline math::vector3 wall_jump_wish(math::vector3 v_after_friction,math::vector3 normal,float gap,int aim,
        const wall_jump_physics& p) {
        const math::vector3 tangent{-normal.y,normal.x,0.f};
        const float along=v_after_friction.x*tangent.x+v_after_friction.y*tangent.y;
        const float k=static_cast<float>(std::clamp(aim,1,8));
        // Far: close fast (the face clips the inward speed, no braking needed)
        // but keep some room for the along-wall speed; near: aim the contact
        // over the commands left.
        const float inward=gap<=wall_jump_touch ? 30.f
            : std::clamp(std::max(gap*32.f,gap*64.f/k)+30.f,30.f,.8f*p.max_speed);
        const float room=std::sqrt(std::max(p.max_speed*p.max_speed-inward*inward,0.f));
        const float keep=std::clamp(along,-room,room);
        const math::vector3 target{tangent.x*keep-normal.x*inward,tangent.y*keep-normal.y*inward,0.f};
        math::vector3 diff{target.x-v_after_friction.x,target.y-v_after_friction.y,0.f};
        float length=std::hypot(diff.x,diff.y);
        if(length<1.f) {diff=target;length=std::hypot(diff.x,diff.y);}
        if(!std::isfinite(length) || length<1.e-4f) return {-normal.x,-normal.y,0.f};
        return {diff.x/length,diff.y/length,0.f};
    }
    struct wall_jump_plan {
        math::vector3 wish{};       // this command's world wish (unit, horizontal)
        int eta{};                  // command in which the hull touches (1 = this one), 0 = not within horizon
        float next_gap{};           // predicted gap after this command
    };
    // Can the jump go out on a command whose pre-state is (gap, inward)?
    // The jump command moves in the air: no friction, inward speed kept (or
    // raised to ~the air cap by the wish into the face) - it must reach the
    // face within that command.
    [[nodiscard]] inline bool wall_jump_ready(float gap,float inward) {
        constexpr float dt=1.f/64.f;
        return gap<=wall_jump_touch || std::max(inward,wall_jump_air_inward)*dt-wall_jump_reach_margin>=gap;
    }
    // Trace-free ground model: in which command (1 = this one) the jump can go
    // out touching the face, when the controller drives every ground command
    // before it (replanned each command). 0 = not within the horizon.
    inline wall_jump_plan plan_wall_jump(math::vector3 velocity,math::vector3 normal,float gap,int remaining,
        int horizon,const wall_jump_physics& p) {
        constexpr float dt=1.f/64.f;
        wall_jump_plan out{};
        auto v=velocity;
        float g=std::max(gap,0.f);
        for(int tick=1;tick<=std::max(horizon,1);++tick) {
            const float inward_now=-(v.x*normal.x+v.y*normal.y);
            const auto friction=wall_jump_friction(v,p);
            const auto wish=wall_jump_wish(friction,normal,g,remaining-tick+1,p);
            if(tick==1) out.wish=wish;
            if(wall_jump_ready(g,inward_now)) {
                // The jump command itself moves in the air: a wish straight
                // into the face never lowers the inward speed (>= cap: no add)
                // and leaves the along-wall speed alone.
                if(tick==1) {
                    out.wish={-normal.x,-normal.y,0.f};
                    out.next_gap=std::max(g-std::max(inward_now,wall_jump_air_inward)*dt,0.f);
                }
                out.eta=tick;
                return out;
            }
            v=wall_jump_accelerate(friction,wish,p);
            const float inward=-(v.x*normal.x+v.y*normal.y);
            if(inward*dt>=g) {g=0.f;v.x+=normal.x*inward;v.y+=normal.y*inward;} // clipped on the face
            else g-=inward*dt;
            if(tick==1) out.next_gap=g;
        }
        return out;
    }

    // Wall chosen on the ground: horizontal outward normal, hull-origin
    // contact plane dot(origin,normal) and the current gap.
    struct wall_jump_wall {
        math::vector3 normal{};
        float plane{}, gap{};
        bool from_target{}, locked{};
    };
    // Across consecutive commands of one arm (plain values).
    struct wall_jump_lock {
        bool valid{};
        math::vector3 normal{};
        float plane{};
    };
    enum class wall_jump_fail : std::uint8_t { none, no_wall, short_face, filtered, tilted };

    // Search the nearest vertical face that is a hover candidate: present at
    // the takeoff height, at the jump apex and wall_jump_face_below under it.
    // Probe ring (8 directions, reach), cached scanner faces/spots (gap
    // verified with one trace), the locked wall first. <= ~20 traces.
    template<class Probe>
    std::optional<wall_jump_wall> find_wall_jump_wall(const Probe& probe,math::vector3 origin,math::vector3 velocity,
        float view_yaw,float rise,const pixel_entry_target* targets,int target_count,const wall_jump_lock* lock,
        int* trace_count=nullptr,wall_jump_fail* why=nullptr) {
        if(why) *why=wall_jump_fail::no_wall;
        if(!surf_finite(origin) || !surf_finite(velocity) || !std::isfinite(view_yaw) || !std::isfinite(rise) || rise<=0.f) return {};
        constexpr float degrees=180.f/std::numbers::pi_v<float>;
        const auto trace=[&](math::vector3 a,math::vector3 b) {
            if(trace_count) ++*trace_count;
            return probe.trace(a,b);
        };
        const auto usable=[](const auto& hit) {
            return !hit.all_solid && std::isfinite(hit.fraction) && hit.fraction>=0.f && hit.fraction<=1.f
                && (hit.fraction>=1.f || surf_finite(hit.normal));
        };
        const math::vector3 start{origin.x,origin.y,origin.z+wall_jump_lift};
        const math::vector3 view{std::cos(view_yaw/degrees),std::sin(view_yaw/degrees),0.f};
        const float speed=std::hypot(velocity.x,velocity.y);
        const math::vector3 heading=speed>30.f ? math::vector3{velocity.x/speed,velocity.y/speed,0.f} : view;
        struct candidate { wall_jump_wall wall{}; float score{}; };
        std::array<candidate,16> list{};
        int count=0;
        bool filtered=false,tilted=false;
        const auto add=[&](math::vector3 n,float gap,bool from_target,bool locked) {
            if(!std::isfinite(gap) || gap<-.25f || gap>wall_jump_reach) return;
            gap=std::max(gap,0.f);
            // Walking away from it on purpose (> 60 u/s): not this wall.
            if(velocity.x*n.x+velocity.y*n.y>60.f && !locked) return;
            const float faced=-(view.x*n.x+view.y*n.y),ahead=-(heading.x*n.x+heading.y*n.y);
            // Beyond arm's reach only walls the camera or the motion points at.
            if(gap>16.f && !locked && faced<.25f && ahead<.2f) {filtered=true;return;}
            const float plane=origin.x*n.x+origin.y*n.y-gap;
            for(int i=0;i<count;++i) {
                auto& o=list[i];
                if(o.wall.normal.x*n.x+o.wall.normal.y*n.y>.99f && std::fabs(o.wall.plane-plane)<2.f) {
                    if(gap<o.wall.gap) {o.wall.gap=gap;o.wall.plane=plane;}
                    o.wall.locked=o.wall.locked || locked;
                    return;
                }
            }
            if(count>=static_cast<int>(list.size())) return;
            list[count++]={{n,plane,gap,from_target,locked},gap-8.f*faced-(locked ? 1000.f : 0.f)};
        };
        // Gap to a known plane, measured with one hull trace into it.
        const auto measure=[&](math::vector3 n,float range) -> std::optional<float> {
            const auto hit=trace(start,start+n*(-range));
            if(!usable(hit) || hit.fraction>=1.f) return {};
            if(hit.normal.x*n.x+hit.normal.y*n.y+hit.normal.z*n.z<.99f) return {};
            return hit.fraction*range;
        };
        if(lock && lock->valid && surf_finite(lock->normal)) {
            const float expected=origin.x*lock->normal.x+origin.y*lock->normal.y-lock->plane;
            if(std::isfinite(expected) && expected<=wall_jump_reach+8.f) {
                if(const auto gap=measure(lock->normal,std::max(expected,0.f)+8.f)) add(lock->normal,*gap,false,true);
            }
        }
        constexpr std::array<math::vector3,8> ring{{
            {1,0,0},{0,1,0},{-1,0,0},{0,-1,0},
            {.70710678f,.70710678f,0},{-.70710678f,.70710678f,0},
            {.70710678f,-.70710678f,0},{-.70710678f,-.70710678f,0}}};
        if(!count) {
            for(const auto d:ring) {
                const auto hit=trace(start,start+d*wall_jump_reach);
                if(!usable(hit) || hit.fraction>=1.f) continue;
                if(std::fabs(hit.normal.z)>wall_jump_max_tilt) {
                    // Steep but not floor (a leaning wall / ramp side): v24 telemetry only.
                    tilted=tilted || std::fabs(hit.normal.z)<.7f;
                    continue;
                }
                const float flat=std::hypot(hit.normal.x,hit.normal.y);
                if(flat<.95f || flat>1.05f) continue;
                const math::vector3 n{hit.normal.x/flat,hit.normal.y/flat,0.f};
                add(n,-(d.x*n.x+d.y*n.y)*hit.fraction*wall_jump_reach,false,false);
            }
            int verified=0;
            for(int i=0;i<std::clamp(target_count,0,64) && targets && verified<wall_jump_targets;++i) {
                const auto& t=targets[i];
                if(!surf_finite(t.normal) || !surf_finite(t.anchor) || !std::isfinite(t.plane) || std::fabs(t.normal.z)>.05f) continue;
                const float flat=std::hypot(t.normal.x,t.normal.y);
                if(flat<.95f || flat>1.05f) continue;
                const math::vector3 n{t.normal.x/flat,t.normal.y/flat,0.f};
                const float gap=origin.x*n.x+origin.y*n.y-t.plane/flat;
                if(!std::isfinite(gap) || gap<0.f || gap>wall_jump_reach || std::fabs(t.anchor.z-origin.z)>96.f) continue;
                // The cached point proves the face only near it.
                const math::vector3 tangent{-n.y,n.x,0.f};
                if(std::fabs((t.anchor.x-origin.x)*tangent.x+(t.anchor.y-origin.y)*tangent.y)>64.f) continue;
                bool known=false;
                for(int k=0;k<count && !known;++k)
                    known=list[k].wall.normal.x*n.x+list[k].wall.normal.y*n.y>.99f
                        && std::fabs(list[k].wall.plane-(origin.x*n.x+origin.y*n.y-gap))<2.f;
                if(known) continue;
                ++verified;
                if(const auto measured=measure(n,gap+8.f)) add(n,*measured,true,false);
            }
        }
        if(!count) {
            if(why) *why=filtered ? wall_jump_fail::filtered : tilted ? wall_jump_fail::tilted : wall_jump_fail::no_wall;
            return {};
        }
        std::sort(list.begin(),list.begin()+count,[](const candidate& a,const candidate& b){return a.score<b.score;});
        // Faces at the apex (the hover) and wall_jump_face_below under it.
        const auto face=[&](const wall_jump_wall& w,float dz) {
            const math::vector3 at{origin.x-w.normal.x*w.gap+w.normal.x,origin.y-w.normal.y*w.gap+w.normal.y,origin.z+dz};
            const auto hit=trace(at,at+w.normal*(-3.f));
            return usable(hit) && hit.fraction<1.f && hit.normal.x*w.normal.x+hit.normal.y*w.normal.y>.99f;
        };
        for(int i=0;i<std::min(count,wall_jump_walls);++i) {
            const auto& w=list[i].wall;
            if(face(w,rise) && face(w,std::max(rise-wall_jump_face_below,wall_jump_lift))) {
                if(why) *why=wall_jump_fail::none;
                return w;
            }
        }
        if(why) *why=wall_jump_fail::short_face;
        return {};
    }

    // Per-arm state (create-move thread only, plain values).
    struct wall_jump_state {
        std::uintptr_t pawn{};
        std::intptr_t command{};       // last command the arm acted on
        bool armed{};
        int delayed{};                 // commands the jump was held back so far
        int steered{};                 // commands steered in this arm
        bool pending{};                // jump held back last command (still owed)
        wall_jump_lock lock{};
        int key{-1};                   // W/A/S/D combination sent last command (hysteresis)
        // Jump button ownership: what the server saw last command when this
        // feature wrote the jump bit (edges are reported against it).
        std::intptr_t jump_command{};
        bool server_jump{};
        // Release telemetry for the first airborne command.
        std::intptr_t released_command{};
        bool released_contact{};
        int released_delay{};
        // v24: this arm started on the ground command right after a landing
        // whose bhop hop was deferred (wall_jump_landing below).
        bool from_defer{};
        bool released_from_defer{};
    };

    // v24 - bhop chain. With bhop the hop is pressed inside the AIRBORNE
    // command that lands (subtick at the landing fraction), so a chain never
    // has a ground command and the assist above never ran: the hop left the
    // floor wherever it landed, mostly off the face (no hover). On that
    // landing command, with a hover wall in reach:
    //  - hop       : the hull reaches the face within this command anyway
    //                (jump goes out touching, exactly what the assist aims at);
    //  - defer     : not touching, but the ground model reaches it within the
    //                delay budget -> the hop is skipped this command, the next
    //                (grounded, jump still held) is the assist's: steer + hold
    //                the jump until contact; bhop's recovery tap is the jump;
    //  - out_of_reach: out of the budget -> plain bhop hop, untouched.
    enum class wall_jump_landing_choice : std::uint8_t { hop, defer, out_of_reach };
    [[nodiscard]] inline wall_jump_landing_choice wall_jump_landing(math::vector3 velocity,math::vector3 normal,float gap,
        int max_delay,const wall_jump_physics& p) {
        constexpr float dt=1.f/64.f;
        const float inward=-(velocity.x*normal.x+velocity.y*normal.y);
        if(!std::isfinite(inward) || !std::isfinite(gap)) return wall_jump_landing_choice::out_of_reach;
        if(wall_jump_ready(gap,inward)) return wall_jump_landing_choice::hop;
        // Ground state after the landing command: horizontal speed kept,
        // the landing command still closes inward*dt (no friction in the air).
        const math::vector3 ground{velocity.x,velocity.y,0.f};
        const float landed_gap=std::max(gap-std::max(inward,0.f)*dt,0.f);
        const int budget=std::clamp(max_delay,0,wall_jump_max_delay)+1;
        const auto plan=plan_wall_jump(ground,normal,landed_gap,budget,budget,p);
        return plan.eta>0 ? wall_jump_landing_choice::defer : wall_jump_landing_choice::out_of_reach;
    }
}
