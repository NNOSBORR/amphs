#pragma once
#include <cstdint>
#include <cstddef>
#include <utilities/fnv1a.hpp>

namespace features::misc::detail {
    // Visibility is decided anew for each draw; never change model composition.
    // Addons follow their nearest HUD parent (gloves on arms, charms on weapons).
    template<class Parent>
    bool hide_viewmodel(std::uintptr_t entity, std::uint32_t type,
        bool hands, bool weapon, Parent parent) {
        if (!hands && !weapon) return false;
        if (type == "C_CS2HudModelArms"_hash) return hands;
        if (type == "C_CS2HudModelWeapon"_hash) return weapon;
        if (type != "C_CS2HudModelAddon"_hash) return false;
        for (int depth = 0; entity && depth < 8; ++depth) {
            const auto next = parent(entity);
            if (!next.first || next.first == entity) return false;
            entity = next.first;
            type = next.second;
            if (type == "C_CS2HudModelWeapon"_hash) return weapon;
            if (type == "C_CS2HudModelArms"_hash) return hands;
        }
        return false;
    }
}
