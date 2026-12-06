#pragma once
#include <cstdint>
namespace cstypes::command_buttons {
    constexpr std::uint64_t in_attack=1,in_jump=2,in_duck=4,in_forward=8,in_back=16,in_use=32,in_moveleft=512,in_moveright=1024;
}
#include "../project/core/features/movement/fireman_control.hpp"

namespace fireman_tests {
struct vector {
    float x{},y{},z{};
    vector operator+(vector v) const {return {x+v.x,y+v.y,z+v.z};}
    vector operator*(float f) const {return {x*f,y*f,z*f};}
};
struct hit {bool all_solid{};float fraction{1.f};vector normal{};};
struct command {
    std::intptr_t command_number{1};
    struct {std::uint64_t value{},value_changed{};} buttons;
    struct {proto::base value;proto::base* mutable_base(){return &value;}} csgo_user_cmd;
};
void run() {
    using namespace features::movement::detail;
    using namespace cstypes::command_buttons;
    // A finite ladder spans y=[0,64], hull radius 16. Its side edge is y=-16.
    int traces{};
    const auto ladder=[&](vector from,vector to)->hit {
        ++traces;
        if(from.y < -16.f || from.y > 80.f || to.x>=from.x || from.x>18.f) return {};
        return {false,.5f,{1,0,0}};
    };
    const auto entry=find_fireman_entry(vector{17,-12,40},0.f,ladder);
    assert(entry && entry->x==1.f && entry->y==0.f && traces<=32);
    assert(!find_fireman_entry(vector{17,32,40},0.f,ladder)); // middle
    assert(!find_fireman_entry(vector{22,-12,40},0.f,ladder)); // out of reach
    assert(!find_fireman_entry(vector{},0.f,[](vector,vector){return hit{true,0,{1,0,0}};}));
    assert(!find_fireman_entry(vector{},0.f,[](vector,vector){return hit{false,.5f,{0,0,1}};}));
    assert(!find_fireman_entry(vector{},NAN,ladder));
    assert(!fireman_hit(hit{false,NAN,{1,0,0}}));

    for(float before:{-1.f,0.f,1.f}) for(float side:{-1.f,0.f,1.f}) for(bool holding:{false,true}) {
        command cmd;
        auto& base=cmd.csgo_user_cmd.value;
        cmd.buttons.value=in_back|in_use|in_duck|(holding ? in_jump : 0);
        auto* old=systems::g_input.acquire_subtick_step(&base.moves);
        old->set_button(static_cast<int>(in_jump|in_use));old->set_pressed(false);
        old->time=.5f;old->fw=.75f;old->lt=.25f;old->pitch=5.f;old->yaw=12.f;
        assert(write_fireman_command(&cmd,vector{before,side,0},*entry,systems::g_input));
        assert(cmd.buttons.value==(in_forward|in_jump|in_use|in_duck));
        assert(old->button()==in_use && old->fw==0 && old->lt==0 && old->pitch==0 && old->yaw==0);
        assert(base.view.pitch==0 && std::abs(base.view.yaw)==180.f);
        systems::g_prediction.value.last_movement_impulses={before,side,0};
        finalize(&base); // actual production finalizer, including stable sort
        float forward=before,left=side;bool jump=holding;int presses{};
        for(int i=0;i<base.subtick_moves_size();++i) {
            const auto step=base.mutable_subtick_moves(i);
            if(step->button()) {
                if(step->button() & in_jump) {jump=step->pressed;++presses;}
            } else {forward+=step->fw;left+=step->lt;}
        }
        assert(forward==1.f && left==0.f && jump && presses==1);
        assert(base.fw==0 && base.lt==0 && base.subtick_moves_size()==3);
    }
    // Either allocation failing leaves visible history/angles/buttons intact.
    for(int fail:{0,1}) {
        command cmd;auto& base=cmd.csgo_user_cmd.value;
        base.fw=-1;base.view.yaw=37;cmd.buttons.value=in_use;
        systems::g_input.fail_after=fail;
        assert(!write_fireman_command(&cmd,vector{},*entry,systems::g_input));
        assert(base.subtick_moves_size()==0 && base.fw==-1 && base.view.yaw==37 && cmd.buttons.value==in_use);
    }
    systems::g_input.fail_after=32;
    command full;
    auto& base=full.csgo_user_cmd.value;
    for(int i=0;i<30;++i) systems::g_input.acquire_subtick_step(&base.moves);
    assert(!write_fireman_command(&full,vector{},*entry,systems::g_input));
    assert(base.subtick_moves_size()==30);
    command invalid;
    assert(!write_fireman_command(&invalid,vector{NAN,0,0},*entry,systems::g_input));
    invalid.csgo_user_cmd.value.has_view=false;
    assert(!write_fireman_command(&invalid,vector{},*entry,systems::g_input));
    std::cout<<"PASS: fireman edge geometry, held jump, competing subticks, actual finalizer, allocation rollback and invalid inputs\n";
}
}
