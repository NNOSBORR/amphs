#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <chrono>
#include <numbers>
#include "edgebug_forecast.hpp"
#include "movement_wish_keys.hpp"
#include "pixel_surf_entry.hpp"
#include "world_edge_indicator.hpp"

// Pixel Surf v20: entry decided LIKE THE EDGE BUG - by a velocity forecast,
// not by the wall plane.
//
// In game the v19 entry/hold lined the player up with any wall inside the
// 5-unit scan ("wall-alignment" 47-184 per 5 s, key held at a constant offset)
// although nothing there could hold a pixel: the wall was used as the
// reference. Now nothing is touched unless the forecast predicts a HOLD:
//
//   held tick = the move clip slowed the fall, the hull has no standable
//               support under it (SAME trace as the sweep), and the tick
//               ends with vz in [-gravity*dt/2 - pad, +gravity*dt/2]
//   pixel hold = >= 2 consecutive held ticks (an edgebug slip is ONE such
//               tick followed by free fall)
//
// Candidates (re-planned every command, budget <= 256 traces, amortized):
//   - the user's own input (already holds -> do nothing, "pixel-self")
//   - the 8 W/A/S/D directions relative to the camera + neutral, standing,
//     ducked now and ducked 3/6 commands later
//   - approach plans toward surf-spot faces and world-edge side faces: an
//     approach_edge-style controller (full-strength heading, only the normal
//     component, aimed at a fraction of the contact tick) that keeps pushing
//     into the face after contact. A face is only a steering TARGET; the plan
//     is accepted only when the forecast holds on it.
// Revalidate and emit the selected world input up to 48 commands ahead.
// Keep the existing local hold path, while a route can also confirm runtime
// contact inside a crease where a horizontal wall probe starts solid.
namespace features::movement::detail {
    inline constexpr int pixel_plan_horizon=64;
    inline constexpr int pixel_plan_trace_budget=256;
    inline constexpr int pixel_plan_chunk=4;           // free-flight commands per verifying sweep
    inline constexpr int pixel_plan_exact_ticks=64;    // collision phase through the remaining horizon
    inline constexpr int pixel_commit_ticks=48;        // revalidated world input: steer early
    inline constexpr int pixel_duck_commit_horizon=32; // duck pressed now
    inline constexpr int pixel_approach_horizon=64;    // steering toward a face: early
    inline constexpr int pixel_hold_required=2;
    inline constexpr int pixel_local_horizon=8; // validate contact nearby, not a later lower lip
    inline constexpr float pixel_hold_touch=1.f;       // observed hold: hull within 1 unit of the face
    inline float pixel_route_deadline_us=600.f;
    inline constexpr int pixel_max_targets=24;
    inline constexpr int pixel_routed_targets=4;       // approach targets forecast per command
    inline constexpr float pixel_target_reach=256.f;

    // A face to steer at: horizontal outward normal, hull-origin contact plane
    // dot(origin,normal) and a point on it. From the surf-spot cache or from a
    // world edge (its side face under the edge).
    struct pixel_target {
        math::vector3 normal{};
        float plane{};
        math::vector3 anchor{};
        bool edge{};
        // A finite top contour, expanded to hull-origin space. anchor/end use
        // the actual floor height, with the scanner's render lift removed.
        bool ledge{};
        math::vector3 end{};
    };

    enum class pixel_option_kind : std::uint8_t { constant, approach };

    struct pixel_option {
        pixel_option_kind kind{pixel_option_kind::constant};
        math::vector3 wish{};   // constant world wish (zero = neutral)
        bool user{};            // the user's own input
        bool crouch{};          // duck (pressed now, or after `delay` commands)
        int delay{};
        pixel_target target{};  // approach
        int contact{};          // approach: planned contact command
        float fraction{.5f};    // approach: aim inside the contact command
        bool local{};           // dynamic input at a live near-zero wall gap
    };

