#pragma once
#include <array>
#include <utility>
#include "edgebug_forecast.hpp"
#include "movement_wish_keys.hpp"
#include "world_edge_indicator.hpp"

namespace features::movement::detail {
    // An approach may plan up to 64 commands ahead, including the ascent, and
    // the lateral distance it may close grows with the fall time the way air
    // strafing does (each command can add up to the 30 u/s cap sideways), not
    // a fixed 64 units off the ballistic path.
    inline constexpr int edge_approach_horizon=64;
    [[nodiscard]] inline float edge_approach_reach(int ticks,float cap) {
        constexpr float dt=1.f/64.f;
        const float n=static_cast<float>(std::max(ticks,0));
        return std::clamp(cap*dt*n*(n+1.f)*.5f,64.f,192.f);
    }

    // Cheap (trace free) ranking for the edge list: commands until the fall
    // reaches the edge height, and how much of the reachable lateral distance
    // the boundary needs. Negative = unreachable. Smaller = better.
    [[nodiscard]] inline float approach_edge_rank(math::vector3 origin,math::vector3 velocity,
        math::vector3 mins,math::vector3 maxs,const world_edge_segment& edge,float gravity,float cap,int horizon)
    {
        const auto n=edge.outward;
        auto tangent=surf_sub(edge.b,edge.a);tangent.z=0.f;
        const float length=std::hypot(tangent.x,tangent.y);
        if(!surf_finite(origin) || !surf_finite(velocity) || !surf_finite(n) || !std::isfinite(length) || length<2.f
            || !std::isfinite(gravity) || gravity<=0.f) return -1.f;
        tangent=tangent*(1.f/length);
        const float height=origin.z-(edge.a.z-.25f);
        if(height<=0.f || height>512.f) return -1.f;
        const float fall_time=(velocity.z+std::sqrt(velocity.z*velocity.z+2.f*gravity*height))/gravity;
        constexpr float dt=1.f/64.f;
        const int ticks=static_cast<int>(std::ceil(fall_time/dt));
        if(ticks<1 || ticks>std::min(horizon,edge_approach_horizon)) return -1.f;
        const float hull_radius=-(n.x*(n.x>=0.f?mins.x:maxs.x)+n.y*(n.y>=0.f?mins.y:maxs.y));
        const float boundary=surf_dot(edge.a,n)+hull_radius;
        const auto ballistic=origin+math::vector3{velocity.x,velocity.y,0.f}*fall_time;
        const float reach=edge_approach_reach(ticks,cap);
        const float need=std::fabs(boundary-surf_dot(ballistic,n));
        const float along=surf_dot(surf_sub(ballistic,edge.a),tangent);
        const float outside=std::max(0.f,std::max(-along,along-length));
        if(need>reach || outside>reach || boundary-surf_dot(origin,n)<=.01f) return -1.f;
        return (need+outside)/reach+static_cast<float>(ticks)*.01f;
    }

    // Why an approach found nothing (telemetry): precheck = unreachable or bad
    // geometry, landed on top, passed the lip, slipped on another contact,
    // ran out of traces.
    enum class approach_fail : std::uint8_t { none, precheck, landed, passed, contact, budget };

    // Free yaw / more spots (2026-10-16): spots along the same edge, relative
    // to the ballistic arrival. The first entry is that arrival (+ the mouse
    // shift); the rest are only tried when it does not catch.
    inline constexpr std::array<float,8> approach_spot_offsets{{16.f,-16.f,40.f,-40.f,8.f,-8.f,28.f,-28.f}};
    // Controller commands the trace free entry presim may run: per call when
    // the caller passes no shared counter, and the budget of a whole search.
    inline constexpr int approach_presim_ticks=1536;
    // Along-edge error weight of a moved spot in the controller cost (the
    // normal error has weight 1 and decides the catch).
    inline float approach_spot_along_weight=.1f;

    struct edge_approach_plan {
        bool valid{};
        approach_fail fail{approach_fail::none};
        float along_shift{}; // spot actually used, relative to the ballistic arrival
        world_edge_segment edge{};
        surf_control control{};
        math::vector3 wish{};
        slip_forecast forecast{};
        int traces{};
        // Presim margin of the chosen entry, units (-1 = traced blind).
        float entry_slack{-1.f};
    };

