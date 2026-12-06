#include <pch/pch.hpp>
#include <cstring>
#include <span>
#include <utilities/memory/memory.hpp>
#include <core/systems/systems.hpp>
#include <core/features/features.hpp>
#include <core/settings.hpp>
#include <core/rendering/rendering.hpp>
#include <protection/game_addresses.hpp>
#include "../contact_probe.hpp"
#include "../pixel_ledge.hpp"
#include "../movement_wish_keys.hpp"
#include "../rn_mesh.hpp"
#include "../mesh_spots.hpp"

// Mesh spots (mesh_spots.hpp): the collision mesh of the walls around the
// player, classified by mesh_spot_classify.hpp, plus the micro-step climb
// prototype (simulator exp6_climb: jump with -2 u/s into the wall, optional
// duck at the apex, land on the recessed step above; every commit is the
// first tick of a run the game's own movement predicts to land there).
namespace features::movement::mesh_spots {
    namespace {
        using namespace detail;
        using namespace detail::rn;
        using clock_type=std::chrono::steady_clock;

        constexpr int k_max_shapes=4, k_max_tris=1024;
        // Query box around the feet: +-96 along the floor, 40 below, 184
        // above (three 56 u steps of a climb chain).
        constexpr float k_radius=96.f, k_below=40.f, k_above=184.f, k_reach=48.f;
        constexpr int k_rescan_cmds=32;
        constexpr float k_rescan_move=16.f;
        constexpr std::array<float,4> k_probe_heights{2.f,20.f,40.f,60.f};

        // ------------------------------------------------------------ scan
        struct scan_stats {
            unsigned cmds{}, scans{}, busy{}, traces{}, ray_shapes{}, shapes{}, meshes{}, not_mesh{}, bad_layout{}, no_pose{};
            unsigned tris{}, capped{};
            float us_sum{}, us_peak{};
            char pose_kinds[4]{};
            clock_type::time_point next{};
        };
        struct scan_state {
            std::uintptr_t pawn{};
            seam_vec center{};
            std::intptr_t command{};
            bool valid{};
            std::array<seam_triangle,k_max_tris> tris{};
            int tri_count{};
        };
        // Big working storage: static, create-move thread only.
        scan_state g_scan{};
        mesh_spot_classifier g_classifier{};
        mesh_spot_list g_list{};
        scan_stats g_stats{};

        // ----------------------------------------------------------- climb
        struct climb_cand { int k{}; bool duck{}; };
        // Inward slices per tick (start-of-tick pulse; 1/64 ~ 0.73 u/s, the
        // simulator re-applied -2 u/s) and the apex duck (+9, steps 56..64).
        constexpr std::array<climb_cand,10> k_cands{{{3,false},{2,false},{4,false},{6,false},{1,false},
            {3,true},{2,true},{4,true},{6,true},{8,false}}};
        constexpr int k_climb_horizon=72;
        constexpr int k_climb_tick_budget=420;
        constexpr float k_climb_budget_us=2500.f;
        constexpr float k_land_dz=.25f;

        struct climb_stats {
            unsigned starts{}, no_target{}, no_plan{}, plans{}, replans{}, replan_fail{}, sims{}, ticks{}, cut{};
            unsigned landed{}, landed_other{}, aborted{}, verified{};
            float err_xy{}, err_z{}, err_peak{};
            clock_type::time_point next{};
        };
        struct climb_state {
            std::uintptr_t pawn{};
            std::intptr_t command{};
            bool active{};
            int cand{-1};
            float lip_z{}, start_z{}, w{};
            seam_vec normal{};
            bool ducking{};
            int ticks{};
            unsigned attempt{};
            bool predicted{};
            systems::prediction::chain_tick expect{};
            sent_buttons sent{};
            bool duck_sent{};
        };
        climb_state g_climb{};
        climb_stats g_climb_stats{};
        bool g_climb_tick{};

        // ------------------------------------------------------- published
        struct draw_spot { math::vector3 a{}, b{}; mesh_spot_kind kind{}; std::uint8_t caps{}; float w{}, deg{}; int next{-1}; };
        struct draw_snapshot {
            std::array<draw_spot,mesh_spot_capacity> spots{};
            int count{};
            // Distances from the player (g_view.origin() may be another
            // view of the frame, memory amphs-gview-origin-bug).
            math::vector3 player{};
            clock_type::time_point time{};
        };
        std::mutex g_mutex{};
        draw_snapshot g_published{};
        std::atomic_bool g_reset_requested{};

