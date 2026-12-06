#pragma once
#include <algorithm>
#include <cmath>
#include <numbers>

// Texture Bug - wall strafe (2026-10-31, port of the reference
// texturebug::on_create_move the user brought): airborne with the key held,
// find the nearest near-vertical wall around the hull and push into it at the
// angle whose projection on the motion is the magic (27.87 < the 30 air cap).
// The ~2 u/s left of the air add goes into the face (clipped) and a sliver
// along it, so the hull grinds the wall without losing speed.
//
// Differences from the reference:
//   - distance is the gap from the HULL side (the reference traced 5-50 u from
//     the centre with a 2.5 u pole: below 16 u it could never reach a wall);
//   - the push is one of the 8 W/A/S/D combos (encode_world_wish), so the
//     command yaw turns <= 22.5 deg and the camera stays (arm_move_keep);
//   - forward/left and the subtick analog chain are rewritten (the reference
//     left the user's forwardmove and subticks in place, so holding W broke
//     the angle).
// Pure math here (tests/texture_bug_strafe_test.cpp); traces and the command
// in impl/texture_bug.cpp. Include after math::vector3 is defined.
namespace features::movement::detail {
    inline constexpr float tb_magic_default=27.866333f;
    inline constexpr float tb_wall_flat=.25f;           // |normal.z| above this is not a wall
    inline constexpr int tb_ring_rays=32, tb_fan_rays=30;
    inline constexpr float tb_thin_half=1.25f;          // reference pole: +-1.25, z 2..36 over the origin
    inline constexpr float tb_thin_bottom=2.f, tb_thin_top=36.f;
    inline constexpr float tb_scan_lower=18.f;          // second scan this far under the origin
    inline constexpr int tb_lock_keep=8;                // commands the lost wall is still pushed
    inline constexpr float tb_min_speed=5.f;            // below: the view yaw is the reference
    inline constexpr float tb_parallel_tie=10.f;        // both parallels this close: keep the locked one
    inline constexpr float tb_min_gap=1.f, tb_max_gap=50.f;

    [[nodiscard]] inline float tb_yaw(float yaw) { return std::remainder(yaw,360.f); }

    // Degrees from the wall-parallel heading toward the face so that
    // speed * cos(90 - turn) == magic. 0 at or below the magic (straight in).
    [[nodiscard]] inline float tb_turn_angle(float speed,float magic) {
        if(!std::isfinite(speed) || !std::isfinite(magic) || magic<=0.f || speed<=magic || speed<1.f) return 0.f;
        return 90.f-std::acos(std::clamp(magic/speed,-1.f,1.f))*(180.f/std::numbers::pi_v<float>);
    }

    // Of the two directions along the wall, the one closest to the motion;
    // when both are within tb_parallel_tie of it (moving straight at the
    // wall) the one closest to the locked parallel, so it does not flip.
    [[nodiscard]] inline float tb_pick_parallel(float normal_yaw,float ref_yaw,float locked,bool has_locked) {
        const float p1=tb_yaw(normal_yaw+90.f),p2=tb_yaw(normal_yaw-90.f);
        const float d1=std::fabs(tb_yaw(p1-ref_yaw)),d2=std::fabs(tb_yaw(p2-ref_yaw));
        if(has_locked && std::fabs(d1-d2)<tb_parallel_tie)
            return std::fabs(tb_yaw(p1-locked))<std::fabs(tb_yaw(p2-locked)) ? p1 : p2;
        return d1<d2 ? p1 : p2;
    }

    // Is the wall (outward normal n, toward the player) on the left of the
    // parallel heading? Left = +yaw side.
    [[nodiscard]] inline bool tb_wall_left(float parallel_yaw,float nx,float ny) {
        const float a=parallel_yaw*(std::numbers::pi_v<float>/180.f);
        // cross(parallel, -n).z > 0
        return std::cos(a)*(-ny)-std::sin(a)*(-nx)>0.f;
    }

    // World yaw of the push: from the parallel heading toward the wall by
    // 90 - turn (the reference: view = parallel -+ turn with A/D held).
    [[nodiscard]] inline float tb_wish_yaw(float parallel_yaw,bool wall_left,float turn) {
        return tb_yaw(parallel_yaw+(wall_left ? 1.f : -1.f)*(90.f-turn));
    }

    // Glide signature of the reference detector: vz parked at ~0 or in the
    // half-gravity band after a clip, or barely moving after falling.
    [[nodiscard]] inline bool tb_glide_vz(float vz,float last_vz) {
        const bool target=std::fabs(vz)<=.5f || (vz>=-7.5f && vz<=-5.5f);
        const bool stalled=last_vz<0.f && std::fabs(vz-last_vz)<=3.f;
        return target || stalled;
    }
}