    struct pixel_hold_forecast {
        bool held{}, landed{}, contact{};
        int ticks{};            // command of the first held tick
        int traces{};
        math::vector3 position{}, normal{};
        math::vector3 first_wish{};
        bool next_valid{};       // verified first command, for live prediction error
        math::vector3 next_position{};
    };

    // Ramp seen from `ticks` commands later: offset'(t) = offset(ticks+t) - offset(ticks).
    [[nodiscard]] inline duck_ramp shift_ramp(const duck_ramp& ramp,int ticks) {
        if(ramp.rise<=0.f || ticks<=0) return ramp;
        duck_ramp out=ramp;
        const int ducking=std::max(0,ticks-std::max(0,ramp.delay));
        const float amount=std::clamp(ramp.amount+ramp.speed*(static_cast<float>(ducking)/64.f),0.f,1.f);
        const float remaining=1.f-std::clamp(ramp.amount,0.f,1.f);
        out.rise=remaining>0.f ? ramp.rise*(1.f-amount)/remaining : 0.f;
        out.amount=amount;
        out.delay=std::max(0,ramp.delay-ticks);
        return out;
    }

    [[nodiscard]] inline air_input pixel_air(const surf_physics& physics,math::vector3 wish) {
        air_input air{};
        if(surf_dot(wish,wish)<.25f) return air;
        air.wish_dir=wish;air.accelerate=physics.acceleration;air.max_wishspeed=physics.air_wish;
        air.max_speed=physics.max_speed;air.friction=physics.friction;
        return air;
    }

    // Free flight (no traces) verified with one sweep per 4 commands; from the
    // first blocked chunk on, forecast_slip (same clipping/support as the Edge
    // Bug) runs exactly and reports the hold. control(tick,at,vel) -> wish.
    template<class Sweep,class Control>
    pixel_hold_forecast simulate_pixel_hold(math::vector3 origin,math::vector3 velocity,const surf_physics& physics,
        const duck_ramp& ramp,int horizon,int budget,Sweep&& sweep,Control&& control)
    {
        pixel_hold_forecast out{};
        constexpr float dt=1.f/64.f;
        horizon=std::clamp(horizon,0,pixel_plan_horizon);
        if(!surf_finite(origin) || !surf_finite(velocity) || budget<=0 || horizon<=0
            || !std::isfinite(physics.gravity) || physics.gravity<=0.f) return out;
        std::array<math::vector3,pixel_plan_horizon+1> at{},vel{};
        std::array<float,pixel_plan_horizon+1> rise{};
        at[0]=origin;vel[0]=velocity;
        // Build only the next free-flight chunk before tracing it. Computing
        // all 64 future steering directions up front wasted most of the time
        // budget when a nearby wall/floor already blocked command one.
        auto o=origin,v=velocity;
        float applied=ramp.offset_at(0);
        int start=-1;
        for(int a=0;a<horizon;a+=pixel_plan_chunk) {
            if(out.traces>=budget) return out;
            const int b=std::min(a+pixel_plan_chunk,horizon);
            for(int tick=a+1;tick<=b;++tick) {
                const float target=ramp.offset_at(tick);
                o.z+=target-applied;applied=target;
                const auto wish=control(tick,o,v);
                if(tick==1) out.first_wish=wish;
                v.z-=physics.gravity*dt*.5f;
                const auto deferred=pixel_air(physics,wish).apply_before_move(v,dt);
                o=o+v*dt;
                v=v+deferred;
                v.z-=physics.gravity*dt*.5f;
                if(!surf_finite(o) || !surf_finite(v)) return out;
                at[tick]=o;vel[tick]=v;rise[tick]=applied;
            }
            ++out.traces;
            auto from=at[a];from.z+=rise[b]-rise[a];
            const auto hit=sweep(from,at[b],rise[b]);
            if(hit.all_solid || !std::isfinite(hit.fraction) || hit.fraction<1.f) {start=a;break;}
        }
        if(start<0) return out; // nothing touched inside the horizon
        out.contact=true;
        const auto shifted=shift_ramp(ramp,start);
        const auto controller=[&](int tick,math::vector3 o,math::vector3 v) {
            return pixel_air(physics,control(start+tick,o,v));
        };
        const slip_hold_rule rule{pixel_hold_required,2.f};
        const auto exact=forecast_slip(at[start],vel[start],physics.gravity,physics.standable,shifted,
            std::min(horizon-start,pixel_plan_exact_ticks),budget-out.traces,sweep,sweep,air_input{},0.f,controller,&rule);
        out.traces+=exact.traces;
        if(exact.held) {
            // A four-command chord is only a cheap candidate filter. It can
            // miss a curved intermediate move or a ground-snap probe before
            // the first collision, manufacturing a later airborne hold.
            // Recheck positive candidates from the live origin command by
            // command, including support categorization, within the SAME
            // shared trace/time budget. No early state may be skipped when
            // deciding which input the real player will receive.
            if(start==0) {
                out.held=true;out.ticks=exact.hold_tick;
                out.position=exact.hold_position;out.normal=exact.hold_normal;
                out.next_valid=exact.path_count>1;
                if(out.next_valid) out.next_position=exact.path[1];
            } else if(out.traces<budget) {
                const auto full_controller=[&](int tick,math::vector3 o,math::vector3 v) {
                    return pixel_air(physics,control(tick,o,v));
                };
                const auto checked=forecast_slip(origin,velocity,physics.gravity,physics.standable,ramp,
                    horizon,budget-out.traces,sweep,sweep,air_input{},0.f,full_controller,&rule);
                out.traces+=checked.traces;
                out.held=checked.held;out.landed=checked.landed;
                out.ticks=checked.held ? checked.hold_tick : checked.ticks;
                out.position=checked.held ? checked.hold_position : checked.position;
                out.normal=checked.hold_normal;
                out.next_valid=checked.held && checked.path_count>1;
                if(out.next_valid) out.next_position=checked.path[1];
            }
        } else if(exact.landed) {out.landed=true;out.ticks=start+exact.ticks;}
        return out;
    }

