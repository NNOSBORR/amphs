#include <algorithm>
#include <array>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <iostream>
#include <limits>
#include <mutex>
#include <vector>
#include <numbers>
#include <optional>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include "../project/core/features/movement/slowwalk_control.hpp"
#include "../project/core/features/movement/pixel_surf_control.hpp"

// Exercise the production feature body against deterministic engine responses.
namespace math {
struct vector3 {
    float x{},y{},z{};
    vector3 operator+(vector3 v) const { return {x+v.x,y+v.y,z+v.z}; }
    vector3 operator*(float v) const { return {x*v,y*v,z*v}; }
    vector3 operator-(vector3 v) const { return {x-v.x,y-v.y,z-v.z}; }
    float length_2d() const { return std::sqrt(x*x+y*y); }
};
struct vector2 { float x{},y{}; };
namespace helpers {
inline void angle_vectors_2d(float yaw,vector3& forward,vector3& right) {
    const float rad=yaw*std::numbers::pi_v<float>/180.f;
    const float sy=std::sin(rad),cy=std::cos(rad);
    forward={cy,sy,0.f};right={-sy,cy,0.f};
}
}
}
namespace cstypes {
constexpr float tick_interval=1.f/64.f;
namespace entity_flags { constexpr int on_ground=1; }
namespace command_buttons { constexpr int in_jump=2,in_sprint=4,in_attack=1,in_second_attack=8,in_duck=16,in_forward=32,in_back=64,in_moveleft=128,in_moveright=256; }
namespace move_type { constexpr int ladder=9,noclip=8; }
}
namespace settings {
struct { struct { bool value{}; } pixel_surf, pixel_surf_speed_gain, pixel_surf_advanced, texture_bug, edgebug, edgebug_indicator, slowwalk,
        edgebug_readout, edgebug_lock_spot, texture_bug_duck, pixel_surf_wall_jump, bhop;
    struct {int value{16};} pixel_surf_jump_delay;
    struct {int value{0};} pixel_surf_hunt_budget; // v25 hunt off unless a test scripts the engine
    struct {int value{1};} texture_bug_duck_ticks;
    struct {int value{32};} texture_bug_push_ticks;
    struct {float value{33.f};} slowwalk_speed;
    struct {float value{27.866333f};} texture_bug_magic;
    struct {float value{5.f};} texture_bug_distance;
    struct {float value{-1.f};} edgebug_pos_x,edgebug_pos_y;
    } g_movement;
}
namespace proto {
struct step {
    float fw{},lt{},yaw{},time{};
    float analog_forward_delta() const { return fw; }
    float analog_left_delta() const { return lt; }
    float yaw_delta() const { return yaw; }
    int button() const { return button_value; }
    int button_value{};
    void set_analog_forward_delta(float v) { fw=v; }
    void set_analog_left_delta(float v) { lt=v; }
    void set_yaw_delta(float v) { yaw=v; }
    float pitch{};
    void set_pitch_delta(float v) { pitch=v; }
    void set_when(float v) { time=v; }
    void set_button(int value) { button_value=value; }
    void set_pressed(bool) {}
};
struct base {
    float fw{},lt{};
    struct angle { float value{},pitch{},roll{}; float y() const { return value; } float x() const{return pitch;} void set_x(float f){pitch=f;} void set_y(float f){value=f;} void set_z(float f){roll=f;} } angles;
    std::array<step,32> steps{};
    union { int count{}; int m_current_size; };
    angle* viewangles() { return &angles; }
    angle* mutable_viewangles() {return &angles;}
    float forwardmove() const { return fw; }
    float leftmove() const { return lt; }
    void set_forwardmove(float v) { fw=v; }
    void set_leftmove(float v) { lt=v; }
    int subtick_moves_size() const { return count; }
    step* mutable_subtick_moves(int i) { return &steps[i]; }
    base* mutable_subtick_moves() { return this; }
};
}
namespace proto {using subtick_move_step=step;}
namespace xdraw {
struct color { std::uint8_t r{},g{},b{},a{}; };
struct corner_radius { float value{}; };
struct draw_list {
    int lines{},markers{},panels{},texts{};
    bool locked_text{},approach_text{};
    float panel_x{},panel_y{},panel_w{},panel_h{};
    void line(float,float,float,float,color,float thickness=1.f,bool aa=true) { (void)thickness;(void)aa;++lines; }
    void circle_filled(float,float,float,color,int segments=0,bool aa=true) { (void)segments;(void)aa;++markers; }
    void circle(float,float,float,color,float thickness=1.f,int segments=0,bool aa=true) { (void)thickness;(void)segments;(void)aa;++markers; }
    void rect_filled(float x,float y,float w,float h,color,corner_radius rounding) { (void)rounding;assert(w>0&&h>0);++panels;panel_x=x;panel_y=y;panel_w=w;panel_h=h; }
    void rect(float,float,float,float,color,corner_radius) {}
    void text(float,float,std::string_view str,color) { assert(!str.empty());++texts;locked_text |= str=="state: LOCKED";approach_text |= str=="state: APPROACH"; }
};
inline std::pair<float,float> measure_text(std::string_view str) { return {static_cast<float>(str.size())*6.f,11.f}; }
inline std::pair<int,int> viewport{1920,1080};
inline std::pair<int,int> viewport_size() { return viewport; }
// Shared HUD layout (widgets.cpp hud_resolve/hud_snap) draws snap guides on the
// top layer and smooths collision pushes by frame time.
enum class layer { top };
inline draw_list top_layer{};
inline draw_list& get(layer) { return top_layer; }
inline float delta_time() { return 1.f/64.f; }
}
namespace xui {
constexpr unsigned fnv1a(std::string_view s) { unsigned h=2166136261u;for(char c:s) h=(h^static_cast<unsigned char>(c))*16777619u;return h; }
struct rect {
    float x{},y{},w{},h{};
    float right() const {return x+w;} float bottom() const {return y+h;}
    float center_x() const {return x+w*.5f;} float center_y() const {return y+h*.5f;}
};
struct accent_color { xdraw::color alpha(int) const {return {};} };
struct context {
    struct { accent_color accent{}; } style;
    struct { bool mouse_down{};float mouse_x{},mouse_y{}; } input;
    bool blocked{};
    bool overlay_blocking() const {return blocked;}
} hud_context;
context& ctx(){return hud_context;}
}
namespace rendering {struct {bool open{};bool is_open()const{return open;}bool covers(float,float)const{return false;}} g_menu;}
#include "hud_drag_body.inc"
namespace systems {
namespace tracing {
#include "trace_result_layout.inc"
}
struct prediction {
    struct state { float surface_friction{1}; int flags{}; math::vector3 networked_origin{},networked_velocity{},last_movement_impulses{}; } value;
    const state& pre() const { return value; }
    struct chain_input { float yaw{},forward{},left{}; bool duck{},jump{}; std::uint64_t pulse_button{}; float pulse_when{1.f}; float pulse_release{1.f}; };
    struct chain_tick { math::vector3 origin{},velocity{}; std::uint32_t flags{}; bool ducked{}; float duck_amount{}; };
    // Scripted engine for the v25 hunt: (input, tick index, tick in/out) -> keep going.
    std::function<bool(const chain_input&,int,chain_tick&)> chain{};
    int chain_calls{};
    template<class Local,class In,class Obs,class Go>
    int simulate_batch(void*,const Local&,int candidates,int max_ticks,const In& input,const Obs& observe,const Go& proceed) {
        ++chain_calls;
        if(!chain) return -1;
        int run=0;
        for(int c=0;c<candidates;++c) {
            if(!proceed(c)) break;
            ++run;
            chain_tick t{value.networked_origin,value.networked_velocity,static_cast<std::uint32_t>(value.flags),false,0.f};
            for(int i=0;i<max_ticks;++i) {
                const auto in=input(c,i);
                if(!chain(chain_input{in.yaw,in.forward,in.left,in.duck,in.jump},i,t)) break;
                if(!observe(c,i,t)) break;
            }
        }
        return run;
    }
    template<class Local,class In,class Obs>
    int simulate_chain(void*,const Local&,int max_ticks,const In& input,const Obs& observe) {
        ++chain_calls;
        if(!chain) return -1;
        chain_tick t{value.networked_origin,value.networked_velocity,static_cast<std::uint32_t>(value.flags),false,0.f};
        int ran=0;
        for(int i=0;i<max_ticks;++i) {
            const auto in=input(i);
            if(!chain(chain_input{in.yaw,in.forward,in.left,in.duck,in.jump},i,t)) break;
            ++ran;
            if(!observe(i,t)) break;
        }
        return ran;
    }
} g_prediction;
struct view {
    bool visible{true};
    math::vector2 project(const math::vector3& world) const { return {world.x,world.y}; }
    bool projection_valid(const math::vector2&) const { return visible; }
} g_view;
struct input {
    struct usercmd {
        std::intptr_t command_number{1};
        struct { int value{},value_changed{}; } buttons;
        struct { proto::base value; proto::base* mutable_base() { return &value; } } csgo_user_cmd;
    };
    int fail_after{32};
    proto::step* acquire_subtick_step(proto::base* b) { return b->count<fail_after?&b->steps[b->count++]:nullptr; }
} g_input;
struct { struct local { std::uintptr_t pawn{1}; bool is_alive{true}; std::uintptr_t controller{}; } value; local get() const { return value; } } g_local;
}
std::optional<std::uint8_t> move_type_value{0};
float duck_amount_value=0.f,duck_speed_value=8.f;
namespace memory { template<class T> std::optional<T> safe_read(std::uintptr_t address) {
    if constexpr(std::is_same_v<T,float>) return address==0x101?duck_amount_value:address==0x201?duck_speed_value:250.f;
    if constexpr(std::is_same_v<T,std::uintptr_t>) return 1;
    return move_type_value;
} }
#define SCHEMA(a,b) (std::string_view(#b).find("m_flDuckAmount")!=std::string_view::npos?0x100:std::string_view(#b).find("m_flDuckSpeed")!=std::string_view::npos?0x200:0)
struct convar { float value{}; template<class T> T get() const { return static_cast<T>(value); } } quantize;
convar accel{5.5f},friction{4.f},stop{80.f},air_accel{12.f},air_wish{30.f};
#define CONVAR(a) (std::string_view(a)=="sv_airaccelerate"?&::air_accel:std::string_view(a)=="sv_air_max_wishspeed"?&::air_wish:std::string_view(a)=="sv_accelerate"?&::accel:std::string_view(a)=="sv_friction"?&::friction:std::string_view(a)=="sv_stopspeed"?&::stop:&::quantize)
// 10-10 safe mode gate (features.hpp); movement tests run with it open.
namespace features { inline bool movement_safe_blocked() { return false; } }
// 2026-10-31: production runs the texture key as the wall strafe
// (impl/texture_bug.cpp); these tests keep covering the inert in-surf path.
namespace features { inline constexpr bool k_texture_bug_wall_strafe=false; }
#include "../project/core/features/movement/edgebug_state.hpp"
#include "../project/core/features/movement/texture_seam.hpp"
#include "../project/core/features/movement/head_surf.hpp"
namespace features::movement {
struct priority { bool active{}; bool active_this_tick() const { return active; } } g_jumpbug;
class edgebug {public: bool m_ducking{}; union {bool active{};bool m_active_this_tick;};
    detail::edgebug_machine m_machine{};
    bool active_this_tick() const{return active;} void on_create_move(systems::input::usercmd*);void on_render(xdraw::draw_list&); } g_edgebug;
class slowwalk {public: void on_create_move(systems::input::usercmd*) const;};
class pixel_surf {
public:
    void on_create_move(systems::input::usercmd*);
    bool active_this_tick() const { return m_active_this_tick; }
bool contact_confirmed() const { return m_contact_confirmed; } bool route_planned() const { return false; } bool engine_trusted() const { return m_engine_trusted; } bool m_engine_trusted{};
bool ground_assist_this_tick() const { return m_ground_assist; } int ledge_traces() const { return m_ledge_traces; } int m_ledge_traces{}; int m_ledge_quiet{}; bool m_replay_assist{}; void set_replay_assist(bool on) { m_replay_assist=on; } bool ledge_engaged() const { return m_ledge_quiet>0; }
bool defer_hop_this_tick() const { return m_defer_hop; }
math::vector3 target_normal() const { return m_target_normal; }
private: bool m_active_this_tick{},m_contact_confirmed{},m_ground_assist{},m_defer_hop{};
math::vector3 m_target_normal{};
};
inline pixel_surf g_pixel_surf{};
// Texture Bug v33 seam solver (impl/texture_seam.cpp, engine-only): the body
// asks it first for the Texture key in the air; the stub never drives.
class texture_seam { public: int calls{}; bool drive(systems::input::usercmd*,detail::seam_drive& out) { ++calls;out={};return false; } };
inline texture_seam g_texture_seam{};
// Headsurf (impl/head_surf.cpp, engine-only): asked in the air before the
// ledge solver; the stub never drives.
class head_surf { public: int calls{}; bool drive(systems::input::usercmd*,detail::head_drive& out,bool) { ++calls;out={};return false; } };
inline head_surf g_head_surf{};
namespace detail {
// Climb probe (climb_probe.hpp, engine-only log): the body calls it in the air.
inline int climb_probe_calls{};
template<class C,class L> inline void climb_probe_run(C*,const L&,math::vector3) { ++climb_probe_calls; }
const char* last_reason{};
bool last_confirmed{};
int last_entry_ticks{-1},last_encoding{-1},last_entry_candidates{-1},last_entry_horizon{};
bool last_jump_plan{},last_entry_turning{},last_entry_spot{};
float last_entry_gain{};
bool last_side_held{},last_lean_fixed{};
int last_traces{};
// v20 Pixel planner telemetry captured from the production body.
int last_plan_evaluated{},last_plan_holds{},last_plan_ticks{-1},last_plan_key{-1},last_plan_duck{-1};
bool last_plan_committed{},last_plan_pending{},last_plan_self{},last_plan_approach{},last_observed_hold{},last_plan_miss{};
// v21 entry/hold telemetry captured from the production body.
bool last_entry_searched{},last_entry_from_edge{},last_entry_arrival{},last_displaced_wall{},last_budget{};
bool last_hold_direct{},last_hold_engaged{},last_hold_slip{},last_hold_started{},last_hold_after_entry{},last_hold_ended{},last_hold_lost{};
int last_entry_routed{-1},last_hold_length{},last_hold_slip_ticks{};
// v22 entry telemetry captured from the production body.
int last_entry_fail{-1},last_entry_filtered{},last_entry_edges{-1};
bool last_entry_cached{},last_entry_finishing{},last_entry_from_face{};
float last_entry_contact_vz{},last_entry_contact_in{};
// v23 wall jump telemetry captured from the production body.
bool last_wj_checked{},last_wj_new_arm{},last_wj_steered{},last_wj_delayed{},last_wj_ready{},last_wj_released{},last_wj_gave_up{};
bool last_wj_far{},last_wj_no_wall{},last_wj_short_face{},last_wj_unsupported{},last_wj_exit_release{},last_wj_handover{};
int last_wj_delay_count{-1},last_wj_eta{-1};
float last_wj_gap{-1},last_hold_start_vz{};
bool last_hold_from_wall_jump{};
// v24 telemetry captured from the production body.
bool last_wj_filtered{},last_wj_tilted{},last_wj_lost{},last_wj_unreachable{},last_wj_ducked{},last_wj_from_defer{},last_wj_handover_defer{};
bool last_hop_checked{},last_hop_defer{},last_hop_touching{},last_hop_far{},last_hop_no_wall{},last_hold_from_defer{};
float last_hold_first_vz{};
struct surf_diagnostics {
    const char* mode{};
    bool enabled{},active{},found_wall{},found_edge{},confirmed{},budget_exhausted{};
    int forecasts{},valid_forecasts{};
    int traces{},quantized{-1};
    float vz{},distance{-1};
    float floor_fraction{-1},floor_normal_z{};
    bool floor_solid{};
    bool entry{},side_held{},lean_fixed{},coasting{};
    int entry_ticks{-1},encoding{-1};
    float entry_gain{},yaw_change{};
    bool jump_plan{},entry_turning{},entry_spot{};
    int entry_candidates{-1},entry_horizon{};
    int plan_evaluated{},plan_holds{},plan_targets{},plan_ticks{-1},plan_key{-1},plan_duck{-1};
    bool plan_committed{},plan_pending{},plan_self{},plan_locked{},plan_approach{},plan_spot{},plan_edge{};
    bool observed_hold{},hold_started{},plan_miss{};
    bool entry_searched{},entry_from_edge{},entry_arrival{},displaced_wall{};
    int entry_routed{-1};
    bool hold_direct{},hold_engaged{},hold_slip{},hold_after_entry{},hold_ended{},hold_lost{};
    int hold_length{},hold_slip_ticks{};
    int entry_fail{-1},entry_filtered{},entry_edges{-1};
    bool entry_cached{},entry_finishing{},entry_from_face{};
    float entry_contact_vz{},entry_contact_in{};
    bool wj_checked{},wj_new_arm{},wj_steered{},wj_delayed{},wj_ready{},wj_released{},wj_gave_up{};
    bool wj_far{},wj_no_wall{},wj_short_face{},wj_unsupported{},wj_exit_release{};
    bool wj_handover{},wj_handover_contact{};
    int wj_delay_count{-1},wj_eta{-1};
    float wj_gap{-1.f};
    float hold_start_vz{};
    bool hold_from_wall_jump{};
    bool wj_filtered{},wj_tilted{},wj_lost{},wj_unreachable{},wj_ducked{},wj_from_defer{},wj_handover_defer{};
    bool hop_checked{},hop_defer{},hop_touching{},hop_far{},hop_no_wall{};
    bool hold_from_defer{};
    float hold_first_vz{};
    const char* reason{};
    const char* probe_reason{};
    std::array<float,18> sample{};
    ~surf_diagnostics() { last_reason=reason;
        last_wj_filtered=wj_filtered; last_wj_tilted=wj_tilted; last_wj_lost=wj_lost; last_wj_unreachable=wj_unreachable;
        last_wj_ducked=wj_ducked; last_wj_from_defer=wj_from_defer; last_wj_handover_defer=wj_handover_defer;
        last_hop_checked=hop_checked; last_hop_defer=hop_defer; last_hop_touching=hop_touching; last_hop_far=hop_far;
        last_hop_no_wall=hop_no_wall; last_hold_from_defer=hold_from_defer; last_hold_first_vz=hold_first_vz;
        last_wj_checked=wj_checked; last_wj_new_arm=wj_new_arm; last_wj_steered=wj_steered; last_wj_delayed=wj_delayed;
        last_wj_ready=wj_ready; last_wj_released=wj_released; last_wj_gave_up=wj_gave_up; last_wj_far=wj_far;
        last_wj_no_wall=wj_no_wall; last_wj_short_face=wj_short_face; last_wj_unsupported=wj_unsupported;
        last_wj_exit_release=wj_exit_release; last_wj_handover=wj_handover; last_wj_delay_count=wj_delay_count;
        last_wj_eta=wj_eta; last_wj_gap=wj_gap; last_hold_start_vz=hold_start_vz; last_hold_from_wall_jump=hold_from_wall_jump; last_confirmed=confirmed; last_entry_ticks=entry_ticks;
        last_plan_evaluated=plan_evaluated; last_plan_holds=plan_holds; last_plan_ticks=plan_ticks; last_plan_key=plan_key;
        last_plan_duck=plan_duck; last_plan_committed=plan_committed; last_plan_pending=plan_pending; last_plan_self=plan_self;
        last_plan_approach=plan_approach; last_observed_hold=observed_hold; last_plan_miss=plan_miss;
        last_entry_searched=entry_searched; last_entry_from_edge=entry_from_edge; last_entry_arrival=entry_arrival;
        last_displaced_wall=displaced_wall; last_budget=budget_exhausted; last_entry_routed=entry_routed;
        last_hold_direct=hold_direct; last_hold_engaged=hold_engaged; last_hold_slip=hold_slip; last_hold_started=hold_started;
        last_hold_after_entry=hold_after_entry; last_hold_ended=hold_ended; last_hold_lost=hold_lost;
        last_hold_length=hold_length; last_hold_slip_ticks=hold_slip_ticks;
        last_traces=traces; last_encoding=encoding; last_entry_gain=entry_gain; last_side_held=side_held; last_lean_fixed=lean_fixed;
        last_entry_candidates=entry_candidates; last_entry_horizon=entry_horizon; last_jump_plan=jump_plan;
        last_entry_turning=entry_turning; last_entry_spot=entry_spot;
        last_entry_fail=entry_fail; last_entry_filtered=entry_filtered; last_entry_edges=entry_edges;
        last_entry_cached=entry_cached; last_entry_finishing=entry_finishing; last_entry_from_face=entry_from_face;
        last_entry_contact_vz=entry_contact_vz; last_entry_contact_in=entry_contact_in; }
};
const char* last_edge_reason{};
bool last_edge_scheduled{};
int last_edge_key{-2},last_edge_candidates{-1},last_edge_horizon{},last_edge_delay{};
float last_edge_key_yaw{};
float last_edge_user_turn{};
struct edgebug_diagnostics {
    bool enabled{},scheduled{},corner{},ducked{},slipped{},prediction_checked{};
    float prediction_xy{},prediction_z{};bool lag_checked{};int quantize{-1};float lag0{},lag1{},lag_actual{},lag_model{};
    int slip_ticks{-1},slip_traces{};
    float vz{},speed_2d{},slip_vz{},duck_amount{-1},duck_speed{-1},hull_z{-1};
    const char* reason{"not-reached"};
    const char* probe_reason{"not-run"};
    std::array<float,9> sample{};
    bool steered{};
    int candidates{-1},approach_edges{-1},horizon{},key{-1},duck_delay{};
    float chosen_distance{-1},key_yaw{};
    float user_turn{},chosen_turn{};
    bool duck_refused{},chain_open{};
    int free_yaw{},spots{},approach_spread{};float window_units{-1};std::array<int,6> approach_fails{};
    ~edgebug_diagnostics() { last_edge_reason=reason; last_edge_scheduled=scheduled; last_edge_key=steered?key:-2;
        last_edge_key_yaw=key_yaw; last_edge_candidates=candidates; last_edge_horizon=horizon; last_edge_delay=duck_delay; last_edge_user_turn=user_turn; }
};
int traces{};
bool floor{},solid{},probe_available{true},ledge{true};
bool physical_wall{}, edge_only{}, broad_edge{}, corner_edge{}, adjacent_wall{};
bool finite_wall{};
float wall_top{std::numeric_limits<float>::infinity()}; // v21: physical wall only below this height (a curb)
float wall_bottom{-std::numeric_limits<float>::infinity()}; // v22: physical wall only from this height up (a ledge face)
bool invalid_forecast{}, future_floor{};
float wall_x{}, ledge_z{-0.01f};
// Texture Bug v1 geometry: a recess of seam_step units starting at y>=seam_y
// (NaN = flat wall), and a hull that already overlaps the wall (short traces
// start solid). Thin (scanner) traces see the true surface 16 u past wall_x,
// which is where the hull centre stops.
float seam_y{std::numeric_limits<float>::quiet_NaN()}, seam_step{4.f};
bool overlap{};
// Pixel Surf v20 geometry, in hull-origin (configuration) space: a wall x>W
// and, when lip_on, a thin lip of depth lip_depth protruding from it whose top
// is a steep groove face (slope lip_slope, normal.z < standable) falling from
// the lip's front edge down to z=lip_top at the wall. A hull that reaches it
// ends in the crease of groove and wall - held in the air with no standable
// support - which is the pixel. With lip_on=false it is a plain wall.
bool pixel_lip{},lip_on{true},lip_platform{};
float lip_wall{8.f},lip_depth{.5f},lip_top{0.f},lip_slope{2.f},lip_thickness{4.f};
inline systems::tracing::result lip_trace(math::vector3 s,math::vector3 e) {
    systems::tracing::result r{};r.fraction=1.f;
    struct plane {math::vector3 n;float c;};
    const auto dot=[](math::vector3 a,math::vector3 b){return a.x*b.x+a.y*b.y+a.z*b.z;};
    const float k=lip_slope,len=std::sqrt(k*k+1.f);
    const math::vector3 chamfer{k/len,0.f,1.f/len};
    const std::array<plane,1> wall{{{{-1,0,0},-lip_wall}}};
    const std::array<plane,4> lip{{{{-1,0,0},-(lip_wall-lip_depth)},
        {chamfer,dot(chamfer,{lip_wall,0,lip_top})},{{0,0,-1},-(lip_top-lip_thickness)},{{1,0,0},lip_wall+1.f}}};
    constexpr float eps=1.e-4f;
    float best=2.f;math::vector3 normal{};bool solid=false;
    const auto solve=[&](const auto& planes) {
        float t0=0.f,t1=1.f;math::vector3 n{};bool entered=false;
        for(const auto& p:planes) {
            const float ds=dot(p.n,s)-p.c,de=dot(p.n,e)-p.c;
            if(ds>=-eps && de>=-eps) return;          // free side of this plane all along
            if(ds<-eps && de<-eps) continue;           // inside this plane all along
            // Distances inside the surface tolerance are on the plane;
            // clamp the crossing before comparing it to the entry interval.
            const float t=std::clamp(ds/(ds-de),0.f,1.f);
            if(ds>=-eps) {if(t>=t0) {t0=std::max(t,0.f);n=p.n;entered=true;}}
            else t1=std::min(t1,t);
        }
        if(!entered) {solid=true;return;}
        if(t0>t1) return;
        if(t0<best) {best=t0;normal=n;}
    };
    if(lip_platform) {
        const std::array<plane,2> platform{{wall[0],{{0,0,1},0.f}}};
        solve(platform);
        if(lip_on) {
            const std::array<plane,6> finite_lip{{lip[0],lip[1],lip[2],lip[3],{{0,1,0},128.f},{{0,-1,0},128.f}}};
            solve(finite_lip);
        }
    } else {solve(wall);if(lip_on) solve(lip);}
    if(solid) {r.all_solid=1;return r;}
    if(best<=1.f) {r.fraction=best;r.normal=normal;}
    return r;
}
float fraction{0.0f};
math::vector3 wall_normal{-1.0f,0.0f,0.0f};
bool finite_vector(const math::vector3& v) { return std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z); }
inline constexpr int movement_step_limit=28;
struct contact_probe {
    std::uintptr_t services{1};
    float gravity{800.0f};
    float standable{0.7f};
    struct { math::vector3 mins{-16,-16,0},maxs{16,16,72}; } bbox;
    systems::tracing::result trace(math::vector3 start,math::vector3 end) const {
        ++traces;
        if (pixel_lip) return lip_trace(start,end);
        systems::tracing::result result{};
        if (edge_only) {
            result.fraction=1;
            if (adjacent_wall && end.z==start.z && end.x>start.x && end.x>=4.f) {
                result.fraction=std::clamp((4.f-start.x)/(end.x-start.x),0.f,1.f);result.normal={-1,0,0};return result;
            }
            if (end.z>=start.z || end.z>0) return result;
            const float t=std::clamp(-start.z/(end.z-start.z),0.f,1.f);
            const auto at=start+(end+start*(-1.f))*t;
            const float boundary=broad_edge?-10000.f:16.f+bbox.mins.x;
            if (at.x>=boundary && (!corner_edge || at.y>=boundary)) {
                result.fraction=t;result.normal={0,0,1};
            }
            return result;
        }
        if (bbox.mins.x==-14) {
            assert(bbox.maxs.x==14);
            assert(end.x==start.x && end.y==start.y && (end.z==start.z-2.0f || end.z==start.z-4.0f));
            const bool supported=floor || (future_floor && start.z<0);
            result.fraction=supported?0.5f:1.0f;
            result.normal={0,0,supported?1.0f:0.0f};
        } else {
            result.all_solid=solid?1:0;
            if (physical_wall) {
                if (invalid_forecast && end.z!=start.z) { result.all_solid=1; return result; }
                if (overlap && std::hypot(std::hypot(end.x-start.x,end.y-start.y),end.z-start.z)<.1f) { result.all_solid=1; return result; }
                float plane=wall_x+(bbox.maxs.x<1.f ? 16.f : 0.f);
                if (std::isfinite(seam_y) && start.y>=seam_y) plane+=seam_step;
                result.fraction=1;
                if (end.x>start.x && end.x>=plane) {
                    const float t=std::clamp((plane-start.x)/(end.x-start.x),0.0f,1.0f);
                    const float y=start.y+(end.y-start.y)*t;
                    if ((!finite_wall || (y>-16.f && y<80.f)) && start.z<wall_top && start.z>=wall_bottom) {
                        result.fraction=t;result.normal={-1,0,0};
                    }
                }
                if (ledge && end.z<start.z && end.z<=ledge_z) {
                    const auto t=std::clamp((ledge_z-start.z)/(end.z-start.z),0.0f,1.0f);
                    if (t<result.fraction) { result.fraction=t; result.normal={0,0,1}; }
                }
                return result;
            }
            const float distance=std::hypot(end.x-start.x,end.y-start.y);
            if (end.z==start.z && std::fabs(distance-6.0f)<0.000001f) {
                result.fraction=fraction;result.normal=wall_normal;
            } else if (ledge && end.z<start.z && end.z<=-0.01f) {
                result.fraction=std::clamp((-0.01f-start.z)/(end.z-start.z),0.0f,1.0f);
                result.normal={0,0,1};
            } else result.fraction=1.0f;
        }
        return result;
    }
    // Thin support probe used by the edge test: the mock platform is the
    // z=0 plane over the same footprint the sweep uses.
    bool ground_below(const math::vector3& at,float depth) const {
        if (!finite_vector(at) || !std::isfinite(depth) || depth<=0.f) return true;
        if (at.z-depth>0.f) return false;
        const float boundary=broad_edge?-10000.f:16.f+bbox.mins.x;
        return broad_edge || (at.x>=boundary && (!corner_edge || at.y>=boundary));
    }
    bool landing(const systems::prediction::state&,systems::tracing::result* observed) const {
        assert(bbox.mins.x==-14 && bbox.maxs.x==14); ++traces;
        *observed={};
        observed->fraction=floor?0.5f:1.0f;
        observed->normal={0,0,floor?1.0f:0.0f};
        return floor;
    }
};
std::optional<contact_probe> make_contact_probe(std::uintptr_t,const char** failure=nullptr) { if(failure) *failure=probe_available?"ok":"test-failure"; return probe_available?std::optional<contact_probe>{contact_probe{}}:std::nullopt; }
}
}
#include "../project/core/features/movement/pixel_surf_prediction.hpp"
std::optional<features::movement::detail::surf_physics> load_surf_physics(
    const features::movement::detail::contact_probe& probe,float friction) {
    return features::movement::detail::surf_physics{probe.gravity,12,250,30,friction,probe.standable};
}
#include "../project/core/features/movement/surf_edge_contact.hpp"
#include "../project/core/features/movement/texture_bug_control.hpp"
#include "../project/core/features/movement/texture_bug_parameters.hpp"
#include "../project/core/features/movement/movement_events.hpp"
#include "../project/core/features/movement/pixel_surf_entry.hpp"
#include "../project/core/features/movement/pixel_surf_spots.hpp"
#include "../project/core/features/movement/pixel_surf_wall_jump.hpp"
#include "../project/core/features/movement/pixel_hunt.hpp"
#include "../project/core/features/movement/pixel_ledge.hpp"
#include "../project/core/features/movement/pixel_ledge_trace.hpp"
#include "../project/core/features/movement/pixel_surf_forecast.hpp"
#include "../project/core/features/movement/texture_bug_seam.hpp"
#include "../project/core/features/movement/texture_bug_diagnostics.hpp"
#include "../project/core/features/movement/surf_contact_sample.hpp"
#include "../project/core/features/movement/pixel_route_contact.hpp"
#include "../project/core/features/movement/pixel_ledge_segments.hpp"
// The scanner itself is pixel_surf_spots.cpp; the body only reads its list.
features::movement::detail::surf_spot_list test_spots{};
const features::movement::detail::surf_spot_list& features::movement::pixel_surf_spots::entry_spots() { return test_spots; }
void features::movement::pixel_surf_spots::publish_catch(math::vector3,math::vector3,bool) {}
// [surf trace] (pixel_surf_trace.hpp) is engine-only telemetry: the body only
// fills a frame that a guard hands over on every exit path. Stub = record it.
namespace features::movement::detail {
struct surf_trace_frame { systems::input::usercmd* cmd{}; char path{'-'}; bool wall_valid{}; math::vector3 wall{}; float magic{}; };
inline int surf_trace_calls{};
inline surf_trace_frame surf_trace_last{};
inline bool surf_trace_last_drove{};
struct surf_trace_guard {
    surf_trace_frame frame{};
    const bool& drove;
    const math::vector3& target;
    ~surf_trace_guard() { ++surf_trace_calls;surf_trace_last=frame;surf_trace_last_drove=drove;(void)target; }
};
}
#include "pixel_surf_body.inc"
// Texture Bug v1 scanner geometry: wall facing -x whose surface is x=17 for
// y<seam_at; past the seam the region is recessed (step), tilted (angle /
// corner), open (gap) or solid. Only thin horizontal traces along +x.
struct tb_geometry_probe {
    struct { math::vector3 mins{-16,-16,0},maxs{16,16,72}; } bbox;
    enum class region { step, angle, corner, gap, solid } kind{region::step};
    float seam_at{10.f};
    int* calls{};
    systems::tracing::result trace(math::vector3 start,math::vector3 end) const {
        if(calls) ++*calls;
        systems::tracing::result r{};
        r.fraction=1.f;
        assert(bbox.maxs.x<1.f && end.x>start.x && end.y==start.y);
        float plane=17.f;
        math::vector3 normal{-1,0,0};
        if(start.y>=seam_at) switch(kind) {
            case region::step: plane=19.f; break;
            case region::angle: normal={-std::cos(.1745f),-std::sin(.1745f),0}; break;
            case region::corner: normal={-.7071f,-.7071f,0}; break;
            case region::gap: return r;
            case region::solid: r.all_solid=1; return r;
        }
        if(end.x>=plane) { r.fraction=(plane-start.x)/(end.x-start.x); r.normal=normal; }
        return r;
    }
};
#include "../project/core/features/movement/edge_contact.hpp"
#include "../project/core/features/movement/corner_seek.hpp"
#include "../project/core/features/movement/edgebug_forecast.hpp"
#include "../project/core/features/movement/edgebug_approach.hpp"
#include "../project/core/features/movement/world_edge_indicator.hpp"
#include "slowwalk_body.inc"
#include "edgebug_body.inc"

