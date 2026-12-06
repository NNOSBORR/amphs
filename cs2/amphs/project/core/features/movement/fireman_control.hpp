#pragma once
#include <cmath>
#include <optional>

namespace features::movement::detail {
    // Match LadderMove: 2-unit acquisition probe, 10 units while attached.
    template<class Hit> bool fireman_hit(const Hit& hit) {
        return !hit.all_solid && std::isfinite(hit.fraction) && hit.fraction>=0.f && hit.fraction<1.f
            && std::isfinite(hit.normal.x) && std::isfinite(hit.normal.y) && std::isfinite(hit.normal.z)
            && std::abs(hit.normal.z)<.87f
            && hit.normal.x*hit.normal.x+hit.normal.y*hit.normal.y>.25f;
    }
    // Slanted ladders (Nuke's) have a tilted plane; anything steeper than
    // ~60 deg from the floor still reads as a ladder face, floors/ceilings don't.

    template<class Vector,class Trace>
    std::optional<Vector> find_fireman_entry(const Vector& origin,float yaw,Trace&& trace) {
        if (!std::isfinite(yaw)) return std::nullopt;
        constexpr float radians=.017453292519943295f;
        for (int i=0;i<8;++i) {
            const float angle=(yaw+45.f*i)*radians;
            const auto hit=trace(origin,origin+Vector{std::cos(angle)*2.f,std::sin(angle)*2.f,0.f});
            if (!fireman_hit(hit)) continue;
            const float length=std::hypot(hit.normal.x,hit.normal.y);
            const Vector normal{hit.normal.x/length,hit.normal.y/length,0.f};
            // Recheck along the heading the command will actually request.
            if (!fireman_hit(trace(origin,origin+normal*(-2.f)))) continue;
            const Vector tangent{-normal.y*8.f,normal.x*8.f,0.f};
            const auto left=trace(origin+tangent,origin+tangent+normal*(-2.f));
            const auto right=trace(origin+tangent*(-1.f),origin+tangent*(-1.f)+normal*(-2.f));
            const auto clear=[](const auto& h) {return !h.all_solid && h.fraction==1.f;};
            if ((clear(left) && fireman_hit(right)) || (clear(right) && fireman_hit(left))) return normal;
        }
        return std::nullopt;
    }

    // Fast falls only: any ladder face straight ahead, no side edge needed.
    // A grab through the wish-direction probe keeps the fall speed (only the
    // slow auto-grab, vz in (-50,0], zeroes it), and the jump held through
    // the 0.2 s ignore window then freezes it.
    template<class Vector,class Trace>
    std::optional<Vector> find_fireman_face(const Vector& origin,float yaw,Trace&& trace) {
        if (!std::isfinite(yaw)) return std::nullopt;
        constexpr float radians=.017453292519943295f;
        for (int i=0;i<8;++i) {
            const float angle=(yaw+45.f*i)*radians;
            const auto hit=trace(origin,origin+Vector{std::cos(angle)*2.f,std::sin(angle)*2.f,0.f});
            if (!fireman_hit(hit)) continue;
            const float length=std::hypot(hit.normal.x,hit.normal.y);
            const Vector normal{hit.normal.x/length,hit.normal.y/length,0.f};
            if (fireman_hit(trace(origin,origin+normal*(-2.f)))) return normal;
        }
        return std::nullopt;
    }

    // The wish-direction grab reaches only 2u, so a player hugging the ladder
    // is grabbed before the fall builds speed. Look further out and steer in
    // while already fast; the grab then lands with the fall speed intact.
    template<class Vector>
    struct fireman_approach {Vector normal{};float distance{};};

    template<class Vector,class Trace>
    std::optional<fireman_approach<Vector>> find_fireman_approach(const Vector& origin,float yaw,float reach,Trace&& trace) {
        if (!std::isfinite(yaw) || !std::isfinite(reach) || reach<=2.f) return std::nullopt;
        constexpr float radians=.017453292519943295f;
        std::optional<fireman_approach<Vector>> best;
        for (int i=0;i<8;++i) {
            const float angle=(yaw+45.f*i)*radians;
            const auto hit=trace(origin,origin+Vector{std::cos(angle)*reach,std::sin(angle)*reach,0.f});
            if (!fireman_hit(hit)) continue;
            const float distance=hit.fraction*reach;
            if (best && best->distance<=distance) continue;
            const float length=std::hypot(hit.normal.x,hit.normal.y);
            best=fireman_approach<Vector>{Vector{hit.normal.x/length,hit.normal.y/length,0.f},distance};
        }
        return best;
    }

    // Own this tick's axes/jump, preserving attack/use/duck. The native reader
    // treats a nonzero-button step as a button event, ignoring analog fields.
    template<class Command,class Vector,class Input>
    bool write_fireman_command(Command* cmd,const Vector& impulses,const Vector& normal,Input& input) {
        const auto base=cmd->csgo_user_cmd.mutable_base();
        if (!base || !std::isfinite(impulses.x) || !std::isfinite(impulses.y)
            || !std::isfinite(normal.x) || !std::isfinite(normal.y)
            || std::hypot(normal.x,normal.y)<.5f) return false;
        const int count=base->subtick_moves_size();
        if (count<0 || count>29) return false;
        for(int i=0;i<count;++i) if(!base->mutable_subtick_moves(i)) return false;
        const auto angles=base->mutable_viewangles();
        if(!angles) return false;
        const auto analog=input.acquire_subtick_step(base->mutable_subtick_moves());
        if(!analog) return false;
        const auto jump=input.acquire_subtick_step(base->mutable_subtick_moves());
        if(!jump) {base->mutable_subtick_moves()->m_current_size=count;return false;}
        constexpr auto directions=cstypes::command_buttons::in_forward | cstypes::command_buttons::in_back
            | cstypes::command_buttons::in_moveleft | cstypes::command_buttons::in_moveright;
        constexpr auto replaced=directions | cstypes::command_buttons::in_jump;
        for(int i=0;i<count;++i) {
            const auto step=base->mutable_subtick_moves(i);
            step->set_analog_forward_delta(0.f);step->set_analog_left_delta(0.f);
            step->set_pitch_delta(0.f);step->set_yaw_delta(0.f);
            step->set_button(step->button() & ~replaced);
        }
        // Alternate manual entry: face the ladder and hold W+space.
        angles->set_x(0.f);
        angles->set_y(std::atan2(-normal.y,-normal.x)*57.29577951308232f);
        angles->set_z(0.f);
        base->set_forwardmove(1.f);base->set_leftmove(0.f);
        analog->set_when(0.f);analog->set_button(0);analog->set_pressed(false);
        analog->set_analog_forward_delta(1.f-impulses.x);
        analog->set_analog_left_delta(-impulses.y);
        jump->set_when(0.f);jump->set_button(cstypes::command_buttons::in_jump);jump->set_pressed(true);
        const auto previous=cmd->buttons.value;
        cmd->buttons.value=(previous & ~replaced) | cstypes::command_buttons::in_forward | cstypes::command_buttons::in_jump;
        cmd->buttons.value_changed |= previous ^ cmd->buttons.value;
        return true;
    }
}
