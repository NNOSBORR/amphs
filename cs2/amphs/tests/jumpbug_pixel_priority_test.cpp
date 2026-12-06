#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string_view>
#include <type_traits>
namespace math {struct vector3 {float x{},y{},z{};};}
namespace cstypes {
constexpr float tick_interval=1.f/64.f;
namespace command_buttons {constexpr int in_jump=2,in_duck=4;}
namespace entity_flags {constexpr int on_ground=1;}
namespace move_type {constexpr int ladder=9,noclip=8;}
}
namespace settings {struct {struct {bool value{true};} jumpbug,pixel_surf,texture_bug;} g_movement;}
namespace proto {
struct step {int button{};bool pressed{};float when{};
void set_button(int v){button=v;}void set_pressed(bool v){pressed=v;}void set_when(float v){when=v;}
void set_analog_forward_delta(float){}void set_analog_left_delta(float){} };
struct base {std::array<step,8> steps{};int count{};base* mutable_subtick_moves(){return this;}};
}
namespace systems {
struct input {struct usercmd {struct {int value{cstypes::command_buttons::in_jump};} buttons;
struct {proto::base b;proto::base* mutable_base(){return &b;}} csgo_user_cmd;};
proto::step* acquire_subtick_step(proto::base* b){return b->count<8?&b->steps[b->count++]:nullptr;}} g_input;
struct {struct local {std::uintptr_t pawn{0x1000};} value;local get(){return value;}} g_local;
struct {struct state {int flags{};math::vector3 networked_origin{0,0,1},networked_velocity{0,0,-100};} value;
const state& pre(){return value;}} g_prediction;
struct tracing {struct bbox {math::vector3 mins,maxs;};struct result {float fraction{.5f};math::vector3 normal{0,0,1};};
int calls{};int make_player_movement_filter(std::uintptr_t,std::uintptr_t,int){return 0;}
result trace_player_bbox(math::vector3,math::vector3,bbox,int,std::uintptr_t){++calls;return {};}} g_tracing;
}
int schema(std::string_view name){return name.find("m_vecMins")!=name.npos?0x10:name.find("m_vecMaxs")!=name.npos?0x20:0;}
#define SCHEMA(a,b) schema(#b)
namespace memory {template<class T>T read(std::uintptr_t address){
if constexpr(std::is_same_v<T,math::vector3>) return address==0x1010?math::vector3{-16,-16,0}:math::vector3{16,16,72};
else if constexpr(std::is_same_v<T,std::uintptr_t>) return 0x1000;
else if constexpr(std::is_same_v<T,float>) return 1.f;
else return 0;}}
struct convar {float value;template<class T>T get(){return static_cast<T>(value);}} gravity{800},standable{.7f};
#define CONVAR(a) (std::string_view(a)=="sv_gravity"?&gravity:&standable)
namespace features::movement {
struct {bool active{};bool active_this_tick(){return active;}} g_edgebug;
struct {bool route{},held{};bool route_planned(){return route;}bool contact_confirmed(){return held;}} g_pixel_surf;
class jumpbug {public:bool m_active_this_tick{};float m_landing_fraction{};void on_create_move(systems::input::usercmd*);};
}
#include "jumpbug_body.inc"
int main(){
_set_error_mode(_OUT_TO_STDERR);_set_abort_behavior(0,_WRITE_ABORT_MSG|_CALL_REPORTFAULT);
using namespace features::movement;
// Same imminent floor contact and jump input in every case. A selected Pixel
// route must not acquire the four duck/jump subticks that change its hull.
for(int mode=0;mode<9;++mode){
 settings::g_movement.pixel_surf.value=mode!=3;
 settings::g_movement.texture_bug.value=mode==5||mode==7;
 g_pixel_surf.route=mode==1||mode==3||mode==7||mode==8;
 g_pixel_surf.held=mode==2||mode==4||mode==5||mode==6;
 if(mode==5||mode==6||mode==7||mode==8) settings::g_movement.pixel_surf.value=false;
 systems::g_prediction.value.networked_velocity.z=(mode==2||mode==5||mode==6)?-6.25f:-100.f;
 systems::g_tracing.calls=0;systems::input::usercmd cmd; jumpbug feature;
 feature.on_create_move(&cmd);
 const bool protected_route=mode==1||mode==2||mode==5||mode==7;
 assert(feature.m_active_this_tick==!protected_route);
 assert(cmd.csgo_user_cmd.b.count==(protected_route?0:4));
 assert(systems::g_tracing.calls==(protected_route?0:1));
 if(!protected_route){auto& steps=cmd.csgo_user_cmd.b.steps;
 assert(steps[0].button==cstypes::command_buttons::in_duck&&steps[0].pressed);
 assert(steps[3].button==cstypes::command_buttons::in_jump&&steps[3].pressed);}
}
std::cout<<"PASS: production Jump Bug preserves Pixel/Texture routes/holds, releases resumed fall and disabled features\n";
}