        void flush_stats() {
            const auto now=clock_type::now();
            if(now<g_stats.next) return;
            const auto next=now+std::chrono::seconds(5);
            if(!g_stats.scans) {g_stats.next=next;g_stats.cmds=0;g_stats.busy=0;return;}
            const auto& l=g_list;
            int steps=0,strips=0,creases=0,pixel=0,ground=0,climb=0,chain=0;
            for(int i=0;i<l.count;++i) {
                const auto& s=l.items[i];
                steps+=s.kind==mesh_spot_kind::recessed_step;strips+=s.kind==mesh_spot_kind::thin_strip;creases+=s.kind==mesh_spot_kind::concave_crease;
                pixel+=(s.caps & mesh_cap_pixel)!=0;ground+=(s.caps & mesh_cap_ground)!=0;climb+=(s.caps & mesh_cap_climb)!=0;
                chain=std::max(chain,mesh_chain_length(l,i));
            }
            diag::writef(diag::level::info,
                "[mesh spots] cmds=%u scans=%u busy=%u traces=%u shapes=(n=%u,ray=%u,meshes=%u,not_mesh=%u,bad=%u,no_pose=%u,pose=%s) tris=%u capped=%u"
                " last=(tris=%d,walls=%d,flipped=%d,strip_tris=%d,edges=%d/%d,pairs=%d,coplanar=%d,overhang=%d,dropped=%d)"
                " spots=(n=%d,step=%d,strip=%d,crease=%d) caps=(pixel=%d,ground=%d,climb=%d) chain=%d w=(%.4f..%.4f) us_avg=%.0f us_peak=%.0f",
                g_stats.cmds,g_stats.scans,g_stats.busy,g_stats.traces,g_stats.shapes,g_stats.ray_shapes,g_stats.meshes,g_stats.not_mesh,
                g_stats.bad_layout,g_stats.no_pose,g_stats.pose_kinds[0] ? g_stats.pose_kinds : "-",g_stats.tris,g_stats.capped,
                l.triangles,l.walls,l.flipped,l.strips,l.edges_lower,l.edges_upper,l.pairs,l.coplanar,l.overhangs,l.dropped,
                l.count,steps,strips,creases,pixel,ground,climb,chain,l.min_w,l.max_w,
                g_stats.us_sum/static_cast<float>(std::max(1u,g_stats.scans)),g_stats.us_peak);
            for(int i=0;i<std::min(l.count,6);++i) {
                const auto& s=l.items[i];
                diag::writef(diag::level::info,"[mesh spots] #%d %s w=%.5f deg=%.3f z=%.3f dist=%.2f len=%.1f n=(%.3f,%.3f) strip=%d welded=%d caps=%s%s%s next=%d%s",
                    i,mesh_spot_name(s.kind),s.w,s.crease_deg,s.z,s.distance,s.length,s.normal.x,s.normal.y,s.strip?1:0,s.welded?1:0,
                    (s.caps & mesh_cap_pixel) ? "P" : "-",(s.caps & mesh_cap_ground) ? "G" : "-",(s.caps & mesh_cap_climb) ? "C" : "-",
                    s.next,s.next_duck ? "(duck)" : "");
            }
            g_stats={};
            g_stats.next=next;
        }

        void flush_climb_stats() {
            auto& s=g_climb_stats;
            const auto now=clock_type::now();
            if(now<s.next) return;
            const auto next=now+std::chrono::seconds(5);
            if(!s.starts && !s.no_target && !s.no_plan) {s.next=next;return;}
            const float v=static_cast<float>(std::max(1u,s.verified));
            diag::writef(diag::level::info,
                "[mesh climb] starts=%u no_target=%u no_plan=%u plans=%u replans=%u replan_fail=%u sims=%u ticks=%u cut=%u"
                " landed=%u landed_other=%u aborted=%u verify=(n=%u,xy=%.4f,z=%.4f,peak=%.4f)",
                s.starts,s.no_target,s.no_plan,s.plans,s.replans,s.replan_fail,s.sims,s.ticks,s.cut,
                s.landed,s.landed_other,s.aborted,s.verified,s.err_xy/v,s.err_z/v,s.err_peak);
            s={};
            s.next=next;
        }

        void publish() {
            std::scoped_lock lock(g_mutex);
            g_published.count=0;
            for(int i=0;i<g_list.count;++i) {
                const auto& s=g_list.items[i];
                g_published.spots[g_published.count++]={to_math(s.a),to_math(s.b),s.kind,s.caps,s.w,s.crease_deg,s.next};
            }
            g_published.time=clock_type::now();
        }
        void clear_published() {
            std::scoped_lock lock(g_mutex);
            g_published={};
        }
        void clear_local() {
            g_scan.valid=false;g_scan.tri_count=0;g_scan.pawn=0;
            g_list={};
            g_climb={};
            g_climb_tick=false;
        }

