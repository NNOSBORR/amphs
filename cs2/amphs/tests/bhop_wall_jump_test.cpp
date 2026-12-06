// Bhop (production body, bunnyhop.cpp) with the Pixel Surf v23 wall jump
// assist: the on-ground recovery tap (release@1/64 + press@2/64) must still
// run on a grounded command the assist steered (ground_assist_this_tick), the
// airborne surf/entry still owns its command, a jump held back by the assist
// (in_jump stripped) is not tapped, and the edgebug gate stays after the strip.
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>

namespace math {
struct vector3 {
    float x{},y{},z{};
    vector3 operator+(vector3 v) const { return {x+v.x,y+v.y,z+v.z}; }
    vector3 operator-(vector3 v) const { return {x-v.x,y-v.y,z-v.z}; }
    vector3 operator*(float v) const { return {x*v,y*v,z*v}; }
};
}
namespace cstypes {
constexpr float tick_interval=1.f/64.f;
namespace entity_flags { constexpr int on_ground=1; }
namespace command_buttons { constexpr std::uint64_t in_jump=2,in_duck=16; }
namespace move_type { constexpr std::uint8_t ladder=9,noclip=8; }
}
namespace settings { struct { struct { bool value{true}; } bhop; struct { int value{0}; } bhop_miss_chance; } g_movement; }
// 10-12 bhop miss chance (utilities/random); 0% in these tests.
namespace random { inline int integer(int lo,int) { return lo; } }
namespace proto {
struct step {
    std::uint64_t button_value{};bool pressed{};float when{},fw{},lt{};
    void set_button(std::uint64_t v){button_value=v;} void set_pressed(bool v){pressed=v;} void set_when(float v){when=v;}
    void set_analog_forward_delta(float v){fw=v;} void set_analog_left_delta(float v){lt=v;}
};
struct base_usercmd_pb {
    std::array<step,32> steps{};int count{};
    base_usercmd_pb* mutable_subtick_moves(){return this;}
};
}
namespace systems {
struct prediction {
    struct state { int flags{}; math::vector3 networked_origin{},networked_velocity{}; } value;
    const state& pre() const { return value; }
} g_prediction;
struct input {
    struct usercmd {
        struct { std::uint64_t value{},value_changed{}; } buttons;
        struct { proto::base_usercmd_pb value; proto::base_usercmd_pb* mutable_base(){return &value;} } csgo_user_cmd;
    };
    proto::step* acquire_subtick_step(proto::base_usercmd_pb* b) { return b->count<32 ? &b->steps[b->count++] : nullptr; }
} g_input;
struct { struct local { std::uintptr_t pawn{1}; } value; local get() const { return value; } } g_local;
struct tracing_t {
    struct result { float fraction{1.f}; math::vector3 normal{}; };
    float landing_fraction{1.f};
    int make_player_movement_filter(std::uintptr_t,std::uint64_t,int) const { return 0; }
    struct box { math::vector3 mins{},maxs{}; };
    result trace_player_bbox(math::vector3,math::vector3,box,int,std::uintptr_t) const {
        result r{};r.fraction=landing_fraction;r.normal={0,0,landing_fraction<1.f ? 1.f : 0.f};return r;
    }
} g_tracing;
}
namespace memory { template<class T> T read(std::uintptr_t) { if constexpr(std::is_same_v<T,std::uintptr_t>) return 1; else return T{}; } }
#define SCHEMA(a,b) 0
struct convar { float value{}; template<class T> T get() const { return static_cast<T>(value); } };
convar autobhop{0.f},gravity{800.f},standable{.7f};
#define CONVAR(a) (std::string_view(a)=="sv_autobunnyhopping"?&::autobhop:std::string_view(a)=="sv_gravity"?&::gravity:&::standable)
#include <string_view>
namespace features::movement {
struct flag { bool active{}; bool active_this_tick() const { return active; } };
flag g_jumpbug{},g_edgebug{};
struct { bool active{},ground{},defer{}; bool active_this_tick() const {return active;} bool ground_assist_this_tick() const {return ground;}
    bool defer_hop_this_tick() const {return defer;} } g_pixel_surf{};
namespace mesh_spots { inline bool climbing{}; inline bool climb_active_this_tick() { return climbing; } }
class bhop { public: void on_create_move(systems::input::usercmd* cmd) const; };
}
#include "bunnyhop_body.inc"

