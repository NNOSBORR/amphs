#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <core/systems/systems.hpp>
#include <core/features/features.hpp>
#include <core/settings.hpp>
#include <utilities/addresses/addresses.hpp>
#include <protection/game_addresses.hpp>
#include <utilities/diag.hpp>
#include "../contact_probe.hpp"
#include "../fireman_control.hpp"
#include "../fireman_diagnostics.hpp"

namespace features::movement {
    void fireman::on_create_move(systems::input::usercmd* cmd) {
        const bool was_active=m_active_this_tick;
        m_active_this_tick=false;
        detail::fireman_diagnostics report{};
        report.enabled=settings::g_movement.fireman.value;
        if(cmd) report.command=static_cast<int>(cmd->command_number);
        if(!cmd || !settings::g_movement.fireman.value) {
            m_pawn=0;m_last_command=0;m_attempt_ticks=0;m_retry_command=0;
            return;
        }
        const auto local=systems::g_local.get();
        const auto command=cmd->command_number;
        if(local.pawn!=m_pawn || command!=m_last_command+1) {
            m_attempt_ticks=0;m_retry_command=0;
        }
        m_pawn=local.pawn;m_last_command=command;
        auto& reason=report.reason;
        reason="no-local-or-retry-delay";
        struct attempt_guard {
            fireman& self;bool was_active;const char*& reason;
            ~attempt_guard() {
                if(!self.m_active_this_tick) {
                    if(self.m_attempt_ticks) self.m_retry_command=self.m_last_command+16;
                    self.m_attempt_ticks=0;
                }
                if(was_active!=self.m_active_this_tick) {
                    const auto& v=systems::g_prediction.pre().networked_velocity;
                    diag::writef(diag::level::info,"[fireman] %s active=%d vel=(%.1f %.1f %.1f) speed=%.1f",
                        reason,self.m_active_this_tick,v.x,v.y,v.z,std::sqrt(v.x*v.x+v.y*v.y+v.z*v.z));
                }
            }
        } guard{*this,was_active,reason};
        if(!local.is_alive || !local.pawn || command<m_retry_command) return;
        reason="other-feature-priority";
        if(g_edgebug.active_this_tick() || g_jumpbug.active_this_tick()
            || (cmd->buttons.value & (cstypes::command_buttons::in_attack | cstypes::command_buttons::in_second_attack))) return;
        const auto& state=systems::g_prediction.pre();
        report.flags=state.flags;report.vz=state.networked_velocity.z;
        report.x=state.networked_origin.x;report.y=state.networked_origin.y;report.z=state.networked_origin.z;
        reason="not-falling";
        if((state.flags & cstypes::entity_flags::on_ground) || !detail::finite_vector(state.networked_origin)
            || !detail::finite_vector(state.networked_velocity) || state.networked_velocity.z>=-1.f) return;
        const auto move=memory::safe_read<std::uint8_t>(local.pawn+SCHEMA("C_BaseEntity","m_nActualMoveType"_hash));
        if(move) report.move=*move;
        // Every fast-fall tick is logged: a whole fall lasts well under the
        // 1 s throttle, so throttled samples can miss the attempt entirely.
        report.detailed=state.networked_velocity.z<=-100.f;
        reason="unsupported-movetype";
        if(!move || (*move!=cstypes::move_type::walk && *move!=cstypes::move_type::ladder)) return;
        reason="attempt-timeout";
        if(m_attempt_ticks>=20) return;
        const auto base=cmd->csgo_user_cmd.mutable_base();
        reason="missing-command-or-viewangles";
        if(!base || !base->viewangles()) return;
        reason="trace-unavailable";
        auto probe=detail::make_contact_probe(local.pawn,&reason);
        if(!probe) return;
        // Match LadderMove's ladder filter, not the solid-world movement mask.
        probe->filter=systems::g_tracing.make_player_movement_filter(local.pawn,0x100,11);
        const auto trace=[&](const auto& start,const auto& end){
            const auto hit=probe->trace(start,end);
            ++report.traces;
            report.hits+=detail::fireman_hit(hit);
            report.solid+=hit.all_solid;
            if(std::isfinite(hit.fraction)) report.fraction=std::min(report.fraction,hit.fraction);
            return hit;
        };
        std::optional<math::vector3> normal;
        bool approaching=false;
        if(*move==cstypes::move_type::ladder) {
            // Holding jump DURING the ignore window preserves the falling
            // velocity: native LadderMove returns before replacing it.
            const auto globals=memory::safe_read<std::uintptr_t>(addresses::globals::global_vars);
            const auto offset=SCHEMA("C_CSPlayerPawn","m_ignoreLadderJumpTime"_hash);
            reason="missing-ladder-time-binding";
            if(!globals || !*globals || !offset) return;
            const auto now=memory::safe_read<float>(*globals+0x30);
            const auto until=memory::safe_read<float>(local.pawn+offset);
            if(now && until) report.window=*until-*now;
            reason="ladder-window-ended";
            // Log every ladder tick near the grab, so the window is visible.
            report.detailed=*until-*now>-.25f;
            if(!now || !until || !std::isfinite(*now) || !std::isfinite(*until)
                || *until-*now>.25f || *now>*until+(m_attempt_ticks ? cstypes::tick_interval : 0.f)) return;
            const auto normal_offset=SCHEMA("CCSPlayer_MovementServices","m_vecLadderNormal"_hash);
            reason="missing-ladder-normal-binding";
            if(!normal_offset) return;
            normal=memory::safe_read<math::vector3>(probe->services+normal_offset);
            if(normal) {report.nx=normal->x;report.ny=normal->y;report.nz=normal->z;}
            reason="invalid-ladder-normal";
            if(!normal || !detail::finite_vector(*normal) || std::abs(normal->z)>.87f
                || std::hypot(normal->x,normal->y)<.5f) return;
            const auto hit=trace(state.networked_origin,state.networked_origin+*normal*(-10.f));
            reason="ladder-contact-lost";
            if(!detail::fireman_hit(hit)) return;
        } else {
            reason="no-ladder-side-edge";
            normal=detail::find_fireman_entry(state.networked_origin,base->viewangles()->y(),trace);
            // Past the auto-grab band (vz <= -50) a plain face works too: the
            // grab keeps the fall speed, which is what the window freezes.
            if(!normal && state.networked_velocity.z<=-50.f) {
                reason="no-ladder-face";
                normal=detail::find_fireman_face(state.networked_origin,base->viewangles()->y(),trace);
            }
            // Too far for the 2u grab: steer in from up to 24u while the fall is
            // already fast, holding jump so the grab opens the frozen window.
            if(!normal && state.networked_velocity.z<=-100.f) {
                reason="no-ladder-in-reach";
                if(const auto approach=detail::find_fireman_approach(state.networked_origin,base->viewangles()->y(),24.f,trace)) {
                    normal=approach->normal;report.distance=approach->distance;approaching=true;
                }
            }
            if(normal) {report.nx=normal->x;report.ny=normal->y;report.nz=normal->z;report.detailed=true;}
            if(!normal) return;
        }
        reason="command-budget";
        if(!detail::write_fireman_command(cmd,state.last_movement_impulses,*normal,systems::g_input)) return;
        reason=approaching ? "approach-ladder"
            : *move==cstypes::move_type::ladder ? "falling-ladder-contact" : "falling-edge-entry";
        m_active_this_tick=true;
        report.active=true;
        // Steering in from range can take longer than the 20-tick contact budget.
        if(!approaching) ++m_attempt_ticks;
        if(!was_active || approaching || *move==cstypes::move_type::ladder) {
            const auto& v=state.networked_velocity;
            diag::writef(diag::level::info,"[fireman] %s cmd=%d move=%d z=%.2f vel=(%.1f %.1f %.1f) speed=%.1f window=%.3f n=(%.2f %.2f %.2f) ticks=%d",
                reason,static_cast<int>(command),static_cast<int>(*move),state.networked_origin.z,v.x,v.y,v.z,
                std::sqrt(v.x*v.x+v.y*v.y+v.z*v.z),report.window,normal->x,normal->y,normal->z,m_attempt_ticks);
        }
    }
}
