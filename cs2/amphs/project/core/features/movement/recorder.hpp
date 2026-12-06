#pragma once
#include "recorder_format.hpp"
#include <memory>
#include <filesystem>
namespace xdraw {struct draw_list;}
namespace features::movement::recorder {
enum class mode {idle,recording,playing};
enum class activity {idle,pending,recording,playing,saving,saved,error};
struct entry {std::string id,name,map;float duration{};std::size_t frame_count{};};
struct nearby_start {std::string id,name,reason;float distance{};bool eligible{};};
struct snapshot {
    std::shared_ptr<const route> selected;
    std::vector<entry> library;
    mode state{mode::idle};std::size_t cursor{};std::string status;
    activity stage{activity::idle};std::size_t captured_count{};
    float elapsed_seconds{};std::string map;
    nearby_start nearby{};bool catalog_loading{};
};
snapshot inspect();
void request_record(std::string name="New route");
void request_play();
void request_stop();
// Cancel only automated playback/alignment or a queued Play request.
void request_cancel();
bool select(const std::string& id);
bool save_selected(const std::string& name);
bool delete_local(const std::string& id);
bool import_route(const std::string& json,const std::string& name={});
std::string export_selected();
void refresh_library();
void draw_world(xdraw::draw_list& draw);
// Idle preview of the selected route, looped in real time (the 3D ghost).
struct ghost_pose {std::string route_id;vec3 position{};float yaw{},pitch{},duck{},speed{},time{},tick{1.f/64.f};bool finished{};};
// One pose per previewed route: the nearest start, or every start in range.
std::size_t ghost_now(const vec3& observer,std::vector<ghost_pose>& out);
// Inputs of the route being previewed (nearest ghost) or played, at its
// current instant, plus how long ago each movement event fired (-1: not recent).
struct ghost_input {
    std::string name;std::uint64_t buttons{};float forward{},left{},speed{},time{},duration{};
    float since_edge{-1.f},since_jump{-1.f},since_pixel{-1.f};bool playing{};
};
bool ghost_input_now(const vec3& observer,ghost_input& out);
// Physical buttons of the local player's latest command (before assists); 0 when stale.
std::uint64_t live_buttons();
// Id and captured frame count of the recording in progress, if any.
bool recording_progress(std::string& id,std::size_t& frames,float& tick);
// Local route library; side files (skeleton poses) live next to the routes.
std::filesystem::path library_directory();
// Game thread entry points. No engine pointers are retained in a route.
void command_begin(void* command);
bool command_replay(void* command);
// Before pixel surf: on a route stretch the solver must drive, apply the
// recorded frame now (the solver then steers on top of it) and return true.
// command_replay keeps that command when the solver drove it.
bool command_replay_early(void* command);
void command_capture(void* command);
void unavailable(const char* reason="Movement commands unavailable: join a server and spawn alive");
void level_changed(const std::string& map);
}
