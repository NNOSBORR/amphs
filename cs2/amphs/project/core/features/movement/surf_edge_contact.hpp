#pragma once
#include <cmath>
#include <algorithm>
#include <optional>

namespace features::movement::detail {
    struct surf_edge_target {math::vector3 normal{},position{}; bool corner{};};

    // Locate the support boundary before the falling hull is already exactly
    // on it. The full hull must touch the lip while the inset hull is clear.
    // This is a position to steer toward, never a position written to the pawn.
    template<class Trace>
    std::optional<surf_edge_target> find_surf_target(math::vector3 from,math::vector3 to,
        float standable,Trace&& trace) {
        const auto valid=[](const auto& h) {
            return h && !h->all_solid && std::isfinite(h->fraction) && h->fraction>=0.f && h->fraction<=1.f;
        };
        math::vector3 at{};
        bool supported=false;
        // A lip may protrude from a wall that the approach hits first. Follow
        // the remaining displacement along that wall to look for support.
        // This is a geometry query, not a replacement for the movement forecast.
        for(int bump=0;bump<4;++bump) {
            const auto hit=trace(from,to,false);
            if (!valid(hit) || hit->fraction>=1.f
                || !std::isfinite(hit->normal.x) || !std::isfinite(hit->normal.y)
                || !std::isfinite(hit->normal.z)) return {};
            at=from+(to+from*(-1.f))*hit->fraction;
            if(hit->normal.z>=standable) {supported=true;break;}
            const auto n=hit->normal;
            const float length2=n.x*n.x+n.y*n.y+n.z*n.z;
            if(std::fabs(n.z)>.05f || length2<.9f || length2>1.1f) return {};
            const auto remaining=to+at*(-1.f);
            const float entering=remaining.x*n.x+remaining.y*n.y+remaining.z*n.z;
            if(entering>=-1.e-6f) return {};
            from=at+n*(.03125f/std::sqrt(length2));
            to=from+remaining+n*(-entering/length2);
        }
        if(!supported) return {};
        const auto support=[&](math::vector3 p,bool inset){return trace(p+math::vector3{0,0,1},p+math::vector3{0,0,-3},inset);};
        const auto inner=support(at,true);
        if (!valid(inner)) return {};
        const bool already_narrow=inner->fraction==1.f;
        const float radius=already_narrow?2.f:6.f;
        const math::vector3 directions[]={{1,0,0},{-1,0,0},{0,1,0},{0,-1,0}};
        math::vector3 normal{};
        int missing=0;
        for (auto d:directions) {
            const auto side=support(at+d*radius,false);
            // An offset overlapping the adjacent wall is an occupied side,
            // not an invalid center trace. Only clear sides point outward.
            if(side && side->all_solid) continue;
            if (!valid(side)) return {};
            if(side->fraction==1.f) {normal=normal+d;++missing;}
            else if(!std::isfinite(side->normal.z)) return {};
        }
        const float length=std::hypot(normal.x,normal.y);
        if (!missing || missing==4 || length<.5f) return {};
        normal=normal*(1.f/length);
        if(already_narrow) return surf_edge_target{normal,at,missing==2};
        float inside=0.f,outside=radius*1.414214f;
        const auto end=support(at+normal*outside,false);
        if(!valid(end) || end->fraction<1.f) return {};
        for(int i=0;i<6;++i) {
            const float mid=(inside+outside)*.5f;
            const auto sample=support(at+normal*mid,false);
            if(!valid(sample)) return {};
            if(sample->fraction==1.f) outside=mid;
            else if(std::isfinite(sample->normal.z) && sample->normal.z>=standable) inside=mid;
            else return {};
        }
        const auto target=at+normal*std::max(0.f,inside-.0625f);
        const auto full=support(target,false),inset=support(target,true);
        if(!valid(full) || !valid(inset) || full->fraction>=1.f || inset->fraction<1.f) return {};
        return surf_edge_target{normal,target,missing==2};
    }

    // A falling path can pass just outside a lip. Search neighboring paths,
    // too; the caller bounds both reach and the total number of engine traces.
    // These probes locate geometry only. The unshifted pawn still has to reach
    // the result through ordinary movement and collision forecasting.
    template<class Trace>
    std::optional<surf_edge_target> find_nearby_surf_target(math::vector3 from, math::vector3 to,
        float standable, float reach, Trace&& trace) {
        if (auto direct=find_surf_target(from,to,standable,trace)) return direct;
        if (!std::isfinite(reach) || reach<=0.f) return {};
        constexpr float diagonal=.70710678f;
        const math::vector3 directions[]={{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},
            {diagonal,diagonal,0},{-diagonal,diagonal,0},
            {diagonal,-diagonal,0},{-diagonal,-diagonal,0}};
        for (auto direction:directions) {
            const auto offset=direction*reach;
            const auto target=find_surf_target(from+offset,to+offset,standable,trace);
            if (!target) continue;
            const auto error=target->position+to*(-1.f);
            if (std::hypot(error.x,error.y)<=reach+.25f) return target;
        }
        return {};
    }

    // Find a lip even when the feet are above the vertical wall. Full-hull
    // support with no inset-hull support is required; an ordinary floor is not
    // an edge. Trace(from,to,inset) returns an optional collision result.
    template<class Trace>
    std::optional<math::vector3> find_surf_edge(math::vector3 from, math::vector3 to,
        float standable, Trace&& trace) {
        const auto valid = [](const auto& h) {
            return h && !h->all_solid && std::isfinite(h->fraction) && h->fraction>=0 && h->fraction<=1;
        };
        const auto hit=trace(from,to,false);
        if (!valid(hit) || hit->fraction>=1 || !std::isfinite(hit->normal.z) || hit->normal.z<standable) return {};
        const auto at=from+(to+from*(-1.f))*hit->fraction;
        const auto top=at+math::vector3{0,0,1};
        const auto bottom=at+math::vector3{0,0,-3};
        const auto inner=trace(top,bottom,true);
        if (!valid(inner) || inner->fraction<1) return {};
        math::vector3 outward{};
        const math::vector3 directions[]={{1,0,0},{-1,0,0},{0,1,0},{0,-1,0}};
        int unsupported=0;
        for (const auto d:directions) {
            const auto side=trace(top+d*2.f,bottom+d*2.f,false);
            if (!valid(side)) return {};
            if (side->fraction==1) { outward=outward+d; ++unsupported; }
            else if (!std::isfinite(side->normal.z) || side->normal.z<standable
                || std::fabs(side->fraction-.25f)>.125f) return {};
        }
        const float length=std::hypot(outward.x,outward.y);
        if (!unsupported || unsupported==4 || length<.5f) return {};
        return outward*(1.f/length);
    }
}
