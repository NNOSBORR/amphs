#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <core/systems/systems.hpp>
#include <core/features/features.hpp>
#include <core/settings.hpp>
#include <protection/game_addresses.hpp>
#include "../contact_probe.hpp"
#include "../movement_wish_keys.hpp"
#include "../blockbot_prediction.hpp"
#include "../head_surf.hpp"

// Headsurf (head_surf.hpp): hover on the front edge of a moving player's head.
// Engine half: target pick (alive, solid for us, on the ground, head top within
// reach under our feet), its position at our command's server tick (history +
// blockbot predict), the order the server moves the two players in (learned
// from the hovers it predicts vs. the ones that happen), the commit.
namespace features::movement {
    namespace {
        using namespace detail;

        struct target_info {
            std::uintptr_t controller{}, pawn{};
            std::uint32_t handle{};
            int index{};                    // controller entity index (processing order guess)
            math::vector3 origin{}, velocity{}, mins{}, maxs{};
            std::uint32_t flags{};
            float simulation_time{};
            bool enemy{};
        };

        [[nodiscard]] int convar_int(c_convar* var,int fallback) {
            if(!var) return fallback;
            const int v=var->get<int>();
            return v>=0 && v<16 ? v : fallback;
        }

        // Why a player was not a head target (telemetry [head v1] reject=).
        enum class reject : std::uint8_t { none, self, dead, no_pawn, team, transparent, no_node, bad_data, count };
        [[nodiscard]] reject read_target(const systems::entities::cached& entry,const systems::local::snapshot& local,
            int solid_teammates,int solid_enemies,bool teammates_are_enemies,target_info& out)
        {
            const auto controller=entry.ptr;
            if(!controller || controller==local.controller) return reject::self;
            if(!memory::safe_read<bool>(controller+SCHEMA("CCSPlayerController","m_bPawnIsAlive"_hash)).value_or(false)) return reject::dead;
            const auto handle=memory::safe_read<std::uint32_t>(controller+SCHEMA("CBasePlayerController","m_hPawn"_hash)).value_or(0);
            if(!handle || handle==0xffffffffu) return reject::no_pawn;
            const auto pawn=systems::g_entities.lookup(handle);
            if(!pawn || pawn==local.pawn) return reject::no_pawn;
            if(memory::safe_read<int>(pawn+SCHEMA("C_BaseEntity","m_iHealth"_hash)).value_or(0)<=0) return reject::dead;
            const int team=memory::safe_read<int>(pawn+SCHEMA("C_BaseEntity","m_iTeamNum"_hash)).value_or(0);
            if(team!=2 && team!=3) return reject::team;
            const bool enemy=teammates_are_enemies || local.is_this_other_team(team);
            // mp_solid_teammates / mp_solid_enemies 0 = transparent: no head.
            if(enemy ? solid_enemies==0 : solid_teammates==0) return reject::transparent;
            const auto node=memory::safe_read<std::uintptr_t>(pawn+SCHEMA("C_BaseEntity","m_pGameSceneNode"_hash)).value_or(0);
            const auto collision=memory::safe_read<std::uintptr_t>(pawn+SCHEMA("C_BaseEntity","m_pCollision"_hash)).value_or(0);
            if(!node || !collision) return reject::no_node;
            const auto origin=memory::safe_read<math::vector3>(node+SCHEMA("CGameSceneNode","m_vecAbsOrigin"_hash));
            const auto velocity=memory::safe_read<math::vector3>(pawn+SCHEMA("C_BaseEntity","m_vecVelocity"_hash));
            const auto flags=memory::safe_read<std::uint32_t>(pawn+SCHEMA("C_BaseEntity","m_fFlags"_hash));
            const auto mins=memory::safe_read<math::vector3>(collision+SCHEMA("CCollisionProperty","m_vecMins"_hash));
            const auto maxs=memory::safe_read<math::vector3>(collision+SCHEMA("CCollisionProperty","m_vecMaxs"_hash));
            if(!origin || !velocity || !flags || !mins || !maxs) return reject::bad_data;
            if(!head_finite(*origin) || !head_finite(*velocity) || !head_finite(*mins) || !head_finite(*maxs)) return reject::bad_data;
            if(!(maxs->z-mins->z>16.f) || !(maxs->x-mins->x>8.f) || !(maxs->y-mins->y>8.f)) return reject::bad_data;
            out={controller,pawn,handle,entry.index,*origin,*velocity,*mins,*maxs,*flags,
                memory::safe_read<float>(pawn+SCHEMA("C_BaseEntity","m_flSimulationTime"_hash)).value_or(0.f),enemy};
            return reject::none;
        }

