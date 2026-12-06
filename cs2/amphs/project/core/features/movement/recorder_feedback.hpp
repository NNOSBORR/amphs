#pragma once
#include <string_view>
namespace xdraw { struct draw_list; }
namespace features::movement::recorder::feedback {
enum class kind { started, stopped, saved, error, notice, playback_complete, ready };
enum class context { general, playback };
// Safe from command and save-worker threads. Capture/save owns event timing.
void emit(kind event, std::string_view message = {}, context subject = context::general);
// An accepted new replay supersedes its previous attempt, not library/save failures.
void clear_playback();
// Global overlay, independent of the menu, map and recorder enabled state.
void draw(xdraw::draw_list& draw_list);
// Cancels asynchronous audio before the manually mapped image is released.
void shutdown();
}