    // Cross the HULL-expanded edge after touching its top, before the contact
    // tick ends. Preserve tangential momentum when it stays on the finite edge.
    // This predicts a changing control sequence, not one constant strafe key.
    template<class Trace>
    edge_approach_plan approach_edge(math::vector3 origin,math::vector3 velocity,
        math::vector3 mins,math::vector3 maxs,const world_edge_segment& edge,
        float view_yaw,bool quantized,const surf_physics& physics,int horizon,
        int budget,Trace&& trace,float turn_degrees=0.f,bool spread_only=false,
        const math::vector3* spot_reference=nullptr,int* presim_ticks=nullptr)
    {
        edge_approach_plan out{};
        out.fail=approach_fail::precheck;
        const auto n=edge.outward;
        auto tangent=surf_sub(edge.b,edge.a);tangent.z=0.f;
        const float length=std::hypot(tangent.x,tangent.y);
        if(!surf_finite(origin) || !surf_finite(velocity) || !surf_finite(edge.a)
            || !surf_finite(edge.b) || !surf_finite(n) || !surf_finite(mins) || !surf_finite(maxs)
            || !std::isfinite(length) || length<2.f || std::fabs(edge.a.z-edge.b.z)>.1f || std::fabs(n.z)>.01f
            || std::fabs(surf_dot(n,n)-1.f)>.01f || !std::isfinite(view_yaw)
            || !std::isfinite(physics.gravity) || physics.gravity<=0.f
            || !std::isfinite(physics.acceleration) || physics.acceleration<=0.f
            || !std::isfinite(physics.max_speed) || physics.max_speed<=0.f || physics.max_speed>1000.f
            || !std::isfinite(physics.air_wish) || physics.air_wish<=0.f
            || !std::isfinite(physics.friction) || physics.friction<=0.f
            || !std::isfinite(physics.standable) || physics.standable<=0.f || physics.standable>1.f
            || budget<=0 || horizon<=0 || !std::isfinite(turn_degrees)) return out;
        tangent=tangent*(1.f/length);
        if(std::fabs(surf_dot(tangent,n))>.01f) return out;
        // Scanner raises contours .25 units only to prevent drawing z-fighting.
        const float floor_z=edge.a.z-.25f;
        const float height=origin.z-floor_z;
        if(height<=0.f || height>512.f) return out;
        const float fall_time=(velocity.z+std::sqrt(velocity.z*velocity.z+2.f*physics.gravity*height))/physics.gravity;
        constexpr float dt=1.f/64.f;
        if(fall_time<.0001f || fall_time>std::min(horizon,edge_approach_horizon)*dt) return out;
        const int contact_tick=static_cast<int>(std::ceil(fall_time/dt));
        const float hull_radius=-(n.x*(n.x>=0.f?mins.x:maxs.x)+n.y*(n.y>=0.f?mins.y:maxs.y));
        const float boundary=surf_dot(edge.a,n)+hull_radius;
        const float distance=boundary-surf_dot(origin,n);
        if(!std::isfinite(distance) || distance<=.01f || distance>192.f) return out;
        const float ballistic_along=surf_dot(surf_sub(origin+velocity*fall_time,edge.a),tangent);
        const float reach=edge_approach_reach(contact_tick,physics.air_wish);
        // Free yaw: the mouse turn rotates the horizontal travel left until
        // contact by the same angle; where that moves the arrival along the
        // edge is the shift (so a small turn = a small slide of the spot).
        float along_shift=0.f;
        if(turn_degrees!=0.f) {
            const float angle=turn_degrees*std::numbers::pi_v<float>/180.f;
            const math::vector3 travel{velocity.x*fall_time,velocity.y*fall_time,0.f};
            const math::vector3 turned{travel.x*std::cos(angle)-travel.y*std::sin(angle),
                travel.x*std::sin(angle)+travel.y*std::cos(angle),0.f};
            along_shift=std::clamp(surf_dot(surf_sub(turned,travel),tangent),-reach,reach);
            if(!std::isfinite(along_shift) || std::fabs(along_shift)<.05f) along_shift=0.f;
        }
        // Spots along the edge: the mouse-shifted arrival (then half of the
        // shift) and the plain arrival; `spread_only` = a few
        // more along the same lip (second pass, when no edge caught). Each spot is a target the controller
        // below steers the hull onto; the forecast decides which catches.
        // Spot shift and which aims it gets (bit i = aims[i]); the moved spot
        // runs before the plain arrival so it is not starved by the budget.
        std::array<std::pair<float,unsigned>,8> spots{};
        int spot_count=0;
        // Moved spots are relative to the spot the player sees (the current
        // plan's contact), not the ballistic arrival: the controller's own
        // drift puts those apart, and a left turn must move the SEEN spot left.
        const float moved_base=spot_reference && surf_finite(*spot_reference)
            ? surf_dot(surf_sub(*spot_reference,edge.a),tangent) : ballistic_along;
        const auto spot_along=[&](float shift) {
            return std::clamp(shift==0.f ? ballistic_along : moved_base+shift,1.f,length-1.f);
        };
        const auto push_spot=[&](float shift,unsigned aims_mask) {
            const float along=spot_along(shift);
            for(int i=0;i<spot_count;++i)
                if(std::fabs(spot_along(spots[i].first)-along)<2.f) return;
            if(spot_count<static_cast<int>(spots.size())) spots[spot_count++]={shift,aims_mask};
        };
        if(!spread_only) {
            if(along_shift!=0.f) {push_spot(along_shift,0x27u);push_spot(along_shift*.5f,0x21u);}
            push_spot(0.f,0x3Fu);
        } else for(const float offset : approach_spot_offsets) push_spot(along_shift+offset,0x21u);
        bool any_reachable=false;
        approach_fail worst=approach_fail::precheck;
        const auto note=[&](approach_fail fail) {if(static_cast<int>(fail)>static_cast<int>(worst) || worst==approach_fail::precheck) worst=fail;};
        // Steering law of one aim: `target` is crossed at `crossing_time`.
        // `first`/`first_wish` receive the command of tick 1 (null = presim).
        const auto make_controller=[&](math::vector3 target,float crossing_time,int spot,float along,
            surf_control* first,math::vector3* first_wish) {
            return [&,target,crossing_time,spot,along,first,first_wish](int tick,math::vector3 at,math::vector3 vel) {
                air_input air{};
                const float remaining=std::max(dt*.125f,crossing_time-(tick-1)*dt);
                // Match arrival velocity, rather than pull position directly.
                // Tangent correction is zero when the ballistic projection fits.
                // Keep tangent momentum only while it will meet the finite edge.
                // Otherwise close the lateral error before contact as well; normal
                // correction alone requires the player to pre-aim at the marker.
                const float normal_speed=surf_dot(surf_sub(target,at),n)/remaining;
                const float along_at=surf_dot(surf_sub(at,edge.a),tangent);
                const float along_velocity=surf_dot(vel,tangent);
                const float arrival_along=along_at+along_velocity*remaining;
                // A moved spot (free yaw / spread) is steered to along the edge
                // too; the plain arrival spot keeps its tangent momentum.
                const bool moved_spot=spots[spot].first!=0.f;
                const float reachable_along=moved_spot ? along : std::clamp(arrival_along,1.f,length-1.f);
                const bool lateral_correction=moved_spot || arrival_along!=reachable_along;
                const float tangent_speed=lateral_correction ? (reachable_along-along_at)/remaining : along_velocity;
                math::vector3 desired=n*normal_speed+tangent*tangent_speed;desired.z=0.f;
                auto change=surf_sub(desired,{vel.x,vel.y,0});
                float gain=std::hypot(change.x,change.y);
                math::vector3 wish{};surf_control control{};
                // Full-strength directions or neutral only, never a fractional
                // strength. Telemetry: every edge-approach tick mispredicted by one
                // tick of full air accel (mean_xy ~0.75) and never caught, while
                // full-strength steered inputs predicted at ~0.00 - the server
                // does not apply partial pulses/analog the way the model assumed.
                // Fine correction comes from direction instead: the air add-cap
                // (wishcap - v.wish) makes the gain depend on the angle to the
                // current velocity, so a refined heading resolves small changes
                // without a partial input.
                if(gain>.001f) {
                    const math::vector3 flat{vel.x,vel.y,0.f};
                    // Normal error dominates; tangential drift only breaks ties.
                    // Off the edge end the lateral error must close; a moved spot only
                    // leans toward its point, the normal still owns the catch.
                    const float along_weight=lateral_correction ? (moved_spot && arrival_along==std::clamp(arrival_along,1.f,length-1.f) ? approach_spot_along_weight : 1.f) : .01f;
                    const auto cost=[&](math::vector3 result) {
                        const auto error=surf_sub(desired,result);
                        const float normal=surf_dot(error,n),lateral=surf_dot(error,tangent);
                        return normal*normal+along_weight*lateral*lateral;
                    };
                    float best_error=cost(flat);
                    float best_yaw=-1.f;
                    // The key combination only matters for the command that is
                    // sent (tick 1); a quantized command always carries the exact
                    // world direction at full strength, so later ticks skip it.
                    const bool need_option=!quantized || tick==1;
                    const auto evaluate=[&](float yaw) {
                        const math::vector3 direction{std::cos(yaw),std::sin(yaw),0.f};
                        surf_control option{};
                        if(need_option) {
                            // Quantized: full-strength W/A/S/D combination nearest the
                            // camera (<= 22.5 deg of command yaw), like Pixel Surf.
                            option=quantized ? encoding_control(encode_world_direction(direction,view_yaw))
                                : make_surf_control(direction.x,direction.y,view_yaw,false);
                            // Full tick, never a pulse: the caller rotates the command
                            // angle by yaw_delta (see apply_steering).
                            option.release_when=0.f;
                        }
                        air_input trial{};
                        trial.wish_dir=direction;trial.accelerate=physics.acceleration;
                        trial.max_wishspeed=physics.air_wish;trial.friction=physics.friction;
                        trial.max_speed=physics.max_speed*(quantized?1.f:std::min(1.f,std::hypot(option.forward,option.left)));
                        trial.duration=1.f;
                        auto result=flat;trial.apply(result,dt);
                        const float error=cost(result);
                        if(error+.0001f<best_error) {
                            best_error=error;air=trial;wish=direction;control=option;best_yaw=yaw;
                        }
                    };
                    constexpr float step=std::numbers::pi_v<float>/16.f;
                    for(int i=0;i<32;++i) evaluate(static_cast<float>(i)*step);
                    // Refine around the coarse winner; gain changes steeply with
                    // the angle to velocity, so the fine angle carries the precision.
                    if(best_yaw>=0.f) {
                        const float center=best_yaw;
                        for(int i=-16;i<=16;++i) evaluate(center+static_cast<float>(i)*step/16.f);
                        const float fine=best_yaw;
                        for(int i=-8;i<=8;++i) evaluate(fine+static_cast<float>(i)*step/128.f);
                    }
                }
                if(tick==1 && first) {*first=control;if(first_wish) *first_wish=wish;}
                return air;
            };
        };
        // Entry presim (2026-11-15): the same steering law without traces, on
        // the ideal lip (floor plane up to the hull boundary). It tells where in
        // the contact tick an aim really enters: the hull must still be over the
        // floor when the feet reach it (`before`) and fully past the boundary
        // when the tick ends (`after`). Telemetry had most edges die on `budget`
        // and `landed`: six blind aims of ~100 traces each starved the list.
        // Now only aims that enter are traced, the most centred first.
        struct entry_presim {
            int kind{};    // 0 unknown (no presim budget), 1 enters, 2 lands short, 3 already past, 4 lands a tick early
            float slack{}; // enters: units to spare on the tighter side
            float error{}; // short / past: units
        };
        int local_presim=approach_presim_ticks;
        int& presim_left=presim_ticks ? *presim_ticks : local_presim;
        const auto presim=[&](math::vector3 target,float crossing_time,int spot,float along) {
            entry_presim result{};
            auto at=origin;auto vel=velocity;
            const auto steer=make_controller(target,crossing_time,spot,along,nullptr,nullptr);
            for(int tick=1;tick<=contact_tick+1;++tick) {
                if(presim_left<=0) return result;
                --presim_left;
                const auto air=steer(tick,at,vel);
                vel.z-=physics.gravity*dt*.5f;
                const auto deferred=air.apply_before_move(vel,dt);
                const auto end=at+vel*dt;
                if(vel.z<0.f && at.z>floor_z && end.z<=floor_z) {
                    const float fraction=(at.z-floor_z)/(at.z-end.z);
                    const auto contact=at+surf_sub(end,at)*fraction;
                    const float before=boundary-surf_dot(contact,n);
                    if(before<0.f) {result.kind=3;result.error=-before;return result;}
                    const float after=surf_dot(vel,n)*dt*(1.f-fraction)-before;
                    if(after<=0.f) {result.kind=2;result.error=-after;return result;}
                    result.kind=1;result.slack=std::min(before,after);return result;
                }
                at=end;vel=vel+deferred;vel.z-=physics.gravity*dt*.5f;
                // Ground categorization: feet within 2 units of the top with the
                // hull still over it is a landing the tick before the contact.
                if(at.z>=floor_z && at.z-floor_z<=2.f && surf_dot(at,n)<boundary) {result.kind=4;return result;}
            }
            return result;
        };
        // What the presim rejected; reported only when no traced forecast failed.
        approach_fail soft=approach_fail::precheck;
        // Traced forecast of one aim; true = `out` holds the plan.
        const auto run=[&](math::vector3 target,float crossing_time,int spot,float along) {
            surf_control first{};math::vector3 first_wish{};
            const int left=budget-out.traces;
            const auto forecast=forecast_slip(origin,velocity,physics.gravity,physics.standable,{},
                std::min(horizon,contact_tick+1),left,trace,trace,{},0.f,
                make_controller(target,crossing_time,spot,along,&first,&first_wish));
            out.traces+=forecast.traces;
            if(!forecast.hit) {
                note(forecast.landed ? approach_fail::landed : forecast.traces>=left ? approach_fail::budget : approach_fail::passed);
                return false;
            }
            if(!forecast.contact_valid || forecast.path_count<2
                || forecast.contact_normal.z<.98f || std::fabs(forecast.contact_position.z-floor_z)>.5f) {note(approach_fail::contact);return false;}
            const float lateral=surf_dot(surf_sub(forecast.contact_position,edge.a),tangent);
            if(lateral<0.f || lateral>length || std::fabs(surf_dot(forecast.contact_position,n)-boundary)>8.f) {note(approach_fail::contact);return false;}
            out.valid=true;out.fail=approach_fail::none;out.along_shift=spots[spot].first;
            out.edge=edge;out.control=first;out.wish=first_wish;out.forecast=forecast;
            return true;
        };
        for(int spot=0;spot<spot_count;++spot) {
            const float along=spot_along(spots[spot].first);
            const auto goal=edge.a+tangent*along+n*hull_radius;
            if(!surf_finite(goal) || std::hypot(goal.x-origin.x-velocity.x*fall_time,goal.y-origin.y-velocity.y*fall_time)
                >reach) continue;
            any_reachable=true;
            // Aim points inside the contact tick; the last one nudges just past the
            // hull boundary. The presim says which of them enter and how centred.
            constexpr std::array<std::pair<float,float>,6> aims{{
                {.5f,0.f},{.25f,0.f},{.75f,0.f},{.1f,0.f},{.9f,0.f},{.5f,.05f}}};
            const auto time_of=[&](float fraction) {return fall_time+(contact_tick*dt-fall_time)*fraction;};
            struct pick {float slack{};math::vector3 target{};float time{};};
            std::array<pick,8> picks{};
            int pick_count=0;
            const auto add_pick=[&](float slack,math::vector3 target,float time) {
                if(pick_count<static_cast<int>(picks.size())) picks[pick_count++]={slack,target,time};
            };
            entry_presim centre{};
            // Secondary spots only get the middle aim and the nudge past the boundary
            // (mask 0x21); the moved free yaw spot also the early/late aims.
            for(int aim=0;aim<static_cast<int>(aims.size());++aim) {
                const auto [fraction,margin]=aims[aim];
                if(!(spots[spot].second>>aim & 1u)) continue;
                const auto target=goal+n*margin;
                const auto entry=presim(target,time_of(fraction),spot,along);
                if(aim==0) centre=entry;
                // The fall itself lands a tick early over this lip: its timing
                // does not depend on the aim, so the other aims land as well.
                if(aim==0 && entry.kind==4) {if(soft==approach_fail::precheck) soft=approach_fail::landed;break;}
                // No presim budget left: trace the aim blind, as before.
                if(entry.kind==0) add_pick(-1.f,target,time_of(fraction));
                else if(entry.kind==1) add_pick(entry.slack,target,time_of(fraction));
                else if(soft==approach_fail::precheck) soft=entry.kind==3 ? approach_fail::passed : approach_fail::landed;
            }
            // No fixed aim enters: move the middle aim by what the entry missed
            // (short = further out, past = further in) until it does.
            if(pick_count==0 && (centre.kind==2 || centre.kind==3)) {
                float margin=0.f;
                auto entry=centre;
                for(int i=0;i<3 && (entry.kind==2 || entry.kind==3);++i) {
                    margin=std::clamp(margin+(entry.kind==2 ? entry.error+.02f : -entry.error-.02f),-4.f,4.f);
                    entry=presim(goal+n*margin,time_of(.5f),spot,along);
                }
                if(entry.kind==1) add_pick(entry.slack,goal+n*margin,time_of(.5f));
            }
            // Most centred entry first: the widest margin survives the most
            // drift between this plan and the commands that fly it.
            std::stable_sort(picks.begin(),picks.begin()+pick_count,[](const pick& a,const pick& b){return a.slack>b.slack;});
            for(int i=0;i<pick_count;++i) {
                if(out.traces>=budget) {note(approach_fail::budget);break;}
                if(run(picks[i].target,picks[i].time,spot,along)) {out.entry_slack=picks[i].slack;return out;}
            }
        }
        out.fail=any_reachable ? (worst!=approach_fail::precheck ? worst : soft) : approach_fail::precheck;
        return out;
    }
}
