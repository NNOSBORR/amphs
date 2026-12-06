#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#pragma comment(lib,"user32.lib")
#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <numbers>
#include <optional>
#include <string>
#include <thread>
#include <vector>
#include <core/features/movement/recorder.hpp>
#include <core/features/movement/movement_events.hpp>
#include <core/features/movement/pixel_surf_feedback.hpp>
#include <utilities/proto/proto.hpp>
#include "recorder_proto.inc"

namespace cstypes {
constexpr float tick_interval=1.f/64.f;
namespace command_buttons {constexpr std::uint64_t in_attack=1,in_jump=2,in_duck=4,in_use=32,in_second_attack=2048;}
namespace move_type {constexpr std::uint8_t walk=2,noclip=8;}
}
namespace mock {
using vec3=features::movement::recorder::vec3;
float scale=1.f,duck_amount=0.f;int health=100;std::uint8_t move=2;bool allocation_failure{};
std::string native_map;
struct cvar {template<class T>T get() const{return static_cast<T>(800.f);}} gravity;
inline int schema(std::string_view name){return name.find("MovementServices")!=name.npos?16:name.find("DuckAmount")!=name.npos?20:name.find("Gravity")!=name.npos?4:name.find("MoveType")!=name.npos?8:12;}
}
#define SCHEMA(a,b) mock::schema(#b)
#define CONVAR(a) (&mock::gravity)
namespace memory {
template<class T>std::optional<T> safe_read(std::uintptr_t address) {
    if(address%1000==16)return static_cast<T>(2000);
    if(address%1000==20)return static_cast<T>(mock::duck_amount);
    if(address%1000==4)return static_cast<T>(mock::scale);
    if(address%1000==8)return static_cast<T>(mock::move);
    if(address%1000==12)return static_cast<T>(mock::health);
    return {};
}
}
namespace xui {enum class bind_mode {toggle,hold_on,hold_off};}
namespace settings {
struct bind {int key{VK_F8};xui::bind_mode mode{xui::bind_mode::hold_on};bool active{};};
struct toggle {bool value{},armed{};struct bind bind{};};
struct number {float value{512.f};};
struct colour {struct {int r,g,b,a;} value{206,150,255,240};};
struct cfg {toggle only_nearby{};number nearby_radius;number start_radius{64.f};toggle enabled{true},record{},stop{},play{},cancel{},world{true},path{true},ghost{},ghost_all{},camera{},hide_playing{};colour marker_color{},marker_glow_color{},path_color{};toggle marker_glow{true},marker_rainbow{},ready_alert{true},stop_on_attack{true},path_glow{},path_flow{true};struct {int value{};} path_style{};number path_width{1.6f};};
struct movement {cfg m_recorder;} g_movement;
}
namespace xdraw {
struct color {int r,g,b,a;};
struct corner_radius {float value;};
enum class layer {bottom,middle,top};
struct draw_list {std::size_t lines{},rects{};std::vector<std::string> labels;
    void line(float,float,float,float,color,float){++lines;}
    void circle_filled(float,float,float,color){++lines;}
    void rect_filled(float,float,float,float,color,corner_radius){++rects;}
    void text(float,float,std::string_view label,color){labels.emplace_back(label);}};
inline draw_list& get_glow(layer){static draw_list glow;return glow;}
inline std::pair<float,float> measure_text(std::string_view s){return {float(s.size()*7),14.f};}
inline std::pair<int,int> viewport_size(){return {1280,720};}
}
namespace rendering {
struct menu {bool open{};bool is_open()const{return open;}} g_menu;
struct widgets {std::string s_map_name;} g_widgets;
}
namespace systems {
struct local {
    struct snapshot {std::uintptr_t pawn{1000};bool is_alive{true};int team{2};} value;
    snapshot get() const{return value;}
} g_local;
struct prediction {
    struct state {mock::vec3 networked_origin{},networked_velocity{},last_movement_impulses{};std::uint32_t flags{1};} value;
    const state& pre()const{return value;}float yaw{};void set_last_applied_yaw(float v){yaw=v;}
} g_prediction;
struct input {
    struct buttons_t {std::uint64_t value{},value_changed{},value_scroll{};};
    struct usercmd {std::intptr_t command_number{1};proto::csgo_usercmd_pb csgo_user_cmd{};buttons_t buttons;};
    proto::subtick_move_step* acquire_subtick_step(proto::repeated_ptr_field<proto::subtick_move_step>* field) {
        if(mock::allocation_failure||!field||field->m_current_size>=32)return nullptr;
        auto* s=field->mutable_at(field->m_current_size++);*s={};return s;
    }
    mock::vec3 camera{};unsigned camera_writes{};void set_view_angles(mock::vec3 v){camera=v;++camera_writes;}
} g_input;
struct view {
    struct point {float x,y;};point project(mock::vec3 v){return {v.x,v.y};}
    struct projection {point screen;float w{1.f};bool on_screen{true};};
    bool on_screen{true};projection project_full(mock::vec3 v)const{return {{v.x,v.y},1.f,on_screen};}
    mock::vec3 origin()const{return {};}
    bool projection_valid(point)const{return true;}bool has_camera()const{return true;}
} g_view;
}
namespace features::movement {
struct assist {bool active{},confirmed{};bool active_this_tick()const{return active;}bool contact_confirmed()const{return confirmed;}};
assist g_edgebug,g_jumpbug,g_pixel_surf;
}
namespace addresses::globals {inline std::uintptr_t source2engine_to_client=100;}
namespace features::movement::recorder::native {
bool read_current_map(std::uintptr_t,char* out,std::size_t capacity)noexcept {
    if(mock::native_map.empty()||mock::native_map.size()>=capacity)return false;
    std::memcpy(out,mock::native_map.c_str(),mock::native_map.size()+1);return true;
}
}
namespace diag {
enum class level {info};
inline std::mutex log_mutex;inline std::vector<std::string> logs;inline std::vector<DWORD> threads;
template<class... T>void writef(level,const char* format,T... args) {
    char buffer[1024]{};std::snprintf(buffer,sizeof(buffer),format,args...);
    std::scoped_lock lock(log_mutex);logs.emplace_back(buffer);threads.push_back(GetCurrentThreadId());
}
}
std::atomic<bool> pause_file_result{},file_result_ready{},release_file_result{};
void recorder_test_after_read(const std::filesystem::path&) {
    if(!pause_file_result.load())return;
    file_result_ready=true;
    for(int i=0;i<2000&&!release_file_result.load();++i)std::this_thread::sleep_for(std::chrono::milliseconds(2));
    assert(release_file_result.load());
}
namespace features::movement::recorder::feedback {
enum class kind {started,stopped,saved,error,notice,playback_complete,ready};
enum class context {general,playback};
std::mutex event_mutex;std::vector<kind> events;unsigned playback_clears{};
void emit(kind value,std::string_view={},context=context::general){std::scoped_lock lock(event_mutex);events.push_back(value);}
void clear_playback(){++playback_clears;}
}
#include "recorder_body.inc"

