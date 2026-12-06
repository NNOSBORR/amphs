#pragma once
#include <cmath>
#include <cstdint>

namespace features::movement::detail {
    enum class texture_contact_zone : std::uint8_t { unknown, none, foot, body_or_multiple, head };
    inline constexpr const char* texture_contact_zone_names[]{"unknown","none","foot","body-or-multiple","head"};
    struct texture_contact_sample {
        texture_contact_zone zone{texture_contact_zone::unknown};
        int traces{};
        float full_fraction{-1.f},without_head_fraction{-1.f},without_foot_fraction{-1.f};
        float normal_z{};
    };

    // Read-only localization of a collision, independent of result.position:
    // that field contains a hull centre in current runtime traces, not a
    // contact point. Removing a thin cap must change the first collision,
    // while removing the other cap must leave it intact, to identify a cap.
    // It is evidence of contact height, never evidence of a successful bug.
    template<class Probe,class Vector>
    [[nodiscard]] texture_contact_sample probe_texture_contact_zone(const Probe& probe,
        const Vector& from,const Vector& to,int budget=3,float cap=2.f)
    {
        texture_contact_sample out{};
        const auto finite=[](const auto& v){return std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z);};
        if(budget<3||!finite(from)||!finite(to)||!finite(probe.bbox.mins)||!finite(probe.bbox.maxs)
            ||!std::isfinite(cap)||cap<=0.f||probe.bbox.maxs.z-probe.bbox.mins.z<=cap*2.f) return out;
        const float dx=to.x-from.x,dy=to.y-from.y,dz=to.z-from.z;
        const float length=std::sqrt(dx*dx+dy*dy+dz*dz);
        if(!std::isfinite(length)||length<.0001f||length>16.f) return out;
        const auto valid=[&](const auto& h) {
            if(h.all_solid||!std::isfinite(h.fraction)||h.fraction<0.f||h.fraction>1.f) return false;
            if(h.fraction==1.f) return true;
            if(!finite(h.normal)) return false;
            const float norm=h.normal.x*h.normal.x+h.normal.y*h.normal.y+h.normal.z*h.normal.z;
            return std::fabs(norm-1.f)<.02f;
        };
        const auto full=probe.trace(from,to);++out.traces;
        out.full_fraction=full.fraction;
        if(!valid(full)) return out;
        if(full.fraction==1.f) {out.zone=texture_contact_zone::none;return out;}
        out.normal_z=full.normal.z;
        auto lower=probe;lower.bbox.maxs.z-=cap;
        const auto without_head=lower.trace(from,to);++out.traces;
        out.without_head_fraction=without_head.fraction;
        auto upper=probe;upper.bbox.mins.z+=cap;
        const auto without_foot=upper.trace(from,to);++out.traces;
        out.without_foot_fraction=without_foot.fraction;
        if(!valid(without_head)||!valid(without_foot)) return out;
        const auto changed=[&](const auto& hit) {
            if(hit.fraction==1.f) return true;
            if((hit.fraction-full.fraction)*length>.015625f) return true;
            const auto a=hit.normal,b=full.normal;
            return std::fabs(a.x-b.x)>.001f||std::fabs(a.y-b.y)>.001f||std::fabs(a.z-b.z)>.0005f;
        };
        const bool head=changed(without_head),foot=changed(without_foot);
        if(head&&!foot) out.zone=texture_contact_zone::head;
        else if(foot&&!head) out.zone=texture_contact_zone::foot;
        else out.zone=texture_contact_zone::body_or_multiple;
        return out;
    }
}
