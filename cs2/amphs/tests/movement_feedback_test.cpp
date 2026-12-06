#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <optional>
#include <string>
#include <vector>
#include "../project/core/features/movement/movement_events.hpp"
#include "../project/core/features/movement/pixel_surf_feedback.hpp"

constexpr unsigned operator""_hash(const char* text,std::size_t size) {
    unsigned h=2166136261u;for(std::size_t i=0;i<size;++i)h=(h^text[i])*16777619u;return h;
}
#define SCHEMA(type,member) (member)
namespace cstypes {
namespace entity_flags {constexpr int on_ground=1;}
namespace command_buttons {constexpr int in_jump=2;}
namespace move_type {constexpr int ladder=9,noclip=8;}
}
namespace diag {enum class level{info};inline int events{};template<class... T>void writef(level,const char*,T...){++events;}}

namespace settings {
struct flag { bool value{}; };
struct output {
    flag enabled{},chat{true},sound{},visual{},hide_screen{};
    int sound_type{};
    struct {float value{25};} volume;
    struct {std::string value;} custom_sound;
};
struct {
    flag pixel_surf{true},texture_bug{};
    struct {
        output pixel,edge,jump;
        bool any_enabled() const {return pixel.enabled.value||edge.enabled.value||jump.enabled.value;}
    } m_events;
} g_movement;
// HUD movement indicators also drive the tracker (impacts.cpp); off by default.
struct {struct {struct {flag enabled{};} m_move_indicators;} m_hud;} g_misc;
}
namespace systems {
struct input {struct usercmd {std::intptr_t command_number{1};struct {int value{};} buttons;};};
struct {
    struct {struct {float x{},y{},z{};} networked_origin,networked_velocity;int flags{};} state;
    const auto& pre()const{return state;}
} g_prediction;
struct {
    struct {std::uintptr_t pawn{1};bool is_alive{true};int team{3};} local;
    auto get() const {return local;}
    bool is_in_cinematic() const {return false;}
} g_local;
}
namespace addresses::globals {inline constexpr std::uintptr_t global_vars=1;}
namespace memory {
inline int health=100;inline std::uint8_t move_type{};inline float gravity_scale=1.f;
template<class T> std::optional<T> safe_read(std::uintptr_t at) {
    if constexpr(std::is_same_v<T,int>)return health;
    if constexpr(std::is_same_v<T,std::uint8_t>)return move_type;
    if constexpr(std::is_same_v<T,float>) {
        if(at==systems::g_local.local.pawn+"m_flGravityScale"_hash)return gravity_scale;
    }
    return static_cast<T>(10);
}
}
struct {float value=800.f;template<class T>T get()const{return static_cast<T>(value);}} gravity_var;
#define CONVAR(name) (&gravity_var)
// 2026-10-31: production = wall strafe texture bug (pixel events stay on with
// the key); the gate below still checks the old in-surf texture mode.
namespace features { inline constexpr bool k_texture_bug_wall_strafe=false; }
namespace features::movement {
struct assist {bool active{};bool active_this_tick()const{return active;}bool contact_confirmed()const{return false;}};
inline assist g_pixel_surf,g_edgebug,g_jumpbug;
}
namespace features::misc {
namespace detail {
std::vector<std::string> chat;
void chat_print_vixy(const char* message) {chat.emplace_back(message);}
}
struct impacts {
    std::mutex m_mtx;
    std::vector<features::movement::detail::movement_event> m_movement_events;
    std::array<int,3> visual_triggers{};
    void trigger_movement_visual(int slot) {++visual_triggers[slot];}
    std::array<std::atomic<long long>,3> m_indicator_ms{};
    std::atomic<bool> m_indicator_pixel_active{};
    struct movement_indicator_state { float since_pixel{-1.f}, since_edge{-1.f}, since_jump{-1.f}; bool pixel_active{}; };
    movement_indicator_state movement_indicators() const;
    features::movement::detail::movement_event_tracker m_movement_tracker;
    features::movement::detail::pixel_feedback_observer m_pixel_feedback;
    int sounds{};
    void play_sound(int,float,const std::string&) {++sounds;}
    // Screen feed (render_movement_feed): "edge bug - 401 u/s".
    std::vector<std::string> feed;
    void push_movement_feed(const char* text) {feed.emplace_back(text);}
    void flush_movement_events();
    void on_movement_command(systems::input::usercmd*);
};
#include "movement_feedback_body.inc"
}

