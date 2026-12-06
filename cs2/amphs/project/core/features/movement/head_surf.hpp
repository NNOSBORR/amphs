#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>

// Headsurf (2026-10-16): the pixel catch on the HEAD of another player.
//
// RE (server.dll build 10-14, head_re/ in D:\ida_work\cs2_20261014):
//  - TracePlayerBBox 0xad5df0: world trace first, then every cached player
//    box (sv_use_playercache 1) through sub_180AB3200 -> sub_18146F150: the
//    centre of the moving hull as a RAY against the other pawn's AABB grown by
//    our half extents, eps 1/32. No SAT skin: a plane both ends of the ray are
//    outside of is a miss (strict), the entry is pulled back by eps along the
//    entering axis, the normal is the pure axis of the latest entry.
//  - IsStandable 0xacaf40: a pawn underneath is standable (enemy, or
//    teammate with mp_solid_teammates != 0 and the hulls apart in z) - the
//    head is a floor once Categorize sees it.
//  - So a hover needs, every tick: the hull overlapping the box laterally at
//    the start of the move (the +z entry happens while still over the head)
//    and OUTSIDE at the end (Categorize's vertical trace misses). Over a
//    standing player that is one tick (the hull left the head). Over a player
//    that MOVES at our speed, its next move brings the head back under us:
//    steady hover with the pixel signature, z = top + 1/16, vz -6.21875
//    (python model scratchpad/head/pbox.py on cs2_move_sim: 400/400 ticks at
//    250 u/s, 243 ticks with 0.5 u/s mismatch, stationary max 1 tick).
//  - Window of the overlap e (along the face we leave through, at the start
//    of our move): eps + f*vn*dt < e < vn*dt, f = z entry fraction (~0.16
//    while hovering), vn = our outward speed. Relative drift per tick is
//    (u_n - v_n)*dt: velocity matched to the target's.
//
// Pure math, no engine calls (impl/head_surf.cpp feeds it). Expects
// math::vector3 (x, y, z, brace init) from the includer.
namespace features::movement::detail {
    inline constexpr float head_eps=1.f/32.f;            // sub_180AB3200 -> 0x3D000000
    inline constexpr float head_skin=1.f/32.f;           // TryPlayerMove clip / push
    inline constexpr float head_dt=1.f/64.f;
    inline constexpr float head_standable=.7f;
    inline constexpr float head_entry_fraction=.16f;     // z entry fraction while hovering (1/32 of 12.47/64)
    inline constexpr float head_hover_vz_low=-8.f, head_hover_vz_high=.5f;
    inline constexpr float head_hover_dz_low=-.1f, head_hover_dz_high=.25f;
    inline constexpr float head_reach_xy=96.f;           // centre to centre, target search
    inline constexpr float head_reach_above=160.f;       // our feet above the head top
    inline constexpr float head_reach_below=.5f;         // .. or this far under it (hovering)
    inline constexpr int head_required=4, head_required_hovering=12;
    inline constexpr int head_min_horizon=6, head_horizon_tail=8, head_max_horizon=40;
    inline constexpr int head_yaw_steps=72;
    inline constexpr float head_brake_safety=.7f;
    inline constexpr float head_tangent_keep=8.f;        // keep this much overlap along the face
    inline constexpr float head_tangent_gain=2.f;        // 1/s, centring along the face
    inline constexpr float head_moving_speed=10.f;       // target outward speed that can carry a hover
    inline constexpr float head_still_lead=.9f;          // standing target: plan the edge this early
    inline constexpr float head_slow_margin=1.f;         // u/s under the target the servo may ask for

    [[nodiscard]] inline bool head_finite(const math::vector3& v) {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    }
    [[nodiscard]] inline float head_get(const math::vector3& v,int i) { return i==0 ? v.x : i==1 ? v.y : v.z; }
    inline void head_set(math::vector3& v,int i,float f) { (i==0 ? v.x : i==1 ? v.y : v.z)=f; }

