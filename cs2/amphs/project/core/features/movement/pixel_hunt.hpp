#pragma once
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <utilities/diag.hpp>
#include "movement_wish_keys.hpp"

// Pixel Surf v25 "hunt" (port of botox auto pixel surf / Strafe prediction).
//
// The reference cheats never plan a route to a face with their own physics
// copy. Once a wall is within reach (1 u ring, or hit within a few ticks
// along the velocity) they run the GAME'S movement code a few ticks ahead
// with a handful of plain inputs - the user's own command, the stance
// flipped, full-strength pushes into the wall - and keep the first one that
// ends in a held pixel: airborne, vz in the pin window, z not moving, two
// ticks in a row. Only the first command of the winner is sent; the search
// runs again next command (botox movement.cpp hunt / auto_align).
//
// Corners: every face of the ring is a candidate wall, plus the bisector of
// the two nearest faces; the engine resolves the crease by itself.
//
// CS2 encoding (in-game rule): direction in the command yaw with full
// W/A/S/D keys, never subtick yaw deltas or fractional moves.
namespace features::movement::detail {
    // Pin window shared by Strafe's pixel surf and edge bug (CS2 build).
    inline constexpr float hunt_pin_low=-8.293333f;
    inline constexpr float hunt_pin_high=-5.62895f;
    // A held pixel does not move the origin vertically.
    inline constexpr float hunt_pin_dz=.05f;
    inline constexpr int hunt_ring_rays=16;
    inline constexpr int hunt_max_walls=2;
    // Ledge edges (the Edge Bug scanner's top contours) are targets too: a
    // pixel surf is the hull riding a LIP, not only a flat wall face.
    inline constexpr int hunt_max_edges=3;
    inline constexpr int hunt_max_faces=hunt_max_walls+hunt_max_edges;
    inline constexpr int hunt_bisector=hunt_max_faces;   // candidate.wall tag
    inline constexpr int hunt_max_candidates=64;
    inline constexpr int hunt_edge_horizon=32;
    inline constexpr int hunt_default_horizon=12;
    inline constexpr float hunt_wall_max_nz=.35f;
    inline constexpr float hunt_ring_min_reach=2.f;
    inline constexpr float hunt_ring_max_reach=48.f;
    inline constexpr int hunt_lookahead_ticks=8;

    enum class hunt_kind : std::uint8_t { user, user_duck, press, press_duck, count };
    inline constexpr std::array<const char*,4> hunt_kind_names{"user","user+duck","press","press+duck"};

    // normal = horizontal direction from the solid toward the pawn (a wall's
    // face normal, an edge's outward). edge: from the ledge scanner.
    struct hunt_wall { math::vector3 normal{}; float gap{}; bool edge{}; float lip{}; };

    struct hunt_input { float yaw{}, forward{}, left{}; bool duck{}, jump{}; };

    struct hunt_candidate {
        hunt_input input{};
        hunt_kind kind{};
        int key{-1};
        int wall{-1};            // face index, hunt_bisector = corner, -1 = user
        float offset{};          // degrees off straight-into-the-wall
        // Advanced Pixel Surf (2026-10-13). turn: yaw added per simulated tick
        // (the user's mouse curve, extrapolated). tag: what built it.
        float turn{};
        std::uint8_t tag{};
    };
    inline constexpr std::uint8_t hunt_tag_plain=0, hunt_tag_ride=1, hunt_tag_turn=2;

    // Same dedupe as the builders' push(): one entry per (yaw, keys, stance, turn).
    inline void push_hunt_candidate(std::array<hunt_candidate,hunt_max_candidates>& out,int& count,const hunt_candidate& c) {
        if(count>=hunt_max_candidates) return;
        for(int i=0;i<count;++i) {
            const auto& o=out[i];
            if(o.input.duck==c.input.duck && o.input.forward==c.input.forward && o.input.left==c.input.left
                && std::fabs(std::remainder(o.input.yaw-c.input.yaw,360.f))<.01f && std::fabs(o.turn-c.turn)<.01f) return;
        }
        out[count++]=c;
    }

    struct hunt_tick { math::vector3 origin{}, velocity{}; bool on_ground{}; bool ducked{}; };