    // approach_edge-style controller toward a face: before contact the
    // full-strength heading (32 coarse + refinement) whose air add best
    // matches the normal speed needed to reach the face at `fraction` of the
    // contact command, keeping the along-face speed; after contact it pushes
    // the way the hold controller does (pixel_hold).
    [[nodiscard]] inline math::vector3 pixel_approach_wish(const pixel_target& target,int contact,float fraction,
        int tick,math::vector3 at,math::vector3 vel,const surf_physics& physics,float view_yaw,float magic)
    {
        constexpr float dt=1.f/64.f;
        const auto n=target.normal;
        const float gap=surf_dot(at,n)-target.plane;
        if((!target.ledge && gap<=.05f)
            || (target.ledge && std::fabs(gap)<=.1f && at.z<=target.anchor.z+.1f)) {
            // The ledge route was validated with pressure into the lip. Keep
            // that pressure through the catch instead of switching to the
            // wall controller's slipping reversal before it is established.
            if(target.ledge) return n*-1.f;
            if(const auto held=pixel_hold(n,vel,view_yaw,magic)) {
                const float rad=held->wish_yaw*(std::numbers::pi_v<float>/180.f);
                return {std::cos(rad),std::sin(rad),0.f};
            }
            return n*-1.f;
        }
        const math::vector3 tangent{-n.y,n.x,0.f};
        const float crossing=(static_cast<float>(contact-1)+std::clamp(fraction,0.f,1.f))*dt;
        const float remaining=std::max(dt*.125f,crossing-static_cast<float>(tick-1)*dt);
        const float desired_in=target.ledge ? (gap-.03125f)/remaining : (gap+.0625f)/remaining;
        float keep=surf_dot(vel,tangent);
        bool lateral=false;
        if(target.ledge) {
            const float a=surf_dot(target.anchor,tangent),b=surf_dot(target.end,tangent);
            // Leave room to slide after arrival; landing one unit before the
            // segment end produces only a momentary catch at high along speed.
            const float margin=std::min(std::fabs(b-a)*.45f,std::max(1.f,std::fabs(keep)*.4f));
            const float lo=std::min(a,b)+margin,hi=std::max(a,b)-margin;
            const float along=surf_dot(at,tangent),arrival=along+keep*remaining;
            if(lo<=hi && (arrival<lo || arrival>hi)) {
                keep=(std::clamp(arrival,lo,hi)-along)/remaining;lateral=true;
            }
        }
        const math::vector3 flat{vel.x,vel.y,0.f};
        const float later_fraction=1.f-std::clamp(dt/remaining,0.f,1.f);
        const auto cost=[&](math::vector3 r) {
            const float ne=-desired_in-surf_dot(r,n),te=keep-surf_dot(r,tangent);
            return ne*ne+(lateral ? 1.f : .01f)*te*te;
        };
        const auto result=[&](float angle) {
            const math::vector3 d{std::cos(angle),std::sin(angle),0.f};
            auto before=flat;
            const auto deferred=pixel_air(physics,d).apply_before_move(before,dt);
            // CS2 moves with the first acceleration portion and adds the
            // deferred portion after collision. Weight that second portion
            // only over the time LEFT after this move: a contact inside this
            // command cannot benefit from acceleration applied after it.
            return before+deferred*later_fraction;
        };
        float best=cost(flat),best_angle=0.f;
        bool any=false;
        constexpr float step=std::numbers::pi_v<float>/16.f;
        const auto evaluate=[&](float angle) {
            const float c=cost(result(angle));
            if(c+.0001f<best) {best=c;best_angle=angle;any=true;}
        };
        for(int i=0;i<32;++i) evaluate(static_cast<float>(i)*step);
        if(any) {
            const float center=best_angle;
            // Only the emitted command needs the fine angle; later commands are
            // re-planned every command anyway (CPU: ~50 evaluations each).
            const int span=tick==1 ? 16 : 8;
            for(int i=-span;i<=span;++i) evaluate(center+static_cast<float>(i)*step/16.f);
            if(tick==1) {
                const float fine=best_angle;
                for(int i=-8;i<=8;++i) evaluate(fine+static_cast<float>(i)*step/128.f);
            }
        }
        if(!any) return {};
        return {std::cos(best_angle),std::sin(best_angle),0.f};
    }

