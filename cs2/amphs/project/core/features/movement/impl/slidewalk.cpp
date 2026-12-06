#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <core/systems/systems.hpp>
#include <core/settings.hpp>
#include <core/features/features.hpp>

namespace features::movement {
    // Slide walk v2 (subtick impulse, 2026-10-19). The v1 key flip (opposite
    // W/A/S/D) only slid on the start clip: "Move" in
    // worldmodel_locomotion.vnmgraph is a Blend2D over real velocity.
    //
    // v2 leaves the keys alone and works on the analog accumulator
    // (m_flCmdForwardMove/LeftMove): the tick runs the real wish as usual and
    // one last step at when=63/64 swaps the accumulator to -wish*scale. Only
    // the last 1/64 slice moves with it, but that is the impulse the tick ends
    // with (what the server keeps and what the next SetupMove seeds from).
    // The next tick starts from pre().last_movement_impulses — already the
    // flipped value, seed rule included — so its when=0 sync brings the wish
    // back (ours below, or any producer chain built against the same seed).
    //
    // Runs after every movement producer. Appending an analog step makes the
    // final block in cheat.cpp skip its when=0 sync, so without a chain this
    // adds the sync itself.
    namespace {
        constexpr int k_resolution=64;
        constexpr float k_max_analog=2.f;
        constexpr float k_impulse_scale=.5f;
        constexpr float k_impulse_decay=.8f;
        constexpr int k_max_attempts=12;
    }

    void slidewalk::on_create_move(systems::input::usercmd* cmd) const {
        if (!cmd || !settings::g_movement.slidewalk.value) return;
        const auto local=systems::g_local.get();
        const auto& state=systems::g_prediction.pre();
        const auto base=cmd->csgo_user_cmd.mutable_base();
        if (!local.pawn || !base || !(state.flags & cstypes::entity_flags::on_ground)) return;
        // Ground features that own the movement this tick keep it.
        if (g_pixel_surf.ground_assist_this_tick() || g_edgebug.active_this_tick()) return;
        // A flipped impulse on a brake pulse would keep quick stop from settling.
        if (g_quickstop.active_this_tick()) return;
        const auto type=memory::safe_read<std::uint8_t>(local.pawn+SCHEMA("C_BaseEntity","m_nActualMoveType"_hash));
        if (!type || *type==cstypes::move_type::ladder || *type==cstypes::move_type::noclip) return;
        constexpr auto attacks=cstypes::command_buttons::in_attack|cstypes::command_buttons::in_second_attack;
        if (cmd->buttons.value & attacks) return;

        const float seed_x=state.last_movement_impulses.x,seed_y=state.last_movement_impulses.y;
        if (!std::isfinite(seed_x) || !std::isfinite(seed_y)) return;
        const int count=base->subtick_moves_size();
        if (count<0 || count>29) return;

        // Walk the chain the server will run: accumulator from the seed plus
        // every analog delta. A step already at the end of the tick, an attack
        // pulse or a subtick yaw (moves the frame of the deltas) = stay out.
        constexpr float last_when=static_cast<float>(k_resolution-1)/static_cast<float>(k_resolution);
        float ix=seed_x,iy=seed_y,max_impulse=std::max(std::fabs(seed_x),std::fabs(seed_y));
        bool has_chain=false;
        for (int i=0;i<count;++i) {
            const auto step=base->mutable_subtick_moves(i);
            if (!step) return;
            if (!(step->when()<last_when) || (step->button() & attacks) || step->yaw_delta()!=0.f) return;
            const float dx=step->analog_forward_delta(),dy=step->analog_left_delta();
            if (dx==0.f && dy==0.f) continue;
            has_chain=true;
            ix+=dx;iy+=dy;
            max_impulse=std::max(max_impulse,std::max(std::fabs(ix),std::fabs(iy)));
        }

        // What the tick is meant to end on: a producer chain's end, else the
        // command's forward/left (reached through the sync step added below).
        const float move_x=has_chain ? ix:base->forwardmove();
        const float move_y=has_chain ? iy:base->leftmove();
        if (!std::isfinite(move_x) || !std::isfinite(move_y)) return;
        const float epsilon=FLT_EPSILON*k_max_analog*static_cast<float>(count+2);
        const float sync_x=move_x-seed_x,sync_y=move_y-seed_y;
        const bool needs_sync=!has_chain && (std::fabs(sync_x)>.001f || std::fabs(sync_y)>.001f);
        if (!has_chain) {
            max_impulse=std::max(max_impulse,std::max(std::fabs(move_x),std::fabs(move_y)));
        }

        float dir_x=move_x,dir_y=move_y;
        if (std::fabs(dir_x)+std::fabs(dir_y)<epsilon) {
            // Chain released to zero (slowwalk pulse): the command still says
            // where the keys point. Keys held with no wish at all -> forward.
            constexpr auto moves=cstypes::command_buttons::in_forward|cstypes::command_buttons::in_back
                |cstypes::command_buttons::in_moveleft|cstypes::command_buttons::in_moveright;
            if (std::fabs(base->forwardmove())+std::fabs(base->leftmove())>=epsilon) {
                dir_x=base->forwardmove();dir_y=base->leftmove();
            } else if (cmd->buttons.value & moves) {
                dir_x=1.f;dir_y=0.f;
            } else {
                return;
            }
        }

        float scale=k_impulse_scale,slide_x{},slide_y{};
        bool valid=false;
        for (int attempt=0;attempt<k_max_attempts && !valid;++attempt,scale*=k_impulse_decay) {
            slide_x=dir_x*-scale;slide_y=dir_y*-scale;
            valid=std::max(max_impulse,std::max(std::fabs(slide_x),std::fabs(slide_y)))<=k_max_analog-epsilon;
        }
        if (!valid) return;

        const auto field=base->mutable_subtick_moves();
        if (needs_sync) {
            const auto sync=systems::g_input.acquire_subtick_step(field);
            if (!sync) return;
            sync->set_button(0);sync->set_pressed(false);sync->set_when(0.f);
            sync->set_analog_forward_delta(sync_x);sync->set_analog_left_delta(sync_y);
        }
        const auto slide=systems::g_input.acquire_subtick_step(field);
        if (!slide) {field->m_current_size=count;return;}
        slide->set_button(0);slide->set_pressed(false);slide->set_when(last_when);
        slide->set_analog_forward_delta(slide_x-move_x);
        slide->set_analog_left_delta(slide_y-move_y);
    }
}