        // Nearest wall shapes (<= 4) around the feet, the triangles of the
        // query box under each shape's pose, classified.
        void scan(const systems::local::snapshot& local,const contact_probe& probe,seam_vec origin) {
            const auto t0=clock_type::now();
            ++g_stats.scans;
            auto thin=probe;
            thin.bbox={{-ledge_thin,-ledge_thin,0.f},{ledge_thin,ledge_thin,ledge_thin}};
            const auto& box=probe.bbox;
            const float ext_x=std::max(-box.mins.x,box.maxs.x),ext_y=std::max(-box.mins.y,box.maxs.y);
            const auto thin_trace=[&](seam_vec a,seam_vec b,face_hit& h)->bool {
                ++g_stats.traces;
                const auto r=thin.trace(to_math(a),to_math(b));
                if(r.all_solid || !std::isfinite(r.fraction) || !(r.fraction<1.f) || r.fraction<0.f) return false;
                const auto n=to_seam(r.normal);
                if(!finite3(n) || std::fabs(n.z)>=ledge_face_flat) return false;
                h.point={a.x+(b.x-a.x)*r.fraction,a.y+(b.y-a.y)*r.fraction,a.z+(b.z-a.z)*r.fraction};
                h.normal=n;
                read_hit_fields(&r,h);
                if(!valid_ptr(h.shape)) {
                    // The hull trace may not fill the shape: a plain ray does
                    // (texture_seam.cpp, same rule).
                    ++g_stats.traces;
                    const auto ray=systems::g_tracing.trace(to_math(a),to_math(b),local.pawn,probe.trace_mask);
                    if(!ray.all_solid && std::isfinite(ray.fraction) && ray.fraction<1.f && ray.fraction>=0.f
                        && ray.normal.x*r.normal.x+ray.normal.y*r.normal.y+ray.normal.z*r.normal.z>.98f) {
                        read_hit_fields(&ray,h);
                        h.point={a.x+(b.x-a.x)*ray.fraction,a.y+(b.y-a.y)*ray.fraction,a.z+(b.z-a.z)*ray.fraction};
                        ++g_stats.ray_shapes;
                    }
                }
                return valid_ptr(h.shape);
            };
            struct shape_hit { face_hit hit{}; float dist{}; };
            std::array<shape_hit,32> found{};
            int found_count=0;
            for(const float lift:k_probe_heights) for(int k=0;k<8;++k) {
                const float ang=static_cast<float>(k)*(std::numbers::pi_v<float>/4.f);
                const seam_vec d{std::cos(ang),std::sin(ang),0.f};
                const float e=ledge_extent(to_math(d),ext_x,ext_y);
                const float z=origin.z+lift;
                face_hit h{};
                if(!thin_trace({origin.x,origin.y,z},{origin.x+d.x*(e+k_reach),origin.y+d.y*(e+k_reach),z},h)) continue;
                const float dist=std::hypot(h.point.x-origin.x,h.point.y-origin.y);
                int at=-1;
                for(int i=0;i<found_count;++i) if(found[i].hit.shape==h.shape) {at=i;break;}
                if(at<0 && found_count<static_cast<int>(found.size())) {found[found_count++]={h,dist};continue;}
                if(at>=0 && dist<found[at].dist) found[at]={h,dist};
            }
            std::sort(found.begin(),found.begin()+found_count,[](const shape_hit& a,const shape_hit& b) { return a.dist<b.dist; });
            const int shapes=std::min(found_count,k_max_shapes);
            g_stats.shapes+=static_cast<unsigned>(shapes);
            g_scan.tri_count=0;
            const seam_vec wlo{origin.x-k_radius,origin.y-k_radius,origin.z-k_below},whi{origin.x+k_radius,origin.y+k_radius,origin.z+k_above};
            for(int s=0;s<shapes;++s) {
                mesh_view m{};
                const auto fail=open_mesh(found[s].hit.shape,m);
                if(fail==mesh_fail::not_mesh) {++g_stats.not_mesh;continue;}
                if(fail!=mesh_fail::none) {++g_stats.bad_layout;continue;}
                float plane{};
                const auto pose=find_pose(m,found[s].hit,plane);
                if(!pose) {++g_stats.no_pose;continue;}
                ++g_stats.meshes;
                if(!std::strchr(g_stats.pose_kinds,pose->kind) && std::strlen(g_stats.pose_kinds)<3) {
                    const char k[2]{pose->kind,0};
                    std::strcat(g_stats.pose_kinds,k);
                }
                seam_vec lo{},hi{};
                local_box(*pose,m,wlo,whi,lo,hi);
                query_bvh(m,lo,hi,[&](int t) {
                    if(g_scan.tri_count>=k_max_tris) {++g_stats.capped;return false;}
                    std::array<seam_vec,3> v{};std::uint8_t open{};
                    if(!read_triangle(m,t,v,open)) return true;
                    for(auto& x:v) x=to_world(*pose,m,x);
                    g_scan.tris[g_scan.tri_count++]=seam_triangle{v,open};
                    return true;
                });
            }
            g_stats.tris+=static_cast<unsigned>(g_scan.tri_count);
            g_list=g_classifier.run(std::span<const seam_triangle>(g_scan.tris.data(),static_cast<std::size_t>(g_scan.tri_count)),origin);
            const float us=std::chrono::duration<float,std::micro>(clock_type::now()-t0).count();
            g_stats.us_sum+=us;g_stats.us_peak=std::max(g_stats.us_peak,us);
        }