int main() {
    _set_error_mode(_OUT_TO_STDERR);_set_abort_behavior(0,_WRITE_ABORT_MSG|_CALL_REPORTFAULT);
    using kind=features::movement::detail::movement_event_kind;
    features::misc::impacts feedback;
    auto& output=settings::g_movement.m_events.pixel;
    output.enabled.value=output.sound.value=output.visual.value=true;
    // Actual production dispatch: enabling Pixel alone is sufficient. Start
    // is visible immediately; duration appears on end without a second sound.
    feedback.m_movement_events.push_back({kind::pixel_start,0,1,212.4f});
    feedback.flush_movement_events();
    assert(features::misc::detail::chat.size()==1);
    assert(features::misc::detail::chat[0]=="pixelsurf | 212 u/s");
    assert(feedback.feed.size()==1 && feedback.feed[0]=="pixel surf - 212 u/s");
    assert(feedback.sounds==1 && feedback.visual_triggers[0]==1);
    feedback.m_movement_events.push_back({kind::pixel_end,1.25f});
    feedback.flush_movement_events();
    assert(features::misc::detail::chat.size()==2);
    assert(features::misc::detail::chat[1]=="Pixel Surf ended | 1.25s" && feedback.sounds==1);
    assert(feedback.feed.size()==1);   // the end is chat only
    output.enabled.value=false;settings::g_movement.m_events.edge.enabled.value=true;
    feedback.m_movement_events.push_back({kind::pixel_start,0});
    feedback.flush_movement_events();
    assert(features::misc::detail::chat.size()==2 && feedback.sounds==1);
    feedback.m_movement_events.push_back({kind::edge_bug,0,0,401.4f});
    feedback.flush_movement_events();
    assert(features::misc::detail::chat.back()=="Edge Bug | 401 u/s");
    assert(feedback.feed.back()=="edge bug - 401 u/s");
    settings::g_movement.m_events.edge.hide_screen.value=true;
    feedback.m_movement_events.push_back({kind::edge_bug,0,0,300.f});
    feedback.flush_movement_events();
    assert(feedback.feed.size()==2 && features::misc::detail::chat.back()=="Edge Bug | 300 u/s");
    settings::g_movement.m_events.edge.hide_screen.value=false;
    // Production collection -> observer -> tracker -> dispatch. The controller
    // never confirms a matching face, like the runtime capture (observed=0).
    feedback.m_movement_tracker.reset();feedback.m_pixel_feedback.reset();
    features::misc::detail::chat.clear();feedback.sounds=0;diag::events=0;
    output.enabled.value=true;settings::g_movement.m_events.edge.enabled.value=false;
    features::movement::g_pixel_surf.active=true;
    systems::input::usercmd cmd;
    auto& state=systems::g_prediction.state;
    state.networked_origin={-263.9843f,-455.1213f,-112.9375f};
    state.networked_velocity={-.0156f,-111.5782f,-6.2031f};
    for(int tick=1;tick<=67;++tick) {
        cmd.command_number=tick;state.networked_origin.y-=1.7f;
        // A one-command alignment/probe gap during a sustained hold must not
        // duplicate start or sound. No movement buttons are changed by logging.
        features::movement::g_pixel_surf.active=tick!=20;
        feedback.on_movement_command(&cmd);feedback.on_movement_command(&cmd);
        feedback.flush_movement_events();
        assert(cmd.buttons.value==0 && cmd.command_number==tick);
        assert(features::misc::detail::chat.size()==(tick<4?0u:1u));
    }
    assert(feedback.sounds==1 && diag::events==1);
    state.flags=1;cmd.command_number=68;feedback.on_movement_command(&cmd);feedback.flush_movement_events();
    assert(features::misc::detail::chat.size()==2);
    assert(features::misc::detail::chat.back()=="Pixel Surf ended | 1.00s");
    assert(feedback.sounds==1 && diag::events==2);
    // Real observer eligibility gates: mode, individual toggle, movement type,
    // ground, health, gravity and disabled feature must not announce a surf.
    for(int gate=0;gate<8;++gate) {
        feedback.on_movement_command(nullptr);features::misc::detail::chat.clear();
        settings::g_movement.pixel_surf.value=gate!=0;
        settings::g_movement.texture_bug.value=gate==1;
        output.enabled.value=gate!=2;
        memory::move_type=gate==3?cstypes::move_type::noclip:gate==4?cstypes::move_type::ladder:0;
        state.flags=gate==5?1:0;memory::health=gate==6?0:100;memory::gravity_scale=gate==7?0.f:1.f;
        for(int tick=1;tick<=12;++tick) {
            cmd.command_number=tick;feedback.on_movement_command(&cmd);feedback.flush_movement_events();
        }
        assert(features::misc::detail::chat.empty());
    }
    std::cout<<"PASS: production event dispatch, immediate Pixel Surf chat, end duration, one sound and independent toggles\n";
}
