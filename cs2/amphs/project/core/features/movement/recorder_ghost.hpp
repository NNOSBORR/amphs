#pragma once
#include <cstdint>
#include <core/settings.hpp>

// Animated 3D player replaying the selected route (idle preview).
// While recording, the local pawn's evaluated skeleton is sampled against real
// time and stored beside the route as <id>.pose.bin (local only, never
// uploaded). The preview drives historical scene objects (the onshot chams
// mechanism) with those bones: the ghost plus an optional backtrack-style trail.
namespace features::movement::recorder::ghost_model {
// Game thread, frame stage 12: capture while recording; create, pose or
// destroy the preview scene objects otherwise.
void on_frame_stage_notify();
// Destroys the scene objects before the scene system is torn down.
void on_level_shutdown();
// Render thread: whether `scene_object` is a ghost, and how to paint it.
struct style {std::uint8_t r{},g{},b{},a{};settings::esp::cham_ids material{};};
[[nodiscard]] bool lookup(std::uintptr_t scene_object,style& out);
}