        // --------------------------------------------------------- climb
        constexpr auto k_move_buttons=cstypes::command_buttons::in_forward | cstypes::command_buttons::in_back
            | cstypes::command_buttons::in_moveleft | cstypes::command_buttons::in_moveright;
        constexpr std::uint64_t k_climb_replaced=k_move_buttons | cstypes::command_buttons::in_jump | cstypes::command_buttons::in_duck;

        // The climb target from where the hull stands: a climbable step 8..64
        // above the feet, the hull against its lower face, abreast of the lip.
        [[nodiscard]] int find_target(seam_vec origin,float ext_x,float ext_y) {
            int best=-1;float best_rise=1.e9f;
            for(int i=0;i<g_list.count;++i) {
                const auto& s=g_list.items[i];
                if(!(s.caps & mesh_cap_climb)) continue;
                const float rise=s.z-origin.z;
                if(rise<8.f || rise>mesh_climb_step_duck) continue;
                const auto n=to_math(s.normal);
                const float gap=(origin.x-s.a.x)*s.normal.x+(origin.y-s.a.y)*s.normal.y-ledge_extent(n,ext_x,ext_y);
                if(gap<-.05f || gap>1.f) continue;
                const seam_vec t{-s.normal.y,s.normal.x,0.f};
                const float ot=origin.x*t.x+origin.y*t.y;
                const float a0=std::min(s.a.x*t.x+s.a.y*t.y,s.b.x*t.x+s.b.y*t.y),a1=std::max(s.a.x*t.x+s.a.y*t.y,s.b.x*t.x+s.b.y*t.y);
                if(ot<a0 || ot>a1) continue;
                if(rise<best_rise) {best_rise=rise;best=i;}
            }
            return best;
        }

