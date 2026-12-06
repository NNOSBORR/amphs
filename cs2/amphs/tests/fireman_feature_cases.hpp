#pragma once
#include <utilities/diag.hpp>
#include "../project/core/features/movement/fireman_diagnostics.hpp"
namespace math {using vector3=systems::prediction::state::axes;}
namespace cstypes {
constexpr float tick_interval=1.f/64.f;
namespace entity_flags {constexpr int on_ground=1;}
namespace move_type {constexpr int walk=2,ladder=9,noclip=8;}
namespace command_buttons {constexpr std::uint64_t in_second_attack=2048;}
}
namespace settings {struct {struct {bool value{true};} fireman;} g_movement;}
namespace addresses::globals {constexpr std::uintptr_t global_vars=500;}
constexpr std::string_view operator""_hash(const char* s,std::size_t n) {return {s,n};}
constexpr std::uintptr_t test_schema(std::string_view name) {
    return name=="m_nActualMoveType" ? 1 : name=="m_ignoreLadderJumpTime" ? 4 : 16;
}
#define SCHEMA(owner,name) test_schema(name)
namespace memory {
inline std::array<unsigned char,1024> bytes{};
template<class T> std::optional<T> safe_read(std::uintptr_t address) {
    if(address+sizeof(T)>bytes.size()) return std::nullopt;
    T v;std::memcpy(&v,bytes.data()+address,sizeof(T));return v;
}
template<class T> void put(std::uintptr_t address,T value) {std::memcpy(bytes.data()+address,&value,sizeof(T));}
}
namespace systems {
struct {struct local {bool is_alive{true};std::uintptr_t pawn{100};} value;local get(){return value;}} g_local;
struct {
    int make_player_movement_filter(std::uintptr_t pawn,std::uintptr_t mask,int group) {
        assert(pawn && mask==0x100 && group==11);return 1;
    }
} g_tracing;
}
namespace features::movement {
struct priority {bool active{};bool active_this_tick(){return active;}} g_edgebug,g_jumpbug;
#include "fireman_class.inc"
namespace detail {
inline bool available=true,contact=true,edge=true;
inline bool finite_vector(math::vector3 v) {return std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z);}
struct probe {
    std::uintptr_t services{200};int filter{};
    struct hit {bool all_solid{};float fraction{1};math::vector3 normal{};};
    hit trace(math::vector3 from,math::vector3 to) {
        if(!contact || (edge && (from.y < -16.f || from.y > 80.f)) || to.x>=from.x || from.x>18.f) return {};
        return {false,.5f,{1,0,0}};
    }
};
inline std::optional<probe> make_contact_probe(std::uintptr_t,const char** reason=nullptr) {
    if(reason) *reason=available ? "ok" : "trace-unavailable";
    return available ? std::optional{probe{}} : std::nullopt;
}
}
}
#include "fireman_body.inc"
#undef SCHEMA

namespace fireman_tests {
void run_feature() {
    using namespace features::movement;
    auto reset=[] {
        settings::g_movement.fireman.value=true;
        systems::g_local.value={};systems::g_prediction.value={};
        systems::g_prediction.value.networked_origin={17,-12,40};
        systems::g_prediction.value.networked_velocity={0,0,-300};
        systems::g_input.fail_after=32;
        detail::available=detail::contact=detail::edge=true;
        g_edgebug.active=g_jumpbug.active=false;
        memory::put<std::uint8_t>(101,cstypes::move_type::walk);
        memory::put<std::uintptr_t>(500,600);
        memory::put<float>(600+0x30,10.f);memory::put<float>(104,10.2f);
        memory::put<math::vector3>(216,{1,0,0});
    };
    reset();fireman feature;command entry;
    feature.on_create_move(&entry);
    assert(feature.active_this_tick() && (entry.buttons.value & cstypes::command_buttons::in_jump));
    // Regression: the old function ignored BOTH falling entry and held jump
    // during the native ignore window. Execute the real production body here.
    memory::put<std::uint8_t>(101,cstypes::move_type::ladder);
    for(int i=2;i<=10;++i) {
        command held;held.command_number=i;held.buttons.value=cstypes::command_buttons::in_jump;
        memory::put<float>(600+0x30,10.f+i*.015625f);
        feature.on_create_move(&held);assert(feature.active_this_tick());
    }
    command ended;ended.command_number=11;memory::put<float>(600+0x30,10.3f);
    feature.on_create_move(&ended);assert(!feature.active_this_tick() && ended.csgo_user_cmd.value.subtick_moves_size()==0);
    // Cooldown cannot immediately reacquire the same contact.
    command cooldown;cooldown.command_number=12;memory::put<std::uint8_t>(101,cstypes::move_type::walk);
    feature.on_create_move(&cooldown);assert(!feature.active_this_tick());
    // Discontinuity resets the prior attempt; no state follows a new sequence.
    command fresh;fresh.command_number=100;feature.on_create_move(&fresh);assert(feature.active_this_tick());
    for(int failure=0;failure<10;++failure) {
        reset();fireman idle;command cmd;
        switch(failure) {
            case 0: systems::g_prediction.value.networked_velocity.z=100;break;
            case 1: systems::g_prediction.value.flags=1;break;
            case 2: memory::put<std::uint8_t>(101,cstypes::move_type::noclip);break;
            case 3: settings::g_movement.fireman.value=false;break;
            case 4: systems::g_local.value.is_alive=false;break;
            case 5: detail::available=false;break;
            case 6: detail::contact=false;break;
            case 7: g_jumpbug.active=true;break;
            case 8: cmd.buttons.value=cstypes::command_buttons::in_attack;break;
            case 9: systems::g_input.fail_after=1;break;
        }
        idle.on_create_move(&cmd);
        assert(!idle.active_this_tick() && cmd.csgo_user_cmd.value.subtick_moves_size()==0);
    }
    reset();
    // Disabled/startup and active->blocked transitions must remain visible;
    // the previous logger emitted nothing when acquisition never succeeded.
    {detail::fireman_diagnostics report;report.enabled=true;report.active=true;report.reason="test-active";}
    const auto before=diag::records.size();
    {detail::fireman_diagnostics report;report.enabled=false;report.reason="test-disabled";}
    assert(diag::records.size()==before+1);
    assert(diag::records.back().find("[fireman-v2] enabled=0 active=0 reason=test-disabled")!=std::string::npos);
    {detail::fireman_diagnostics report;report.enabled=true;report.reason="trace-unavailable";}
    assert(diag::records.back().find("reason=trace-unavailable")!=std::string::npos);
    std::cout<<"PASS: production fireman falling entry, native jump window, cooldown, continuity and inactive/error guards\n";
}
}