    [[nodiscard]] inline bool hunt_pinned(const hunt_tick& now,const hunt_tick& before,bool head=false) {
        if(now.on_ground || before.on_ground || !std::isfinite(now.velocity.z)
            || !(std::fabs(now.origin.z-before.origin.z)<=hunt_pin_dz)) return false;
        const float vz=now.velocity.z;
        // Feet pin: the clip arrests the fall, the closing half-gravity is left.
        if(vz>=hunt_pin_low && vz<=hunt_pin_high) return true;
        // Head pin (botox texturebug.cpp head surf): held under a face with vz
        // about +g*dt/2 tick after tick.
        return head && vz>=-hunt_pin_high && vz<=-hunt_pin_low;
    }

    // Two consecutive pinned simulated ticks. Feed ticks in order starting
    // with the current (pre-command) state as `start`.
    struct hunt_pin_tracker {
        hunt_tick last{};
        int streak{}, first{-1}, ticks{};
        bool landed{}, head{};
        int skip{};          // leading ticks not judged (on the ground before a planned jump)
        hunt_pin_tracker()=default;
        explicit hunt_pin_tracker(const hunt_tick& start,bool head_pins=false,int skip_ticks=0)
            : last(start), head(head_pins), skip(skip_ticks) {}
        // Returns false when the simulation can stop (held or landed).
        bool feed(int index,const hunt_tick& t) {
            ++ticks;
            if(index<skip) {last=t;return true;}
            if(t.on_ground) {landed=true;return false;}
            if(hunt_pinned(t,last,head)) {
                if(++streak==1) first=index;
                if(streak>=2) {last=t;return false;}
            } else {streak=0;first=-1;}
            last=t;
            return true;
        }
        [[nodiscard]] bool held() const { return streak>=2; }
    };

    [[nodiscard]] inline math::vector3 hunt_flat(math::vector3 v) {
        const float l=std::hypot(v.x,v.y);
        if(!std::isfinite(l) || l<1.e-4f) return {};
        return {v.x/l,v.y/l,0.f};
    }

    // 16-ray hull ring around the pawn. Reach covers one unit plus the
    // horizontal travel of the next few ticks. Faces must be near-vertical
    // and face the pawn; duplicates (same plane) collapse; nearest first.
    template<class Trace>
    int find_hunt_walls(const Trace& trace,const math::vector3& origin,const math::vector3& velocity,
        std::array<hunt_wall,hunt_max_walls>& out,int* traces=nullptr) {
        const float speed=std::hypot(velocity.x,velocity.y);
        const float reach=std::clamp(1.f+(std::isfinite(speed) ? speed : 0.f)*hunt_lookahead_ticks/64.f,
            hunt_ring_min_reach,hunt_ring_max_reach);
        std::array<hunt_wall,hunt_ring_rays> found{};
        int count=0;
        for(int i=0;i<hunt_ring_rays;++i) {
            const float a=static_cast<float>(i)*(2.f*std::numbers::pi_v<float>/hunt_ring_rays);
            const math::vector3 dir{std::cos(a),std::sin(a),0.f};
            if(traces) ++*traces;
            const auto hit=trace(origin,origin+dir*reach);
            if(hit.all_solid || !std::isfinite(hit.fraction) || hit.fraction<0.f || hit.fraction>=1.f) continue;
            const auto n=hit.normal;
            if(!std::isfinite(n.x) || !std::isfinite(n.y) || !std::isfinite(n.z) || std::fabs(n.z)>hunt_wall_max_nz) continue;
            const auto flat=hunt_flat(n);
            if(flat.x*dir.x+flat.y*dir.y>-.2f) continue;  // must face back at the pawn
            const float gap=hit.fraction*reach;
            bool merged=false;
            for(int k=0;k<count;++k) if(found[k].normal.x*flat.x+found[k].normal.y*flat.y>.98f) {
                found[k].gap=std::min(found[k].gap,gap);merged=true;break;
            }
            if(!merged) found[count++]={flat,gap};
        }
        std::sort(found.begin(),found.begin()+count,[](const hunt_wall& a,const hunt_wall& b){return a.gap<b.gap;});
        const int kept=std::min(count,hunt_max_walls);
        for(int i=0;i<kept;++i) out[i]=found[i];
        return kept;
    }