    // Constant world input and approach input are revalidated every command.
    // Both may steer early; duck variants retain their separate horizon.
    [[nodiscard]] inline bool pixel_actionable(const pixel_option& option,int ticks) {
        if(ticks<1) return false;
        if(option.kind==pixel_option_kind::approach) return ticks<=pixel_approach_horizon;
        if(option.crouch && option.delay==0) return ticks<=pixel_duck_commit_horizon;
        return ticks<=pixel_commit_ticks;
    }

    struct pixel_plan {
        bool valid{};
        pixel_option option{};
        pixel_hold_forecast forecast{};
        math::vector3 wish{};   // world wish of this command (zero = no acceleration)
    };
    struct pixel_plan_search {
        pixel_plan best{};      // earliest actionable hold
        pixel_plan pending{};   // earliest hold that is not actionable yet
        bool self{};            // the user's own input already reaches a hold
        bool locked{};          // last command's plan revalidated
        int evaluated{}, holds{}, traces{}, targets{};
        bool exhausted{};
    };
    // Caller-owned, plain values (create-move thread).
    struct pixel_planner_memory {
        std::uintptr_t pawn{};
        std::intptr_t command{};
        pixel_option last{};
        bool has_last{};
        int cursor{};
    };
    struct pixel_plan_inputs {
        math::vector3 origin{}, velocity{};
        float view_yaw{};
        surf_physics physics{};
        duck_ramp ramp{};       // live ramp (rise = what is left to duck height)
        // Hull already ramping (user crouch / our duck held): every option
        // keeps the live ramp and no duck variants are made (never invent a
        // frozen partial hull or an instant stand).
        bool keep_duck{};
        math::vector3 user_wish{};
        const pixel_target* targets{};
        int target_count{};
        const pixel_target* local_contact{}; // optional live hull contact; copied during search
        float magic{29.933001f};
        int budget{pixel_plan_trace_budget};
        int horizon{pixel_plan_horizon};
        float deadline_us{};
    };