namespace rec=features::movement::recorder;
struct command {
    template<class T>struct message {std::byte pad[16]{};T body{};};
    message<proto::base_usercmd_pb> base;
    message<proto::msg_qangle> angles;
    std::array<message<proto::subtick_move_step>,32> steps;
    struct rep {int allocated_size{32};void* elements[32]{};} storage;
    systems::input::usercmd cmd;
    command() {
        cmd.csgo_user_cmd.m_base=reinterpret_cast<proto::base_usercmd_pb*>(&base);
        base.body.m_viewangles=reinterpret_cast<proto::msg_qangle*>(&angles);
        for(std::size_t i=0;i<steps.size();++i)storage.elements[i]=&steps[i];
        base.body.m_subtick_moves.m_rep=reinterpret_cast<proto::repeated_ptr_field<proto::subtick_move_step>::rep_t*>(&storage);
        base.body.m_subtick_moves.m_total_size=32;
    }
    void add(float when,std::uint64_t button,bool pressed,float forward=0.f,float left=0.f,std::uint32_t fields=31) {
        auto* s=systems::g_input.acquire_subtick_step(base.body.mutable_subtick_moves());assert(s);
        s->set_when(when);s->set_button(button);s->set_pressed(pressed);s->set_analog_forward_delta(forward);s->set_analog_left_delta(left);s->m_has_bits.bits[0]=fields;
    }
};
static void wait_save() {
    for(int i=0;i<1000&&rec::inspect().stage==rec::activity::saving;++i)std::this_thread::sleep_for(std::chrono::milliseconds(5));
    assert(rec::inspect().stage!=rec::activity::saving);
}
static void wait_catalog() {
    for(int i=0;i<2000&&rec::inspect().catalog_loading;++i)std::this_thread::sleep_for(std::chrono::milliseconds(5));
    assert(!rec::inspect().catalog_loading);
}
static void reset() {
    wait_save();
    wait_catalog();
    rec::request_stop();rec::level_changed("de_test");rendering::g_menu.open=false;
    systems::g_local.value={};systems::g_prediction.value={};settings::g_movement={};
    mock::allocation_failure=false;mock::duck_amount=0.f;mock::health=100;mock::move=2;mock::scale=1.f;
    mock::native_map.clear();systems::g_input.camera_writes=0;systems::g_view.on_screen=true;
}
int main(int argc,char** argv) {
    assert(argc==2);const auto scratch=std::filesystem::absolute(argv[1])/std::to_string(GetTickCount64());
    {
        // Pixel surf stretches for the live solver on replay: the drive bit, or
        // (old routes) two hang frames in a row plus the airborne approach.
        namespace r=features::movement::recorder;
        r::route route;route.frames.resize(80);
        for(std::size_t i=0;i<80;++i){route.frames[i].flags=i<10?1u:0u;route.frames[i].velocity={0.f,200.f,-100.f};}
        route.frames[70].velocity.z=-6.203f;route.frames[71].velocity.z=-6.203f;
        auto m=r::pixel_assist_mask(route);
        assert(m[70]&&m[71]&&m[22]&&!m[21]&&!m[9]&&!m[72]);
        route.frames[75].events=r::pixel_drive;m=r::pixel_assist_mask(route);assert(m[75]);
        // A frame the pixel surf drove must stay recordable (events>127 used to stop the recording).
        {auto driven=route.frames[75];driven.events=r::pixel_drive|r::pixel_contact|r::jump_attempt;assert(r::valid_frame(driven));
         driven.events=256;assert(!r::valid_frame(driven));}
        route.frames[70].events=r::edge_success;route.frames[71].events=r::edge_success;route.frames[75].events=0;
        m=r::pixel_assist_mask(route);assert(!m[70]&&!m[71]);
    }
    assert(SetEnvironmentVariableW(L"LOCALAPPDATA",scratch.c_str()));
    reset();
    // Actual capture adapter, including protobuf has-bits and assisted inputs.
    command c;c.angles.body.set_y(45.f);c.cmd.buttons.value=4|1;
    c.cmd.buttons.value_changed=4|1;c.add(0.f,0,false,1.f,0.f,0x1c);c.add(.5f,4,true,0.f,0.f,7);
    features::movement::g_edgebug.active=true;
    rendering::g_menu.open=true;
    rec::request_record("Movement test");assert(rec::inspect().stage==rec::activity::pending);
    rec::request_play();assert(rec::inspect().stage==rec::activity::pending); // Play cannot erase a queued Record status.
    rec::command_begin(&c.cmd);assert(rec::inspect().state==rec::mode::recording);
    assert(rec::inspect().stage==rec::activity::recording);rec::command_capture(&c.cmd);
    rec::command_capture(&c.cmd); // Duplicate prediction cannot duplicate frames.
    assert(rec::inspect().cursor==1);
    assert(rec::inspect().captured_count==1&&rec::inspect().elapsed_seconds==1.f/64.f);
    xdraw::draw_list live_marker;rec::draw_world(live_marker);assert(live_marker.lines>=96); // Before Stop or a selected route.
    rendering::g_menu.open=false;
    c.cmd.command_number=2;rec::command_begin(&c.cmd);rec::command_capture(&c.cmd);
    rendering::g_menu.open=true;rec::command_begin(&c.cmd);assert(rec::inspect().state==rec::mode::recording);
    rec::request_stop();wait_save();assert(rec::inspect().stage==rec::activity::saved);
    assert(rec::inspect().captured_count==2&&rec::inspect().elapsed_seconds==2.f/64.f&&rec::inspect().map=="de_test");
    auto selected=rec::inspect().selected;
    assert(selected&&selected->frames.size()==2);
    assert(selected->frames[0].buttons==4&&selected->frames[0].changed==4);
    assert(selected->frames[0].events&rec::edge_attempt);
    assert(selected->frames[0].subticks[0].fields==0x1c);
    const auto autosaved=rec::inspect();
    assert(std::any_of(autosaved.library.begin(),autosaved.library.end(),[](const auto& e){return e.name=="Movement test";}));
    {
        std::scoped_lock lock(diag::log_mutex);bool saved_offthread=false;
        for(std::size_t i=0;i<diag::logs.size();++i)if(diag::logs[i].find("saved locally")!=std::string::npos&&diag::threads[i]!=GetCurrentThreadId())saved_offthread=true;
        assert(saved_offthread);
    }
    assert(rec::save_selected("Saved test"));rec::refresh_library();wait_catalog();assert(!rec::inspect().library.empty());
    const auto id=rec::inspect().selected->id,bytes=rec::export_selected();
    rec::route roundtrip;std::string error;assert(rec::deserialize(bytes,roundtrip,error));
    assert(rec::serialize(roundtrip)==bytes);assert(roundtrip.frames[0].subticks[0].fields==0x1c);
    assert(rec::select(id));
    assert(rec::import_route(bytes,"Downloaded test"));assert(rec::inspect().state==rec::mode::idle);
    assert(rec::inspect().selected->id!=id);assert(rec::inspect().selected->name=="Downloaded test");
    // Untrusted schema rejects unsupported versions, attacks, NaNs, array shape,
    // unsigned truncation, deep nesting and over-budget subticks transactionally.
    auto json=nlohmann::json::parse(bytes);json["version"]=2;assert(!rec::deserialize(json.dump(),roundtrip,error));
    json=nlohmann::json::parse(bytes);json["frames"][0]["buttons"][0]=1;assert(!rec::deserialize(json.dump(),roundtrip,error));
    json=nlohmann::json::parse(bytes);json["frames"][0]["subticks"][0][7]=256;assert(!rec::deserialize(json.dump(),roundtrip,error));
    json=nlohmann::json::parse(bytes);json["frames"][0]["p"][0]=nullptr;assert(!rec::deserialize(json.dump(),roundtrip,error));
    json=nlohmann::json::parse(bytes);json["frames"][0]["buttons"][0]=-1;assert(!rec::deserialize(json.dump(),roundtrip,error));
    json=nlohmann::json::parse(bytes);json["frames"][0]["subticks"]=nlohmann::json::array();
    for(int i=0;i<33;++i)json["frames"][0]["subticks"].push_back({0.f,0,false,0.f,0.f,0.f,0.f,31});
    assert(!rec::deserialize(json.dump(),roundtrip,error));
    assert(!rec::deserialize(std::string(1000,'[')+std::string(1000,']'),roundtrip,error));
    assert(!rec::deserialize(std::string(rec::max_bytes+1,' '),roundtrip,error));
    assert(!rec::select("../escape"));assert(!rec::delete_local("../escape"));
    // A missed hook cannot leave an indefinite Standby state. No repeated logs.
    reset();rec::request_record("Timeout");rec::pending_since-=std::chrono::seconds(4);
    assert(rec::inspect().stage==rec::activity::error);const auto logged=diag::logs.size();rec::inspect();assert(diag::logs.size()==logged);
    reset();rec::level_changed({});rec::request_record("Unknown map");command unknown;
    rec::command_begin(&unknown.cmd);assert(rec::inspect().stage==rec::activity::error);
    assert(rec::inspect().status.find("map")!=std::string::npos);
    reset();rec::level_changed({});mock::native_map="workshop/123/de_test";
    rec::request_record("Injected mid-map");rendering::g_menu.open=true;rec::command_begin(&unknown.cmd);rec::command_capture(&unknown.cmd);
    assert(rec::inspect().state==rec::mode::recording&&rec::inspect().map=="de_test"&&rec::inspect().captured_count==1);
    rec::request_stop();wait_save();assert(rec::inspect().stage==rec::activity::saved);
    // File write errors retain the recording and never hang Saving.
    reset();command savefail;rec::request_record("Failed save");rec::command_begin(&savefail.cmd);rec::command_capture(&savefail.cmd);
    const auto blocked=scratch/"blocked-file";{std::ofstream out(blocked);out<<"not a directory";}
    assert(SetEnvironmentVariableW(L"LOCALAPPDATA",blocked.c_str()));rec::request_stop();wait_save();
    assert(rec::inspect().stage==rec::activity::error&&rec::inspect().selected&&rec::inspect().captured_count==1);
    assert(SetEnvironmentVariableW(L"LOCALAPPDATA",scratch.c_str()));assert(rec::save_selected("Recovered save"));
    features::movement::g_edgebug.active=false;features::movement::g_jumpbug.active=false;features::movement::g_pixel_surf.active=false;
    // Actual replay adapter: seed correction, field masks, preserved reload,
    // no command-number/timing rewrites and deterministic duplicate callbacks.
    reset();assert(rec::select(id));systems::g_prediction.value.last_movement_impulses.x=.25f;
    command play;play.cmd.command_number=20;play.cmd.buttons.value=1ull<<13;play.add(.25f,1ull<<13,true,0,0,7);
    rec::request_play();rec::command_begin(&play.cmd);assert(rec::command_replay(&play.cmd));
    assert(play.cmd.command_number==20);assert(rec::inspect().cursor==1);
    assert(play.cmd.buttons.value==(4|(1ull<<13)));assert(play.base.body.subtick_moves_size()==3);
    assert(std::fabs(play.base.body.mutable_subtick_moves(0)->analog_forward_delta()-.75f)<.0001f);
    assert(play.base.body.mutable_subtick_moves(0)->m_has_bits.bits[0]==0x1c);
    assert(play.base.body.mutable_subtick_moves(1)->button()==(1ull<<13));
    assert(play.base.body.mutable_subtick_moves(1)->m_has_bits.bits[0]==7);
    assert(play.base.body.mutable_subtick_moves(2)->button()==4);
    assert(rec::command_replay(&play.cmd));assert(rec::inspect().cursor==1);
    // Stop releases synthetic crouch, but never the player's own held crouch.
    rec::request_stop();command released;released.cmd.command_number=21;rec::command_begin(&released.cmd);
    assert(released.cmd.buttons.value_changed&4);assert(!(released.cmd.buttons.value&4));
    assert(released.base.body.subtick_moves_size()==1&&!released.base.body.mutable_subtick_moves(0)->pressed());
    // Continuity, death, map changes, focus, disable and pending cancellation.
    reset();assert(rec::select(id));command fail;fail.cmd.command_number=30;
    rec::request_play();rec::command_begin(&fail.cmd);assert(rec::command_replay(&fail.cmd));
    command gap;gap.cmd.command_number=33;rec::command_begin(&gap.cmd);assert(rec::inspect().state==rec::mode::idle);
    reset();assert(rec::select(id));rec::request_play();rec::unavailable();rec::command_begin(&gap.cmd);assert(rec::inspect().state==rec::mode::idle);
    reset();assert(rec::select(id));rec::request_play();rendering::g_menu.open=true;rec::command_begin(&gap.cmd);assert(rec::inspect().state==rec::mode::idle);
    rendering::g_menu.open=false;rec::command_begin(&gap.cmd);assert(rec::inspect().state==rec::mode::playing);
    rendering::g_menu.open=true;rec::command_begin(&gap.cmd);assert(rec::inspect().state==rec::mode::idle);
    reset();assert(rec::select(id));rec::request_play();rec::command_begin(&gap.cmd);rec::level_changed("de_other");assert(rec::inspect().state==rec::mode::idle);
    reset();assert(rec::select(id));systems::g_prediction.value.networked_origin.x=129.f;
    rec::request_play();rec::command_begin(&gap.cmd);assert(rec::inspect().state==rec::mode::idle);
    reset();assert(rec::select(id));systems::g_prediction.value.networked_velocity.x=20.f;
    rec::request_play();rec::command_begin(&gap.cmd);assert(rec::inspect().state==rec::mode::playing&&rec::aligning);
    reset();assert(rec::select(id));mock::scale=.5f;
    rec::request_play();rec::command_begin(&gap.cmd);assert(rec::inspect().state==rec::mode::idle);
    reset();assert(rec::select(id));rec::request_play();rec::command_begin(&gap.cmd);
    mock::allocation_failure=true;assert(!rec::command_replay(&gap.cmd));assert(rec::inspect().state==rec::mode::idle);
    reset();assert(rec::select(id));rec::request_play();command attack;attack.cmd.buttons.value=1;rec::command_begin(&attack.cmd);
    assert(!rec::command_replay(&attack.cmd));assert(attack.cmd.buttons.value&1);
    reset();assert(rec::select(id));rec::request_play();rec::command_begin(&gap.cmd);systems::g_local.value.is_alive=false;
    assert(!rec::command_replay(&gap.cmd));assert(rec::inspect().state==rec::mode::idle);
    // Independent world/path controls and bounded rendering even at maximum size.
    reset();auto longroute=*rec::inspect().selected;longroute.frames.resize(rec::max_frames,longroute.frames.front());
    assert(rec::import_route(rec::serialize(longroute),"Long route"));settings::g_movement.m_recorder.world.value=false;
    xdraw::draw_list draw;rec::draw_world(draw);assert(draw.lines>0&&draw.lines<=512);
    settings::g_movement.m_recorder.path.value=false;settings::g_movement.m_recorder.world.value=true;
    draw.lines=0;rec::draw_world(draw);assert(draw.lines>0&&draw.lines<=24*17+24);
    const auto local_id=rec::inspect().selected->id;assert(rec::delete_local(local_id));assert(!rec::inspect().selected);
    // Multiple saved starts work without selecting them in the menu. Mere proximity
    // only publishes readiness; the explicitly configured play key starts a route.
    reset();auto fixture=roundtrip;assert(rec::deserialize(bytes,fixture,error));
    const auto save_at=[&](std::string name,float x,const std::string& map="de_test",float velocity=0.f) {
        auto r=fixture;r.name=name;r.map=map;
        for(auto& f:r.frames){f.position={x,0.f,0.f};f.velocity={velocity,0.f,0.f};f.yaw=45.f;}
        assert(rec::import_route(rec::serialize(r),name));return rec::inspect().selected->id;
    };
    const auto marker_a=save_at("Marker A",200.f),marker_b=save_at("Marker B",220.f);
    const auto wrong_map=save_at("Other map marker",200.f,"de_other");
    (void)wrong_map;
    assert(rec::select(marker_b));systems::g_prediction.value.networked_origin.x=200.f;
    command nearby;nearby.cmd.command_number=100;
    rec::command_begin(&nearby.cmd);assert(rec::inspect().state==rec::mode::idle);
    assert(rec::inspect().nearby.id==marker_a&&rec::inspect().nearby.eligible);
    settings::g_movement.m_recorder.play.value=true;settings::g_movement.m_recorder.play.armed=true;
    settings::g_movement.m_recorder.play.bind.active=true;settings::g_movement.m_recorder.play.bind.mode=xui::bind_mode::toggle;
    rec::command_begin(&nearby.cmd);assert(rec::inspect().state==rec::mode::idle);
    assert(!settings::g_movement.m_recorder.play.armed&&!settings::g_movement.m_recorder.play.value);
    systems::g_input.camera={7.f,123.f,0.f};settings::g_movement.m_recorder.play.value=true;
    rec::command_begin(&nearby.cmd);assert(rec::inspect().state==rec::mode::playing);
    assert(rec::inspect().selected->id==marker_a);assert(rec::command_replay(&nearby.cmd));
    assert(systems::g_input.camera_writes==0&&systems::g_input.camera.y==123.f);
    assert(nearby.base.body.viewangles()->y()==45.f); // Silent command yaw, independent visible view.
    reset();assert(rec::select(marker_b));systems::g_prediction.value.networked_origin.x=200.f;
    settings::g_movement.m_recorder.camera.value=true;command camera;camera.cmd.command_number=200;
    rec::request_play();rec::command_begin(&camera.cmd);assert(rec::command_replay(&camera.cmd));
    assert(rec::inspect().selected->id==marker_a&&systems::g_input.camera_writes==1&&systems::g_input.camera.y==45.f);
    reset();assert(rec::select(marker_b));systems::g_prediction.value.networked_origin.x=204.f;
    command outside;outside.cmd.command_number=300;rec::command_begin(&outside.cmd);
    assert(rec::inspect().nearby.id==marker_a&&rec::inspect().nearby.eligible);
    rec::request_play();rec::command_begin(&outside.cmd);assert(rec::inspect().state==rec::mode::playing&&rec::aligning);
    assert(rec::command_replay(&outside.cmd));assert(rec::inspect().cursor==0);
    systems::g_prediction.value.networked_origin.x=200.f;++outside.cmd.command_number;rec::command_begin(&outside.cmd);
    assert(rec::command_replay(&outside.cmd)&&!rec::aligning&&rec::inspect().cursor==1);
    reset();assert(rec::select(marker_b));systems::g_prediction.value.networked_origin.x=200.f;systems::g_prediction.value.networked_velocity.x=20.f;
    rec::request_play();rec::command_begin(&outside.cmd);assert(rec::inspect().state==rec::mode::playing&&rec::aligning);
    // Stable tie-breaking is lexical route identity, with physics eligibility
    // checked before choosing a closer, incompatible starting velocity.
    reset();const auto tied=save_at("Tie marker",201.f);const auto incompatible=save_at("Wrong velocity",200.5f,"de_test",120.f);
    (void)incompatible;assert(rec::select(marker_b));systems::g_prediction.value.networked_origin.x=200.5f;
    rec::request_play();rec::command_begin(&outside.cmd);assert(rec::inspect().state==rec::mode::playing);
    assert(rec::inspect().selected->id==std::min(marker_a,tied));
    // Markers show current-map routes, use the configured key, and cull screens.
    reset();systems::g_prediction.value.networked_origin.x=200.f;rec::command_begin(&outside.cmd);
    settings::g_movement.m_recorder.path.value=false;settings::g_movement.m_recorder.play.bind.key=VK_F10;
    xdraw::draw_list markers;rec::draw_world(markers);
    const auto label_contains=[&](const char* text){return std::any_of(markers.labels.begin(),markers.labels.end(),[&](const auto& s){return s.find(text)!=s.npos;});};
    assert(label_contains("Marker A")&&label_contains("Marker B")&&label_contains("F10")&&!label_contains("Other map marker"));
    systems::g_view.on_screen=false;xdraw::draw_list offscreen;rec::draw_world(offscreen);assert(offscreen.labels.empty()||std::all_of(offscreen.labels.begin(),offscreen.labels.end(),[](const auto& s){return s.find("to play")!=s.npos;}));systems::g_view.on_screen=true;
    const auto evict=[&](const std::string& route_id) {
        wait_catalog();std::scoped_lock lock(rec::mutex);auto next=std::make_shared<rec::catalog_list>(*rec::catalog);
        for(auto& e:*next)if(e.info.id==route_id)e.data.reset();rec::catalog=std::move(next);
    };
    // A cache miss is loaded off the command thread, then revalidated before play.
    reset();assert(rec::select(marker_b));evict(marker_a);systems::g_prediction.value.networked_origin.x=200.f;
    rec::request_play();rec::command_begin(&outside.cmd);assert(rec::inspect().state==rec::mode::idle);
    wait_catalog();rec::command_begin(&outside.cmd);assert(rec::inspect().state==rec::mode::playing&&rec::inspect().selected->id==marker_a);
    // Slow disk completion cannot resurrect a route deleted after cancelling play.
    reset();const auto deleted=save_at("Delete while loading",400.f);assert(rec::select(marker_b));evict(deleted);
    systems::g_prediction.value.networked_origin.x=400.f;pause_file_result=true;file_result_ready=false;release_file_result=false;
    rec::request_play();rec::command_begin(&outside.cmd);
    for(int i=0;i<1000&&!file_result_ready.load();++i)std::this_thread::sleep_for(std::chrono::milliseconds(2));
    assert(file_result_ready.load());rec::request_stop();assert(rec::delete_local(deleted));release_file_result=true;
    wait_catalog();pause_file_result=false;rec::command_begin(&outside.cmd);assert(rec::inspect().state==rec::mode::idle);
    const auto after_delete=rec::inspect();assert(std::none_of(after_delete.library.begin(),after_delete.library.end(),[&](const auto& e){return e.id==deleted;}));
    assert(std::none_of(rec::catalog->begin(),rec::catalog->end(),[&](const auto& e){return e.info.id==deleted;}));
    // Moving away while the payload loads must fail its original start gate.
    reset();assert(rec::select(marker_b));evict(marker_a);systems::g_prediction.value.networked_origin.x=200.f;
    rec::request_play();rec::command_begin(&outside.cmd);wait_catalog();systems::g_prediction.value.networked_origin.x=400.f;
    rec::command_begin(&outside.cmd);assert(rec::inspect().state==rec::mode::idle&&rec::inspect().stage==rec::activity::error);
    // Startup refresh is asynchronous and marker discovery needs no menu selection.
    reset();{
        std::scoped_lock lock(rec::mutex);rec::catalog=std::make_shared<const rec::catalog_list>();rec::catalog_initialized=false;
        rec::view.selected.reset();rec::view.library.clear();++rec::library_revision;
    }
    systems::g_prediction.value.networked_origin.x=200.f;rec::command_begin(&outside.cmd);wait_catalog();rec::command_begin(&outside.cmd);
    assert(!rec::inspect().selected&&rec::inspect().nearby.id==marker_a&&rec::inspect().nearby.eligible);
    std::size_t cached_bytes=0;for(const auto& e:*rec::catalog)if(e.data)cached_bytes+=e.bytes;
    assert(cached_bytes<=rec::cache_budget&&rec::catalog->size()<=rec::catalog_limit);
    // Feedback corresponds to first captured frame, explicit stop and committed file.
    reset();{std::scoped_lock lock(rec::feedback::event_mutex);rec::feedback::events.clear();}
    rec::request_record("Feedback order");command audible;
    {std::scoped_lock lock(rec::feedback::event_mutex);assert(rec::feedback::events.empty());}
    rec::command_begin(&audible.cmd);rec::command_capture(&audible.cmd);
    ++audible.cmd.command_number;rec::command_begin(&audible.cmd);rec::command_capture(&audible.cmd);
    rec::request_stop();wait_save();
    {std::scoped_lock lock(rec::feedback::event_mutex);
        assert((rec::feedback::events==std::vector{rec::feedback::kind::started,rec::feedback::kind::stopped,rec::feedback::kind::saved}));}
    // Native SetupMove ignores analog fields on a nonzero-button step. A
    // seed adjustment must remain its own analog-only step, even at when=0.
    auto button_first=fixture.frames.front();button_first.subticks={{0.f,2,true,0.f,0.f,0.f,0.f,7}};
    button_first.impulses={1.f,0.f,0.f};rec::replay_command adjusted;
    assert(rec::compose_replay(button_first,{}, {.25f,0.f,0.f},adjusted));
    float native_accumulator=.25f;
    for(const auto& step:adjusted.subticks)if(step.button==0)native_accumulator+=step.forward;
    assert(std::fabs(native_accumulator-1.f)<.0001f&&adjusted.subticks.size()==2&&adjusted.subticks[0].button==0);
    // Activation on a mouse bind consumes only that initiating attack edge.
    // A held activation is consumed until release; a new attack cancels normally.
    reset();auto held_route=fixture;held_route.frames.resize(10,held_route.frames.front());
    for(auto& f:held_route.frames)f.position={600.f,0.f,0.f};
    assert(rec::import_route(rec::serialize(held_route),"Held activation"));systems::g_prediction.value.networked_origin.x=600.f;
    settings::g_movement.m_recorder.play.bind.key=VK_LBUTTON;
    command mousebind;rec::command_begin(&mousebind.cmd);
    settings::g_movement.m_recorder.play.value=true;mousebind.cmd.buttons.value=1;
    rec::command_begin(&mousebind.cmd);assert(rec::command_replay(&mousebind.cmd));assert(!(mousebind.cmd.buttons.value&1));
    for(int held=0;held<3;++held) {
        ++mousebind.cmd.command_number;mousebind.cmd.buttons.value=1;rec::command_begin(&mousebind.cmd);
        assert(rec::command_replay(&mousebind.cmd)&&!(mousebind.cmd.buttons.value&1));
    }
    ++mousebind.cmd.command_number;mousebind.cmd.buttons.value=0;settings::g_movement.m_recorder.play.value=false;
    rec::command_begin(&mousebind.cmd);assert(rec::command_replay(&mousebind.cmd));
    ++mousebind.cmd.command_number;mousebind.cmd.buttons.value=1;rec::command_begin(&mousebind.cmd);
    assert(!rec::command_replay(&mousebind.cmd)&&mousebind.cmd.buttons.value&1);
    // Nearby filtering applies to paths and saved starts using the route start.
    reset();settings::g_movement.m_recorder.only_nearby.value=true;
    settings::g_movement.m_recorder.nearby_radius.value=64.f;
    systems::g_prediction.value.networked_origin.x=200.f;rec::command_begin(&outside.cmd);
    xdraw::draw_list filtered;rec::draw_world(filtered);
    assert(std::any_of(filtered.labels.begin(),filtered.labels.end(),[](const auto& x){return x.find("Marker A")!=x.npos;}));
    systems::g_prediction.value.networked_origin.x=10000.f;rec::command_begin(&outside.cmd);
    xdraw::draw_list remote;rec::draw_world(remote);assert(remote.lines==0&&remote.labels.empty());
    // Integrate ACTUAL emitted subticks with grounded friction and acceleration
    // (same equations as slowwalk_control), quantizing input axes to digital.
    // This is a flat-ground model, not an engine/collision integration test.
    unsigned alignment_case=0;
    for(float offset:{1.f,16.f,32.f,64.f,128.f})for(float heading:{0.f,45.f,90.f,179.f})for(bool crouched:{false,true})for(float entry_speed:{0.f,150.f,-250.f,400.f,-400.f}) {
        const float target=10000.f+static_cast<float>(++alignment_case)*1000.f;
        reset();settings::g_movement.m_recorder.start_radius.value=std::max(16.f,offset);auto aligned=fixture;aligned.frames.resize(20,aligned.frames.front());
        for(auto& f:aligned.frames){f.position={target,0.f,0.f};f.velocity={};f.yaw=heading;f.buttons=crouched?4:0;}
        assert(rec::import_route(rec::serialize(aligned),"Alignment integration"));
        auto& state=systems::g_prediction.value;state.networked_origin={target-offset,0.f,0.f};state.networked_velocity={entry_speed,0.f,0.f};
        rec::request_play();bool reached=false;unsigned ticks=0;
        for(;ticks<384;++ticks) {
            command step;step.cmd.command_number=1000+ticks;rec::command_begin(&step.cmd);
            assert(rec::inspect().state==rec::mode::playing);const bool applied=rec::command_replay(&step.cmd);if(!applied)std::cerr<<"alignment abort "<<rec::inspect().status<<" offset="<<offset<<" yaw="<<heading<<" crouch="<<crouched<<" tick="<<ticks<<"\n";assert(applied);
            if(!rec::aligning){reached=true;break;}
            assert(rec::inspect().cursor==0);
            const float speed=std::hypot(state.networked_velocity.x,state.networked_velocity.y);
            const float after=std::max(0.f,speed-std::max(speed,80.f)*5.2f/64.f);
            const float keep=speed>.001f?after/speed:0.f;state.networked_velocity.x*=keep;state.networked_velocity.y*=keep;
            float forward=state.last_movement_impulses.x,left=state.last_movement_impulses.y;
            const float max_speed=crouched?85.f:250.f, yaw=heading*std::numbers::pi_v<float>/180.f;
            const auto accelerate=[&](float dt) {
                const float digital_f=forward>.001f?1.f:forward<-.001f?-1.f:0.f;
                const float digital_l=left>.001f?1.f:left<-.001f?-1.f:0.f;
                float wx=digital_f*std::cos(yaw)-digital_l*std::sin(yaw),wy=digital_f*std::sin(yaw)+digital_l*std::cos(yaw);
                const float magnitude=std::hypot(wx,wy);if(magnitude<=0.f)return;wx/=magnitude;wy/=magnitude;
                const float add=max_speed-(state.networked_velocity.x*wx+state.networked_velocity.y*wy);
                if(add>0.f){const float gain=std::min(add,5.5f*max_speed*dt);state.networked_velocity.x+=wx*gain;state.networked_velocity.y+=wy*gain;}
            };
            float previous=0.f;
            for(int i=0;i<step.base.body.subtick_moves_size();++i) {
                const auto* subtick=step.base.body.mutable_subtick_moves(i);accelerate((subtick->when()-previous)/64.f);
                if(!subtick->button()){forward+=subtick->analog_forward_delta();left+=subtick->analog_left_delta();}previous=subtick->when();
            }
            accelerate((1.f-previous)/64.f);state.last_movement_impulses={forward,left,0.f};
            state.networked_origin.x=std::round((state.networked_origin.x+state.networked_velocity.x/64.f)*4096.f)/4096.f;
            state.networked_origin.y=std::round((state.networked_origin.y+state.networked_velocity.y/64.f)*4096.f)/4096.f;
        }
        if(!reached)std::cerr<<"alignment failed offset="<<offset<<" yaw="<<heading<<" duck="<<crouched<<" dist="<<rec::distance(state.networked_origin,{target,0.f,0.f})<<"\n";
        assert(reached&&ticks<384&&rec::distance(state.networked_origin,{target,0.f,0.f})<=.35f);
    }
    // Exact matching still permits moving/airborne recordings; guidance must
    // identify the real prerequisite rather than a misleading 2-unit failure.
    auto moving_start=fixture;moving_start.frames.front().velocity={36.17f,-87.1f,0.f};moving_start.frames.front().flags=1;
    rec::playback_sample start_sample{moving_start.frames.front().position,{},1,"de_test",1.f/64.f,800.f,true,0.f};
    start_sample.position.x+=10.f;assert(rec::acquisition_gate(moving_start,start_sample,64.f).find("moving")!=std::string::npos);
    start_sample.position=moving_start.frames.front().position;start_sample.velocity=moving_start.frames.front().velocity;
    assert(rec::acquisition_gate(moving_start,start_sample,64.f).empty());
    moving_start.frames.front().flags=0;moving_start.frames.front().velocity.z=111.f;
    assert(rec::acquisition_gate(moving_start,start_sample,64.f).find("airborne")!=std::string::npos);
    start_sample.flags=0;start_sample.velocity=moving_start.frames.front().velocity;
    assert(rec::acquisition_gate(moving_start,start_sample,64.f).empty());
    // XY acquisition and selection agree exactly on the ring boundary, including
    // the allowed height difference, without relying on a menu-selected route.
    reset();settings::g_movement.m_recorder.start_radius.value=64.f;
    auto boundary_route=fixture;for(auto& f:boundary_route.frames){f.position={500000.f,0.f,0.f};f.velocity={};f.flags=1;}
    assert(rec::import_route(rec::serialize(boundary_route),"Acquisition boundary"));const auto boundary_id=rec::inspect().selected->id;
    {std::scoped_lock lock(rec::mutex);rec::view.selected.reset();}
    systems::g_prediction.value.networked_origin={500064.f,0.f,2.f};command boundary;
    rec::command_begin(&boundary.cmd);assert(rec::inspect().nearby.id==boundary_id&&rec::inspect().nearby.eligible);
    rec::request_play();rec::command_begin(&boundary.cmd);assert(rec::inspect().state==rec::mode::playing&&rec::inspect().selected->id==boundary_id);
    // Completion takes precedence over new attacks/menu after the final emitted
    // command. Duplicate callbacks must not complete an unfinished command.
    for(bool menu_after:{false,true}) {
        reset();auto short_route=fixture;short_route.frames.resize(1);short_route.frames.front().position={9000.f,0.f,0.f};
        short_route.frames.front().velocity={};short_route.frames.front().buttons=0;short_route.frames.front().subticks.clear();
        assert(rec::import_route(rec::serialize(short_route),"Completion order"));systems::g_prediction.value.networked_origin.x=9000.f;
        const auto clears=rec::feedback::playback_clears;rec::request_play();command last;last.cmd.command_number=1500;
        rec::command_begin(&last.cmd);assert(rec::feedback::playback_clears==clears+1&&rec::command_replay(&last.cmd));
        assert(rec::command_replay(&last.cmd)&&rec::inspect().state==rec::mode::playing);
        ++last.cmd.command_number;last.cmd.buttons.value=1;rendering::g_menu.open=menu_after;settings::g_movement.m_recorder.play.value=true;rec::command_begin(&last.cmd);
        assert(rec::inspect().state==rec::mode::idle&&rec::inspect().status=="Playback complete");
        assert(!rec::command_replay(&last.cmd));
        {std::scoped_lock lock(rec::feedback::event_mutex);assert(rec::feedback::events.back()==rec::feedback::kind::playback_complete);}
        rendering::g_menu.open=false;last.cmd.buttons.value=0;++last.cmd.command_number;rec::command_begin(&last.cmd);
        assert(rec::inspect().state==rec::mode::idle&&rec::inspect().status=="Playback complete");
        settings::g_movement.m_recorder.play.value=false;++last.cmd.command_number;rec::command_begin(&last.cmd);
        settings::g_movement.m_recorder.play.value=true;++last.cmd.command_number;rec::command_begin(&last.cmd);
        assert(rec::inspect().state==rec::mode::playing);
    }
    // A blocked alignment cannot consume route frames or run indefinitely.
    reset();systems::g_prediction.value.networked_origin.x=184.f;
    rec::request_play();command blocked_align;blocked_align.cmd.command_number=700;
    rec::command_begin(&blocked_align.cmd);assert(rec::aligning&&rec::command_replay(&blocked_align.cmd));
    assert(rec::inspect().cursor==0&&blocked_align.base.body.mutable_subtick_moves(0)->analog_forward_delta()>0.f);
    rec::alignment_ticks=384;++blocked_align.cmd.command_number;rec::command_begin(&blocked_align.cmd);
    assert(!rec::command_replay(&blocked_align.cmd)&&rec::inspect().status.find("timed out")!=std::string::npos);
    // Dedicated cancellation owns playback only. Release its synthetic crouch
    // on the next command, preserve live input and stop all camera writes.
    reset();auto cancel_route=fixture;cancel_route.frames.resize(3,cancel_route.frames.front());
    for(auto& f:cancel_route.frames){f.position={700000.f,0.f,0.f};f.velocity={};f.flags=1;f.buttons=4;f.yaw=60.f;}
    assert(rec::import_route(rec::serialize(cancel_route),"Cancel route"));systems::g_prediction.value.networked_origin.x=700000.f;
    settings::g_movement.m_recorder.camera.value=true;command cancelplay;cancelplay.cmd.command_number=2000;
    rec::request_play();rec::command_begin(&cancelplay.cmd);assert(rec::command_replay(&cancelplay.cmd));
    const auto camera_updates=systems::g_input.camera_writes;const auto generation=rec::play_load_generation;
    rec::request_cancel();assert(rec::inspect().state==rec::mode::idle&&rec::inspect().status=="Movement cancelled");
    assert(rec::pending==rec::action::none&&!rec::aligning&&rec::replay_buttons==0&&rec::activation_buttons==0&&rec::play_load_generation>generation);
    command control;control.cmd.command_number=2001;control.angles.body.set_y(123.f);control.base.body.set_forwardmove(.4f);control.cmd.buttons.value=1ull<<13;
    rec::command_begin(&control.cmd);assert(!rec::command_replay(&control.cmd));
    assert(control.cmd.buttons.value==(1ull<<13)&&control.cmd.buttons.value_changed&4&&rec::release_buttons==0);
    assert(control.angles.body.y()==123.f&&control.base.body.forwardmove()==.4f&&systems::g_input.camera_writes==camera_updates);
    {std::scoped_lock lock(rec::feedback::event_mutex);assert(rec::feedback::events.back()==rec::feedback::kind::notice);}
    // Cancel bind stops alignment, takes one edge, and held input never retriggers.
    reset();systems::g_prediction.value.networked_origin.x=699984.f;rec::request_play();command cancelalign;cancelalign.cmd.command_number=2100;
    rec::command_begin(&cancelalign.cmd);assert(rec::command_replay(&cancelalign.cmd)&&rec::aligning);
    settings::g_movement.m_recorder.cancel.value=true;++cancelalign.cmd.command_number;rec::command_begin(&cancelalign.cmd);
    assert(!rec::aligning&&rec::inspect().state==rec::mode::idle&&rec::inspect().status=="Movement cancelled");
    const auto after_cancel=diag::logs.size();++cancelalign.cmd.command_number;rec::command_begin(&cancelalign.cmd);assert(diag::logs.size()==after_cancel);
    // Idle and active recording are untouched, including a queued Record request.
    reset();const auto idle_status=rec::inspect().status;rec::request_cancel();assert(rec::inspect().status==idle_status);
    rec::request_record("Cancel does not stop recording");rec::request_cancel();assert(rec::pending==rec::action::record);
    command keeprecord;keeprecord.cmd.command_number=2200;rec::command_begin(&keeprecord.cmd);rec::command_capture(&keeprecord.cmd);
    settings::g_movement.m_recorder.cancel.value=true;++keeprecord.cmd.command_number;rec::command_begin(&keeprecord.cmd);rec::command_capture(&keeprecord.cmd);
    rec::request_cancel();assert(rec::inspect().state==rec::mode::recording&&rec::inspect().captured_count==2);
    rec::request_stop();wait_save();assert(rec::inspect().stage==rec::activity::saved);
    // Menu/editor activity cannot fire the bind; explicit UI cancellation still
    // cancels a queued Play without opening a file or starting on menu close.
    reset();rec::request_play();rendering::g_menu.open=true;command editor;rec::command_begin(&editor.cmd);
    settings::g_movement.m_recorder.cancel.value=true;rec::command_begin(&editor.cmd);assert(rec::pending==rec::action::play);
    rec::request_cancel();assert(rec::pending==rec::action::none&&rec::inspect().status=="Movement cancelled");
    rendering::g_menu.open=false;rec::command_begin(&editor.cmd);assert(rec::inspect().state==rec::mode::idle);
    // Explicit Cancel wins if it coincides with the post-final-command completion.
    reset();cancel_route.frames.resize(1);cancel_route.frames.front().position.x=710000.f;assert(rec::import_route(rec::serialize(cancel_route),"Cancel final frame"));
    systems::g_prediction.value.networked_origin.x=710000.f;rec::request_play();command final_cancel;final_cancel.cmd.command_number=2300;
    rec::command_begin(&final_cancel.cmd);assert(rec::command_replay(&final_cancel.cmd)&&rec::inspect().cursor==rec::inspect().selected->frames.size());
    settings::g_movement.m_recorder.cancel.value=true;++final_cancel.cmd.command_number;rec::command_begin(&final_cancel.cmd);
    assert(rec::inspect().state==rec::mode::idle&&rec::inspect().status=="Movement cancelled");
    // Idle history contains the actual finalized commands but causes no audio.
    // Starting Record in the air includes the last grounded approach, including
    // jump/Ctrl edges and fractional pose, without rewriting their commands.
    // The start-ready toast is its own feature; keep this history check silent.
    reset();settings::g_movement.m_recorder.ready_alert.value=false;{std::scoped_lock lock(rec::feedback::event_mutex);rec::feedback::events.clear();}
    command approach;approach.cmd.command_number=3000;approach.cmd.buttons.value=6;approach.cmd.buttons.value_changed=6;
    approach.add(.2f,4,true,0.f,0.f,7);approach.add(.4f,2,true,0.f,0.f,7);
    rec::command_begin(&approach.cmd);mock::duck_amount=.5f;rec::command_capture(&approach.cmd);
    assert(rec::recent.count==1&&rec::recent.at(0).value.duck_amount==0.f);
    command airborne;airborne.cmd.command_number=3001;airborne.cmd.buttons.value=4;
    systems::g_prediction.value.networked_origin={1.f,0.f,2.f};systems::g_prediction.value.networked_velocity={45.f,0.f,200.f};systems::g_prediction.value.flags=0;
    rec::command_begin(&airborne.cmd);rec::command_capture(&airborne.cmd);rec::command_capture(&airborne.cmd);assert(rec::recent.count==2);
    {std::scoped_lock lock(rec::feedback::event_mutex);assert(rec::feedback::events.empty());}
    rec::request_record("Jump with grounded approach");++airborne.cmd.command_number;rec::command_begin(&airborne.cmd);rec::command_capture(&airborne.cmd);
    assert(rec::recording&&rec::recording->frames.size()==3&&rec::recent.count==0);
    assert(rec::recording->frames.front().velocity.x==0.f&&rec::recording->frames.front().flags&1);
    assert(rec::recording->frames.front().buttons==6&&rec::recording->frames.front().changed==6&&rec::recording->frames.front().subticks[0].when==.2f);
    assert(rec::recording->frames[1].duck_amount==.5f&&rec::recording->frames.back().velocity.z==200.f);
    {std::scoped_lock lock(rec::feedback::event_mutex);assert(rec::feedback::events==std::vector{rec::feedback::kind::started});}
    rec::request_stop();wait_save();auto prefixed=rec::inspect().selected;assert(prefixed&&prefixed->frames.size()==3);
    rec::route pose_roundtrip;assert(rec::deserialize(rec::serialize(*prefixed),pose_roundtrip,error)&&pose_roundtrip.frames[1].duck_amount==.5f);
    for(auto invalid:{nlohmann::json(-.5),nlohmann::json(1.01),nlohmann::json(true),nlohmann::json(nullptr),nlohmann::json("0")}) {
        auto document=nlohmann::json::parse(rec::serialize(*prefixed));document["frames"][0]["duck_amount"]=invalid;
        assert(!rec::deserialize(document.dump(),pose_roundtrip,error));
    }
    auto legacy=nlohmann::json::parse(rec::serialize(*prefixed));for(auto& f:legacy["frames"])f.erase("duck_amount");
    assert(rec::deserialize(legacy.dump(),pose_roundtrip,error)&&pose_roundtrip.frames.front().duck_amount==-1.f);
    // Standing initial pose + a Ctrl press in command zero: approach MUST NOT
    // crouch early. The original .25 subtick transition remains in frame zero.
    reset();auto ctrl_route=fixture;ctrl_route.frames.resize(2,ctrl_route.frames.front());
    for(auto& f:ctrl_route.frames){f.position={720000.f,0.f,0.f};f.velocity={};f.flags=1;f.duck_amount=0.f;f.buttons=4;f.changed=4;f.subticks={{.25f,4,true,0.f,0.f,0.f,0.f,7}};}
    assert(rec::import_route(rec::serialize(ctrl_route),"Ctrl in first command"));systems::g_prediction.value.networked_origin.x=719984.f;
    command ctrl;ctrl.cmd.command_number=3100;rec::request_play();rec::command_begin(&ctrl.cmd);assert(rec::command_replay(&ctrl.cmd)&&rec::aligning);
    assert(!(ctrl.cmd.buttons.value&4));for(int i=0;i<ctrl.base.body.subtick_moves_size();++i){auto* step=ctrl.base.body.mutable_subtick_moves(i);assert(!(step->button()&4)||!step->pressed());}
    systems::g_prediction.value.networked_origin.x=720000.f;command ctrl_first;ctrl_first.cmd.command_number=3101;
    rec::command_begin(&ctrl_first.cmd);assert(rec::command_replay(&ctrl_first.cmd)&&!rec::aligning);
    assert((ctrl_first.cmd.buttons.value&4)&&(ctrl_first.cmd.buttons.value_changed&4));
    bool pressed=false;for(int i=0;i<ctrl_first.base.body.subtick_moves_size();++i){auto* step=ctrl_first.base.body.mutable_subtick_moves(i);if(step->button()&4){pressed=step->pressed()&&step->when()==.25f;}}
    assert(pressed);
    // Already crouched start: prepare with one explicit duck edge, wait for native
    // pose to reach its target, and then replay unchanged held-state commands.
    reset();for(auto& f:ctrl_route.frames){f.position.x=730000.f;f.duck_amount=1.f;f.changed=0;f.subticks.clear();}
    assert(rec::import_route(rec::serialize(ctrl_route),"Already crouched start"));systems::g_prediction.value.networked_origin.x=730000.f;
    command crouch_prepare;crouch_prepare.cmd.command_number=3200;crouch_prepare.cmd.buttons.value=4;crouch_prepare.add(.25f,4,true,0.f,0.f,7);rec::request_play();rec::command_begin(&crouch_prepare.cmd);assert(rec::command_replay(&crouch_prepare.cmd)&&rec::aligning);
    assert(crouch_prepare.cmd.buttons.value_changed&4);pressed=false;
    for(int i=0;i<crouch_prepare.base.body.subtick_moves_size();++i){auto* step=crouch_prepare.base.body.mutable_subtick_moves(i);if(step->button()&4)pressed=step->pressed();}assert(pressed);
    mock::duck_amount=.5f;command crouch_hold;crouch_hold.cmd.command_number=3201;rec::command_begin(&crouch_hold.cmd);assert(rec::command_replay(&crouch_hold.cmd)&&rec::aligning&&rec::inspect().cursor==0);
    assert(!(crouch_hold.cmd.buttons.value_changed&4));for(int i=0;i<crouch_hold.base.body.subtick_moves_size();++i)assert(!(crouch_hold.base.body.mutable_subtick_moves(i)->button()&4));
    mock::duck_amount=1.f;command crouched;crouched.cmd.command_number=3202;rec::command_begin(&crouched.cmd);assert(rec::command_replay(&crouched.cmd)&&!rec::aligning&&rec::inspect().cursor==1);
    // A forced uncrouch during preparation must restore an explicitly held
    // physical Ctrl on cancel; mask-only restoration has no native press edge.
    reset();auto standing_again=ctrl_route;for(auto& f:standing_again.frames){f.position.x=740000.f;f.duck_amount=0.f;f.buttons=0;}
    assert(rec::import_route(rec::serialize(standing_again),"Standing preparation"));systems::g_prediction.value.networked_origin.x=740000.f;mock::duck_amount=1.f;
    command forced_stand;forced_stand.cmd.command_number=3300;forced_stand.cmd.buttons.value=4;
    rec::request_play();rec::command_begin(&forced_stand.cmd);assert(rec::command_replay(&forced_stand.cmd)&&rec::aligning);
    assert(!(forced_stand.cmd.buttons.value&4)&&rec::suppressed_physical_duck);
    rec::request_cancel();command restored_ctrl;restored_ctrl.cmd.command_number=3301;restored_ctrl.cmd.buttons.value=4;
    rec::command_begin(&restored_ctrl.cmd);assert(!rec::command_replay(&restored_ctrl.cmd));
    assert((restored_ctrl.cmd.buttons.value&4)&&(restored_ctrl.cmd.buttons.value_changed&4));pressed=false;
    for(int i=0;i<restored_ctrl.base.body.subtick_moves_size();++i){auto* step=restored_ctrl.base.body.mutable_subtick_moves(i);if(step->button()&4)pressed=step->pressed();}assert(pressed);
    // Missing native pose is unknown, never guessed from button/flag bits.
    reset();mock::duck_amount=std::numeric_limits<float>::quiet_NaN();command unknown_pose;rec::command_begin(&unknown_pose.cmd);assert(rec::command_duck_amount==-1.f);
    // Every lifecycle break discards old approaches; no history crosses sessions,
    // menu input, teleports, missing commands, gravity, pawn identity or noclip.
    for(int reason=0;reason<8;++reason) {
        reset();command anchor;anchor.cmd.command_number=4000;rec::command_begin(&anchor.cmd);rec::command_capture(&anchor.cmd);assert(rec::recent.count==1);
        command following;following.cmd.command_number=4001;systems::g_prediction.value.networked_velocity.x=45.f;
        switch(reason){case 0:rec::level_changed("de_other");break;case 1:rec::unavailable();break;case 2:rendering::g_menu.open=true;break;
        case 3:mock::move=8;break;case 4:following.cmd.command_number+=3;break;case 5:systems::g_prediction.value.networked_origin.x=1000.f;break;
        case 6:mock::scale=.5f;break;case 7:systems::g_local.value.pawn=3000;break;}
        rec::command_begin(&following.cmd);rec::command_capture(&following.cmd);
        std::vector<rec::frame> copied;assert(rec::recent.append_approach(copied,rec::sample(),systems::g_local.value.pawn,following.cmd.command_number+1)==0);
    }
    // Sixteen-second cap expires an old anchor. No artificial standing frame is
    // inserted when Record has no usable history: an unreachable moving start is
    // never captured, recording begins at the next grounded rest instead.
    reset();command rolling;rolling.cmd.command_number=5000;rec::command_begin(&rolling.cmd);rec::command_capture(&rolling.cmd);
    systems::g_prediction.value.networked_velocity.x=45.f;
    for(int i=0;i<1025;++i){++rolling.cmd.command_number;rec::command_begin(&rolling.cmd);rec::command_capture(&rolling.cmd);}
    assert(rec::recent.count==1024);rec::request_record("No recent anchor");++rolling.cmd.command_number;rec::command_begin(&rolling.cmd);rec::command_capture(&rolling.cmd);
    assert(rec::recording&&rec::recording->frames.empty()&&rec::inspect().state==rec::mode::recording);
    assert(rec::inspect().status.find("stand still")!=std::string::npos);
    ++rolling.cmd.command_number;rec::command_begin(&rolling.cmd);rec::command_capture(&rolling.cmd);assert(rec::recording->frames.empty());
    systems::g_prediction.value.networked_velocity.x=0.f;++rolling.cmd.command_number;rec::command_begin(&rolling.cmd);rec::command_capture(&rolling.cmd);
    assert(rec::recording->frames.size()==1&&rec::recording->frames.front().velocity.x==0.f&&rec::recording->frames.front().flags&1);
    rec::request_stop();wait_save();
    // A long recording includes its approach within the original 8192-frame cap.
    reset();command long_capture;long_capture.cmd.command_number=6000;rec::command_begin(&long_capture.cmd);rec::command_capture(&long_capture.cmd);
    systems::g_prediction.value.networked_velocity.x=45.f;++long_capture.cmd.command_number;rec::command_begin(&long_capture.cmd);rec::command_capture(&long_capture.cmd);
    rec::request_record("Long with approach");
    for(std::size_t i=0;i<rec::max_frames-2;++i){++long_capture.cmd.command_number;rec::command_begin(&long_capture.cmd);rec::command_capture(&long_capture.cmd);}
    wait_save();assert(rec::inspect().state==rec::mode::idle&&rec::inspect().selected->frames.size()==rec::max_frames);
    assert(rec::inspect().selected->frames.front().velocity.x==0.f&&rec::inspect().selected->frames[1].velocity.x==45.f&&rec::inspect().selected->duration()==128.f);
    // Live-log failures (2026-09-29) must no longer abort a replay: one-tick
    // landing offset, one-tick zero velocity, and ~12 u of open-loop drift.
    {
        rec::route r;r.id="gate";r.name="gate";r.map="de_test";
        r.frames.resize(40);for(auto& f:r.frames){f.position={0.f,0.f,0.f};f.velocity={-154.f,0.f,0.f};f.flags=1;}
        rec::playback_sample s;s.map="de_test";s.alive=true;s.position={0.6f,0.f,0.f};s.velocity={0.f,0.f,0.f};s.flags=1;
        unsigned soft{};assert(rec::replay_gate(r,s,5,soft).empty()&&soft==1);
        s.velocity={-154.f,0.f,0.f};assert(rec::replay_gate(r,s,6,soft).empty()&&soft==0);
        s.flags=0;assert(rec::replay_gate(r,s,7,soft).empty());s.flags=1;
        s.position={11.7f,2.7f,0.f};assert(rec::replay_gate(r,s,8,soft).empty()&&soft==0);
        s.position={80.f,0.f,0.f};assert(rec::replay_gate(r,s,9,soft)=="Playback stopped: route diverged");
        s.position={};s.velocity={};soft=0;std::string last;
        for(std::size_t i=10;i<40&&last.empty();++i)last=rec::replay_gate(r,s,i,soft);
        assert(last=="Playback stopped: velocity diverged"&&soft==rec::replay_soft_limit+1);
        s.map="other";soft=0;assert(!rec::replay_gate(r,s,5,soft).empty());
    }
    std::cout<<"PASS: movement recorder actual adapter, atomic storage, schema, subticks, lifecycle and world controls\n";
}