    struct hunt_user_command { float view_yaw{}, forward{}, left{}; bool duck{}; };

    // Ledge edges worth a pixel: the pawn on the void side (or just over the
    // lip), the lip at a height the fall/rise can still meet, within the
    // travel of the next ~half second. Nearest first.
    template<class Segment>
    int select_hunt_edges(const math::vector3& origin,const math::vector3& velocity,const Segment* edges,int edge_count,
        hunt_wall* out,int capacity) {
        std::array<hunt_wall,64> found{};
        int count=0;
        const float speed=std::hypot(velocity.x,velocity.y);
        const float reach=std::clamp(24.f+(std::isfinite(speed) ? speed : 0.f)*.5f,24.f,192.f);
        for(int i=0;i<edge_count && count<static_cast<int>(found.size());++i) {
            const auto& e=edges[i];
            const auto outward=hunt_flat(e.outward);
            if(outward.x==0.f && outward.y==0.f) continue;
            const float dx=e.b.x-e.a.x,dy=e.b.y-e.a.y,len2=dx*dx+dy*dy;
            float t=len2>1.e-6f ? ((origin.x-e.a.x)*dx+(origin.y-e.a.y)*dy)/len2 : 0.f;
            t=std::clamp(t,0.f,1.f);
            const math::vector3 p{e.a.x+dx*t,e.a.y+dy*t,e.a.z+(e.b.z-e.a.z)*t};
            if(!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) continue;
            const float side=(origin.x-p.x)*outward.x+(origin.y-p.y)*outward.y;
            if(side<-16.f) continue;                       // standing over the top, not beside it
            const float below=origin.z-p.z;                 // lip under the feet: positive
            const float above_limit=velocity.z>0.f ? std::min(64.f,velocity.z*velocity.z/1600.f) : 4.f;
            if(below>160.f || below<-above_limit) continue;
            const float d=std::hypot(origin.x-p.x,origin.y-p.y);
            if(!std::isfinite(d) || d>reach) continue;
            bool merged=false;
            for(int k=0;k<count;++k)
                if(found[k].normal.x*outward.x+found[k].normal.y*outward.y>.98f && std::fabs(found[k].lip-p.z)<2.f) {
                    if(d<found[k].gap) {found[k].gap=d;}
                    merged=true;break;
                }
            if(!merged) found[count++]={outward,d,true,p.z};
        }
        std::sort(found.begin(),found.begin()+count,[](const hunt_wall& a,const hunt_wall& b){return a.gap<b.gap;});
        const int kept=std::min(count,capacity);
        for(int i=0;i<kept;++i) out[i]=found[i];
        return kept;
    }

