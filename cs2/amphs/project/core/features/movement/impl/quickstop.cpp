#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <core/systems/systems.hpp>
#include <core/settings.hpp>
#include <core/features/features.hpp>
#include <protection/game_addresses.hpp>
#include "../quickstop_control.hpp"

namespace features::movement {
    // Quick stop (2026-10-21): counter-strafe on the ground the moment the
    // movement keys are released. Per axis: no W/S = brake forward/back, no A/D
    // = brake sideways. The pulse length is solved from the real ground
    // physics (quickstop_control.hpp), so it lands on zero instead of
    // bouncing between W and S.
    void quickstop::on_create_move(systems::input::usercmd* cmd) {
        m_active_this_tick=false;
        if (!cmd || !settings::g_movement.quickstop.value) return;
        const auto local=systems::g_local.get();
        const auto& state=systems::g_prediction.pre();
        if (!local.pawn || !(state.flags & cstypes::entity_flags::on_ground)) return;
        // Jump held = hop this tick: braking now only eats the speed.
        if (cmd->buttons.value & cstypes::command_buttons::in_jump) return;
        if (g_pixel_surf.ground_assist_this_tick() || g_edgebug.active_this_tick()) return;
        const auto type=memory::safe_read<std::uint8_t>(local.pawn+SCHEMA("C_BaseEntity","m_nActualMoveType"_hash));
        if (!type || *type==cstypes::move_type::ladder || *type==cstypes::move_type::noclip) return;
        const auto base=cmd->csgo_user_cmd.mutable_base();
        if (!base || !base->viewangles()) return;
        const float yaw=base->viewangles()->y(),hold_forward=base->forwardmove(),hold_left=base->leftmove();
        if (!std::isfinite(yaw) || !std::isfinite(hold_forward) || !std::isfinite(hold_left)) return;

        // An axis is free when no key AND no other producer (autostop, lua...)
        // drives it.
        const auto buttons=cmd->buttons.value;
        using namespace cstypes::command_buttons;
        const bool free_forward=!(buttons & (in_forward|in_back)) && std::fabs(hold_forward)<.001f;
        const bool free_left=!(buttons & (in_moveleft|in_moveright)) && std::fabs(hold_left)<.001f;
        if (!free_forward && !free_left) return;

        const int count=base->subtick_moves_size();
        if (count<0 || count>29) return;
        // Any analog chain (slowwalk, blockbot, autostop...) owns the movement.
        for (int i=0;i<count;++i) {
            const auto step=base->mutable_subtick_moves(i);
            if (!step || step->analog_forward_delta()!=0.f || step->analog_left_delta()!=0.f || step->yaw_delta()!=0.f) return;
        }

        const auto quantize=CONVAR("sv_quantize_movement_input");
        const auto accel=CONVAR("sv_accelerate"),friction=CONVAR("sv_friction"),stop=CONVAR("sv_stopspeed");
        const auto weapon_speed_cvar=CONVAR("sv_accelerate_use_weapon_speed");
        if (!quantize || !accel || !friction || !stop || !weapon_speed_cvar) return;
        const auto services=memory::safe_read<std::uintptr_t>(local.pawn+SCHEMA("C_BasePlayerPawn","m_pMovementServices"_hash));
        if (!services || !*services) return;
        const auto max_speed=memory::safe_read<float>(*services+SCHEMA("CPlayer_MovementServices","m_flMaxspeed"_hash));
        const auto ducking_state=memory::safe_read<bool>(*services+SCHEMA("CPlayer_MovementServices","m_bDucking"_hash));
        if (!max_speed || !std::isfinite(*max_speed)) return;
        const auto& ctx=features::combat::g_shared.ctx();
        const float weapon_speed=ctx.valid && ctx.weapon_max_speed>1.f ? ctx.weapon_max_speed:250.f;
        const bool ducking=(state.flags & cstypes::entity_flags::ducking) || (ducking_state && *ducking_state);
        const float goal=detail::quickstop_accel_goal(*max_speed,weapon_speed,weapon_speed_cvar->get<bool>(),ducking,ctx.valid && ctx.is_scoped);
        const float accel_tick=accel->get<float>()*goal*state.surface_friction*cstypes::tick_interval;

        const float angle=yaw*std::numbers::pi_v<float>/180.f;
        const float vx=state.networked_velocity.x,vy=state.networked_velocity.y;
        const float v_forward=std::cos(angle)*vx+std::sin(angle)*vy;
        const float v_left=-std::sin(angle)*vx+std::cos(angle)*vy;
        const auto plan=detail::quickstop_control(v_forward,v_left,free_forward,free_left,hold_forward,hold_left,
            accel_tick,friction->get<float>(),stop->get<float>(),state.surface_friction,quantize->get<bool>());
        if (!plan.active) return;
        const float seed_x=state.last_movement_impulses.x,seed_y=state.last_movement_impulses.y;
        if (!std::isfinite(seed_x) || !std::isfinite(seed_y)) return;

        const auto moves=base->mutable_subtick_moves();
        const auto press=systems::g_input.acquire_subtick_step(moves);
        if (!press) return;
        const auto release=plan.release_when>0.f ? systems::g_input.acquire_subtick_step(moves):nullptr;
        if (plan.release_when>0.f && !release) {moves->m_current_size=count;return;}
        press->set_button(0);press->set_pressed(false);press->set_when(0.f);
        press->set_analog_forward_delta(plan.press_forward-seed_x);
        press->set_analog_left_delta(plan.press_left-seed_y);
        if (release) {
            release->set_button(0);release->set_pressed(false);release->set_when(plan.release_when);
            release->set_analog_forward_delta(plan.rest_forward-plan.press_forward);
            release->set_analog_left_delta(plan.rest_left-plan.press_left);
        }
        base->set_forwardmove(plan.press_forward);base->set_leftmove(plan.press_left);
        // Counter keys in the button mask too, like the combat autostop does.
        if (free_forward && plan.press_forward!=0.f) cmd->buttons.value|=plan.press_forward>0.f ? in_forward:in_back;
        if (free_left && plan.press_left!=0.f) cmd->buttons.value|=plan.press_left>0.f ? in_moveleft:in_moveright;
        m_active_this_tick=true;
    }
}
