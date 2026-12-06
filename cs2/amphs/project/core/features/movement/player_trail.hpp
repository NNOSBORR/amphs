#pragma once
#include <cstdint>

namespace xdraw { struct draw_list; }

// Line following the local player's feet (trail type line / line + particles): fixed color or flowing rainbow,
// fades by age and by distance, optional glow. Render thread only.
namespace features::movement::player_trail {
void draw(xdraw::draw_list& draw_list, std::uintptr_t local_pawn, bool alive);
void reset();
}