        struct head_stats {
            unsigned cmds{}, airborne{}, targets{}, in_reach{}, early{}, solves{}, runs{}, predicted{}, drives{}, yielded{}, no_catch{};
            unsigned hover_ticks{}, hovers{}, landed{}, fell{};
            // Per player seen in the air: why it was not a target.
            unsigned players{}, far_xy{}, out_height{}, target_air{};
            std::array<unsigned,static_cast<std::size_t>(reject::count)> rejects{};
            int solid_teammates{-1}, solid_enemies{-1};
            // Nearest valid player (any distance): centre distance, feet minus head top.
            bool near_valid{}; float near_dist{1.e9f}, near_height{}; bool near_enemy{};
            int best{};
            unsigned order_checks{}, order_agree{}, order_flips{};
            unsigned verified{};
            float err_xy{}, err_vz{}, err_peak{};
            float us_sum{}, us_peak{};
            std::chrono::steady_clock::time_point next{};
        };

        struct attempt_row {
            std::intptr_t cmd{};
            char decision{};
            float dz{}, overlap{}, vn{}, un{}, vz{}, speed{};
            int face{}; float lambda{}, gain{};
            int status{}, first{}, streak{}, runs{}, key{-1};
            bool target_first{};
            float lead{};
        };
        struct attempt_log {
            unsigned number{};
            bool open{};
            std::uintptr_t pawn{}, target{};
            int target_index{};
            float start_dz{}, start_speed{}, target_speed{};
            int rows{}, dropped{}, hovered{}, best_hover{};
            std::array<attempt_row,512> row{};
            void begin(std::uintptr_t p,std::uintptr_t t,int index,float dz,float speed,float tspeed) {
                if(open && pawn==p && target==t) return;
                end("switch");
                const unsigned n=number+1;
                *this={};
                number=n;open=true;pawn=p;target=t;target_index=index;start_dz=dz;start_speed=speed;target_speed=tspeed;
            }
            attempt_row* add() {
                if(!open) return nullptr;
                if(rows<static_cast<int>(row.size())) return &row[rows++];
                ++dropped;return nullptr;
            }
            void end(const char* why) {
                if(!open) return;
                open=false;
                diag::writef(diag::level::info,"[head attempt %u] end=%s target=%d start=(dz=%.2f,speed=%.1f,target_speed=%.1f)"
                    " hovered=%d best_hover=%d rows=%d dropped=%d",
                    number,why,target_index,start_dz,start_speed,target_speed,hovered,best_hover,rows,dropped);
                for(int i=0;i<rows;++i) {
                    const auto& r=row[i];
                    diag::writef(diag::level::info,"[head attempt %u] cmd=%lld %c dz=%.4f e=%.3f vn=%.2f un=%.2f vz=%.3f v=%.1f"
                        " face=%d lam=%.2f g=%.1f st=%d first=%d streak=%d runs=%d key=%s order=%s lead=%.3f",
                        number,static_cast<long long>(r.cmd),r.decision,r.dz,r.overlap,r.vn,r.un,r.vz,r.speed,
                        r.face,r.lambda,r.gain,r.status,r.first,r.streak,r.runs,
                        wish_key_names[static_cast<std::size_t>(std::clamp(r.key+1,0,8))],r.target_first ? "target" : "us",r.lead);
                }
            }
        };