    struct head_box { math::vector3 mins{}, maxs{}; };   // absolute AABB of the other pawn
    struct head_hull { math::vector3 mins{-16.f,-16.f,0.f}, maxs{16.f,16.f,72.f}; };
    [[nodiscard]] inline head_box head_box_at(math::vector3 origin,math::vector3 mins,math::vector3 maxs) {
        return {{origin.x+mins.x,origin.y+mins.y,origin.z+mins.z},{origin.x+maxs.x,origin.y+maxs.y,origin.z+maxs.z}};
    }
    [[nodiscard]] inline head_box head_box_moved(const head_box& b,math::vector3 d) {
        return {{b.mins.x+d.x,b.mins.y+d.y,b.mins.z+d.z},{b.maxs.x+d.x,b.maxs.y+d.y,b.maxs.z+d.z}};
    }

    // ------------------------------------------------------------- slab test
    // sub_18146F150(start, delta, mins, maxs, eps, out): planes 0..2 = min
    // faces, 3..5 = max faces. axis = the plane of the latest entry.
    struct head_slab { bool hit{}; float enter{-1.f}; int axis{-1}; bool start_solid{}; };
    [[nodiscard]] inline head_slab head_slab_test(math::vector3 s,math::vector3 d,math::vector3 lo,math::vector3 hi,float eps=head_eps) {
        head_slab r{};
        float enter=-1.f,exit=1.f;
        bool solid=true;
        int axis=-1;
        for(int k=0;k<6;++k) {
            const int i=k%3;
            float a{},b{};
            if(k<3) {a=head_get(lo,i)-head_get(s,i);b=a-head_get(d,i);}
            else {a=head_get(s,i)-head_get(hi,i);b=a+head_get(d,i);}
            if(a>0.f && b>0.f) return r;            // both ends outside this plane
            if(a>0.f || b>0.f) {
                if(a>0.f) solid=false;
                const float span=a-b;
                if(a<=b) {
                    const float t=(a+eps)/span;
                    if(exit>t) {exit=t;if(axis<0) axis=k;}
                } else {
                    const float t=std::max(0.f,a-eps)/span;
                    if(t>enter) {enter=t;axis=k;}
                }
            }
        }
        r.start_solid=solid;r.enter=enter;r.axis=axis;
        r.hit=solid || (exit>enter && enter>=0.f);
        return r;
    }

    struct head_trace_result { bool hit{}, start_solid{}; float fraction{1.f}; math::vector3 normal{}; };
    // TracePlayerBBox against one player box (sub_180AB3200).
    [[nodiscard]] inline head_trace_result head_trace(math::vector3 start,math::vector3 end,const head_hull& hull,const head_box& box) {
        head_trace_result out{};
        const math::vector3 c{(hull.mins.x+hull.maxs.x)*.5f,(hull.mins.y+hull.maxs.y)*.5f,(hull.mins.z+hull.maxs.z)*.5f};
        const math::vector3 h{hull.maxs.x-c.x,hull.maxs.y-c.y,hull.maxs.z-c.z};
        const math::vector3 s{start.x+c.x,start.y+c.y,start.z+c.z};
        const math::vector3 d{end.x-start.x,end.y-start.y,end.z-start.z};
        const auto r=head_slab_test(s,d,{box.mins.x-h.x,box.mins.y-h.y,box.mins.z-h.z},{box.maxs.x+h.x,box.maxs.y+h.y,box.maxs.z+h.z});
        if(!r.hit || r.axis<0) return out;
        out.hit=true;out.start_solid=r.start_solid;
        out.fraction=r.start_solid ? 0.f : r.enter;
        head_set(out.normal,r.axis%3,r.axis<=2 ? -1.f : 1.f);
        return out;
    }