int main() {
    _set_error_mode(_OUT_TO_STDERR);_set_abort_behavior(0,_WRITE_ABORT_MSG|_CALL_REPORTFAULT);
    using namespace features::movement;
    const bhop hop{};
    const auto jump=cstypes::command_buttons::in_jump;
    systems::input::usercmd cmd{};
    const auto run=[&](bool grounded,bool held,bool pixel,bool ground_assist) {
        cmd={};
        systems::g_prediction.value={};
        systems::g_prediction.value.flags=grounded ? 1 : 0;
        systems::g_prediction.value.networked_velocity={0,0,grounded ? 0.f : -200.f};
        if(held) cmd.buttons.value=jump;
        g_pixel_surf.active=pixel;g_pixel_surf.ground=ground_assist;
        hop.on_create_move(&cmd);
        return cmd.csgo_user_cmd.value;
    };
    const auto is_tap=[&](const proto::base_usercmd_pb& b) {
        return b.count==2 && b.steps[0].button_value==jump && !b.steps[0].pressed && std::fabs(b.steps[0].when-1.f/64.f)<1e-6f
            && b.steps[1].button_value==jump && b.steps[1].pressed && std::fabs(b.steps[1].when-2.f/64.f)<1e-6f;
    };
    // Plain bhop: grounded + jump held -> recovery tap (dead-stop invariant).
    assert(is_tap(run(true,true,false,false)) && (cmd.buttons.value & jump));
    // v23: the wall jump assist steered this grounded command - the tap still runs.
    assert(is_tap(run(true,true,true,true)));
    // An airborne surf/entry command (no ground assist) still owns the tick.
    assert(run(true,true,true,false).count==0);
    // Jump held back by the assist (in_jump stripped): nothing to tap.
    assert(run(true,false,true,true).count==0);
    // Jump Bug wins.
    g_jumpbug.active=true;assert(run(true,true,false,false).count==0);g_jumpbug.active=false;
    mesh_spots::climbing=true;assert(run(true,true,false,false).count==0);mesh_spots::climbing=false;
    // Air: jump stripped every command; landing press at the predicted fraction.
    systems::g_tracing.landing_fraction=.5f;
    {
        const auto b=run(false,true,false,false);
        assert(!(cmd.buttons.value & jump) && b.count==2 && b.steps[1].pressed && std::fabs(b.steps[1].when-.5f)<1e-6f);
    }
    // Edgebug gate AFTER the strip: stripped, no landing jump.
    g_edgebug.active=true;
    {
        const auto b=run(false,true,false,false);
        assert(!(cmd.buttons.value & jump) && b.count==0);
    }
    g_edgebug.active=false;
    // v24: Pixel Surf deferred this landing's hop (hover wall in reach, not
    // touching): stripped, no landing press - the next grounded command is
    // the wall jump assist's, and its contact release gets the recovery tap.
    g_pixel_surf.defer=true;
    {
        const auto b=run(false,true,false,false);
        assert(!(cmd.buttons.value & jump) && b.count==0);
        assert(is_tap(run(true,true,true,true)));
    }
    g_pixel_surf.defer=false;
    {
        const auto b=run(false,true,false,false);
        assert(b.count==2 && b.steps[1].pressed);
    }
    systems::g_tracing.landing_fraction=1.f;
    // Bhop off: untouched.
    settings::g_movement.bhop.value=false;
    assert(run(true,true,false,false).count==0 && (cmd.buttons.value & jump));
    std::cout<<"PASS: bhop recovery tap on ground (also on wall-jump-assist commands), airborne surf ownership, held-back jump not tapped, jumpbug priority, air strip + landing press, edgebug gate after strip\n";
}
