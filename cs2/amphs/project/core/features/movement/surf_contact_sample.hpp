#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utilities/diag.hpp>

namespace features::movement::detail {
    // Read-only evidence for the head-contact hypothesis. A successful side
    // alignment is not itself a texturebug. Reject trace positions that do not
    // lie on the swept hull before assigning a contact height.
    template<class Hit>
    int surf_contact_kind(const Hit& hit, math::vector3 mins, math::vector3 maxs, float& height, float& error) {
        height=error=0.f;
        if(hit.all_solid || !std::isfinite(hit.fraction) || hit.fraction<0.f || hit.fraction>=1.f
            || !surf_finite(hit.position) || !surf_finite(hit.end_pos) || !surf_finite(hit.normal)
            || !surf_finite(mins) || !surf_finite(maxs) || maxs.z<=mins.z) return 0;
        const auto n=hit.normal;
        const float norm=surf_dot(n,n);
        if(std::fabs(norm-1.f)>.02f || std::fabs(n.z)>.2f) return 0;
        const math::vector3 support{n.x>=0?mins.x:maxs.x,n.y>=0?mins.y:maxs.y,n.z>=0?mins.z:maxs.z};
        const auto offset=surf_sub(hit.position,hit.end_pos);
        error=std::fabs(surf_dot(offset,n)-surf_dot(support,n));
        height=offset.z;
        if(error>.5f || height<mins.z-.5f || height>maxs.z+.5f) return 0;
        if(height<=mins.z+2.f) return 1;
        if(height>=maxs.z-2.f) return 3;
        return 2;
    }

    template<class Hit>
    void sample_surf_contact(std::uintptr_t pawn,std::intptr_t command,const Hit& hit,
        math::vector3 mins,math::vector3 maxs,math::vector3 velocity,bool confirmed,bool texture) {
        static std::uintptr_t last_pawn{};
        static std::intptr_t last_command{};
        if(pawn==last_pawn && command>=last_command && command-last_command<32) return;
        last_pawn=pawn;last_command=command;
        float height{},error{};const int kind=surf_contact_kind(hit,mins,maxs,height,error);
        constexpr const char* names[]{"unknown","foot","side","head"};
        diag::writef(diag::level::info,
            "[surf contact] mode=%s kind=%s held=%d height=%.4f hull_top=%.3f support_error=%.4f normal=(%.5f,%.5f,%.5f) vz=%.4f speed=%.3f",
            texture?"texture":"pixel",names[kind],confirmed?1:0,height,maxs.z,error,
            hit.normal.x,hit.normal.y,hit.normal.z,velocity.z,std::hypot(velocity.x,velocity.y));
    }
}
