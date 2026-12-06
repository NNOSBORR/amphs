#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include "pixel_surf_control.hpp"

// Shared by Pixel Surf (entry/hold) and Edge Bug (steering/approach).
// Include after math::vector3 is defined.
namespace features::movement::detail {
    // ------------------------------------------------------------------ encoding
    // sv_quantize_movement_input=1: the server only honours FULL-strength keys
    // held for the whole tick, with the heading carried by the command viewangle
    // (verified in game, edgebug_approach.hpp). A world wish direction can be
    // sent on any of the 8 W/A/S/D combinations; each needs a different command
    // yaw (wish = yaw + key angle). Pick the combination whose command yaw is
    // closest to the camera, so the body/legs rotate at most 22.5 degrees, and
    // keep the previous combination while it stays within 35 degrees so the key
    // and the yaw offset do not alternate tick to tick (leg jitter). This is the
    // "steers with the movement keys relative to the camera" look.
    struct wish_encoding { float forward{}, left{}, yaw_delta{}; int index{-1}; };
    inline constexpr float wish_encoding_hold=35.f;
    // index: 0 W, 1 W+A, 2 A, 3 S+A, 4 S, 5 S+D, 6 D, 7 W+D
    inline constexpr std::array<float,8> wish_key_angle{0.f,45.f,90.f,135.f,180.f,-135.f,-90.f,-45.f};
    inline constexpr std::array<std::array<float,2>,8> wish_keys{{
        {1.f,0.f},{1.f,1.f},{0.f,1.f},{-1.f,1.f},{-1.f,0.f},{-1.f,-1.f},{0.f,-1.f},{1.f,-1.f}}};
    // Log names, offset by one: index -1 = released.
    inline constexpr std::array<const char*,9> wish_key_names{"-","W","WA","A","SA","S","SD","D","WD"};

    [[nodiscard]] inline wish_encoding encode_world_wish(float wish_yaw,float view_yaw,int previous=-1) {
        if(!std::isfinite(wish_yaw) || !std::isfinite(view_yaw)) return {};
        const auto deviation=[&](int i){return std::remainder(wish_yaw-wish_key_angle[i]-view_yaw,360.f);};
        int best=0;
        for(int i=1;i<8;++i) if(std::fabs(deviation(i))<std::fabs(deviation(best))) best=i;
        if(previous>=0 && previous<8 && previous!=best && std::fabs(deviation(previous))<=wish_encoding_hold) best=previous;
        return {wish_keys[best][0],wish_keys[best][1],deviation(best),best};
    }

    // World direction (horizontal, any length > 0) -> key combination.
    [[nodiscard]] inline wish_encoding encode_world_direction(math::vector3 direction,float view_yaw,int previous=-1) {
        if(!std::isfinite(direction.x) || !std::isfinite(direction.y) || std::hypot(direction.x,direction.y)<1.e-4f) return {};
        return encode_world_wish(std::atan2(direction.y,direction.x)*(180.f/std::numbers::pi_v<float>),view_yaw,previous);
    }

    // Same command as a surf_control (full tick, never a release pulse).
    [[nodiscard]] inline surf_control encoding_control(const wish_encoding& key) {
        return {key.forward,key.left,key.yaw_delta,0.f};
    }

    // "No acceleration" without releasing the keys: any wish whose projection
    // on the current velocity is above the air cap adds nothing (add<=0), so a
    // key inside that cone around the velocity is physically identical to
    // neutral input. Holding it avoids run/idle toggling of the legs and keeps
    // the command yaw on the camera (rotation 0 whenever a key fits the cone).
    // Returns index -1 (true neutral) when the speed is too low for a cone.
    inline constexpr float coast_margin=2.f;
    [[nodiscard]] inline wish_encoding encode_coast(math::vector3 velocity,float view_yaw,float cap,int previous=-1) {
        const float speed=std::hypot(velocity.x,velocity.y);
        if(!std::isfinite(velocity.x) || !std::isfinite(velocity.y) || !std::isfinite(velocity.z)
            || !std::isfinite(view_yaw) || !std::isfinite(cap) || cap<=0.f
            || !std::isfinite(speed) || speed<=cap+coast_margin+1.f) return {};
        constexpr float degrees=180.f/std::numbers::pi_v<float>;
        // One degree inside the cone so rounding never lets the add turn positive.
        const float cone=std::acos((cap+coast_margin)/speed)*degrees-1.f;
        const float heading=std::atan2(velocity.y,velocity.x)*degrees;
        const auto rotation=[&](int i) {
            const float diff=std::remainder(view_yaw+wish_key_angle[i]-heading,360.f);
            return std::fabs(diff)<=cone ? 0.f : -(diff-std::copysign(cone,diff));
        };
        // Least rotation first; among keys that need none, the one deepest in
        // the cone (largest margin under the add cap).
        const auto score=[&](int i) {
            return std::fabs(rotation(i))*1000.f+std::fabs(std::remainder(view_yaw+wish_key_angle[i]-heading,360.f));
        };
        int best=0;
        for(int i=1;i<8;++i) if(score(i)<score(best)) best=i;
        if(previous>=0 && previous<8 && previous!=best && std::fabs(rotation(previous))<=std::fabs(rotation(best))+10.f) best=previous;
        return {wish_keys[best][0],wish_keys[best][1],rotation(best),best};
    }

    // ------------------------------------------------------------ button edges
    // Movement/jump buttons a feature sent last command. Edges (value_changed)
    // are reported against what the SERVER last saw, not against the user's
    // physical keys: re-flagging a held key every tick, or never flagging the
    // hand-back, made the keys (and legs) flicker (Pixel Surf v18). Plain
    // values only, owned by the create-move thread.
    struct sent_buttons {
        std::uintptr_t pawn{};
        std::intptr_t command{};
        std::uint64_t bits{},mask{};
        bool valid{};

        // Replace `replaced` bits of `value` with `wanted`, flagging only real
        // transitions in `changed`.
        template<class Value,class Changed>
        void send(Value& value,Changed& changed,std::uint64_t replaced,std::uint64_t wanted,
            std::uintptr_t who,std::intptr_t sequence) {
            const auto old=static_cast<std::uint64_t>(value);
            const auto next=(old & ~replaced) | (wanted & replaced);
            value=static_cast<Value>(next);
            const bool owned=valid && pawn==who && sequence-command==1;
            auto flags=static_cast<std::uint64_t>(changed);
            if(owned) {
                // Bits sent last command: edge against what was sent. Bits
                // newly taken over (v23: the ground assist sends only the
                // movement keys, the airborne hold next command also replaces
                // jump): the user's flag is relative to the server's view, so
                // our change toggles it.
                const auto known=replaced & mask;
                flags=(flags & ~known) | ((bits ^ next) & known);
                flags^=(old ^ next) & (replaced & ~mask);
            }
            else flags|=(old ^ next) & replaced;
            changed=static_cast<Changed>(flags);
            *this={who,sequence,next & replaced,replaced,true};
        }
        // Control returns to the user: whatever now differs from what was sent
        // last command is an edge. Always forgets the sent state.
        template<class Value,class Changed>
        void hand_back(const Value& value,Changed& changed,std::intptr_t sequence) {
            if(valid && sequence-command==1)
                changed=static_cast<Changed>(static_cast<std::uint64_t>(changed)
                    | ((bits ^ static_cast<std::uint64_t>(value)) & mask));
            *this={};
        }
    };
}