    // Candidate order = preference among equally early pins: the user's own
    // command first (least intrusive), then the stance flip, then pushes -
    // ledge edges before wall faces (faces arrive in that order).
    template<std::size_t N>
    int build_hunt_candidates(const hunt_user_command& user,const math::vector3& velocity,
        const std::array<hunt_wall,N>& faces,int face_count,
        std::array<hunt_candidate,hunt_max_candidates>& out,const hunt_candidate* previous=nullptr,
        const hunt_candidate* extra=nullptr,int extra_count=0) {
        int count=0;
        const auto push=[&](const hunt_candidate& c) { push_hunt_candidate(out,count,c); };
        face_count=std::min(face_count,static_cast<int>(N));
        if(previous) push(*previous);
        push({{user.view_yaw,user.forward,user.left,user.duck,false},hunt_kind::user});
        // Advanced: lip rides and the user's curve before any push (the budget
        // runs out after ~10-12 engine sims per command).
        for(int i=0;i<extra_count && extra;++i) push(extra[i]);
        if(!user.duck) push({{user.view_yaw,user.forward,user.left,true,false},hunt_kind::user_duck});
        // Into-the-solid directions: each face/edge, and the corner bisector of
        // the two nearest wall faces.
        struct dir { math::vector3 in{}; int tag{}; };
        std::array<dir,N+1> into{};
        int dirs=0;
        std::array<int,2> walls{-1,-1};
        int wall_seen=0;
        for(int i=0;i<face_count;++i) {
            into[dirs++]={{-faces[i].normal.x,-faces[i].normal.y,0.f},i};
            if(!faces[i].edge && wall_seen<2) walls[wall_seen++]=i;
        }
        if(wall_seen==2) {
            const auto& a=faces[walls[0]].normal;const auto& b=faces[walls[1]].normal;
            if(a.x*b.x+a.y*b.y<.9f) {
                const auto bis=hunt_flat(math::vector3{-a.x-b.x,-a.y-b.y,0.f});
                if(bis.x!=0.f || bis.y!=0.f) into[dirs++]={bis,hunt_bisector};
            }
        }
        constexpr float degrees=180.f/std::numbers::pi_v<float>;
        constexpr std::array<float,4> offsets{0.f,30.f,55.f,75.f};
        // Stance: the user's, then crouched (an air crouch lifts the feet 9 u
        // at once - a second catch height). Never an uncrouch over the user's
        // own crouch (the duck press/release rule of tb_duck in pixel_surf).
        for(bool duck:{user.duck,true}) {  // duplicates collapse in push()
            for(int d=0;d<dirs;++d) {
                const auto in=into[d].in;
                // Lean toward the side the pawn already travels along the face.
                const math::vector3 along{-in.y,in.x,0.f};
                const float side=(velocity.x*along.x+velocity.y*along.y)>=0.f ? 1.f : -1.f;
                const float base=std::atan2(in.y,in.x)*degrees;
                for(float off:offsets) {
                    const auto key=encode_world_wish(base+side*off,user.view_yaw);
                    if(key.index<0) continue;
                    push({{user.view_yaw+key.yaw_delta,key.forward,key.left,duck,false},
                        duck==user.duck ? hunt_kind::press : hunt_kind::press_duck,key.index,into[d].tag,off});
                }
            }
        }
        return count;
    }

    // Texture bug (botox texturebug.cpp): the same pin search, but riding ALONG
    // the face - headings 84-92 deg off straight-into-the-wall on the side of
    // travel (a hair of push), re-searched every command while the key is
    // held. Only the nearest face within ~2 u counts.
    inline constexpr float texture_reach=2.f;
    inline constexpr int texture_horizon=8;
    inline constexpr float texture_min_speed=1.f;
    inline int build_texture_candidates(const hunt_user_command& user,const math::vector3& velocity,
        const hunt_wall& wall,std::array<hunt_candidate,hunt_max_candidates>& out,const hunt_candidate* previous=nullptr) {
        int count=0;
        const auto push=[&](const hunt_candidate& c) {
            if(count>=hunt_max_candidates) return;
            for(int i=0;i<count;++i) {
                const auto& o=out[i];
                if(o.input.duck==c.input.duck && o.input.forward==c.input.forward && o.input.left==c.input.left
                    && std::fabs(std::remainder(o.input.yaw-c.input.yaw,360.f))<.01f) return;
            }
            out[count++]=c;
        };
        if(previous) push(*previous);
        push({{user.view_yaw,user.forward,user.left,user.duck,false},hunt_kind::user});
        constexpr float degrees=180.f/std::numbers::pi_v<float>;
        const math::vector3 in{-wall.normal.x,-wall.normal.y,0.f};
        const math::vector3 along{-in.y,in.x,0.f};
        const float travel=velocity.x*along.x+velocity.y*along.y;
        // Side of travel first; at a standstill the camera picks it.
        float side=travel>=0.f ? 1.f : -1.f;
        if(std::fabs(travel)<1.f) {
            const float view=user.view_yaw/degrees;
            side=(std::cos(view)*along.x+std::sin(view)*along.y)>=0.f ? 1.f : -1.f;
        }
        const float base=std::atan2(in.y,in.x)*degrees;
        // botox order: the along-wall band first, then the wider fan (10-84)
        // and plain pushes into the face.
        constexpr std::array<float,16> offsets{88.f,86.f,89.f,90.f,84.f,87.f,91.f,85.f,92.f,80.f,75.f,60.f,45.f,30.f,10.f,0.f};
        for(float s:{side,-side}) for(float off:offsets) {
            const auto key=encode_world_wish(base+s*off,user.view_yaw);
            if(key.index<0) continue;
            push({{user.view_yaw+key.yaw_delta,key.forward,key.left,user.duck,false},hunt_kind::press,key.index,0,s*off});
        }
        return count;
    }

