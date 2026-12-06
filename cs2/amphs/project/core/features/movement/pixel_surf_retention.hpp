#pragma once
#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>

namespace features::movement::detail {
    [[nodiscard]] inline float pixel_acquisition_distance(const math::vector3& velocity) {
        // Two commands of horizontal travel, bounded to nearby geometry.
        return std::clamp(5.f+std::hypot(velocity.x,velocity.y)*(2.f/64.f),5.f,14.f);
    }

    // Only called after contact was observed across consecutive commands.
    // Preserve the proven side/yaw rule; add a digital forward/back brake if
    // the same finite wall ends ahead. This is a contact guard, not simulation
    // of an engine tick or a promise that every wall has a surfable lip.
    template<class Probe>
    [[nodiscard]] float pixel_corner_brake(const Probe& probe, math::vector3 origin,
        math::vector3 velocity, math::vector3 normal, float distance,
        float target_yaw, int* trace_count=nullptr) {
        if (!finite_vector(origin) || !finite_vector(velocity) || !finite_vector(normal)
            || !std::isfinite(distance) || distance<0.f || distance>1.5f
            || !std::isfinite(target_yaw) || std::fabs(normal.z)>.1f) return 0.f;
        const float length=std::hypot(normal.x,normal.y);
        if (length<.9f) return 0.f;
        normal=normal*(1.f/length);
        const math::vector3 tangent{-normal.y,normal.x,0};
        const float along=velocity.x*tangent.x+velocity.y*tangent.y;
        if (std::fabs(along)<5.f) return 0.f;
        const auto on_wall=[&](math::vector3 at) -> std::optional<bool> {
            if (trace_count) ++*trace_count;
            const auto hit=probe.trace(at+normal*.125f,at+normal*(-distance-1.f));
            if (hit.all_solid || !std::isfinite(hit.fraction) || hit.fraction<0.f
                || hit.fraction>1.f || (hit.fraction<1.f && !finite_vector(hit.normal))) return {};
            return hit.fraction<1.f && hit.normal.x*normal.x+hit.normal.y*normal.y>.99f;
        };
        // Revalidate at the actual position: never brake based on a remote
        // fallback probe or an old wall pointer after contact has disappeared.
        const auto current=on_wall(origin);
        if (!current || !*current) return 0.f;
        const float lookahead=std::clamp(std::fabs(along)*.125f+2.f,3.f,40.f);
        const auto ahead=on_wall(origin+tangent*(std::copysign(lookahead,along)));
        if (!ahead || *ahead) return 0.f;
        const float radians=target_yaw*std::numbers::pi_v<float>/180.f;
        const float forward_along=std::cos(radians)*tangent.x+std::sin(radians)*tangent.y;
        if (std::fabs(forward_along)<.75f) return 0.f;
        return along*forward_along>0.f ? -1.f : 1.f;
    }
}
