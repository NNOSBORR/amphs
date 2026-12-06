#pragma once
#include <chrono>
#include <utilities/diag.hpp>

namespace features::movement::detail {
    struct fireman_diagnostics {
        bool enabled{},active{};
        const char* reason{"disabled-or-no-command"};
        int command{},move{-1},traces{},hits{},solid{};
        unsigned flags{};
        float x{},y{},z{},vz{},window{},fraction{1.f};
        float nx{},ny{},nz{},distance{-1.f};
        bool detailed{};  // log this tick regardless of the 1 s throttle
        ~fireman_diagnostics() {
            static bool initialized{},previous_enabled{},previous_active{};
            static auto last=std::chrono::steady_clock::time_point{};
            const auto now=std::chrono::steady_clock::now();
            const bool transition=!initialized || enabled!=previous_enabled || active!=previous_active;
            if(!transition && !detailed && (!enabled || now-last<std::chrono::seconds(1))) return;
            initialized=true;previous_enabled=enabled;previous_active=active;last=now;
            diag::writef(diag::level::info,
                "[fireman-v2] enabled=%d active=%d reason=%s cmd=%d move=%d flags=%u pos=(%.2f %.2f %.2f) vz=%.2f window=%.3f traces=%d hits=%d solid=%d minfrac=%.3f n=(%.2f %.2f %.2f) dist=%.1f",
                enabled,active,reason,command,move,flags,x,y,z,vz,window,traces,hits,solid,fraction,nx,ny,nz,distance);
        }
    };
}