    // Head surf with no wall beside: a face above the head. Directions around
    // the travel heading and the camera keys.
    inline int build_ceiling_candidates(const hunt_user_command& user,const math::vector3& velocity,
        std::array<hunt_candidate,hunt_max_candidates>& out,const hunt_candidate* previous=nullptr) {
        int count=0;
        const auto push=[&](const hunt_candidate& c) {
            if(count>=hunt_max_candidates) return;
            for(int i=0;i<count;++i) {
                const auto& o=out[i];
                if(o.input.duck==c.input.duck && o.input.forward==c.input.forward && o.input.left==c.input.left
                    && std::fabs(std::remainder(o.input.yaw-c.input.yaw,360.f))<.01f) return;
            }
            out[count++]=c;
        };
        if(previous) push(*previous);
        push({{user.view_yaw,user.forward,user.left,user.duck,false},hunt_kind::user});
        constexpr float degrees=180.f/std::numbers::pi_v<float>;
        const float speed=std::hypot(velocity.x,velocity.y);
        const float travel=speed>1.f ? std::atan2(velocity.y,velocity.x)*degrees : user.view_yaw;
        for(float off:{0.f,30.f,-30.f,60.f,-60.f,90.f,-90.f}) {
            const auto key=encode_world_wish(travel+off,user.view_yaw);
            if(key.index<0) continue;
            push({{user.view_yaw+key.yaw_delta,key.forward,key.left,user.duck,false},hunt_kind::press,key.index,-1,off});
        }
        return count;
    }

    // Jump planner (botox assist_predict.h, CS2 engine): on the ground next to
    // a wall, the jump goes out on the first command whose simulation - steer
    // into the face, jump at tick k, keep pushing - ends in a held pixel.
    inline constexpr int jump_plan_max_delay=8;
    inline constexpr int jump_plan_air_ticks=28;

    struct hunt_result {
        bool found{}, ran{};
        hunt_candidate winner{};
        int pin_tick{-1};            // index of the first pinned tick (0 = this command)
        hunt_tick first{};           // predicted state after this command (verification)
        bool head{};                 // the winning pin was a head pin
        bool sticky{};               // the live plan (candidate 0) was kept
        int sims{}, ticks{}, landed{};
        bool budget_cut{}, unavailable{};
        float us{};
    };

    // Search driver. `run(candidate, tracker, first)` simulates one candidate
    // through the engine and returns the ticks run (<0 = simulator missing).
    // min_speed > 0 (texture): the pin must keep sliding; among equally early
    // pins the one keeping the most horizontal speed wins.
    template<class Run>
    hunt_result run_hunt(const std::array<hunt_candidate,hunt_max_candidates>& candidates,int count,
        const hunt_tick& start,float budget_us,const Run& run,float min_speed=0.f,bool head_pins=false,bool sticky_first=false) {
        hunt_result r{};
        float best_speed=-1.f;
        const auto t0=std::chrono::steady_clock::now();
        for(int i=0;i<count;++i) {
            const float spent=std::chrono::duration<float,std::micro>(std::chrono::steady_clock::now()-t0).count();
            if(i>0 && spent>=budget_us) {r.budget_cut=true;break;}
            hunt_pin_tracker tracker{start,head_pins};
            hunt_tick first{};
            const int ticks=run(candidates[i],tracker,first);
            if(ticks<0) {r.unavailable=true;break;}
            r.ran=true;++r.sims;r.ticks+=ticks;
            if(tracker.landed) ++r.landed;
            if(!tracker.held()) continue;
            const float speed=std::hypot(tracker.last.velocity.x,tracker.last.velocity.y);
            if(min_speed>0.f && !(speed>=min_speed)) continue;
            const bool earlier=!r.found || tracker.first<r.pin_tick;
            const bool faster=r.found && tracker.first==r.pin_tick && min_speed>0.f && speed>best_speed+.01f;
            if(earlier || faster) {
                r.found=true;r.winner=candidates[i];r.pin_tick=tracker.first;r.first=first;best_speed=speed;
                r.head=tracker.last.velocity.z>0.f;
                if(i==0 && sticky_first) {r.sticky=true;break;}  // live plan still pins: keep it
                if(r.pin_tick<=1 && min_speed<=0.f) break;  // cannot get earlier than the next tick
            }
        }
        r.us=std::chrono::duration<float,std::micro>(std::chrono::steady_clock::now()-t0).count();
        return r;
    }