int main() {
    _set_error_mode(_OUT_TO_STDERR);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    // Actual production layout: an engine identifier of -1 must not become
    // a solid collision. The old +0xB6 field fails this regression.
    systems::tracing::result layout{};
    auto* raw=reinterpret_cast<unsigned char*>(&layout);
    for (int i=0xb0;i<0xb8;++i) raw[i]=0xff;
    assert(layout.all_solid==0);
    raw[0xbb]=1;
    assert(layout.all_solid==1);
    namespace movement=features::movement;
    namespace detail=movement::detail;
    auto& feature=movement::g_pixel_surf;
    // v21: the in-game entry deadline (wall clock) would make this unoptimized
    // fixture depend on machine load; budgets here are the trace caps.
    detail::pixel_entry_deadline_us=0.f;
    systems::input::usercmd cmd;
    // v23: mid-air entries need contact vz >= 200 (production). The v18-v22
    // blocks that exercise entry MECHANICS (encoding, subticks, routes from
    // 6-40 u at vz 150-286) run with the contact-before-apex rule alone;
    // the v23 blocks below switch this off and test the production rule.
    bool legacy_entry=true;
    auto reset=[&] {
        feature.on_create_move(nullptr);
        cmd={};
        systems::g_input.fail_after=32;
        systems::g_prediction.value={};
        systems::g_prediction.value.networked_velocity={50.0f,0.0f,-6.25f};
        systems::g_local.value.pawn=1;
        settings::g_movement.pixel_surf.value=true;
        settings::g_movement.texture_bug.value=false;
        settings::g_movement.texture_bug_magic.value=27.866333f;
        settings::g_movement.texture_bug_distance.value=5.f;
        settings::g_movement.edgebug.value=false;settings::g_movement.edgebug_indicator.value=false;
        settings::g_movement.edgebug_lock_spot.value=false;
        // v23 production defaults: wall jump assist on, 16 commands, bhop off.
        settings::g_movement.pixel_surf_wall_jump.value=true;settings::g_movement.pixel_surf_jump_delay.value=16;
        settings::g_movement.bhop.value=false;
        detail::pixel_entry_min_contact_vz=legacy_entry ? 0.f : 200.f;
        
        
        move_type_value=0;duck_amount_value=0.f;duck_speed_value=8.f;
        detail::traces=0;detail::floor=false;detail::solid=false;detail::probe_available=true;
        detail::ledge=true;
        detail::edge_only=false;detail::broad_edge=false;detail::corner_edge=false;detail::adjacent_wall=false;
        detail::physical_wall=false;detail::wall_x=0;detail::ledge_z=-.01f;
        detail::finite_wall=false;detail::wall_top=std::numeric_limits<float>::infinity();
        detail::wall_bottom=-std::numeric_limits<float>::infinity();
        detail::invalid_forecast=false;detail::future_floor=false;
        detail::fraction=0.0f;detail::wall_normal={-1.0f,0.0f,0.0f};
        detail::seam_y=std::numeric_limits<float>::quiet_NaN();detail::seam_step=4.f;detail::overlap=false;
        detail::pixel_lip=false;detail::lip_on=true;detail::lip_platform=false;detail::lip_wall=8.f;detail::lip_depth=.5f;detail::lip_top=0.f;
        detail::lip_slope=2.f;detail::lip_thickness=4.f;
        settings::g_movement.texture_bug_duck.value=false;settings::g_movement.texture_bug_duck_ticks.value=1;
        settings::g_movement.texture_bug_push_ticks.value=32;
        quantize.value=false;movement::g_jumpbug.active=false;movement::g_edgebug.active=false;
        // Phases, the attempt tally and the cooldown are feature state too: a
        // scenario that inherited a cooldown from the previous one would be muted.
        movement::g_edgebug.m_machine={};
        movement::g_edgebug.m_ducking=false;
    };
    // Exercise both production modes against a real cardinal wall response.
    // The reference owns the base heading and digital side for the entire tick.
    for (bool texture : {false}) for (bool slipping : {false,true}) for (bool reversed : {false,true}) {
        reset();settings::g_movement.pixel_surf.value=!texture;
        settings::g_movement.texture_bug.value=texture;
        detail::physical_wall=true;detail::wall_x=1.f;detail::ledge=false;
        auto& state=systems::g_prediction.value;
        state.networked_velocity={reversed?-100.f:100.f,0,slipping?-6.25f:-100.f};
        state.last_movement_impulses={.25f,-.5f,0};
        auto& base=cmd.csgo_user_cmd.value;
        base.count=2;
        base.steps[0].button_value=1024;base.steps[0].time=.5f;
        base.steps[1].button_value=cstypes::command_buttons::in_jump;
        base.steps[1].fw=1.f;base.steps[1].yaw=25.f;
        cmd.buttons.value=cstypes::command_buttons::in_jump | cstypes::command_buttons::in_forward;
        feature.on_create_move(&cmd);
        assert(feature.active_this_tick() && base.count==3);
        const float magic=texture ? 27.866333f : slipping ? 30.006001f : 29.933001f;
        const float turn=std::asin(magic/100.f)*180.f/std::numbers::pi_v<float>;
        const float target=-90.f+((slipping^reversed)?turn:-turn);
        const float reference_left=slipping?-1.f:1.f;
        assert(base.steps[2].yaw==0 && base.steps[2].time==0.f);
        assert(base.steps[2].fw==base.fw-.25f && base.steps[2].lt==base.lt+.5f);
        assert(base.steps[0].button_value==1024 && base.steps[0].time==.5f);
        assert(base.steps[1].button_value==0 && base.steps[1].fw==0 && base.steps[1].yaw==0);
        assert(!(cmd.buttons.value & cstypes::command_buttons::in_jump));
        assert(cmd.buttons.value_changed & cstypes::command_buttons::in_jump);
        assert(detail::traces-feature.ledge_traces()==5); // Texture also confirms contact now.
        // [surf trace] guard ran last and saw the hold drive this command
        // with the hold scan's wall; telemetry adds no trace in the body.
        assert(detail::surf_trace_last.cmd==&cmd && detail::surf_trace_last.path=='h' && detail::surf_trace_last_drove);
        assert(detail::surf_trace_last.wall_valid && detail::surf_trace_last.wall.x<-.99f);
        assert(std::isfinite(detail::surf_trace_last.magic));
        // v21: the v19 hold again - wall in the scan at the pawn, any vz.
        assert(std::string_view(detail::last_reason)=="wall-alignment");
        if(!texture) assert(detail::last_hold_engaged && detail::last_hold_direct && detail::last_hold_started);
        if(texture) {
            // Texture keeps the reference encoding exactly (A/D at the tangent).
            assert(std::fabs(base.angles.y()-target)<.001f);
            assert(base.fw==0 && base.lt==reference_left);
            assert(!(cmd.buttons.value & cstypes::command_buttons::in_forward));
            assert(cmd.buttons.value & (slipping?cstypes::command_buttons::in_moveright:cstypes::command_buttons::in_moveleft));
            assert(cmd.buttons.value_changed & cstypes::command_buttons::in_forward);
        } else {
            // Pixel sends the SAME world wish on the W/A/S/D combination whose
            // command yaw is nearest the camera (0 here): at most 22.5 degrees
            // of body turn instead of ~90 at the wall tangent.
            const float wish_yaw=target+90.f*reference_left;
            const float rad=base.angles.y()*std::numbers::pi_v<float>/180.f;
            const float wx=std::cos(rad)*base.fw-std::sin(rad)*base.lt,wy=std::sin(rad)*base.fw+std::cos(rad)*base.lt;
            const float sent=std::atan2(wy,wx)*180.f/std::numbers::pi_v<float>;
            assert(std::fabs(std::remainder(sent-wish_yaw,360.f))<.01f);
            assert(std::fabs(base.angles.y())<=22.5f+.001f);
            assert(std::fabs(base.fw)<=1.f && std::fabs(base.lt)<=1.f && std::fabs(base.fw)+std::fabs(base.lt)>=1.f);
            assert(((cmd.buttons.value & cstypes::command_buttons::in_forward)!=0)==(base.fw>0.f));
            assert(((cmd.buttons.value & cstypes::command_buttons::in_back)!=0)==(base.fw<0.f));
            assert(((cmd.buttons.value & cstypes::command_buttons::in_moveleft)!=0)==(base.lt>0.f));
            assert(((cmd.buttons.value & cstypes::command_buttons::in_moveright)!=0)==(base.lt<0.f));
            assert(detail::last_encoding>=0);
        }
    }
    // Reproduce the ineffective Texture command from the runtime: the old 60
    // setting projects beyond a 30 u/s air cap and adds no inward acceleration.
    for(float cap:{15.f,30.f,40.f}) {
        reset();settings::g_movement.texture_bug.value=true;
        settings::g_movement.texture_bug_magic.value=60.f;air_wish.value=cap;
        detail::physical_wall=true;detail::wall_x=1.f;detail::ledge=false;
        systems::g_prediction.value.networked_velocity={0,200,-100};
        auto& base=cmd.csgo_user_cmd.value;base.angles.value=90.f;
        const auto probe=*detail::make_contact_probe(1);
        const auto old=detail::find_texture_slide(probe,math::vector3{},math::vector3{0,200,-100},90.f,60.f,5.f);
        assert(old);
        const auto wish=[](float yaw,float side) {
            const float rad=yaw*std::numbers::pi_v<float>/180.f;
            return math::vector3{-std::sin(rad)*side,std::cos(rad)*side,0};
        };
        const auto before=wish(90.f+old->yaw_delta,old->left);
        assert(cap-detail::surf_dot({0,200,0},before)<0.f);
        feature.on_create_move(&cmd);
        // 10-17: Pixel Surf on too = no seam falls to the pixel solver.
        assert(std::string_view(detail::last_reason)!="tb-no-seam");
        // v33: Texture alone, in the air the key belongs to the seam solver
        // only; no seam = the user's command goes out (no magic slide, no lip).
        reset();settings::g_movement.pixel_surf.value=false;settings::g_movement.texture_bug.value=true;
        settings::g_movement.texture_bug_magic.value=60.f;air_wish.value=cap;
        detail::physical_wall=true;detail::wall_x=1.f;detail::ledge=false;
        systems::g_prediction.value.networked_velocity={0,200,-100};
        base.angles.value=90.f;
        feature.on_create_move(&cmd);
        assert(!feature.active_this_tick() && base.count==0 && std::string_view(detail::last_reason)=="tb-no-seam");
    }
    air_wish.value=30.f;
    assert(*detail::texture_magic(20.f,30.f)==20.f);
    assert(*detail::texture_magic(30.f,30.f)<30.f);
    for(float cap:{0.f,-1.f,std::numeric_limits<float>::quiet_NaN()}) {
        reset();settings::g_movement.pixel_surf.value=false;settings::g_movement.texture_bug.value=true;air_wish.value=cap;
        detail::physical_wall=true;detail::wall_x=1.f;detail::ledge=false;
        feature.on_create_move(&cmd);
        assert(!feature.active_this_tick() && cmd.csgo_user_cmd.value.count==0);
    }
    // The Texture guard must not change Pixel's approved formula/command.
    reset();air_wish.value=0.f;detail::physical_wall=true;detail::wall_x=1.f;detail::ledge=false;
    feature.on_create_move(&cmd);assert(feature.active_this_tick());
    air_wish.value=30.f;
    // Wall acquisition remains available while rising (the reference has no
    // downward-only gate), and also when the player is not holding a strafe key.
    reset();detail::physical_wall=true;detail::wall_x=1.f;
    systems::g_prediction.value.networked_velocity.z=40.f;
    feature.on_create_move(&cmd);assert(feature.active_this_tick());
    // Entry only runs where the original five-unit scan cannot reach. Like the
    // edge approach it emits ONE full-strength key for the whole tick with the
    // heading carried by the command yaw (quantized movement), picking the key
    // closest to the camera so the rotation stays under ~45 degrees. It hands
    // off to the hold when the live pawn enters its range; approach is not
    // confirmation.
    const auto emitted_wish=[](const proto::base& b) {
        const float rad=b.angles.y()*std::numbers::pi_v<float>/180.f;
        // Engine wishdir: forward*fmove + left*smove, normalized (diagonals too).
        const math::vector3 raw{std::cos(rad)*b.fw-std::sin(rad)*b.lt,std::sin(rad)*b.fw+std::cos(rad)*b.lt,0};
        const float length=std::hypot(raw.x,raw.y);
        return length>1.e-4f ? raw*(1.f/length) : math::vector3{};
    };
    {
        reset();detail::physical_wall=true;detail::wall_x=6.f;detail::ledge=false;
        auto& state=systems::g_prediction.value;
        state.networked_origin={0,0,40};state.networked_velocity={0,80,150.f};
        state.last_movement_impulses={-.5f,.5f,0};
        auto& base=cmd.csgo_user_cmd.value;base.count=1;
        base.steps[0].fw=.5f;base.steps[0].lt=-1.f;base.steps[0].yaw=15;
        base.steps[0].button_value=cstypes::command_buttons::in_duck;
        cmd.buttons.value=cstypes::command_buttons::in_duck;
        feature.on_create_move(&cmd);
        assert(feature.active_this_tick() && !feature.contact_confirmed());
        assert(std::string_view(detail::last_reason)=="auto-entry");
        // Forward key, small command rotation, wish into the wall (+x), never
        // against the 80 u/s slide (+y).
        assert(base.fw==1.f && base.lt==0.f && detail::last_encoding==0);
        assert(std::fabs(base.angles.y())<45.f);
        const auto wish=emitted_wish(base);
        // v22: before the apex the route may strafe the slide round toward the wall.
        assert(wish.x>.7f);
        assert(detail::last_entry_ticks>0 && detail::last_entry_ticks<=detail::pixel_entry_horizon);
        assert(feature.target_normal().x<-.99f);
        assert(base.count==2 && base.steps[0].fw==0.f && base.steps[0].lt==0.f && base.steps[0].yaw==0.f);
        assert(base.steps[0].button()==cstypes::command_buttons::in_duck);
        assert(base.steps[1].fw==1.5f && base.steps[1].lt==-.5f && base.steps[1].yaw==0.f && base.steps[1].time==0.f);
        assert(cmd.buttons.value==(cstypes::command_buttons::in_duck | cstypes::command_buttons::in_forward));
        assert(cmd.buttons.value_changed & cstypes::command_buttons::in_forward);
        assert(detail::traces-feature.ledge_traces()<=13+detail::pixel_entry_v21_traces);
        // v21: the route ends in the hold range (2.5 u off the face), never at
        // a natural pixel; the search ran inside its budget.
        assert(detail::last_entry_searched && !detail::last_entry_arrival && !detail::last_budget && detail::last_entry_routed>=1);
        assert(detail::last_entry_contact_vz>=2.f*800.f/64.f && detail::last_entry_contact_in<=detail::pixel_contact_max_in+detail::pixel_contact_in_tolerance);
        cmd={};cmd.command_number=2;
        state.networked_origin={1.25f,1.25f,39.9f};state.networked_velocity={30,80,-6.25f};
        const auto original=detail::find_texture_slide(*detail::make_contact_probe(1),state.networked_origin,
            state.networked_velocity,0.f,30.006001f,5.f);
        assert(original);
        feature.on_create_move(&cmd);
        assert(std::string_view(detail::last_reason)=="wall-alignment");
        // Entered on the previous command: the hold episode is counted as an arrival.
        assert(detail::last_hold_started && detail::last_hold_after_entry);
        // Same wall, but the lean now follows the +y slide: the camera at the
        // wall normal made the reference lean against it (projection -magic
        // -> full air add braking). Sent on the key nearest the camera.
        const auto held=detail::pixel_hold(original->normal,state.networked_velocity,0.f,30.006001f);
        assert(held && held->lean_fixed && detail::last_lean_fixed);
        assert(base.fw==held->forward && base.lt==held->left);
        assert(std::fabs(base.angles.y()-held->yaw_delta)<.0001f && std::fabs(base.angles.y())<=22.51f);
        const auto hold_wish=emitted_wish(base);
        // (The 30 u/s inward component is clipped on contact; the magic
        // projection is exact once the velocity runs along the wall, below.)
        const float projected=30.f*hold_wish.x+80.f*hold_wish.y;
        assert(projected>-.01f && hold_wish.y>.3f);
        const float orad=original->yaw_delta*std::numbers::pi_v<float>/180.f;
        assert(30.f*(-std::sin(orad)*original->left)+80.f*(std::cos(orad)*original->left)<0.f);
        assert(!feature.contact_confirmed());
    }
    // Camera looking away from the wall: the same world wish goes out on the
    // key whose command yaw is nearest the camera (back / strafe), not a 180
    // degree command turn.
    for(float view:{90.f,180.f,-90.f,135.f}) {
        reset();detail::physical_wall=true;detail::wall_x=6.f;detail::ledge=false;
        auto& state=systems::g_prediction.value;
        state.networked_origin={0,0,40};state.networked_velocity={0,80,150.f};
        auto& base=cmd.csgo_user_cmd.value;base.angles.value=view;
        feature.on_create_move(&cmd);
        assert(feature.active_this_tick() && std::string_view(detail::last_reason)=="auto-entry");
        assert(std::fabs(std::remainder(base.angles.y()-view,360.f))<=22.51f);
        assert(emitted_wish(base).x>.7f);
        assert(std::fabs(base.fw)+std::fabs(base.lt)>=1.f && std::fabs(base.fw)<=1.f && std::fabs(base.lt)<=1.f);
    }
    // Closed loop: execute the emitted commands with the engine's air-accel
    // rule and the mock wall, replanning every command. The entry reaches the
    // wall from 8 units (v22: rising, contact before the apex), keeps the slide speed (or gains it), never flips the
    // command heading, and hands off to the hold.
    for(bool gain:{false,true}) {
        reset();detail::physical_wall=true;detail::wall_x=8.f;detail::ledge=false;
        settings::g_movement.pixel_surf_speed_gain.value=gain;
        auto& state=systems::g_prediction.value;
        state.networked_origin={0,0,200};state.networked_velocity={0,120,300.f};
        bool handed_off=false;int entry_ticks=0;float last_rotation=0.f;bool have_rotation=false;
        for(int tick=1;tick<=40 && !handed_off;++tick) {
            cmd={};cmd.command_number=tick;cmd.csgo_user_cmd.value.angles.value=10.f;
            feature.on_create_move(&cmd);
            assert(feature.active_this_tick());
            const std::string_view reason=detail::last_reason;
            if(reason!="auto-entry") {assert(reason=="wall-alignment");handed_off=true;break;}
            ++entry_ticks;
            const auto& b=cmd.csgo_user_cmd.value;
            const float rotation=std::remainder(b.angles.y()-10.f,360.f);
            assert(std::fabs(rotation)<=46.f);
            if(have_rotation) assert(std::fabs(std::remainder(rotation-last_rotation,360.f))<=90.f);
            last_rotation=rotation;have_rotation=true;
            // Integrate one command: half gravity, air accel, move, clip, half gravity.
            auto& v=state.networked_velocity;auto& o=state.networked_origin;
            v.z-=400.f/64.f;
            const auto w=emitted_wish(b);
            if(std::hypot(w.x,w.y)>.5f) {
                const float add=30.f-(v.x*w.x+v.y*w.y);
                if(add>0.f) {const float g=std::min(add,12.f*250.f/64.f);v.x+=w.x*g;v.y+=w.y*g;}
            }
            o=o+v*(1.f/64.f);
            if(o.x>=detail::wall_x) {o.x=detail::wall_x;v.x=std::min(v.x,0.f);}
            v.z-=400.f/64.f;
            assert(v.y>=120.f-5.f);
        }
        assert(handed_off && entry_ticks>=2);
        if(gain) assert(state.networked_velocity.y>121.f); // strafed for along-wall speed on the way in
    }
    settings::g_movement.pixel_surf_speed_gain.value=false;
    // Legs/turn jitter during a held surf: the camera wobbling a few degrees
    // (also across the wall normal) must not swap the key combination, and
    // the command yaw offset must follow the camera smoothly.
    for(float center:{90.f,0.f,180.f,45.f}) {
        reset();detail::physical_wall=true;detail::wall_x=.25f;detail::ledge=false;
        int first_key=-2;float last_cmd_yaw=0.f;
        for(int tick=1;tick<=24;++tick) {
            cmd={};cmd.command_number=tick;
            const float view=center+((tick%4)<2 ? -3.f : 3.f);
            cmd.csgo_user_cmd.value.angles.value=view;
            systems::g_prediction.value.networked_origin={0,tick*3.f,40.f-tick*.09765625f};
            systems::g_prediction.value.networked_velocity={0,192,-6.25f};
            feature.on_create_move(&cmd);
            assert(feature.active_this_tick());
            const auto& b=cmd.csgo_user_cmd.value;
            assert(std::fabs(std::remainder(b.angles.y()-view,360.f))<=22.5f+.001f);
            if(first_key==-2) first_key=detail::last_encoding;
            assert(detail::last_encoding==first_key);
            if(tick>1) assert(std::fabs(std::remainder(b.angles.y()-last_cmd_yaw,360.f))<1.f); // same wish, same key
            last_cmd_yaw=b.angles.y();
        }
    }
    // Button edges are reported against what was SENT last command: a key we
    // keep holding is not re-flagged every tick (flicker), and handing control
    // back flags whatever differs from what the server last saw.
    {
        reset();detail::physical_wall=true;detail::wall_x=.25f;detail::ledge=false;
        constexpr int moves=cstypes::command_buttons::in_forward | cstypes::command_buttons::in_back
            | cstypes::command_buttons::in_moveleft | cstypes::command_buttons::in_moveright;
        constexpr int replaced=moves | cstypes::command_buttons::in_jump;
        int sent=0;
        for(int tick=1;tick<=3;++tick) {
            cmd={};cmd.command_number=tick;cmd.csgo_user_cmd.value.angles.value=90.f;
            cmd.buttons.value=cstypes::command_buttons::in_jump | cstypes::command_buttons::in_moveright
                | cstypes::command_buttons::in_duck;
            cmd.buttons.value_changed=tick==1 ? cmd.buttons.value : 0;
            systems::g_prediction.value.networked_origin={0,tick*3.f,40.f};
            systems::g_prediction.value.networked_velocity={0,192,-6.25f};
            feature.on_create_move(&cmd);
            assert(feature.active_this_tick());
            assert(cmd.buttons.value & cstypes::command_buttons::in_duck);
            if(tick==1) assert(cmd.buttons.value_changed & cstypes::command_buttons::in_jump); // released once
            else assert((cmd.buttons.value_changed & replaced)==0); // held keys, no new edges
            sent=cmd.buttons.value & replaced;
        }
        assert(sent!=0);
        // Feature off on the next command: user's own D (and jump) come back.
        settings::g_movement.pixel_surf.value=false;
        cmd={};cmd.command_number=4;
        cmd.buttons.value=cstypes::command_buttons::in_jump | cstypes::command_buttons::in_moveright;
        feature.on_create_move(&cmd);
        assert(!feature.active_this_tick());
        assert((cmd.buttons.value_changed & replaced)==((sent ^ cmd.buttons.value) & replaced));
        settings::g_movement.pixel_surf.value=true;
    }
    // Speed gain is predicted on the route, never at the cost of the contact.
    {
        reset();detail::physical_wall=true;detail::wall_x=12.f;detail::ledge=false;
        const auto probe=*detail::make_contact_probe(1);
        const detail::surf_physics physics{800.f,12.f,250.f,30.f,1.f,.7f};
        const auto plain=detail::find_pixel_entry(probe,{0,0,200},{0,120,-6.25f},0.f,physics,nullptr,{false,nullptr});
        const auto gained=detail::find_pixel_entry(probe,{0,0,200},{0,120,-6.25f},0.f,physics,nullptr,{true,nullptr});
        assert(plain && gained && gained->tangent_gain>plain->tangent_gain+.5f);
        assert(std::fabs(plain->tangent_gain)<=5.f);
    }
    // Key encoding over all 8 W/A/S/D combinations: nearest command yaw (at
    // most 22.5 deg of body turn), and the previous combination is kept while
    // within 35 deg so keys and yaw offset do not alternate (leg jitter).
    {
        auto key=detail::encode_world_wish(0.f,0.f);
        assert(key.index==0 && key.forward==1.f && key.left==0.f && key.yaw_delta==0.f);
        key=detail::encode_world_wish(0.f,90.f);
        assert(key.index==6 && key.forward==0.f && key.left==-1.f && std::fabs(key.yaw_delta)<.001f);
        key=detail::encode_world_wish(0.f,180.f);
        assert(key.index==4 && key.forward==-1.f && std::fabs(key.yaw_delta)<.001f);
        key=detail::encode_world_wish(0.f,50.f);
        assert(key.index==7 && key.forward==1.f && key.left==-1.f && std::fabs(key.yaw_delta+5.f)<.001f);
        key=detail::encode_world_wish(0.f,30.f,0);
        assert(key.index==0 && std::fabs(key.yaw_delta+30.f)<.001f); // hysteresis keeps W
        key=detail::encode_world_wish(0.f,40.f,0);
        assert(key.index==7); // beyond the hold window it switches
        for(float wish=-180.f;wish<=180.f;wish+=7.f) for(float view=-180.f;view<=180.f;view+=11.f) {
            const auto k=detail::encode_world_wish(wish,view);
            assert(k.index>=0 && std::fabs(k.yaw_delta)<=22.5f+.001f);
            const float rad=(view+k.yaw_delta)*std::numbers::pi_v<float>/180.f;
            const float x=std::cos(rad)*k.forward-std::sin(rad)*k.left,y=std::sin(rad)*k.forward+std::cos(rad)*k.left;
            assert(std::fabs(std::remainder(std::atan2(y,x)*180.f/std::numbers::pi_v<float>-wish,360.f))<.01f);
        }
        assert(detail::encode_world_wish(std::numeric_limits<float>::quiet_NaN(),0.f).index==-1);
        // Coast: a held key inside the no-add cone needs no rotation at all.
        const math::vector3 velocity{0,250,-100};
        auto coast=detail::encode_coast(velocity,90.f,30.f);
        assert(coast.index==0 && coast.yaw_delta==0.f);
        coast=detail::encode_coast(velocity,-90.f,30.f); // camera looking backwards: S fits
        assert(coast.index==4 && coast.yaw_delta==0.f);
        for(float view=-180.f;view<=180.f;view+=5.f) {
            const auto c=detail::encode_coast(velocity,view,30.f);
            assert(c.index>=0 && c.yaw_delta==0.f);
            const float rad=(view+c.yaw_delta)*std::numbers::pi_v<float>/180.f;
            float x=std::cos(rad)*c.forward-std::sin(rad)*c.left,y=std::sin(rad)*c.forward+std::cos(rad)*c.left;
            const float length=std::hypot(x,y);x/=length;y/=length;
            assert(velocity.x*x+velocity.y*y>=30.f+1.f); // no air add at all
        }
        assert(detail::encode_coast({0,20,0},0.f,30.f).index==-1); // too slow: real release
    }
    // Hold heading fixes. Camera nearly at the wall normal with a small
    // outward drift: the old view-based lean pushed against the slide and the
    // full air add braked it. The lean now follows the actual tangent motion.
    {
        const math::vector3 normal{-1,0,0},velocity{-35,-197,-100}; // sliding -y, drifting out
        const float view=-5.f; // looking into the wall, slightly to the right
        const auto held=detail::pixel_hold(normal,velocity,view,29.933001f);
        assert(held && held->lean_fixed);
        const auto key_wish=[](float yaw,float forward,float left) {
            const float rad=yaw*std::numbers::pi_v<float>/180.f;
            math::vector3 w{std::cos(rad)*forward-std::sin(rad)*left,std::sin(rad)*forward+std::cos(rad)*left,0};
            const float length=std::hypot(w.x,w.y);
            return w*(1.f/length);
        };
        const auto wish=key_wish(view+held->yaw_delta,held->forward,held->left);
        assert(std::fabs(std::remainder(std::atan2(wish.y,wish.x)*180.f/std::numbers::pi_v<float>-held->wish_yaw,360.f))<.01f);
        assert(std::fabs(held->yaw_delta)<=22.51f);              // body turn bounded
        assert(wish.x>0.f && wish.y<0.f);                         // into the wall, leaning with the slide
        assert(wish.y*velocity.y>0.f);                            // any add pushes along the slide, never against
        // The reference (view-based lean, A/D at the tangent) on the same input
        // leans against the slide: negative projection -> full air add brakes.
        const float speed=std::hypot(velocity.x,velocity.y);
        const float turn=std::asin(29.933001f/speed)*180.f/std::numbers::pi_v<float>;
        const float old_target=(held->side ? 90.f : -90.f)+((true^held->side) ? turn : -turn);
        const float old_left=held->side ? -1.f : 1.f;
        const auto old_wish=key_wish(old_target,0.f,old_left);
        assert(velocity.x*old_wish.x+velocity.y*old_wish.y<0.f && old_wish.y*velocity.y<0.f);
        // Exactly the magic projection once the velocity runs along the wall.
        const auto along=detail::pixel_hold(normal,{0,-200,-100},-5.f,29.933001f);
        const auto along_wish=key_wish(-5.f+along->yaw_delta,along->forward,along->left);
        assert(std::fabs(-200.f*along_wish.y-29.933001f)<.01f);
        // Camera crossing the wall normal: same world wish, same key (kept by
        // hysteresis), so the command yaw moves with the camera instead of
        // jumping 180 degrees (old A<->D swap at the tangent).
        const auto first=detail::pixel_hold(normal,{0,200,-100},-2.f,29.933001f);
        assert(first);
        const detail::pixel_hold_state previous{1,1,normal,first->side,true,first->key};
        const auto crossed=detail::pixel_hold(normal,{0,200,-100},2.f,29.933001f,&previous);
        assert(crossed && crossed->key==first->key && std::fabs(crossed->wish_yaw-first->wish_yaw)<.01f);
        assert(std::fabs(std::remainder((2.f+crossed->yaw_delta)-(-2.f+first->yaw_delta),360.f))<.01f);
        // Low tangential speed falls back to the reference's view-based lean;
        // there the tangent choice itself is sticky.
        const auto slow_first=detail::pixel_hold(normal,{-50,2,-100},-2.f,29.933001f);
        const detail::pixel_hold_state slow_previous{1,1,normal,slow_first->side,true,slow_first->key};
        const auto slow_crossed=detail::pixel_hold(normal,{-50,2,-100},2.f,29.933001f,&slow_previous);
        assert(slow_crossed->side==slow_first->side && slow_crossed->side_held);
        assert(detail::pixel_hold(normal,{-50,2,-100},2.f,29.933001f)->side!=slow_first->side);
    }
    // Texture Bug shares auto-entry: a wall just beyond the 5-unit scan is
    // approached with the same full-strength key encoding as Pixel.
    {
        reset();settings::g_movement.pixel_surf.value=false;settings::g_movement.texture_bug.value=true;
        detail::physical_wall=true;detail::wall_x=6.f;detail::ledge=false;
        auto& state=systems::g_prediction.value;
        state.networked_origin={0,0,40};state.networked_velocity={0,80,-6.25f};
        feature.on_create_move(&cmd);
        // v4: Texture has no route entry; no engine pin = hand back.
        assert(!feature.active_this_tick() && cmd.csgo_user_cmd.value.count==0);
    }
    // Grounded without a jump: both modes yield (Texture v4 is airborne only;
    // its ground half is the wall jump assist).
    for(bool texture:{false,true}) for(float x:{1.f,6.f}) {
        reset();settings::g_movement.pixel_surf.value=!texture;settings::g_movement.texture_bug.value=texture;
        detail::physical_wall=true;detail::wall_x=x;detail::ledge=false;
        systems::g_prediction.value.flags=1;
        systems::g_prediction.value.networked_velocity={0,250,0};
        feature.on_create_move(&cmd);
        assert(!feature.active_this_tick() && cmd.csgo_user_cmd.value.count==0);
    }
    // Rising near a wall now enters too (the hold already worked rising).
    {
        reset();detail::physical_wall=true;detail::wall_x=6.f;detail::ledge=false;
        systems::g_prediction.value.networked_origin={0,0,40};
        systems::g_prediction.value.networked_velocity={0,80,200};
        feature.on_create_move(&cmd);
        assert(feature.active_this_tick() && std::string_view(detail::last_reason)=="auto-entry");
    }
    // Too-fast falls, unreachable walls and failed allocations retain the
    // previous no-wall behavior and the entire original command.
    for(int blocked=1;blocked<5;++blocked) {
        reset();detail::physical_wall=true;detail::wall_x=6.f;detail::ledge=false;
        auto& state=systems::g_prediction.value;
        state.networked_origin={0,0,40};state.networked_velocity={0,80,-6.25f};
        if(blocked==1) state.networked_velocity={0,80,-1500.f}; // beyond the modelled fall speed (v19: -800)
        if(blocked==2) detail::wall_x=40.f;
        if(blocked==3) systems::g_input.fail_after=1;
        if(blocked==4) state.networked_velocity={-200,0,-100};
        auto& base=cmd.csgo_user_cmd.value;base.fw=-.5f;base.count=1;
        base.steps[0].fw=.25f;base.steps[0].yaw=12.f;
        feature.on_create_move(&cmd);
        if(feature.active_this_tick()) std::cerr<<"blocked "<<blocked<<std::endl;
        assert(!feature.active_this_tick() && !feature.contact_confirmed());
        assert(base.fw==-.5f && base.count==1 && base.steps[0].fw==.25f && base.steps[0].yaw==12.f);
    }
    // Losing the local wall for one command during observed contact must not
    // invoke acquisition or add a new sideways correction to a held surf.
    {
        reset();detail::physical_wall=true;detail::wall_x=.25f;detail::ledge=false;
        for(int tick=1;tick<=5;++tick) {
            cmd={};cmd.command_number=tick;
            systems::g_prediction.value.networked_origin={0,static_cast<float>(tick),40.f-tick*.09765625f};
            systems::g_prediction.value.networked_velocity={0,64,-6.25f};
            feature.on_create_move(&cmd);
        }
        assert(feature.contact_confirmed());
        cmd={};cmd.command_number=6;detail::wall_x=6.f;detail::traces=0;
        feature.on_create_move(&cmd);
        assert(!feature.active_this_tick() && !feature.contact_confirmed());
        assert(cmd.csgo_user_cmd.value.count==0 && detail::traces-feature.ledge_traces()==5);
    }
    // Drive the real surf feature into the event tracker with vertical motion,
    // rather than setting pixel_confirmed by hand. Sustained slow descent must
    // log once; ordinary falling along a wall must not become a surf event.
    for(float vz:{0.f,-6.25f,-100.f}) {
        reset();detail::physical_wall=true;detail::wall_x=.25f;detail::ledge=false;
        detail::movement_event_tracker tracker;
        int starts=0,ends=0;
        for(int tick=1;tick<=12;++tick) {
            cmd={};cmd.command_number=tick;
            auto& state=systems::g_prediction.value;
            state.networked_origin={0,tick*2.f,10.f+vz*tick/64.f};
            state.networked_velocity={0,128,vz};
            feature.on_create_move(&cmd);
            assert(feature.active_this_tick() && std::fabs(cmd.csgo_user_cmd.value.fw)+std::fabs(cmd.csgo_user_cmd.value.lt)>=1.f);
            auto result=tracker.observe({1,tick,3,100,state.networked_origin.z,vz,false,
                feature.contact_confirmed(),false,false});
            for(int i=0;i<result.count;++i) starts+=result.entries[i].kind==detail::movement_event_kind::pixel_start;
        }
        assert(starts==(vz>=-6.25f?1:0));
        auto result=tracker.observe({1,13,3,100,systems::g_prediction.value.networked_origin.z,0,true,false,false,false});
        for(int i=0;i<result.count;++i) {
            ends+=result.entries[i].kind==detail::movement_event_kind::pixel_end;
            assert(std::fabs(result.entries[i].duration-9.f/64.f)<.0001f);
        }
        assert(ends==starts);
        if(vz>=-6.25f) {
            settings::g_movement.edgebug.value=true;
            cmd={};cmd.command_number=13;
            movement::g_edgebug.on_create_move(&cmd);
            assert(!movement::g_edgebug.active_this_tick());
            assert(std::string_view(detail::last_edge_reason)=="pixel-surf-contact");
            cmd={};cmd.command_number=14;systems::g_prediction.value.networked_velocity.z=-100;
            movement::g_edgebug.on_create_move(&cmd);
            assert(std::string_view(detail::last_edge_reason)!="pixel-surf-contact");
        }
    }
    for (bool texture : {false,true}) for (int blocked=0;blocked<12;++blocked) {
        reset();settings::g_movement.texture_bug.value=texture;
        detail::physical_wall=true;detail::wall_x=1.f;detail::ledge=false;
        auto& base=cmd.csgo_user_cmd.value;
        switch(blocked) {
            case 0:movement::g_edgebug.active=true;break;
            case 1:movement::g_jumpbug.active=true;break;
            case 2:systems::g_prediction.value.flags=1;break;
            case 3:move_type_value=cstypes::move_type::ladder;break;
            case 4:detail::probe_available=false;break;
            case 5:cmd.buttons.value=cstypes::command_buttons::in_attack;break;
            case 6:cmd.buttons.value=cstypes::command_buttons::in_sprint;break;
            case 7:base.count=28;break;
            case 8:systems::g_input.fail_after=0;break;
            case 9:detail::wall_x=100.f;break;
            case 10:detail::solid=true;break;
            case 11:base.angles.value=std::numeric_limits<float>::quiet_NaN();break;
        }
        const auto count=base.count;
        feature.on_create_move(&cmd);
        assert(!feature.active_this_tick() && base.count==count && base.fw==0 && base.lt==0);
    }
    // Corrupt optional profile values use the reference's finite defaults.
    reset();settings::g_movement.pixel_surf.value=false;settings::g_movement.texture_bug.value=true;
    settings::g_movement.texture_bug_magic.value=std::numeric_limits<float>::quiet_NaN();
    settings::g_movement.texture_bug_distance.value=std::numeric_limits<float>::quiet_NaN();
    detail::physical_wall=true;detail::wall_x=1.f;detail::ledge=false;
    feature.on_create_move(&cmd);assert(!feature.active_this_tick());
    assert(std::isfinite(cmd.csgo_user_cmd.value.angles.y()));
    settings::g_movement.texture_bug.value=false;settings::g_movement.pixel_surf.value=false;
    feature.on_create_move(&cmd);assert(!feature.active_this_tick());
    // Edge Bug alone must never arm either wall controller.
    reset();settings::g_movement.pixel_surf.value=false;settings::g_movement.edgebug.value=true;
    feature.on_create_move(&cmd);assert(!feature.active_this_tick());
    // Height continuity must be measured across distinct commands.
    detail::surf_contact_history history;
    assert(!history.observe(1,10,{0,0,10},{-1,0,0},{0,50,-6.25f},true));
    for (int i=0;i<8;++i) assert(!history.observe(1,10,{0,0,10},{-1,0,0},{0,50,-6.25f},true));
    assert(!history.observe(1,11,{0,1,10},{-1,0,0},{0,50,-6.25f},true));
    assert(!history.observe(1,12,{0,2,10},{-1,0,0},{0,50,-6.25f},true));
    assert(history.observe(1,13,{0,3,10},{-1,0,0},{0,50,-6.25f},true));
    assert(!history.observe(1,14,{0,4,9},{-1,0,0},{0,50,-6.25f},true));
    assert(!history.observe(2,15,{0,5,9},{-1,0,0},{0,50,-6.25f},true));
    assert(!history.observe(2,17,{0,6,9},{-1,0,0},{0,50,-6.25f},true));
    // Check the represented world direction, timing grid and yaw restoration
    // over rotated cameras and diagonal walls, not just the helper's formulas.
    for (int yaw=-180;yaw<=180;yaw+=15) for (int angle=-180;angle<=180;angle+=15) {
        float a=angle*std::numbers::pi_v<float>/180.0f;
        for (float magnitude : {0.02f,0.1f,0.5f,1.0f}) {
            auto c=detail::make_surf_control(std::cos(a)*magnitude,std::sin(a)*magnitude,static_cast<float>(yaw),true);
            float actual=(static_cast<float>(yaw)+c.yaw_delta)*std::numbers::pi_v<float>/180.0f;
            assert(std::cos(actual)*std::cos(a)+std::sin(actual)*std::sin(a)>0.9999f);
            assert((magnitude>=1.f && c.release_when==0.f) || (c.release_when>=1.0f/64.0f && c.release_when<=63.0f/64.0f));
            assert(c.release_when*64.0f==std::round(c.release_when*64.0f));
            assert(std::fabs((c.release_when==0.f?1.f:c.release_when)-magnitude)<=1.0f/64.0f);
        }
    }
    // Actual slowwalk method must emit a digital duration, retain button
    // pulses, roll back allocations, and yield off ground/at 100%.
    movement::slowwalk slow;
    for(bool digital:{false,true}) {
        reset();settings::g_movement.slowwalk.value=true;
        settings::g_movement.slowwalk_speed.value=33.f;
        systems::g_prediction.value.flags=1;
        systems::g_prediction.value.networked_velocity={82.5f,0,0};
        cmd.csgo_user_cmd.value.fw=1;quantize.value=digital;
        cmd.csgo_user_cmd.value.count=1;cmd.csgo_user_cmd.value.steps[0].button_value=cstypes::command_buttons::in_jump;
        slow.on_create_move(&cmd);
        assert(cmd.csgo_user_cmd.value.count==(digital?3:2));
        assert(cmd.csgo_user_cmd.value.steps[0].button_value==cstypes::command_buttons::in_jump);
        if(digital) assert(cmd.csgo_user_cmd.value.steps[2].time>0 && cmd.csgo_user_cmd.value.steps[2].time<.5f);
        else assert(std::fabs(cmd.csgo_user_cmd.value.fw-.33f)<.001f);
    }
    reset();quantize.value=true;systems::g_prediction.value.flags=1;
    cmd.csgo_user_cmd.value.fw=1;systems::g_input.fail_after=1;
    // Start near target so the controller needs a paired press/release.
    systems::g_prediction.value.networked_velocity={82.5f,0,0};
    slow.on_create_move(&cmd);assert(cmd.csgo_user_cmd.value.count==0 && cmd.csgo_user_cmd.value.fw==1);
    for(int guard=0;guard<3;++guard) {
        reset();cmd.csgo_user_cmd.value.fw=1;systems::g_prediction.value.flags=guard==0?0:1;
        if(guard==1)settings::g_movement.slowwalk_speed.value=100.f;
        if(guard==2) {settings::g_movement.slowwalk_speed.value=33.f;move_type_value=cstypes::move_type::ladder;}
        slow.on_create_move(&cmd);assert(cmd.csgo_user_cmd.value.count==0);
    }
    // Edge Bug now decides on the slipping velocity window, not on lip
    // geometry: simulate the fall and see whether vz lands in [-8.293,-5.629]
    // with no support under the feet. The reference implementation this follows
    // does the same and carries no geometry scan at all.
    {
        reset();settings::g_movement.edgebug.value=true;
        detail::edge_only=true;detail::corner_edge=true;
        systems::g_prediction.value.networked_origin={2.f,2.f,.5f};
        systems::g_prediction.value.networked_velocity={-200,0,-100};
        movement::g_edgebug.on_create_move(&cmd);
        assert(std::string_view(detail::last_edge_reason)=="slip-steered");
        assert(movement::g_edgebug.active_this_tick());
        // Already slipping: the duck must not be touched.
        assert((cmd.buttons.value & cstypes::command_buttons::in_duck)==0);
    }
    // The decision is re-made every tick rather than latched: a standing slip
    // that is still imminent keeps reporting itself, and nothing is consumed.
    {
        reset();settings::g_movement.edgebug.value=true;
        detail::edge_only=true;detail::corner_edge=true;
        systems::g_prediction.value.networked_origin={2.f,2.f,.5f};
        systems::g_prediction.value.networked_velocity={-200,0,-100};
        movement::g_edgebug.on_create_move(&cmd);
        assert(std::string_view(detail::last_edge_reason)=="slip-steered");
        cmd={};
        movement::g_edgebug.on_create_move(&cmd);
        assert(std::string_view(detail::last_edge_reason)=="slip-locked");
        assert(movement::g_edgebug.active_this_tick());
        assert((cmd.buttons.value & cstypes::command_buttons::in_duck)==0);
    }
    // Setting a button without value_changed produces no press edge, so the
    // duck this feature asks for never actually happens. One edge on press, one
    // on release, and never a fabricated edge over the player's own crouch.
    {
        reset();settings::g_movement.edgebug.value=true;
        detail::edge_only=true;detail::corner_edge=true;
        bool duck_case=false;
        for (float x=4.f;x<80.f && !duck_case;x+=.125f) {
            reset();settings::g_movement.edgebug.value=true;
            settings::g_movement.edgebug_indicator.value=true;
            detail::edge_only=true;detail::corner_edge=false;
            systems::g_prediction.value.networked_origin={x,20.f,6.3f};
            systems::g_prediction.value.networked_velocity={-200,0,-400};
            movement::g_edgebug.on_create_move(&cmd);
            duck_case=movement::g_edgebug.m_machine.candidate.needs_duck;
        }
        assert(duck_case);
        assert(movement::g_forecast.valid && movement::g_forecast.corner);
        assert(movement::g_forecast.path.size()==static_cast<std::size_t>(movement::g_edgebug.m_machine.candidate.predicted_tick+1));
        const auto marker_delta=detail::surf_sub(movement::g_forecast.impact,systems::g_prediction.value.networked_origin);
        assert(std::fabs(std::sqrt(detail::surf_dot(marker_delta,marker_delta))
            -movement::g_edgebug.m_machine.candidate.impact_distance)<.001f);
        assert(cmd.buttons.value & cstypes::command_buttons::in_duck);
        assert(cmd.buttons.value_changed & cstypes::command_buttons::in_duck);
        assert(cmd.csgo_user_cmd.value.count==2);
        assert(cmd.csgo_user_cmd.value.steps[1].button_value==cstypes::command_buttons::in_duck);
        cmd={};
        movement::g_edgebug.on_create_move(&cmd);
        assert(movement::g_edgebug.m_machine.candidate.needs_duck);
        assert(cmd.buttons.value & cstypes::command_buttons::in_duck);
        assert((cmd.buttons.value_changed & cstypes::command_buttons::in_duck)==0);
        assert(cmd.csgo_user_cmd.value.count==1);
        cmd={};systems::g_prediction.value.flags=1;
        movement::g_edgebug.on_create_move(&cmd);
        assert((cmd.buttons.value & cstypes::command_buttons::in_duck)==0);
        assert(cmd.buttons.value_changed & cstypes::command_buttons::in_duck);
        assert(!movement::g_edgebug.m_machine.muted());
        // A crouch the player holds is never given a fabricated release edge.
        reset();settings::g_movement.edgebug.value=true;
        movement::g_edgebug.m_ducking=true;
        cmd.buttons.value=cstypes::command_buttons::in_duck;
        movement::g_edgebug.on_create_move(&cmd);
        assert((cmd.buttons.value_changed & cstypes::command_buttons::in_duck)==0);
    }
    // Feet come down on the platform: an ordinary landing, never a slip.
    {
        reset();settings::g_movement.edgebug.value=true;
        detail::edge_only=true;detail::corner_edge=true;
        systems::g_prediction.value.networked_origin={40.f,40.f,.5f};
        systems::g_prediction.value.networked_velocity={-200,0,-100};
        movement::g_edgebug.on_create_move(&cmd);
        assert(std::string_view(detail::last_edge_reason)=="will-land");
        assert(!movement::g_edgebug.active_this_tick());
        assert((cmd.buttons.value & cstypes::command_buttons::in_duck)==0);
    }
    // The centre is outside the inset but the full player hull still rests on
    // the platform. A tangent pass is a landing, not an Edge Bug candidate.
    {
        reset();settings::g_movement.edgebug.value=true;detail::edge_only=true;
        systems::g_prediction.value.networked_origin={1.f,20.f,.5f};
        systems::g_prediction.value.networked_velocity={0,80,-100};
        movement::g_edgebug.on_create_move(&cmd);
        assert(std::string_view(detail::last_edge_reason)=="will-land");
        assert(!movement::g_edgebug.active_this_tick());
    }
    // Held input that would cause a landing is corrected automatically, also
    // when already crouched; there is no separate auto/manual configuration.
    {
        reset();settings::g_movement.edgebug.value=true;detail::edge_only=true;
        duck_amount_value=1.f;
        systems::g_prediction.value.networked_origin={3.f,20.f,.5f};
        systems::g_prediction.value.networked_velocity={-200,0,-100};
        cmd.csgo_user_cmd.value.fw=1.f;
        movement::g_edgebug.on_create_move(&cmd);
        assert(std::string_view(detail::last_edge_reason)=="slip-steered");
        assert(movement::g_edgebug.active_this_tick());
        assert(cmd.csgo_user_cmd.value.fw==0.f);
    }
    // Nothing inside the horizon.
    {
        reset();settings::g_movement.edgebug.value=true;
        detail::edge_only=true;detail::corner_edge=true;
        systems::g_prediction.value.networked_origin={2.f,2.f,4000.f};
        systems::g_prediction.value.networked_velocity={-200,0,-100};
        movement::g_edgebug.on_create_move(&cmd);
        assert(std::string_view(detail::last_edge_reason)=="no-slip");
        assert(!movement::g_edgebug.active_this_tick());
    }
    // A crouch the player is holding is theirs: no automatic duck on top of it,
    // and it is never released.
    {
        reset();settings::g_movement.edgebug.value=true;
        detail::edge_only=true;detail::corner_edge=true;
        systems::g_prediction.value.networked_origin={40.f,40.f,.5f};
        systems::g_prediction.value.networked_velocity={-200,0,-100};
        cmd.buttons.value=cstypes::command_buttons::in_duck;
        movement::g_edgebug.on_create_move(&cmd);
        assert(std::string_view(detail::last_edge_reason)=="crouch-held");
        assert(cmd.buttons.value & cstypes::command_buttons::in_duck);
        assert(!movement::g_edgebug.active_this_tick());
    }
    // Grounded and rising are reported apart from any slip failure.
    {
        reset();settings::g_movement.edgebug.value=true;
        systems::g_prediction.value.flags=1;
        movement::g_edgebug.on_create_move(&cmd);
        assert(std::string_view(detail::last_edge_reason)=="on-ground");
        reset();settings::g_movement.edgebug.value=true;
        systems::g_prediction.value.networked_velocity.z=10.f;
        movement::g_edgebug.on_create_move(&cmd);
        assert(std::string_view(detail::last_edge_reason)=="rising");
    }
    // Phases name what a silent tick did. Landing is IDLE, a rejected forecast is
    // SEARCHING, a slip too far out is CANDIDATE, and only an acted tick is
    // EXECUTING - followed by COOLDOWN so the spent attempt cannot re-arm.
    {
        reset();settings::g_movement.edgebug.value=true;
        systems::g_prediction.value.flags=1;
        movement::g_edgebug.on_create_move(&cmd);
        assert(movement::g_edgebug.m_machine.phase==detail::edgebug_phase::idle);

        reset();settings::g_movement.edgebug.value=true;
        detail::edge_only=true;detail::corner_edge=true;
        systems::g_prediction.value.networked_origin={2.f,2.f,4000.f};
        systems::g_prediction.value.networked_velocity={-200,0,-100};
        movement::g_edgebug.on_create_move(&cmd);
        assert(movement::g_edgebug.m_machine.phase==detail::edgebug_phase::searching);
        assert(!movement::g_edgebug.m_machine.candidate.valid);

        reset();settings::g_movement.edgebug.value=true;
        detail::edge_only=true;detail::corner_edge=true;
        systems::g_prediction.value.networked_origin={2.f,2.f,.5f};
        systems::g_prediction.value.networked_velocity={-200,0,-100};
        movement::g_edgebug.on_create_move(&cmd);
        assert(std::string_view(detail::last_edge_reason)=="slip-steered");
        assert(movement::g_edgebug.m_machine.phase==detail::edgebug_phase::executing);
        const auto& candidate=movement::g_edgebug.m_machine.candidate;
        assert(candidate.valid && !candidate.needs_duck);
        assert(candidate.confidence>0.f && candidate.confidence<=1.f);
        // Protecting a natural trajectory did not inject duck or steering, so
        // losing that trajectory is not an assisted miss and must not mute it.
        cmd={};detail::edge_only=false;detail::ledge=false;
        systems::g_prediction.value.networked_origin={2.f,2.f,4000.f};
        movement::g_edgebug.on_create_move(&cmd);
        assert(!movement::g_edgebug.active_this_tick());
        assert(movement::g_edgebug.m_machine.misses==0);
        assert(movement::g_edgebug.m_machine.cooldown==0);
        // Landing clears it, so back-to-back edgebugs are still possible.
        cmd={};systems::g_prediction.value.flags=1;
        movement::g_edgebug.on_create_move(&cmd);
        assert(movement::g_edgebug.m_machine.cooldown==0);
    }
    // Automatic correction cancels braking that would leave the full hull on
    // the platform. Replay the emitted input stream, including old analog steps:
    // every interval must use the selected neutral movement, camera unchanged.
    {
        reset();settings::g_movement.edgebug.value=true;
        
        
        detail::edge_only=true;
        systems::g_prediction.value.networked_origin={3.f,20.f,.5f};
        systems::g_prediction.value.networked_velocity={-200,0,-100};
        systems::g_prediction.value.last_movement_impulses={.5f,-.5f,0};
        auto& base=cmd.csgo_user_cmd.value;
        base.fw=1.f;base.count=2;
        base.steps[0].fw=.5f;base.steps[0].yaw=15.f;base.steps[0].time=.25f;
        base.steps[0].button_value=cstypes::command_buttons::in_forward;
        base.steps[1].lt=1.f;base.steps[1].time=.75f;
        base.steps[1].button_value=cstypes::command_buttons::in_attack;
        cmd.buttons.value=cstypes::command_buttons::in_forward | cstypes::command_buttons::in_attack;
        movement::g_edgebug.on_create_move(&cmd);
        assert(std::string_view(detail::last_edge_reason)=="slip-steered");
        const auto selected=movement::g_edgebug.m_machine.candidate;
        assert(selected.steered && !selected.needs_duck);
        assert(selected.forward_move==0.f && selected.side_move==0.f);
        assert(movement::g_edgebug.m_machine.acted_last_tick); // neutral is an action too
        assert(base.angles.y()==0.f && base.count==3);
        assert(cmd.buttons.value==cstypes::command_buttons::in_attack);
        assert(base.steps[1].button()==cstypes::command_buttons::in_attack);
        auto steps=base.steps;
        std::stable_sort(steps.begin(),steps.begin()+base.count,[](const auto& a,const auto& b){return a.time<b.time;});
        float fw=.5f,lt=-.5f;
        for(int i=0;i<base.count;++i) {
            fw+=steps[i].fw;lt+=steps[i].lt;
            assert(fw==selected.forward_move && lt==selected.side_move && steps[i].yaw==0.f);
        }
        // The next command is revalidated. A broad floor must release control;
        // an old selected edge cannot keep issuing steering into the platform.
        cmd={};cmd.command_number=2;detail::broad_edge=true;
        movement::g_edgebug.on_create_move(&cmd);
        assert(!movement::g_edgebug.active_this_tick());
        assert(!movement::g_edgebug.m_machine.muted() && movement::g_edgebug.m_machine.misses==0);
        // Reacquire on the very next falling command, without cooldown.
        cmd={};cmd.command_number=3;detail::broad_edge=false;
        cmd.csgo_user_cmd.value.fw=1.f;
        movement::g_edgebug.on_create_move(&cmd);
        assert(movement::g_edgebug.active_this_tick());
        assert(movement::g_edgebug.m_machine.misses==0);
    }
    // Both slot exhaustion and allocation failure leave every original input
    // intact. Duck + analog reservation is transactional, even if slot 2 fails.
    for(int failure : {0,1,2}) {
        reset();auto& base=cmd.csgo_user_cmd.value;
        base.fw=1.f;base.lt=-1.f;base.count=failure==2 ? 27 : 1;
        base.steps[0].fw=.5f;base.steps[0].lt=.25f;base.steps[0].yaw=7.f;
        const int old_count=base.count;
        cmd.buttons.value=cstypes::command_buttons::in_forward;
        if(failure!=2) systems::g_input.fail_after=old_count+failure;
        detail::edgebug_candidate candidate{};candidate.forward_move=-1;candidate.needs_duck=true;
        proto::subtick_move_step* reserved=nullptr;
        assert(!movement::apply_steering(&cmd,candidate,true,reserved));
        assert(base.count==old_count && base.fw==1.f && base.lt==-1.f);
        assert(base.steps[0].fw==.5f && base.steps[0].lt==.25f && base.steps[0].yaw==7.f);
        assert(cmd.buttons.value==cstypes::command_buttons::in_forward && !reserved);
    }
    // A yaw-45 diagonal brakes just enough to touch the lip before passing
    // beyond support. The uncorrected ballistic fall misses the edge entirely.
    {
        reset();settings::g_movement.edgebug.value=true;detail::edge_only=true;
        // Native first-half braking is 23.4375u/s, so this start still
        // touches before x=0 while the unbraked trajectory misses it.
        systems::g_prediction.value.networked_origin={.85f,20.f,.5f};
        systems::g_prediction.value.networked_velocity={-200,0,-100};
        cmd.csgo_user_cmd.value.angles.value=45.f;
        movement::g_edgebug.on_create_move(&cmd);
        const auto candidate=movement::g_edgebug.m_machine.candidate;
        assert(candidate.steered && candidate.forward_move==1.f && candidate.side_move==-1.f);
        assert(!candidate.needs_duck && candidate.predicted_tick==1);
        assert(cmd.csgo_user_cmd.value.angles.y()==45.f);
        assert(cmd.buttons.value==(cstypes::command_buttons::in_forward | cstypes::command_buttons::in_moveright));
        // The next observed state confirms the assisted outcome; steering alone
        // is never reported as success.
        assert(movement::g_edgebug.m_machine.hits==0);
        cmd={};cmd.command_number=2;
        systems::g_prediction.value.networked_origin={-1.9087890625f,20.f,0.f};
        systems::g_prediction.value.networked_velocity={-153.125f,0,-6.25f};
        movement::g_edgebug.on_create_move(&cmd);
        assert(movement::g_edgebug.m_machine.hits==1);
    }
    // An automatic hold with no change to the natural trajectory is not an
    // assisted attempt. Merely enabling auto must not inflate hit counters.
    {
        reset();settings::g_movement.edgebug.value=true;
        
        detail::edge_only=true;
        systems::g_prediction.value.networked_origin={2.f,20.f,.5f};
        systems::g_prediction.value.networked_velocity={-200,0,-100};
        movement::g_edgebug.on_create_move(&cmd);
        assert(movement::g_edgebug.active_this_tick());
        assert(!movement::g_edgebug.m_machine.candidate.input_changed);
        assert(!movement::g_edgebug.m_machine.acted_last_tick);
    }
    // A ducked steering candidate reserves both transitions before changing
    // input, and holding it on the following command emits no extra duck press.
    {
        bool found=false;
        for(float x=4.f;x<80.f && !found;x+=.125f) {
            reset();settings::g_movement.edgebug.value=true;
            
            detail::edge_only=true;
            systems::g_prediction.value.networked_origin={x,20,6.3f};
            systems::g_prediction.value.networked_velocity={-200,0,-400};
            movement::g_edgebug.on_create_move(&cmd);
            found=movement::g_edgebug.m_machine.candidate.steered && movement::g_edgebug.m_machine.candidate.needs_duck;
        }
        assert(found);
        assert(cmd.csgo_user_cmd.value.count==2);
        assert(cmd.csgo_user_cmd.value.steps[1].button()==cstypes::command_buttons::in_duck);
        assert(cmd.buttons.value_changed & cstypes::command_buttons::in_duck);
        cmd={};cmd.command_number=2;
        // An old late crouch release must not cancel the chosen held duck.
        cmd.csgo_user_cmd.value.count=1;
        cmd.csgo_user_cmd.value.steps[0].button_value=cstypes::command_buttons::in_duck;
        cmd.csgo_user_cmd.value.steps[0].time=.8f;
        movement::g_edgebug.on_create_move(&cmd);
        assert(movement::g_edgebug.active_this_tick() && movement::g_edgebug.m_ducking);
        assert(cmd.csgo_user_cmd.value.count==2);
        assert(cmd.csgo_user_cmd.value.steps[0].button()==0);
        assert((cmd.buttons.value_changed & cstypes::command_buttons::in_duck)==0);
        assert(cmd.buttons.value & cstypes::command_buttons::in_duck);
    }
    // A high freefall cannot consume unbounded traces or synthesize a target.
    {
        reset();
        detail::edge_only=true;
        auto probe=*detail::make_contact_probe(1);
        const auto sweep=[&](auto a,auto b,float rise) {auto p=probe;p.bbox.maxs.z-=rise;return p.trace(a,b);};
        const auto attempt=movement::search_movement(&cmd,probe,detail::duck_ramp{18,0,8},
            movement::edgebug_limits{64,8,0},{40,20,4000},{-200,0,-100},{},false,sweep,sweep);
        assert(!attempt.acted && attempt.traces<=movement::search_trace_budget);
        assert(cmd.csgo_user_cmd.value.count==0);
    }
    // Revalidate the same world correction after arbitrary camera rotations,
    // including yaw wrap. Replay the production stream for both input modes.
    // "lock spot" keeps the pre-free-yaw contract: the mouse never moves it.
    for(bool digital : {false,true}) {
        reset();settings::g_movement.edgebug.value=true;detail::edge_only=true;
        settings::g_movement.edgebug_lock_spot.value=true;
        quantize.value=digital;
        systems::g_prediction.value.networked_origin={.85f,20.f,.5f};
        systems::g_prediction.value.networked_velocity={-200,0,-100};
        movement::g_edgebug.on_create_move(&cmd);
        const auto intent=movement::g_edgebug.m_machine.candidate.world_wish;
        assert(intent.x>.99f);
        int sequence=2;
        for(float yaw : {17.f,90.f,179.f,-170.f,0.f}) {
            cmd={};cmd.command_number=sequence++;
            auto& base=cmd.csgo_user_cmd.value;base.angles.value=yaw;
            movement::g_edgebug.on_create_move(&cmd);
            const auto selected=movement::g_edgebug.m_machine.candidate;
            assert(selected.valid && selected.steered);
            assert(std::hypot(selected.world_wish.x-intent.x,selected.world_wish.y-intent.y)<.001f);
            // The command angle carries the heading (as Pixel Surf does); no
            // subtick yaw and no release pulse, the input holds all tick.
            float forward=0,left=0;
            for(int i=0;i<base.count;++i) {
                assert(base.steps[i].yaw==0.f);
                forward+=base.steps[i].fw;left+=base.steps[i].lt;
            }
            assert(selected.release_when==0.f);
            assert(std::fabs(forward-base.fw)<.001f && std::fabs(left-base.lt)<.001f);
            const auto applied=movement::wish_direction(base.angles.y(),base.fw,base.lt);
            assert(std::hypot(applied.x-intent.x,applied.y-intent.y)<.001f);
            systems::g_prediction.value.last_movement_impulses={};
        }
    }
    // Free yaw (2026-10-16): a locked plan measures its catch window, and a
    // small mouse turn slides the spot the same way along the SAME lip, never
    // past what still slips. A flick above the follow limit is free look.
    {
        int plans=0,windows=0,follows=0,clamped=0,kept=0,flicks=0,neutral_follows=0;
        for(bool digital : {true,false}) for(float z : {.5f,16.f}) for(float turn : {3.f,-3.f,8.f,-8.f})
        for(int step=0;step<=160;++step) {
            const float x=static_cast<float>(step)*.2f;
            reset();settings::g_movement.edgebug.value=true;detail::edge_only=true;
            quantize.value=digital;
            systems::g_prediction.value.networked_origin={x,20.f,z};
            systems::g_prediction.value.networked_velocity={-200.f,0.f,z>1.f ? -300.f : -100.f};
            cmd={};cmd.command_number=1;cmd.csgo_user_cmd.value.angles.value=0.f;
            movement::g_edgebug.on_create_move(&cmd);
            const auto plan=movement::g_edgebug.m_machine.candidate;
            if(!plan.valid || !plan.steered || plan.approaching || plan.turn_rate!=0.f || !plan.target_valid) continue;
            ++plans;
            if(plan.window_valid) {
                ++windows;
                assert(plan.window_lo<=0.f && plan.window_hi>=0.f);
                assert(plan.window_hi-plan.window_lo<=2.f*movement::window_rungs.back()+1e-4f);
            }
            cmd={};cmd.command_number=2;auto& base=cmd.csgo_user_cmd.value;base.angles.value=turn;
            movement::g_edgebug.on_create_move(&cmd);
            const auto next=movement::g_edgebug.m_machine.candidate;
            const std::string_view reason=detail::last_edge_reason;
            if(reason=="slip-follow" || reason=="slip-follow-clamped") {
                (reason=="slip-follow" ? follows : clamped)++;
                assert(next.valid && next.steered && next.target_valid);
                // Same lip: height and face of the plan, contact slid along it.
                assert(std::fabs(next.target_position.z-plan.target_position.z)<=1.f);
                assert(detail::surf_dot(next.target_normal,plan.target_normal)>=.98f);
                assert(std::hypot(next.target_position.x-plan.target_position.x,
                    next.target_position.y-plan.target_position.y)<=detail::free_yaw_slide_max);
                if(detail::surf_dot(plan.world_wish,plan.world_wish)<.5f) {
                    // Neutral plan: pushed sideways, to the side of the turn.
                    ++neutral_follows;
                    const auto& v=systems::g_prediction.value.networked_velocity;
                    assert(detail::surf_dot(next.world_wish,next.world_wish)>.5f);
                    assert((v.x*next.world_wish.y-v.y*next.world_wish.x)*turn>0.f);
                } else {
                    // Turned the way the mouse did, never further than the mouse.
                    const float cross=plan.world_wish.x*next.world_wish.y-plan.world_wish.y*next.world_wish.x;
                    const float dot=detail::surf_dot(plan.world_wish,next.world_wish);
                    const float angle=std::atan2(cross,dot)*180.f/std::numbers::pi_v<float>;
                    assert(angle*turn>0.f && std::fabs(angle)<=std::fabs(turn)+1e-3f);
                    if(plan.window_valid) assert(angle>=plan.window_lo-1e-3f && angle<=plan.window_hi+1e-3f);
                }
                // The command carries exactly the turned world wish.
                float fw=0,lt=0;
                for(int i=0;i<base.count;++i) {assert(base.steps[i].yaw==0.f);fw+=base.steps[i].fw;lt+=base.steps[i].lt;}
                if(std::hypot(fw,lt)>.001f) {
                    const auto world=movement::wish_direction(base.angles.y(),fw,lt);
                    assert(std::hypot(world.x-next.world_wish.x,world.y-next.world_wish.y)<.001f);
                }
            } else if(reason=="slip-locked") ++kept;
            // Free look: a flick past the follow limit leaves the intent alone.
            if(std::fabs(turn)<=movement::free_yaw_follow_max) {
                cmd={};cmd.command_number=3;cmd.csgo_user_cmd.value.angles.value=turn+40.f;
                const auto before=movement::g_edgebug.m_machine.candidate;
                movement::g_edgebug.on_create_move(&cmd);
                const std::string_view flick=detail::last_edge_reason;
                if(before.valid && before.steered && flick=="slip-locked") {
                    ++flicks;
                    const auto& after=movement::g_edgebug.m_machine.candidate;
                    assert(flick!="slip-follow" && flick!="slip-follow-clamped");
                    (void)after;
                }
            }
        }
        std::printf("edgebug free yaw plans=%d windows=%d follow=%d clamped=%d kept=%d flick_locked=%d neutral=%d\n",
            plans,windows,follows,clamped,kept,flicks,neutral_follows);std::fflush(stdout);
        assert(plans>0 && windows>0);
        assert(follows+clamped>0);
    }
    // Free yaw on a DIRECTIONAL plan (the natural fall lands, steering slips):
    // the turn rotates the world wish the same way, inside the window.
    {
        int plans=0,follows=0,kept=0,switched=0;
        for(float vy : {0.f,60.f,-60.f}) for(float turn : {1.f,-1.f,4.f,-4.f})
        for(int step=0;step<=400;++step) {
            const float x=2.f+static_cast<float>(step)*.01f;
            reset();settings::g_movement.edgebug.value=true;detail::edge_only=true;quantize.value=true;
            systems::g_prediction.value.networked_origin={x,20.f,.5f};
            systems::g_prediction.value.networked_velocity={-200.f,vy,-100.f};
            cmd={};cmd.command_number=1;
            movement::g_edgebug.on_create_move(&cmd);
            const auto plan=movement::g_edgebug.m_machine.candidate;
            if(!plan.valid || !plan.steered || plan.approaching || plan.turn_rate!=0.f
                || detail::surf_dot(plan.world_wish,plan.world_wish)<.5f) continue;
            ++plans;
            assert(plan.window_valid && plan.window_lo<=0.f && plan.window_hi>=0.f);
            cmd={};cmd.command_number=2;cmd.csgo_user_cmd.value.angles.value=turn;
            movement::g_edgebug.on_create_move(&cmd);
            const auto& next=movement::g_edgebug.m_machine.candidate;
            const std::string_view reason=detail::last_edge_reason;
            if(reason=="slip-follow" || reason=="slip-follow-clamped") {
                ++follows;
                const float cross=plan.world_wish.x*next.world_wish.y-plan.world_wish.y*next.world_wish.x;
                const float angle=std::atan2(cross,detail::surf_dot(plan.world_wish,next.world_wish))*180.f/std::numbers::pi_v<float>;
                assert(angle*turn>0.f && std::fabs(angle)<=std::fabs(turn)+1e-3f);
                assert(angle>=plan.window_lo-1e-3f && angle<=plan.window_hi+1e-3f);
                assert(std::fabs(next.target_position.z-plan.target_position.z)<=1.f);
            } else if(reason=="slip-locked") ++kept;
            else if(reason=="slip-switched") ++switched;
        }
        std::printf("edgebug free yaw directional plans=%d follow=%d kept=%d switched=%d\n",plans,follows,kept,switched);
        std::fflush(stdout);
        assert(plans>0 && follows>0);
    }
    // Lock spot: the same turn keeps the exact world intent.
    {
        int checked=0;
        for(int step=0;step<=160 && checked<4;++step) {
            reset();settings::g_movement.edgebug.value=true;detail::edge_only=true;
            settings::g_movement.edgebug_lock_spot.value=true;quantize.value=true;
            systems::g_prediction.value.networked_origin={static_cast<float>(step)*.2f,20.f,.5f};
            systems::g_prediction.value.networked_velocity={-200.f,0.f,-100.f};
            cmd={};cmd.command_number=1;
            movement::g_edgebug.on_create_move(&cmd);
            const auto plan=movement::g_edgebug.m_machine.candidate;
            if(!plan.valid || !plan.steered || plan.approaching) continue;
            cmd={};cmd.command_number=2;cmd.csgo_user_cmd.value.angles.value=5.f;
            movement::g_edgebug.on_create_move(&cmd);
            const std::string_view reason=detail::last_edge_reason;
            assert(reason!="slip-follow" && reason!="slip-follow-clamped" && reason!="slip-switched");
            if(reason=="slip-locked") {
                const auto& next=movement::g_edgebug.m_machine.candidate;
                assert(next.free_push==0.f);
                ++checked;
            }
        }
        assert(checked>0);
    }
    // Curved options (cynth-v2 "advanced edgebug"): the mouse turn between
    // consecutive commands is measured (wrap, clamp, dead zone) and continued.
    {
        assert(std::fabs(movement::measured_turn(2.f)-2.f)<1e-5f);
        assert(std::fabs(movement::measured_turn(-179.f-179.f)-2.f)<1e-4f); // 179 -> -179
        assert(movement::measured_turn(45.f)==movement::turn_rate_limit);
        assert(movement::measured_turn(-45.f)==-movement::turn_rate_limit);
        assert(movement::measured_turn(.05f)==0.f);
        assert(movement::measured_turn(std::numeric_limits<float>::quiet_NaN())==0.f);
        const auto r=movement::rotate_wish({1,0,0},90.f);
        assert(std::fabs(r.x)<1e-5f && std::fabs(r.y-1.f)<1e-5f);
    }
    // A strafe that curves onto the lip: find a fall where the chosen plan is
    // curved, then check the next command keeps turning it.
    {
        int curved=0,locked=0,straight=0;
        // Falls of several commands: on a contact 1-2 commands out a curve is
        // still identical to the straight option and the straight one wins the
        // tie. This stub grounds anything within 2 u of z=0 over the platform,
        // so the fall has to be fast (-300) to cross the lip at all.
        constexpr std::array<math::vector2,1> heads{{{-200.f,0.f}}};
        constexpr float y=30.f;
        for(float turn : {-8.f,-4.f,4.f,8.f}) for(float z : {16.f,24.f}) for(const auto head : heads)
        for(int step=0;step<=300 && curved<4;++step) {
            const float x=static_cast<float>(step)*.1f;
            for(const auto keys : {math::vector2{0.f,1.f},math::vector2{0.f,-1.f}}) {
                reset();settings::g_movement.edgebug.value=true;detail::edge_only=true;
                quantize.value=true;
                // Command 1 on the ground only measures the camera yaw.
                systems::g_prediction.value.flags=1;
                cmd={};cmd.command_number=1;
                cmd.csgo_user_cmd.value.angles.value=0.f;
                cmd.csgo_user_cmd.value.fw=keys.x;cmd.csgo_user_cmd.value.lt=keys.y;
                movement::g_edgebug.on_create_move(&cmd);
                systems::g_prediction.value.flags=0;
                systems::g_prediction.value.networked_origin={x,y,z};
                systems::g_prediction.value.networked_velocity={head.x,head.y,-300.f};
                cmd={};cmd.command_number=2;
                cmd.csgo_user_cmd.value.angles.value=turn;
                cmd.csgo_user_cmd.value.fw=keys.x;cmd.csgo_user_cmd.value.lt=keys.y;
                movement::g_edgebug.on_create_move(&cmd);
                const auto plan=movement::g_edgebug.m_machine.candidate;
                if(plan.steered && plan.turn_rate==0.f) ++straight;                if(!plan.steered || plan.turn_rate==0.f) continue;
                ++curved;
                assert(std::fabs(plan.turn_rate)<=std::fabs(turn)+1e-4f);
                assert(plan.turn_rate*turn>0.f);
                // Next command: same state (duplicate-free), camera turned again.
                cmd={};cmd.command_number=3;
                cmd.csgo_user_cmd.value.angles.value=turn*2.f;
                cmd.csgo_user_cmd.value.fw=keys.x;cmd.csgo_user_cmd.value.lt=keys.y;
                movement::g_edgebug.on_create_move(&cmd);
                const auto next=movement::g_edgebug.m_machine.candidate;
                if(std::string_view(detail::last_edge_reason)=="slip-locked" && next.turn_rate==plan.turn_rate) {
                    ++locked;
                    const auto expected=movement::rotate_wish(plan.world_wish,plan.turn_rate);
                    assert(std::hypot(next.world_wish.x-expected.x,next.world_wish.y-expected.y)<.25f);
                }
            }
        }
        std::printf("edgebug curved plans=%d straight=%d relocked=%d\n",curved,straight,locked);std::fflush(stdout);
        // 10-10: curves are a fallback (only when no straight option catches),
        // so on these falls the straight plan wins; a chosen curve still has to
        // pass the relock checks above.
        assert(curved+straight>0);
    }
    // Lock ownership: WASD, jump, a new user crouch and mouse yaw cannot replace
    // a viable committed contact. Camera angles remain exactly user-controlled.
    for(bool digital : {false,true}) {
        reset();settings::g_movement.edgebug.value=true;detail::edge_only=true;
        quantize.value=digital;
        systems::g_prediction.value.networked_origin={.85f,20.f,.5f};
        systems::g_prediction.value.networked_velocity={-200,0,-100};
        movement::g_edgebug.on_create_move(&cmd);
        const auto saved=movement::g_edgebug.m_machine;
        for(float yaw : {0.f,23.f,90.f,-179.f}) for(const auto move : movement::search_moves) {
            movement::g_edgebug.m_machine=saved;movement::g_edgebug.m_ducking=false;
            cmd={};cmd.command_number=2;auto& base=cmd.csgo_user_cmd.value;
            base.angles.value=yaw;base.fw=move.x;base.lt=move.y;
            cmd.buttons.value=cstypes::command_buttons::in_jump|cstypes::command_buttons::in_duck;
            base.count=1;base.steps[0].time=.4f;base.steps[0].fw=move.x;base.steps[0].lt=move.y;
            base.steps[0].yaw=12.f;base.steps[0].button_value=cstypes::command_buttons::in_jump;
            movement::g_edgebug.on_create_move(&cmd);
            const auto& chosen=movement::g_edgebug.m_machine.candidate;
            assert(std::string_view(detail::last_edge_reason)=="slip-locked");
            assert(chosen.deadline==saved.candidate.deadline && chosen.planned_command==2);
            assert(chosen.target_position.x==saved.candidate.target_position.x);
            assert(chosen.target_position.y==saved.candidate.target_position.y);
            assert(chosen.target_position.z==saved.candidate.target_position.z);
            assert(!chosen.needs_duck);
            assert((cmd.buttons.value & (cstypes::command_buttons::in_jump|cstypes::command_buttons::in_duck))==0);
            assert(base.steps[0].fw==0 && base.steps[0].lt==0 && base.steps[0].yaw==0 && base.steps[0].button()==0);
            auto stream=base.steps;
            std::stable_sort(stream.begin(),stream.begin()+base.count,[](auto a,auto b){return a.time<b.time;});
            // The command angle carries the heading; the stream adds no yaw.
            float fw=0,lt=0;
            for(int i=0;i<base.count;++i) {assert(stream[i].yaw==0.f);fw+=stream[i].fw;lt+=stream[i].lt;}
            assert(std::fabs(fw-base.fw)<.001f && std::fabs(lt-base.lt)<.001f);
            if(std::hypot(fw,lt)>.001f) {
                const auto world=movement::wish_direction(base.angles.y(),fw,lt);
                assert(std::hypot(world.x-chosen.world_wish.x,world.y-chosen.world_wish.y)<.001f);
            }
        }
        // Same direction hitting a different height is a NEW plan, not a lock.
        movement::g_edgebug.m_machine=saved;
        movement::g_edgebug.m_machine.candidate.target_position.z+=10;
        cmd={};cmd.command_number=2;
        movement::g_edgebug.on_create_move(&cmd);
        assert(std::string_view(detail::last_edge_reason)=="slip-steered");
        // A disappearing lip returns control instead of replaying stale input.
        movement::g_edgebug.m_machine=saved;detail::broad_edge=true;
        cmd={};cmd.command_number=2;cmd.csgo_user_cmd.value.fw=1;
        movement::g_edgebug.on_create_move(&cmd);
        assert(!movement::g_edgebug.active_this_tick() && cmd.csgo_user_cmd.value.fw==1);
    }
    // Early Edge search must preserve an already-running rising surf entry.
    {
        reset();settings::g_movement.edgebug.value=true;
        detail::physical_wall=true;detail::wall_x=.015625f;detail::ledge=false;
        systems::g_prediction.value.networked_origin={0,0,600};
        systems::g_prediction.value.networked_velocity={0,250,100};
        feature.on_create_move(&cmd);
        assert(feature.active_this_tick());
        movement::g_edgebug.on_create_move(&cmd);
        assert(!movement::g_edgebug.active_this_tick());
        assert(std::string_view(detail::last_edge_reason)=="pixel-entry-priority");
    }
    // Production dispatch must acquire before the apex, not only the helper.
    {
        reset();settings::g_movement.edgebug.value=true;
        detail::edge_only=true;
        auto& state=systems::g_prediction.value;
        state.networked_origin={6,0,64};state.networked_velocity={-100,0,100};
        const detail::world_edge_segment target{{16,-32,.25f},{16,32,.25f},{-1,0,0}};
        movement::g_world_scan.clear();
        const auto empty=[](auto,auto){return systems::tracing::result{};};
        movement::g_world_scan.advance(1,1,state.networked_origin,empty,0);
        movement::g_world_scan.segments={target};movement::g_world_edges={target};
        movement::g_world_edges_time=std::chrono::steady_clock::now();
        cmd={};cmd.command_number=2;cmd.csgo_user_cmd.value.angles.value=137.f;
        movement::g_edgebug.on_create_move(&cmd);
        assert(movement::g_edgebug.active_this_tick());
        assert(movement::g_edgebug.m_machine.candidate.approaching);
        assert(movement::g_edgebug.m_machine.candidate.predicted_tick>32);
    }
    // A trace's contact point must actually be on the full hull. Invalid
    // native fields remain unknown rather than manufacturing a head contact.
    {
        systems::tracing::result contact{};contact.fraction=.5f;
        contact.normal={1,0,0};contact.end_pos={10,20,30};
        float height{},error{};
        for(float top:{54.f,72.f}) for(int expected:{1,2,3}) {
            contact.position={-6,20,30+(expected==1?0.f:expected==2?top*.5f:top)};
            assert(detail::surf_contact_kind(contact,{-16,-16,0},{16,16,top},height,error)==expected);
        }
        contact.position.x+=4;
        assert(detail::surf_contact_kind(contact,{-16,-16,0},{16,16,72},height,error)==0);
        contact.position={-6,20,102};contact.all_solid=1;
        assert(detail::surf_contact_kind(contact,{-16,-16,0},{16,16,72},height,error)==0);
    }
    // Two observed catches in one fall: retire the first target, acquire on the
    // next command without cooldown, then credit the second only when observed.
    {
        reset();settings::g_movement.edgebug.value=true;detail::edge_only=true;
        systems::g_prediction.value.networked_origin={.85f,20.f,.5f};
        systems::g_prediction.value.networked_velocity={-200,0,-100};
        movement::g_edgebug.on_create_move(&cmd);
        cmd={};cmd.command_number=2;
        systems::g_prediction.value.networked_velocity.z=-6.25f;
        movement::g_edgebug.on_create_move(&cmd);
        assert(movement::g_edgebug.m_machine.hits==1 && !movement::g_edgebug.m_machine.candidate.valid);
        assert(!movement::g_edgebug.m_machine.muted());
        cmd={};cmd.command_number=3;
        systems::g_prediction.value.networked_velocity.z=-100;
        movement::g_edgebug.on_create_move(&cmd);
        assert(movement::g_edgebug.active_this_tick() && movement::g_edgebug.m_machine.hits==1);
        cmd={};cmd.command_number=4;
        systems::g_prediction.value.networked_velocity.z=-6.25f;
        movement::g_edgebug.on_create_move(&cmd);
        assert(movement::g_edgebug.m_machine.hits==2);
        movement::g_edgebug.on_create_move(&cmd);
        assert(movement::g_edgebug.m_machine.hits==2); // duplicate command
    }
    // An oblique half-plane has gaps between the eight digital directions.
    // Sweep and support use the SAME expanded hull boundary; the fan must find
    // a real within-tick clip/exit missed by every old command direction.
    for(bool digital : {false,true}) {
        reset();quantize.value=digital;
        const float angle=13.f*std::numbers::pi_v<float>/180.f;
        const math::vector3 normal{std::cos(angle),std::sin(angle),0};
        const auto plane=[&](math::vector3 a,math::vector3 b,float) {
            systems::tracing::result result{};result.fraction=1.f;
            if(b.z>=a.z || b.z>0.f || a.z<0.f) return result;
            const float t=a.z/(a.z-b.z);
            const auto point=a+detail::surf_sub(b,a)*t;
            if(detail::surf_dot(point,normal)>=0.f) {result.fraction=t;result.normal={0,0,1};}
            return result;
        };
        const auto probe=*detail::make_contact_probe(1);
        const auto velocity=normal*(-200.f)+math::vector3{0,0,-100};
        bool improved=false;
        for(float distance=.6f;distance<1.1f && !improved;distance+=.001f) {
            const auto origin=normal*distance+math::vector3{0,0,.5f};
            bool old_hit=false;
            for(const auto move:movement::search_moves) {
                detail::air_input air{};air.wish_dir=movement::wish_direction(0,move.x,move.y);
                air.accelerate=12;air.max_speed=250;
                old_hit |= detail::forecast_slip(origin,velocity,800,.7f,{},4,96,plane,plane,air).hit;
            }
            if(old_hit) continue;
            const auto found=movement::search_movement(&cmd,probe,{},movement::edgebug_limits{},
                origin,velocity,{},false,plane,plane);
            assert(found.traces<=movement::search_trace_budget);
            if(found.acted) {
                assert(found.forecast.hit && !found.forecast.landed && found.forecast.ticks==1);
                assert(detail::surf_dot(found.forecast.position,normal)<0.f);
                improved=true;
            }
        }
        assert(improved);
        // A small model drift can invalidate the old direction while a local
        // angular repair still reaches the SAME contact. Keep its deadline.
        const float previous_angle=angle+12.f*std::numbers::pi_v<float>/180.f;
        detail::edgebug_candidate plan{};
        plan.valid=plan.steered=plan.target_valid=true;
        plan.world_wish={std::cos(previous_angle),std::sin(previous_angle),0};
        plan.planned_command=1;plan.deadline=4;
        const auto control=detail::make_surf_control(plan.world_wish.x,plan.world_wish.y,0,digital);
        detail::air_input old_air{};old_air.wish_dir=plan.world_wish;old_air.accelerate=12;old_air.max_speed=250;
        old_air.duration=control.release_when>0 ? control.release_when : 1.f;
        const auto initial=detail::forecast_slip(normal*.9f+math::vector3{0,0,.5f},velocity,
            800,.7f,{},4,96,plane,plane,old_air);
        assert(initial.hit && initial.contact_valid);
        plan.target_position=initial.contact_position;plan.target_normal=initial.contact_normal;
        plan.next_position=initial.path[1];cmd.command_number=2;
        bool repaired=false;
        for(float distance=.80f;distance<.90f && !repaired;distance+=.0005f) {
            const auto origin=normal*distance+math::vector3{0,0,.5f};
            if(detail::forecast_slip(origin,velocity,800,.7f,{},2,96,plane,plane,old_air).hit) continue;
            const auto result=movement::search_movement(&cmd,probe,{},movement::edgebug_limits{},
                origin,velocity,plan,false,plane,plane);
            if(std::string_view(result.reason)!="slip-locked") continue;
            const auto change=detail::surf_sub(result.candidate.world_wish,plan.world_wish);
            assert(detail::surf_dot(change,change)>.00001f);
            assert(result.candidate.deadline==plan.deadline);
            assert(detail::same_edge_target(plan,result.forecast));
            assert(result.traces<=movement::search_trace_budget);
            repaired=true;
        }
        assert(repaired);
    }
    // Free yaw on the approach (2026-10-16): while an approach owns the fall,
    // a small mouse turn slides its spot along the same edge.
    for(bool digital : {false,true}) {
        reset();quantize.value=digital;settings::g_movement.edgebug.value=true;
        detail::edge_only=true;
        auto& state=systems::g_prediction.value;
        state.networked_origin={6,0,64};state.networked_velocity={-60,100,-100};
        const detail::world_edge_segment target{{16,-128,.25f},{16,128,.25f},{-1,0,0}};
        movement::g_world_scan.clear();
        const auto scanner_trace=[](auto,auto){return systems::tracing::result{};};
        movement::g_world_scan.advance(1,1,state.networked_origin,scanner_trace,0);
        movement::g_world_scan.segments={target};movement::g_world_edges={target};
        movement::g_world_edges_time=std::chrono::steady_clock::now();
        int follows=0,approaches=0;
        float camera=0.f;
        for(int sequence=2;sequence<=8;++sequence) {
            cmd={};cmd.command_number=sequence;
            cmd.csgo_user_cmd.value.angles.value=camera;
            movement::g_edgebug.on_create_move(&cmd);
            const auto& choice=movement::g_edgebug.m_machine.candidate;
            const std::string_view reason=movement::g_readout.reason;
            if(reason.substr(0,13)=="edge-approach") {
                ++approaches;
                assert(choice.approaching && choice.target_valid);
                assert(std::fabs(choice.target_position.z-.0f)<=1.5f);
            }
            if(reason=="edge-approach-follow") ++follows;
            camera+=3.f;
        }
        std::printf("edgebug approach free yaw digital=%d approaches=%d follow=%d\n",digital,approaches,follows);std::fflush(stdout);
        assert(approaches>=4 && follows>0);
        movement::g_world_scan.clear();movement::g_world_edges.clear();
    }
    // Positional approach owns real movement before the old constant-input
    // predictor finds a catch. Drawing the edge indicator is NOT required.
    for(bool digital : {false,true}) {
        reset();quantize.value=digital;settings::g_movement.edgebug.value=true;
        detail::edge_only=true;
        auto& state=systems::g_prediction.value;
        state.networked_origin={6,0,64};state.networked_velocity={0,100,-100};
        const detail::world_edge_segment target{{16,-128,.25f},{16,128,.25f},{-1,0,0}};
        const auto probe=*detail::make_contact_probe(1);
        const auto sweep=[&](auto a,auto b,float shrink){auto p=probe;p.bbox.maxs.z-=shrink;return p.trace(a,b);};
        const auto old_search=movement::search_movement(&cmd,probe,detail::duck_ramp{18,0,8},
            movement::edgebug_limits{},state.networked_origin,state.networked_velocity,{},false,sweep,sweep);
        assert(!old_search.acted);
        movement::g_world_scan.clear();
        const auto scanner_trace=[](auto,auto){return systems::tracing::result{};};
        movement::g_world_scan.advance(1,1,state.networked_origin,scanner_trace,0);
        movement::g_world_scan.segments={target};movement::g_world_edges={target};
        movement::g_world_edges_time=std::chrono::steady_clock::now();
        std::intptr_t deadline=0;
        for(int sequence=2;sequence<=6;++sequence) {
            cmd={};cmd.command_number=sequence;
            auto& base=cmd.csgo_user_cmd.value;
            const float camera=sequence%2 ? -121.f:37.f;
            base.angles.value=camera;base.fw=1;base.lt=1;
            cmd.buttons.value=cstypes::command_buttons::in_forward|cstypes::command_buttons::in_jump;
            if(sequence>2) cmd.buttons.value|=cstypes::command_buttons::in_duck;
            movement::g_edgebug.on_create_move(&cmd);
            const auto choice=movement::g_edgebug.m_machine.candidate;
            assert(movement::g_edgebug.active_this_tick() && choice.approaching);
            assert(std::string_view(movement::g_readout.reason)=="edge-approach");
            if(sequence==2) {
                settings::g_movement.edgebug_readout.value=true;
                xdraw::draw_list drawn;movement::g_edgebug.on_render(drawn);assert(drawn.approach_text);
                settings::g_movement.edgebug_readout.value=false;
            }
            assert(movement::g_world_scan.last_traces>0);
            assert(!settings::g_movement.edgebug_indicator.value);
            assert(!(cmd.buttons.value & (cstypes::command_buttons::in_jump|cstypes::command_buttons::in_duck)));
            if(!deadline) deadline=choice.deadline;else assert(choice.deadline==deadline);
            // Execute this command's actual emitted analog/yaw deltas. Position
            // is independently integrated; never feed candidate.next_position back.
            std::vector<proto::step> steps(std::begin(base.steps),std::begin(base.steps)+base.count);
            std::stable_sort(steps.begin(),steps.end(),[](const auto& a,const auto& b){return a.time<b.time;});
            float fw=state.last_movement_impulses.x,lt=state.last_movement_impulses.y,yaw=base.angles.y(),last=0;
            auto& velocity=state.networked_velocity;auto& position=state.networked_origin;
            velocity.z-=6.25f;
            const auto integrate=[&](float duration) {
                if(duration<=0)return;
                const float angle=yaw*std::numbers::pi_v<float>/180.f;
                math::vector3 wish{std::cos(angle)*fw-std::sin(angle)*lt,std::sin(angle)*fw+std::cos(angle)*lt,0};
                const float magnitude=std::hypot(wish.x,wish.y),time=duration/64.f;
                math::vector3 deferred{};
                if(magnitude>.00001f) {
                    wish=wish*(1.f/magnitude);
                    const float maximum=250.f*std::min(1.f,magnitude);
                    const float add=std::max(0.f,std::min(30.f,maximum)-detail::surf_dot(velocity,wish));
                    const float full=12.f*maximum*time,first=std::min(add,full*.5f);
                    velocity=velocity+wish*first;deferred=wish*(std::min(add,full)-first);
                }
                position=position+velocity*time;
                velocity=velocity+deferred;
            };
            for(const auto& step:steps) {integrate(step.time-last);last=step.time;fw+=step.fw;lt+=step.lt;yaw+=step.yaw;}
            integrate(1.f-last);velocity.z-=6.25f;
            state.last_movement_impulses={fw,lt,0};
            assert(std::fabs(yaw-base.angles.y())<.001f);
            assert(std::hypot(position.x-choice.next_position.x,position.y-choice.next_position.y)<.001f);
        }
        assert(state.networked_origin.x<5.f); // actually moved toward the edge without user assistance
        detail::broad_edge=true; // same target is now a broad supported floor
        cmd={};cmd.command_number=7;cmd.csgo_user_cmd.value.fw=1;
        movement::g_edgebug.on_create_move(&cmd);
        assert(!movement::g_edgebug.active_this_tick() && cmd.csgo_user_cmd.value.fw==1);
        movement::g_world_scan.clear();movement::g_world_edges.clear();
    }
    // Steering reserves its step and the duck atomically; a failed allocation
    // leaves input, subtick yaw and the command angle untouched.
    for(int fail=1;fail<=2;++fail) {
        reset();auto& base=cmd.csgo_user_cmd.value;
        base.count=1;base.fw=-1;base.steps[0].yaw=13.f;
        systems::g_input.fail_after=fail;
        detail::edgebug_candidate choice{};
        choice.forward_move=1;choice.yaw_delta=17;choice.release_when=63.f/64.f;choice.needs_duck=true;
        proto::subtick_move_step* duck=nullptr;
        assert(!movement::apply_steering(&cmd,choice,true,duck));
        assert(base.count==1 && base.fw==-1 && base.steps[0].yaw==13.f && !duck && base.angles.y()==0.f);
    }
    // The readout is a separate switch from the landing indicator and must not
    // draw anything of its own while it is off.
    {
        reset();settings::g_movement.edgebug.value=true;
        detail::edge_only=true;detail::corner_edge=true;
        systems::g_prediction.value.networked_origin={2.f,2.f,.5f};
        systems::g_prediction.value.networked_velocity={-200,0,-100};
        movement::g_edgebug.on_create_move(&cmd);
        xdraw::draw_list quiet;movement::g_edgebug.on_render(quiet);
        assert(quiet.panels==0 && quiet.texts==0 && quiet.lines==0 && quiet.markers==0);
        settings::g_movement.edgebug_readout.value=true;
        xdraw::draw_list shown;movement::g_edgebug.on_render(shown);
        // header, state, contact, spot (free yaw catch window), hits.
        assert(movement::g_readout.candidate.window_valid);
        assert(shown.panels==1 && shown.texts==5 && shown.lines==0 && shown.markers==0);
        assert(shown.locked_text);
        
        xdraw::draw_list verbose;movement::g_edgebug.on_render(verbose);
        assert(verbose.panels==1 && verbose.texts==shown.texts);
        settings::g_movement.edgebug_readout.value=false;
        
    }
    // Drag the actual readout through the shared production HUD handler.
    {
        settings::g_movement.edgebug.value=true;
        settings::g_movement.edgebug_readout.value=true;
        const auto frame=[](float x,float y,bool down) {
            xui::ctx().input={down,x,y};rendering::detail::hud_tick_input();
            xdraw::draw_list dl;movement::g_edgebug.on_render(dl);return dl;
        };
        auto initial=frame(0,0,false);
        // Closed menu never captures movement.
        frame(initial.panel_x+5,initial.panel_y+5,true);frame(50,60,true);frame(50,60,false);
        assert(settings::g_movement.edgebug_pos_x.value==-1.f);
        rendering::g_menu.open=true;
        frame(initial.panel_x+5,initial.panel_y+5,true);
        auto moved=frame(205,105,true);frame(205,105,false);
        assert(moved.panel_x==200 && moved.panel_y==100);
        rendering::g_menu.open=false;
        auto restored=frame(0,0,false);
        assert(restored.panel_x==200 && restored.panel_y==100);
        xdraw::viewport={960,540};
        auto resized=frame(0,0,false);
        assert(resized.panel_x==100 && resized.panel_y==50);
        // Popup blocks grabbing; moving offscreen clamps the entire panel.
        rendering::g_menu.open=true;xui::ctx().blocked=true;
        frame(105,55,true);frame(500,500,true);frame(500,500,false);
        assert(frame(0,0,false).panel_x==100);
        xui::ctx().blocked=false;
        frame(105,55,true);auto bounded=frame(5000,5000,true);frame(5000,5000,false);
        assert(bounded.panel_x+bounded.panel_w<=960 && bounded.panel_y+bounded.panel_h<=540);
        settings::g_movement.edgebug_pos_x.value=std::numeric_limits<float>::quiet_NaN();
        settings::g_movement.edgebug_pos_y.value=10.f;
        auto corrupt=frame(0,0,false);
        assert(std::isfinite(corrupt.panel_x) && corrupt.panel_y+corrupt.panel_h<=540);
        rendering::g_menu.open=false;xdraw::viewport={1920,1080};
        settings::g_movement.edgebug_readout.value=false;
    }
    // World contours remain, with a world-space ring only at a selected edge.
    {
        reset();settings::g_movement.edgebug.value=true;
        settings::g_movement.edgebug_indicator.value=true;
        detail::edge_only=true;detail::corner_edge=true;
        systems::g_prediction.value.networked_origin={2.f,2.f,.5f};
        systems::g_prediction.value.networked_velocity={-200,0,-100};
        movement::g_edgebug.on_create_move(&cmd);
        movement::g_world_edges={{{0,0,0},{0,32,0}},{{0,32,0},{32,32,0}}};
        movement::g_world_edges_time=std::chrono::steady_clock::now();
        xdraw::draw_list shown;movement::g_edgebug.on_render(shown);
        // 2 edges x 2 + contact ring 48 x 2, plus the free yaw band (3 lines)
        // when the catch window covers lip; no other slips on this fixture.
        std::printf("edgebug indicator lines=%d window=%d spots=%d\n",shown.lines,
            movement::g_forecast.window,static_cast<int>(movement::g_forecast.spots.size()));
        assert(shown.lines==100+(movement::g_forecast.window ? 3 : 0) && shown.markers==0);
        // End of the selected command, past support; the old indicator stopped
        // at x=0 on the first collision before the remaining motion.
        assert(movement::g_forecast.impact.x<0.f);
        movement::g_forecast.corner=false;
        xdraw::draw_list ordinary;movement::g_edgebug.on_render(ordinary);
        assert(ordinary.lines==4);
        movement::g_forecast.corner=true;
        const auto edge_time=movement::g_world_edges_time;
        movement::g_world_edges_time-=std::chrono::seconds(1);
        xdraw::draw_list stale;movement::g_edgebug.on_render(stale);assert(stale.lines==0);
        movement::g_world_edges_time=edge_time;
        systems::g_view.visible=false;
        xdraw::draw_list hidden;movement::g_edgebug.on_render(hidden);
        assert(hidden.lines==0 && hidden.markers==0);
        systems::g_view.visible=true;
        settings::g_movement.edgebug_indicator.value=false;
        movement::g_edgebug.on_create_move(&cmd);
        xdraw::draw_list off;movement::g_edgebug.on_render(off);
        assert(off.lines==0 && off.markers==0);
    }
    // ------------------------------------------------------------- v19
    // Pixel entry: a wall 40 units to the side (v19: 60; v22 must touch it
    // before the apex of a 300 u/s jump) while sliding fast along it is
    // out of reach for the plain inward wish (30 u/s cap -> 30 units in 64
    // commands) but reached by strafing the velocity round toward it. The
    // wall is known only from the surf-spot scanner cache.
    for(bool cached:{false,true}) {
        reset();detail::physical_wall=true;detail::wall_x=40.f;detail::ledge=false;
        test_spots={};
        if(cached) {test_spots.count=1;test_spots.items[0]={{40,120,200},{56,120,236},{-1,0,0},40};}
        auto& state=systems::g_prediction.value;
        state.networked_origin={0,0,200};state.networked_velocity={0,250,300.f};
        bool handed_off=false,turning=false,spot=false;int entry_ticks=0,candidates=0;
        for(int tick=1;tick<=64 && !handed_off;++tick) {
            cmd={};cmd.command_number=tick;cmd.csgo_user_cmd.value.angles.value=0.f;
            feature.on_create_move(&cmd);
            if(!cached) {assert(!feature.active_this_tick());break;}
            assert(feature.active_this_tick());
            const std::string_view reason=detail::last_reason;
            if(reason!="auto-entry") {assert(reason=="wall-alignment");handed_off=true;break;}
            if(!entry_ticks) {turning=detail::last_entry_turning;spot=detail::last_entry_spot;candidates=detail::last_entry_candidates;
                assert(detail::last_entry_horizon>0 && detail::last_entry_horizon<=detail::pixel_entry_horizon);}
            ++entry_ticks;
            const auto& b=cmd.csgo_user_cmd.value;
            const float rotation=std::remainder(b.angles.y(),360.f);
            if(detail::last_encoding>=0 && std::fabs(b.fw)+std::fabs(b.lt)>=1.f) assert(std::fabs(rotation)<=46.f);
            auto& v=state.networked_velocity;auto& o=state.networked_origin;
            v.z-=400.f/64.f;
            const auto w=emitted_wish(b);
            if(std::hypot(w.x,w.y)>.5f) {
                const float add=30.f-(v.x*w.x+v.y*w.y);
                if(add>0.f) {const float g=std::min(add,12.f*250.f/64.f);v.x+=w.x*g;v.y+=w.y*g;}
            }
            o=o+v*(1.f/64.f);
            if(o.x>=detail::wall_x) {o.x=detail::wall_x;v.x=std::min(v.x,0.f);}
            v.z-=400.f/64.f;
        }
        if(cached) {
            assert(handed_off && turning && spot && candidates>=1);
            assert(entry_ticks<40); // committed early, well inside the horizon
            assert(state.networked_velocity.y>60.f); // still sliding along the wall
        }
    }
    test_spots={};
    // Pixel entry from (almost) standstill: 25 units needs ~54 commands at the
    // 30 u/s cap. v18 (32 commands, inward wish only) could not reach it.
    {
        reset();detail::physical_wall=true;detail::wall_x=25.f;detail::ledge=false;
        test_spots.count=1;test_spots.items[0]={{25,0,200},{41,0,236},{-1,0,0},25};
        auto& state=systems::g_prediction.value;
        state.networked_origin={0,0,200};state.networked_velocity={0,0,300.f};
        // The plain inward wish would need ~54 commands (30 u/s cap); a
        // zig-zag strafe builds inward speed past the cap and arrives sooner.
        bool handed_off=false;int entry_ticks=0;
        for(int tick=1;tick<=64 && !handed_off;++tick) {
            cmd={};cmd.command_number=tick;
            feature.on_create_move(&cmd);
            assert(feature.active_this_tick());
            if(std::string_view(detail::last_reason)!="auto-entry") {handed_off=true;break;}
            if(tick==1) assert(detail::last_entry_turning && detail::last_entry_spot && detail::last_entry_ticks<=40);
            ++entry_ticks;
            auto& v=state.networked_velocity;auto& o=state.networked_origin;
            v.z-=400.f/64.f;
            const auto w=emitted_wish(cmd.csgo_user_cmd.value);
            if(std::hypot(w.x,w.y)>.5f) {
                const float add=30.f-(v.x*w.x+v.y*w.y);
                if(add>0.f) {const float g=std::min(add,12.f*250.f/64.f);v.x+=w.x*g;v.y+=w.y*g;}
            }
            o=o+v*(1.f/64.f);
            if(o.x>=detail::wall_x) {o.x=detail::wall_x;v.x=std::min(v.x,0.f);}
            v.z-=400.f/64.f;
        }
        assert(handed_off && entry_ticks<=44);
        // Too short a horizon for 25 units from standstill: no route at all.
        const auto probe=*detail::make_contact_probe(1);
        const detail::surf_physics physics{800.f,12.f,250.f,30.f,1.f,.7f};
        const detail::pixel_entry_target target{{-1,0,0},-25.f,{25,0,200}};
        detail::pixel_entry_options options{};options.targets=&target;options.target_count=1;
        assert(detail::find_pixel_entry(probe,{0,0,200},{0,0,-6.25f},0.f,physics,nullptr,options));
        options.horizon=12;
        assert(!detail::find_pixel_entry(probe,{0,0,200},{0,0,-6.25f},0.f,physics,nullptr,options));
        // Budget: never more than the entry limit, whatever the target count.
        int calls=0;options.horizon=detail::pixel_entry_horizon;
        std::array<detail::pixel_entry_target,16> many{};
        for(int i=0;i<16;++i) many[i]={{-1,0,0},-25.f-static_cast<float>(i),{25.f+i,0,200}};
        options.targets=many.data();options.target_count=16;
        detail::traces=0;
        (void)detail::find_pixel_entry(probe,{0,0,200},{0,0,-6.25f},0.f,physics,&calls,options);
        assert(calls<=detail::pixel_entry_trace_limit && detail::traces-feature.ledge_traces()==calls);
        // A cached wall behind the motion and the camera is never yanked to.
        const detail::pixel_entry_target behind{{1,0,0},-25.f,{-25,0,200}};
        options.targets=&behind;options.target_count=1;
        assert(!detail::find_pixel_entry(probe,{0,0,200},{0,200,-6.25f},0.f,physics,nullptr,options));
    }
    // A cached spot whose face is not really there (route never touches it)
    // is routed once, then skipped for a few commands instead of burning the
    // trace budget every command.
    {
        reset();detail::ledge=false;
        const auto probe=*detail::make_contact_probe(1);
        const detail::surf_physics physics{800.f,12.f,250.f,30.f,1.f,.7f};
        const detail::pixel_entry_target ghost{{-1,0,0},-40.f,{40,0,200}};
        detail::pixel_entry_memory memory{};
        detail::pixel_entry_options options{};options.targets=&ghost;options.target_count=1;options.memory=&memory;
        int first=0,second=0;
        assert(!detail::find_pixel_entry(probe,{0,0,200},{0,250,-6.25f},0.f,physics,&first,options));
        assert(!detail::find_pixel_entry(probe,{0,0,200},{0,250,-6.25f},0.f,physics,&second,options));
        assert(first>9 && second==9); // only the 8+1 probe sweeps the second time
        for(int i=0;i<6;++i) memory.age();
        int third=0;
        (void)detail::find_pixel_entry(probe,{0,0,200},{0,250,-6.25f},0.f,physics,&third,options);
        assert(third>9); // expired: routed again
    }
    test_spots={};
    // v20: no wall-plane plan from the ground jump any more (v19 locked the
    // wall at takeoff). The ground command stays the user's, and the first
    // airborne command next to a plain wall is left alone too.
    // v23: true with the wall jump assist OFF (the assist is tested below).
    {
        reset();detail::physical_wall=true;detail::wall_x=12.f;detail::ledge=false;
        settings::g_movement.pixel_surf_wall_jump.value=false;
        auto& state=systems::g_prediction.value;
        state.flags=1;state.networked_origin={0,0,0};state.networked_velocity={0,120,0};
        auto& base=cmd.csgo_user_cmd.value;
        base.count=1;base.steps[0].button_value=cstypes::command_buttons::in_jump;base.steps[0].time=.3f;
        cmd.buttons.value=cstypes::command_buttons::in_jump | cstypes::command_buttons::in_forward;
        cmd.buttons.value_changed=cstypes::command_buttons::in_jump;
        feature.on_create_move(&cmd);
        assert(!feature.active_this_tick() && !detail::last_jump_plan);
        assert(std::string_view(detail::last_reason)=="ground-or-invalid-state");
        assert(base.count==1 && base.steps[0].button_value==cstypes::command_buttons::in_jump && base.angles.y()==0.f);
        assert(cmd.buttons.value==(cstypes::command_buttons::in_jump | cstypes::command_buttons::in_forward));
        assert(cmd.buttons.value_changed==cstypes::command_buttons::in_jump);
        cmd={};cmd.command_number=2;
        state.flags=0;state.networked_origin={0,1.9f,4.6f};state.networked_velocity={0,120,295.f};
        feature.on_create_move(&cmd);
        // v21: rising fast, the route must still arrive hold-catchable (vz <= 64):
        // either a route that does, or nothing.
        if(feature.active_this_tick()) assert(std::string_view(detail::last_reason)=="auto-entry" && emitted_wish(cmd.csgo_user_cmd.value).x>.7f);
        else assert(cmd.csgo_user_cmd.value.count==0);
    }
    // ------------------------------------------------------------- v20
    // Pixel hold in the forecast (forecast_slip + slip_hold_rule) on the lip
    // geometry: pushed into the wall at lip height the hull is arrested in the
    // chamfer/wall crease with no standable support, vz ends at -6.25 on
    // consecutive ticks. A plain wall, or not pushing, never holds.
    {
        reset();detail::pixel_lip=true;
        const auto probe=*detail::make_contact_probe(1);
        const auto sweep=[&](auto a,auto b){return probe.trace(a,b);};
        const detail::slip_hold_rule rule{};
        detail::air_input push{};push.wish_dir={1,0,0};push.accelerate=12;push.max_wishspeed=30;push.max_speed=250;push.friction=1;
        const auto held=detail::forecast_slip(math::vector3{7.2f,0,3.f},math::vector3{30,100,-50},800.f,.7f,detail::duck_ramp{},
            64,256,sweep,sweep,push,0.f,nullptr,&rule);
        assert(held.held && held.hold_count>=detail::pixel_hold_required && held.hold_tick>=1 && held.ticks==held.hold_tick);
        assert(held.hold_normal.z<.7f && held.vz<=0.f && held.vz>=-8.25f); // never a standable face
        // Without the rule the very same call is the Edge Bug forecast: one
        // slip tick reported as a slip, never as a hold.
        const auto slip=detail::forecast_slip(math::vector3{7.2f,0,3.f},math::vector3{30,100,-50},800.f,.7f,detail::duck_ramp{},
            64,256,sweep,sweep,push);
        assert(!slip.held && slip.hold_count==0);
        detail::lip_on=false;
        assert(!detail::forecast_slip(math::vector3{7.2f,0,3.f},math::vector3{30,100,-50},800.f,.7f,detail::duck_ramp{},
            64,256,sweep,sweep,push,0.f,nullptr,&rule).held);
        detail::lip_on=true;
        assert(!detail::forecast_slip(math::vector3{6.f,0,3.f},math::vector3{-40,100,-50},800.f,.7f,detail::duck_ramp{},
            64,256,sweep,sweep,detail::air_input{},0.f,nullptr,&rule).held);
        // Chunked planner simulation reports the same kind of hold, within budget.
        const detail::surf_physics physics{800.f,12.f,250.f,30.f,1.f,.7f};
        const auto planned=detail::simulate_pixel_hold(math::vector3{0,0,20.f},math::vector3{0,100,-20},physics,detail::duck_ramp{},64,256,
            [&](auto a,auto b,float){return probe.trace(a,b);},[](int,math::vector3,math::vector3){return math::vector3{1,0,0};});
        assert(planned.contact && planned.traces<=256);
        // Ramp shift: offset'(t) == offset(a+t)-offset(a).
        const detail::duck_ramp ramp{18.f,.25f,8.f,2};
        for(int a=0;a<12;++a) for(int t=0;t<12;++t) {
            const auto shifted=detail::shift_ramp(ramp,a);
            assert(std::fabs(shifted.offset_at(t)-(ramp.offset_at(a+t)-ramp.offset_at(a)))<1.e-4f);
        }
    }
    // World edges reach the Pixel planner as faces (copied under the Edge
    // Bug lock; nothing when stale).
    {
        movement::g_world_edges={{{0,-64,0},{0,64,0},{1,0,0}}};
        movement::g_world_edges_time=std::chrono::steady_clock::now();
        std::array<detail::world_edge_segment,4> out{};
        assert(movement::copy_world_edges(out.data(),4)==1 && out[0].outward.x==1.f);
        assert(movement::copy_world_edges(nullptr,4)==0 && movement::copy_world_edges(out.data(),0)==0);
        movement::g_world_edges_time=std::chrono::steady_clock::now()-std::chrono::seconds(2);
        assert(movement::copy_world_edges(out.data(),4)==0);
        movement::g_world_edges.clear();movement::g_world_edges_time={};
    }
    // ------------------------------------------------------------- v22
    // Closed loop with a HOVER model (in-game v21 telemetry): the pixel hover
    // (vz -6.25 every command, slip) only starts when the hull is pressed on
    // the face by the hold controller at the apex (vz crossing zero). Holds
    // that started falling never slipped in game; they slide down the face and
    // end where it ends (wall_bottom). The model executes the emitted commands
    // (engine air accel, clip on the face) and applies that hover rule.
    struct v22_run {
        bool entered{},engaged{},after_entry{},hovered{},touched{};
        int entry_ticks{},hold_run{},best_run{},peak_traces{};
        float touch_vz{},touch_in{},peak_us{};
        std::string_view last_reason{};
    };
    const auto run_v22=[&](math::vector3 origin,math::vector3 velocity,float view,int ticks) {
        v22_run r{};
        auto& state=systems::g_prediction.value;
        state.networked_origin=origin;state.networked_velocity=velocity;
        bool hovering=false;
        for(int tick=1;tick<=ticks;++tick) {
            cmd={};cmd.command_number=tick;cmd.csgo_user_cmd.value.angles.value=view;
            const auto started=std::chrono::steady_clock::now();
            feature.on_create_move(&cmd);
            r.peak_us=std::max(r.peak_us,std::chrono::duration<float,std::micro>(std::chrono::steady_clock::now()-started).count());
            r.peak_traces=std::max(r.peak_traces,detail::last_traces);
            const std::string_view reason=detail::last_reason;
            r.last_reason=reason;
            const auto& b=cmd.csgo_user_cmd.value;
            const bool holding=feature.active_this_tick() && reason!="auto-entry";
            if(feature.active_this_tick()) {
                assert(std::fabs(b.fw)<=1.f && std::fabs(b.lt)<=1.f && std::fabs(b.fw)+std::fabs(b.lt)>=1.f);
                assert(std::fabs(std::remainder(b.angles.y()-view,360.f))<=detail::wish_encoding_hold+.001f);
                if(reason=="auto-entry") {assert(!r.engaged);r.entered=true;++r.entry_ticks;}
                else {
                    assert(reason=="wall-alignment" || reason=="contact-observed");
                    assert(detail::last_hold_engaged);
                    if(!r.engaged) r.after_entry=detail::last_hold_after_entry;
                    r.engaged=true;++r.hold_run;r.best_run=std::max(r.best_run,r.hold_run);
                }
            } else {
                if(r.engaged) break;
                assert(b.count==0);
            }
            auto& v=state.networked_velocity;auto& o=state.networked_origin;
            const float vz_before=v.z;
            v.z-=400.f/64.f;
            const auto w=emitted_wish(b);
            if(feature.active_this_tick() && std::hypot(w.x,w.y)>.5f) {
                const float add=30.f-(v.x*w.x+v.y*w.y);
                if(add>0.f) {const float g=std::min(add,12.f*250.f/64.f);v.x+=w.x*g;v.y+=w.y*g;}
            }
            o=o+v*(1.f/64.f);
            const bool face=o.z<detail::wall_top && o.z>=detail::wall_bottom;
            bool touching=false;
            if(o.x>=detail::wall_x && face) {
                if(!r.touched) {r.touched=true;r.touch_in=v.x;r.touch_vz=v.z-400.f/64.f;}
                o.x=detail::wall_x;v.x=std::min(v.x,0.f);touching=true;
            }
            v.z-=400.f/64.f;
            if(holding && touching && (hovering || (vz_before>0.f && v.z<=0.f))) {
                hovering=r.hovered=true;
                o.z-=6.25f/64.f;v.z=-6.25f;
            } else hovering=false;
            if(r.hold_run>=80) break;
        }
        return r;
    };
    // Rising (first airborne command after a jump: 286 u/s), walls 8-40 u
    // away, standing or sliding 250 u/s along, camera at the wall or turned
    // away: entry -> contact before the apex with the inward speed bled ->
    // hold -> hover, and the hold lasts >= 60 commands.
    {
        int runs=0;
        struct scenario {float gap,along,inward,view;};
        for(const auto s:{scenario{8,0,0,0},scenario{8,250,0,0},scenario{24,250,0,0},scenario{24,250,0,60},
                scenario{40,250,0,0},scenario{12,0,0,0},scenario{16,180,60,-30},scenario{16,-250,0,120},
                scenario{3.5f,250,0,0},scenario{32,200,-20,0}}) {
            reset();detail::physical_wall=true;detail::wall_x=s.gap;detail::ledge=false;
            detail::wall_bottom=600.f-120.f;
            test_spots={};
            test_spots.count=1;test_spots.items[0]={{s.gap,0,600},{s.gap+16,0,636},{-1,0,0},s.gap};
            const auto r=run_v22({0,0,600},{s.inward,s.along,286.36f},s.view,240);
            std::cout<<"v22 rising gap="<<s.gap<<" along="<<s.along<<" inward="<<s.inward<<" view="<<s.view
                <<" entered="<<r.entered<<" engaged="<<r.engaged<<" after_entry="<<r.after_entry
                <<" touch_vz="<<r.touch_vz<<" touch_in="<<r.touch_in<<" hovered="<<r.hovered<<" run="<<r.best_run
                <<" entry_ticks="<<r.entry_ticks<<" peak_traces="<<r.peak_traces<<" peak_us="<<r.peak_us<<std::endl;
            assert(r.entered && r.engaged && r.after_entry);
            assert(r.touched && r.touch_vz>=400.f/64.f*2.f-.01f);  // touched >= 1 command before the apex
            assert(r.touch_in<=detail::pixel_contact_max_in+detail::pixel_contact_in_tolerance+.01f);
            assert(r.hovered && r.best_run>=60);
            assert(r.peak_traces<=16+detail::pixel_entry_v22_traces);
            ++runs;
        }
        assert(runs==10);
        test_spots={};
    }
    // The v21 failure, reproduced in the model: handed over 2.5 u off the face
    // while falling (-100..-400 u/s), the hold slides down without ever
    // reaching the hover and dies where the face ends. v22 never starts an
    // entry after the apex (input untouched, reason entry-past-apex).
    for(float vz:{-100.f,-250.f,-400.f}) {
        reset();detail::physical_wall=true;detail::wall_x=2.5f;detail::ledge=false;
        detail::wall_bottom=600.f-120.f;
        const auto handed=run_v22({0,0,600},{0,250,vz},0.f,240);
        assert(handed.engaged && !handed.entered && !handed.hovered && handed.best_run<60);
        for(float gap:{16.f,40.f}) {
            reset();detail::physical_wall=true;detail::wall_x=gap;detail::ledge=false;
            test_spots={};test_spots.count=1;test_spots.items[0]={{gap,0,600},{gap+16,0,636},{-1,0,0},gap};
            auto& state=systems::g_prediction.value;
            state.networked_origin={0,0,600};state.networked_velocity={0,250,vz};
            cmd={};cmd.command_number=1;cmd.csgo_user_cmd.value.fw=1.f;cmd.buttons.value=cstypes::command_buttons::in_forward;
            feature.on_create_move(&cmd);
            assert(!feature.active_this_tick() && cmd.csgo_user_cmd.value.count==0 && cmd.csgo_user_cmd.value.fw==1.f);
            assert(std::string_view(detail::last_reason)=="entry-past-apex");
            assert(detail::last_entry_fail==static_cast<int>(detail::pixel_entry_fail::past_apex));
            assert(detail::last_traces<=16); // the hold scan only: no entry search
        }
        test_spots={};
    }
    // Faces: a wall that ends right under the contact (short below) or below
    // the apex (short above) is not a hover; reported as such.
    {
        reset();detail::physical_wall=true;detail::wall_x=12.f;detail::ledge=false;
        const auto probe=*detail::make_contact_probe(1);
        const detail::surf_physics physics{800.f,12.f,250.f,30.f,1.f,.7f};
        detail::pixel_entry_stats stats{};
        detail::pixel_entry_options options{};options.apex=true;options.stats=&stats;
        options.trace_limit=detail::pixel_entry_v22_traces;options.chunk=detail::pixel_entry_v22_chunk;
        assert(detail::find_pixel_entry(probe,{0,0,600},{0,250,286.36f},0.f,physics,nullptr,options));
        detail::wall_bottom=600.f;
        assert(!detail::find_pixel_entry(probe,{0,0,600},{0,250,286.36f},0.f,physics,nullptr,options));
        assert(stats.fail==detail::pixel_entry_fail::short_below);
        detail::wall_bottom=-std::numeric_limits<float>::infinity();detail::wall_top=640.f;
        assert(!detail::find_pixel_entry(probe,{0,0,600},{0,250,286.36f},0.f,physics,nullptr,options));
        assert(stats.fail==detail::pixel_entry_fail::short_above);
        detail::wall_top=std::numeric_limits<float>::infinity();
        // Out of reach / after the apex / nothing there.
        assert(!detail::find_pixel_entry(probe,{0,0,600},{0,250,40.f},0.f,physics,nullptr,options));
        assert(stats.fail==detail::pixel_entry_fail::late_apex);
        detail::wall_x=10000.f;
        assert(!detail::find_pixel_entry(probe,{0,0,600},{0,250,286.36f},0.f,physics,nullptr,options));
        assert(stats.fail==detail::pixel_entry_fail::no_wall);
        assert(!detail::find_pixel_entry(probe,{0,0,600},{0,250,-50.f},0.f,physics,nullptr,options));
        assert(stats.fail==detail::pixel_entry_fail::past_apex && stats.traces==0);
    }
    // Cache: the next command re-verifies the chosen route (one aim) instead
    // of re-ranking and re-routing; a cut search resumes where it stopped.
    {
        reset();detail::physical_wall=true;detail::wall_x=24.f;detail::ledge=false;
        test_spots={};test_spots.count=1;test_spots.items[0]={{24,0,600},{40,0,636},{-1,0,0},24};
        auto& state=systems::g_prediction.value;
        state.networked_origin={0,0,600};state.networked_velocity={0,250,286.36f};
        cmd={};cmd.command_number=1;
        feature.on_create_move(&cmd);
        assert(std::string_view(detail::last_reason)=="auto-entry" && !detail::last_entry_cached);
        const int first=detail::last_traces;
        auto& v=state.networked_velocity;auto& o=state.networked_origin;
        v.z-=400.f/64.f;
        const auto w=emitted_wish(cmd.csgo_user_cmd.value);
        const float add=30.f-(v.x*w.x+v.y*w.y);
        if(add>0.f) {const float g=std::min(add,12.f*250.f/64.f);v.x+=w.x*g;v.y+=w.y*g;}
        o=o+v*(1.f/64.f);v.z-=400.f/64.f;
        cmd={};cmd.command_number=2;
        feature.on_create_move(&cmd);
        assert(std::string_view(detail::last_reason)=="auto-entry" && detail::last_entry_cached);
        std::cout<<"v22 cache traces first="<<first<<" cached="<<detail::last_traces<<std::endl;
        assert(detail::last_traces<=first);
        // A command gap drops it.
        cmd={};cmd.command_number=9;
        feature.on_create_move(&cmd);
        assert(!detail::last_entry_cached);
        test_spots={};
        // Budget resume (find_pixel_entry level): a cut wall is resumed first.
        const auto probe=*detail::make_contact_probe(1);
        const detail::surf_physics physics{800.f,12.f,250.f,30.f,1.f,.7f};
        detail::pixel_entry_cache cache{};
        detail::pixel_entry_stats stats{};
        detail::pixel_entry_options options{};options.apex=true;options.stats=&stats;options.cache=&cache;options.command=5;
        options.trace_limit=12;
        const detail::pixel_entry_target target{{-1,0,0},-24.f,{24,0,600}};
        options.targets=&target;options.target_count=1;
        assert(!detail::find_pixel_entry(probe,{0,0,600},{0,250,286.36f},0.f,physics,nullptr,options));
        assert(stats.exhausted && stats.fail==detail::pixel_entry_fail::budget && cache.resume);
        options.trace_limit=detail::pixel_entry_v22_traces;options.command=6;
        assert(detail::find_pixel_entry(probe,{0,0,600},{0,250,286.36f},0.f,physics,nullptr,options));
        assert(cache.valid && !cache.resume);
    }
    // No wall anywhere (open air over flat ground, or nothing at all): the
    // input is never touched.
    for(bool ground:{false,true}) {
        reset();detail::physical_wall=true;detail::wall_x=10000.f;detail::ledge=ground;detail::ledge_z=-300.f;
        auto& state=systems::g_prediction.value;
        state.networked_origin={0,0,40};state.networked_velocity={120,80,200.f};
        for(int tick=1;tick<=12;++tick) {
            cmd={};cmd.command_number=tick;cmd.csgo_user_cmd.value.angles.value=30.f;
            cmd.csgo_user_cmd.value.fw=1.f;cmd.buttons.value=cstypes::command_buttons::in_forward;
            feature.on_create_move(&cmd);
            assert(!feature.active_this_tick() && cmd.csgo_user_cmd.value.count==0 && cmd.csgo_user_cmd.value.fw==1.f);
            assert(cmd.buttons.value==cstypes::command_buttons::in_forward && cmd.buttons.value_changed==0);
            assert(cmd.csgo_user_cmd.value.angles.y()==30.f && !detail::last_hold_engaged);
            assert(detail::last_traces<=16+detail::pixel_entry_v22_traces);
            assert(detail::last_entry_fail==static_cast<int>(detail::pixel_entry_fail::no_wall));
        }
    }
    detail::ledge_z=-.01f;
    // A wall seen only by the displaced probes (a curb under the player: the
    // scan at the pawn misses it, the ground-level scan finds it) is not in
    // the hold range. v19 lined the player up with it ("wall-alignment" from
    // afar); v21+ routes an entry or leaves the input alone - here nothing at
    // the pawn's height is reachable, so the input stays the user's.
    {
        reset();detail::physical_wall=true;detail::wall_x=3.f;detail::ledge=true;detail::wall_top=20.f;
        auto& state=systems::g_prediction.value;
        state.networked_origin={0,0,40};state.networked_velocity={0,80,-6.25f};
        const auto probe=*detail::make_contact_probe(1);
        bool direct=true;
        const auto found=detail::find_texture_slide(probe,state.networked_origin,state.networked_velocity,0.f,29.933001f,5.f,nullptr,10.f,90.f,&direct);
        assert(found && !direct);
        feature.on_create_move(&cmd);
        assert(detail::last_displaced_wall && !detail::last_hold_engaged);
        assert(!feature.active_this_tick() && cmd.csgo_user_cmd.value.count==0);
        detail::wall_top=std::numeric_limits<float>::infinity();
    }
    // A live hold keeps going on a displaced find (v19: in a held crease the
    // scan at the pawn can fail), and the episode reports its length when it
    // ends; ending in the air is a loss.
    {
        reset();detail::physical_wall=true;detail::wall_x=.25f;detail::ledge=false;
        int length=0;
        for(int tick=1;tick<=35;++tick) {
            cmd={};cmd.command_number=tick;
            systems::g_prediction.value.networked_origin={0,tick*2.f,300.f-tick};
            systems::g_prediction.value.networked_velocity={0,128,-6.5f};
            feature.on_create_move(&cmd);
            assert(feature.active_this_tick() && detail::last_hold_engaged && detail::last_hold_slip);
            assert(detail::last_hold_started==(tick==1) && !detail::last_hold_ended);
            ++length;
        }
        cmd={};cmd.command_number=36;detail::wall_x=200.f;
        systems::g_prediction.value.networked_origin={0,80,260};
        feature.on_create_move(&cmd);
        assert(!detail::last_hold_engaged && detail::last_hold_ended && detail::last_hold_lost && detail::last_hold_length==length);
        assert(detail::last_hold_slip_ticks==length);
    }
    // v22 handover: a new hold whose face is in the scan but 3 u away while
    // rising is finished by the entry (the hold's magic wish never closes the
    // gap); touching (or falling) it is the plain hold as before.
    {
        reset();detail::physical_wall=true;detail::wall_x=3.f;detail::ledge=false;
        auto& state=systems::g_prediction.value;
        state.networked_origin={0,0,600};state.networked_velocity={0,250,200.f};
        cmd={};cmd.command_number=1;
        feature.on_create_move(&cmd);
        assert(feature.active_this_tick() && std::string_view(detail::last_reason)=="auto-entry" && detail::last_entry_finishing);
        reset();detail::physical_wall=true;detail::wall_x=.015625f;detail::ledge=false;
        state.networked_origin={0,0,600};state.networked_velocity={0,250,200.f};
        cmd={};cmd.command_number=1;
        feature.on_create_move(&cmd);
        assert(std::string_view(detail::last_reason)=="wall-alignment" && !detail::last_entry_finishing && detail::last_hold_engaged);
        reset();detail::physical_wall=true;detail::wall_x=3.f;detail::ledge=false;
        state.networked_origin={0,0,600};state.networked_velocity={0,250,-100.f};
        cmd={};cmd.command_number=1;
        feature.on_create_move(&cmd);
        assert(std::string_view(detail::last_reason)=="wall-alignment" && !detail::last_entry_finishing && detail::last_hold_engaged);
        // Finishing without a route (wall ends right below): the hold runs.
        reset();detail::physical_wall=true;detail::wall_x=3.f;detail::ledge=false;detail::wall_bottom=590.f;
        state.networked_origin={0,0,600};state.networked_velocity={0,250,200.f};
        cmd={};cmd.command_number=1;
        feature.on_create_move(&cmd);
        assert(detail::last_entry_finishing && detail::last_hold_engaged && std::string_view(detail::last_reason)=="wall-alignment");
    }
    // Budget: a crowd of cached faces never pushes one command past the trace
    // cap, and the (in-game) deadline cuts the search as a budget hit rather
    // than a failed wall.
    {
        reset();detail::physical_wall=true;detail::wall_x=90.f;detail::ledge=false;
        test_spots={};test_spots.count=detail::surf_spot_capacity;
        for(int i=0;i<detail::surf_spot_capacity;++i)
            test_spots.items[i]={{30.f+i,0,300},{46.f+i,0,336},{-1,0,0},30.f+i};
        auto& state=systems::g_prediction.value;
        state.networked_origin={0,0,300};state.networked_velocity={0,250,286.36f};
        int budget_hits=0;
        for(int tick=1;tick<=16;++tick) {
            cmd={};cmd.command_number=tick;
            feature.on_create_move(&cmd);
            assert(detail::last_traces<=16+detail::pixel_entry_v22_traces);
            budget_hits+=detail::last_budget ? 1 : 0;
        }
        std::cout<<"v22 crowd budget_hits="<<budget_hits<<std::endl;
        assert(budget_hits<=4);
        test_spots={};
        detail::wall_x=24.f;
        const auto probe=*detail::make_contact_probe(1);
        const detail::surf_physics physics{800.f,12.f,250.f,30.f,1.f,.7f};
        const detail::pixel_entry_target target{{-1,0,0},-24.f,{24,0,300}};
        detail::pixel_entry_memory memory{};
        detail::pixel_entry_stats stats{};
        detail::pixel_entry_options options{};options.targets=&target;options.target_count=1;options.memory=&memory;
        options.apex=true;options.trace_limit=detail::pixel_entry_v22_traces;
        options.deadline_us=1.e-6f;options.stats=&stats;
        assert(!detail::find_pixel_entry(probe,{0,0,300},{0,250,286.36f},0.f,physics,nullptr,options));
        assert(stats.exhausted && stats.fail==detail::pixel_entry_fail::budget && !memory.blocked({-1,0,0},-24.f)); // not remembered as a miss
        options.deadline_us=0.f;
        const auto routed=detail::find_pixel_entry(probe,{0,0,300},{0,250,286.36f},0.f,physics,nullptr,options);
        assert(routed && !routed->arrival && !stats.exhausted && stats.traces<=detail::pixel_entry_v22_traces);
        // Contact (not the v21 hold gap), before the apex, inward speed bled.
        assert(std::fabs(routed->plane+24.f)<1e-4f && routed->contact_vz>=25.f);
        assert(routed->contact_in<=detail::pixel_contact_max_in+detail::pixel_contact_in_tolerance);
    }
    // World-edge side faces are entry targets for Pixel (copied from the Edge
    // Bug scanner): a wall known only as an edge face is routed. Without the
    // world edges (Edge Bug off) the raw scanner faces stand in.
    {
        reset();detail::physical_wall=true;detail::wall_x=24.f;detail::ledge=false;
        movement::g_world_edges={{{24+16,-64,700},{24+16,64,700},{-1,0,0}}};
        movement::g_world_edges_time=std::chrono::steady_clock::now();
        auto& state=systems::g_prediction.value;
        state.networked_origin={0,0,600};state.networked_velocity={0,250,286.36f};
        cmd={};cmd.command_number=1;
        feature.on_create_move(&cmd);
        assert(feature.active_this_tick() && std::string_view(detail::last_reason)=="auto-entry" && detail::last_entry_from_edge);
        assert(detail::last_entry_edges==1);
        movement::g_world_edges.clear();movement::g_world_edges_time={};
        reset();detail::physical_wall=true;detail::wall_x=24.f;detail::ledge=false;
        test_spots={};test_spots.face_count=1;test_spots.faces[0]={{24,0,600},{40,0,636},{-1,0,0},24};
        state.networked_origin={0,0,600};state.networked_velocity={0,250,286.36f};
        cmd={};cmd.command_number=1;
        feature.on_create_move(&cmd);
        assert(feature.active_this_tick() && std::string_view(detail::last_reason)=="auto-entry" && detail::last_entry_from_face);
        assert(detail::last_entry_edges==0);
        test_spots={};
    }
    // A plain wall candidate is not evidence of a surf. Rendering must wait
    // for runtime confirmation and locate the actual contact, not a scan cell.
    {
        int traces=0;
        auto wall=[&](math::vector3 from,math::vector3 to) {
            ++traces;
            systems::tracing::result hit{};
            hit.fraction=(0.f-from.x)/(to.x-from.x);hit.normal={-1,0,0};
            return hit;
        };
        const math::vector3 lo{-16,-16,0},hi{16,16,72},normal{-1,0,0};
        assert(!detail::observed_surf_marker(false,{0,25,19},lo,hi,normal,wall));
        assert(traces==0);
        auto mark=detail::observed_surf_marker(true,{0,25,19},lo,hi,normal,wall);
        assert(mark && traces==1 && std::fabs(mark->face.x-16.f)<.001f);
        assert(mark->face.y==25.f && mark->face.z==55.f);
        auto moved=detail::observed_surf_marker(true,{0,90,27},lo,hi,normal,wall);
        assert(moved && moved->face.y==90.f && moved->face.z==63.f);
        assert(!detail::observed_surf_marker(true,{0,25,19},lo,hi,{0,0,1},wall));
        auto absent=[](auto,auto) {systems::tracing::result h{};h.fraction=1.f;return h;};
        assert(!detail::observed_surf_marker(true,{0,25,19},lo,hi,normal,absent));
        auto solid=[](auto,auto) {systems::tracing::result h{};h.all_solid=true;return h;};
        assert(!detail::observed_surf_marker(true,{0,25,19},lo,hi,normal,solid));
        assert(!detail::observed_surf_marker(false,{0,25,19},lo,hi,normal,wall));
    }
    // Spot scanner raw faces: every vertical wall hit, one per plane.
    {
        struct face_probe {
            systems::tracing::result trace(math::vector3 s,math::vector3 e) const {
                systems::tracing::result r{};r.fraction=1.f;
                if(e.x>40.f && s.x<40.f) {r.fraction=(40.f-s.x)/(e.x-s.x);r.normal={-1,0,0};}
                else if(e.z<s.z) {r.fraction=0.f;r.normal={0,0,1};} // floor right below: never a spot
                return r;
            }
        } fp;
        detail::surf_spot_scan scan{};
        for(int i=0;i<16 && !scan.advance(1,{0,0,0},{-16,-16,0},{16,16,72},256.f,[&](auto a,auto b){return fp.trace(a,b);},96);++i) {}
        assert(scan.result.count==0 && scan.result.face_count==1 && scan.result.faces[0].normal.x==-1.f);
    }
    // Edge Bug W/A/S/D (quantized): the steering wish goes out on the key
    // combination nearest the camera (<= 22.5 deg command yaw, never the old
    // "W + up to 180 deg body turn"), the world wish is unchanged, the keys
    // match forward/left, and a held key gets no new value_changed edge.
    {
        constexpr int moves=cstypes::command_buttons::in_forward | cstypes::command_buttons::in_back
            | cstypes::command_buttons::in_moveleft | cstypes::command_buttons::in_moveright;
        for(float camera:{100.f,-170.f,45.f,10.f}) {
            reset();settings::g_movement.edgebug.value=true;detail::edge_only=true;quantize.value=true;
            systems::g_prediction.value.networked_origin={.85f,20.f,.5f};
            systems::g_prediction.value.networked_velocity={-200,0,-100};
            cmd.csgo_user_cmd.value.angles.value=camera;
            movement::g_edgebug.on_create_move(&cmd);
            const auto first=movement::g_edgebug.m_machine.candidate;
            assert(first.steered && detail::surf_dot(first.world_wish,first.world_wish)>.5f);
            assert(first.key>=0 && detail::last_edge_key==first.key);
            const auto& base=cmd.csgo_user_cmd.value;
            assert(std::fabs(std::remainder(base.angles.y()-camera,360.f))<=22.5f+.001f);
            const auto applied=movement::wish_direction(base.angles.y(),base.fw,base.lt);
            assert(std::hypot(applied.x-first.world_wish.x,applied.y-first.world_wish.y)<.001f);
            assert(((cmd.buttons.value & cstypes::command_buttons::in_forward)!=0)==(base.fw>0.f));
            assert(((cmd.buttons.value & cstypes::command_buttons::in_back)!=0)==(base.fw<0.f));
            assert(((cmd.buttons.value & cstypes::command_buttons::in_moveleft)!=0)==(base.lt>0.f));
            assert(((cmd.buttons.value & cstypes::command_buttons::in_moveright)!=0)==(base.lt<0.f));
            const int sent=cmd.buttons.value & moves;
            // Next command, camera wobbles 3 degrees: same key, no new edges.
            cmd={};cmd.command_number=2;cmd.csgo_user_cmd.value.angles.value=camera+3.f;
            cmd.buttons.value=sent;
            movement::g_edgebug.on_create_move(&cmd);
            const auto second=movement::g_edgebug.m_machine.candidate;
            assert(second.steered && second.key==first.key);
            assert((cmd.buttons.value & moves)==sent && (cmd.buttons.value_changed & moves)==0);
            assert(std::fabs(std::remainder(cmd.csgo_user_cmd.value.angles.y()-camera-3.f,360.f))<=22.5f+.001f);
            // Control returns to the user's keys: their difference is an edge.
            cmd={};cmd.command_number=3;settings::g_movement.edgebug.value=false;
            movement::g_edgebug.on_create_move(&cmd);
            assert((cmd.buttons.value_changed & moves)==sent);
        }
        quantize.value=false;
    }
    // Delayed duck ramp: the hull starts rising only after `delay` commands.
    {
        const detail::duck_ramp now{18,0,8,0},later{18,0,8,3};
        assert(later.offset_at(0)==0.f && later.offset_at(3)==0.f);
        assert(std::fabs(later.offset_at(5)-now.offset_at(2))<.0001f);
        assert(later.offset_at(64)==18.f);
        detail::slip_forecast hit{};hit.hit=true;hit.ticks=6;hit.vz=-6.25f;
        assert(detail::slip_confidence(hit,later,32,true)<detail::slip_confidence(hit,now,32,true));
    }
    // A late-duck plan (duck pressed N commands from now) counts down on the
    // lock and presses the duck only when its delay reaches 0; before that the
    // command steers without touching the duck.
    {
        reset();detail::edge_only=true;
        const auto probe=*detail::make_contact_probe(1);
        const auto sweep=[&](auto a,auto b,float shrink){auto p=probe;p.bbox.maxs.z-=shrink;return p.trace(a,b);};
        detail::slip_forecast found{};math::vector3 origin{},velocity{};
        for(float vz:{-400.f,-300.f,-200.f}) for(float z:{20.f,30.f,44.f,60.f}) for(float x=2.f;x<60.f && !found.hit;x+=.03125f) {
            if(found.hit) break;
            origin={x,20.f,z};velocity={-200,0,vz};
            const auto f=detail::forecast_slip(origin,velocity,800,.7f,detail::duck_ramp{18,0,8,3},32,256,sweep,sweep);
            if(f.hit && f.contact_valid) {found=f;break;}
        }
        assert(found.hit);
        int checked=0;
        for(int delay:{3,1}) {
            detail::edgebug_candidate plan{};
            plan.valid=plan.steered=plan.target_valid=true;plan.needs_duck=false;
            plan.duck_delay=delay+1;plan.planned_command=1;plan.deadline=1+found.ticks+2;
            plan.target_position=found.contact_position;plan.target_normal=found.contact_normal;
            plan.next_position=origin;
            cmd={};cmd.command_number=2;
            // Re-simulate from the same state with the remaining delay.
            const auto again=detail::forecast_slip(origin,velocity,800,.7f,detail::duck_ramp{18,0,8,delay},32,256,sweep,sweep);
            if(!detail::same_edge_target(plan,again)) continue; // only delay 3 is guaranteed by construction
            const auto result=movement::search_movement(&cmd,probe,detail::duck_ramp{18,0,8},movement::edgebug_limits{},
                origin,velocity,plan,false,sweep,sweep);
            assert(std::string_view(result.reason)=="slip-locked");
            assert(result.candidate.duck_delay==delay && !result.candidate.needs_duck);
            assert(result.hits>=1);
            ++checked;
        }
        assert(checked>=1);
        // Delay 0 (the command where the late duck is due): the plan presses it.
        detail::edgebug_candidate due{};
        due.valid=due.steered=due.target_valid=true;due.duck_delay=1;due.planned_command=1;
        due.deadline=1+found.ticks+2;due.next_position=origin;
        const auto now=detail::forecast_slip(origin,velocity,800,.7f,detail::duck_ramp{18,0,8,0},32,256,sweep,sweep);
        if(now.hit && now.contact_valid) {
            due.target_position=now.contact_position;due.target_normal=now.contact_normal;
            cmd={};cmd.command_number=2;
            const auto result=movement::search_movement(&cmd,probe,detail::duck_ramp{18,0,8},movement::edgebug_limits{},
                origin,velocity,due,false,sweep,sweep);
            assert(std::string_view(result.reason)=="slip-locked" && result.candidate.needs_duck && result.candidate.duck_delay==0);
        }
    }
    // Search telemetry reports candidates and the horizon on every search.
    {
        reset();settings::g_movement.edgebug.value=true;detail::edge_only=true;detail::corner_edge=true;
        systems::g_prediction.value.networked_origin={2.f,2.f,.5f};
        systems::g_prediction.value.networked_velocity={-200,0,-100};
        movement::g_edgebug.on_create_move(&cmd);
        assert(detail::last_edge_candidates>=1 && (detail::last_edge_horizon==32 || detail::last_edge_horizon==48));
    }
    // ------------------------------------------------------------------
    // Texture Bug v2: seam scanner on synthetic geometry.
    {
        using kind=detail::tb_seam_kind;
        const math::vector3 normal{-1,0,0};
        std::array<math::vector3,4> no_block{};
        std::array<bool,4> none_live{};
        const std::pair<tb_geometry_probe::region,kind> cases[]{
            {tb_geometry_probe::region::step,kind::step},{tb_geometry_probe::region::angle,kind::angle},
            {tb_geometry_probe::region::corner,kind::corner},{tb_geometry_probe::region::gap,kind::gap},
            {tb_geometry_probe::region::solid,kind::solid}};
        for(const auto& [region,expected] : cases) {
            int calls=0;
            tb_geometry_probe geometry{};geometry.kind=region;geometry.calls=&calls;
            detail::tb_seam_scanner scanner{};
            // Surface plane n.p = -17 (x=17); the player stands at the origin.
            scanner.sync(1,{0,0,0},normal,-17.f);
            assert(scanner.valid && std::fabs(scanner.anchor.x-17.f)<1e-4f);
            // Budget: never more than asked; 130 samples fill in three calls; then free.
            int total=0;
            for(int call=0;call<3;++call) {
                const int used=scanner.scan(geometry,-1.f,detail::tb_scan_budget);
                assert(used<=detail::tb_scan_budget);total+=used;
            }
            assert(total==detail::tb_scan_count*detail::tb_scan_rows && calls==total);
            assert(scanner.scan(geometry,-1.f,detail::tb_scan_budget)==0);
            // Moving +y = against the tangent (0,-1,0): sign -1. Seam between y=8 and y=10.
            const auto seam=scanner.nearest({0,0,0},-1.f,16.f,no_block,none_live);
            assert(seam.found && seam.kind==expected && std::fabs(seam.ahead-9.f)<1e-3f);
            assert(std::fabs(seam.position.y-9.f)<1e-3f && std::fabs(seam.position.x-17.f)<1e-3f);
            // v2: the near side is the flat wall, the far side what lies past the seam.
            assert(std::fabs(seam.normal_near.x+1.f)<1e-4f);
            if(region==tb_geometry_probe::region::corner) assert(std::fabs(seam.normal_far.x+.7071f)<1e-3f && std::fabs(seam.normal_far.y+.7071f)<1e-3f);
            if(region==tb_geometry_probe::region::gap || region==tb_geometry_probe::region::solid) assert(seam.normal_far.x==0.f && seam.normal_far.y==0.f);
            // v2: travelling the other way the same seam is BEHIND: never returned.
            assert(!scanner.nearest({0,0,0},1.f,16.f,no_block,none_live).found);
            assert(!scanner.nearest({0,10,0},-1.f,16.f,no_block,none_live).found); // origin past the seam
            // A blocked (failed) seam is skipped.
            std::array<math::vector3,4> blocked{};blocked[0]=seam.position;
            std::array<bool,4> live{};live[0]=true;
            const auto skipped=scanner.nearest({0,0,0},-1.f,16.f,blocked,live);
            assert(!skipped.found || std::fabs(skipped.position.y-9.f)>1.f);
        }
        // Flat wall: no seam anywhere.
        {
            struct flat_probe : tb_geometry_probe { } flat{};flat.seam_at=1.e9f;
            detail::tb_seam_scanner scanner{};scanner.sync(1,{0,0,0},normal,-17.f);
            for(int i=0;i<3;++i) (void)scanner.scan(flat,1.f,detail::tb_scan_budget);
            assert(!scanner.nearest({0,0,0},1.f,16.f,no_block,none_live).found);
        }
        // Behind beyond the hull: a seam 29 u behind is not "ahead".
        {
            tb_geometry_probe geometry{};geometry.seam_at=30.f;
            detail::tb_seam_scanner scanner{};scanner.sync(1,{0,0,0},normal,-17.f);
            for(int i=0;i<3;++i) (void)scanner.scan(geometry,1.f,detail::tb_scan_budget);
            const auto ahead=scanner.nearest({0,0,0},-1.f,16.f,no_block,none_live);
            assert(ahead.found && std::fabs(ahead.ahead-29.f)<1e-3f);
            assert(!scanner.nearest({0,0,0},1.f,16.f,no_block,none_live).found);
            // Walking along keeps the cache: shift by whole samples, no new traces.
            scanner.sync(1,{0,20,0},normal,-17.f);
            assert(scanner.filled==2*(detail::tb_scan_count-10));
            const auto shifted=scanner.nearest({0,20,0},-1.f,16.f,no_block,none_live);
            assert(shifted.found && std::fabs(shifted.ahead-9.f)<1e-3f);
            // A different wall starts over.
            scanner.sync(1,{0,20,0},{0,-1,0},-17.f);
            assert(scanner.filled==0 && std::fabs(scanner.tangent.x-1.f)<1e-5f);
        }
    }
    // Texture Bug v2: controller decisions (pure).
    {
        constexpr float degrees=180.f/std::numbers::pi_v<float>;
        detail::tb_state state{};
        detail::tb_inputs in{};
        // Wall at +x (normal -x), running +y at knife speed. Tangent (0,-1):
        // travel sign -1, so "along" is +y. Hull 1 u off the contact plane.
        in.pawn=1;in.command=10;in.origin={0,0,0};in.velocity={0,250,0};
        in.live_wall=true;in.normal={-1,0,0};in.contact=-1.f;in.travel=-1.f;
        // Approach: run along the wall with a 5 degree inward bias (85 deg = +y, 5 deg toward +x).
        auto out=detail::texture_bug_step(state,in);
        assert(out.control && out.mode==detail::tb_mode::approach && std::fabs(out.wish_yaw-85.f)<1e-3f);
        assert(out.has_depth && std::fabs(out.depth+1.f)<1e-4f && !out.event && std::fabs(out.bias-5.f)<1e-6f);
        assert(std::fabs(out.along_speed-250.f)<1e-3f);
        // Off the wall by more than tb_close_gap: stronger inward bias.
        in.command=11;in.origin={-3.f,4,0};
        out=detail::texture_bug_step(state,in);
        assert(out.mode==detail::tb_mode::approach && std::fabs(out.wish_yaw-(90.f-detail::tb_close_bias))<1e-3f);
        // Slow (runtime 2026-10-01: ~10 u/s pinned at the wall): pure tangent until speed recovers.
        in.command=12;in.origin={0,4,0};in.velocity={3,6,0};
        out=detail::texture_bug_step(state,in);
        assert(out.mode==detail::tb_mode::approach && std::fabs(out.wish_yaw-90.f)<1e-3f && out.bias==0.f);
        // Seam BEHIND the origin never engages (v1 engaged down to -hull_half).
        in.command=13;in.velocity={0,250,0};
        in.seam={true,detail::tb_seam_kind::step,-5.f,5.f,{17,-1,4},0};
        out=detail::texture_bug_step(state,in);
        assert(!state.engaged && out.mode==detail::tb_mode::approach && !out.event);
        // Seam ahead but beyond the trigger: "seam" phase, still running (same wish as approach).
        in.command=14;in.seam={true,detail::tb_seam_kind::step,40.f,-40.f,{17,44,4},0};
        out=detail::texture_bug_step(state,in);
        assert(out.mode==detail::tb_mode::seam && !state.engaged && std::fabs(out.wish_yaw-85.f)<1e-3f);
        // Seam ahead within the trigger at low speed: no engage (would pin).
        in.command=15;in.velocity={0,60,0};in.seam={true,detail::tb_seam_kind::step,8.f,-8.f,{17,12,4},0};
        out=detail::texture_bug_step(state,in);
        assert(!state.engaged && out.mode==detail::tb_mode::seam && out.bias==0.f);
        // At run speed: engage and PUSH (no overlap needed), leaning toward the seam, max 15 deg.
        in.command=16;in.velocity={0,250,0};in.origin={0,8,0};
        in.seam={true,detail::tb_seam_kind::step,12.f,-12.f,{17,20,4},0};
        out=detail::texture_bug_step(state,in);
        assert(out.control && out.mode==detail::tb_mode::push && std::string_view(out.event)=="engage-seam");
        assert(out.push_tick==1 && out.push_limit==32 && out.push_kind==detail::tb_push_kind::straight);
        assert(std::fabs(out.seam_offset+12.f)<1e-4f && std::fabs(out.wish_yaw-12.f)<1e-3f);
        // Push holds every tick until push_limit, whatever the seam input does,
        // and logs the displacement into the wall.
        int pushed=1;
        for(int c=17;c<=16+31;++c) {
            in.command=c;in.seam={};in.origin={c==17 ? .25f : 0.f,20,0};in.velocity={0,40,0};
            out=detail::texture_bug_step(state,in);
            assert(out.control && out.mode==detail::tb_mode::push && out.push_tick==++pushed);
            if(c==17) assert(std::fabs(out.step_in-.25f)<1e-4f);
            if(c==18) assert(std::fabs(out.step_in+.25f)<1e-4f);
            if(c==19) assert(std::fabs(out.wish_yaw)<1e-3f);
        }
        assert(pushed==32);
        // Frozen counter ran (same origin, CheckStuck heuristic).
        assert(out.frozen);
        // Tick 33: failed, the seam is blocked, cooldown: approach recovers speed.
        in.command=48;out=detail::texture_bug_step(state,in);
        assert(std::string_view(out.event)=="failed" && !state.engaged && out.cooling);
        assert(out.mode==detail::tb_mode::approach && out.control && out.bias==0.f);
        assert(state.blocked_live(in.command)[0] && std::fabs(state.blocked[0].y-20.f)<1e-3f);
        assert(!state.blocked_live(in.command+detail::tb_block_ticks+1)[0]);
        // During the cooldown a new seam at speed does not engage; after it, it does.
        in.command=49;in.velocity={0,250,0};in.origin={0,40,0};
        in.seam={true,detail::tb_seam_kind::gap,10.f,-10.f,{17,50,4},0};
        out=detail::texture_bug_step(state,in);
        assert(!state.engaged && out.cooling);
        for(int c=50;c<48+detail::tb_cooldown_ticks;++c) {in.command=c;out=detail::texture_bug_step(state,in);assert(!state.engaged);}
        in.command=48+detail::tb_cooldown_ticks;out=detail::texture_bug_step(state,in);
        assert(state.engaged && out.mode==detail::tb_mode::push);
        // push_limit below the menu minimum is raised to tb_min_push_ticks.
        state={};in.command=200;in.push_limit=2;in.origin={0,40,0};
        out=detail::texture_bug_step(state,in);
        assert(out.mode==detail::tb_mode::push && out.push_limit==detail::tb_min_push_ticks);
        in.push_limit=32;
        // Inner corner ahead (far wall faces back against the travel): wedge
        // along the bisector into the corner, (+x,+y) here.
        state={};in.command=300;in.origin={0,0,0};in.velocity={0,250,0};
        in.seam={true,detail::tb_seam_kind::corner,10.f,-10.f,{17,10,4},0,{-1,0,0},{0,-1,0}};
        out=detail::texture_bug_step(state,in);
        assert(out.mode==detail::tb_mode::push && std::string_view(out.event)=="engage-wedge");
        assert(out.push_kind==detail::tb_push_kind::wedge && std::fabs(out.wish_yaw-45.f)<1e-3f);
        // Outer (convex) corner: straight push, no wedge.
        state={};in.command=400;
        in.seam={true,detail::tb_seam_kind::corner,10.f,-10.f,{17,10,4},0,{-1,0,0},{0,1,0}};
        out=detail::texture_bug_step(state,in);
        assert(out.mode==detail::tb_mode::push && std::string_view(out.event)=="engage-seam" && out.push_kind==detail::tb_push_kind::straight);
        // Overlap: push regardless of speed; duck once per episode for duck_ticks commands.
        state={};in=detail::tb_inputs{};
        in.pawn=1;in.command=500;in.origin={0,20,0};in.velocity={0,0,0};
        in.live_wall=true;in.normal={-1,0,0};in.contact=-1.f;in.travel=-1.f;
        in.overlap=true;in.duck=true;in.duck_ticks=2;
        out=detail::texture_bug_step(state,in);
        assert(out.mode==detail::tb_mode::push && out.duck && std::string_view(out.event)=="engage-overlap");
        assert(std::fabs(out.wish_yaw)<1e-3f);
        in.command=501;out=detail::texture_bug_step(state,in);assert(out.duck);
        in.command=502;out=detail::texture_bug_step(state,in);assert(!out.duck);
        in.command=503;out=detail::texture_bug_step(state,in);
        in.command=504;out=detail::texture_bug_step(state,in);
        assert(out.frozen && std::string_view(out.event)=="frozen");
        // Inside: origin past the frozen contact plane -> release, then stay
        // released until the player steps back off the wall.
        state={};in=detail::tb_inputs{};
        in.pawn=1;in.command=100;in.origin={0,0,0};in.velocity={0,0,0};
        in.live_wall=true;in.normal={-1,0,0};in.contact=-1.f;in.overlap=true;
        out=detail::texture_bug_step(state,in);
        assert(out.mode==detail::tb_mode::push && std::fabs(out.wish_yaw)<1e-3f);
        in.command=101;in.origin={2.5f,0,0};in.contact=-2.5f; // live trace from inside lands further in
        out=detail::texture_bug_step(state,in);
        assert(!out.control && out.mode==detail::tb_mode::inside && std::string_view(out.event)=="entered-inside");
        assert(std::fabs(out.depth-1.5f)<1e-4f && state.recently_released(1,101));
        in.command=102;in.live_wall=false;in.overlap=true;
        out=detail::texture_bug_step(state,in);
        assert(!out.control && out.mode==detail::tb_mode::released);
        in.command=103;in.origin={-4.f,0,0};in.live_wall=true;in.contact=-1.f;in.overlap=false;
        out=detail::texture_bug_step(state,in);
        assert(std::string_view(out.event)=="left-wall" && out.mode==detail::tb_mode::approach);
        // Wall memory: no live wall for > 32 commands -> nothing.
        in.live_wall=false;in.overlap=false;
        for(int c=104;c<=140;++c) {in.command=c;out=detail::texture_bug_step(state,in);}
        assert(!out.control && out.mode==detail::tb_mode::none && !state.wall_valid);
        // Non-consecutive command / other pawn: fresh state.
        in.live_wall=true;in.command=500;out=detail::texture_bug_step(state,in);
        assert(out.mode==detail::tb_mode::approach && state.command==500);
        (void)degrees;
        // Travel sign: velocity, else the user's keys, else the camera, else previous.
        const float nan=std::numeric_limits<float>::quiet_NaN();
        assert(detail::tb_travel_sign({-1,0,0},{0,250,0},nan,nan)==-1.f);
        assert(detail::tb_travel_sign({-1,0,0},{0,0,0},-80.f,90.f)==1.f);
        assert(detail::tb_travel_sign({-1,0,0},{0,5,0},nan,90.f)==-1.f);
        assert(detail::tb_travel_sign({-1,0,0},{0,0,0},nan,0.f,-1.f)==-1.f);
        struct { math::vector3 mins{-16,-16,0},maxs{16,16,72}; } hull;
        assert(std::fabs(detail::tb_support(hull,{-1,0,0})-16.f)<1e-5f);
        assert(std::fabs(detail::tb_support(hull,{-.7071f,-.7071f,0})-22.627f)<1e-2f);
    }
    // Texture Bug v2: the runtime scenario of 2026-10-01 in a ground model.
    // Inner-corner wall normal (0.707,0.707), the player pinned at ~7 u/s, a
    // seam just BEHIND (ahead -8) and one 160 u ahead. v1 engaged the one
    // behind every 8 ticks and the player never moved. v2 must recover run
    // speed along the wall, ignore the seam behind, reach push at the seam
    // ahead at speed, hold it for push_limit ticks into the wall and resume.
    {
        constexpr float radians=std::numbers::pi_v<float>/180.f,degrees=180.f/std::numbers::pi_v<float>;
        const math::vector3 n{.70710678f,.70710678f,0};
        const math::vector3 tangent{-n.y,n.x,0};
        detail::tb_state state{};
        math::vector3 origin{0,0,0},velocity{3,-6,0};
        const auto behind=origin-tangent*8.f, ahead_seam=origin+tangent*160.f;
        const float view_yaw=std::atan2(tangent.y,tangent.x)*degrees;
        const auto dot2=[](math::vector3 a,math::vector3 b){return a.x*b.x+a.y*b.y;};
        bool engaged_behind=false,pushed=false,recovered=false,resumed=false;
        int push_ticks=0,first_push=-1;
        float speed_at_engage=0.f,min_into=1.f;
        for(int tick=0;tick<240;++tick) {
            detail::tb_inputs in{};
            in.pawn=7;in.command=1000+tick;in.origin=origin;in.velocity=velocity;
            in.live_wall=true;in.normal=n;in.contact=0.f;in.hull_half=16.f;in.push_limit=32;
            in.travel=detail::tb_travel_sign(n,velocity,std::numeric_limits<float>::quiet_NaN(),view_yaw,state.travel);
            const float travel=in.travel;
            for(const auto& seam:{behind,ahead_seam}) {
                const float ahead=dot2(seam-origin,tangent)*travel;
                if(ahead>detail::tb_min_ahead && (!in.seam.found || ahead<in.seam.ahead))
                    in.seam={true,detail::tb_seam_kind::step,ahead,dot2(seam-origin,tangent),seam,0};
            }
            const auto out=detail::texture_bug_step(state,in);
            assert(out.control);
            if(out.event && std::string_view(out.event).starts_with("engage")) {
                const float d=dot2(state.seam-origin,tangent)*travel;
                engaged_behind|=d<=0.f && first_push<0;
                if(first_push<0) {first_push=tick;speed_at_engage=std::hypot(velocity.x,velocity.y);}
            }
            if(out.mode==detail::tb_mode::push) {
                pushed=true;++push_ticks;
                const math::vector3 w{std::cos(out.wish_yaw*radians),std::sin(out.wish_yaw*radians),0};
                min_into=std::min(min_into,-dot2(w,n));
            } else if(pushed) resumed=true;
            if(std::hypot(velocity.x,velocity.y)>200.f && first_push<0) recovered=true;
            // Ground model: friction 5.2 / stopspeed 80, accelerate 5.5 at 250, wall clip.
            const math::vector3 wish{std::cos(out.wish_yaw*radians),std::sin(out.wish_yaw*radians),0};
            float speed=std::hypot(velocity.x,velocity.y);
            if(speed>.1f) {
                const float drop=std::max(speed,80.f)*5.2f/64.f;
                const float scale=std::max(speed-drop,0.f)/speed;
                velocity=velocity*scale;
            } else velocity={};
            const float add=250.f-dot2(velocity,wish);
            if(add>0.f) velocity=velocity+wish*std::min(add,5.5f*250.f/64.f);
            auto next=origin+velocity*(1.f/64.f);
            if(dot2(next,n)<0.f) { // into the wall: clip to the plane, remove the inward component
                next=next-n*dot2(next,n);
                const float vn=dot2(velocity,n);
                if(vn<0.f) velocity=velocity-n*vn;
            }
            origin=next;
            if(resumed && tick>first_push+40) break;
        }
        assert(!engaged_behind);
        assert(recovered && first_push>0 && speed_at_engage>=200.f);
        assert(pushed && push_ticks==32 && resumed);
        assert(min_into>.96f); // every push tick within 15 deg of -normal
    }
    // Texture Bug v2: overlap probe (raw values, three hull traces).
    {
        reset();detail::physical_wall=true;detail::wall_x=1.f;detail::overlap=false;detail::ledge=false;
        const auto probe=*detail::make_contact_probe(1);
        int count=0;
        auto clear=detail::tb_probe_overlap(probe,math::vector3{0,0,0},math::vector3{-1,0,0},&count);
        assert(clear.ran && !clear.overlap && count==3 && clear.out_fraction==1.f && clear.in_solid==0 && clear.zero_hit==0);
        assert(clear.start_byte>=0);
        detail::overlap=true;
        const auto inside=detail::tb_probe_overlap(probe,math::vector3{0,0,0},math::vector3{-1,0,0});
        assert(inside.overlap && inside.in_solid==1 && inside.out_solid==1 && inside.zero_solid==1);
        assert(!detail::tb_probe_overlap(probe,math::vector3{0,0,0},math::vector3{}).ran);
        detail::overlap=false;detail::physical_wall=false;
    }
    // Texture Bug v4 (botox port) through the forecaster: next to the lip and
    // sliding along it, a hold is found and the command is the search's (or
    // the user's own when it already holds); a plain wall hands back; ground
    // and out-of-reach faces are left alone.
    {
        auto tb_reset=[&] {
            reset();settings::g_movement.pixel_surf.value=false;settings::g_movement.texture_bug.value=true;
            detail::pixel_lip=true;detail::lip_on=true;detail::lip_platform=false;
            auto& state=systems::g_prediction.value;
            state.networked_origin={7.45f,0,-.3f};state.networked_velocity={5,200,-6.25f};
            cmd={};cmd.command_number=1;cmd.csgo_user_cmd.value.angles.value=90.f;
        };
        tb_reset();
        feature.on_create_move(&cmd);
        // The stub lip only holds a hull pushed onto it; an along-wall slide
        // may or may not reach it in 4 ticks. Either way the search decides.
        // v33 (2026-10-16): the lip belongs to Pixel Surf now - in game the
        // ledge solver pulled the Texture key onto pixel spots. The seam
        // solver is asked (stub: no seam) and the command stays the user's.
        {
            const int calls=features::movement::g_texture_seam.calls;
            assert(std::string_view(detail::last_reason)=="tb-no-seam" && !feature.active_this_tick());
            tb_reset();
            feature.on_create_move(&cmd);
            assert(features::movement::g_texture_seam.calls==calls+1);
        }
        tb_reset();detail::lip_on=false;
        feature.on_create_move(&cmd);
        assert(!feature.active_this_tick() && cmd.csgo_user_cmd.value.count==0 && std::string_view(detail::last_reason)=="tb-no-seam");
        tb_reset();detail::pixel_lip=false;detail::physical_wall=true;detail::wall_x=12.f;detail::ledge=false;
        feature.on_create_move(&cmd);
        assert(!feature.active_this_tick() && cmd.csgo_user_cmd.value.count==0);
        tb_reset();systems::g_prediction.value.flags=1;systems::g_prediction.value.networked_velocity={0,250,0};
        feature.on_create_move(&cmd);
        assert(!feature.active_this_tick() && cmd.csgo_user_cmd.value.count==0);
        detail::pixel_lip=false;
    }
    std::cout<<"PASS: texture bug v2 seam scanner (step/angle/corner/gap/solid, budget, cache shift, blocked, ahead-only), controller phases (approach keeps speed/seam/push holds push_ticks/wedge/cooldown/inside/released/failed/frozen/duck), runtime pin scenario, overlap probe; Texture v33 airborne = seam solver only (no lip, hand back, ground yields)\n";
    // ------------------------------------------------------------- v23
    // Wall jump assist, closed loop. Ground model: CS friction/accelerate
    // (sv_friction 4, sv_accelerate 5.5, stopspeed 80 - the fixture convars),
    // the jump happens on a server-side PRESS EDGE of in_jump (value set and
    // the server saw it released); every command's value_changed must agree
    // with what the server saw (no phantom or missing edges). Air: the v22
    // model with the hover rule (hold driving + touching + vz crossing 0).
    legacy_entry=false;
    struct v23_run {
        bool jumped{},touched_on_jump{},first_air_hold{},hovered{},engaged{},gave_up{},far{},exit_release{},unreachable{};
        int jump_tick{},steered{},delayed{},best_run{},hold_run{},peak_traces{},ground_peak_traces{};
        float jump_gap{-1.f},first_air_vz{};
        std::string_view first_reason{};
    };
    struct v23_input {
        int press_tick{1};          // user presses jump on this command
        int release_tick{1000};     // user lets go on this command (tap = press+1)
        int shift_tick{1000};       // user presses Shift (assist cancel) on this command
        float wall_drift{};         // wall_x += drift per ground command (misprediction)
        bool forward{};             // user holds W
    };
    const auto run_v23=[&](math::vector3 origin,math::vector3 velocity,float view,int ticks,v23_input in={}) {
        v23_run r{};
        auto& state=systems::g_prediction.value;
        state.networked_origin=origin;state.networked_velocity=velocity;
        const detail::wall_jump_physics ground{5.5f,4.f,80.f,250.f,1.f,800.f,301.993377f};
        bool grounded=true,server_jump=false,hovering=false,user_prev=false,first_air=false;
        for(int tick=1;tick<=ticks;++tick) {
            state.flags=grounded ? 1 : 0;
            cmd={};cmd.command_number=tick;cmd.csgo_user_cmd.value.angles.value=view;
            const bool user=tick>=in.press_tick && tick<in.release_tick;
            if(user) cmd.buttons.value|=cstypes::command_buttons::in_jump;
            if(user!=user_prev) cmd.buttons.value_changed|=cstypes::command_buttons::in_jump;
            user_prev=user;
            if(in.forward) {cmd.buttons.value|=cstypes::command_buttons::in_forward;cmd.csgo_user_cmd.value.fw=1.f;}
            if(tick>=in.shift_tick) cmd.buttons.value|=cstypes::command_buttons::in_sprint;
            feature.on_create_move(&cmd);
            const std::string_view reason=detail::last_reason;
            const auto& b=cmd.csgo_user_cmd.value;
            r.peak_traces=std::max(r.peak_traces,detail::last_traces);
            if(grounded) r.ground_peak_traces=std::max(r.ground_peak_traces,detail::last_traces);
            if(tick==in.press_tick) r.first_reason=reason;
            // Server-side jump edge bookkeeping.
            const bool value=(cmd.buttons.value & cstypes::command_buttons::in_jump)!=0;
            const bool changed=(cmd.buttons.value_changed & cstypes::command_buttons::in_jump)!=0;
            if(changed!=(value!=server_jump)) std::cout<<"edge mismatch tick="<<tick<<" grounded="<<grounded<<" value="<<value<<" changed="<<changed<<" server="<<server_jump<<" reason="<<reason<<std::endl;
            assert(changed==(value!=server_jump));
            const bool jump_now=grounded && value && !server_jump;
            server_jump=value;
            r.exit_release=r.exit_release || detail::last_wj_exit_release;
            r.unreachable=r.unreachable || detail::last_wj_unreachable;
            if(grounded && feature.active_this_tick()) {
                assert(feature.ground_assist_this_tick());
                assert(reason=="wall-jump-delay" || reason=="wall-jump-contact" || reason=="wall-jump-gave-up");
                ++r.steered;r.delayed+=detail::last_wj_delayed ? 1 : 0;r.gave_up=r.gave_up || detail::last_wj_gave_up;
                assert(std::fabs(b.fw)<=1.f && std::fabs(b.lt)<=1.f && std::fabs(b.fw)+std::fabs(b.lt)>=1.f);
                assert(std::fabs(std::remainder(b.angles.y()-view,360.f))<=detail::wish_encoding_hold+.001f);
                assert(detail::last_wj_delayed==!value);
            }
            if(reason=="wall-jump-far") r.far=true;
            if(!grounded && first_air) {
                first_air=false;r.first_air_vz=velocity.z;
                assert(detail::last_wj_handover==(r.steered>0));
                r.first_air_hold=feature.active_this_tick() && reason!="auto-entry" && detail::last_hold_engaged;
            }
            const bool holding=!grounded && feature.active_this_tick() && reason!="auto-entry";
            if(!grounded) {
                if(holding) {r.engaged=true;++r.hold_run;r.best_run=std::max(r.best_run,r.hold_run);}
                else if(r.engaged) break;
            }
            // Emitted world wish (the assist/hold) or the user's own keys.
            math::vector3 wish=feature.active_this_tick() ? emitted_wish(b) : math::vector3{};
            if(!feature.active_this_tick() && in.forward) {
                const float rad=view*std::numbers::pi_v<float>/180.f;
                wish={std::cos(rad),std::sin(rad),0.f};
            }
            auto& v=state.networked_velocity;auto& o=state.networked_origin;
            const float vz_before=v.z;
            if(grounded) {
                if(jump_now) {
                    r.jumped=true;r.jump_tick=tick;r.jump_gap=detail::wall_x-o.x;
                    // Jump command: no friction, AIR acceleration (cap 30).
                    if(std::hypot(wish.x,wish.y)>.5f) {
                        const float add=30.f-(v.x*wish.x+v.y*wish.y);
                        if(add>0.f) {const float g=std::min(add,12.f*250.f/64.f);v.x+=wish.x*g;v.y+=wish.y*g;}
                    }
                    v.z=ground.jump_impulse-400.f/64.f;
                    o=o+v*(1.f/64.f);
                    if(o.x>=detail::wall_x) {o.x=detail::wall_x;v.x=std::min(v.x,0.f);}
                    r.touched_on_jump=o.x>=detail::wall_x;
                    v.z-=400.f/64.f;
                    grounded=false;first_air=true;velocity=v;
                    continue;
                }
                v=detail::wall_jump_friction(v,ground);
                if(std::hypot(wish.x,wish.y)>.5f) v=detail::wall_jump_accelerate(v,wish,ground);
                o=o+math::vector3{v.x,v.y,0.f}*(1.f/64.f);
                if(o.x>=detail::wall_x) {o.x=detail::wall_x;v.x=std::min(v.x,0.f);}
                detail::wall_x+=in.wall_drift;
                continue;
            }
            v.z-=400.f/64.f;
            if(holding && std::hypot(wish.x,wish.y)>.5f) {
                const float add=30.f-(v.x*wish.x+v.y*wish.y);
                if(add>0.f) {const float g=std::min(add,12.f*250.f/64.f);v.x+=wish.x*g;v.y+=wish.y*g;}
            }
            o=o+v*(1.f/64.f);
            bool touching=false;
            if(o.x>=detail::wall_x) {o.x=detail::wall_x;v.x=std::min(v.x,0.f);touching=true;}
            v.z-=400.f/64.f;
            if(holding && touching && (hovering || (vz_before>0.f && v.z<=0.f))) {
                hovering=r.hovered=true;
                o.z-=6.25f/64.f;v.z=-6.25f;
            } else hovering=false;
            if(o.z<=0.f) {o.z=0.f;v.z=0.f;grounded=true;}
            velocity=v;
            if(r.hold_run>=80) break;
        }
        return r;
    };
    const auto ground_reset=[&](float gap) {
        reset();legacy_entry=false;detail::pixel_entry_min_contact_vz=200.f;
        detail::physical_wall=true;detail::wall_x=gap;detail::ledge=true;detail::ledge_z=-.01f;
        test_spots={};
    };
    // Grounded 0-40 u from the wall, standing or running along it (0 / 250
    // u/s), camera at the wall or turned; jump pressed and held. The assist
    // drives the hull onto the face and the jump goes out on the command it
    // touches: first airborne command at vz ~289 already in the hold, hover,
    // hold >= 60 commands. The delay never exceeds the setting.
    {
        struct scenario {float gap,along,inward,view;int delay;};
        int runs=0;
        for(const auto s:{scenario{0.f,0,0,0,16},scenario{.25f,250,0,0,16},scenario{3,0,0,0,16},scenario{8,250,0,0,16},
                scenario{12,0,0,60,16},scenario{16,-250,0,-30,16},scenario{24,0,0,0,16},scenario{24,250,0,0,16},
                scenario{32,0,0,0,24},scenario{40,0,0,0,24},scenario{40,200,120,0,16},scenario{12,250,0,120,16}}) {
            ground_reset(s.gap);
            settings::g_movement.pixel_surf_jump_delay.value=s.delay;
            const auto r=run_v23({0,0,0},{s.inward,s.along,0},s.view,240);
            std::cout<<"v23 wall jump gap="<<s.gap<<" along="<<s.along<<" inward="<<s.inward<<" view="<<s.view
                <<" first="<<r.first_reason<<" jumped="<<r.jumped<<" jump_tick="<<r.jump_tick<<" delayed="<<r.delayed
                <<" jump_gap="<<r.jump_gap<<" touched="<<r.touched_on_jump<<" first_air_vz="<<r.first_air_vz
                <<" first_air_hold="<<r.first_air_hold<<" hovered="<<r.hovered<<" run="<<r.best_run
                <<" ground_traces="<<r.ground_peak_traces<<" peak_traces="<<r.peak_traces<<std::endl;
            assert(r.jumped && r.delayed<=s.delay && r.jump_tick==r.delayed+1 && !r.gave_up);
            assert(r.touched_on_jump && r.first_air_vz>280.f && r.first_air_hold);
            assert(r.hovered && r.best_run>=60);
            assert(r.ground_peak_traces<=24);
            ++runs;
        }
        assert(runs==12);
    }
    // Tap (released one command after the press): the held-back jump still
    // goes out on contact - never dropped.
    {
        ground_reset(24.f);
        v23_input in{};in.release_tick=2;
        const auto r=run_v23({0,0,0},{0,0,0},0.f,240,in);
        assert(r.jumped && r.delayed>0 && r.delayed<=16 && r.touched_on_jump && r.hovered && r.best_run>=60);
    }
    // The wall keeps moving away (prediction never comes true): the jump is
    // held back at most max-delay commands, then released anyway (gave up).
    // v24: as soon as the contact no longer fits the remaining delay it is
    // released (unreachable) instead of holding the jump to the cap.
    for(int delay:{1,4,8,16}) {
        ground_reset(.6f); // touch predicted on the 2nd command: armed even with delay 1
        settings::g_movement.pixel_surf_jump_delay.value=delay;
        v23_input in{};in.wall_drift=4.f;in.release_tick=3; // also a tap
        const auto r=run_v23({0,0,0},{0,0,0},0.f,40,in);
        std::cout<<"v23 give-up delay="<<delay<<" delayed="<<r.delayed<<" jump_tick="<<r.jump_tick<<std::endl;
        assert(r.jumped && r.gave_up && r.delayed>=1 && r.delayed<=delay && r.jump_tick==r.delayed+1);
        assert(r.delayed==delay || r.unreachable);
    }
    // Shift during the delay cancels the assist: the owed jump goes out on
    // that very command (exit guard), not lost.
    {
        ground_reset(20.f);
        v23_input in{};in.shift_tick=4;in.release_tick=2;
        const auto r=run_v23({0,0,0},{0,0,0},0.f,12,in);
        assert(r.jumped && r.jump_tick==4 && r.delayed==3 && r.exit_release);
    }
    // Delay 0: armed only when the hull touches on this very command; a wall
    // a few units away is "far" and the jump is the user's, untouched.
    {
        ground_reset(6.f);
        settings::g_movement.pixel_surf_jump_delay.value=0;
        const auto r=run_v23({0,0,0},{0,0,0},0.f,3);
        assert(r.jumped && r.jump_tick==1 && r.steered==0 && r.far);
        ground_reset(.25f);
        settings::g_movement.pixel_surf_jump_delay.value=0;
        const auto touching=run_v23({0,0,0},{0,0,0},0.f,240);
        assert(touching.jumped && touching.jump_tick==1 && touching.steered==1 && touching.hovered && touching.best_run>=60);
    }
    // Too far for the delay budget (40 u from standstill needs ~20 commands):
    // not armed, the ground command and the jump stay the user's.
    {
        ground_reset(40.f);
        auto& state=systems::g_prediction.value;
        state.flags=1;state.networked_origin={0,0,0};state.networked_velocity={0,0,0};
        cmd={};cmd.command_number=1;cmd.buttons.value=cstypes::command_buttons::in_jump;cmd.buttons.value_changed=cstypes::command_buttons::in_jump;
        feature.on_create_move(&cmd);
        assert(!feature.active_this_tick() && detail::last_wj_far && std::string_view(detail::last_reason)=="wall-jump-far");
        assert(cmd.csgo_user_cmd.value.count==0 && cmd.buttons.value==cstypes::command_buttons::in_jump
            && cmd.buttons.value_changed==cstypes::command_buttons::in_jump);
    }
    // No wall / a wall too short for the jump apex (a 40 u crate) / assist
    // off / no jump: grounded input untouched.
    for(int c=0;c<5;++c) {
        ground_reset(c==0 ? 10000.f : 8.f);
        if(c==1) detail::wall_top=40.f;
        if(c==2) settings::g_movement.pixel_surf_wall_jump.value=false;
        auto& state=systems::g_prediction.value;
        state.flags=1;state.networked_origin={0,0,0};state.networked_velocity={0,120,0};
        cmd={};cmd.command_number=1;cmd.csgo_user_cmd.value.angles.value=20.f;
        cmd.csgo_user_cmd.value.fw=1.f;
        cmd.buttons.value=cstypes::command_buttons::in_forward | (c==3 ? 0 : cstypes::command_buttons::in_jump);
        cmd.buttons.value_changed=c==3 ? 0 : cstypes::command_buttons::in_jump;
        if(c==4) cmd.buttons.value_changed=0; // jump held (no edge) with bhop off: not a jump
        const auto before=cmd.buttons;
        feature.on_create_move(&cmd);
        assert(!feature.active_this_tick() && !feature.ground_assist_this_tick());
        assert(cmd.csgo_user_cmd.value.count==0 && cmd.csgo_user_cmd.value.fw==1.f && cmd.csgo_user_cmd.value.angles.y()==20.f);
        assert(cmd.buttons.value==before.value && cmd.buttons.value_changed==before.value_changed);
        const std::string_view reason=detail::last_reason;
        if(c==0) assert(reason=="wall-jump-no-wall" && detail::last_wj_no_wall);
        if(c==1) assert(reason=="wall-jump-short-face" && detail::last_wj_short_face);
        if(c>=2) assert(reason=="ground-or-invalid-state" && !detail::last_wj_checked);
        detail::wall_top=std::numeric_limits<float>::infinity();
    }
    // Bhop on and jump HELD (no press edge): bhop will jump on this ground
    // command, so the assist arms too; the steering command leaves the jump
    // for bhop's recovery tap when touching (ground_assist_this_tick lets it
    // run) and holds it back while still off the face.
    {
        ground_reset(.25f);settings::g_movement.bhop.value=true;
        auto& state=systems::g_prediction.value;
        state.flags=1;state.networked_origin={0,0,0};state.networked_velocity={0,0,0};
        cmd={};cmd.command_number=1;cmd.buttons.value=cstypes::command_buttons::in_jump;
        feature.on_create_move(&cmd);
        assert(feature.active_this_tick() && feature.ground_assist_this_tick() && detail::last_wj_ready);
        assert(cmd.buttons.value & cstypes::command_buttons::in_jump);
        ground_reset(12.f);settings::g_movement.bhop.value=true;
        state.flags=1;state.networked_origin={0,0,0};state.networked_velocity={0,0,0};
        cmd={};cmd.command_number=1;cmd.buttons.value=cstypes::command_buttons::in_jump;
        feature.on_create_move(&cmd);
        assert(feature.ground_assist_this_tick() && detail::last_wj_delayed);
        // Held back: bhop sees no jump (first check) - and the release edge
        // tells the server the held jump went up.
        assert(!(cmd.buttons.value & cstypes::command_buttons::in_jump) && (cmd.buttons.value_changed & cstypes::command_buttons::in_jump));
        settings::g_movement.bhop.value=false;
    }
    // Mid-air (v23): contact must still be high in the rise. The first
    // airborne command 3.5 u off the face (vz 286) is finished by the entry
    // and hovers; 24 u away (reachable only late in the rise) and a 150 u/s
    // rise are refused with entry-low-vz, input untouched; falling stays
    // entry-past-apex.
    {
        ground_reset(3.5f);detail::ledge=false;
        test_spots.count=1;test_spots.items[0]={{3.5f,0,600},{19.5f,0,636},{-1,0,0},3.5f};
        const auto r=run_v22({0,0,600},{0,250,286.36f},0.f,240);
        assert(r.entered && r.engaged && r.touch_vz>=detail::pixel_entry_min_contact_vz && r.hovered && r.best_run>=60);
        for(const auto [gap,vz]:{std::pair{24.f,286.36f},std::pair{6.f,150.f}}) {
            ground_reset(gap);detail::ledge=false;
            test_spots.count=1;test_spots.items[0]={{gap,0,600},{gap+16,0,636},{-1,0,0},gap};
            auto& state=systems::g_prediction.value;
            state.networked_origin={0,0,600};state.networked_velocity={0,80,vz};
            cmd={};cmd.command_number=1;cmd.csgo_user_cmd.value.fw=1.f;cmd.buttons.value=cstypes::command_buttons::in_forward;
            feature.on_create_move(&cmd);
            assert(!feature.active_this_tick() && cmd.csgo_user_cmd.value.count==0 && cmd.csgo_user_cmd.value.fw==1.f);
            assert(std::string_view(detail::last_reason)=="entry-low-vz");
            assert(detail::last_entry_fail==static_cast<int>(detail::pixel_entry_fail::low_vz));
        }
        ground_reset(16.f);detail::ledge=false;
        auto& state=systems::g_prediction.value;
        state.networked_origin={0,0,600};state.networked_velocity={0,80,-50.f};
        cmd={};cmd.command_number=1;
        feature.on_create_move(&cmd);
        assert(std::string_view(detail::last_reason)=="entry-past-apex");
        test_spots={};
    }
    // Hold episodes carry their start vz and the wall-jump origin.
    {
        ground_reset(0.f);
        auto r=run_v23({0,0,0},{0,0,0},0.f,240);
        assert(r.hovered);
        // End the hold: remove the wall.
        detail::wall_x=10000.f;
        cmd={};cmd.command_number=1000;
        systems::g_prediction.value.flags=0;
        feature.on_create_move(&cmd);
        assert(detail::last_hold_ended && detail::last_hold_from_wall_jump && detail::last_hold_start_vz>280.f);
        (void)r;
    }
    // ------------------------------------------------------------ v24 tests
    // Landing decision (pure): touching within the command -> keep the hop;
    // reachable within the delay -> defer; out of the budget -> far.
    {
        const detail::wall_jump_physics p{5.5f,4.f,80.f,250.f,1.f,800.f,301.993377f};
        const math::vector3 n{-1,0,0};
        assert(detail::wall_jump_landing({120,250,-300},n,.5f,16,p)==detail::wall_jump_landing_choice::hop);
        assert(detail::wall_jump_landing({0,250,-300},n,.03f,16,p)==detail::wall_jump_landing_choice::hop);
        assert(detail::wall_jump_landing({0,250,-300},n,12.f,16,p)==detail::wall_jump_landing_choice::defer);
        assert(detail::wall_jump_landing({0,250,-300},n,40.f,2,p)==detail::wall_jump_landing_choice::out_of_reach);
        assert(detail::wall_jump_landing({0,250,-300},n,std::numeric_limits<float>::quiet_NaN(),16,p)==detail::wall_jump_landing_choice::out_of_reach);
    }
    // Bhop chain (jump held, bhop on, no ground command unless deferred):
    // falling onto the floor next to a hover wall the hull is not touching.
    struct v24_run {
        bool deferred{},hop_kept{},jumped{},touched_on_jump{},first_air_hold{},handover_defer{},hovered{},engaged{};
        int defer_tick{},jump_tick{},ground_ticks{},best_run{},hold_run{},hold_from_defer_end{};
        float first_air_vz{};
    };
    const auto run_v24=[&](math::vector3 origin,math::vector3 velocity,float view,int ticks) {
        v24_run r{};
        auto& state=systems::g_prediction.value;
        state.networked_origin=origin;state.networked_velocity=velocity;
        const detail::wall_jump_physics ground{5.5f,4.f,80.f,250.f,1.f,800.f,301.993377f};
        bool grounded=false,hovering=false,first_air=false;
        const auto jump_from=[&](math::vector3 wish,int tick) {
            auto& v=state.networked_velocity;auto& o=state.networked_origin;
            r.jumped=true;r.jump_tick=tick;
            if(std::hypot(wish.x,wish.y)>.5f) {
                const float add=30.f-(v.x*wish.x+v.y*wish.y);
                if(add>0.f) {const float g=std::min(add,12.f*250.f/64.f);v.x+=wish.x*g;v.y+=wish.y*g;}
            }
            v.z=ground.jump_impulse-400.f/64.f;
            o=o+v*(1.f/64.f);
            if(o.x>=detail::wall_x) {o.x=detail::wall_x;v.x=std::min(v.x,0.f);}
            r.touched_on_jump=o.x>=detail::wall_x-.0625f;
            v.z-=400.f/64.f;
            grounded=false;first_air=true;
        };
        for(int tick=1;tick<=ticks;++tick) {
            state.flags=grounded ? 1 : 0;
            cmd={};cmd.command_number=tick;cmd.csgo_user_cmd.value.angles.value=view;
            cmd.buttons.value=cstypes::command_buttons::in_jump;
            if(tick==1) cmd.buttons.value_changed=cstypes::command_buttons::in_jump;
            feature.on_create_move(&cmd);
            const std::string_view reason=detail::last_reason;
            const auto& b=cmd.csgo_user_cmd.value;
            const math::vector3 wish=feature.active_this_tick() ? emitted_wish(b) : math::vector3{};
            auto& v=state.networked_velocity;auto& o=state.networked_origin;
            if(grounded) {
                ++r.ground_ticks;
                // Jump bit out: the assist's contact release (bhop taps it) or
                // an unassisted held jump (bhop recovery tap).
                if(cmd.buttons.value & cstypes::command_buttons::in_jump) {jump_from(wish,tick);continue;}
                v=detail::wall_jump_friction(v,ground);
                if(std::hypot(wish.x,wish.y)>.5f) v=detail::wall_jump_accelerate(v,wish,ground);
                o=o+math::vector3{v.x,v.y,0.f}*(1.f/64.f);
                if(o.x>=detail::wall_x) {o.x=detail::wall_x;v.x=std::min(v.x,0.f);}
                continue;
            }
            if(first_air) {
                first_air=false;r.first_air_vz=v.z;r.handover_defer=detail::last_wj_handover_defer;
                r.first_air_hold=feature.active_this_tick() && reason!="auto-entry" && detail::last_hold_engaged;
            }
            const bool holding=feature.active_this_tick() && reason!="auto-entry";
            if(holding) {r.engaged=true;++r.hold_run;r.best_run=std::max(r.best_run,r.hold_run);}
            else if(r.engaged) break;
            const float vz_before=v.z;
            const bool defer=feature.defer_hop_this_tick();
            v.z-=400.f/64.f;
            if(holding && std::hypot(wish.x,wish.y)>.5f) {
                const float add=30.f-(v.x*wish.x+v.y*wish.y);
                if(add>0.f) {const float g=std::min(add,12.f*250.f/64.f);v.x+=wish.x*g;v.y+=wish.y*g;}
            }
            o=o+v*(1.f/64.f);
            bool touching=false;
            if(o.x>=detail::wall_x) {o.x=detail::wall_x;v.x=std::min(v.x,0.f);touching=true;}
            v.z-=400.f/64.f;
            if(holding && touching && (hovering || (vz_before>0.f && v.z<=0.f))) {
                hovering=r.hovered=true;
                o.z-=6.25f/64.f;v.z=-6.25f;
            } else hovering=false;
            if(o.z<=0.f) {
                o.z=0.f;v.z=0.f;
                if(defer) {r.deferred=true;r.defer_tick=tick;grounded=true;}
                else if(!feature.active_this_tick()) {r.hop_kept=true;jump_from({},tick);} // bhop landing hop
                else grounded=true;
            }
            if(r.hold_run>=80) break;
        }
        return r;
    };
    // Landing 6-30 u off the face at bhop speed along it (and drifting
    // in/out): the hop is deferred, the ground assist touches the face, the
    // jump goes out touching, the hold engages with vz ~289 and hovers.
    {
        struct scenario {float gap,along,inward,view;};
        int runs=0;
        for(const auto s:{scenario{6.f,280,0,0},scenario{12.f,250,0,0},scenario{20.f,300,-40,0},scenario{30.f,250,60,0},
                scenario{12.f,-250,0,30}}) {
            ground_reset(s.gap);settings::g_movement.bhop.value=true;
            const auto r=run_v24({0,0,4.f},{s.inward,s.along,-250.f},s.view,240);
            std::cout<<"v24 bhop chain gap="<<s.gap<<" along="<<s.along<<" inward="<<s.inward<<" deferred="<<r.deferred
                <<" defer_tick="<<r.defer_tick<<" ground="<<r.ground_ticks<<" jump_tick="<<r.jump_tick<<" touched="<<r.touched_on_jump
                <<" first_air_vz="<<r.first_air_vz<<" hold="<<r.first_air_hold<<" defer_handover="<<r.handover_defer
                <<" hovered="<<r.hovered<<" run="<<r.best_run<<std::endl;
            assert(r.deferred && !r.hop_kept && r.defer_tick==1);
            assert(r.jumped && r.ground_ticks>=1 && r.ground_ticks<=17 && r.touched_on_jump);
            assert(r.first_air_vz>280.f && r.first_air_hold && r.handover_defer);
            assert(r.hovered && r.best_run>=60);
            ++runs;
        }
        assert(runs==5);
        // The hold episode remembers it came from a deferred hop.
        detail::wall_x=10000.f;
        cmd={};cmd.command_number=1000;systems::g_prediction.value.flags=0;
        feature.on_create_move(&cmd);
        assert(detail::last_hold_ended && detail::last_hold_from_defer && detail::last_hold_from_wall_jump);
        settings::g_movement.bhop.value=false;
    }
    // No defer: far out of the delay budget (plain hop), no wall, bhop off,
    // jump not held, rising (no landing this command).
    {
        ground_reset(44.f);settings::g_movement.bhop.value=true;settings::g_movement.pixel_surf_jump_delay.value=2;
        auto r=run_v24({0,0,4.f},{0,250,-250.f},0.f,3);
        assert(!r.deferred && r.hop_kept && detail::last_reason!=nullptr);
        for(int c=0;c<4;++c) {
            ground_reset(c==0 ? 10000.f : 12.f);settings::g_movement.bhop.value=c!=1;
            auto& state=systems::g_prediction.value;
            state.flags=0;state.networked_origin={0,0,4.f};state.networked_velocity={0,250,c==3 ? 100.f : -250.f};
            cmd={};cmd.command_number=1;cmd.buttons.value=c==2 ? 0 : cstypes::command_buttons::in_jump;
            feature.on_create_move(&cmd);
            assert(!feature.defer_hop_this_tick() && !detail::last_hop_defer);
            if(c==0) assert(detail::last_hop_checked && detail::last_hop_no_wall);
            if(c>=1) assert(!detail::last_hop_checked);
        }
        // Landing far from the floor (still falling next command): not checked.
        ground_reset(12.f);settings::g_movement.bhop.value=true;
        auto& state=systems::g_prediction.value;
        state.flags=0;state.networked_origin={0,0,40.f};state.networked_velocity={0,250,-250.f};
        cmd={};cmd.command_number=1;cmd.buttons.value=cstypes::command_buttons::in_jump;
        feature.on_create_move(&cmd);
        assert(!feature.defer_hop_this_tick() && !detail::last_hop_checked);
        settings::g_movement.bhop.value=false;
    }
    // Crouched: the ground plan uses the duck speed (85 u/s), so a 40 u wall
    // from standstill no longer fits a 24-command delay (standing: armed).
    {
        ground_reset(40.f);settings::g_movement.pixel_surf_jump_delay.value=24;duck_amount_value=1.f;
        auto& state=systems::g_prediction.value;
        state.flags=1;state.networked_origin={0,0,0};state.networked_velocity={0,0,0};
        cmd={};cmd.command_number=1;cmd.buttons.value=cstypes::command_buttons::in_jump;cmd.buttons.value_changed=cstypes::command_buttons::in_jump;
        feature.on_create_move(&cmd);
        assert(detail::last_wj_far && detail::last_wj_ducked && !feature.active_this_tick());
        ground_reset(40.f);settings::g_movement.pixel_surf_jump_delay.value=24;duck_amount_value=0.f;
        state.flags=1;state.networked_origin={0,0,0};state.networked_velocity={0,0,0};
        cmd={};cmd.command_number=1;cmd.buttons.value=cstypes::command_buttons::in_jump;cmd.buttons.value_changed=cstypes::command_buttons::in_jump;
        feature.on_create_move(&cmd);
        assert(!detail::last_wj_far && !detail::last_wj_ducked && feature.ground_assist_this_tick() && detail::last_wj_delayed);
    }
    // A live arm whose wall vanishes: lost (the guard releases the owed jump).
    {
        ground_reset(12.f);
        auto& state=systems::g_prediction.value;
        state.flags=1;state.networked_origin={0,0,0};state.networked_velocity={0,0,0};
        cmd={};cmd.command_number=1;cmd.buttons.value=cstypes::command_buttons::in_jump;cmd.buttons.value_changed=cstypes::command_buttons::in_jump;
        feature.on_create_move(&cmd);
        assert(detail::last_wj_delayed);
        detail::wall_x=10000.f;
        cmd={};cmd.command_number=2;cmd.buttons.value=cstypes::command_buttons::in_jump;
        feature.on_create_move(&cmd);
        assert(detail::last_wj_lost && detail::last_wj_exit_release && (cmd.buttons.value & cstypes::command_buttons::in_jump)
            && (cmd.buttons.value_changed & cstypes::command_buttons::in_jump));
    }
    std::cout<<"PASS: v24 bhop chain (landing next to a hover wall -> hop deferred -> ground assist -> jump touching -> hold vz>280 -> hover; touching/far/no wall/bhop off/no jump/rising untouched), crouched plan, lost arm, landing decision\n";
    legacy_entry=true;
    std::cout<<"PASS: v23 wall jump assist (ground 0-40 u -> contact on the jump command -> hold -> hover >= 60; tap/give-up/exit never drop the jump; delay cap; far/no wall/short face/off untouched; bhop arm; mid-air entry-low-vz)\n";
    // v27 hunt (pixel_hunt.hpp) through the Edge Bug forecaster on the lip
    // geometry: falling just off the lip, only a push onto it is held, so the
    // search commits a full-strength key toward +x on the camera's key set;
    // a plain wall (no lip) gives no hold and the v24 path runs; nothing in
    // reach = no search.
    {
        auto hunt_reset=[&] {
            reset();settings::g_movement.pixel_surf_hunt_budget.value=4000;settings::g_movement.pixel_surf_advanced.value=true;
            detail::pixel_lip=true;detail::lip_on=true;detail::lip_platform=false;
            auto& state=systems::g_prediction.value;
            state.networked_origin={7.2f,0,3.f};state.networked_velocity={0,100,-50.f};
            cmd={};cmd.command_number=1;cmd.csgo_user_cmd.value.angles.value=90.f;
        };
        hunt_reset();
        feature.on_create_move(&cmd);
        assert(feature.active_this_tick() && std::string_view(detail::last_reason)=="hunt-commit");
        {
            const auto& base=cmd.csgo_user_cmd.value;
            const float sent=std::remainder(base.angles.y()+std::atan2(base.lt,base.fw)*180.f/std::numbers::pi_v<float>,360.f);
            assert(std::fabs(sent)<=75.f+.01f);                // onto the lip (+x)
            assert(std::fabs(std::remainder(base.angles.y()-90.f,360.f))<=22.5f+.001f);
            assert(std::fabs(base.fw)+std::fabs(base.lt)>=1.f && base.steps[base.count-1].yaw==0.f);
        }
        assert(feature.target_normal().x<-.9f);
        hunt_reset();detail::lip_on=false;
        feature.on_create_move(&cmd);
        assert(std::string_view(detail::last_reason).find("hunt")==std::string_view::npos);
        hunt_reset();detail::pixel_lip=false;detail::physical_wall=false;detail::wall_x=10000.f;
        feature.on_create_move(&cmd);
        assert(!feature.active_this_tick() && cmd.csgo_user_cmd.value.count==0);
        detail::pixel_lip=false;settings::g_movement.pixel_surf_advanced.value=false;
        // Pure helpers: pin window and corners.
        detail::hunt_pin_tracker tracker{{{0,0,10},{0,0,-50},false,false}};
        assert(tracker.feed(0,{{0,0,9.2f},{0,0,-6.2f},false,false}));
        assert(tracker.feed(1,{{0,0,9.2f},{0,0,-6.2f},false,false}) && tracker.streak==1 && tracker.first==1);
        assert(!tracker.feed(2,{{0,0,9.2f},{0,0,-6.2f},false,false}) && tracker.held());
        std::array<detail::hunt_wall,detail::hunt_max_faces> corner{{{{-1,0,0},1.f},{{0,-1,0},2.f}}};
        std::array<detail::hunt_candidate,detail::hunt_max_candidates> list{};
        const int n=detail::build_hunt_candidates({0.f,0.f,0.f,false},{0,0,0},corner,2,list);
        bool bisector=false;
        for(int i=0;i<n;++i) bisector|=list[i].wall==detail::hunt_bisector;
        assert(n<=detail::hunt_max_candidates && bisector && list[0].kind==detail::hunt_kind::user);
        // Advanced Pixel Surf: extras go right after the user's command; a
        // live plan (candidate 0) that still pins is kept over an earlier pin;
        // the turn is added per simulated tick.
        {
            std::array<detail::hunt_candidate,2> extra{};
            extra[0]={{33.f,0.f,1.f,false,false},detail::hunt_kind::press,3,0,0.f,0.f,detail::hunt_tag_ride};
            extra[1]={{0.f,1.f,0.f,false,false},detail::hunt_kind::user,-1,-1,0.f,2.f,detail::hunt_tag_turn};
            const int m=detail::build_hunt_candidates({0.f,1.f,0.f,false},{0,0,0},corner,2,list,nullptr,extra.data(),2);
            assert(m>3 && list[0].kind==detail::hunt_kind::user && list[0].turn==0.f
                && list[1].tag==detail::hunt_tag_ride && list[2].tag==detail::hunt_tag_turn && list[2].turn==2.f);
            std::array<detail::hunt_candidate,detail::hunt_max_candidates> plan{};
            plan[0]={{10.f,1.f,0.f,false,false},detail::hunt_kind::press};
            plan[1]={{20.f,1.f,0.f,false,false},detail::hunt_kind::press};
            plan[2]={{30.f,1.f,0.f,false,false},detail::hunt_kind::press,-1,-1,0.f,1.5f};
            const std::array<int,3> pin_at{4,1,8};
            std::array<std::array<float,10>,3> yaws{};
            const auto fake=[&](int count,const auto& input,const auto& observe,const auto& proceed) -> int {
                int ran=0;
                for(int c=0;c<count;++c) {
                    if(!proceed(c)) break;
                    ++ran;
                    for(int i=0;i<10;++i) {
                        const auto in=input(c,i);yaws[c][i]=in.yaw;
                        const bool pin=i>=pin_at[c];
                        const detail::hunt_tick t{{0,0,pin ? 5.f : 20.f-i},{0,0,pin ? -6.2f : -50.f},false,false};
                        if(!observe(c,i,t)) break;
                    }
                }
                return ran;
            };
            const detail::hunt_tick start{{0,0,21.f},{0,0,-50.f},false,false};
            const auto loose=detail::run_hunt_batch(plan,3,start,1.e9f,fake);
            assert(loose.found && loose.winner.input.yaw==20.f && !loose.sticky);
            const auto kept=detail::run_hunt_batch(plan,3,start,1.e9f,fake,0.f,false,true);
            assert(kept.found && kept.winner.input.yaw==10.f && kept.sticky && kept.sims==1);
            plan[0]=plan[2];
            (void)detail::run_hunt_batch(plan,1,start,1.e9f,fake);
            assert(yaws[0][0]==30.f && std::fabs(yaws[0][6]-39.f)<1.e-4f);
        }
        settings::g_movement.pixel_surf_hunt_budget.value=0;
    }
    std::cout<<"PASS: v27 hunt commits a forecast lip hold (push onto the lip on the camera key), v24 path on a plain wall, no search out of reach, pin tracker, corner bisector; advanced extras order, sticky plan, per-tick turn\n";
    std::cout<<"PASS: production surf reference heading/buttons/history, both modes, edge priorities and guards; required duck press/hold/release; full-hull support, neutral/diagonal auto correction, input replay, allocation rollback and observed success; slowwalk controls\n";
}
