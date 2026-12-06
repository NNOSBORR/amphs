#pragma once

#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <core/systems/systems.hpp>
#include "pixel_ledge.hpp"

// Climb probe (2026-10-17, pedido "escalar paredes"): from a REAL hang on a
// wall (pixel/seam catch vz -6.2 right after a fall, or air stuck v=0) run the
// game's own movement for jump / duck / unduck+jump schedules and log how high
// each one gets. RE so far (server 10-14): DoJump needs ground already in
// CheckJump and the catch is never ground (Categorize sweeps parallel to the
// face, SAT rejects it); duck in air +9 / unduck -9 nets zero. The probe is the
// judge in game: any launch (vz > 50 without ground) or net dz > 0 here is a
// climb path worth committing. Log only, never edits the command.
namespace features::movement::detail {

    struct climb_probe_result { float dz_max{-1.e9f}, dz_end{}; int launch{-1}, ground{}, ticks{}; };

    inline void climb_probe_run(systems::input::usercmd* cmd,const systems::local::snapshot& local,math::vector3 wall_normal)
    {
        static std::uintptr_t pawn{};
        static std::intptr_t command{};
        static float prev_vz{};
        static int hang_streak{};
        static std::chrono::steady_clock::time_point next{};
        static unsigned probes{};
        if(!cmd || !local.pawn) {pawn=0;hang_streak=0;return;}
        const auto& state=systems::g_prediction.pre();
        const auto v=state.networked_velocity;
        const auto o=state.networked_origin;
        const bool live=pawn==local.pawn && cmd->command_number-command==1;
        pawn=local.pawn;command=cmd->command_number;
        const float last_vz=live ? prev_vz : 0.f;
        prev_vz=v.z;
        const bool grounded=(state.flags & cstypes::entity_flags::on_ground)!=0;
        if(grounded || !std::isfinite(v.z) || !std::isfinite(o.z)) {hang_streak=0;return;}
        // Hang band: a lip hold alternates vz -6.2 / +0.016 tick to tick (game
        // 10-17 10:47, 116-tick hangs never matched a -6.2-only window). Gravity
        // is -12.5/tick, so a free fall spends at most one tick in the band:
        // require the fall stopping (prev vz < -20) or two ticks in a row.
        const bool catch_sig=v.z>=-6.6f && v.z<=.6f;
        const bool stuck_sig=std::fabs(v.z)<.6f && std::hypot(v.x,v.y)<1.f;
        if(!catch_sig) {hang_streak=0;return;}
        hang_streak=live ? hang_streak+1 : 1;
        if(!(last_vz<-20.f || hang_streak>=2)) return;
        const auto now=std::chrono::steady_clock::now();
        if(now<next) return;
        next=now+std::chrono::seconds(2);
        const auto base=cmd->csgo_user_cmd.mutable_base();
        if(!base || !base->viewangles()) return;
        const float yaw=base->viewangles()->y();

        // Inward key (whole tick, full key) when a wall normal is known.
        detail::ledge_single_key in{};
        const float nflat=std::hypot(wall_normal.x,wall_normal.y);
        if(std::isfinite(nflat) && nflat>.5f)
            in=detail::ledge_encode_single_key({-wall_normal.x/nflat,-wall_normal.y/nflat,0.f},yaw);

        // Schedules: {jump tick, duck from, duck until (exclusive, -1 = never), wish in}
        struct plan { const char* name; int jump; int duck_from; int duck_to; bool wish; bool spam{}; };
        constexpr std::array<plan,12> plans{{
            {"none",-1,-1,-1,false},     {"in",-1,-1,-1,true},
            {"jump",1,-1,-1,false},      {"jump_in",1,-1,-1,true},
            {"duck",-1,0,99,false},      {"duck_in",-1,0,99,true},
            {"jb1",1,0,1,false},         {"jb2",2,0,2,false},
            {"jb2_in",2,0,2,true},       {"jb4_in",4,0,4,true},
            {"cj_in",1,1,99,true},       {"jspam_in",1,-1,-1,true,true},
        }};
        constexpr int horizon=20;
        std::array<climb_probe_result,plans.size()> res{};
        const int ran=systems::g_prediction.simulate_batch(cmd,local,static_cast<int>(plans.size()),horizon,
            [&](int c,int i) {
                const auto& p=plans[static_cast<std::size_t>(c)];
                systems::prediction::chain_input ci{};
                ci.yaw=yaw;ci.whole_tick=true;
                if(p.wish && in.valid) {ci.yaw=yaw+in.yaw_delta;ci.forward=in.forward;ci.left=in.left;}
                ci.duck=p.duck_from>=0 && i>=p.duck_from && i<p.duck_to;
                // jspam: press on odd ticks (release between = a new edge each time).
                ci.jump=p.jump>=0 && (p.spam ? (i%2)==1 : i==p.jump);
                return ci;
            },
            [&](int c,int,const systems::prediction::chain_tick& t) {
                auto& r=res[static_cast<std::size_t>(c)];
                const float dz=t.origin.z-o.z;
                r.dz_max=std::max(r.dz_max,dz);r.dz_end=dz;
                if(r.launch<0 && t.velocity.z>50.f) r.launch=r.ticks;
                if(t.flags & cstypes::entity_flags::on_ground) ++r.ground;
                ++r.ticks;
                return true;
            },
            [](int) { return true; });
        if(ran<=0) return;
        ++probes;
        char line[1400]{};
        int len=std::snprintf(line,sizeof(line),"[climb probe %u] %s z=%.3f vz=%.2f vxy=%.2f last_vz=%.1f streak=%d n=(%.3f,%.3f) in=%d |",
            probes,stuck_sig ? "stuck" : "catch",o.z,v.z,std::hypot(v.x,v.y),last_vz,hang_streak,wall_normal.x,wall_normal.y,in.valid ? 1 : 0);
        int best=-1;
        for(std::size_t c=0;c<plans.size() && len>0 && len<static_cast<int>(sizeof(line));++c) {
            const auto& r=res[c];
            if(!r.ticks) continue;
            if(best<0 || r.dz_max>res[static_cast<std::size_t>(best)].dz_max) best=static_cast<int>(c);
            len+=std::snprintf(line+len,sizeof(line)-static_cast<std::size_t>(len)," %s max=%.2f end=%.2f launch=%d ground=%d;",
                plans[c].name,r.dz_max,r.dz_end,r.launch,r.ground);
        }
        diag::writef(diag::level::info,"%s best=%s",line,best>=0 ? plans[static_cast<std::size_t>(best)].name : "-");
    }

} // namespace features::movement::detail