    // Same choice as run_hunt, through one batched engine call (one state
    // save for every candidate). batch(count, input(c,i), observe(c,i,tick),
    // proceed(c)) returns the candidates run, <0 when unavailable.
    template<class Batch>
    hunt_result run_hunt_batch(const std::array<hunt_candidate,hunt_max_candidates>& candidates,int count,
        const hunt_tick& start,float budget_us,const Batch& batch,float min_speed=0.f,bool head_pins=false,bool sticky_first=false) {
        hunt_result r{};
        float best_speed=-1.f;
        std::array<hunt_pin_tracker,hunt_max_candidates> trackers{};
        std::array<hunt_tick,hunt_max_candidates> firsts{};
        std::array<bool,hunt_max_candidates> judged{};
        bool stop=false;
        const auto t0=std::chrono::steady_clock::now();
        const auto judge=[&](int c) {
            if(c<0 || c>=count || judged[c]) return;
            judged[c]=true;
            const auto& tracker=trackers[c];
            r.ticks+=tracker.ticks;
            if(tracker.landed) ++r.landed;
            if(!tracker.held()) return;
            const float speed=std::hypot(tracker.last.velocity.x,tracker.last.velocity.y);
            if(min_speed>0.f && !(speed>=min_speed)) return;
            const bool earlier=!r.found || tracker.first<r.pin_tick;
            const bool faster=r.found && tracker.first==r.pin_tick && min_speed>0.f && speed>best_speed+.01f;
            if(earlier || faster) {
                r.found=true;r.winner=candidates[c];r.pin_tick=tracker.first;r.first=firsts[c];best_speed=speed;
                r.head=tracker.last.velocity.z>0.f;
                // Advanced: the live plan still pins - keep it. v30 re-picked
                // the earliest pin every command and zig-zagged between plans
                // (43 commits, 1 real pin).
                if(c==0 && sticky_first) {r.sticky=true;stop=true;}
                if(r.pin_tick<=1 && min_speed<=0.f) stop=true;
            }
        };
        const int ran=batch(count,
            [&](int c,int i) {
                auto in=candidates[c].input;
                in.yaw+=candidates[c].turn*static_cast<float>(i);
                return in;
            },
            [&](int c,int i,const hunt_tick& t) { if(i==0) firsts[c]=t; return trackers[c].feed(i,t); },
            [&](int c) {
                if(c>0) judge(c-1);
                if(stop) return false;
                const float spent=std::chrono::duration<float,std::micro>(std::chrono::steady_clock::now()-t0).count();
                if(c>0 && spent>=budget_us) {r.budget_cut=true;return false;}
                trackers[c]=hunt_pin_tracker{start,head_pins};
                ++r.sims;
                return true;
            });
        if(ran<0) r.unavailable=true;
        else {
            r.ran=ran>0;
            if(ran>0) judge(ran-1);
        }
        r.us=std::chrono::duration<float,std::micro>(std::chrono::steady_clock::now()-t0).count();
        return r;
    }

