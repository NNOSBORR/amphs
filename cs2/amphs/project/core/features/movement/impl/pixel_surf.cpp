#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <core/systems/systems.hpp>
#include <core/features/features.hpp>
#include <core/settings.hpp>
#include <protection/game_addresses.hpp>
#include "../climb_probe.hpp"
#include "../contact_probe.hpp"
#include "../pixel_surf_diagnostics.hpp"
#include "../pixel_surf_prediction.hpp"
#include "../texture_bug_control.hpp"
#include "../texture_bug_parameters.hpp"
#include "../pixel_surf_entry.hpp"
#include "../pixel_surf_spots.hpp"
#include "../pixel_surf_forecast.hpp"
#include "../movement_wish_keys.hpp"
#include "../texture_bug_seam.hpp"
#include "../texture_bug_diagnostics.hpp"
#include "../pixel_surf_wall_jump.hpp"
#include "../pixel_hunt.hpp"
#include "../pixel_surf_trace.hpp"
#include "../pixel_ledge.hpp"
#include "../pixel_ledge_trace.hpp"

namespace features::movement {
    void pixel_surf::on_create_move(systems::input::usercmd* cmd)
    {
        // v28: whether last command went out as the user built it (engine
        // prediction self-check below).
        const bool surf_drove_previous=m_active_this_tick;
        m_active_this_tick = m_contact_confirmed = m_ground_assist = m_defer_hop = false;
        m_ledge_traces=0;
        m_target_normal = {};
        if(m_ledge_quiet>0) --m_ledge_quiet;
        // 10-10 noite: safe mode bloqueia (hang em pixel = humanamente impossivel).
        if ( features::movement_safe_blocked( ) )
            return;
        // [surf trace] hover telemetry (pixel_surf_trace.hpp), telemetry only.
        // Declared first: destroyed last, after every guard below has settled
        // the command. trace_tick.frame is only ever assigned, never read here.
        detail::surf_trace_guard trace_tick{{cmd},m_active_this_tick,m_target_normal};
        static detail::surf_contact_history history{};
        struct history_guard {
            detail::surf_contact_history& value;
            bool keep{};
            ~history_guard() { if (!keep) value={}; }
        } continuity{history};
        // Turn hysteresis (entry wall/key lock, hold tangent side). Only valid
        // across consecutive commands of the same pawn; dropped on any tick
        // that does not refresh it. Plain statics: create-move thread only.
        static detail::pixel_entry_lock entry_lock{};
        // Walls whose entry route just failed (skipped a few commands).
        static detail::pixel_entry_memory entry_memory{};
        static std::uintptr_t entry_memory_pawn{};
        static std::intptr_t entry_memory_command{};
        // v22: entry search state carried across commands (cached route,
        // budget resume). Plain values; dropped on a pawn change or a gap.
        static detail::pixel_entry_cache entry_cache{};
        static std::uintptr_t entry_cache_pawn{};
        static std::intptr_t entry_cache_command{};
        static detail::pixel_hold_state hold_state{};
        // Movement/jump buttons this feature sent last command. Edges
        // (value_changed) are reported against what the SERVER last saw, not
        // against the user's physical keys: re-flagging a held key every tick
        // or never flagging the hand-back made the keys (and legs) flicker.
        // Shared with Edge Bug (movement_wish_keys.hpp).
        static detail::sent_buttons sent{};
        struct turn_guard {
            detail::pixel_entry_lock& entry;
            detail::pixel_hold_state& hold;
            detail::sent_buttons& buttons;
            systems::input::usercmd* cmd{};
            bool keep_entry{},keep_hold{},keep_sent{};
            ~turn_guard() {
                if(!keep_entry) entry={};
                if(!keep_hold) hold={};
                if(!keep_sent) {
                    // Hand-back: whatever now differs from what we sent is an edge.
                    if(cmd) buttons.hand_back(cmd->buttons.value,cmd->buttons.value_changed,cmd->command_number);
                    else buttons={};
                }
            }
        } turns{entry_lock,hold_state,sent,cmd};
        const auto send_buttons=[&](std::uintptr_t replaced,std::uintptr_t wanted,std::uintptr_t pawn) {
            sent.send(cmd->buttons.value,cmd->buttons.value_changed,replaced,wanted,pawn,cmd->command_number);
            turns.keep_sent=true;
        };
        // Texture Bug v1 (grounded seam controller, texture_bug_seam.hpp).
        static detail::tb_state tb{};
        static detail::tb_seam_scanner tb_scanner{};
        // Crouch held by the texture controller ("duck on overlap"). Press and
        // release each emit one subtick edge + value_changed (jumpbug/edgebug
        // rule); never a release over a crouch the user holds. Resolves on
        // every exit path, including ticks where the feature yields.
        static bool tb_ducking{};
        struct tb_duck_guard {
            systems::input::usercmd* cmd{};
            bool& held;
            bool want{};
            ~tb_duck_guard() {
                if(!cmd) { held=false; return; }
                const bool user_held=(cmd->buttons.value & cstypes::command_buttons::in_duck)!=0;
                if(want==held) {
                    if(want) cmd->buttons.value|=cstypes::command_buttons::in_duck;
                    return;
                }
                if(user_held) { held=want; return; }
                if(const auto base=cmd->csgo_user_cmd.mutable_base()) {
                    if(const auto step=systems::g_input.acquire_subtick_step(base->mutable_subtick_moves())) {
                        step->set_button(cstypes::command_buttons::in_duck);
                        step->set_pressed(want);step->set_when(0.f);step->set_yaw_delta(0.f);
                        step->set_analog_forward_delta(0.f);step->set_analog_left_delta(0.f);
                    }
                }
                if(want) cmd->buttons.value|=cstypes::command_buttons::in_duck;
                cmd->buttons.value_changed|=cstypes::command_buttons::in_duck;
                held=want;
            }
        } tb_duck{cmd,tb_ducking};
        // v25 hunt state (pixel_hunt.hpp): plan of the last command, the crouch
        // it holds, observed pins. Plain statics, dropped on a reset (no cmd).
        static detail::hunt_stats hunt_stats{};
        static struct {
            std::uintptr_t pawn{}; std::intptr_t command{}; bool valid{},verified{};
            detail::hunt_candidate winner{}; detail::hunt_tick first{};
        } hunt_plan{};
        static struct { std::uintptr_t pawn{}; std::intptr_t command{}; bool active{}; } hunt_duck{};
        static struct {
            std::uintptr_t pawn{}; std::intptr_t command{}; detail::hunt_tick state{}; bool valid{};
            int streak{}; std::intptr_t last_commit{-1000};
        } hunt_seen{};
        // v28 engine self-check: 1-tick game-movement prediction of the
        // user's own command, compared with the next real state. The search
        // uses the engine only while it keeps matching; otherwise the Edge Bug
        // forecaster (validated in game) stays in charge.
        static struct {
            std::uintptr_t pawn{}; std::intptr_t command{}; bool valid{};
            math::vector3 origin{}; float vz{};
        } engine_check{};
        static struct {
            std::array<std::uint8_t,16> ring{}; int count{}, at{};
            [[nodiscard]] int good() const { int g=0; for(int i=0;i<std::min(count,16);++i) g+=ring[i]; return g; }
            [[nodiscard]] bool trusted() const { const int n=std::min(count,16); return n>=8 && good()>=n-1; }
            void push(bool ok) { ring[at]=ok ? 1 : 0; at=(at+1)%16; ++count; }
        } engine_score{};
        if(!cmd) {hunt_plan={};hunt_duck={};hunt_seen={};engine_check={};}
        detail::surf_diagnostics report{};
        // Pixel Surf v21: hold episodes (consecutive commands the hold
        // controller drove) for telemetry - duration, slip ticks (vz in the
        // pixel range), whether an entry led into it and how it ended.
        // Declared after `report` so it is resolved first on every exit path.
        static struct {
            std::uintptr_t pawn{};
            std::intptr_t last{};
            int length{}, slip{};
            bool from_entry{};
            float start_vz{};           // v23: vz of the first hold command (contact vz bucket)
            bool from_wall_jump{};      // v23: first airborne command after an assisted jump
            bool from_defer{};          // v24: ... whose arm came from a deferred bhop hop
        } episode{};
        static std::uintptr_t entry_pawn{};
        static std::intptr_t entry_command{};
        struct episode_guard {
            decltype(episode)& e;
            detail::surf_diagnostics& r;
            const std::uintptr_t& entry_pawn;
            const std::intptr_t& entry_command;
            systems::input::usercmd* cmd{};
            std::uintptr_t pawn{};
            bool pixel{}, engaged{}, slip{}, airborne{};
            ~episode_guard() {
                if(!cmd) { e={}; return; }
                const bool live=e.length>0 && e.pawn==pawn && cmd->command_number-e.last==1;
                const auto ended=[&] {
                    r.hold_ended=true;r.hold_length=e.length;r.hold_slip_ticks=e.slip;
                    r.hold_start_vz=e.start_vz;r.hold_from_wall_jump=e.from_wall_jump;r.hold_from_defer=e.from_defer;
                };
                if(pixel && engaged) {
                    if(!live) {
                        if(e.length>0) ended();
                        const auto since=cmd->command_number-entry_command;
                        e={pawn,cmd->command_number,0,0,entry_pawn==pawn && since>=1 && since<=2,r.vz,r.wj_handover,
                            r.wj_handover && r.wj_handover_defer};
                        r.hold_first_vz=r.vz;
                        r.hold_started=true;r.hold_after_entry=e.from_entry;
                    }
                    e.last=cmd->command_number;++e.length;e.slip+=slip ? 1 : 0;
                    r.hold_engaged=true;r.hold_slip=slip;
                } else if(e.length>0) {
                    // Ended: lost in the air, or landed / handed elsewhere.
                    ended();
                    r.hold_lost=live && airborne;
                    e={};
                }
            }
        } episode_end{episode,report,entry_pawn,entry_command,cmd};
        // v23 wall jump assist (pixel_surf_wall_jump.hpp). While it holds the
        // jump back it owns the jump bit; edges are reported against what the
        // server saw. On any command it does not own right after one it did,
        // this guard hands the bit back - and a jump still owed (held back
        // last command) is released here, whatever path this command took:
        // the jump is never dropped. Declared after `report`/`episode_end` so
        // it resolves first.
        static detail::wall_jump_state wall_jump{};
        struct jump_guard {
            detail::wall_jump_state& s;
            detail::surf_diagnostics& r;
            systems::input::usercmd* cmd{};
            bool owned{};
            ~jump_guard() {
                if(!cmd) { s={}; return; }
                if(owned || s.jump_command==0 || cmd->command_number-s.jump_command!=1) {
                    if(!owned) {s.jump_command=0;s.pending=false;}
                    return;
                }
                const auto jump=cstypes::command_buttons::in_jump;
                if(s.pending) {
                    // Owed jump: press it now (edge against the released state
                    // the server saw) and keep ownership one more command so
                    // the next one hands the bit back.
                    cmd->buttons.value|=jump;
                    if(!s.server_jump) cmd->buttons.value_changed|=jump;
                    else cmd->buttons.value_changed&=~jump;
                    s.pending=s.armed=false;s.server_jump=true;s.jump_command=cmd->command_number;
                    s.released_command=cmd->command_number;s.released_contact=false;s.released_delay=s.delayed;
                    s.released_from_defer=s.from_defer;
                    r.wj_released=r.wj_exit_release=true;r.wj_delay_count=s.delayed;r.wj_from_defer=s.from_defer;
                    return;
                }
                const bool want=(cmd->buttons.value & jump)!=0;
                if(want!=s.server_jump) cmd->buttons.value_changed|=jump;
                else cmd->buttons.value_changed&=~jump;
                s.jump_command=0;
            }
        } jump_owner{wall_jump,report,cmd};
        // Not const: with Pixel Surf also on, a wall with no seam drops to pixel
        // mode below (texture=false) - see the Texture Bug v33 block.
        // 2026-10-31: the texture key drives impl/texture_bug.cpp (wall strafe);
        // this path only runs with k_texture_bug_wall_strafe off.
        bool texture=!features::k_texture_bug_wall_strafe && settings::g_movement.texture_bug.value;
        static bool previous_texture{};
        if (texture!=previous_texture || !cmd) {history={};tb={};tb_scanner.reset();entry_cache={};}
        previous_texture=texture;
        detail::tb_report tb_report{};
        tb_report.enabled=texture && cmd;
        tb_report.reason=&report.reason;
        if(cmd) tb_report.command=cmd->command_number;
        report.enabled=settings::g_movement.pixel_surf.value || texture || m_replay_assist;
        report.mode=texture ? "texture" : "pixel";
        if (!cmd || !report.enabled) return;
        report.reason="jumpbug-or-edgebug-priority";
        if (g_jumpbug.active_this_tick() || g_edgebug.active_this_tick()) return;
        report.reason="attack-priority";
        if (cmd->buttons.value & (cstypes::command_buttons::in_attack | cstypes::command_buttons::in_second_attack)) return;
        const auto& state=systems::g_prediction.pre();
        report.vz=state.networked_velocity.z;
        report.reason="ground-or-invalid-state";
        // Texture Bug also runs grounded: the reference clip (lust "tb") is
        // mostly done running along a wall at knife speed, not only airborne.
        const bool grounded=(state.flags & cstypes::entity_flags::on_ground)!=0;
        episode_end.airborne=!grounded;
        // Pixel plans from the air (no ground jump plan since v20); the entry
        // re-plans every command. v23: on the ground only the wall jump assist
        // runs, and only for a jump (press edge, jump held with bhop on, or an
        // arm still waiting for contact); any other ground command is left
        // exactly as before.
        const bool user_jump=(cmd->buttons.value & cstypes::command_buttons::in_jump)!=0;
        const bool wall_jump_live=wall_jump.armed && cmd->command_number-wall_jump.command==1;
        const bool wall_jump_wanted=grounded && settings::g_movement.pixel_surf_wall_jump.value
            && (wall_jump_live || (user_jump && ((cmd->buttons.value_changed & cstypes::command_buttons::in_jump)!=0
                || settings::g_movement.bhop.value)));
        if(!grounded && wall_jump.released_command!=0 && cmd->command_number-wall_jump.released_command==1) {
            report.wj_handover=true;report.wj_handover_contact=wall_jump.released_contact;
            report.wj_handover_defer=wall_jump.released_from_defer;
        }
        if(!grounded || cmd->command_number-wall_jump.released_command>1) wall_jump.released_command=0;
        if ((grounded && !wall_jump_wanted)
            || !detail::finite_vector(state.networked_origin) || !detail::finite_vector(state.networked_velocity)
            || !detail::finite_vector(state.last_movement_impulses)) return;
        report.reason="shift-release";
        if (cmd->buttons.value & cstypes::command_buttons::in_sprint) return;
        const auto local=systems::g_local.get();
        report.reason="no-local-pawn";
        if (!local.pawn) return;
        episode_end.pawn=local.pawn;episode_end.pixel=!texture;
        const auto move_type=memory::safe_read<std::uint8_t>(local.pawn+SCHEMA("C_BaseEntity","m_nActualMoveType"_hash));
        report.reason="ladder-noclip-or-invalid-movetype";
        if (!move_type || *move_type==cstypes::move_type::ladder || *move_type==cstypes::move_type::noclip) return;
        const auto base=cmd->csgo_user_cmd.mutable_base();
        report.reason="invalid-command-axes";
        if (!base || !base->viewangles() || !std::isfinite(base->viewangles()->x())
            || !std::isfinite(base->viewangles()->y())) return;
        const auto count=base->subtick_moves_size();
        report.reason="subtick-budget";
        if (count<0 || count>=28) return;
        for (int i=0;i<count;++i) if (!base->mutable_subtick_moves(i)) return;
        report.reason="probe-unavailable";
        const auto probe=detail::make_contact_probe(local.pawn,&report.probe_reason);
        if (!probe) return;
        // v23/v24 wall jump physics (ground model) and candidate faces: probe
        // ring + the surf-spot scanner (spots and raw faces). Shared by the
        // ground assist and the v24 bhop landing check.
        const auto load_wall_jump_physics=[&]() {
            detail::wall_jump_physics physics{};
            // CONVAR caches per call site: one literal per call.
            const auto read=[](auto* var,float fallback) {
                const float value=var ? var->template get<float>() : fallback;
                return std::isfinite(value) && value>0.f ? value : fallback;
            };
            physics.accelerate=read(CONVAR("sv_accelerate"),5.5f);
            physics.friction=read(CONVAR("sv_friction"),5.2f);
            physics.stop_speed=read(CONVAR("sv_stopspeed"),80.f);
            physics.jump_impulse=read(CONVAR("sv_jump_impulse"),detail::wall_jump_impulse);
            const auto speed=memory::safe_read<float>(probe->services+SCHEMA("CPlayer_MovementServices","m_flMaxspeed"_hash));
            physics.max_speed=speed && std::isfinite(*speed) && *speed>0.f ? *speed : 250.f;
            // v24: crouched ground speed (the plan promised contact too early).
            const auto duck=memory::safe_read<float>(probe->services+SCHEMA("CCSPlayer_MovementServices","m_flDuckAmount"_hash));
            if(duck && std::isfinite(*duck) && *duck>.01f) {
                physics.max_speed*=1.f-std::clamp(*duck,0.f,1.f)*(1.f-detail::wall_jump_duck_speed);
                report.wj_ducked=true;
            }
            physics.surface_friction=std::isfinite(state.surface_friction) && state.surface_friction>0.f ? state.surface_friction : 1.f;
            physics.gravity=probe->gravity;
            return physics;
        };
        std::array<detail::pixel_entry_target,detail::surf_spot_capacity+detail::surf_face_capacity> ground_targets{};
        int ground_count=0;
        const auto collect_wall_targets=[&] {
            ground_count=0;
            const auto& spots=pixel_surf_spots::entry_spots();
            for(int i=0;i<std::min(spots.count,detail::surf_spot_capacity);++i)
                ground_targets[ground_count++]={spots.items[i].normal,detail::surf_dot(spots.items[i].contact,spots.items[i].normal),spots.items[i].contact};
            for(int i=0;i<std::min(spots.face_count,detail::surf_face_capacity);++i)
                ground_targets[ground_count++]={spots.faces[i].normal,detail::surf_dot(spots.faces[i].contact,spots.faces[i].normal),spots.faces[i].contact,false,true};
        };
        const int max_delay=std::clamp(static_cast<int>(settings::g_movement.pixel_surf_jump_delay.value),0,detail::wall_jump_max_delay);
        static std::uintptr_t defer_pawn{};
        static std::intptr_t defer_command{};
        if(!grounded && !texture && user_jump && settings::g_movement.bhop.value && settings::g_movement.pixel_surf_wall_jump.value
            && state.networked_velocity.z<=0.f) {
            // --------------------------------------- Pixel Surf v24, bhop landing
            // Bhop presses its hop inside this airborne command when it lands
            // (no ground command): the assist never ran in a chain. Landing
            // within this command (vertical hull trace, bhop's own horizon)
            // next to a hover wall the hull will not touch -> defer the hop to
            // the next, grounded command (wall_jump_landing in the header).
            constexpr float dt=1.f/64.f;
            const float drop=state.networked_velocity.z*dt-probe->gravity*dt*dt*.5f-2.f;
            ++report.traces;
            const auto floor=probe->trace(state.networked_origin,state.networked_origin+math::vector3{0.f,0.f,drop});
            const bool lands=!floor.all_solid && std::isfinite(floor.fraction) && floor.fraction>=0.f && floor.fraction<1.f
                && detail::finite_vector(floor.normal) && floor.normal.z>=probe->standable;
            if(lands) {
                report.hop_checked=true;
                const auto physics=load_wall_jump_physics();
                if(physics.valid()) {
                    collect_wall_targets();
                    const math::vector3 landing{state.networked_origin.x,state.networked_origin.y,
                        state.networked_origin.z+floor.fraction*drop};
                    detail::wall_jump_fail why{};
                    const auto wall=detail::find_wall_jump_wall(*probe,landing,state.networked_velocity,base->viewangles()->y(),
                        physics.rise(),ground_targets.data(),ground_count,nullptr,&report.traces,&why);
                    if(!wall) report.hop_no_wall=true;
                    else {
                        const auto choice=detail::wall_jump_landing(state.networked_velocity,wall->normal,wall->gap,max_delay,physics);
                        report.wj_gap=wall->gap;
                        report.hop_touching=choice==detail::wall_jump_landing_choice::hop;
                        report.hop_far=choice==detail::wall_jump_landing_choice::out_of_reach;
                        if(choice==detail::wall_jump_landing_choice::defer) {
                            m_defer_hop=report.hop_defer=true;
                            defer_pawn=local.pawn;defer_command=cmd->command_number;
                            m_target_normal=wall->normal;
                        }
                    }
                }
            }
        }
        if(grounded) {
            // ------------------------------------------- Pixel Surf v24, ground
            // (v29: the Texture key gets the same ground half - botox auto-align.)
            // Wall jump assist: steer into a hover-capable face and hold the
            // jump back (<= max delay) until the command that touches it.
            report.wj_checked=true;
            const bool live=wall_jump.armed && wall_jump.pawn==local.pawn && cmd->command_number-wall_jump.command==1;
            if(!live) {
                // New arm. Jump ownership/owed jump of the previous command stay
                // (the guard hands them back if this command does not own it).
                auto fresh=detail::wall_jump_state{};
                fresh.jump_command=wall_jump.jump_command;fresh.server_jump=wall_jump.server_jump;
                fresh.pending=wall_jump.pending && wall_jump.jump_command!=0 && cmd->command_number-wall_jump.jump_command==1;
                fresh.delayed=fresh.pending ? wall_jump.delayed : 0;
                fresh.released_command=wall_jump.released_command;
                fresh.released_from_defer=wall_jump.released_from_defer;
                // v24: first ground command after a deferred bhop hop.
                fresh.from_defer=defer_pawn==local.pawn && cmd->command_number-defer_command==1;
                wall_jump=fresh;
            }
            report.wj_new_arm=!live;
            report.wj_from_defer=wall_jump.from_defer;
            const auto physics=load_wall_jump_physics();
            report.reason="wall-jump-physics";
            if(!physics.valid()) return;
            collect_wall_targets();
            const float view_yaw=base->viewangles()->y();
            detail::wall_jump_fail why{};
            const auto wall=detail::find_wall_jump_wall(*probe,state.networked_origin,state.networked_velocity,view_yaw,
                physics.rise(),ground_targets.data(),ground_count,live ? &wall_jump.lock : nullptr,&report.traces,&why);
            if(!wall) {
                // The guard releases a jump still owed.
                report.wj_short_face=why==detail::wall_jump_fail::short_face;
                report.wj_filtered=why==detail::wall_jump_fail::filtered;
                report.wj_tilted=why==detail::wall_jump_fail::tilted;
                report.wj_no_wall=why==detail::wall_jump_fail::no_wall;
                report.wj_lost=live;
                report.reason=report.wj_short_face ? "wall-jump-short-face" : report.wj_filtered ? "wall-jump-filtered"
                    : report.wj_tilted ? "wall-jump-tilted" : "wall-jump-no-wall";
                return;
            }
            const int done=live ? wall_jump.delayed : 0;
            const int remaining=std::max(max_delay-done,0);
            const auto plan=detail::plan_wall_jump(state.networked_velocity,wall->normal,wall->gap,remaining+1,remaining+1,physics);
            report.wj_gap=wall->gap;report.wj_eta=plan.eta;report.distance=wall->gap;
            if(!live && plan.eta==0) {
                // Not reachable within the delay: the jump stays the user's.
                report.wj_far=true;report.reason="wall-jump-far";
                return;
            }
            bool ready=plan.eta==1;
            // v24: a live arm whose contact no longer fits the remaining delay
            // (wall drifting / mispredicted) releases now instead of holding
            // the jump to the cap for nothing.
            report.wj_unreachable=live && plan.eta==0;
            // ------------------------------------------- v29 jump planner
            // With the game's own movement validated (engine_score), the jump
            // goes out on the first command whose simulation - steering into
            // the face as below, jump at tick k, keep pushing (optionally
            // crouch-jumping) - ends in a held pixel. Searched every command;
            // a plan k>0 holds the jump back. No verdict = the v24 heuristic.
            int planned=-1;
            bool planned_duck=false;
            detail::hunt_candidate planned_air{};
            if(engine_score.trusted()) {
                const auto steer=detail::encode_world_direction(plan.wish,view_yaw,live ? wall_jump.key : -1);
                if(steer.index>=0) {
                    ++hunt_stats.jp_runs;
                    const float yaw=view_yaw+steer.yaw_delta;
                    const bool user_crouch=(cmd->buttons.value & cstypes::command_buttons::in_duck)!=0;
                    const int max_k=std::min(remaining,detail::jump_plan_max_delay);
                    const float budget=std::max(4000.f,2.f*static_cast<float>(std::clamp(
                        static_cast<int>(settings::g_movement.pixel_surf_hunt_budget.value),0,8000)));
                    const detail::hunt_tick start{state.networked_origin,state.networked_velocity,true,user_crouch};
                    const auto t0=std::chrono::steady_clock::now();
                    bool cut=false;
                    // Candidates in preference order: earliest jump first, the
                    // plain jump before the crouch-jump.
                    struct jump_option { int k{}; bool duck{}; };
                    std::array<jump_option,2*(detail::jump_plan_max_delay+1)> options{};
                    int option_count=0;
                    for(int k=0;k<=max_k;++k) for(bool duck:{false,true}) {
                        if(user_crouch && !duck) continue;   // never uncrouch the user
                        options[option_count++]={k,duck};
                    }
                    std::array<detail::hunt_pin_tracker,2*(detail::jump_plan_max_delay+1)> trackers{};
                    int current=-1,judged_upto=-1;
                    const auto judge=[&](int c) {
                        if(c<0 || c<=judged_upto || planned>=0) return;
                        judged_upto=c;
                        ++hunt_stats.jp_sims;hunt_stats.jp_ticks+=static_cast<unsigned>(trackers[c].ticks);
                        if(trackers[c].held()) {
                            planned=options[c].k;planned_duck=options[c].duck && !user_crouch;
                            planned_air={{yaw,steer.forward,steer.left,user_crouch || options[c].duck,false},detail::hunt_kind::press,steer.index,-1,0.f};
                        }
                    };
                    const int ran=systems::g_prediction.simulate_batch(cmd,local,option_count,max_k+1+detail::jump_plan_air_ticks,
                        [&](int c,int i) {
                            const auto& o=options[c];
                            return systems::prediction::chain_input{yaw,steer.forward,steer.left,user_crouch || (o.duck && i>=o.k),i==o.k};
                        },
                        [&](int c,int i,const systems::prediction::chain_tick& t) {
                            const auto& o=options[c];
                            const detail::hunt_tick h{t.origin,t.velocity,(t.flags & cstypes::entity_flags::on_ground)!=0,t.ducked};
                            if(i==o.k) {
                                ++hunt_stats.jp_takeoff_checks;
                                if(t.velocity.z>150.f) ++hunt_stats.jp_takeoff_ok;
                            }
                            if(i>o.k+detail::jump_plan_air_ticks) return false;
                            return trackers[c].feed(i,h);
                        },
                        [&](int c) {
                            judge(c-1);
                            if(planned>=0) return false;
                            const float spent=std::chrono::duration<float,std::micro>(std::chrono::steady_clock::now()-t0).count();
                            if(c>0 && spent>=budget) {cut=true;return false;}
                            trackers[c]=detail::hunt_pin_tracker{start,texture,options[c].k+1};
                            current=c;
                            return true;
                        });
                    if(ran<0) cut=true;
                    else if(ran>0) judge(ran-1);
                    const float spent=std::chrono::duration<float,std::micro>(std::chrono::steady_clock::now()-t0).count();
                    hunt_stats.jp_us_sum+=spent;hunt_stats.jp_us_peak=std::max(hunt_stats.jp_us_peak,spent);
                    if(planned>=0) {
                        ++hunt_stats.jp_found;
                        if(planned==0) ++hunt_stats.jp_now; else ++hunt_stats.jp_wait;
                        if(planned_duck) ++hunt_stats.jp_duck;
                    } else if(cut) ++hunt_stats.jp_cut;
                    else ++hunt_stats.jp_none;
                }
            }
            if(planned==0) ready=true;
            bool delay=!ready && done<max_delay && plan.eta>0;
            if(planned>0) delay=done<max_delay;
            if(delay) {
                // Never walk off a ledge while waiting: ground under the hull
                // two commands ahead (along the wall, stopped at the face).
                constexpr float dt=1.f/64.f;
                const auto& v=state.networked_velocity;
                const auto& n=wall->normal;
                const math::vector3 tangent{-n.y,n.x,0.f};
                const float along=v.x*tangent.x+v.y*tangent.y;
                const float closing=std::clamp(std::max(-(v.x*n.x+v.y*n.y),0.f)*2.f*dt,0.f,std::max(wall->gap-.25f,0.f));
                const math::vector3 ahead{state.networked_origin.x+tangent.x*along*2.f*dt-n.x*closing,
                    state.networked_origin.y+tangent.y*along*2.f*dt-n.y*closing,state.networked_origin.z};
                ++report.traces;
                const auto floor=probe->trace(ahead+math::vector3{0.f,0.f,2.f},ahead+math::vector3{0.f,0.f,-6.f});
                const bool supported=!floor.all_solid && std::isfinite(floor.fraction) && floor.fraction<1.f
                    && detail::finite_vector(floor.normal) && floor.normal.z>=probe->standable;
                if(!supported) {delay=false;report.wj_unsupported=true;}
            }
            const bool gave_up=!ready && !delay;
            const auto key=detail::encode_world_direction(plan.wish,view_yaw,live ? wall_jump.key : -1);
            const auto angles=base->mutable_viewangles();
            report.reason="wall-jump-subtick-allocation";
            if(key.index<0 || !angles) return;
            const auto step=systems::g_input.acquire_subtick_step(base->mutable_subtick_moves());
            if(!step) return;
            constexpr auto directions=cstypes::command_buttons::in_forward | cstypes::command_buttons::in_back
                | cstypes::command_buttons::in_moveleft | cstypes::command_buttons::in_moveright;
            const auto jump=cstypes::command_buttons::in_jump;
            for(int i=0;i<count;++i) {
                const auto old=base->mutable_subtick_moves(i);
                old->set_analog_forward_delta(0.f);old->set_analog_left_delta(0.f);old->set_yaw_delta(0.f);
                old->set_button(old->button() & ~(delay ? (directions | jump) : directions));
            }
            angles->set_x(std::clamp(angles->x(),-89.f,89.f));
            angles->set_y(std::remainder(view_yaw+key.yaw_delta,360.f));
            angles->set_z(0.f);
            step->set_button(0);step->set_pressed(false);step->set_when(0.f);step->set_yaw_delta(0.f);
            step->set_analog_forward_delta(key.forward-state.last_movement_impulses.x);
            step->set_analog_left_delta(key.left-state.last_movement_impulses.y);
            base->set_forwardmove(key.forward);base->set_leftmove(key.left);
            send_buttons(directions,
                (key.forward>0.f ? cstypes::command_buttons::in_forward : 0)
                | (key.forward<0.f ? cstypes::command_buttons::in_back : 0)
                | (key.left>0.f ? cstypes::command_buttons::in_moveleft : 0)
                | (key.left<0.f ? cstypes::command_buttons::in_moveright : 0),local.pawn);
            // Jump bit: held back while delaying; released (press edge against
            // what the server saw) on contact / give-up; a jump that was never
            // held back goes out as the user pressed it.
            const bool owned_last=wall_jump.jump_command!=0 && cmd->command_number-wall_jump.jump_command==1;
            const bool owed=wall_jump.pending && owned_last;
            const auto set_jump=[&](bool want) {
                const bool previous=owned_last ? wall_jump.server_jump
                    : ((cmd->buttons.value ^ cmd->buttons.value_changed) & jump)!=0;
                if(want) cmd->buttons.value|=jump; else cmd->buttons.value&=~jump;
                if(previous!=want) cmd->buttons.value_changed|=jump; else cmd->buttons.value_changed&=~jump;
                wall_jump.server_jump=want;wall_jump.jump_command=cmd->command_number;
                jump_owner.owned=true;
            };
            if(delay) set_jump(false);
            else if(owned_last) set_jump(owed || (cmd->buttons.value & jump)!=0);
            wall_jump.pawn=local.pawn;wall_jump.command=cmd->command_number;
            wall_jump.armed=delay;wall_jump.pending=delay;
            if(delay) ++wall_jump.delayed;
            ++wall_jump.steered;
            wall_jump.lock={true,wall->normal,wall->plane};
            wall_jump.key=key.index;
            if(!delay) {
                wall_jump.released_command=cmd->command_number;wall_jump.released_contact=ready;
                wall_jump.released_delay=wall_jump.delayed;
                wall_jump.released_from_defer=wall_jump.from_defer;
            }
            m_active_this_tick=m_ground_assist=true;
            m_target_normal=wall->normal;
            trace_tick.frame.path='w';
            if(planned==0) {
                // The air half starts from the planned input (the hunt tries
                // the live plan first) and keeps a planned crouch-jump crouched.
                hunt_plan={local.pawn,cmd->command_number,true,true,planned_air,{}};
                if(planned_duck) {tb_duck.want=true;hunt_duck={local.pawn,cmd->command_number,true};}
            }
            report.active=report.found_wall=true;
            report.wj_steered=true;report.wj_delayed=delay;report.wj_ready=ready;report.wj_released=!delay;
            report.wj_gave_up=gave_up;report.wj_delay_count=wall_jump.delayed;
            report.encoding=key.index;report.yaw_change=key.yaw_delta;
            report.reason=delay ? "wall-jump-delay" : ready ? "wall-jump-contact" : "wall-jump-gave-up";
            report.sample={state.networked_origin.x,state.networked_origin.y,state.networked_origin.z,
                state.networked_velocity.x,state.networked_velocity.y,state.networked_velocity.z,
                wall->normal.x,wall->normal.y,wall->normal.z,key.forward,key.left,angles->y(),static_cast<float>(plan.eta),
                0.f,0.f,wall->gap,state.networked_velocity.z,probe->gravity};
            return;
        }
        // Climb probe (climb_probe.hpp): log only - from a real hang, how high
        // the game's own movement gets with jump / duck schedules.
        if(!grounded) detail::climb_probe_run(cmd,local,m_target_normal);
        // ------------------------------------------- Texture Bug v33 (seams)
        // Flat wall: air stuck on an open seam of its collision mesh
        // (texture_seam.hpp, impl/texture_seam.cpp). Runs before the pixel
        // magic / slide scan so a fallback below sees pure pixel mode.
        // No seam: Texture alone hands the command back (in game 10-16 13:0x
        // the lip solver pulled the Texture key onto pixel spots, the user
        // wanted the flat wall); with Pixel Surf on too (10-17, "ficar grudado
        // sem sair") the wall goes to the pixel solver - lip hold / steer.
        if(texture && !grounded) {
            detail::seam_drive seam{};
            if(g_texture_seam.drive(cmd,seam) && seam.drove) {
                send_buttons(seam.replaced,seam.wanted,local.pawn);
                cmd->buttons.value_changed|=seam.changed;
                m_active_this_tick=true;m_ledge_quiet=8;
                m_target_normal={seam.normal.x,seam.normal.y,0.f};
                trace_tick.frame.path='t';
                episode_end.engaged=true;
                report.active=report.found_wall=true;
                report.distance=seam.gap;report.encoding=-1;
                report.reason=seam.reason;
                return;
            }
            report.reason="tb-no-seam";
            if(!settings::g_movement.pixel_surf.value) return;
            texture=false;
            report.mode="pixel-from-texture";
            episode_end.pixel=true;
        }
        const bool slipping=state.networked_velocity.z>=-7.f && state.networked_velocity.z<=-6.f;
        float magic=texture ? settings::g_movement.texture_bug_magic.value : slipping ? 30.006001f : 29.933001f;
        if(texture) {
            const auto wishcap=CONVAR("sv_air_max_wishspeed");
            const auto speed=memory::safe_read<float>(probe->services+SCHEMA("CPlayer_MovementServices","m_flMaxspeed"_hash));
            report.reason="texture-air-limit-unavailable";
            if(!wishcap || !speed || !std::isfinite(*speed) || *speed<=0.f) return;
            const float air_cap=wishcap->get<float>();
            if(!std::isfinite(air_cap) || air_cap<=0.f) return;
            const float air_limit=std::min(air_cap,*speed);
            const auto effective=detail::texture_magic(magic,air_limit);
            if(!effective) return;
            magic=grounded ? detail::texture_ground_magic(*effective,air_limit,*speed) : *effective;
        }
        const float distance=texture ? settings::g_movement.texture_bug_distance.value : 5.f;
        if(entry_memory_pawn!=local.pawn) {entry_memory={};entry_memory_pawn=local.pawn;}
        if(cmd->command_number!=entry_memory_command) {entry_memory.age();entry_memory_command=cmd->command_number;}
        if(entry_cache_pawn!=local.pawn || (cmd->command_number!=entry_cache_command && cmd->command_number-entry_cache_command!=1))
            entry_cache={};
        entry_cache_pawn=local.pawn;entry_cache_command=cmd->command_number;
        // Entry candidates from the surf-spot scanner cache (plain values).
        std::array<detail::pixel_entry_target,detail::surf_spot_capacity+detail::pixel_entry_edge_faces+detail::surf_face_capacity> targets{};
        int target_count=0;
        {
            const auto& spots=pixel_surf_spots::entry_spots();
            for(int i=0;i<std::min(spots.count,detail::surf_spot_capacity);++i) {
                const auto& spot=spots.items[i];
                targets[target_count++]={spot.normal,detail::surf_dot(spot.contact,spot.normal),spot.contact};
            }
        }
        const auto load_physics=[&]() -> std::optional<detail::surf_physics> {
            const auto accel=CONVAR("sv_airaccelerate"),wishcap=CONVAR("sv_air_max_wishspeed");
            const auto speed=memory::safe_read<float>(probe->services+SCHEMA("CPlayer_MovementServices","m_flMaxspeed"_hash));
            if(!accel || !wishcap || !speed) return {};
            return detail::surf_physics{probe->gravity,accel->get<float>(),*speed,
                wishcap->get<float>(),state.surface_friction,probe->standable};
        };
        tb_report.grounded=grounded;
        tb_report.origin=state.networked_origin;tb_report.velocity=state.networked_velocity;
        if(texture && !grounded) {
            tb_report.mode=detail::tb_mode::air;
            // After a release (inside the wall) the air path must not pull the
            // player back out with the old slide / auto-entry.
            report.reason="tb-released";
            if(tb.recently_released(local.pawn,cmd->command_number)) {tb_report.mode=detail::tb_mode::released;return;}
        }
        report.reason="no-wall";
        bool control_direct=false;
        const auto control=detail::find_texture_slide(*probe,state.networked_origin,state.networked_velocity,
            base->viewangles()->y(),magic,distance,&report.traces,
            grounded ? detail::texture_ground_slow_turn : 10.f,grounded ? detail::texture_ground_max_turn : 90.f,
            &control_direct);
        trace_tick.frame.magic=magic;
        if(control) {trace_tick.frame.wall_valid=true;trace_tick.frame.wall=control->normal;}
        // Texture never runs grounded except through the wall jump assist above
        // (v4, botox: texture bug is an airborne pin). The v2 seam pusher is gone.
        if(texture && grounded) {report.reason="tb-ground";return;}
        // ---------------------------------------------------- Pixel Surf v22
        // Hold: the v19 controller below, unchanged, whenever the hold's own
        // 5-unit scan AT THE PAWN sees a wall (airborne), or a hold / contact
        // sequence is already running (then the displaced probes may keep it,
        // as in v19 - inside a held crease the scan at the pawn can start
        // solid). v20 engaged it only on an observed natural hold (vz ~ 0 and
        // touching), which practically never happens before the hold's own
        // magic wish creates it: holds=0, pixel surf dead in game.
        // Entry: everywhere else - including a wall seen only by the displaced
        // probes (32 u off / at the ground), which v19 used to line the player
        // up with from afar ("wall-alignment", entry never reached) - the
        // edge-bug-style route below drives the hull into contact before the
        // apex, or the input is not touched.
        // v22 handover: a NEW hold (none live, no contact history) whose wall
        // is in the scan but not touched yet, while there is still time before
        // the apex, is finished by the entry first. The hold's magic wish adds
        // ~0.07 u/s: it never closes a 2-5 u gap, so the apex (where the hover
        // starts) used to pass with the hull still off the face (in-game v21:
        // holds started rising lasted 42-54 ticks with slip=0). If the entry
        // finds no route the hold runs exactly as before.
        bool pixel_entry_mode=false,finishing=false,pixel_engaged=false;
        if(!texture) {
            const auto since_hold=cmd->command_number-hold_state.command;
            const bool hold_live=hold_state.valid && hold_state.pawn==local.pawn && (since_hold==0 || since_hold==1);
            report.displaced_wall=control && !control_direct;
            const bool engaged=control && (control_direct || hold_live || history.stable>0);
            const float gravity_tick=probe->gravity/64.f;
            if(engaged && control_direct && !hold_live && history.stable==0
                && state.networked_velocity.z>=static_cast<float>(detail::pixel_apex_lead_ticks+1)*gravity_tick) {
                const float flat=std::hypot(control->normal.x,control->normal.y);
                if(flat>.5f) {
                    const math::vector3 n{control->normal.x/flat,control->normal.y/flat,0.f};
                    ++report.traces;
                    const auto hit=probe->trace(state.networked_origin+n*.125f,state.networked_origin-n*5.f);
                    const bool seen=!hit.all_solid && std::isfinite(hit.fraction) && hit.fraction>=0.f && hit.fraction<1.f
                        && detail::finite_vector(hit.normal) && detail::surf_dot(hit.normal,n)>.99f;
                    finishing=seen && hit.fraction*5.125f-.125f>detail::pixel_contact_gap;
                }
            }
            pixel_entry_mode=!engaged || finishing;
            pixel_engaged=engaged;
            report.entry_finishing=finishing;
        }
        // ------------------------------------------------------------ Headsurf
        // Pixel catch on the front edge of a moving player's head
        // (head_surf.hpp, impl/head_surf.cpp): only takes the command with a
        // head in reach and a catch predicted (or already hanging on it); a
        // world lip the ledge solver drove lately keeps the command.
        if(!grounded) {
            detail::head_drive head{};
            if(g_head_surf.drive(cmd,head,m_ledge_quiet>0) && head.drove) {
                send_buttons(head.replaced,head.wanted,local.pawn);
                m_active_this_tick=true;
                m_target_normal=head.normal;
                trace_tick.frame.path='H';
                episode_end.engaged=true;
                report.active=report.found_wall=true;
                report.distance=head.overlap;report.encoding=head.key;
                report.reason=head.reason;
                return;
            }
        }
        // ---------------------------------------------- Pixel Surf v32 ledge
        // pixel_ledge.hpp (Solace port): falling next to a ledge whose walkable
        // top is within reach, search one continuous push with the game's own
        // movement; commit the centre of the catching interval, or steer the
        // gap to 1/32 when nothing catches. The v24 hold keeps what it already
        // rides (jump started touching the face); rising commands run here only
        // once the fall back to the top fits the horizon (2026-10-31).
        static detail::ledge_stats ledge_stats{};
        // [pixel attempt N] per-attempt, per-command trace (pixel_ledge_trace.hpp).
        static detail::ledge_trace ledge_trace_log{};
        static struct {
            std::uintptr_t pawn{}; std::intptr_t command{}; bool valid{};
            detail::ledge_target lock{};
            bool has_p{}; float p{}, low{}, high{};
            int key{-1};
            bool drove{}, verify{}, hanging{};
            bool has_policy{}; detail::ledge_policy policy{};
            // Approach grid: where the budget cut the last command's batch with
            // nothing caught - the next command of the same lock resumes there.
            // In game 2026-11-13 a 24-32 tick horizon fit 5-7 of the 36
            // controllers and every command re-ran the same first ones.
            int grid_cursor{};
            // Last command the ledge solver drove (survives the per-command
            // resets below): within ledge_keep_commands of it the solver keeps
            // the command - the v24 hold taking over after a single miss broke
            // the hang after 1-3 ticks in game (2026-10-15 12:31, hold_riding=100).
            std::uintptr_t drive_pawn{}; std::intptr_t drive_command{};
            float along{};
            detail::ledge_tick predicted{};
            bool ride_side{};   // v24 hold tangent side of the last ride commit (key hysteresis)
            // Vertex (curve): the plan whose k1 tick the last command sent (its
            // k2 start pulse is due now), and the episode of the vertex in range.
            struct { bool valid{}; std::intptr_t command{}; detail::ledge_vertex vx{}; detail::ledge_vertex_plan plan{}; } vertex_plan{};
            struct {
                bool active{}, switched{}; std::uintptr_t pawn{};
                math::vector3 point{}; float angle{}, last_tau{};
                std::intptr_t switch_command{}, last_command{};
            } vertex_episode{};
        } ledge_state{};
        struct ledge_flush_guard { ~ledge_flush_guard() { detail::flush_ledge_stats(ledge_stats); } } ledge_flush{};
        // [pixel lab N] (2026-10-17 research): on the first hanging commands of
        // an attempt, one constant world wish per command is run 64 ticks in the
        // engine - 36 directions every 10 deg from the motion along the lip plus
        // no keys - and how long each one keeps hanging, the along speed it ends
        // with and the gap are logged. Answers "what input holds longer / gains
        // speed" from the engine itself. At most 6 labs per game session.
        static struct lab_state {
            unsigned attempt{}; int next{}; bool active{}; int labs{};
            float along0{}, gap0{}, dz0{};
            std::array<int,detail::ledge_lab_count> hold{}; std::array<float,detail::ledge_lab_count> along{}, gap{};
        } pixel_lab{};
        if(!grounded && [&]() -> bool {
            // Texture Bug key = air stuck on the lip (v32c, RE 10-14): brake the
            // along-wall speed, then sub-tick key pulses into the face.
            const bool stuck=texture;
            const bool live=ledge_state.valid && ledge_state.pawn==local.pawn && cmd->command_number-ledge_state.command==1;
            const bool drove_last=live && ledge_state.drove;
            if(drove_last && ledge_state.verify) {
                const float exy=std::hypot(state.networked_origin.x-ledge_state.predicted.origin.x,
                    state.networked_origin.y-ledge_state.predicted.origin.y);
                const float evz=std::fabs(state.networked_velocity.z-ledge_state.predicted.velocity.z);
                if(std::isfinite(exy) && std::isfinite(evz)) {
                    ++ledge_stats.verified;ledge_stats.err_xy_sum+=exy;ledge_stats.err_vz_sum+=evz;
                    ledge_stats.err_xy_peak=std::max(ledge_stats.err_xy_peak,exy);
                }
            }
            {
                const float vz=state.networked_velocity.z;
                const bool hang=drove_last && vz>=-7.f && vz<=-6.f
                    && std::hypot(state.networked_velocity.x,state.networked_velocity.y)>=5.f;
                // Real along-wall speed while hanging (v32b gain check).
                const auto& n=ledge_state.lock.normal;
                const auto& v=state.networked_velocity;
                const float vn=v.x*n.x+v.y*n.y;
                const float along=std::hypot(v.x-n.x*vn,v.y-n.y*vn);
                if(hang) {
                    ++ledge_stats.hang_ticks;
                    if(!ledge_state.hanging) ++ledge_stats.hits;
                    else if(std::isfinite(along) && std::isfinite(ledge_state.along)) {
                        ledge_stats.gain_sum+=along-ledge_state.along;++ledge_stats.gain_ticks;
                    }
                }
                ledge_state.hanging=hang;ledge_state.along=along;
                if(drove_last && std::fabs(vz)<1.e-3f && std::hypot(v.x,v.y)<1.f) ++ledge_stats.stuck_seen;
                // Vertex episode outcome: hanging on the command after the switch
                // = crossed; the hang ending (or the solver leaving it) = lost.
                auto& ve=ledge_state.vertex_episode;
                if(ve.active) {
                    const auto since_switch=cmd->command_number-ve.switch_command,since_seen=cmd->command_number-ve.last_command;
                    int outcome=0;     // 1 crossed, -1 lost
                    if(ve.pawn!=local.pawn) outcome=-1;
                    else if(ve.switched) outcome=since_switch>=1 ? (since_switch==1 && hang ? 1 : -1) : 0;
                    else if(since_seen>3 || (since_seen>=1 && !hang)) outcome=-1;
                    if(outcome) {
                        ++(outcome>0 ? ledge_stats.vertex_crossed : ledge_stats.vertex_lost);
                        ledge_trace_log.vertex_outcome(outcome>0);
                        ve.active=false;
                    }
                }
            }
            const auto keep_lock=live ? ledge_state.lock : detail::ledge_target{};
            const bool had_p=live && ledge_state.has_p;
            const float last_p=ledge_state.p,last_low=ledge_state.low,last_high=ledge_state.high;
            const int last_key=live ? ledge_state.key : -1;
            const bool had_policy=live && ledge_state.has_policy;
            const auto last_policy=ledge_state.policy;
            const int last_grid_cursor=live ? ledge_state.grid_cursor : 0;
            ledge_state.grid_cursor=0;
            ledge_state.drove=ledge_state.verify=false;
            ++ledge_stats.cmds;
            // 2026-10-31: rising commands run too. Until then only vz<=0 got here
            // and the approach began after the apex - in game 21:18 the lock came
            // 8.6 u from the face with 10.7 u left to fall, out of air-accel reach
            // (every run "off"). A rising command the v24 hold rides (wall at the
            // pawn, and this solver did not bring it there) stays with it; the
            // rest wait until the fall back to the top fits the horizon (after
            // the search, below).
            const bool rising=state.networked_velocity.z>0.f;
            const auto since_hold=cmd->command_number-hold_state.command;
            const bool hold_live=hold_state.valid && hold_state.pawn==local.pawn && (since_hold==0 || since_hold==1);
            const bool ledge_recent=ledge_state.drive_pawn==local.pawn
                && cmd->command_number-ledge_state.drive_command>=0 && cmd->command_number-ledge_state.drive_command<=detail::ledge_keep_commands;
            if(rising && (stuck || (pixel_engaged && !ledge_recent))) {++ledge_stats.rising;ledge_state.valid=false;ledge_trace_log.end("rising");return false;}
            if(hold_live && history.stable>0 && !ledge_recent) {++ledge_stats.hold_riding;ledge_state.valid=false;ledge_trace_log.end("v24-hold");return false;}
            const auto physics=load_physics();
            if(!physics) return false;
            const auto& box=probe->bbox;
            const float ext_x=std::max(-box.mins.x,box.maxs.x),ext_y=std::max(-box.mins.y,box.maxs.y);
            auto thin_probe=*probe;
            thin_probe.bbox={{-detail::ledge_thin,-detail::ledge_thin,0.f},{detail::ledge_thin,detail::ledge_thin,detail::ledge_thin}};
            const auto thin=[&](const math::vector3& a,const math::vector3& b) {
                const auto r=thin_probe.trace(a,b);
                detail::ledge_hit h{};
                h.solid=r.all_solid!=0;
                h.hit=std::isfinite(r.fraction) && r.fraction>=0.f && r.fraction<1.f;
                const float f=std::isfinite(r.fraction) ? r.fraction : 1.f;
                h.end={a.x+(b.x-a.x)*f,a.y+(b.y-a.y)*f,a.z+(b.z-a.z)*f};
                h.normal=r.normal;
                return h;
            };
            detail::ledge_search_stats search{};
            detail::ledge_target corner{},convex{};
            const auto found=detail::find_ledge(thin,state.networked_origin,ext_x,ext_y,probe->standable,
                keep_lock.valid ? &keep_lock : nullptr,&search,&corner);
            ledge_stats.traces+=static_cast<unsigned>(search.traces);
            m_ledge_traces=search.traces;
            // Hanging on the locked lip: keep it when this command's search missed
            // it or preferred another face (trace 12:28 Nuke: 11 of ~45 hangs on
            // long lips ended by a supports/rail hit that swapped the target).
            std::optional<detail::ledge_target> held_lock{};
            if(keep_lock.valid) {
                const float vzc=state.networked_velocity.z;
                const float dzl=state.networked_origin.z-keep_lock.top;
                const float gl=detail::ledge_gap_at(keep_lock,state.networked_origin,ext_x,ext_y);
                const bool on_lock=vzc>=detail::ledge_catch_vz_low && vzc<=detail::ledge_catch_vz_high
                    && dzl>=-1.f && dzl<=.25f && gl>-.01f && gl<2.f*detail::ledge_gap_window;
                // A polyline lip (curve): the next segment's face is "the same
                // ledge" for ledge_same, but the hull hangs on the locked one until
                // the vertex switch moves the lock (search from the hull centre
                // already sees the next face while the hull straddles the vertex).
                const bool turned=found && found->normal.x*keep_lock.normal.x+found->normal.y*keep_lock.normal.y
                    <std::cos(detail::ledge_vertex_min_deg*(std::numbers::pi_v<float>/180.f));
                if(on_lock && (!found || !detail::ledge_same(*found,keep_lock) || turned)) {
                    held_lock=keep_lock;held_lock->height=dzl;held_lock->gap=gl;
                    ++ledge_stats.lock_held;
                }
            }
            if(!found && !held_lock) {
                ledge_stats.miss_no_top+=static_cast<unsigned>(search.no_top);ledge_stats.miss_top_rejected+=static_cast<unsigned>(search.top_rejected);ledge_stats.miss_top_height+=static_cast<unsigned>(search.top_height);
                ledge_stats.miss_no_face+=static_cast<unsigned>(search.no_face);ledge_stats.miss_face_rejected+=static_cast<unsigned>(search.face_rejected);
                ledge_stats.miss_gap_far+=static_cast<unsigned>(search.gap_far);
            }
            if(!found && !held_lock) {++ledge_stats.no_ledge;ledge_state.valid=false;ledge_trace_log.end("no-ledge");return false;}
            const auto& l=held_lock ? *held_lock : *found;
            if(rising) {
                // The policy runs classify at the top band on the way DOWN: the
                // whole climb + fall must fit one horizon, else the runs end in
                // the air and the fallback steer would only brake the user.
                const int fall=detail::ledge_ticks_to_top(l.height,state.networked_velocity.z,physics->gravity);
                if(fall<0 || fall+detail::ledge_required+detail::ledge_horizon_tail>detail::ledge_max_horizon) {
                    ++ledge_stats.rising;ledge_state.valid=false;ledge_trace_log.end("rising");return false;
                }
                ++ledge_stats.rising_runs;
            }
            ++ledge_stats.locks;
            if(search.far_hits) ++ledge_stats.far_locks;
            const bool same=keep_lock.valid && detail::ledge_same(l,keep_lock);
            if(keep_lock.valid && !same) ++ledge_stats.lock_changes;
            ledge_state.pawn=local.pawn;ledge_state.command=cmd->command_number;ledge_state.valid=true;ledge_state.lock=l;
            ledge_state.has_p=false;ledge_state.has_policy=false;ledge_state.key=last_key;
            ledge_trace_log.begin(local.pawn,cmd->command_number,l,state.networked_origin,state.networked_velocity,ext_x,ext_y);
            auto* const trace_row=ledge_trace_log.current;
            if(trace_row) trace_row->decision='X';
            const float vz=state.networked_velocity.z;
            if(detail::ledge_too_early(l.height,vz,physics->gravity)) {++ledge_stats.early;if(trace_row) trace_row->decision='E';return false;}
            // Hanging = slow vertical AND at the top band: the jump apex also has
            // vz in that range (trace 22:03: "hanging" 30 u above the top).
            const bool hanging_now=vz>=detail::ledge_catch_vz_low && vz<=detail::ledge_catch_vz_high
                && l.height<=detail::ledge_catch_dz_high;
            const int required=hanging_now ? detail::ledge_required_hanging : detail::ledge_required;
            const int to_top=detail::ledge_ticks_to_top(l.height,vz,physics->gravity);
            const int horizon=detail::ledge_horizon(to_top,required);
            // The crossing is 1-3 ticks away: the constant-push off/over bisection
            // gets the whole budget (the catch lies on that boundary, and over 1-3
            // ticks a constant push does not pile up normal speed). The
            // controllers approach from further out. In game (21:26) they crossed
            // with the gap in the window but ~0 inward speed - the SAT also needs
            // |dn| >= gap*|dz|/(height+...) - while the bisection never ran (cut).
            const bool final_approach=!hanging_now && to_top>=1 && to_top<=detail::ledge_final_ticks;
            if(final_approach) ++ledge_stats.final_cmds;
            if(trace_row) {trace_row->final_approach=final_approach;trace_row->hanging=hanging_now;}
            const float friction=std::isfinite(physics->friction) && physics->friction>0.f ? physics->friction : 1.f;
            const float view_yaw=base->viewangles()->y();
            const auto frame=detail::make_ledge_frame(l.normal,state.networked_velocity,view_yaw,physics->air_wish,
                physics->acceleration*physics->max_speed/64.f*friction);
            if(!frame.valid) return false;
            const bool duck=(cmd->buttons.value & cstypes::command_buttons::in_duck)!=0;
            const auto user_held=cmd->buttons.value;
            const int steer=detail::ledge_steer_desire(l.normal,view_yaw,
                ((user_held & cstypes::command_buttons::in_forward) ? 1.f : 0.f)-((user_held & cstypes::command_buttons::in_back) ? 1.f : 0.f),
                ((user_held & cstypes::command_buttons::in_moveleft) ? 1.f : 0.f)-((user_held & cstypes::command_buttons::in_moveright) ? 1.f : 0.f));
            const auto encode=[&](float p) {
                return detail::encode_world_direction(stuck ? detail::ledge_brake_direction(frame,p) : detail::ledge_push_direction(frame,p),
                    view_yaw,last_key);
            };
            const auto input_of=[&](float p) {
                const auto key=encode(p);
                if(key.index<0) return systems::prediction::chain_input{std::numeric_limits<float>::quiet_NaN()};
                return systems::prediction::chain_input{view_yaw+key.yaw_delta,key.forward,key.left,duck,false};
            };
            const detail::ledge_tick now{state.networked_origin,state.networked_velocity,false};
            // Keys of the non-push hold controllers (ledge_policy::hold); index -1
            // = neutral (no keys), still a valid command.
            const float hold_accel=physics->acceleration*physics->max_speed/64.f*friction;   // = accel_tick (declared below)
            bool ride_side_out=ledge_state.ride_side;
            const auto hold_key=[&](const detail::ledge_policy& policy,const math::vector3& origin,const math::vector3& v,int previous)->std::optional<detail::wish_encoding> {
                if(policy.hold==4) {
                    const auto yaw=detail::ledge_corner_wish(l,convex,policy.gap_target,policy.gain,origin,v,ext_x,ext_y,
                        physics->air_wish,hold_accel);
                    if(!yaw) return std::nullopt;
                    const auto key=detail::encode_world_wish(*yaw,view_yaw,previous);
                    if(key.index<0) return std::nullopt;
                    return key;
                }
                if(policy.hold==1) return detail::encode_coast(v,view_yaw,physics->air_wish,previous);
                if(policy.hold==7) {
                    const auto yaw=detail::ledge_lean_yaw(l.normal,v,policy.gain,policy.bias);
                    if(!yaw) return std::nullopt;
                    const auto key=detail::encode_world_wish(*yaw,view_yaw,previous);
                    if(key.index<0) return std::nullopt;
                    return key;
                }
                if(policy.hold==6) {
                    const auto yaw=detail::ledge_gain_wish_yaw(l.normal,v,physics->air_wish,policy.gain);
                    if(!yaw) return std::nullopt;
                    const auto key=detail::encode_world_wish(*yaw,view_yaw,previous);
                    if(key.index<0) return std::nullopt;
                    return key;
                }
                if(policy.hold==5) {
                    const float sx=-l.normal.y*policy.bias,sy=l.normal.x*policy.bias;
                    const auto key=detail::encode_world_wish(std::atan2(sy,sx)*(180.f/std::numbers::pi_v<float>),view_yaw,previous);
                    if(key.index<0) return std::nullopt;
                    return key;
                }
                if(policy.hold==3) {
                    const auto yaw=detail::ledge_nudge_yaw(l.normal,v,physics->air_wish,policy.gain,policy.bias);
                    if(!yaw) return std::nullopt;
                    const auto key=detail::encode_world_wish(*yaw,view_yaw,previous);
                    if(key.index<0) return std::nullopt;
                    return key;
                }
                const bool slip=v.z>=-7.f && v.z<=-6.f;
                // Key + side hysteresis from the previous command (2026-10-16
                // "tremilique nas pernas": without it the W/A/S/D combination
                // flipped at the 22.5 deg boundary tick to tick).
                detail::pixel_hold_state prev{};
                if(previous>=0) {prev.valid=true;prev.normal=l.normal;prev.side=ledge_state.ride_side;prev.key=previous;}
                const auto held=detail::pixel_hold(l.normal,v,view_yaw,slip ? 30.006001f : 29.933001f,previous>=0 ? &prev : nullptr);
                if(!held) return std::nullopt;
                ride_side_out=held->side;
                return detail::wish_encoding{held->forward,held->left,held->yaw_delta,held->key};
            };
            std::optional<detail::wish_encoding> hold_commit{};
            // ---- catch search (one state save, adaptive candidates)
            detail::ledge_planner planner{};
            // v32b: hang on the push of maximal along-wall gain (lust.rip devlog).
            if(!stuck) planner.prefer_gain(detail::ledge_gain_push(frame,physics->air_wish));
            planner.seed(had_p && same ? &last_p : nullptr,had_p && same ? &last_low : nullptr,had_p && same ? &last_high : nullptr);
            std::array<float,detail::ledge_max_samples> ps{};
            std::array<detail::ledge_tick,detail::ledge_max_samples> firsts{};
            detail::ledge_tracker tracker{};
            int sim_ticks=0,processed=0;
            bool cut=false;
            const auto t0=std::chrono::steady_clock::now();
            const auto elapsed=[&] { return std::chrono::duration<float,std::micro>(std::chrono::steady_clock::now()-t0).count(); };
            // ---- closed-loop catch search (v32d, pixel only): each candidate is a
            // controller re-solved on every simulated tick (pixel_ledge.hpp).
            const float accel_tick=physics->acceleration*physics->max_speed/64.f*friction;
            struct policy_run {
                detail::ledge_policy policy{};
                detail::ledge_status status{};
                int stuck_ticks{}, first_catch{-1}, streak{};
                bool crossed{}; float cross_gap{}, cross_vn{}, cross_dz{};
                detail::ledge_tick first{};
                float first_p{};
                int corner{};           // 1: concave corner lip (push law), 2: convex (hold 4), 0: l
            };
            std::optional<policy_run> policy_pick{};
            std::optional<float> policy_closest{};
            std::optional<policy_run> closest_run{};
            bool picked_hold=false;
            // ---- vertex ahead (curve, pixel_ledge.hpp "vertex"): hanging and
            // sliding toward the next segment of a polyline lip, the engine runs
            // pulse-pair plans (brake / lead ticks, k1 pulse at the end of a tick,
            // k2 at the start of the next, then no keys on the new segment); the
            // first one still hanging ledge_vertex_hold ticks past the switch is
            // committed. The k2 tick moves the lock to the new segment.
            if(!stuck && hanging_now) {
                auto& ve=ledge_state.vertex_episode;
                auto& warm=ledge_state.vertex_plan;
                const bool warm_live=warm.valid && live && cmd->command_number-warm.command==1;
                warm.valid=false;
                std::optional<detail::ledge_vertex> vertex{};
                if(warm_live) vertex=warm.vx;
                else {
                    int vertex_traces=0;
                    vertex=detail::find_vertex(thin,l,state.networked_origin,state.networked_velocity,ext_x,ext_y,probe->standable,&vertex_traces);
                    ledge_stats.traces+=static_cast<unsigned>(vertex_traces);
                }
                const float tau=vertex ? detail::ledge_vertex_ticks(l,*vertex,state.networked_origin,state.networked_velocity,ext_x,ext_y) : -1.f;
                if(vertex && !warm_live && !(tau>=0.f && tau<=static_cast<float>(detail::ledge_vertex_max_lead)+1.2f)) vertex.reset();
                if(vertex) {
                    ++ledge_stats.vertex_cmds;
                    const bool same_vertex=ve.active && ve.pawn==local.pawn
                        && std::hypot(ve.point.x-vertex->point.x,ve.point.y-vertex->point.y)<2.f;
                    if(!same_vertex) {
                        if(ve.active && !ve.switched) {++ledge_stats.vertex_lost;ledge_trace_log.vertex_outcome(false);}
                        ve={};ve.active=true;ve.pawn=local.pawn;ve.point=vertex->point;ve.angle=vertex->angle;
                        ++ledge_stats.vertex_seen;ledge_stats.vertex_angle_sum+=vertex->angle;
                        ledge_trace_log.vertex_seen_event(vertex->angle);
                    }
                    if(!ve.switched) {ve.last_command=cmd->command_number;ve.last_tau=tau;}
                    if(trace_row) {trace_row->vertex_angle=vertex->angle;trace_row->vertex_convex=vertex->convex;trace_row->vertex_ticks=tau;}
                }
                std::array<detail::ledge_vertex_plan,detail::ledge_vertex_max_plans> plans{};
                int plan_count=0;
                const float slice_gain=detail::ledge_slice_gain(accel_tick);
                const float vt=vertex ? state.networked_velocity.x*vertex->tangent.x+state.networked_velocity.y*vertex->tangent.y : 0.f;
                if(vertex && warm_live) {
                    // Stage 2 of the plan sent last command: the start pulse now.
                    const auto& p0=warm.plan.pair;
                    for(const auto& p:{detail::ledge_vertex_pair{0,0.f,p0.k2,p0.d2},detail::ledge_vertex_pair{0,0.f,4,0.f},
                        detail::ledge_vertex_pair{0,0.f,8,0.f},detail::ledge_vertex_pair{0,0.f,16,10.f},detail::ledge_vertex_pair{0,0.f,p0.k2,30.f},
                        detail::ledge_vertex_pair{0,0.f,0,0.f}}) {
                        bool dup=false;
                        for(int i=0;i<plan_count;++i) dup|=plans[i].pair.k2==p.k2 && plans[i].pair.d2==p.d2;
                        if(!dup && plan_count<static_cast<int>(plans.size())) plans[plan_count++]={0,0,p,1,0.f};
                    }
                } else if(vertex) plan_count=detail::ledge_vertex_plans(*vertex,tau,vt,slice_gain,
                    std::hypot(state.networked_velocity.x,state.networked_velocity.y),plans);
                if(plan_count>0) {
                    const int steps_before=base->subtick_moves_size();
                    bool steps_ok=true;
                    while(base->subtick_moves_size()<3) {
                        const auto extra=systems::g_input.acquire_subtick_step(base->mutable_subtick_moves());
                        if(!extra) {steps_ok=false;break;}
                        extra->set_button(0);extra->set_pressed(false);extra->set_when(1.f);extra->set_yaw_delta(0.f);
                        extra->set_analog_forward_delta(0.f);extra->set_analog_left_delta(0.f);
                    }
                    // Pulse steps only stay on a pulse commit (the regular commit
                    // appends a when-0 step: after a when-1 step it would be dropped).
                    const auto trim_steps=[&] {
                        if(const auto moves=base->mutable_subtick_moves(); moves && moves->m_current_size>steps_before) moves->m_current_size=steps_before;
                    };
                    if(!steps_ok) {trim_steps();plan_count=0;}
                    const auto& vx=*vertex;
                    // Plan c: brake at the end of tick 0, k1 at `lead`, k2 one tick
                    // later (stage 1: k2 at tick 0), no keys otherwise.
                    const auto k1_tick=[](const detail::ledge_vertex_plan& p) { return p.stage==1 ? -1 : p.lead; };
                    const auto k2_tick=[](const detail::ledge_vertex_plan& p) { return p.stage==1 ? 0 : p.lead+1; };
                    const auto pulse_input=[&](const math::vector3& dir,int slices,bool start) {
                        systems::prediction::chain_input in{view_yaw,0.f,0.f,duck,false};
                        const auto key=detail::ledge_encode_single_key(dir,view_yaw);
                        if(!key.valid) {in.yaw=std::numeric_limits<float>::quiet_NaN();return in;}
                        in.yaw=view_yaw+key.yaw_delta;
                        if(slices>=64) {in.forward=key.forward;in.left=key.left;return in;}
                        in.pulse_button=key.button;
                        if(start) {in.pulse_when=0.f;in.pulse_release=static_cast<float>(slices)/64.f;}
                        else in.pulse_when=1.f-static_cast<float>(slices)/64.f;
                        return in;
                    };
                    const auto plan_input=[&](const detail::ledge_vertex_plan& p,int i,const detail::ledge_tick& s) {
                        if(i==0 && p.brake>0 && p.lead>0)
                            return pulse_input(math::vector3{-vx.tangent.x,-vx.tangent.y,0.f},p.brake,false);
                        const bool k1=i==k1_tick(p) && p.pair.k1>0,k2=i==k2_tick(p) && p.pair.k2>0;
                        if(k1 || k2) {
                            const auto w=detail::ledge_vertex_wish(s.velocity,vx.turn,k1 ? p.pair.d1 : p.pair.d2);
                            if(!w) return systems::prediction::chain_input{std::numeric_limits<float>::quiet_NaN()};
                            return pulse_input(*w,k1 ? p.pair.k1 : p.pair.k2,k2);
                        }
                        return systems::prediction::chain_input{view_yaw,0.f,0.f,duck,false};
                    };
                    std::array<detail::ledge_tick,detail::ledge_vertex_max_plans> plan_first{};
                    std::array<bool,detail::ledge_vertex_max_plans> plan_held{};
                    detail::ledge_tracker vtracker{};
                    detail::ledge_tick vlast=now;
                    int vrequired=0;
                    // The vertex plans leave 40% of the budget to the holds of this lip.
                    const int vbudget=detail::ledge_tick_budget*3/5;
                    const float vtime=detail::ledge_time_budget_us*.6f;
                    const auto settle_vertex=[&](int c) {
                        vtracker.finish();
                        plan_first[c]=vtracker.first;
                        // Strict: the whole streak (no partial hold), past the vertex.
                        const float past=(vlast.origin.x-vx.point.x)*vx.tangent.x+(vlast.origin.y-vx.point.y)*vx.tangent.y;
                        plan_held[c]=vtracker.status==detail::ledge_status::catched && vtracker.streak>=vrequired && past>0.f;
                    };
                    const int vran=plan_count<=0 ? 0 : systems::g_prediction.simulate_batch(cmd,local,plan_count,
                        detail::ledge_vertex_max_lead+2+detail::ledge_vertex_hold,
                        [&](int c,int i) { return plan_input(plans[c],i,i==0 ? now : vlast); },
                        [&](int c,int i,const systems::prediction::chain_tick& t) {
                            ++sim_ticks;
                            vlast={t.origin,t.velocity,(t.flags & cstypes::entity_flags::on_ground)!=0};
                            if(i==k2_tick(plans[c])) vtracker.retarget(vx.next);
                            return vtracker.feed(i,vlast);
                        },
                        [&](int c) {
                            if(c>0) settle_vertex(c-1);
                            if(c>0 && plan_held[c-1]) return false;
                            if(sim_ticks>=vbudget || elapsed()>=vtime) {cut=true;return false;}
                            vrequired=k2_tick(plans[c])+1+detail::ledge_vertex_hold;
                            vtracker=detail::ledge_tracker{plans[c].stage==1 ? vx.next : l,ext_x,ext_y,vrequired,vrequired,now,true};
                            vlast=now;
                            return true;
                        });
                    if(vran>0) settle_vertex(vran-1);
                    ledge_stats.vertex_plans+=static_cast<unsigned>(std::max(vran,0));
                    if(trace_row) {trace_row->vertex_plans=std::max(vran,0);trace_row->runs+=std::max(vran,0);}
                    int pick=-1;
                    for(int c=0;c<std::max(vran,0);++c) if(plan_held[c]) {pick=c;break;}
                    const auto angles=base->mutable_viewangles();
                    if(pick<0 || !angles || base->subtick_moves_size()<3) trim_steps();
                    else {
                        // ---- commit tick 0 of the plan (same layout the simulation used)
                        const auto& p=plans[pick];
                        const auto in=plan_input(p,0,now);
                        const int steps=base->subtick_moves_size();
                        constexpr auto movement_buttons=cstypes::command_buttons::in_forward | cstypes::command_buttons::in_back
                            | cstypes::command_buttons::in_moveleft | cstypes::command_buttons::in_moveright;
                        const auto replaced=movement_buttons | cstypes::command_buttons::in_jump;
                        const bool end_pulse=in.pulse_button && in.pulse_when>0.f && in.pulse_when<1.f;
                        const bool start_pulse=in.pulse_button && in.pulse_when==0.f;
                        const float slice_when=std::clamp(std::round((start_pulse ? in.pulse_release : in.pulse_when)*64.f)/64.f,1.f/64.f,63.f/64.f);
                        for(int i=0;i<steps;++i) {
                            const auto st=base->mutable_subtick_moves(i);
                            if(!st) return false;
                            st->set_analog_forward_delta(0.f);st->set_analog_left_delta(0.f);st->set_yaw_delta(0.f);st->set_pitch_delta(0.f);
                            if(i<3) {st->set_button(0);st->set_pressed(false);} else st->set_button(st->button() & ~replaced);
                            st->set_when(i==0 ? 0.f : (i==1 && (end_pulse || start_pulse)) ? slice_when : 1.f);
                        }
                        base->mutable_subtick_moves(0)->set_analog_forward_delta(in.forward-state.last_movement_impulses.x);
                        base->mutable_subtick_moves(0)->set_analog_left_delta(in.left-state.last_movement_impulses.y);
                        if(end_pulse) {
                            base->mutable_subtick_moves(1)->set_button(in.pulse_button);base->mutable_subtick_moves(1)->set_pressed(true);
                            base->mutable_subtick_moves(2)->set_button(in.pulse_button);base->mutable_subtick_moves(2)->set_pressed(false);
                        } else if(start_pulse) {
                            base->mutable_subtick_moves(0)->set_button(in.pulse_button);base->mutable_subtick_moves(0)->set_pressed(true);
                            base->mutable_subtick_moves(1)->set_button(in.pulse_button);base->mutable_subtick_moves(1)->set_pressed(false);
                        }
                        angles->set_x(std::clamp(angles->x(),-89.f,89.f));
                        angles->set_y(std::remainder(in.yaw,360.f));
                        angles->set_z(0.f);
                        base->set_forwardmove(in.forward);base->set_leftmove(in.left);
                        send_buttons(replaced,
                            (in.forward>0.f ? cstypes::command_buttons::in_forward : 0)
                            | (in.forward<0.f ? cstypes::command_buttons::in_back : 0)
                            | (in.left>0.f ? cstypes::command_buttons::in_moveleft : 0)
                            | (in.left<0.f ? cstypes::command_buttons::in_moveright : 0),local.pawn);
                        if(in.pulse_button) cmd->buttons.value_changed|=in.pulse_button;
                        // Plan state: k1 out now -> its k2 is due next command; the k2
                        // tick moves the lock to the new segment.
                        const bool k1_now=p.stage==0 && p.lead==0;
                        const bool k2_now=p.stage==1;
                        if(k1_now) {warm.valid=true;warm.command=cmd->command_number;warm.vx=vx;warm.plan=p;}
                        if(k2_now) {
                            ledge_state.lock=vx.next;
                            ledge_trace_log.relock(vx.next);
                            ve.switched=true;ve.switch_command=cmd->command_number;
                            ++ledge_stats.vertex_k2;
                        } else if(k1_now) ++ledge_stats.vertex_k1;
                        else if(p.brake>0) ++ledge_stats.vertex_brakes;
                        ++ledge_stats.vertex_wins;++ledge_stats.found;++ledge_stats.commits;
                        ledge_stats.gap_sum+=l.gap;ledge_stats.height_sum+=l.height;
                        {
                            const float us=elapsed();
                            ledge_stats.us_sum+=us;ledge_stats.us_peak=std::max(ledge_stats.us_peak,us);
                        }
                        ledge_state.key=-1;ledge_state.drove=true;ledge_state.has_p=false;ledge_state.has_policy=false;
                        ledge_state.drive_pawn=local.pawn;ledge_state.drive_command=cmd->command_number;
                        ledge_state.predicted=plan_first[pick];ledge_state.verify=true;
                        m_ledge_quiet=8;
                        if(trace_row) {
                            trace_row->decision=k2_now ? 'Z' : 'Y';trace_row->status=detail::ledge_status::catched;
                            trace_row->vertex_lead=p.lead;trace_row->vertex_brake=p.brake;
                            trace_row->vertex_k1=p.pair.k1;trace_row->vertex_k2=p.pair.k2;
                            trace_row->vertex_step=k2_now ? '2' : k1_now ? '1' : 'B';
                            ledge_trace_log.predict(plan_first[pick],ext_x,ext_y);
                        }
                        m_active_this_tick=true;
                        m_target_normal=k2_now ? vx.next.normal : l.normal;
                        trace_tick.frame.path='v';
                        episode_end.engaged=true;episode_end.slip=slipping;
                        report.active=report.found_wall=true;
                        report.distance=l.gap;report.encoding=-1;report.yaw_change=std::remainder(in.yaw-view_yaw,360.f);
                        report.reason=k2_now ? "ledge-vertex-switch" : "ledge-vertex-plan";
                        return true;
                    }
                }
            }
            if(!stuck) {
                std::array<policy_run,4+2*detail::ledge_lean_degrees.size()+detail::ledge_corner_gaps.size()*(detail::ledge_corner_biases.size()+detail::ledge_corner_overlaps.size())+2*detail::ledge_nudge_adds.size()+detail::ledge_hold_steps.size()*detail::ledge_hold_gaps.size()+2*detail::ledge_policy_gaps.size()*detail::ledge_policy_biases.size()> runs{};
                int run_count=0;
                // Holding: bang-bang hold controllers first (targets across the
                // window, +-1/64..8/64 u/s), then the live controller and the grid.
                // The user's own direction along the lip first: it wins whenever
                // the engine says it still holds.
                if(hanging_now && steer) {
                    ++ledge_stats.steer_cmds;
                    runs[run_count].policy={};runs[run_count].policy.hold=5;runs[run_count++].policy.bias=static_cast<float>(steer);
                }
                // Hanging: the controller of the last command first while it still
                // holds - switching kinds tick to tick (lean 0/10, ride, nudge)
                // flipped the W/A/S/D combination and the body yaw: "pernas bugadas".
                if(hanging_now && had_policy && same && !steer) runs[run_count++].policy=last_policy;
                // Lean holds (pixel lab 10-17): into-side first, then the other side.
                // The along-gain wish (hold 6) never held in game: not simulated.
                if(hanging_now && !steer) for(const float side:{1.f,-1.f}) for(const float deg:detail::ledge_lean_degrees) {
                    if(side<0.f && (deg==0.f || deg>20.f)) continue;
                    runs[run_count].policy={};runs[run_count].policy.hold=7;
                    runs[run_count].policy.gain=deg;runs[run_count++].policy.bias=side;
                }
                if(hanging_now) for(const int hold:{2,1}) {runs[run_count].policy={};runs[run_count++].policy.hold=hold;}
                if(hanging_now) for(const float add:detail::ledge_nudge_adds) for(const float side:{1.f,-1.f})
                    runs[run_count++].policy={0.f,side,add,false,false,3};
                // Corner: onto the next lip (after the holds of this lip - those
                // win while it still holds). Concave: the next lip faces the hull
                // (regular search, alt). Convex: find_corner ahead along the lip.
                const bool concave_live=hanging_now
                    && detail::ledge_corner_target(corner,state.networked_origin,state.networked_velocity,ext_x,ext_y);
                if(hanging_now) {
                    int corner_traces=0;
                    if(const auto c=detail::find_corner(thin,l,state.networked_origin,state.networked_velocity,ext_x,ext_y,
                        probe->standable,&corner_traces)) convex=*c;
                    ledge_stats.traces+=static_cast<unsigned>(corner_traces);
                }
                if(concave_live || convex.valid) ++ledge_stats.corner_cmds;
                if(convex.valid) for(const float gap:detail::ledge_corner_gaps) for(const float overlap:detail::ledge_corner_overlaps) {
                    runs[run_count].policy={gap,0.f,overlap,false,false,4};
                    runs[run_count++].corner=2;
                }
                // Concave: the old push-law runs pushed into A's face and dropped
                // the hang (corner wins 0 in every log) - see the corner brake below.
                // Bang holds: never won in game (10-16) - not simulated any more.
                // Hanging: the drop/re-catch (fast law, small gaps; it caught at
                // first=1 in every long chain) right after the holds of this lip.
                if(hanging_now) for(const float gap:detail::ledge_policy_gaps_hanging) {
                    if(gap>.013f) break;
                    runs[run_count++].policy={gap,-.15f,detail::ledge_p_gain,true};
                }
                // (hanging: the live controller already went first, above)
                if(had_policy && same && !hanging_now) runs[run_count++].policy=last_policy;
                // Final approach: the live controller first (trace 22:03 attempt 4
                // had a catch predicted for 15 commands and a switch threw it away:
                // the first catching run wins, so a live one that still catches is
                // kept and the grid never runs). 2026-11-15: when it does not, the
                // grid runs too. Until then the last 1-3 ticks only had the
                // constant-push bisection (2 catches in 192 final commands, 11-15)
                // and the unsimulated P steer, which crossed the top 0.04-0.06 out
                // (window 0.027) - no first catch was ever found in the final ticks.
                int grid_begin=run_count,grid_count=0,grid_start=0;
                {
                const auto& grid_gaps=hanging_now ? detail::ledge_policy_gaps_hanging : detail::ledge_policy_gaps;
                std::array<detail::ledge_policy,2*detail::ledge_policy_gaps.size()*detail::ledge_policy_biases.size()> grid{};
                if(hanging_now) {
                    // Slow law first (the one that caught in game), fast (deadbeat +
                    // braking) after it - in game 12:52 fast never won and only ate budget.
                    for(const bool fast:{false,true}) for(const float gap:grid_gaps) for(const float bias:detail::ledge_policy_biases)
                        grid[grid_count++]={gap,bias,detail::ledge_p_gain,fast};
                } else {
                    // Approach: by the laws that caught in game (pixel_ledge.hpp).
                    for(const auto& slot:detail::ledge_approach_law_order) for(const float gap:grid_gaps)
                        grid[grid_count++]={gap,slot.bias,detail::ledge_p_gain,slot.fast};
                }
                // Approach: resume where the budget cut the last command of
                // this lock - else the tail never runs. The head (the first law
                // slot, every gap: 84% of the catches) runs on every command; only
                // the tail rotates (2026-11-15: the plain rotation skipped the head
                // after a cut, law resumed 4-28 times per 5 s window).
                const int head=hanging_now ? 0 : static_cast<int>(detail::ledge_policy_gaps.size());
                if(!hanging_now && same && last_grid_cursor>head && last_grid_cursor<grid_count) {
                    grid_start=last_grid_cursor;++ledge_stats.law_resumed;
                }
                grid_begin=run_count;
                const int grid_total=grid_count;
                for(int g=0;g<grid_total;++g) {
                    if(run_count>=static_cast<int>(runs.size())) {grid_count=g;break;}
                    runs[run_count++].policy=grid[detail::ledge_grid_slot(g,head,grid_start,grid_total)];
                }
                }
                detail::ledge_tracker policy_tracker{};
                detail::ledge_tick last_tick=now;
                int sim_key=-1;
                const auto settle_policy=[&](int c) {
                    policy_tracker.finish();
                    runs[c].status=policy_tracker.status;runs[c].stuck_ticks=policy_tracker.stuck_ticks;
                    runs[c].first_catch=policy_tracker.first_catch;runs[c].first=policy_tracker.first;
                    runs[c].streak=policy_tracker.streak;
                    runs[c].crossed=policy_tracker.crossed;runs[c].cross_gap=policy_tracker.cross_gap;
                    runs[c].cross_vn=policy_tracker.cross_vn;runs[c].cross_dz=policy_tracker.cross_dz;
                    if(policy_tracker.landed) ++ledge_stats.law_landed;
                };
                const int ran=run_count<=0 ? 0 : systems::g_prediction.simulate_batch(cmd,local,run_count,horizon,
                    [&](int c,int i) {
                        const auto& s=i==0 ? now : last_tick;
                        if(runs[c].policy.hold) {
                            const auto key=hold_key(runs[c].policy,s.origin,s.velocity,i==0 ? last_key : sim_key);
                            if(i==0) runs[c].first_p=0.f;
                            if(!key) return systems::prediction::chain_input{std::numeric_limits<float>::quiet_NaN()};
                            sim_key=key->index;
                            return systems::prediction::chain_input{view_yaw+key->yaw_delta,key->forward,key->left,duck,false};
                        }
                        const auto& target=runs[c].corner==1 ? corner : l;
                        const float pp=detail::ledge_policy_push(target,runs[c].policy,s.origin,s.velocity,view_yaw,ext_x,ext_y,
                            physics->air_wish,accel_tick,physics->gravity);
                        const auto sim_frame=detail::make_ledge_frame(target.normal,s.velocity,view_yaw,physics->air_wish,accel_tick);
                        const auto key=detail::encode_world_direction(detail::ledge_push_direction(sim_frame,pp),view_yaw,i==0 ? last_key : sim_key);
                        if(i==0) runs[c].first_p=pp;
                        sim_key=key.index;
                        if(key.index<0) return systems::prediction::chain_input{std::numeric_limits<float>::quiet_NaN()};
                        return systems::prediction::chain_input{view_yaw+key.yaw_delta,key.forward,key.left,duck,false};
                    },
                    [&](int,int i,const systems::prediction::chain_tick& t) {
                        ++sim_ticks;
                        last_tick={t.origin,t.velocity,(t.flags & cstypes::entity_flags::on_ground)!=0};
                        return policy_tracker.feed(i,last_tick);
                    },
                    [&](int c) {
                        if(c>0) settle_policy(c-1);
                        // The pick is the first catching run in order: nothing
                        // after one can be chosen - keep the budget (corner runs).
                        if(c>0 && runs[c-1].status==detail::ledge_status::catched) return false;
                        if(sim_ticks>=detail::ledge_tick_budget || elapsed()>=detail::ledge_time_budget_us) {cut=true;return false;}
                        policy_tracker=detail::ledge_tracker{runs[c].corner==2 ? convex : runs[c].corner==1 ? corner : l,
                            ext_x,ext_y,required,horizon,now,hanging_now};
                        if(runs[c].corner) ++ledge_stats.corner_runs;
                        last_tick=now;sim_key=-1;
                        return true;
                    });
                if(ran>0) settle_policy(ran-1);
                if(trace_row) for(int c=0;c<std::max(ran,0);++c) if(runs[c].corner) {
                    auto& r=*trace_row;
                    const bool better=r.corner_runs==0 || runs[c].streak>r.corner_streak
                        || (runs[c].streak==r.corner_streak && runs[c].crossed
                            && std::fabs(runs[c].cross_gap-detail::ledge_gap_target)<std::fabs(r.corner_gap-detail::ledge_gap_target));
                    ++r.corner_runs;
                    if(better) {r.corner_status=runs[c].status;r.corner_streak=runs[c].streak;r.corner_first=runs[c].first_catch;
                        r.corner_gap=runs[c].crossed ? runs[c].cross_gap : 99.f;}
                }
                ledge_stats.policy_runs+=static_cast<unsigned>(std::max(ran,0));
                if(trace_row) trace_row->runs+=std::max(ran,0);
                // Approach grid cut by the budget with nothing caught: the next
                // command of this lock goes on from the first one that did not run.
                if(!hanging_now && grid_count>0) {
                    const int grid_ran=std::clamp(ran-grid_begin,0,grid_count);
                    bool any_catch=false;
                    for(int c=0;c<std::max(ran,0) && !any_catch;++c) any_catch=runs[c].status==detail::ledge_status::catched;
                    if(!any_catch && grid_ran<grid_count) {
                        // Next command starts the tail at the first slot that did not
                        // run (a cut inside the head: start over).
                        const int head=hanging_now ? 0 : static_cast<int>(detail::ledge_policy_gaps.size());
                        const int slot=detail::ledge_grid_slot(grid_ran,head,grid_start,grid_count);
                        ledge_state.grid_cursor=slot>=head ? slot : 0;
                    }
                }
                // First catching controller in priority order (warm, then the
                // window centre outward) - order is the preference.
                for(int c=0;c<std::max(ran,0);++c) if(runs[c].status==detail::ledge_status::catched) {
                    policy_pick=runs[c];
                    if(c==0 && had_policy && same) ++ledge_stats.policy_warm;
                    if(final_approach && c>=grid_begin) ++ledge_stats.final_wins;
                    break;
                }
                // Hanging and no full catch predicted (12 ticks are hard near the
                // end of a lip): keep the controller that holds the most ticks
                // (>= 2). The fallback P steer has no inward bias and v_in = 0
                // drops the hold (RE 10-14) - in game every hang lasted 1 tick.
                if(!policy_pick && hanging_now) {
                    int best=-1;
                    for(int c=0;c<std::max(ran,0);++c)
                        if(runs[c].streak>=2 && (best<0 || runs[c].streak>runs[best].streak)) best=c;
                    if(best>=0) {policy_pick=runs[best];++ledge_stats.policy_hold;picked_hold=true;}
                }
                // No catch: the controller that crossed the top band closest to
                // the window centre - telemetry, and the steer for this command
                // (it was simulated by the engine, the P steer was not).
                if(!policy_pick) {
                    int closest=-1;
                    // Hold-kind runs have no push p: never a closest steer.
                    for(int c=0;c<std::max(ran,0);++c) if(!runs[c].policy.hold && runs[c].crossed && std::isfinite(runs[c].cross_gap)
                        && (closest<0 || std::fabs(runs[c].cross_gap-detail::ledge_gap_target)<std::fabs(runs[closest].cross_gap-detail::ledge_gap_target)))
                        closest=c;
                    if(closest>=0) {
                        const auto& r=runs[closest];
                        ++ledge_stats.cross_cmds;
                        if(r.cross_gap<0.f) ++ledge_stats.cross_inside;
                        else if(r.cross_gap<detail::ledge_gap_window) ++ledge_stats.cross_window;
                        else if(r.cross_gap<.1f) ++ledge_stats.cross_near;
                        else if(r.cross_gap<1.f) ++ledge_stats.cross_mid;
                        else ++ledge_stats.cross_far;
                        ledge_stats.cross_vn_sum+=r.cross_vn;ledge_stats.cross_dz_sum+=r.cross_dz;
                        policy_closest=r.first_p;closest_run=r;
                    }
                }
            }
            if(trace_row) {
                const policy_run* chosen=policy_pick ? &*policy_pick : closest_run ? &*closest_run : nullptr;
                if(chosen) {
                    trace_row->policy_gap=chosen->policy.hold ? -static_cast<float>(chosen->policy.hold) : chosen->policy.gap_target;
                    trace_row->policy_bias=(chosen->policy.hold==3 || chosen->policy.hold==7) ? chosen->policy.bias*chosen->policy.gain
                        : chosen->policy.hold ? 0.f : chosen->policy.bias;
                    trace_row->policy_fast=chosen->policy.fast;trace_row->status=chosen->status;
                    trace_row->first_catch=chosen->first_catch;trace_row->streak=chosen->streak;
                    ledge_trace_log.predict(chosen->first,ext_x,ext_y);
                }
            }
            const auto settle=[&](int c) {
                tracker.finish();
                firsts[c]=tracker.first;
                ++ledge_stats.by_status[static_cast<int>(tracker.status)];
                planner.result(ps[c],tracker.status);
                processed=c+1;
            };
            const int run=systems::g_prediction.simulate_batch(cmd,local,detail::ledge_max_samples,horizon,
                [&](int c,int) { return input_of(ps[c]); },
                [&](int,int i,const systems::prediction::chain_tick& t) {
                    ++sim_ticks;
                    return tracker.feed(i,{t.origin,t.velocity,(t.flags & cstypes::entity_flags::on_ground)!=0});
                },
                [&](int c) {
                    if(c>0) settle(c-1);
                    if(policy_pick) return false;   // a controller already catches
                    if(sim_ticks>=detail::ledge_tick_budget || elapsed()>=detail::ledge_time_budget_us) {cut=true;return false;}
                    float p{};
                    if(!planner.next(p)) return false;
                    ps[c]=p;
                    tracker=detail::ledge_tracker{l,ext_x,ext_y,required,horizon,now,hanging_now};
                    return true;
                });
            if(run<0) {++ledge_stats.unavailable;return false;}
            if(run>processed) settle(run-1);
            ledge_stats.sims+=static_cast<unsigned>(run);ledge_stats.ticks+=static_cast<unsigned>(sim_ticks);
            if(trace_row) trace_row->runs+=std::max(run,0);
            if(cut) ++ledge_stats.cut;
            // ---- air stuck pulses (Texture key): once a full tick of air accel
            // would overshoot, brake / push with a key pulse of k/64 of the tick
            // ([0] seed cancel at 0, [1] press at 1-k/64, [2] release at 1). The
            // pick needs the stuck signature (vz 0, |v_xy| < 1) in the forecast.
            struct pulse_plan {
                float psi{}; int slices{}; detail::ledge_single_key key{};
                int stuck_ticks{}; detail::ledge_status status{}; detail::ledge_tick first{};
            };
            std::optional<pulse_plan> pulse{};
            int stuck_steps_before=-1;
            const float speed_xy=std::hypot(state.networked_velocity.x,state.networked_velocity.y);
            if(stuck && speed_xy<accel_tick+1.f) {
                ++ledge_stats.stuck_cmds;
                stuck_steps_before=base->subtick_moves_size();
                bool steps_ok=true;
                while(base->subtick_moves_size()<3) {
                    const auto extra=systems::g_input.acquire_subtick_step(base->mutable_subtick_moves());
                    if(!extra) {steps_ok=false;break;}
                    extra->set_button(0);extra->set_pressed(false);extra->set_when(1.f);extra->set_yaw_delta(0.f);
                    extra->set_analog_forward_delta(0.f);extra->set_analog_left_delta(0.f);
                }
                if(!steps_ok) ++ledge_stats.stuck_no_steps;
                else {
                    std::array<pulse_plan,12> plans{};
                    int plan_count=0;
                    const int base_slices=detail::ledge_pulse_slices(speed_xy,accel_tick);
                    for(const float psi:{15.f,45.f,75.f,90.f}) for(const int dk:{-1,0,1}) {
                        const int k=std::clamp(base_slices+dk,1,63);
                        const auto key=detail::ledge_encode_single_key(detail::ledge_pulse_direction(frame,psi),view_yaw);
                        if(!key.valid || plan_count>=static_cast<int>(plans.size())) continue;
                        bool duplicate=false;
                        for(int i=0;i<plan_count;++i) duplicate|=plans[i].slices==k && plans[i].psi==psi;
                        if(!duplicate) plans[plan_count++]={psi,k,key};
                    }
                    detail::ledge_tracker pulse_tracker{};
                    const auto settle_pulse=[&](int c) {
                        pulse_tracker.finish();
                        plans[c].stuck_ticks=pulse_tracker.stuck_ticks;plans[c].status=pulse_tracker.status;plans[c].first=pulse_tracker.first;
                    };
                    const int ran=systems::g_prediction.simulate_batch(cmd,local,plan_count,horizon,
                        [&](int c,int) {
                            const auto& plan=plans[c];
                            systems::prediction::chain_input in{view_yaw+plan.key.yaw_delta,0.f,0.f,duck,false};
                            in.pulse_button=plan.key.button;in.pulse_when=1.f-static_cast<float>(plan.slices)/64.f;
                            return in;
                        },
                        [&](int,int i,const systems::prediction::chain_tick& t) {
                            ++sim_ticks;
                            return pulse_tracker.feed(i,{t.origin,t.velocity,(t.flags & cstypes::entity_flags::on_ground)!=0});
                        },
                        [&](int c) {
                            if(c>0) settle_pulse(c-1);
                            if(elapsed()>=detail::ledge_time_budget_us*1.5f) return false;
                            pulse_tracker=detail::ledge_tracker{l,ext_x,ext_y,required,horizon,now,hanging_now};
                            return true;
                        });
                    if(ran>0) settle_pulse(ran-1);
                    for(int c=0;c<std::max(ran,0);++c)
                        if(plans[c].stuck_ticks>0 && (!pulse || plans[c].stuck_ticks>pulse->stuck_ticks)) pulse=plans[c];
                }
            }
            // No pulse: drop the neutral steps added for it (the regular commit
            // appends a when-0 step, which after a when-1 step would be dropped).
            if(!pulse && stuck_steps_before>=0)
                if(const auto moves=base->mutable_subtick_moves(); moves && moves->m_current_size>stuck_steps_before) moves->m_current_size=stuck_steps_before;
            if(pulse) {
                const auto angles=base->mutable_viewangles();
                const int steps=base->subtick_moves_size();
                report.reason="ledge-stuck-steps";
                if(!angles || steps<3) return false;
                const float when=std::clamp(std::round((1.f-static_cast<float>(pulse->slices)/64.f)*64.f)/64.f,1.f/64.f,63.f/64.f);
                constexpr auto movement_buttons=cstypes::command_buttons::in_forward | cstypes::command_buttons::in_back
                    | cstypes::command_buttons::in_moveleft | cstypes::command_buttons::in_moveright;
                const auto replaced=movement_buttons | cstypes::command_buttons::in_jump;
                for(int i=0;i<steps;++i) {
                    const auto s=base->mutable_subtick_moves(i);
                    if(!s) return false;
                    s->set_analog_forward_delta(0.f);s->set_analog_left_delta(0.f);s->set_yaw_delta(0.f);s->set_pitch_delta(0.f);
                    if(i<3) {s->set_button(0);s->set_pressed(false);} else s->set_button(s->button() & ~replaced);
                    s->set_when(i==0 ? 0.f : i==1 ? when : 1.f);
                }
                // [0] cancels what SetupMove seeds (the simulation seeds 0 directly).
                base->mutable_subtick_moves(0)->set_analog_forward_delta(0.f-state.last_movement_impulses.x);
                base->mutable_subtick_moves(0)->set_analog_left_delta(0.f-state.last_movement_impulses.y);
                base->mutable_subtick_moves(1)->set_button(pulse->key.button);base->mutable_subtick_moves(1)->set_pressed(true);
                base->mutable_subtick_moves(2)->set_button(pulse->key.button);base->mutable_subtick_moves(2)->set_pressed(false);
                angles->set_x(std::clamp(angles->x(),-89.f,89.f));
                angles->set_y(std::remainder(view_yaw+pulse->key.yaw_delta,360.f));
                angles->set_z(0.f);
                base->set_forwardmove(0.f);base->set_leftmove(0.f);
                send_buttons(replaced,0,local.pawn);
                cmd->buttons.value_changed|=pulse->key.button;
                ledge_state.key=-1;ledge_state.drove=true;ledge_state.has_p=false;
                ledge_state.drive_pawn=local.pawn;ledge_state.drive_command=cmd->command_number;
                ledge_state.predicted=pulse->first;ledge_state.verify=true;
                ++ledge_stats.stuck_pulses;++ledge_stats.commits;
                ledge_stats.gap_sum+=l.gap;ledge_stats.height_sum+=l.height;
                {
                    const float us=elapsed();
                    ledge_stats.us_sum+=us;ledge_stats.us_peak=std::max(ledge_stats.us_peak,us);
                }
                m_active_this_tick=true;
                m_target_normal=l.normal;
                trace_tick.frame.path='s';
                episode_end.engaged=true;episode_end.slip=slipping;
                report.active=report.found_wall=true;
                report.distance=l.gap;report.encoding=-1;report.yaw_change=pulse->key.yaw_delta;
                report.reason="ledge-stuck-pulse";
                if(trace_row) {trace_row->decision='U';trace_row->status=pulse->status;ledge_trace_log.predict(pulse->first,ext_x,ext_y);}
                return true;
            }
            // ---- concave corner brake (ledge_corner_brake_slices): hanging, no
            // controller holds this lip any more and lip B is ahead facing us.
            if(hanging_now && !policy_pick && !stuck
                && detail::ledge_corner_target(corner,state.networked_origin,state.networked_velocity,ext_x,ext_y)) {
                ++ledge_stats.brake_cmds;
                const auto brake_key=detail::ledge_encode_single_key(corner.normal,view_yaw);
                const int steps_before=base->subtick_moves_size();
                bool steps_ok=brake_key.valid;
                while(steps_ok && base->subtick_moves_size()<3) {
                    const auto extra=systems::g_input.acquire_subtick_step(base->mutable_subtick_moves());
                    if(!extra) {steps_ok=false;break;}
                    extra->set_button(0);extra->set_pressed(false);extra->set_when(1.f);extra->set_yaw_delta(0.f);
                    extra->set_analog_forward_delta(0.f);extra->set_analog_left_delta(0.f);
                }
                struct brake_run { float gap{}; int first_slices{}; detail::ledge_status status{}; int streak{}; detail::ledge_tick first{}; };
                std::array<brake_run,detail::ledge_brake_gaps.size()> brakes{};
                int brake_ran=0;
                if(steps_ok) {
                    for(std::size_t i=0;i<brakes.size();++i) brakes[i].gap=detail::ledge_brake_gaps[i];
                    detail::ledge_tracker brake_tracker{};
                    detail::ledge_tick brake_last=now;
                    const auto settle_brake=[&](int c) {
                        brake_tracker.finish();
                        brakes[c].status=brake_tracker.status;brakes[c].streak=brake_tracker.streak;brakes[c].first=brake_tracker.first;
                    };
                    brake_ran=systems::g_prediction.simulate_batch(cmd,local,static_cast<int>(brakes.size()),horizon,
                        [&](int c,int i) {
                            const auto& s=i==0 ? now : brake_last;
                            const int k=detail::ledge_corner_brake_slices(corner,s.origin,s.velocity,ext_x,ext_y,brakes[c].gap,accel_tick);
                            if(i==0) brakes[c].first_slices=k;
                            systems::prediction::chain_input in{view_yaw+brake_key.yaw_delta,0.f,0.f,duck,false};
                            if(k>=64) {in.forward=brake_key.forward;in.left=brake_key.left;}
                            else if(k>0) {in.pulse_button=brake_key.button;in.pulse_when=1.f-static_cast<float>(k)/64.f;}
                            return in;
                        },
                        [&](int,int i,const systems::prediction::chain_tick& t) {
                            ++sim_ticks;
                            brake_last={t.origin,t.velocity,(t.flags & cstypes::entity_flags::on_ground)!=0};
                            return brake_tracker.feed(i,brake_last);
                        },
                        [&](int c) {
                            if(c>0) {settle_brake(c-1);if(brakes[c-1].status==detail::ledge_status::catched) return false;}
                            if(elapsed()>=detail::ledge_time_budget_us*1.5f) return false;
                            brake_tracker=detail::ledge_tracker{corner,ext_x,ext_y,required,horizon,now,true};
                            brake_last=now;
                            return true;
                        });
                    if(brake_ran>0) settle_brake(brake_ran-1);
                }
                int pick=-1;
                for(int c=0;c<std::max(brake_ran,0);++c) if(brakes[c].status==detail::ledge_status::catched) {pick=c;break;}
                if(trace_row) {trace_row->corner_runs+=std::max(brake_ran,0);
                    if(brake_ran>0) {const auto& r=brakes[pick>=0 ? pick : 0];trace_row->corner_status=r.status;trace_row->corner_streak=r.streak;
                        trace_row->corner_gap=detail::ledge_gap_at(corner,state.networked_origin,ext_x,ext_y);}}
                if(pick>=0) {
                    const auto& r=brakes[pick];
                    const auto angles=base->mutable_viewangles();
                    const int steps=base->subtick_moves_size();
                    if(angles && steps>=3) {
                        constexpr auto movement_buttons=cstypes::command_buttons::in_forward | cstypes::command_buttons::in_back
                            | cstypes::command_buttons::in_moveleft | cstypes::command_buttons::in_moveright;
                        const auto replaced=movement_buttons | cstypes::command_buttons::in_jump;
                        const int k=r.first_slices;
                        const float when=k>0 && k<64 ? std::clamp(1.f-static_cast<float>(k)/64.f,1.f/64.f,63.f/64.f) : 1.f;
                        for(int i=0;i<steps;++i) {
                            const auto s=base->mutable_subtick_moves(i);
                            if(!s) return false;
                            s->set_analog_forward_delta(0.f);s->set_analog_left_delta(0.f);s->set_yaw_delta(0.f);s->set_pitch_delta(0.f);
                            if(i<3) {s->set_button(0);s->set_pressed(false);} else s->set_button(s->button() & ~replaced);
                            s->set_when(i==0 ? 0.f : i==1 ? when : 1.f);
                        }
                        const float fw=k>=64 ? brake_key.forward : 0.f,lf=k>=64 ? brake_key.left : 0.f;
                        base->mutable_subtick_moves(0)->set_analog_forward_delta(fw-state.last_movement_impulses.x);
                        base->mutable_subtick_moves(0)->set_analog_left_delta(lf-state.last_movement_impulses.y);
                        if(k>0 && k<64) {
                            base->mutable_subtick_moves(1)->set_button(brake_key.button);base->mutable_subtick_moves(1)->set_pressed(true);
                            base->mutable_subtick_moves(2)->set_button(brake_key.button);base->mutable_subtick_moves(2)->set_pressed(false);
                        }
                        angles->set_x(std::clamp(angles->x(),-89.f,89.f));
                        angles->set_y(std::remainder(view_yaw+brake_key.yaw_delta,360.f));
                        angles->set_z(0.f);
                        base->set_forwardmove(fw);base->set_leftmove(lf);
                        send_buttons(replaced,k>=64 ? brake_key.button : 0,local.pawn);
                        if(k>0 && k<64) cmd->buttons.value_changed|=brake_key.button;
                        ledge_state.key=-1;ledge_state.drove=true;ledge_state.has_p=false;ledge_state.has_policy=false;
                        ledge_state.lock=corner;
                        ledge_state.drive_pawn=local.pawn;ledge_state.drive_command=cmd->command_number;
                        ledge_state.predicted=r.first;ledge_state.verify=true;
                        ++ledge_stats.brake_wins;++ledge_stats.commits;
                        m_active_this_tick=true;m_ledge_quiet=8;
                        m_target_normal=corner.normal;
                        trace_tick.frame.path='c';
                        episode_end.engaged=true;episode_end.slip=slipping;
                        report.active=report.found_wall=true;
                        report.distance=corner.gap;report.encoding=-1;report.yaw_change=brake_key.yaw_delta;
                        report.reason="ledge-corner-brake";
                        if(trace_row) {trace_row->decision='B';trace_row->status=r.status;trace_row->key=k;ledge_trace_log.predict(r.first,ext_x,ext_y);}
                        {const float us=elapsed();ledge_stats.us_sum+=us;ledge_stats.us_peak=std::max(ledge_stats.us_peak,us);}
                        return true;
                    }
                }
                // No brake held: drop the steps added for it.
                if(const auto moves=base->mutable_subtick_moves(); moves && moves->m_current_size>steps_before) moves->m_current_size=steps_before;
            }
            float p=0.f;
            bool caught=planner.found || policy_pick.has_value();
            if(policy_pick) {
                p=policy_pick->first_p;
                if(trace_row) trace_row->decision=picked_hold ? 'H' : 'P';
                ++ledge_stats.found;++ledge_stats.policy_wins;
                if(policy_pick->policy.fast) ++ledge_stats.policy_fast;
                if(policy_pick->corner==1) {
                    // Keys in the corner lip's frame (the push p is relative to it).
                    const auto cf=detail::make_ledge_frame(corner.normal,state.networked_velocity,view_yaw,physics->air_wish,accel_tick);
                    hold_commit=detail::encode_world_direction(detail::ledge_push_direction(cf,policy_pick->first_p),view_yaw,last_key);
                    if(hold_commit->index<0) hold_commit.reset();
                }
                if(policy_pick->corner) {
                    ++ledge_stats.corner_wins;
                    ledge_state.lock=policy_pick->corner==2 ? convex : corner;
                    if(trace_row) trace_row->decision='T';
                }
                if(policy_pick->policy.hold) {
                    hold_commit=hold_key(policy_pick->policy,state.networked_origin,state.networked_velocity,last_key);
                    if(policy_pick->policy.hold==2) ledge_state.ride_side=ride_side_out;
                    if(policy_pick->policy.hold==5) ++ledge_stats.steer_wins;
                    if(policy_pick->policy.hold==6) ++ledge_stats.gain_hold_wins;
                    if(policy_pick->policy.hold==7) ++(policy_pick->policy.bias>0.f ? ledge_stats.lean_in_wins : ledge_stats.lean_out_wins);
                    if(policy_pick->policy.hold==1) ++ledge_stats.hold_coast;
                    else if(policy_pick->policy.hold==3) ++ledge_stats.hold_nudge;
                    else if(policy_pick->policy.hold==2) ++ledge_stats.hold_ride;
                }
                ledge_state.has_policy=true;ledge_state.policy=policy_pick->policy;
                ledge_state.predicted=policy_pick->first;ledge_state.verify=true;
            } else if(caught) {
                if(trace_row) {trace_row->decision='K';trace_row->status=detail::ledge_status::catched;}
                p=planner.answer();
                ++ledge_stats.found;
                if(planner.warm_hit) ++ledge_stats.warm_hits;
                if(planner.bracket_win) ++ledge_stats.bracket_wins;
                if(planner.gain_ok) ++ledge_stats.gain_picks;
                if(planner.gain_rejected) ++ledge_stats.gain_rejects;
                ledge_stats.interval_sum+=planner.ok_high-planner.ok_low;
                if(stuck) ++ledge_stats.stuck_brakes;
                ledge_state.has_p=true;ledge_state.p=p;ledge_state.low=planner.ok_low;ledge_state.high=planner.ok_high;
                // A warm hit only re-checks one push: the measured interval stays.
                if(planner.warm_hit && had_p && same) {ledge_state.low=last_low;ledge_state.high=last_high;}
                for(int c=0;c<processed;++c) if(std::fabs(ps[c]-p)<1.e-5f) {
                    ledge_state.predicted=firsts[c];ledge_state.verify=true;
                    ledge_trace_log.predict(firsts[c],ext_x,ext_y);
                    break;
                }
            } else {
                // No catch: the v24 hold keeps a face it already holds.
                if(control && (control_direct || hold_live) && !ledge_recent) {
                    if(trace_row) trace_row->decision='V';
                    const float us=elapsed();
                    ledge_stats.us_sum+=us;ledge_stats.us_peak=std::max(ledge_stats.us_peak,us);
                    return false;
                }
                if(hanging_now && !policy_pick) {
                    // Hanging and nothing holds 12 ticks: stay on the spot with the
                    // v24 hold (trace 23:03: the closest-run steer pushed the hull
                    // off the lip, "sai do spot").
                    detail::ledge_policy ride{};ride.hold=2;
                    hold_commit=hold_key(ride,state.networked_origin,state.networked_velocity,last_key);
                    if(hold_commit) {ledge_state.ride_side=ride_side_out;if(trace_row) trace_row->decision='R';}
                }
                if(hold_commit) {
                } else if(policy_closest) {
                    // Steer with the simulated controller that came closest.
                    p=*policy_closest;++ledge_stats.closest_steer;++ledge_stats.p_control;
                    if(trace_row) trace_row->decision='C';
                } else if(rising) {
                    // Rising and no simulated controller reached the top band: the
                    // P steer below (vn cap 16 u/s) would only brake the approach.
                    const float us=elapsed();
                    ledge_stats.us_sum+=us;ledge_stats.us_peak=std::max(ledge_stats.us_peak,us);
                    return false;
                } else {
                // Gap to the target: one-tick predictions, vn(p) falls as p pushes
                // in. Hanging (or the Texture key): plain P on the gap.
                float target=std::clamp(detail::ledge_p_gain*(detail::ledge_gap_target-l.gap),
                    -detail::ledge_p_limit,detail::ledge_p_limit);
                // 2026-11-13: falling onto the top, the law of the simulated
                // controllers (pixel_ledge.hpp ledge_policy_target_vn): cruise
                // planned with the mean motion of the tick, stop on the brake tick,
                // the two entry ticks on the inward bias. The 10-31 version aimed a
                // constant vn at the crossing itself: in game it reached the lip at
                // -33 u/s after the feet had passed the top and the face stopped it
                // 0.0626 out (attempts 26/27/37), or caught for one tick while still
                // moving out at +12..16 u/s (attempts 25/47).
                bool idle=false;
                if(!hanging_now && !stuck) {
                    const detail::ledge_policy fallback{detail::ledge_fallback_gap,detail::ledge_fallback_bias,detail::ledge_p_gain,false};
                    target=detail::ledge_policy_target_vn(l,fallback,state.networked_origin,state.networked_velocity,ext_x,ext_y,
                        accel_tick,physics->gravity);
                    const float vn_now=state.networked_velocity.x*l.normal.x+state.networked_velocity.y*l.normal.y;
                    idle=std::fabs(target-vn_now)<detail::ledge_idle_dvn
                        && detail::ledge_approaching(l,state.networked_origin,state.networked_velocity,physics->gravity);
                }
                if(idle) p=detail::ledge_idle_push;
                else {
                std::array<float,detail::ledge_p_steps+2> qp{};
                std::array<float,detail::ledge_p_steps+2> qv{};
                float a=-1.f,b=1.f;
                bool settled=false;
                const auto vn_of=[&](const math::vector3& v) { return v.x*l.normal.x+v.y*l.normal.y; };
                const int n=systems::g_prediction.simulate_batch(cmd,local,detail::ledge_p_steps+2,1,
                    [&](int c,int) { return input_of(qp[c]); },
                    [&](int c,int,const systems::prediction::chain_tick& t) { qv[c]=vn_of(t.velocity); return false; },
                    [&](int c) {
                        if(c==0) {qp[0]=-1.f;return true;}
                        if(c==1) {qp[1]=1.f;return true;}
                        if(c==2) {
                            // vn(-1) is the most outward, vn(1) the most inward.
                            if(!(target<qv[0])) {p=-1.f;settled=true;return false;}
                            if(!(target>qv[1])) {p=1.f;settled=true;return false;}
                        } else {
                            if(qv[c-1]>target) a=qp[c-1]; else b=qp[c-1];
                        }
                        if(elapsed()>=detail::ledge_time_budget_us*1.5f) return false;
                        qp[c]=(a+b)*.5f;
                        return true;
                    });
                if(n<0) {++ledge_stats.p_unavailable;return false;}
                if(!settled) {
                    if(n<3) return false;
                    if(qv[n-1]>target) a=qp[n-1]; else b=qp[n-1];
                    p=(a+b)*.5f;
                }
                }
                ++ledge_stats.p_control;
                if(trace_row) trace_row->decision='S';
                }
            }
            {
                const float us=elapsed();
                ledge_stats.us_sum+=us;ledge_stats.us_peak=std::max(ledge_stats.us_peak,us);
            }
            // ---- research lab (see pixel_lab): one candidate per hanging command.
            if(hanging_now && trace_row && elapsed()<2000.f) {
                auto& lab=pixel_lab;
                const float vn0=state.networked_velocity.x*l.normal.x+state.networked_velocity.y*l.normal.y;
                const math::vector3 tv{state.networked_velocity.x-l.normal.x*vn0,state.networked_velocity.y-l.normal.y*vn0,0.f};
                const float along_now=std::hypot(tv.x,tv.y);
                if(lab.attempt!=ledge_trace_log.id && lab.labs<detail::ledge_lab_max && along_now>5.f) {
                    lab=lab_state{.attempt=ledge_trace_log.id,.active=true,.labs=lab.labs+1};
                    lab.along0=along_now;lab.gap0=l.gap;lab.dz0=l.height;
                }
                if(lab.active && lab.attempt==ledge_trace_log.id && lab.next<detail::ledge_lab_count && along_now>5.f) {
                    const int k=lab.next++;
                    const float motion=std::atan2(tv.y,tv.x)*(180.f/std::numbers::pi_v<float>);
                    const auto key=k<36 ? detail::encode_world_wish(motion+10.f*static_cast<float>(k),view_yaw,-1) : detail::wish_encoding{};
                    int held=0;bool broken=false;math::vector3 v_end=state.networked_velocity,o_end=state.networked_origin;
                    systems::g_prediction.simulate_batch(cmd,local,1,detail::ledge_lab_horizon,
                        [&](int,int) {
                            if(k<36 && key.index>=0) return systems::prediction::chain_input{view_yaw+key.yaw_delta,key.forward,key.left,duck,false};
                            return systems::prediction::chain_input{view_yaw,0.f,0.f,duck,false};
                        },
                        [&](int,int,const systems::prediction::chain_tick& t) {
                            const float dz=t.origin.z-l.top;
                            const bool hang=!(t.flags & cstypes::entity_flags::on_ground) && t.velocity.z>=-8.f && t.velocity.z<=.5f && dz>=-1.f && dz<=.25f;
                            if(!hang) {broken=true;return false;}
                            ++held;v_end=t.velocity;o_end=t.origin;return true;
                        },
                        [&](int c) { return c==0; });
                    (void)broken;
                    const float vne=v_end.x*l.normal.x+v_end.y*l.normal.y;
                    lab.hold[k]=held;lab.along[k]=std::hypot(v_end.x-l.normal.x*vne,v_end.y-l.normal.y*vne);
                    lab.gap[k]=detail::ledge_gap_at(l,o_end,ext_x,ext_y);
                    if(lab.next>=detail::ledge_lab_count) {
                        lab.active=false;
                        std::array<int,detail::ledge_lab_count> order{};
                        for(int i=0;i<detail::ledge_lab_count;++i) order[i]=i;
                        std::sort(order.begin(),order.end(),[&](int a,int b){return lab.hold[a]!=lab.hold[b] ? lab.hold[a]>lab.hold[b] : lab.along[a]>lab.along[b];});
                        char line[1024]{};int at=0;
                        for(int i=0;i<detail::ledge_lab_count && at<static_cast<int>(sizeof(line))-64;++i) {
                            const int c=order[i];
                            at+=std::snprintf(line+at,sizeof(line)-at," %s%d:h%d/a%+.1f/g%.4f",c<36 ? "" : "none",c<36 ? c*10 : 0,
                                lab.hold[c],lab.along[c]-lab.along0,lab.gap[c]);
                        }
                        diag::writef(diag::level::info,"[pixel lab %u] along0=%.1f gap0=%.5f dz0=%.4f normal=(%.3f,%.3f) deg_from_motion:hold/along_delta/gap_end ->%s",
                            lab.attempt,lab.along0,lab.gap0,lab.dz0,l.normal.x,l.normal.y,line);
                    }
                }
            }
            // ---- commit (same encoding the simulation used)
            const auto key=hold_commit ? *hold_commit : encode(p);
            if(!hold_commit && p==detail::ledge_idle_push) ++ledge_stats.law_idle;
            if(trace_row) {trace_row->push=p;trace_row->key=key.index;}
            const auto angles=base->mutable_viewangles();
            report.reason="ledge-subtick-allocation";
            if((key.index<0 && !hold_commit) || !angles) return false;
            const auto step=systems::g_input.acquire_subtick_step(base->mutable_subtick_moves());
            if(!step) return false;
            constexpr auto movement_buttons=cstypes::command_buttons::in_forward | cstypes::command_buttons::in_back
                | cstypes::command_buttons::in_moveleft | cstypes::command_buttons::in_moveright;
            const auto replaced=movement_buttons | cstypes::command_buttons::in_jump;
            for(int i=0;i<count;++i) {
                const auto old=base->mutable_subtick_moves(i);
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
            send_buttons(replaced,
                (key.forward>0.f ? cstypes::command_buttons::in_forward : 0)
                | (key.forward<0.f ? cstypes::command_buttons::in_back : 0)
                | (key.left>0.f ? cstypes::command_buttons::in_moveleft : 0)
                | (key.left<0.f ? cstypes::command_buttons::in_moveright : 0),local.pawn);
            ledge_state.key=key.index;ledge_state.drove=true;
            m_ledge_quiet=8;
            // Marker: only certain catches (engine-predicted catch or the hold
            // controller that keeps catching), never the fallbacks.
            if(caught && !picked_hold && !(policy_pick && policy_pick->corner)) {
                const int t=hanging_now ? 0 : std::max(to_top,0);
                const float s=static_cast<float>(t)/64.f;
                math::vector3 at{state.networked_origin.x+state.networked_velocity.x*s,state.networked_origin.y+state.networked_velocity.y*s,l.top};
                const float off=(at.x-l.face.x)*l.normal.x+(at.y-l.face.y)*l.normal.y;
                at.x-=l.normal.x*off;at.y-=l.normal.y*off;
                const math::vector3 tangent{-l.normal.y,l.normal.x,0.f};
                const float half=detail::ledge_extent(tangent,ext_x,ext_y);
                pixel_surf_spots::publish_catch(at-tangent*half,at+tangent*half,hanging_now);
            }
            ledge_state.drive_pawn=local.pawn;ledge_state.drive_command=cmd->command_number;
            ++ledge_stats.commits;
            ledge_stats.gap_sum+=l.gap;ledge_stats.height_sum+=l.height;ledge_stats.p_abs_sum+=std::fabs(p);
            ledge_stats.gain_pred_sum+=detail::ledge_push_gain(frame,p,physics->air_wish,
                physics->acceleration*physics->max_speed/64.f*friction);
            m_active_this_tick=true;
            m_target_normal=l.normal;
            trace_tick.frame.path='l';
            episode_end.engaged=true;episode_end.slip=slipping;
            report.active=report.found_wall=true;
            report.distance=l.gap;report.encoding=key.index;report.yaw_change=key.yaw_delta;
            report.reason=caught ? "ledge-catch" : "ledge-steer";
            return true;
        }()) return;
        // ---------------------------------------------------- Pixel Surf v25 hunt
        // pixel_hunt.hpp: before the hold / the old entry, run the game's own
        // movement a few ticks ahead with the user's command, the crouch and
        // full-strength pushes into the wall (ring faces + corner bisector);
        // send the first input that ends in a held pixel. Nothing found = the
        // v24 behaviour below, unchanged. A real pin belongs to the hold.
        struct hunt_flush_guard { bool texture; ~hunt_flush_guard() { hunt_stats.flush(texture); } } hunt_flush{texture};
        const detail::hunt_tick hunt_now{state.networked_origin,state.networked_velocity,grounded,
            (cmd->buttons.value & cstypes::command_buttons::in_duck)!=0};
        bool pinned_now=false,hunt_drove=false;
        {
            // Observed pins (two consecutive pinned states) and verification
            // of last command's committed prediction against the real state.
            if(hunt_seen.valid && hunt_seen.pawn==local.pawn && cmd->command_number-hunt_seen.command==1
                && detail::hunt_pinned(hunt_now,hunt_seen.state)) {
                pinned_now=true;
                if(++hunt_seen.streak==1) {
                    ++hunt_stats.pins_seen;
                    if(cmd->command_number-hunt_seen.last_commit<=16) ++hunt_stats.pins_after_commit;
                }
            } else hunt_seen.streak=0;
            if(hunt_seen.pawn!=local.pawn) hunt_seen.last_commit=-1000;
            hunt_seen.pawn=local.pawn;hunt_seen.command=cmd->command_number;hunt_seen.state=hunt_now;hunt_seen.valid=true;
            if(engine_check.valid && engine_check.pawn==local.pawn && cmd->command_number-engine_check.command==1
                && !surf_drove_previous) {
                const auto delta=detail::surf_sub(state.networked_origin,engine_check.origin);
                const float d=std::sqrt(detail::surf_dot(delta,delta));
                const float dvz=std::fabs(state.networked_velocity.z-engine_check.vz);
                if(std::isfinite(d) && std::isfinite(dvz)) {
                    const bool ok=d<=.1f && dvz<=1.f;
                    engine_score.push(ok);
                    ++hunt_stats.engine_checks;if(ok) ++hunt_stats.engine_good;
                    hunt_stats.engine_err_sum+=d;hunt_stats.engine_vz_sum+=dvz;
                }
            }
            engine_check.valid=false;
            if(hunt_plan.valid && !hunt_plan.verified && hunt_plan.pawn==local.pawn && cmd->command_number-hunt_plan.command==1) {
                hunt_plan.verified=true;
                const float exy=std::hypot(state.networked_origin.x-hunt_plan.first.origin.x,state.networked_origin.y-hunt_plan.first.origin.y);
                const float ez=std::fabs(state.networked_origin.z-hunt_plan.first.origin.z);
                // The forecaster reports positions only; vz is checked when known.
                const float evz_raw=std::fabs(state.networked_velocity.z-hunt_plan.first.velocity.z);
                const float evz=std::isfinite(evz_raw) ? evz_raw : 0.f;
                if(std::isfinite(exy) && std::isfinite(ez)) {
                    ++hunt_stats.verified;hunt_stats.err_xy_sum+=exy;hunt_stats.err_z_sum+=ez;hunt_stats.err_vz_sum+=evz;
                    hunt_stats.err_xy_peak=std::max(hunt_stats.err_xy_peak,exy);
                    hunt_stats.err_vz_peak=std::max(hunt_stats.err_vz_peak,evz);
                }
            }
        }
        const bool hunt_plan_live=hunt_plan.valid && hunt_plan.pawn==local.pawn && cmd->command_number-hunt_plan.command==1;
        const bool user_ducking=(cmd->buttons.value & cstypes::command_buttons::in_duck)!=0;
        // A crouch the hunt started stays while the pin it aimed for is ridden;
        // the search sees it as the current stance.
        const bool hunt_duck_live=hunt_duck.active && hunt_duck.pawn==local.pawn && !grounded
            && cmd->command_number-hunt_duck.command<=1;
        if(!hunt_duck_live) hunt_duck.active=false;
        // Advanced Pixel Surf (2026-10-13): the engine-predicted search on ledge
        // lips and walls, plus lip rides, plan hysteresis and the mouse curve.
        const bool advanced=!texture && settings::g_movement.pixel_surf_advanced.value;
        // Mouse turn between consecutive commands (user yaw, before anything
        // here touches the command), as the cynth-v2 advanced edge bug: clamp
        // +-30, dead zone 0.1 deg.
        static struct { std::uintptr_t pawn{}; std::intptr_t command{}; float yaw{}; bool valid{}; } turn_seen{};
        float user_turn=0.f;
        {
            const float yaw_now=base->viewangles()->y();
            if(turn_seen.valid && turn_seen.pawn==local.pawn && cmd->command_number-turn_seen.command==1) {
                const float d=std::remainder(yaw_now-turn_seen.yaw,360.f);
                if(std::isfinite(d) && std::fabs(d)>=.1f) user_turn=std::clamp(d,-30.f,30.f);
            }
            turn_seen={local.pawn,cmd->command_number,yaw_now,std::isfinite(yaw_now)};
        }
        // Texture / Advanced have no other entry: they need the search even
        // with the pixel budget at 0.
        const int hunt_budget=std::clamp(static_cast<int>(settings::g_movement.pixel_surf_hunt_budget.value),
            texture || advanced ? 1500 : 0,8000);
        // Texture (v4): the airborne command is the search's or the user's -
        // never the old magic slide.
        if(texture && !grounded) hunt_drove=true;
        if(!grounded && hunt_budget>0 && (texture || advanced)) [&] {
            ++hunt_stats.calls;
            if(advanced) ++hunt_stats.adv_calls;
            if(texture) report.reason="tb-hand-back";
            // A pin the hold rides belongs to the hold. A pin without the hold
            // (an edge lip the 5 u wall scan does not see) is kept by the search.
            if(!texture && pinned_now && pixel_engaged) {++hunt_stats.pinned_now;return;}
            if(!texture && pinned_now) ++hunt_stats.riding;
            // v27: the old wall hold no longer blocks the search (it grabbed
            // walls next to the lips the search aims for); it is the fallback.
            if(!texture && pixel_engaged) ++hunt_stats.engaged;
            std::array<detail::hunt_wall,detail::hunt_max_walls> walls{};
            const int wall_count=detail::find_hunt_walls([&](const math::vector3& a,const math::vector3& b){return probe->trace(a,b);},
                state.networked_origin,state.networked_velocity,walls,&report.traces);
            // v26: ledge edges of the Edge Bug scanner first (pixel surf rides a
            // lip), then the ring's wall faces.
            std::array<detail::hunt_wall,detail::hunt_max_faces> faces{};
            int face_count=0,edge_count=0;
            if(!texture) {
                std::array<detail::world_edge_segment,64> segments{};
                const int segment_count=copy_world_edges(segments.data(),static_cast<int>(segments.size()));
                edge_count=detail::select_hunt_edges(state.networked_origin,state.networked_velocity,segments.data(),
                    segment_count,faces.data(),detail::hunt_max_edges);
                face_count=edge_count;
            }
            for(int i=0;i<wall_count && face_count<detail::hunt_max_faces;++i) faces[face_count++]=walls[i];
            // Texture rides the face it is (about to be) flush with, or - head
            // surf - a face just above the head.
            const bool texture_wall=texture && wall_count>0
                && walls[0].gap<=detail::texture_reach+std::hypot(state.networked_velocity.x,state.networked_velocity.y)/64.f;
            bool texture_ceiling=false;
            if(texture && !texture_wall) {
                const float up=2.f+std::max(state.networked_velocity.z,0.f)*8.f/64.f;
                ++report.traces;
                const auto hit=probe->trace(state.networked_origin,state.networked_origin+math::vector3{0.f,0.f,up});
                texture_ceiling=!hit.all_solid && std::isfinite(hit.fraction) && hit.fraction<1.f
                    && detail::finite_vector(hit.normal) && hit.normal.z<-.05f;
                if(texture_ceiling) ++hunt_stats.ceiling_cmds;
            }
            if(texture ? !(texture_wall || texture_ceiling) : face_count==0) {++hunt_stats.no_wall;return;}
            if(wall_count==2) ++hunt_stats.corner;
            if(edge_count>0) {++hunt_stats.with_edges;hunt_stats.edges_sum+=static_cast<unsigned>(edge_count);}
            hunt_stats.walls_sum+=static_cast<unsigned>(wall_count);
            const auto held=cmd->buttons.value;
            const detail::hunt_user_command user{base->viewangles()->y(),
                ((held & cstypes::command_buttons::in_forward) ? 1.f : 0.f)-((held & cstypes::command_buttons::in_back) ? 1.f : 0.f),
                ((held & cstypes::command_buttons::in_moveleft) ? 1.f : 0.f)-((held & cstypes::command_buttons::in_moveright) ? 1.f : 0.f),
                user_ducking || hunt_duck_live};
            // Advanced extras, tried right after the user's own command:
            //  - ride: the v24 hold command (magic 30.006 slipping / 29.933)
            //    built on each lip/face normal. A lip pin hangs the hull 1/16
            //    over the top, outside the side face (RE 10-08, Mirage mureta):
            //    the hold's 5 u side scan runs at the pawn and never sees that
            //    face, so the hover was lost on the second tick.
            //  - turn: the user's keys with the yaw curving at the measured
            //    mouse rate (100% / 50%).
            std::array<detail::hunt_candidate,12> extra{};
            int extra_count=0;
            if(advanced) {
                const bool stance=user.duck;
                for(int i=0;i<std::min(face_count,3);++i) {
                    for(const bool slip:{true,false}) {
                        auto v=state.networked_velocity;
                        if(slip) v.z=-6.5f;
                        else if(v.z>=-7.f && v.z<=-6.f) v.z=-8.f;
                        const auto held=detail::pixel_hold(faces[i].normal,v,user.view_yaw,slip ? 30.006001f : 29.933001f);
                        if(!held || extra_count>=static_cast<int>(extra.size())) continue;
                        extra[extra_count++]={{user.view_yaw+held->yaw_delta,held->forward,held->left,stance,false},
                            detail::hunt_kind::press,held->key,i,0.f,0.f,detail::hunt_tag_ride};
                        ++hunt_stats.adv_ride_cands;
                    }
                }
                if(std::fabs(user_turn)>=.5f && (user.forward!=0.f || user.left!=0.f)) {
                    for(const float share:{1.f,.5f}) {
                        if(extra_count>=static_cast<int>(extra.size())) break;
                        extra[extra_count++]={{user.view_yaw,user.forward,user.left,user.duck,false},
                            detail::hunt_kind::user,-1,-1,0.f,user_turn*share,detail::hunt_tag_turn};
                        ++hunt_stats.adv_turn_cands;hunt_stats.adv_turn_sum+=std::fabs(user_turn*share);
                    }
                }
            }
            std::array<detail::hunt_candidate,detail::hunt_max_candidates> candidates{};
            const int candidate_count=texture
                ? (texture_wall
                    ? detail::build_texture_candidates(user,state.networked_velocity,walls[0],candidates,hunt_plan_live ? &hunt_plan.winner : nullptr)
                    : detail::build_ceiling_candidates(user,state.networked_velocity,candidates,hunt_plan_live ? &hunt_plan.winner : nullptr))
                : detail::build_hunt_candidates(user,state.networked_velocity,faces,face_count,candidates,
                    hunt_plan_live ? &hunt_plan.winner : nullptr,extra.data(),extra_count);
            // Advanced: a live plan that still pins is kept (candidate 0).
            const bool sticky=advanced && hunt_plan_live;
            const int horizon=texture ? detail::texture_horizon
                : edge_count>0 ? detail::hunt_edge_horizon : detail::hunt_default_horizon;
            // v27: candidates run through the Edge Bug forecaster (hull sweeps
            // with the native clip, split air accel, duck ramp) - the one
            // validated in game to ~0.003 u. The engine chain (simulate_chain)
            // never moved the pawn in game (v26: err_vz == one gravity tick on
            // every check, landed=0 over 37k ticks).
            const auto physics=load_physics();
            float duck_amount=0.f,duck_speed=0.f;
            {
                const auto amount=memory::safe_read<float>(probe->services+SCHEMA("CCSPlayer_MovementServices","m_flDuckAmount"_hash));
                const auto speed=memory::safe_read<float>(probe->services+SCHEMA("CCSPlayer_MovementServices","m_flDuckSpeed"_hash));
                if(amount && speed && std::isfinite(*amount) && std::isfinite(*speed) && *amount>=0.f && *amount<=1.f
                    && *speed>0.f && *speed<=100.f) {duck_amount=*amount;duck_speed=*speed;}
            }
            const float duck_rise=std::clamp(probe->bbox.maxs.z-detail::duck_hull_height,0.f,32.f);
            const auto sweep=[&](auto from,auto to,float raised=0.f) {
                auto simulated=*probe;
                simulated.bbox.maxs.z-=raised;
                return simulated.trace(from,to);
            };
            const detail::slip_hold_rule hold_rule{2,2.f};
            // Engine self-check of the user's own command (1 tick).
            {
                const auto t=systems::g_prediction.simulate_chain(cmd,local,1,
                    [&](int) { return systems::prediction::chain_input{user.view_yaw,user.forward,user.left,user.duck,false}; },
                    [&](int,const systems::prediction::chain_tick& out) {
                        engine_check={local.pawn,cmd->command_number,true,out.origin,out.velocity.z};
                        return false;
                    });
                if(t<=0) engine_check.valid=false;
            }
            const bool engine_trusted=engine_score.trusted();
            m_engine_trusted=engine_trusted;
            hunt_stats.engine_trusted=engine_trusted;
            if(engine_trusted) ++hunt_stats.engine_runs;
            // Game movement (exact: micro-ramps, triangle seams, crouch) for
            // every candidate from one state save (v30); forecaster otherwise.
            const auto engine_batch=[&](int n,const auto& input,const auto& observe,const auto& proceed) -> int {
                return systems::g_prediction.simulate_batch(cmd,local,n,horizon,
                    [&](int c,int i) {
                        const detail::hunt_input in=input(c,i);
                        return systems::prediction::chain_input{in.yaw,in.forward,in.left,in.duck,false};
                    },
                    [&](int c,int i,const systems::prediction::chain_tick& t) {
                        return observe(c,i,detail::hunt_tick{t.origin,t.velocity,(t.flags & cstypes::entity_flags::on_ground)!=0,t.ducked});
                    },
                    [&](int c) { return proceed(c); });
            };
            const auto result=engine_trusted
                ? detail::run_hunt_batch(candidates,candidate_count,hunt_now,static_cast<float>(hunt_budget),engine_batch,
                    texture ? detail::texture_min_speed : 0.f,texture,sticky)
                : detail::run_hunt(candidates,candidate_count,hunt_now,static_cast<float>(hunt_budget),
                [&](const detail::hunt_candidate& c,detail::hunt_pin_tracker& tracker,detail::hunt_tick& first) -> int {
                    if(!physics) return -1;
                    detail::air_input air{};
                    if(c.input.forward!=0.f || c.input.left!=0.f) {
                        const float yaw=c.input.yaw*(std::numbers::pi_v<float>/180.f);
                        const math::vector3 f{std::cos(yaw),std::sin(yaw),0.f},l{-std::sin(yaw),std::cos(yaw),0.f};
                        air.wish_dir=detail::hunt_flat(f*c.input.forward+l*c.input.left);
                        air.max_speed=physics->max_speed;
                    }
                    air.accelerate=physics->acceleration;air.max_wishspeed=physics->air_wish;air.friction=physics->friction;
                    detail::duck_ramp ramp{};
                    if(c.input.duck && !user.duck && duck_speed>0.f) {ramp.rise=duck_rise;ramp.amount=duck_amount;ramp.speed=duck_speed;}
                    const auto f=detail::forecast_slip(state.networked_origin,state.networked_velocity,physics->gravity,
                        physics->standable,ramp,horizon,horizon*6+8,sweep,sweep,air,0.f,nullptr,&hold_rule);
                    const int ticks=std::max(0,f.path_count-1);
                    if(f.path_count>1) {
                        first.origin=f.path[1];
                        first.velocity={(f.path[1].x-f.path[0].x)*64.f,(f.path[1].y-f.path[0].y)*64.f,
                            std::numeric_limits<float>::quiet_NaN()};
                    }
                    tracker.ticks=ticks;
                    tracker.landed=f.landed;
                    if(f.held) {
                        tracker.streak=hold_rule.required;tracker.first=std::max(0,f.hold_tick-1);
                        // Horizontal speed at the end of the run (texture keeps sliding).
                        const int n=f.path_count;
                        tracker.last.velocity=n>1 ? math::vector3{(f.path[n-1].x-f.path[n-2].x)*64.f,
                            (f.path[n-1].y-f.path[n-2].y)*64.f,f.vz} : math::vector3{0.f,0.f,f.vz};
                    }
                    return ticks;
                },texture ? detail::texture_min_speed : 0.f,texture,sticky);
            hunt_stats.sims+=static_cast<unsigned>(result.sims);hunt_stats.ticks+=static_cast<unsigned>(result.ticks);
            hunt_stats.landed+=static_cast<unsigned>(result.landed);
            hunt_stats.us_sum+=result.us;hunt_stats.us_peak=std::max(hunt_stats.us_peak,result.us);
            if(result.budget_cut) ++hunt_stats.budget_cut;
            if(result.unavailable) {++hunt_stats.unavailable;return;}
            if(!result.found) return;
            ++hunt_stats.found;hunt_stats.pin_sum+=static_cast<float>(result.pin_tick);
            ++hunt_stats.by_kind[static_cast<int>(result.winner.kind)];
            const auto& w=result.winner;
            if(advanced) {
                if(result.sticky) ++hunt_stats.adv_sticky;
                if(w.tag==detail::hunt_tag_ride) {
                    ++hunt_stats.adv_ride_wins;
                    if(pinned_now) ++hunt_stats.adv_lip_rides;
                } else if(w.tag==detail::hunt_tag_turn) ++hunt_stats.adv_turn_wins;
            }
            if(w.kind==detail::hunt_kind::user) {
                // The user's own command already reaches the pixel: touch
                // nothing and let the hold below run exactly as in v24 (v27
                // returned here and starved the hold - pixel surf got worse).
                ++hunt_stats.natural;
                if(hunt_duck_live) {tb_duck.want=true;hunt_duck.command=cmd->command_number;}
                return;
            }
            hunt_plan={local.pawn,cmd->command_number,true,false,w,result.first};
            m_active_this_tick=true;
            if(result.head) ++hunt_stats.head_wins;
            m_target_normal=texture ? (texture_wall ? walls[0].normal : math::vector3{0.f,0.f,-1.f})
                : w.wall>=0 && w.wall<face_count ? faces[w.wall].normal : faces[0].normal;
            if(!texture && w.wall>=0 && w.wall<face_count) {
                if(faces[w.wall].edge) ++hunt_stats.wins_edge; else ++hunt_stats.wins_wall;
            } else if(!texture && w.wall==detail::hunt_bisector) ++hunt_stats.wins_wall;
            report.active=report.found_wall=true;
            continuity.keep=true;
            const auto angles=base->mutable_viewangles();
            report.reason="subtick-allocation";
            if(!angles) return;
            const auto step=systems::g_input.acquire_subtick_step(base->mutable_subtick_moves());
            if(!step) return;
            constexpr auto movement_buttons=cstypes::command_buttons::in_forward | cstypes::command_buttons::in_back
                | cstypes::command_buttons::in_moveleft | cstypes::command_buttons::in_moveright;
            const auto replaced=movement_buttons | cstypes::command_buttons::in_jump;
            for(int i=0;i<count;++i) {
                const auto old=base->mutable_subtick_moves(i);
                old->set_analog_forward_delta(0.f);old->set_analog_left_delta(0.f);
                old->set_yaw_delta(0.f);old->set_button(old->button() & ~replaced);
            }
            angles->set_x(std::clamp(angles->x(),-89.f,89.f));
            angles->set_y(std::remainder(w.input.yaw,360.f));
            angles->set_z(0.f);
            step->set_when(0.f);step->set_button(0);step->set_pressed(false);step->set_yaw_delta(0.f);
            step->set_analog_forward_delta(w.input.forward-state.last_movement_impulses.x);
            step->set_analog_left_delta(w.input.left-state.last_movement_impulses.y);
            base->set_forwardmove(w.input.forward);base->set_leftmove(w.input.left);
            send_buttons(replaced,
                (w.input.forward>0.f ? cstypes::command_buttons::in_forward : 0)
                | (w.input.forward<0.f ? cstypes::command_buttons::in_back : 0)
                | (w.input.left>0.f ? cstypes::command_buttons::in_moveleft : 0)
                | (w.input.left<0.f ? cstypes::command_buttons::in_moveright : 0),local.pawn);
            if(w.input.duck && !user_ducking) {
                tb_duck.want=true;
                hunt_duck={local.pawn,cmd->command_number,true};
            } else if(!w.input.duck) hunt_duck.active=false;
            ++hunt_stats.commits;
            hunt_seen.last_commit=cmd->command_number;
            report.encoding=w.key;report.yaw_change=std::remainder(w.input.yaw-user.view_yaw,360.f);
            report.reason=texture ? "tb-pin" : "hunt-commit";
            hunt_drove=true;
            trace_tick.frame.path='u';
        }();
        if(hunt_drove) return;
        if (!control || pixel_entry_mode) [&] {
            // Acquisition is a fallback only. Every successful old search still
            // runs the original controller below, unchanged. Do not intervene
            // during a contact sequence. Texture uses it too: without it Texture
            // only engaged when already within the 5-unit scan (looked inert).
            // report.entry is set when it drove the command; a finishing entry
            // without a route falls through to the hold (below).
            if(!texture) report.reason="pixel-hold-lost";
            if(history.stable>0 || grounded) return; // entry models air physics only
            const auto loaded=load_physics();
            if(!loaded) return;
            const auto& physics=*loaded;
            const auto since_lock=cmd->command_number-entry_lock.command;
            const bool lock_live=entry_lock.valid && entry_lock.pawn==local.pawn && (since_lock==0 || since_lock==1);
            const float view_yaw=base->viewangles()->y();
            detail::pixel_entry_options options{};
            options.speed_gain=!texture && settings::g_movement.pixel_surf_speed_gain.value;
            options.lock=lock_live ? &entry_lock : nullptr;
            options.targets=targets.data();options.target_count=target_count;options.memory=&entry_memory;
            detail::pixel_entry_stats stats{};
            if(!texture) {
                // v21: side faces of the Edge Bug world edges are targets too.
                // Copy a bounded slice, keep the nearest faces (plain values).
                // v22: that scan only runs with Edge Bug enabled; without it
                // the raw wall faces of the surf-spot scanner stand in.
                std::array<detail::world_edge_segment,64> edges{};
                const int edge_count=copy_world_edges(edges.data(),static_cast<int>(edges.size()));
                std::array<std::pair<float,int>,64> nearest{};
                int near_count=0;
                for(int i=0;i<edge_count;++i) {
                    const auto mid=(edges[i].a+edges[i].b)*.5f;
                    const float d=std::hypot(mid.x-state.networked_origin.x,mid.y-state.networked_origin.y);
                    if(std::isfinite(d) && d<=detail::pixel_entry_target_reach*1.5f && std::fabs(mid.z-state.networked_origin.z)<=160.f)
                        nearest[near_count++]={d,i};
                }
                std::sort(nearest.begin(),nearest.begin()+near_count);
                const auto& box=probe->bbox;
                for(int k=0;k<std::min(near_count,detail::pixel_entry_edge_faces) && target_count<static_cast<int>(targets.size());++k) {
                    const auto& e=edges[nearest[k].second];
                    const auto n=e.outward;
                    if(!detail::finite_vector(n) || !detail::finite_vector(e.a) || !detail::finite_vector(e.b) || std::fabs(n.z)>.01f) continue;
                    const float radius=-(n.x*(n.x>=0.f?box.mins.x:box.maxs.x)+n.y*(n.y>=0.f?box.mins.y:box.maxs.y));
                    targets[target_count++]={n,detail::surf_dot(e.a,n)+radius,(e.a+e.b)*.5f,true};
                }
                report.entry_edges=edge_count;
                if(edge_count==0) {
                    const auto& spots=pixel_surf_spots::entry_spots();
                    for(int i=0;i<std::min(spots.face_count,detail::surf_face_capacity) && target_count<static_cast<int>(targets.size());++i) {
                        const auto& face=spots.faces[i];
                        targets[target_count++]={face.normal,detail::surf_dot(face.contact,face.normal),face.contact,false,true};
                    }
                }
                options.target_count=target_count;
                // v22 apex mode: contact before the apex, bled inward speed,
                // face at the apex height and 32 u below the contact.
                options.apex=true;
                options.below_check=detail::pixel_contact_below;
                options.cache=&entry_cache;options.command=cmd->command_number;
                options.trace_limit=detail::pixel_entry_v22_traces;
                options.routed_walls=detail::pixel_entry_v22_walls;
                options.chunk=detail::pixel_entry_v22_chunk;
                options.deadline_us=detail::pixel_entry_deadline_us;
                // v23: mid-air entries only while the contact is still high in the rise.
                options.min_contact_vz=detail::pixel_entry_min_contact_vz;
                options.stats=&stats;
            }
            const auto entry=detail::find_pixel_entry(*probe,state.networked_origin,state.networked_velocity,
                view_yaw,physics,&report.traces,options);
            if(!texture) {
                report.entry_searched=true;report.entry_candidates=stats.candidates;report.entry_routed=stats.routed;
                report.budget_exhausted=stats.exhausted;report.entry_fail=static_cast<int>(stats.fail);
                report.entry_filtered=stats.filtered;report.entry_cached=stats.cached;
            }
            report.reason=texture || entry ? "entry-no-route"
                : stats.fail==detail::pixel_entry_fail::past_apex ? "entry-past-apex"
                : stats.fail==detail::pixel_entry_fail::low_vz ? "entry-low-vz"
                : stats.fail==detail::pixel_entry_fail::budget ? "entry-budget" : "entry-no-route";
            if(!entry) return;
            // Full-strength key, heading carried by the command angle for the
            // whole tick (sv_quantize_movement_input): no subtick yaw, no pulse.
            const auto angles=entry->encoding>=0 ? base->mutable_viewangles() : nullptr;
            if(entry->encoding>=0 && (!angles || !std::isfinite(angles->y()))) return;
            const auto step=systems::g_input.acquire_subtick_step(base->mutable_subtick_moves());
            report.reason="entry-subtick-allocation";
            if(!step) return;
            constexpr auto directions=cstypes::command_buttons::in_forward | cstypes::command_buttons::in_back
                | cstypes::command_buttons::in_moveleft | cstypes::command_buttons::in_moveright;
            constexpr auto replaced=directions | cstypes::command_buttons::in_jump;
            for(int i=0;i<count;++i) {
                const auto old=base->mutable_subtick_moves(i);
                old->set_analog_forward_delta(0.f);old->set_analog_left_delta(0.f);
                old->set_yaw_delta(0.f);old->set_button(old->button() & ~replaced);
            }
            if(angles) {
                angles->set_x(std::clamp(angles->x(),-89.f,89.f));
                angles->set_y(std::remainder(angles->y()+entry->yaw_delta,360.f));
                angles->set_z(0.f);
            }
            step->set_button(0);step->set_pressed(false);step->set_when(0.f);step->set_yaw_delta(0.f);
            step->set_analog_forward_delta(entry->forward-state.last_movement_impulses.x);
            step->set_analog_left_delta(entry->left-state.last_movement_impulses.y);
            base->set_forwardmove(entry->forward);base->set_leftmove(entry->left);
            send_buttons(replaced,
                (entry->forward>0.f ? cstypes::command_buttons::in_forward : 0)
                | (entry->forward<0.f ? cstypes::command_buttons::in_back : 0)
                | (entry->left>0.f ? cstypes::command_buttons::in_moveleft : 0)
                | (entry->left<0.f ? cstypes::command_buttons::in_moveright : 0),local.pawn);
            m_active_this_tick=true;
            m_target_normal=entry->normal;
            trace_tick.frame.path='e';
            entry_lock={local.pawn,cmd->command_number,entry->normal,entry->plane,
                entry->encoding>=0 ? entry->encoding : (lock_live ? entry_lock.encoding : -1),true,
                detail::surf_dot(entry->wish,entry->wish)>.5f ? entry->wish : (lock_live ? entry_lock.wish : math::vector3{})};
            turns.keep_entry=true;
            report.active=report.found_wall=report.entry=true;report.distance=entry->distance;
            report.entry_ticks=entry->ticks;report.encoding=entry->encoding;report.coasting=entry->coasting;
            report.entry_gain=entry->tangent_gain;report.yaw_change=entry->yaw_delta;
            report.entry_candidates=entry->candidates;report.entry_horizon=entry->horizon;
            report.entry_turning=entry->turning;report.entry_spot=entry->from_spot;
            report.entry_from_edge=entry->from_edge;report.entry_arrival=entry->arrival;
            report.entry_from_face=entry->from_face;report.entry_contact_vz=entry->contact_vz;report.entry_contact_in=entry->contact_in;
            if(!texture) {entry_pawn=local.pawn;entry_command=cmd->command_number;}
            report.reason="auto-entry";
            report.sample={state.networked_origin.x,state.networked_origin.y,state.networked_origin.z,
                state.networked_velocity.x,state.networked_velocity.y,state.networked_velocity.z,
                entry->normal.x,entry->normal.y,entry->normal.z,entry->forward,entry->left,
                base->viewangles()->y(),static_cast<float>(entry->ticks),magic,distance,entry->distance,
                state.networked_velocity.z,probe->gravity};
        }();
        if (!control || pixel_entry_mode) {
            // The entry drove this command, or there is no hold to fall back
            // to; a finishing entry without a route hands the command to the hold.
            if(report.entry || !finishing || !control) return;
        }
        const auto angles=base->mutable_viewangles();
        if (!angles) return;
        // Reserve before mutating the command. A failed allocation leaves the
        // user's original input/history intact.
        const auto step=systems::g_input.acquire_subtick_step(base->mutable_subtick_moves());
        report.reason="subtick-allocation";
        if (!step) return;
        constexpr auto movement_buttons=cstypes::command_buttons::in_forward | cstypes::command_buttons::in_back
            | cstypes::command_buttons::in_moveleft | cstypes::command_buttons::in_moveright;
        // Grounded Texture keeps the player's jump: stripping it would pin them to the wall.
        const auto replaced_buttons=movement_buttons | (grounded ? 0 : cstypes::command_buttons::in_jump);
        // The supplied reference replaces movement for the whole command. Mouse
        // yaw and W/A/S/D transitions must not overwrite the chosen wall heading
        // later in the tick. Preserve unrelated buttons (attack/use/duck).
        for (int i=0;i<count;++i) {
            const auto old=base->mutable_subtick_moves(i);
            old->set_analog_forward_delta(0.f);
            old->set_analog_left_delta(0.f);
            old->set_yaw_delta(0.f);
            old->set_button(old->button() & ~replaced_buttons);
        }
        // Pixel: same world wish as the reference, but the lean follows the
        // real along-wall velocity, and it is sent on the W/A/S/D combination
        // nearest the camera with key hysteresis (no 180 deg command flips,
        // braking leans or leg jitter). Texture keeps the reference as is.
        float yaw_delta=control->yaw_delta,forward=0.f,left=control->left;
        if (!texture) {
            const auto since_hold=cmd->command_number-hold_state.command;
            const bool hold_live=hold_state.valid && hold_state.pawn==local.pawn && (since_hold==0 || since_hold==1);
            if (const auto held=detail::pixel_hold(control->normal,state.networked_velocity,angles->y(),magic,
                    hold_live ? &hold_state : nullptr)) {
                yaw_delta=held->yaw_delta;forward=held->forward;left=held->left;
                report.side_held=held->side_held;report.lean_fixed=held->lean_fixed;report.encoding=held->key;
                hold_state={local.pawn,cmd->command_number,control->normal,held->side,true,held->key};
                turns.keep_hold=true;
                if(hunt_duck_live) {tb_duck.want=true;hunt_duck.command=cmd->command_number;}
            }
            report.hold_direct=control_direct;
            episode_end.engaged=true;episode_end.slip=slipping;
        }
        report.yaw_change=yaw_delta;
        const float target=std::remainder(angles->y()+yaw_delta,360.f);
        angles->set_x(std::clamp(angles->x(),-89.f,89.f));
        angles->set_y(target);
        angles->set_z(0.f);
        step->set_when(0.f);
        step->set_button(0);
        step->set_pressed(false);
        step->set_yaw_delta(0.f);
        step->set_analog_forward_delta(forward-state.last_movement_impulses.x);
        step->set_analog_left_delta(left-state.last_movement_impulses.y);
        base->set_forwardmove(forward);
        base->set_leftmove(left);
        send_buttons(replaced_buttons,
            (forward>0.f ? cstypes::command_buttons::in_forward : 0)
            | (forward<0.f ? cstypes::command_buttons::in_back : 0)
            | (left>0.f ? cstypes::command_buttons::in_moveleft : 0)
            | (left<0.f ? cstypes::command_buttons::in_moveright : 0),local.pawn);
        // The reference can acquire from a displaced probe. That steers the
        // command, but only a wall at the actual pawn can confirm a surf event.
        // Texture confirms the same way: a confirmed slide suppresses auto-entry
        // on a lost-wall tick and keeps Edge Bug from crouching out of it.
        ++report.traces;
        const auto hit=probe->trace(state.networked_origin+control->normal*.125f,
            state.networked_origin+control->normal*(-5.f));
        const bool contact=!hit.all_solid && std::isfinite(hit.fraction) && hit.fraction>=0.f
            && hit.fraction<1.f && detail::finite_vector(hit.normal)
            && detail::surf_dot(hit.normal,control->normal)>.99f;
        report.confirmed=history.observe(local.pawn,cmd->command_number,state.networked_origin,
            control->normal,state.networked_velocity,contact,probe->gravity);
        continuity.keep=true;
        m_active_this_tick=true;
        trace_tick.frame.path='h';
        m_contact_confirmed=report.confirmed;
        m_target_normal=control->normal;
        report.active=report.found_wall=true;
        report.distance=control->distance;
        report.reason=report.confirmed ? "contact-observed" : "wall-alignment";
        report.sample={state.networked_origin.x,state.networked_origin.y,state.networked_origin.z,
            state.networked_velocity.x,state.networked_velocity.y,state.networked_velocity.z,
            control->normal.x,control->normal.y,control->normal.z,forward,left,target,0.f,
            magic,distance,control->distance,state.networked_velocity.z,probe->gravity};
    }
}