        struct head_memory {
            std::uintptr_t pawn{}; std::intptr_t command{};
            bool valid{};
            std::uint32_t target_handle{};
            blockbot_history history{};
            int key{-1};
            bool has_policy{}; head_policy policy{};
            // Order learning: hover predicted by the committed wish under each order.
            bool check{}; bool expect_hover[2]{}; float expect_top{};
            int order_score{}; bool order_known{}; bool target_first{};
            bool predicted{}; head_body expect{};
            int hover{};
        };

        void flush(head_stats& s) {
            const auto now=std::chrono::steady_clock::now();
            if(now<s.next) return;
            const auto next=now+std::chrono::seconds(5);
            if(!s.cmds) {s.next=next;return;}
            const float verified=static_cast<float>(std::max(1u,s.verified));
            diag::writef(diag::level::info,
                "[head v1] cmds=%u airborne=%u targets=%u in_reach=%u early=%u solves=%u runs=%u predicted=%u drives=%u yielded=%u no_catch=%u"
                " players=%u reject=(self=%u,dead=%u,no_pawn=%u,team=%u,transparent=%u,no_node=%u,bad=%u,far_xy=%u,height=%u,target_air=%u)"
                " solid=(mates=%d,enemies=%d) nearest=(%s,dist=%.1f,height=%.1f,%s)"
                " hover=(hits=%u,ticks=%u,best=%d) end=(landed=%u,fell=%u) order=(checks=%u,agree=%u,flips=%u)"
                " verify=(n=%u,err_xy=%.4f,err_vz=%.3f,peak=%.4f) us_avg=%.1f us_peak=%.1f",
                s.cmds,s.airborne,s.targets,s.in_reach,s.early,s.solves,s.runs,s.predicted,s.drives,s.yielded,s.no_catch,
                s.players,s.rejects[1],s.rejects[2],s.rejects[3],s.rejects[4],s.rejects[5],s.rejects[6],s.rejects[7],s.far_xy,s.out_height,s.target_air,
                s.solid_teammates,s.solid_enemies,s.near_valid ? "seen" : "none",s.near_valid ? s.near_dist : 0.f,s.near_height,
                s.near_enemy ? "enemy" : "mate",
                s.hovers,s.hover_ticks,s.best,s.landed,s.fell,s.order_checks,s.order_agree,s.order_flips,
                s.verified,s.err_xy/verified,s.err_vz/verified,s.err_peak,
                s.us_sum/static_cast<float>(std::max(1u,s.cmds)),s.us_peak);
            s={};
            s.next=next;
        }
    }