    // ------------------------------------------------------------ telemetry
    struct hunt_stats {
        unsigned calls{}, no_wall{}, corner{}, pinned_now{}, engaged{}, unavailable{};
        unsigned with_edges{}, edges_sum{}, wins_edge{}, wins_wall{}, riding{};
        unsigned engine_checks{}, engine_good{}, engine_runs{};
        unsigned jp_runs{}, jp_sims{}, jp_ticks{}, jp_found{}, jp_now{}, jp_wait{}, jp_duck{}, jp_cut{}, jp_none{};
        unsigned jp_takeoff_checks{}, jp_takeoff_ok{}, head_wins{}, ceiling_cmds{};
        float jp_us_sum{}, jp_us_peak{};
        float engine_err_sum{}, engine_vz_sum{};
        bool engine_trusted{};
        unsigned sims{}, ticks{}, landed{}, budget_cut{}, found{}, natural{}, commits{};
        std::array<unsigned,4> by_kind{};
        float us_sum{}, us_peak{}, pin_sum{};
        unsigned walls_sum{};
        // Verification of the committed command against the next real state.
        unsigned verified{};
        float err_xy_sum{}, err_z_sum{}, err_vz_sum{}, err_xy_peak{}, err_vz_peak{};
        // Real pins (two consecutive pinned states) and whether a commit led there.
        unsigned pins_seen{}, pins_after_commit{};
        // Advanced Pixel Surf.
        unsigned adv_calls{}, adv_ride_cands{}, adv_turn_cands{}, adv_ride_wins{}, adv_turn_wins{}, adv_sticky{}, adv_lip_rides{};
        float adv_turn_sum{};
        std::chrono::steady_clock::time_point next{};

        void flush(bool texture) {
            const auto now=std::chrono::steady_clock::now();
            if(now<next) return;
            next=now+std::chrono::seconds(5);
            if(!calls && !pins_seen && !jp_runs) return;
            const float runs=static_cast<float>(std::max(1u,calls-no_wall-unavailable));
            diag::writef(diag::level::info,
                "[surf v30 hunt] mode=%s calls=%u no_target=%u corner=%u engaged=%u pinned_now=%u riding=%u unavailable=%u"
                " edges=(cmds=%u,avg=%.2f,wins=%u,wall_wins=%u)"
                " engine=(checks=%u,good=%u,err=%.4f,err_vz=%.3f,trusted=%d,runs=%u)"
                " jump_plan=(runs=%u,sims=%u,ticks=%u,us_avg=%.1f,us_peak=%.1f,found=%u,now=%u,wait=%u,duck=%u,cut=%u,none=%u,takeoff=%u/%u)"
                " head=(wins=%u,ceiling_cmds=%u)"
                " sims=%u ticks=%u landed=%u us_avg=%.1f us_peak=%.1f budget_cut=%u walls_avg=%.2f"
                " found=%u natural=%u commits=%u kinds(user/duck/press/press+duck)=%u/%u/%u/%u pin_tick_avg=%.2f"
                " verify=(n=%u,err_xy=%.4f,err_z=%.4f,err_vz=%.4f,peak_xy=%.4f,peak_vz=%.4f) pins=(seen=%u,after_commit=%u)"
                " adv=(calls=%u,ride_cands=%u,turn_cands=%u,turn_avg=%.2f,ride_wins=%u,turn_wins=%u,sticky=%u,lip_rides=%u)",
                texture ? "texture" : "pixel",calls,no_wall,corner,engaged,pinned_now,riding,unavailable,
                with_edges,with_edges ? static_cast<float>(edges_sum)/with_edges : 0.f,wins_edge,wins_wall,
                engine_checks,engine_good,engine_checks ? engine_err_sum/engine_checks : 0.f,
                engine_checks ? engine_vz_sum/engine_checks : 0.f,engine_trusted ? 1 : 0,engine_runs,
                jp_runs,jp_sims,jp_ticks,jp_runs ? jp_us_sum/jp_runs : 0.f,jp_us_peak,jp_found,jp_now,jp_wait,jp_duck,jp_cut,jp_none,
                jp_takeoff_ok,jp_takeoff_checks,head_wins,ceiling_cmds,
                sims,ticks,landed,us_sum/runs,us_peak,budget_cut,static_cast<float>(walls_sum)/runs,
                found,natural,commits,by_kind[0],by_kind[1],by_kind[2],by_kind[3],found ? pin_sum/found : 0.f,
                verified,verified ? err_xy_sum/verified : 0.f,verified ? err_z_sum/verified : 0.f,
                verified ? err_vz_sum/verified : 0.f,err_xy_peak,err_vz_peak,pins_seen,pins_after_commit,
                adv_calls,adv_ride_cands,adv_turn_cands,adv_turn_cands ? adv_turn_sum/adv_turn_cands : 0.f,
                adv_ride_wins,adv_turn_wins,adv_sticky,adv_lip_rides);
            const auto keep=next;
            *this={};
            next=keep;
        }
    };
}