        // Runs the candidates from the current state (jump_tick: the jump is
        // this command). Returns the landing candidate (first in order), its
        // first tick in `first`.
        [[nodiscard]] int plan(systems::input::usercmd* cmd,const systems::local::snapshot& local,bool jump_tick,float view_yaw,
            const ledge_single_key& key,float lip_z,bool ducking_now,float vz_now,int prefer,
            systems::prediction::chain_tick& first) {
            const auto t0=clock_type::now();
            std::array<int,k_cands.size()> order{};
            int n=0;
            if(prefer>=0) order[n++]=prefer;
            for(int i=0;i<static_cast<int>(k_cands.size());++i) if(i!=prefer) order[n++]=i;
            enum : std::uint8_t { r_none, r_land, r_other, r_fell };
            std::array<std::uint8_t,k_cands.size()> result{};
            std::array<systems::prediction::chain_tick,k_cands.size()> firsts{};
            float last_vz=vz_now;
            bool duck_on=ducking_now;
            int ticks=0,current=-1,found=-1;
            const int ran=systems::g_prediction.simulate_batch(cmd,local,n,k_climb_horizon,
                [&](int c,int i) {
                    const auto& cd=k_cands[order[c]];
                    if(i==0) {last_vz=vz_now;duck_on=ducking_now;}
                    systems::prediction::chain_input in{};
                    in.yaw=view_yaw+key.yaw_delta;in.whole_tick=true;
                    in.jump=jump_tick && i==0;
                    // Duck from the apex (first tick after vz turns negative) on.
                    if(cd.duck && !duck_on && !in.jump && last_vz<0.f) duck_on=true;
                    in.duck=cd.duck && duck_on;
                    in.pulse_button=key.button;in.pulse_when=0.f;in.pulse_release=static_cast<float>(cd.k)/64.f;
                    return in;
                },
                [&](int c,int i,const systems::prediction::chain_tick& t) {
                    ++ticks;
                    if(i==0) firsts[c]=t;
                    last_vz=t.velocity.z;
                    const bool ground=(t.flags & cstypes::entity_flags::on_ground)!=0;
                    if(ground && !(jump_tick && i==0)) {
                        result[c]=std::fabs(t.origin.z-lip_z)<k_land_dz ? r_land : r_other;
                        return false;
                    }
                    if(t.velocity.z<0.f && t.origin.z<lip_z-2.f) {result[c]=r_fell;return false;}
                    return true;
                },
                [&](int c) {
                    if(current>=0 && result[current]==r_land) {found=current;return false;}
                    if(ticks>=k_climb_tick_budget || std::chrono::duration<float,std::micro>(clock_type::now()-t0).count()>=k_climb_budget_us) {
                        ++g_climb_stats.cut;return false;
                    }
                    current=c;
                    return true;
                });
            if(found<0 && current>=0 && result[current]==r_land) found=current;
            g_climb_stats.sims+=static_cast<unsigned>(std::max(ran,0));
            g_climb_stats.ticks+=static_cast<unsigned>(ticks);
            if(found<0) return -1;
            first=firsts[found];
            return order[found];
        }

        // The committed command: same layout the chain simulates (start-of-
        // tick pulse [press @0, release @k/64, rest @1]) plus jump/duck edges
        // at when 0 ahead of it.
        bool commit(systems::input::usercmd* cmd,std::uintptr_t pawn,const ledge_single_key& key,float view_yaw,int k,bool jump,bool duck) {
            const auto base=cmd->csgo_user_cmd.mutable_base();
            if(!base) return false;
            struct event { std::uint64_t button{}; bool pressed{}; float when{}; };
            std::array<event,4> ev{};
            int ev_count=0;
            if(jump) ev[ev_count++]={cstypes::command_buttons::in_jump,true,0.f};
            if(duck!=g_climb.duck_sent) ev[ev_count++]={cstypes::command_buttons::in_duck,duck,0.f};
            const float release=std::clamp(std::round(static_cast<float>(k))/64.f,1.f/64.f,63.f/64.f);
            ev[ev_count++]={key.button,true,0.f};
            ev[ev_count++]={key.button,false,release};
            while(base->subtick_moves_size()<ev_count+1) {
                const auto extra=systems::g_input.acquire_subtick_step(base->mutable_subtick_moves());
                if(!extra) return false;
                extra->set_button(0);extra->set_pressed(false);extra->set_when(1.f);extra->set_yaw_delta(0.f);
                extra->set_analog_forward_delta(0.f);extra->set_analog_left_delta(0.f);
            }
            const auto angles=base->mutable_viewangles();
            if(!angles) return false;
            const int steps=base->subtick_moves_size();
            for(int i=0;i<steps;++i) {
                const auto s=base->mutable_subtick_moves(i);
                if(!s) return false;
                s->set_analog_forward_delta(0.f);s->set_analog_left_delta(0.f);s->set_yaw_delta(0.f);s->set_pitch_delta(0.f);
                if(i<ev_count) {s->set_button(ev[i].button);s->set_pressed(ev[i].pressed);s->set_when(ev[i].when);}
                else {s->set_button(0);s->set_pressed(false);s->set_when(1.f);}
            }
            // Keys only: the analog accumulators go back to 0 (impulses are
            // in the previous yaw frame; zero is zero in any frame).
            const auto impulses=systems::g_prediction.pre().last_movement_impulses;
            base->mutable_subtick_moves(0)->set_analog_forward_delta(0.f-impulses.x);
            base->mutable_subtick_moves(0)->set_analog_left_delta(0.f-impulses.y);
            base->set_forwardmove(0.f);base->set_leftmove(0.f);
            angles->set_x(std::clamp(angles->x(),-89.f,89.f));
            angles->set_y(std::remainder(view_yaw+key.yaw_delta,360.f));
            angles->set_z(0.f);
            std::uint64_t wanted=0;
            if(jump) wanted|=cstypes::command_buttons::in_jump;
            if(duck) wanted|=cstypes::command_buttons::in_duck;
            g_climb.sent.send(cmd->buttons.value,cmd->buttons.value_changed,k_climb_replaced,wanted,pawn,cmd->command_number);
            // The pulse key goes down and up inside the tick: an edge, no hold.
            cmd->buttons.value_changed|=key.button;
            g_climb.duck_sent=duck;
            return true;
        }

