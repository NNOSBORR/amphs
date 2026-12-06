#pragma once
#include <algorithm>
#include <cmath>
#include <optional>

namespace features::movement::detail {
    // How far below the lip has to be clear before a contact counts as a corner.
    // Above the 18-unit step height, so stairs and curbs are ordinary landings.
    inline constexpr float edge_clearance = 24.f;

    // Timing comes from the actual ballistic sweep. Extra downward reach is
    // useful for proximity, but cannot supply the duck-release timestamp.
    //
    // `ground_below(point, depth)` must be a THIN probe. This used to sweep the
    // player hull in eight directions and accept a contact when any one of them
    // came back free; on a real map a 32x32x72 box offset sideways at a lip
    // still overlaps the ledge (and reports all_solid the moment it starts
    // inside nearby geometry, which aborted the whole check), so the edge was
    // essentially never seen. It also accepted free space BEHIND the player,
    // which is a landing next to a drop, not an edgebug.
    //
    // `reason` reports which gate rejected the tick. Every rejection here is
    // silent by design, so without it the feature is indistinguishable from
    // one that is not running at all.
    template<class Trace, class GroundBelow>
    std::optional<float> edge_contact(math::vector3 from, math::vector3 velocity,
        float gravity, float standable, float side_distance, bool require_edge,
        Trace&& trace, GroundBelow&& ground_below, const char** reason = nullptr) {
        const auto fail=[reason](const char* text)->std::optional<float> {
            if (reason) *reason=text;
            return {};
        };
        if (reason) *reason="ok";
        constexpr float dt=1.f/64.f;
        const float speed=std::sqrt(velocity.x*velocity.x+velocity.y*velocity.y);
        velocity.z-=gravity*dt*.5f;
        const auto to=from+velocity*dt;
        const auto valid=[](const auto& h) {
            return !h.all_solid && std::isfinite(h.fraction) && h.fraction>=0.f && h.fraction<=1.f;
        };
        const auto hit=trace(from,to);
        if (!valid(hit)) return fail("sweep-invalid");
        // Nothing inside this tick's fall: the ordinary case while airborne.
        if (hit.fraction>=1.f) return fail("sweep-miss");
        if (hit.fraction<=0.f) return fail("sweep-stuck");
        if (!std::isfinite(hit.normal.z) || hit.normal.z<standable) return fail("not-standable");
        if (require_edge) {
            // The surface has to end just past the contact along the direction we
            // are already travelling: clip the corner and keep falling.
            if (!std::isfinite(speed) || speed<1.f) return fail("no-horizontal-speed");
            const math::vector3 forward{velocity.x/speed,velocity.y/speed,0.f};
            const auto at=from+(to+from*(-1.f))*hit.fraction;
            const float reach=std::max(4.f,side_distance);
            bool leaves_ground=false;
            for (const float distance:{reach,reach*2.f}) {
                const auto ahead=at+forward*distance+math::vector3{0.f,0.f,2.f};
                if (!ground_below(ahead,edge_clearance+2.f)) {leaves_ground=true;break;}
            }
            if (!leaves_ground) return fail("no-lip-ahead");
        }
        // `when` is quantized server-side onto the 1/64 grid; a press and its
        // release inside the same quantum is a no-op, so keep the grid here.
        return std::clamp(std::round(hit.fraction*64.f)/64.f,1.f/64.f,63.f/64.f);
    }
}
