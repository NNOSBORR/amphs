#pragma once
#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <optional>

namespace features::movement::detail {
    struct texture_control { float left{}, yaw_delta{}, distance{}; math::vector3 normal{}; };

    // The reference's numeric "magic formula" is stored as a float setting,
    // so profiles and the menu do not need a second string parser.
    template<class Probe, class Vector>
    [[nodiscard]] std::optional<texture_control> find_texture_slide(
        const Probe& probe, const Vector& origin, const Vector& velocity,
        float view_yaw, float magic, float scan_distance, int* trace_count = nullptr,
        float slow_turn = 10.f, float max_turn = 90.f, bool* direct = nullptr)
    {
        // direct (Pixel Surf v21): true when the wall came from the scan at the
        // pawn itself, false when only a displaced probe (origin-32 / ground)
        // found one. Behaviour and result are unchanged either way.
        if (direct) *direct = false;
        if (!std::isfinite(view_yaw) || !finite_vector(origin) || !finite_vector(velocity))
            return {};
        if (!std::isfinite(magic) || magic <= 0.f) magic = 27.866333f;
        if (!std::isfinite(scan_distance)) scan_distance = 5.f;
        scan_distance = std::clamp(scan_distance, 5.f, 50.f);
        constexpr float degrees = 180.f / std::numbers::pi_v<float>;
        const float yaw = std::remainder(view_yaw, 360.f);
        const float speed = std::hypot(velocity.x, velocity.y);
        const bool slipping = velocity.z >= -7.f && velocity.z <= -6.f;
        // turn = heading offset from the wall tangent; the wish (side move) sits
        // 90-turn degrees off the velocity. Grounded callers cap it so the wish
        // keeps a small inward tilt instead of pointing straight at the wall.
        const float turn = std::min(max_turn,
            speed >= 60.f ? std::asin(std::clamp(magic / speed, -1.f, 1.f)) * degrees : slow_turn);
        const bool reversed = speed >= 5.f
            && std::fabs(std::remainder(std::atan2(velocity.y, velocity.x) * degrees - yaw, 360.f)) > 90.f;
        float best_distance = std::numeric_limits<float>::max();
        float best_yaw{};
        Vector best_normal{};
        bool best_side{}, found{};
        const auto scan = [&](const Vector& at) {
            const Vector directions[]{{1,0,0},{0,1,0},{-1,0,0},{0,-1,0}};
            for (const auto& direction : directions) {
                if (trace_count) ++*trace_count;
                const auto hit = probe.trace(at, at + direction * scan_distance);
                if (hit.all_solid || !std::isfinite(hit.fraction) || hit.fraction < 0.f || hit.fraction >= 1.f
                    || !finite_vector(hit.normal) || std::fabs(hit.normal.z) >= .7f
                    || std::hypot(hit.normal.x, hit.normal.y) < .1f)
                    continue;
                const float distance = hit.fraction * scan_distance;
                if (distance >= best_distance) continue;
                const float normal_yaw = std::atan2(hit.normal.y, hit.normal.x) * degrees;
                const float first = std::remainder(normal_yaw + 90.f, 360.f);
                const float second = std::remainder(normal_yaw - 90.f, 360.f);
                const bool side = std::fabs(std::remainder(second-yaw,360.f)) < std::fabs(std::remainder(first-yaw,360.f));
                best_yaw = std::remainder((side ? second : first) + ((slipping ^ reversed ^ side) ? turn : -turn), 360.f);
                best_distance = distance;
                best_side = side;
                best_normal = hit.normal;
                found = true;
            }
        };
        scan(origin);
        if (direct) *direct = found;
        if (!found) {
            auto ground_probe = probe;
            ground_probe.bbox.mins = ground_probe.bbox.maxs = Vector{};
            if (trace_count) ++*trace_count;
            const auto ground = ground_probe.trace(origin, origin + Vector{0,0,-2048.f});
            if (!ground.all_solid && std::isfinite(ground.fraction) && ground.fraction >= 0.f && ground.fraction < 1.f) {
                scan(origin + Vector{-32.f,-32.f,-32.f});
                if (!found) scan(origin + Vector{0,0,-2048.f * ground.fraction + 8.f});
            }
        }
        if (!found) return {};
        return texture_control{(best_side ^ slipping) ? -1.f : 1.f, std::remainder(best_yaw-yaw,360.f), best_distance, best_normal};
    }
}