        // Control back to the user (crouch released with its own edge).
        void hand_back(systems::input::usercmd* cmd) {
            if(g_climb.duck_sent && !(cmd->buttons.value & cstypes::command_buttons::in_duck)) {
                if(const auto base=cmd->csgo_user_cmd.mutable_base())
                    if(const auto step=systems::g_input.acquire_subtick_step(base->mutable_subtick_moves())) {
                        step->set_button(cstypes::command_buttons::in_duck);step->set_pressed(false);step->set_when(0.f);
                        step->set_yaw_delta(0.f);step->set_analog_forward_delta(0.f);step->set_analog_left_delta(0.f);
                    }
                cmd->buttons.value_changed|=cstypes::command_buttons::in_duck;
            }
            g_climb.duck_sent=false;
            g_climb.sent.hand_back(cmd->buttons.value,cmd->buttons.value_changed,cmd->command_number);
        }

        void climb(systems::input::usercmd* cmd,const systems::local::snapshot& local,const contact_probe& probe,std::uint64_t user_buttons,
            std::uint64_t user_changed) {
            const auto& state=systems::g_prediction.pre();
            const auto origin=to_seam(state.networked_origin);
            const auto velocity=to_seam(state.networked_velocity);
            const auto base=cmd->csgo_user_cmd.mutable_base();
            if(!base || !base->viewangles() || !finite3(origin) || !finite3(velocity)) {g_climb.active=false;return;}
            const bool grounded=(state.flags & cstypes::entity_flags::on_ground)!=0;
            const bool user_jump=(user_buttons & cstypes::command_buttons::in_jump)!=0;
            // A fresh press starts a climb; holding it on a step we just
            // landed on goes on up the chain (pega -> pousa -> pulo).
            const bool fresh_press=user_jump && (user_changed & cstypes::command_buttons::in_jump)!=0;
            bool chain_continue=false;
            const bool live=g_climb.pawn==local.pawn && cmd->command_number-g_climb.command==1;
            if(live && g_climb.predicted) {
                const float exy=std::hypot(state.networked_origin.x-g_climb.expect.origin.x,state.networked_origin.y-g_climb.expect.origin.y);
                const float ez=std::fabs(state.networked_origin.z-g_climb.expect.origin.z);
                if(std::isfinite(exy) && std::isfinite(ez)) {
                    ++g_climb_stats.verified;g_climb_stats.err_xy+=exy;g_climb_stats.err_z+=ez;
                    g_climb_stats.err_peak=std::max(g_climb_stats.err_peak,std::max(exy,ez));
                }
            }
            g_climb.predicted=false;
            const bool was_active=g_climb.active && live;
            if(g_climb.active && !live) {++g_climb_stats.aborted;g_climb.active=false;}
            g_climb.pawn=local.pawn;g_climb.command=cmd->command_number;
            if(was_active && grounded) {
                const bool on_lip=std::fabs(origin.z-g_climb.lip_z)<k_land_dz;
                if(on_lip) ++g_climb_stats.landed; else ++g_climb_stats.landed_other;
                diag::writef(diag::level::info,"[mesh climb %u] landed=%s z=%.3f lip=%.3f start=%.3f w=%.4f cand=(k=%d,duck=%d) ticks=%d",
                    g_climb.attempt,on_lip ? "step" : "other",origin.z,g_climb.lip_z,g_climb.start_z,g_climb.w,
                    g_climb.cand>=0 ? k_cands[g_climb.cand].k : -1,g_climb.cand>=0 && k_cands[g_climb.cand].duck ? 1 : 0,g_climb.ticks);
                g_climb.active=false;
                chain_continue=on_lip && user_jump;
            }
            const auto& box=probe.bbox;
            const float ext_x=std::max(-box.mins.x,box.maxs.x),ext_y=std::max(-box.mins.y,box.maxs.y);
            const float view_yaw=base->viewangles()->y();
            systems::prediction::chain_tick first{};
            if(g_climb.active) {
                // In the air: the same run, closed loop from the real state.
                const auto key=ledge_encode_single_key(to_math(seam_vec{-g_climb.normal.x,-g_climb.normal.y,0.f}),view_yaw);
                ++g_climb_stats.replans;
                const int c=key.valid ? plan(cmd,local,false,view_yaw,key,g_climb.lip_z,g_climb.ducking,velocity.z,g_climb.cand,first) : -1;
                if(c<0 || ++g_climb.ticks>k_climb_horizon) {
                    ++g_climb_stats.replan_fail;
                    diag::writef(diag::level::info,"[mesh climb %u] lost z=%.3f lip=%.3f vz=%.2f ticks=%d",g_climb.attempt,origin.z,g_climb.lip_z,velocity.z,g_climb.ticks);
                    g_climb.active=false;
                    hand_back(cmd);
                    return;
                }
                g_climb.cand=c;
                const bool duck=k_cands[c].duck && (g_climb.ducking || velocity.z<0.f);
                if(!commit(cmd,local.pawn,key,view_yaw,k_cands[c].k,false,duck)) {g_climb.active=false;hand_back(cmd);return;}
                g_climb.ducking=duck;
                g_climb.predicted=true;g_climb.expect=first;
                g_climb_tick=true;
                return;
            }
            // On the ground: a new climb only on the user's jump, Pixel Surf on.
            if(!grounded || !(fresh_press || chain_continue) || !settings::g_movement.pixel_surf.value || !g_pixel_surf.engine_trusted()) {
                if(g_climb.sent.valid) hand_back(cmd);
                return;
            }
            const int target=find_target(origin,ext_x,ext_y);
            if(target<0) {++g_climb_stats.no_target;if(g_climb.sent.valid) hand_back(cmd);return;}
            const auto& s=g_list.items[target];
            const auto key=ledge_encode_single_key(to_math(seam_vec{-s.normal.x,-s.normal.y,0.f}),view_yaw);
            if(!key.valid) return;
            ++g_climb_stats.plans;
            const int c=plan(cmd,local,true,view_yaw,key,s.z,false,velocity.z,-1,first);
            if(c<0) {
                ++g_climb_stats.no_plan;
                diag::writef(diag::level::info,"[mesh climb] no-plan z=%.3f lip=%.3f rise=%.2f w=%.4f",origin.z,s.z,s.z-origin.z,s.w);
                if(g_climb.sent.valid) hand_back(cmd);
                return;
            }
            if(!commit(cmd,local.pawn,key,view_yaw,k_cands[c].k,true,false)) return;
            ++g_climb_stats.starts;
            g_climb.active=true;g_climb.cand=c;g_climb.lip_z=s.z;g_climb.start_z=origin.z;g_climb.w=s.w;
            g_climb.normal=s.normal;g_climb.ducking=false;g_climb.ticks=0;++g_climb.attempt;
            g_climb.predicted=true;g_climb.expect=first;
            g_climb_tick=true;
            diag::writef(diag::level::info,"[mesh climb %u] start z=%.3f lip=%.3f rise=%.2f w=%.4f %s cand=(k=%d,duck=%d) chain=%d",
                g_climb.attempt,origin.z,s.z,s.z-origin.z,s.w,mesh_spot_name(s.kind),k_cands[c].k,k_cands[c].duck ? 1 : 0,
                mesh_chain_length(g_list,target));
        }
    }

