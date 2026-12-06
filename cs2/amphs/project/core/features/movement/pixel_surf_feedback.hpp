#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace features::movement::detail {
    // Feedback only: never used to select movement, entry or feature priority.
    // A controller can switch the chosen face at a seam while the pawn keeps
    // surfing. Confirm the observed hold rather than that face's identity.
    struct pixel_feedback_sample {
        std::uintptr_t pawn{};
        std::intptr_t command{};
        int team{};
        float x{},y{},z{},vz{},gravity{};
        bool eligible{},aligned{};
    };

    class pixel_feedback_observer {
        pixel_feedback_sample previous{};
        std::intptr_t last_alignment{};
        unsigned held{};
    public:
        void reset() { *this={}; }
        bool observe(const pixel_feedback_sample& s) {
            if(!s.eligible || !s.pawn || s.command<=0 || !std::isfinite(s.x)
                || !std::isfinite(s.y) || !std::isfinite(s.z) || !std::isfinite(s.vz)
                || !std::isfinite(s.gravity) || s.gravity<=0.f || s.gravity>10000.f) {
                reset();return false;
            }
            // Scale the tolerance with gravity: a fixed margin would admit
            // several ordinary apex ticks on low-gravity maps.
            const float half_gravity=s.gravity/128.f;
            const float max_descent=half_gravity+std::min(2.f,half_gravity*.32f);
            if(s.vz>0.f || s.vz < -max_descent) {reset();return false;}
            if(s.pawn==previous.pawn && s.team==previous.team && s.command==previous.command) {
                if(s.x!=previous.x || s.y!=previous.y || s.z!=previous.z
                    || s.vz!=previous.vz || s.gravity!=previous.gravity) {reset();return false;}
                return held>=4;
            }
            const float dx=s.x-previous.x,dy=s.y-previous.y,dz=s.z-previous.z;
            const bool continuous=s.pawn==previous.pawn && s.team==previous.team
                && s.command>previous.command && s.command-previous.command==1
                && std::fabs(s.gravity-previous.gravity)<.01f
                && dx*dx+dy*dy+dz*dz<4096.f
                && dz<=.03125f && dz>=-max_descent/64.f-.03125f;
            if(!continuous) {held=0;last_alignment=0;}
            if(s.aligned) last_alignment=s.command;
            // Brief controller/probe gaps do not split an otherwise sustained
            // hold. No alignment, ordinary falling or rising cannot start one.
            if(last_alignment && s.command-last_alignment<=2) held=std::min(held+1,4u);
            else held=0;
            previous=s;
            return held>=4;
        }
    };
}
