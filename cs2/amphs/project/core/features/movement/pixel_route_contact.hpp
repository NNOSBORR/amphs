#pragma once
#include <cmath>

namespace features::movement::detail {
    // Runtime contact evidence for a selected route. Both traces use the live
    // hull; support starts at the actual networked origin. An upward impact
    // normal is valid at an edge, but an ordinary supported landing is not.
    template<class Hit>
    [[nodiscard]] bool pixel_route_airborne_contact(const Hit& contact,const Hit& support,float standable) {
        const auto finite_normal=[](const auto& n) {
            return std::isfinite(n.x) && std::isfinite(n.y) && std::isfinite(n.z);
        };
        const auto valid_fraction=[](float f) {return std::isfinite(f) && f>=0.f && f<=1.f;};
        if(!std::isfinite(standable) || standable<=0.f || standable>1.f
            || contact.all_solid || support.all_solid || !valid_fraction(contact.fraction)
            || !valid_fraction(support.fraction) || contact.fraction>=1.f
            || !finite_normal(contact.normal)) return false;
        const float n2=contact.normal.x*contact.normal.x+contact.normal.y*contact.normal.y+contact.normal.z*contact.normal.z;
        if(n2<.9f || n2>1.1f) return false;
        if(support.fraction<1.f) {
            const auto& n=support.normal;
            const float support_n2=n.x*n.x+n.y*n.y+n.z*n.z;
            if(!finite_normal(n) || support_n2<.9f || support_n2>1.1f || n.z>=standable) return false;
        }
        return true;
    }
}