    const detail::mesh_spot_list& spots() { return g_list; }

    int copy_targets(detail::mesh_spot* out,int max,std::uint8_t caps) {
        if(!out || max<=0) return 0;
        int n=0;
        for(int i=0;i<g_list.count && n<max;++i) if((g_list.items[i].caps & caps)==caps) out[n++]=g_list.items[i];
        return n;
    }

    bool climb_active_this_tick() { return g_climb_tick; }

    void reset() {
        g_reset_requested.store(true,std::memory_order_release);
        clear_published();
    }

    void on_create_move(systems::input::usercmd* cmd) {
        if(g_reset_requested.exchange(false,std::memory_order_acq_rel)) clear_local();
        g_climb_tick=false;
        const bool wanted=settings::g_movement.pixel_surf.value || settings::g_movement.texture_bug.value;
        const auto stop=[] {clear_local();clear_published();};
        if(!cmd || !wanted) {
            if(cmd && g_climb.sent.valid) hand_back(cmd);
            if(g_list.count || g_scan.valid) stop();
            return;
        }
        const auto local=systems::g_local.get();
        if(!local.pawn || !local.is_alive) {stop();return;}
        const auto& state=systems::g_prediction.pre();
        const auto origin=to_seam(state.networked_origin);
        if(!finite3(origin)) {clear_published();return;}
        {
            std::scoped_lock lock(g_mutex);
            g_published.player=to_math(origin);
        }
        const auto probe=make_contact_probe(local.pawn);
        if(!probe) {clear_published();return;}
        ++g_stats.cmds;
        // The user's own buttons before anything here edits the command.
        const std::uint64_t user_buttons=cmd->buttons.value,user_changed=cmd->buttons.value_changed;

        const bool busy=g_pixel_surf.active_this_tick() || g_edgebug.active_this_tick() || g_jumpbug.active_this_tick();
        const bool moved=!g_scan.valid || g_scan.pawn!=local.pawn
            || std::hypot(origin.x-g_scan.center.x,origin.y-g_scan.center.y)>k_rescan_move || std::fabs(origin.z-g_scan.center.z)>24.f;
        const bool stale=cmd->command_number-g_scan.command>=k_rescan_cmds || cmd->command_number<g_scan.command;
        // Climbing: rescan on every landing (the next step comes into the box).
        const bool landing=g_climb.active && (state.flags & cstypes::entity_flags::on_ground)!=0;
        if(moved || stale || landing) {
            if(busy && !landing) ++g_stats.busy;
            else {
                scan(local,*probe,origin);
                g_scan.valid=true;g_scan.pawn=local.pawn;g_scan.center=origin;g_scan.command=cmd->command_number;
                publish();
            }
        }
        if(!busy) climb(cmd,local,*probe,user_buttons,user_changed);
        else if(g_climb.active) {++g_climb_stats.aborted;g_climb.active=false;hand_back(cmd);}
        flush_stats();
        flush_climb_stats();
    }

