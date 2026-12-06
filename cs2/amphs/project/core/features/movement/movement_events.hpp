#pragma once
#include <array>
#include <cmath>
#include <cstdint>

namespace features::movement::detail {
    enum class movement_event_kind { pixel_start, pixel_end, edge_bug, jump_bug };
    // chain (pixel_start): catches in a row without touching the ground,
    // 1 = the first ("pixelsurf [xN]" like the lust.rip feed). A hold that
    // drops for a tick and catches again counts as the next link.
    // speed: u/s right before the trick (edge/jump: |v| on the attempt tick,
    // fall included, like the "edge bug - 401 u/s" feed; pixel: horizontal).
    struct movement_event { movement_event_kind kind{}; float duration{}; int chain{}; float speed{}; };
    struct movement_event_sample {
        std::uintptr_t pawn{};
        std::intptr_t command{};
        int team{}, health{};
        float z{}, vz{};
        bool grounded{}, pixel_confirmed{}, edge_attempt{}, jump_attempt{};
        bool jump_input{};
        float gravity{800.f};
        float speed_xy{};   // horizontal speed (set after construction)
    };
    // Observe later commands rather than reporting success when an assist
    // merely schedules input. A short health-settling window rejects damage.
    class movement_event_tracker {
        struct pending { std::intptr_t at{}, matched{}; int health{}; float vz{}, speed{}; } edge{}, jump{};
        movement_event_sample previous{};
        std::intptr_t surf_start{}, surf_last{}, edge_cooldown{}, jump_cooldown{};
        int chain{};
        std::intptr_t chain_last{}, ground_since{};
        // lust.rip clip (2026-10-18): pixelsurf [x13] -> [x23] in 12 s with
        // edgebugs and landings in between. The chain only ends after a second
        // on the ground or 3 s without a pixel surf.
        static constexpr std::intptr_t chain_ground_commands=64, chain_idle_commands=192;
    public:
        struct batch { std::array<movement_event,4> entries{}; int count{}; };
        void reset() { *this={}; }
        batch observe(const movement_event_sample& s) {
            batch out;
            const auto emit=[&](movement_event_kind kind,float duration=0.f,float speed=0.f) {
                if(out.count<static_cast<int>(out.entries.size())) out.entries[out.count++]={kind,duration,chain,speed};
            };
            const float speed_xy=std::isfinite(s.speed_xy)?s.speed_xy:0.f;
            if (!s.pawn || s.health<=0 || !std::isfinite(s.z) || !std::isfinite(s.vz) || s.command<=0) { reset(); return out; }
            if (s.pawn==previous.pawn && s.team==previous.team && s.command==previous.command) return out;
            if (s.pawn!=previous.pawn || s.team!=previous.team || s.command!=previous.command+1
                || std::fabs(s.z-previous.z)>128.f) reset();
            if (s.grounded) { if (!ground_since) ground_since=s.command; } else ground_since=0;
            if (chain && ((ground_since && s.command-ground_since>=chain_ground_commands)
                || (chain_last && s.command-chain_last>=chain_idle_commands))) chain=0;
            if (s.pixel_confirmed && !s.grounded) {
                if (!surf_start) { surf_start=s.command;++chain;chain_last=s.command;emit(movement_event_kind::pixel_start,0.f,speed_xy); }
                else if (s.command-surf_last>=2) { ++chain;chain_last=s.command;emit(movement_event_kind::pixel_start,0.f,speed_xy); }   // re-catch after a drop
                surf_last=s.command;
            } else if (surf_start && (s.grounded || s.command-surf_last>=3)) {
                emit(movement_event_kind::pixel_end,static_cast<float>(surf_last-surf_start+1)/64.f);
                surf_start=surf_last=0;
            }
            const auto check=[&](pending& p,bool attempt,bool is_jump,std::intptr_t& cooldown) {
                if (p.at) {
                    if (s.health<p.health || s.command-p.at>20
                        || (!p.matched && s.grounded)
                        || (!is_jump && (s.jump_input || s.jump_attempt || s.vz>0.f))) p={};
                    else {
                        // A landing/jump/apex several commands later is not the
                        // result of this duck pulse. Edge contact must arrest
                        // the fall immediately, without an upward transition.
                        if (!p.matched && (is_jump ? (s.command>p.at && s.command-p.at<=4) : s.command-p.at==1)
                            && (is_jump ? (!s.grounded && s.vz>20.f)
                                : (!s.grounded && !s.pixel_confirmed && s.vz<0.f
                                    && std::fabs(s.vz+s.gravity/128.f)<=1.f
                                    && s.vz-p.vz>25.f && s.z<=previous.z+.03125f))) p.matched=s.command;
                        if (p.matched && s.command-p.matched>=8) {
                            emit(is_jump?movement_event_kind::jump_bug:movement_event_kind::edge_bug,0.f,p.speed);
                            cooldown=s.command+32;p={};
                        } else if (!p.matched && s.command-p.at>(is_jump?4:0)) p={};
                    }
                }
                if (!p.at && attempt && !s.grounded && s.vz<-30.f && s.command>=cooldown
                    && (is_jump || (!s.jump_input && !s.jump_attempt)))
                    p={s.command,0,s.health,s.vz,std::sqrt(speed_xy*speed_xy+s.vz*s.vz)};
            };
            check(edge,s.edge_attempt,false,edge_cooldown);
            check(jump,s.jump_attempt,true,jump_cooldown);
            previous=s;
            return out;
        }
    };
}
