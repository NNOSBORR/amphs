#pragma once
#include <cstdint>

namespace xdraw { struct draw_list; }

// HUD key display (W/A/S/D, jump, duck) of the local player, or of the nearest
// Movement Record ghost. Both widgets are draggable with the menu open and show
// an animated demo there when they have nothing live to display.
namespace features::movement::ghost_keys {
void draw(xdraw::draw_list& draw_list, std::uintptr_t local_pawn);
// Separate PX / JB / EB widget for the local player's movement events.
void draw_indicators(xdraw::draw_list& draw_list);
}