    void draw(xdraw::draw_list& draw_list) {
        draw_snapshot snap{};
        {
            std::scoped_lock lock(g_mutex);
            snap=g_published;
        }
        const auto now=clock_type::now();
        if(!snap.count || now-snap.time>std::chrono::seconds(2)) return;
        if(!settings::g_movement.pixel_surf.value && !settings::g_movement.texture_bug.value) return;
        const auto eye=snap.player+math::vector3{0.f,0.f,64.f};
        for(int i=0;i<snap.count;++i) {
            const auto& s=snap.spots[i];
            // Pixel = green, ground/climb = amber, fold = cyan, below every bar = grey.
            xdraw::color c{150,150,160,140};
            if(s.caps & mesh_cap_pixel) c={110,255,140,235};
            else if(s.caps & (mesh_cap_ground | mesh_cap_climb)) c={255,196,80,235};
            else if(s.kind==mesh_spot_kind::concave_crease) c={90,215,255,200};
            const auto mid=(s.a+s.b)*.5f;
            const auto d=mid-eye;
            const float dist=std::sqrt(d.x*d.x+d.y*d.y+d.z*d.z);
            if(!std::isfinite(dist) || dist>900.f) continue;
            // Long lips: draw the part near the eye (a 128 u window).
            auto a=s.a,b=s.b;
            const auto ab=b-a;
            const float len=std::sqrt(ab.x*ab.x+ab.y*ab.y);
            if(len>128.f) {
                const float tproj=std::clamp(((eye.x-a.x)*ab.x+(eye.y-a.y)*ab.y)/(len*len),0.f,1.f);
                const float h=64.f/len;
                const float t0=std::clamp(tproj-h,0.f,1.f-2.f*h),t1=t0+2.f*h;
                b=a+ab*t1;a=a+ab*t0;
            }
            const auto sa=systems::g_view.project(a);
            const auto sb=systems::g_view.project(b);
            if(!systems::g_view.projection_valid(sa) || !systems::g_view.projection_valid(sb)) continue;
            draw_list.line(sa.x,sa.y,sb.x,sb.y,xdraw::color{8,10,16,static_cast<std::uint8_t>(c.a/2)},4.f);
            draw_list.line(sa.x,sa.y,sb.x,sb.y,c,2.f);
            const auto sm=systems::g_view.project((a+b)*.5f+math::vector3{0.f,0.f,3.f});
            if(!systems::g_view.projection_valid(sm) || dist>400.f) continue;
            char label[48]{};
            if(s.kind==mesh_spot_kind::concave_crease) std::snprintf(label,sizeof(label),"fold %.2f",s.deg);
            else std::snprintf(label,sizeof(label),"%s %.3f%s",s.kind==mesh_spot_kind::thin_strip ? "strip" : "step",s.w,s.next>=0 ? " ^" : "");
            draw_list.text(std::floor(sm.x),std::floor(sm.y)-12.f,label,c,xdraw::text_style::outlined);
        }
    }
}