    bool head_surf::drive(systems::input::usercmd* cmd,detail::head_drive& out,bool ledge_recent)
    {
        static head_stats stats{};
        static attempt_log attempt{};
        static head_memory mem{};
        struct flush_guard { ~flush_guard() { flush(stats); } } flusher{};
        out={};
        if(!cmd) {mem={};attempt.end("reset");return false;}
        ++stats.cmds;
        const auto t0=std::chrono::steady_clock::now();
        struct time_guard {
            head_stats& s; std::chrono::steady_clock::time_point start;
            ~time_guard() {
                const float us=std::chrono::duration<float,std::micro>(std::chrono::steady_clock::now()-start).count();
                s.us_sum+=us;s.us_peak=std::max(s.us_peak,us);
            }
        } timer{stats,t0};

        const auto local=systems::g_local.get();
        const auto& state=systems::g_prediction.pre();
        const auto base=cmd->csgo_user_cmd.mutable_base();
        if(!local.pawn || !local.controller || !base || !base->viewangles()) {attempt.end("no-pawn");return false;}
        const bool live=mem.valid && mem.pawn==local.pawn && cmd->command_number-mem.command==1;
        const auto origin=state.networked_origin;
        const auto velocity=state.networked_velocity;
        if(!head_finite(origin) || !head_finite(velocity)) return false;
        const bool grounded=(state.flags & cstypes::entity_flags::on_ground)!=0;
        // Last command's prediction vs. the real state; order learning.
        const float dz_prev=live ? origin.z-mem.expect_top : 99.f;
        const bool hovering=live && !grounded && velocity.z>=-7.f && velocity.z<=-6.f && dz_prev>=0.f && dz_prev<=.1f;
        if(live && mem.predicted) {
            const float exy=std::hypot(origin.x-mem.expect.origin.x,origin.y-mem.expect.origin.y);
            const float evz=std::fabs(velocity.z-mem.expect.velocity.z);
            if(std::isfinite(exy) && std::isfinite(evz)) {
                ++stats.verified;stats.err_xy+=exy;stats.err_vz+=evz;stats.err_peak=std::max(stats.err_peak,exy);
            }
        }
        if(live && mem.check && mem.expect_hover[0]!=mem.expect_hover[1]) {
            ++stats.order_checks;
            const bool believed=mem.expect_hover[mem.target_first ? 1 : 0]==hovering;
            if(believed) ++stats.order_agree;
            // +: target moves first.
            mem.order_score=std::clamp(mem.order_score+(mem.expect_hover[1]==hovering ? 1 : -1),-8,8);
            const bool want=mem.order_score>0;
            if(mem.order_score!=0 && want!=mem.target_first) {mem.target_first=want;++stats.order_flips;}
            mem.order_known=true;
        }
        if(hovering) {
            ++stats.hover_ticks;
            if(live && mem.hover==0) ++stats.hovers;
            mem.hover=live ? mem.hover+1 : 1;
            stats.best=std::max(stats.best,mem.hover);
            attempt.hovered++;attempt.best_hover=std::max(attempt.best_hover,mem.hover);
        } else if(live && mem.hover>0) {
            if(grounded) ++stats.landed; else ++stats.fell;
            mem.hover=0;
        } else mem.hover=0;
        mem.check=mem.predicted=false;
        mem.pawn=local.pawn;mem.command=cmd->command_number;mem.valid=true;

        if(grounded) {attempt.end("ground");mem.has_policy=false;return false;}
        ++stats.airborne;

        // ---- target
        const int solid_teammates=convar_int(CONVAR("mp_solid_teammates"),1);
        const int solid_enemies=convar_int(CONVAR("mp_solid_enemies"),1);
        const auto tae=CONVAR("mp_teammates_are_enemies");
        const bool teammates_are_enemies=tae && tae->get<bool>();
        stats.solid_teammates=solid_teammates;stats.solid_enemies=solid_enemies;
        target_info target{};
        bool found=false;
        float best_score=1.e9f;
        int own_index=-1;
        const auto players=systems::g_entities.get_by_type(systems::entities::type::player);
        for(const auto& entry:players) {
            if(entry.ptr==local.controller) {own_index=entry.index;continue;}
            target_info c{};
            ++stats.players;
            const auto why=read_target(entry,local,solid_teammates,solid_enemies,teammates_are_enemies,c);
            if(why!=reject::none) {++stats.rejects[static_cast<std::size_t>(why)];continue;}
            const float dx=c.origin.x-origin.x,dy=c.origin.y-origin.y;
            const float dist=std::hypot(dx,dy);
            const float height=origin.z-(c.origin.z+c.maxs.z);
            if(dist<stats.near_dist) {stats.near_valid=true;stats.near_dist=dist;stats.near_height=height;stats.near_enemy=c.enemy;}
            if(dist>head_reach_xy) {++stats.far_xy;continue;}
            if(height<-head_reach_below || height>head_reach_above) {++stats.out_height;continue;}
            const float score=dist-(c.handle==mem.target_handle ? 24.f : 0.f);
            if(score<best_score) {best_score=score;target=c;found=true;}
        }
        if(!found) {attempt.end("no-target");mem.has_policy=false;return false;}
        ++stats.targets;
        if((target.flags & cstypes::entity_flags::on_ground)==0) {++stats.target_air;attempt.end("target-air");return false;}
        if(target.handle!=mem.target_handle) {
            mem.target_handle=target.handle;mem.history.reset();mem.has_policy=false;
            mem.order_known=false;mem.order_score=0;
            // Processing order guess: lower controller index first.
            mem.target_first=own_index>=0 && target.index<own_index;
        }
        if(std::isfinite(target.simulation_time) && target.simulation_time>0.f)
            mem.history.push({target.simulation_time,target.origin,target.velocity,true});

        // Target at the START of our command's server tick (before either moves).
        const int tickbase=memory::safe_read<int>(local.controller+SCHEMA("CBasePlayerController","m_nTickBase"_hash)).value_or(0);
        const int sim_tick=cstypes::time_to_ticks(target.simulation_time);
        const int lead_ticks=std::clamp(tickbase-1-sim_tick,0,32);
        const float lead=static_cast<float>(lead_ticks)*cstypes::tick_interval;
        float target_speed_cap=250.f;
        if(const auto services=memory::safe_read<std::uintptr_t>(target.pawn+SCHEMA("C_BasePlayerPawn","m_pMovementServices"_hash)).value_or(0)) {
            const auto v=memory::safe_read<float>(services+SCHEMA("CPlayer_MovementServices","m_flMaxspeed"_hash));
            if(v && std::isfinite(*v) && *v>1.f && *v<1000.f) target_speed_cap=*v;
        }
        auto pred=detail::predict(mem.history,lead,target_speed_cap);
        if(!head_finite(pred.origin) || !head_finite(pred.velocity) || mem.history.size()<2)
            pred={{target.origin.x+target.velocity.x*lead,target.origin.y+target.velocity.y*lead,target.origin.z},target.velocity};
        const math::vector3 target_velocity{pred.velocity.x,pred.velocity.y,0.f};
        const auto box=head_box_at({pred.origin.x,pred.origin.y,target.origin.z},target.mins,target.maxs);

        const float dz=origin.z-box.maxs.z;
        const float speed=std::hypot(velocity.x,velocity.y);
        const auto probe=detail::make_contact_probe(local.pawn);
        const auto services=probe ? probe->services : 0;
        const auto accel_var=CONVAR("sv_airaccelerate");
        const auto wish_var=CONVAR("sv_air_max_wishspeed");
        const auto max_speed=services ? memory::safe_read<float>(services+SCHEMA("CPlayer_MovementServices","m_flMaxspeed"_hash)) : std::nullopt;
        if(!probe || !accel_var || !wish_var || !max_speed) {attempt.end("physics");return false;}
        head_physics ph{probe->gravity,accel_var->get<float>(),*max_speed,wish_var->get<float>(),
            std::isfinite(state.surface_friction) && state.surface_friction>0.f ? state.surface_friction : 1.f};
        const head_hull hull{probe->bbox.mins,probe->bbox.maxs};
        const auto cross=head_find_crossing(dz,velocity.z,ph.gravity);
        ++stats.in_reach;
        if(cross.step<0 || cross.step>head_max_horizon-head_required) {++stats.early;return false;}
        attempt.begin(local.pawn,target.pawn,target.index,dz,speed,std::hypot(target_velocity.x,target_velocity.y));
        auto* const row=attempt.add();
        if(row) {
            row->cmd=cmd->command_number;row->decision='X';row->dz=dz;row->vz=velocity.z;row->speed=speed;
            row->target_first=mem.target_first;row->lead=lead;
        }

        // ---- solve
        const int required=hovering ? head_required_hovering : head_required;
        const int horizon=head_horizon(cross.step,required);
        const auto plan=head_solve({origin,velocity},hull,box,target_velocity,mem.target_first,ph,horizon,required,
            mem.has_policy ? &mem.policy : nullptr);
        ++stats.solves;stats.runs+=static_cast<unsigned>(plan.runs);
        if(!plan.valid) {if(row) row->decision='N';return false;}
        const auto& best=plan.best;
        const auto n=head_face_normal(best.policy.face);
        if(row) {
            row->overlap=head_overlap(best.policy.face,origin,hull,box);
            row->vn=velocity.x*n.x+velocity.y*n.y;row->un=target_velocity.x*n.x+target_velocity.y*n.y;
            row->face=best.policy.face;row->lambda=best.policy.lambda;row->gain=best.policy.gain;
            row->status=static_cast<int>(best.status);row->first=best.first_catch;row->streak=best.streak;row->runs=plan.runs;
        }
        const bool catch_predicted=best.first_catch>=0;
        if(catch_predicted) ++stats.predicted;
        // Nothing to catch: the command stays the user's (hanging on a head
        // that is about to be lost still gets the best effort).
        if(!catch_predicted && !hovering) {++stats.no_catch;if(row) row->decision='-';mem.has_policy=false;return false;}
        // The pixel surf solver owns the command while it drives a world lip,
        // unless we already hang on the head.
        if(ledge_recent && !hovering) {++stats.yielded;if(row) row->decision='Y';return false;}

        // ---- commit (full keys for the whole tick, heading in the viewangle)
        const float view_yaw=base->viewangles()->y();
        wish_encoding key{};
        if(best.first_keys) {
            key=encode_world_wish(best.first_yaw*(180.f/std::numbers::pi_v<float>),view_yaw,live ? mem.key : -1);
            if(key.index<0) return false;
        }
        const auto angles=base->mutable_viewangles();
        if(!angles) return false;
        const int count=base->subtick_moves_size();
        const auto step=systems::g_input.acquire_subtick_step(base->mutable_subtick_moves());
        if(!step) return false;
        constexpr auto movement_buttons=cstypes::command_buttons::in_forward | cstypes::command_buttons::in_back
            | cstypes::command_buttons::in_moveleft | cstypes::command_buttons::in_moveright;
        const auto replaced=movement_buttons | cstypes::command_buttons::in_jump;
        for(int i=0;i<count;++i) {
            const auto old=base->mutable_subtick_moves(i);
            if(!old) continue;
            old->set_analog_forward_delta(0.f);old->set_analog_left_delta(0.f);
            old->set_yaw_delta(0.f);old->set_button(old->button() & ~replaced);
        }
        angles->set_x(std::clamp(angles->x(),-89.f,89.f));
        angles->set_y(std::remainder(view_yaw+key.yaw_delta,360.f));
        angles->set_z(0.f);
        step->set_when(0.f);step->set_button(0);step->set_pressed(false);step->set_yaw_delta(0.f);
        step->set_analog_forward_delta(key.forward-state.last_movement_impulses.x);
        step->set_analog_left_delta(key.left-state.last_movement_impulses.y);
        base->set_forwardmove(key.forward);base->set_leftmove(key.left);

        // Order learning: the same first tick under both orders.
        {
            const math::vector3 w=best.first_keys ? math::vector3{std::cos(best.first_yaw),std::sin(best.first_yaw),0.f} : math::vector3{};
            const float ws=best.first_keys ? ph.max_speed : 0.f;
            for(int k=0;k<2;++k) {
                head_body b{origin,velocity};
                auto bx=box;
                if(k==1) bx=head_box_moved(bx,{target_velocity.x*head_dt,target_velocity.y*head_dt,0.f});
                const auto r=head_air_step(b,hull,bx,w,ws,ph);
                mem.expect_hover[k]=r.clipped && !r.grounded && b.velocity.z>=head_hover_vz_low && b.velocity.z<=head_hover_vz_high;
            }
            mem.check=true;mem.expect_top=box.maxs.z;
        }
        mem.predicted=true;mem.expect=best.first;
        mem.key=key.index;mem.has_policy=true;mem.policy=best.policy;
        ++stats.drives;
        if(row) {row->decision=hovering ? 'H' : 'A';row->key=key.index;}
        out.drove=true;out.replaced=replaced;
        out.wanted=(key.forward>0.f ? cstypes::command_buttons::in_forward : 0)
            | (key.forward<0.f ? cstypes::command_buttons::in_back : 0)
            | (key.left>0.f ? cstypes::command_buttons::in_moveleft : 0)
            | (key.left<0.f ? cstypes::command_buttons::in_moveright : 0);
        out.normal=n;out.overlap=row ? row->overlap : 0.f;out.key=key.index;
        out.hovering=hovering;
        out.reason=hovering ? "head-hover" : "head-approach";
        return true;
    }
}