    // ---------------------------------------------------------------- one tick
    struct head_physics { float gravity{800.f}, air_accel{12.f}, max_speed{250.f}, air_wish{30.f}, friction{1.f}; };
    struct head_body { math::vector3 origin{}, velocity{}; };
    struct head_step_result { bool grounded{}, clipped{}, side{}, start_solid{}; };

    [[nodiscard]] inline float head_dot(math::vector3 a,math::vector3 b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
    [[nodiscard]] inline float head_length(math::vector3 a) { return std::sqrt(head_dot(a,a)); }

    // TryPlayerMove (server 0xadf030, python try_player_move) with only the
    // player box: 4 bumps, 1 plane = clip + 1/32 and the next end pushed 1/32
    // along the normal, multi-plane clip/crease, air stuck rule. Without the
    // jump-precision z grid (<= 1/128).
    inline void head_try_move(head_body& b,const head_hull& hull,const head_box& box,head_step_result& res) {
        math::vector3 v=b.velocity,ov=v;
        const math::vector3 primal=v;
        float tl=head_dt,allfrac=0.f;
        const float vmax=std::max(1.f,head_length(v));
        std::array<math::vector3,5> planes{};
        int count=0,loop_planes=0;
        const auto zero=[&] { v={0.f,0.f,0.f}; };
        for(int bump=0;bump<4;++bump) {
            const float speed=head_length(v);
            if(speed==0.f) break;
            math::vector3 end{b.origin.x+v.x*tl,b.origin.y+v.y*tl,b.origin.z+v.z*tl};
            if(count==1) end={end.x+planes[0].x*head_skin,end.y+planes[0].y*head_skin,end.z+planes[0].z*head_skin};
            const auto tr=head_trace(b.origin,end,hull,box);
            float frac=tr.fraction;
            if(tr.start_solid) res.start_solid=true;
            if(allfrac==0.f && frac<1.f && speed*tl>=head_skin && frac*speed*tl<head_skin) frac=0.f;
            if(frac*vmax>head_skin) {
                b.origin={b.origin.x+(end.x-b.origin.x)*frac,b.origin.y+(end.y-b.origin.y)*frac,b.origin.z+(end.z-b.origin.z)*frac};
                ov=v;count=0;loop_planes=0;
            }
            allfrac+=frac;
            if(frac>=1.f) break;
            if(frac==tr.fraction) tl-=tr.fraction*tl;
            const auto n=tr.normal;
            if(n.z>=head_standable) res.clipped=true; else res.side=true;
            if(count>=5 || (v.z<0.f && n.z>=head_standable && !tr.start_solid && std::hypot(v.x,v.y)<1.f)) {zero();break;}
            planes[count++]=n;++loop_planes;
            if(count==1) {
                const float back=std::max(-head_dot(n,ov),0.f)+head_skin;
                v={ov.x+n.x*back,ov.y+n.y*back,ov.z+n.z*back};
                ov=v;
            } else {
                bool found=false;
                for(int i=0;i<count && !found;++i) {
                    const auto& ni=planes[i];
                    const float back=std::max(-head_dot(ov,ni),0.f)+head_skin;
                    v={ov.x+ni.x*back,ov.y+ni.y*back,ov.z+ni.z*back};
                    bool ok=true;
                    for(int j=0;j<count;++j) if(j!=i && head_dot(v,planes[j])<0.f) {ok=false;break;}
                    found=ok;
                }
                if(!found) {
                    if(count!=2) {zero();break;}
                    const auto& a=planes[0];const auto& c=planes[1];
                    math::vector3 dir{a.y*c.z-a.z*c.y,a.z*c.x-a.x*c.z,a.x*c.y-a.y*c.x};
                    const float l=head_length(dir);
                    if(!(l>0.f)) {zero();break;}
                    dir={dir.x/l,dir.y/l,dir.z/l};
                    const float k=head_dot(dir,v);
                    v={dir.x*k,dir.y*k,dir.z*k};
                }
                if(head_dot(v,primal)<=0.f) {zero();break;}
            }
        }
        if(allfrac==0.f && loop_planes>0) zero();
        b.velocity=v;
    }

    // Categorize against the box: origin+4 -> origin-2 with maxs.z-4; a +z hit
    // is ground (a pawn is standable, IsStandable 0xacaf40).
    [[nodiscard]] inline bool head_categorize(head_body& b,const head_hull& hull,const head_box& box) {
        if(b.velocity.z>140.f) return false;
        head_hull h=hull;h.maxs.z-=4.f;
        const auto tr=head_trace({b.origin.x,b.origin.y,b.origin.z+4.f},{b.origin.x,b.origin.y,b.origin.z-2.f},h,box);
        if(!tr.hit || tr.start_solid || tr.normal.z<head_standable) return false;
        b.velocity.z=0.f;
        return true;
    }

    // AirMove (AirAccelerate half now / half deferred, gravity halves) + TPM +
    // Categorize. wish = horizontal unit direction (zero = no keys).
    [[nodiscard]] inline head_step_result head_air_step(head_body& b,const head_hull& hull,const head_box& box,
        math::vector3 wish,float wishspeed,const head_physics& ph)
    {
        head_step_result res{};
        math::vector3 deferred{};
        const float cap=std::min(wishspeed,ph.air_wish);
        const float add=cap-head_dot(b.velocity,wish);
        if(wishspeed>0.f && add>0.f) {
            const float acc=wishspeed*ph.air_accel*ph.friction*head_dt;
            const float half=acc*.5f;
            float now{};
            if(half<=add) {
                now=half;
                const float later=acc<=add ? half : add-half;
                deferred={wish.x*later,wish.y*later,0.f};
            } else now=add;
            b.velocity={b.velocity.x+wish.x*now,b.velocity.y+wish.y*now,b.velocity.z};
        }
        const float g_half=ph.gravity*head_dt*.5f;
        b.velocity.z-=g_half;deferred.z-=g_half;
        head_try_move(b,hull,box,res);
        b.velocity={b.velocity.x+deferred.x,b.velocity.y+deferred.y,b.velocity.z+deferred.z};
        res.grounded=head_categorize(b,hull,box);
        return res;
    }

    // Velocity after one tick of air accel along wish (both halves).
    [[nodiscard]] inline math::vector3 head_accel(math::vector3 v,math::vector3 wish,float wishspeed,const head_physics& ph) {
        const float cap=std::min(wishspeed,ph.air_wish);
        const float add=cap-head_dot(v,wish);
        if(!(wishspeed>0.f) || !(add>0.f)) return v;
        const float a=std::min(add,wishspeed*ph.air_accel*ph.friction*head_dt);
        return {v.x+wish.x*a,v.y+wish.y*a,v.z};
    }

    // ------------------------------------------------------------------- faces
    // face 0 +x, 1 -x, 2 +y, 3 -y (outward normal of the box side we leave through).
    [[nodiscard]] inline math::vector3 head_face_normal(int face) {
        constexpr std::array<std::array<float,2>,4> n{{{1.f,0.f},{-1.f,0.f},{0.f,1.f},{0.f,-1.f}}};
        return {n[face&3][0],n[face&3][1],0.f};
    }
    [[nodiscard]] inline float head_extent(math::vector3 n,const head_hull& hull) {
        return n.x>0.f ? -hull.mins.x : n.x<0.f ? hull.maxs.x : n.y>0.f ? -hull.mins.y : hull.maxs.y;
    }
    // Overlap of our hull with the box along face n (> 0 = still over the head).
    [[nodiscard]] inline float head_overlap(int face,math::vector3 origin,const head_hull& hull,const head_box& box) {
        const auto n=head_face_normal(face);
        const float plane=n.x>0.f ? box.maxs.x : n.x<0.f ? -box.mins.x : n.y>0.f ? box.maxs.y : -box.mins.y;
        return plane-(origin.x*n.x+origin.y*n.y-head_extent(n,hull));
    }
    // Window of the overlap at the start of a crossing move with outward speed vn.
    struct head_window { float low{}, high{}; [[nodiscard]] bool valid() const { return high>low; } };
    [[nodiscard]] inline head_window head_overlap_window(float vn,float fraction=head_entry_fraction) {
        return {head_eps+fraction*vn*head_dt,vn*head_dt};
    }
    // Face we would leave through: the one the target runs toward when it
    // moves, else the side of the box we are nearest to.
    [[nodiscard]] inline int head_pick_face(math::vector3 target_velocity,math::vector3 origin,const head_box& box) {
        const float speed=std::hypot(target_velocity.x,target_velocity.y);
        if(speed>20.f) {
            if(std::fabs(target_velocity.x)>=std::fabs(target_velocity.y)) return target_velocity.x>=0.f ? 0 : 1;
            return target_velocity.y>=0.f ? 2 : 3;
        }
        const float cx=(box.mins.x+box.maxs.x)*.5f,cy=(box.mins.y+box.maxs.y)*.5f;
        const float dx=origin.x-cx,dy=origin.y-cy;
        if(std::fabs(dx)>=std::fabs(dy)) return dx>=0.f ? 0 : 1;
        return dy>=0.f ? 2 : 3;
    }

    // Ticks until the feet come down to the head top (free fall), -1 = never.
    [[nodiscard]] inline int head_ticks_to_top(float height,float vz,float gravity) {
        if(!std::isfinite(height) || !std::isfinite(vz) || !(gravity>0.f)) return -1;
        if(height<=head_hover_dz_high) return 0;
        float z=height,v=vz;
        for(int i=1;i<=64;++i) {
            v-=gravity*head_dt*.5f;z+=v*head_dt;v-=gravity*head_dt*.5f;
            if(z<=head_hover_dz_high) return i;
        }
        return -1;
    }
    // The move in which the feet cross top + eps (the +z entry of the slab):
    // step index (1-based, free fall, gravity halves around the move) and the
    // entry fraction inside it. Hovering (dz 1/16, vz -6.22): step 1, f 0.16.
    struct head_crossing { int step{-1}; float fraction{head_entry_fraction}; };
    [[nodiscard]] inline head_crossing head_find_crossing(float height,float vz,float gravity) {
        head_crossing c{};
        if(!std::isfinite(height) || !std::isfinite(vz) || !(gravity>0.f)) return c;
        float z=height,v=vz;
        for(int i=1;i<=64;++i) {
            v-=gravity*head_dt*.5f;
            const float end=z+v*head_dt;
            if(z>head_eps && end<head_eps) {c.step=i;c.fraction=(z-head_eps)/(z-end);return c;}
            if(z<=head_eps) {c.step=i;c.fraction=0.f;return c;}
            z=end;v-=gravity*head_dt*.5f;
        }
        return c;
    }

    // ------------------------------------------------------------------ policy
    // Servo on the overlap: next trace overlap e' = e - (vn - un)*dt; aim it at
    // low + lambda*(high - low) of the window of the target's own speed (the
    // steady state, vn = un), deadbeat scaled by gain and capped by the
    // braking curve; along the face match the target and keep >= 8 u overlap.
    struct head_policy { int face{}; float lambda{.5f}; float gain{1.f}; };
    inline constexpr std::array<float,3> head_policy_lambdas{.5f,.35f,.65f};
    inline constexpr std::array<float,2> head_policy_gains{1.f,.5f};

    // Best wish yaw (radians) of head_yaw_steps + "no keys" for the wanted
    // velocity after the tick, refined to 0.25 deg around the best. The error
    // along the face normal n dominates (the hover drifts out of a ~v*dt
    // window); along the face it is cheap (+-16 u of slack): a key a bit past
    // 90 deg from the velocity brakes vn by any small amount at the cost of a
    // sideways kick the next ticks take back - full keys only
    // (sv_quantize_movement_input), the angle is the throttle. Returns false
    // = no keys.
    inline constexpr float head_tangent_weight=.003f;
    inline constexpr float head_tangent_edge_weight=.08f;    // at the side limit of the head
    struct head_want { math::vector3 velocity{}; float tangent_weight{head_tangent_weight}; };
    [[nodiscard]] inline bool head_best_wish(math::vector3 v,const head_want& want,math::vector3 n,const head_physics& ph,float& yaw_out) {
        const math::vector3 t{-n.y,n.x,0.f};
        const auto cost=[&](math::vector3 a) {
            const float dx=a.x-want.velocity.x,dy=a.y-want.velocity.y;
            const float en=dx*n.x+dy*n.y,et=dx*t.x+dy*t.y;
            return en*en+want.tangent_weight*et*et;
        };
        const auto at=[&](float yaw) { return cost(head_accel(v,{std::cos(yaw),std::sin(yaw),0.f},ph.max_speed,ph)); };
        const float none=cost(v);
        constexpr float step=2.f*std::numbers::pi_v<float>/static_cast<float>(head_yaw_steps);
        float coarse=0.f,coarse_cost=std::numeric_limits<float>::max();
        for(int i=0;i<head_yaw_steps;++i) {
            const float yaw=static_cast<float>(i)*step;
            const float c=at(yaw);
            if(c<coarse_cost) {coarse_cost=c;coarse=yaw;}
        }
        constexpr float fine=.25f*std::numbers::pi_v<float>/180.f;
        float refined=coarse,refined_cost=coarse_cost;
        for(int i=-10;i<=10;++i) {
            const float yaw=coarse+static_cast<float>(i)*fine;
            const float c=at(yaw);
            if(c<refined_cost) {refined_cost=c;refined=yaw;}
        }
        if(!(refined_cost<none-1.e-6f)) return false;
        yaw_out=refined;
        return true;
    }
    [[nodiscard]] inline head_want head_policy_velocity(const head_policy& p,const head_body& b,const head_hull& hull,
        const head_box& box,math::vector3 target_velocity,const head_physics& ph)
    {
        const auto n=head_face_normal(p.face);
        const math::vector3 t{-n.y,n.x,0.f};
        const float un=target_velocity.x*n.x+target_velocity.y*n.y;
        const float ut=target_velocity.x*t.x+target_velocity.y*t.y;
        // Moving target: its own outward speed (steady state). Standing (or
        // walking back into us): only the one-tick catch exists - keep our
        // timing of the crossing tick.
        const bool moving=un>head_moving_speed;
        const float e=head_overlap(p.face,b.origin,hull,box);
        const auto cross=head_find_crossing(b.origin.z-box.maxs.z,b.velocity.z,ph.gravity);
        // Along the face: stay over the head. Rotating the velocity is cheap
        // (a key across it adds 30 u/s), so the tangent follows the target
        // with a position servo, weighted up near the side limit.
        const float cx=(box.mins.x+box.maxs.x)*.5f,cy=(box.mins.y+box.maxs.y)*.5f;
        const float ct=(b.origin.x-cx)*t.x+(b.origin.y-cy)*t.y;
        const float half=(std::fabs(t.x)*(box.maxs.x-box.mins.x)+std::fabs(t.y)*(box.maxs.y-box.mins.y))*.5f+head_extent(t,hull)-head_tangent_keep;
        float vt=ut-head_tangent_gain*ct;
        if(std::fabs(ct)>half) vt-=(ct>0.f ? 1.f : -1.f)*10.f*(std::fabs(ct)-half);
        const float edge=std::clamp((std::fabs(ct)-(half-6.f))/6.f,0.f,1.f);
        const float weight=head_tangent_weight+head_tangent_edge_weight*edge;
        if(!moving) {
            // Standing target: one tick, the crossing one. Reach the edge
            // exactly then - constant vn over the step-1 ticks before the
            // crossing move: e - goal(vn) = vn*(step-1)/64 with goal =
            // eps(1-l) + vn/64*(f + l(1-f)). Planned 10% early: later
            // corrections can only brake.
            const int ticks=std::max(cross.step-1,0);
            const float f=cross.fraction,l=p.lambda;
            float vn=64.f*(e-head_eps*(1.f-l))/(static_cast<float>(ticks)*head_still_lead+f+l*(1.f-f));
            vn=std::max(vn,un+head_eps*64.f*1.5f);
            return {{n.x*vn+t.x*vt,n.y*vn+t.y*vt,0.f},weight};
        }
        const float base=un;
        // Window of the next crossing (entry from a fall: its own fraction).
        const auto win=head_overlap_window(base,cross.step>0 ? cross.fraction : head_entry_fraction);
        const float goal=win.low+p.lambda*(win.high-win.low);
        const float err=e-goal;     // > 0: too deep over the head, leave faster
        const float accel=ph.max_speed*ph.air_accel*ph.friction;   // u/s^2
        // Asymmetric actuator: the air accel brakes vn by up to 47 u/s a tick
        // but raises it by ~0.9 u/s a tick at 250 (cap 30 on v.w) - once slower
        // than the target the hover is lost (it runs out under us and we land
        // on the head). So arrive from ABOVE the target's speed, brake on the
        // braking curve, and never ask for less than un - head_slow_margin.
        float rel=p.gain*err*64.f;
        const float braking=head_brake_safety*std::sqrt(2.f*accel*std::fabs(err));
        if(rel>braking) rel=braking;
        rel=std::max(rel,-head_slow_margin);
        const float vn=base+rel;
        return {{n.x*vn+t.x*vt,n.y*vn+t.y*vt,0.f},weight};
    }

    // ----------------------------------------------------------------- tracker
    enum class head_status : std::uint8_t { none, catched, landed, fell };
    struct head_tracker {
        float top{};
        int required{head_required};
        int streak{}, ticks{}, first_catch{-1}, catches{};
        head_status status{head_status::none};
        head_body first{};
        // true = keep simulating.
        bool feed(int i,const head_body& b,const head_step_result& r) {
            ticks=i+1;
            if(i==0) first=b;
            if(!head_finite(b.origin) || !head_finite(b.velocity)) {status=head_status::fell;return false;}
            if(r.grounded) {status=head_status::landed;return false;}
            const float dz=b.origin.z-top;
            const bool hover=r.clipped && b.velocity.z>=head_hover_vz_low && b.velocity.z<=head_hover_vz_high
                && dz>=head_hover_dz_low && dz<=head_hover_dz_high;
            if(hover) {
                ++catches;
                if(first_catch<0) first_catch=i;
                if(++streak>=required) {status=head_status::catched;return false;}
                return true;
            }
            if(streak>0 || dz<-2.f) {status=head_status::fell;return false;}
            return true;
        }
        void finish(int horizon) { if(status==head_status::none && streak>=2 && ticks>=horizon) status=head_status::catched; }
    };

    [[nodiscard]] inline int head_horizon(int to_top,int required) {
        return std::clamp(std::max(head_min_horizon,std::max(to_top,0)+required)+head_horizon_tail,head_min_horizon,head_max_horizon);
    }

    // One simulated run of a policy: box moving at target_velocity every tick
    // (before our move when target_first). Returns the first tick's wish.
    struct head_run {
        head_policy policy{};
        head_status status{};
        int first_catch{-1}, streak{}, catches{}, ticks{};
        bool first_keys{}; float first_yaw{};
        head_body first{};
        bool first_hover{};          // tick 0 ends hovering (order learning)
    };
    [[nodiscard]] inline head_run head_simulate(const head_policy& policy,head_body body,const head_hull& hull,head_box box,
        math::vector3 target_velocity,bool target_first,const head_physics& ph,int horizon,int required)
    {
        head_run run{};
        run.policy=policy;
        head_tracker tracker{};
        tracker.top=box.maxs.z;tracker.required=required;
        const math::vector3 step{target_velocity.x*head_dt,target_velocity.y*head_dt,0.f};
        for(int i=0;i<horizon;++i) {
            if(target_first) box=head_box_moved(box,step);
            const auto wanted=head_policy_velocity(policy,body,hull,box,target_velocity,ph);
            float yaw{};
            const bool keys=head_best_wish(body.velocity,wanted,head_face_normal(policy.face),ph,yaw);
            if(i==0) {run.first_keys=keys;run.first_yaw=yaw;}
            const math::vector3 w=keys ? math::vector3{std::cos(yaw),std::sin(yaw),0.f} : math::vector3{};
            const auto r=head_air_step(body,hull,box,w,keys ? ph.max_speed : 0.f,ph);
            if(!target_first) box=head_box_moved(box,step);
            const bool more=tracker.feed(i,body,r);
            if(i==0) {
                run.first=body;
                run.first_hover=r.clipped && !r.grounded && body.velocity.z>=head_hover_vz_low && body.velocity.z<=head_hover_vz_high;
            }
            if(!more) break;
        }
        tracker.finish(horizon);
        run.status=tracker.status;run.first_catch=tracker.first_catch;run.streak=tracker.streak;
        run.catches=tracker.catches;run.ticks=tracker.ticks;
        return run;
    }

    // Better run: a catch beats everything, then more consecutive hover ticks,
    // then the earlier first catch.
    [[nodiscard]] inline bool head_better(const head_run& a,const head_run& b) {
        const bool ca=a.status==head_status::catched,cb=b.status==head_status::catched;
        if(ca!=cb) return ca;
        if(a.streak!=b.streak) return a.streak>b.streak;
        if(a.first_catch>=0 && b.first_catch>=0 && a.first_catch!=b.first_catch) return a.first_catch<b.first_catch;
        if((a.first_catch>=0)!=(b.first_catch>=0)) return a.first_catch>=0;
        return false;
    }

    struct head_plan {
        bool valid{};
        head_run best{};
        int runs{};
        int face{};
    };
    // Every policy of the grid on the chosen face (and the other one along the
    // target's motion when it moves diagonally).
    [[nodiscard]] inline head_plan head_solve(const head_body& body,const head_hull& hull,const head_box& box,
        math::vector3 target_velocity,bool target_first,const head_physics& ph,int horizon,int required,
        const head_policy* warm=nullptr)
    {
        head_plan plan{};
        std::array<int,2> faces{head_pick_face(target_velocity,body.origin,box),-1};
        if(std::hypot(target_velocity.x,target_velocity.y)>20.f) {
            const float ax=std::fabs(target_velocity.x),ay=std::fabs(target_velocity.y);
            if(std::min(ax,ay)>.4f*std::max(ax,ay))
                faces[1]=faces[0]<2 ? (target_velocity.y>=0.f ? 2 : 3) : (target_velocity.x>=0.f ? 0 : 1);
        }
        plan.face=faces[0];
        const auto consider=[&](const head_policy& p) {
            const auto r=head_simulate(p,body,hull,box,target_velocity,target_first,ph,horizon,required);
            ++plan.runs;
            if(!plan.valid || head_better(r,plan.best)) {plan.best=r;plan.valid=true;}
        };
        if(warm) consider(*warm);
        for(const int face:faces) {
            if(face<0) continue;
            for(const float lambda:head_policy_lambdas) for(const float gain:head_policy_gains) {
                if(warm && warm->face==face && warm->lambda==lambda && warm->gain==gain) continue;
                consider({face,lambda,gain});
            }
        }
        return plan;
    }

    // What the solver did to the command (pixel_surf.cpp sends the buttons).
    struct head_drive {
        bool drove{};
        std::uintptr_t replaced{}, wanted{};
        math::vector3 normal{};
        float overlap{};
        int key{-1};
        bool hovering{};
        const char* reason{};
    };
}