    template<class Sweep>
    pixel_plan_search find_pixel_hold_plan(const pixel_plan_inputs& in,pixel_planner_memory& memory,
        std::uintptr_t pawn,std::intptr_t command,Sweep&& sweep)
    {
        pixel_plan_search out{};
        constexpr float degrees=180.f/std::numbers::pi_v<float>;
        const auto& physics=in.physics;
        if(!surf_finite(in.origin) || !surf_finite(in.velocity) || !std::isfinite(in.view_yaw)
            || !std::isfinite(physics.gravity) || physics.gravity<=0.f
            || !std::isfinite(physics.acceleration) || physics.acceleration<=0.f
            || !std::isfinite(physics.max_speed) || physics.max_speed<=0.f || physics.max_speed>1000.f
            || !std::isfinite(physics.air_wish) || physics.air_wish<=0.f
            || !std::isfinite(physics.friction) || physics.friction<=0.f
            || !std::isfinite(physics.standable) || physics.standable<=0.f || physics.standable>1.f) return out;
        const int budget=std::clamp(in.budget,0,pixel_plan_trace_budget);
        const int horizon=std::clamp(in.horizon,1,pixel_plan_horizon);
        const auto started=std::chrono::steady_clock::now();
        const auto expired=[&] {
            return in.deadline_us>0.f && std::chrono::duration<float,std::micro>(
                std::chrono::steady_clock::now()-started).count()>=in.deadline_us;
        };
        const bool consecutive=memory.has_last && memory.pawn==pawn && command-memory.command==1;
        const bool can_duck=!in.keep_duck && in.ramp.rise>0.f && in.ramp.speed>0.f;
        const auto ramp_for=[&](const pixel_option& o) {
            if(in.keep_duck) {auto r=in.ramp;r.delay=0;return r;}
            if(!o.crouch) return duck_ramp{};
            auto r=in.ramp;r.delay=std::max(0,o.delay);return r;
        };
        const auto run=[&](const pixel_option& o) -> pixel_plan {
            pixel_plan plan{};plan.option=o;
            if(expired() || out.traces>=budget) {out.exhausted=true;return plan;}
            const auto control=[&](int tick,math::vector3 at,math::vector3 vel) -> math::vector3 {
                if(o.kind==pixel_option_kind::constant) return o.wish;
                return pixel_approach_wish(o.target,o.contact,o.fraction,tick,at,vel,physics,in.view_yaw,in.magic);
            };
            const int limit=o.local ? std::min(horizon,pixel_local_horizon)
                : o.kind==pixel_option_kind::approach ? std::min(horizon,o.contact+pixel_plan_exact_ticks) : horizon;
            plan.forecast=simulate_pixel_hold(in.origin,in.velocity,physics,ramp_for(o),limit,budget-out.traces,sweep,control);
            out.traces+=plan.forecast.traces;
            ++out.evaluated;
            plan.wish=o.kind==pixel_option_kind::constant ? o.wish : plan.forecast.first_wish;
            plan.valid=plan.forecast.held;
            if(plan.valid) ++out.holds;
            return plan;
        };
        const auto better=[](const pixel_plan& a,const pixel_plan& b) {
            if(!b.valid) return a.valid;
            if(!a.valid) return false;
            if(a.forecast.ticks!=b.forecast.ticks) return a.forecast.ticks<b.forecast.ticks;
            // Same command: plainer input first (stand, no delay, constant).
            const int ca=(a.option.crouch?2:0)+(a.option.delay>0?1:0)+(a.option.kind==pixel_option_kind::approach?1:0);
            const int cb=(b.option.crouch?2:0)+(b.option.delay>0?1:0)+(b.option.kind==pixel_option_kind::approach?1:0);
            return ca<cb;
        };
        const auto consider=[&](const pixel_plan& plan) {
            if(!plan.valid) return;
            if(pixel_actionable(plan.option,plan.forecast.ticks)) {
                if(better(plan,out.best)) {out.best=plan;out.locked=false;}
            }
            else if(better(plan,out.pending)) out.pending=plan;
        };

        pixel_plan repeated_user{};bool reuse_user=false;
        // 1. Last command's plan, revalidated first (same world intent; a
        //    delayed duck counts down, an approach keeps its contact command).
        if(consecutive) {
            auto last=memory.last;
            last.user=false;
            if(last.crouch && last.delay>0) --last.delay;
            if(last.kind==pixel_option_kind::approach) last.contact=std::max(1,last.contact-1);
            // A ducked plan needs ramp data to be modelled at all.
            if(!(last.crouch && !in.keep_duck && !can_duck)) {
                const auto plan=run(last);
                const auto wish_difference=surf_sub(last.wish,in.user_wish);
                if(last.kind==pixel_option_kind::constant && !last.crouch
                    && surf_dot(wish_difference,wish_difference)<1.e-6f) {
                    repeated_user=plan;repeated_user.option.user=true;reuse_user=true;
                }
                if(plan.valid && pixel_actionable(plan.option,plan.forecast.ticks)) {
                    out.best=plan;out.locked=true;
                    if(plan.option.kind==pixel_option_kind::approach || plan.forecast.ticks==1) {
                        memory={pawn,command,plan.option,true,memory.cursor};
                        return out;
                    }
                    // A constant input reaching a future lower lip is only a
                    // fallback. It must not lock out a nearer steering catch.
                }
            }
        }
        // Near-zero gaps are excluded from approach acquisition, but they are
        // exactly where the dynamic wall hold input must be tested. This live
        // contact candidate still needs the same full-hull sustained forecast.
        if(in.local_contact) {
            const auto& t=*in.local_contact;
            const float length=std::hypot(t.normal.x,t.normal.y);
            if(surf_finite(t.normal) && std::isfinite(t.plane) && std::fabs(t.normal.z)<.05f
                && length>.95f && length<1.05f) {
                pixel_option local{};local.kind=pixel_option_kind::approach;local.local=true;
                local.target=t;local.target.ledge=false;local.target.normal=t.normal*(1.f/length);
                local.target.plane=t.plane/length;local.contact=1;
                const float gap=surf_dot(in.origin,local.target.normal)-local.target.plane;
                if(std::fabs(gap)<=.05f) {
                    const auto plan=run(local);consider(plan);
                    if(plan.valid && plan.forecast.ticks==1) {
                        out.best=plan;out.locked=false;
                        memory={pawn,command,plan.option,true,memory.cursor};
                        return out;
                    }
                }
            }
        }
        // 2. Only a hold beginning THIS command settles the user's input.
        // A future hold remains a ranked fallback while approaches are tried.
        {
            pixel_option user{};user.user=true;user.wish=in.user_wish;
            const auto plan=reuse_user ? repeated_user : run(user);
            consider(plan);
            if(plan.valid && plan.forecast.ticks==1) {
                out.best=plan;out.self=true;out.locked=false;
                memory={pawn,command,plan.option,true,memory.cursor};
                return out;
            }
        }
        // 3. Everything else in budget order, rotated across commands.
        std::array<pixel_option,64> options{};
        int count=0;
        const auto push=[&](const pixel_option& o) {if(count<static_cast<int>(options.size())) options[count++]=o;};
        std::array<math::vector3,9> wishes{};
        int wish_count=0;
        const auto add_wish=[&](math::vector3 w) {
            for(int i=0;i<wish_count;++i) {const auto d=surf_sub(wishes[i],w);if(surf_dot(d,d)<1.e-6f) return;}
            {const auto d=surf_sub(in.user_wish,w);if(surf_dot(d,d)<1.e-6f) return;} // already the user option
            wishes[wish_count++]=w;
        };
        for(int i=0;i<8;++i) {
            const float rad=(in.view_yaw+wish_key_angle[i])/degrees;
            add_wish({std::cos(rad),std::sin(rad),0.f});
        }
        add_wish({});
        // standing (or the ramp the hull is already on), then ducked now
        for(int i=0;i<wish_count;++i) {pixel_option o{};o.wish=wishes[i];push(o);}
        if(can_duck) {
            pixel_option user{};user.wish=in.user_wish;user.crouch=true;push(user);
            for(int i=0;i<wish_count;++i) {pixel_option o{};o.wish=wishes[i];o.crouch=true;push(o);}
        }
        // approach plans toward faces (ranked by the earliest plain contact)
        {
            struct ranked {int index{};float score{};int contact{};};
            std::array<ranked,pixel_max_targets> list{};
            int listed=0;
            const float flat_speed=std::hypot(in.velocity.x,in.velocity.y);
            const math::vector3 view_dir{std::cos(in.view_yaw/degrees),std::sin(in.view_yaw/degrees),0.f};
            const math::vector3 heading=flat_speed>30.f
                ? math::vector3{in.velocity.x/flat_speed,in.velocity.y/flat_speed,0.f} : view_dir;
            const float accel_tick=physics.acceleration*physics.max_speed*physics.friction/64.f;
            const float cap=std::min(physics.max_speed,physics.air_wish);
            for(int i=0;i<std::clamp(in.target_count,0,pixel_max_targets) && in.targets;++i) {
                const auto& t=in.targets[i];
                const float length=std::hypot(t.normal.x,t.normal.y);
                if(!surf_finite(t.normal) || !std::isfinite(t.plane) || !surf_finite(t.anchor)
                    || std::fabs(t.normal.z)>.05f || length<.95f || length>1.05f) continue;
                const math::vector3 n{t.normal.x/length,t.normal.y/length,0.f};
                const float gap=surf_dot(in.origin,n)-t.plane/length;
                if(!std::isfinite(gap) || (t.ledge ? std::fabs(gap)>192.f : gap<=.05f || gap>pixel_target_reach)) continue;
                if(!t.ledge && -surf_dot(in.velocity,n)<-30.f) continue; // leaving it on purpose
                // Camera yaw is not an acquisition gate: the full collision
                // forecast, including sustained support, decides reachability.
                if(std::fabs(t.anchor.z-in.origin.z)>192.f) continue;
                int contact=entry_keep_estimate(-surf_dot(in.velocity,n),gap,accel_tick,cap,horizon);
                if(t.ledge) {
                    if(!surf_finite(t.end) || std::fabs(t.end.z-t.anchor.z)>.01f) continue;
                    const float height=in.origin.z-t.anchor.z;
                    if(height<0.f || height>512.f) continue;
                    const float fall=(in.velocity.z+std::sqrt(in.velocity.z*in.velocity.z+2.f*physics.gravity*height))/physics.gravity;
                    contact=static_cast<int>(std::ceil(fall*64.f));
                    const auto d=surf_sub(t.end,t.anchor);
                    if(std::hypot(d.x,d.y)<2.f) continue;
                }
                if(!contact || contact>pixel_approach_horizon) continue;
                list[listed++]={i,static_cast<float>(contact)+(1.f+surf_dot(heading,n))*4.f,contact};
            }
            std::sort(list.begin(),list.begin()+listed,[](const ranked& a,const ranked& b){return a.score<b.score;});
            out.targets=listed;
            for(int r=0;r<std::min(listed,pixel_routed_targets);++r) {
                const auto& t=in.targets[list[r].index];
                const float length=std::hypot(t.normal.x,t.normal.y);
                pixel_option o{};o.kind=pixel_option_kind::approach;
                o.target=t;o.target.normal={t.normal.x/length,t.normal.y/length,0.f};o.target.plane=t.plane/length;
                o.contact=list[r].contact;o.fraction=t.ledge ? .05f : .5f;push(o);
                if(t.ledge) {o.contact=std::max(1,list[r].contact-1);push(o);}
                else {o.contact=list[r].contact+3;push(o);}
            }
        }
        // late ducks (pressed 3 / 6 commands from now)
        if(can_duck) {
            for(const int delay:{3,6}) {
                pixel_option user{};user.wish=in.user_wish;user.crouch=true;user.delay=delay;push(user);
                for(int i=0;i<wish_count;++i) {pixel_option o{};o.wish=wishes[i];o.crouch=true;o.delay=delay;push(o);}
            }
        }
        // Keep a share of the budget for steering toward a hold found too far
        // out for a constant input (below).
        constexpr int steer_reserve=48;
        const int search_budget=std::max(0,budget-steer_reserve);
        const auto after_ledges=std::stable_partition(options.begin(),options.begin()+count,
            [](const auto& o){return o.target.ledge;});
        const int ledge_count=static_cast<int>(after_ledges-options.begin());
        const int start=count>0 ? memory.cursor%count : 0;
        int step=0;
        for(;step<count;++step) {
            if(out.traces>=search_budget || expired()) {out.exhausted=true;break;}
            // Rotating the entire partitioned array could start among the
            // constant keys and exhaust the budget before ANY ledge approach.
            // Rotate within each group instead: finite capture targets first,
            // generic keys second. All targets still get a turn across calls.
            const int index=step<ledge_count ? (start+step)%ledge_count
                : ledge_count+(start+step-ledge_count)%(count-ledge_count);
            const auto& o=options[index];
            consider(run(o));
        }
        memory.cursor=count>0 ? (start+(out.exhausted ? step : 0))%count : 0;
        // 4. Commit late, steer early: a hold a constant key reaches only
        //    beyond the commit window becomes an approach plan toward its
        //    predicted contact point (the face it is held against), which
        //    controls only the normal component and arrives at the contact
        //    command. Accepted only if that forecast holds as well.
        if(!out.best.valid && out.pending.valid && out.pending.option.kind==pixel_option_kind::constant
            && out.traces<budget) {
            const auto& f=out.pending.forecast;
            const float flat=std::hypot(f.normal.x,f.normal.y);
            if(flat>.3f && surf_finite(f.position) && f.ticks<=pixel_approach_horizon) {
                pixel_option o{};o.kind=pixel_option_kind::approach;
                o.crouch=out.pending.option.crouch;o.delay=out.pending.option.delay;
                const math::vector3 n{f.normal.x/flat,f.normal.y/flat,0.f};
                o.target={n,surf_dot(f.position,n),f.position,false};
                o.contact=f.ticks;o.fraction=.5f;
                consider(run(o));
            }
        }
        if(out.best.valid) {out.self=out.best.option.user;memory.pawn=pawn;memory.command=command;memory.last=out.best.option;memory.has_last=true;}
        else {memory.pawn=pawn;memory.command=command;memory.has_last=false;}
        return out;
    }
}

namespace features::movement {
    // World edges of the Edge Bug scanner (edgebug.cpp), copied under its
    // lock. Runs for Edge Bug or Pixel Surf; 0 when the scan is stale (> 750 ms).
    int copy_world_edges(detail::world_edge_segment* out,int capacity);
}
