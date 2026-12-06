#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <core/systems/systems.hpp>
#include <core/settings.hpp>
#include <core/features/features.hpp>
#include <protection/game_addresses.hpp>
#include "../pixel_surf_control.hpp"
#include "../slowwalk_control.hpp"

namespace features::movement {
    void slowwalk::on_create_move(systems::input::usercmd* cmd) const {
        if (!cmd || !settings::g_movement.slowwalk.value) return;
        const auto local=systems::g_local.get();
        const auto& state=systems::g_prediction.pre();
        if (!local.pawn || !(state.flags & cstypes::entity_flags::on_ground)) return;
        const auto type=memory::safe_read<std::uint8_t>(local.pawn+SCHEMA("C_BaseEntity","m_nActualMoveType"_hash));
        if (!type || *type==cstypes::move_type::ladder || *type==cstypes::move_type::noclip) return;
        const auto base=cmd->csgo_user_cmd.mutable_base();
        if (!base || !base->viewangles()) return;
        const float forward=base->forwardmove(),left=base->leftmove(),yaw=base->viewangles()->y();
        const float magnitude=std::hypot(forward,left);
        const float ratio=std::clamp(settings::g_movement.slowwalk_speed.value/100.f,.01f,1.f);
        if (!std::isfinite(magnitude) || !std::isfinite(yaw) || !std::isfinite(ratio) || magnitude<.001f || ratio>=1.f) return;
        const auto quantize=CONVAR("sv_quantize_movement_input");
        if (!quantize) return;
        const int count=base->subtick_moves_size();
        if (count<0 || count>29) return;
        // A combat/return-path analog chain owns its movement. Button pulses
        // (including bhop) can coexist and are preserved below.
        for (int i=0;i<count;++i) {
            const auto step=base->mutable_subtick_moves(i);
            if (!step || step->analog_forward_delta()!=0.f || step->analog_left_delta()!=0.f || step->yaw_delta()!=0.f) return;
        }
        float wx{},wy{};
        const float angle=yaw*std::numbers::pi_v<float>/180.f;
        const float scaled=std::min(magnitude,ratio)/magnitude;
        wx=(std::cos(angle)*forward-std::sin(angle)*left)*scaled;
        wy=(std::sin(angle)*forward+std::cos(angle)*left)*scaled;
        if (quantize->get<bool>()) {
            const auto services=memory::safe_read<std::uintptr_t>(local.pawn+SCHEMA("C_BasePlayerPawn","m_pMovementServices"_hash));
            const auto speed=services && *services ? memory::safe_read<float>(*services+SCHEMA("CPlayer_MovementServices","m_flMaxspeed"_hash)):std::nullopt;
            const auto accel=CONVAR("sv_accelerate"),friction=CONVAR("sv_friction"),stop=CONVAR("sv_stopspeed");
            if (!speed || !accel || !friction || !stop) return;
            const auto correction=detail::slowwalk_correction(wx,wy,state.networked_velocity.x,state.networked_velocity.y,
                *speed,accel->get<float>(),friction->get<float>(),stop->get<float>(),state.surface_friction);
            if (!correction) return;
            wx=correction->first;wy=correction->second;
        }
        // Quantized: back to the command frame and onto the 8 W/A/S/D
        // combinations (never a subtick yaw — the server ignores it there).
        const auto control=quantize->get<bool>()
            ? detail::slowwalk_key_control(std::cos(angle)*wx+std::sin(angle)*wy,-std::sin(angle)*wx+std::cos(angle)*wy)
            : detail::make_surf_control(wx,wy,yaw,false);
        if (!std::isfinite(state.last_movement_impulses.x) || !std::isfinite(state.last_movement_impulses.y)) return;
        const auto moves=base->mutable_subtick_moves();
        const auto press=systems::g_input.acquire_subtick_step(moves);
        if (!press) return;
        const auto release=control.release_when>0.f ? systems::g_input.acquire_subtick_step(moves):nullptr;
        if (control.release_when>0.f && !release) {moves->m_current_size=count;return;}
        press->set_button(0);press->set_pressed(false);press->set_when(0.f);
        press->set_yaw_delta(control.yaw_delta);
        press->set_analog_forward_delta(control.forward-state.last_movement_impulses.x);
        press->set_analog_left_delta(control.left-state.last_movement_impulses.y);
        if (release) {
            release->set_button(0);release->set_pressed(false);release->set_when(control.release_when);
            release->set_yaw_delta(-control.yaw_delta);
            release->set_analog_forward_delta(-control.forward);release->set_analog_left_delta(-control.left);
        }
        base->set_forwardmove(control.forward);base->set_leftmove(control.left);
    }
}
