#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <iostream>
#include <limits>
#include <cstdint>
#include <optional>
#include <cstring>
#include <string_view>
#include "../project/core/features/movement/subtick_schedule.hpp"

// Small protobuf substitute for running the actual hook finalization block.
namespace proto {
struct subtick_move_step {
    float fw{}, lt{}, time{};
    int button_value{};
    bool pressed{};
    float pitch{},yaw{};
    int button() const {return button_value;}
    void set_button(int v) { button_value=v; }
    void set_pressed(bool v) {pressed=v;}
    void set_pitch_delta(float v) {pitch=v;}
    void set_yaw_delta(float v) {yaw=v;}
    void set_when(float v) { time=v; }
    void set_analog_forward_delta(float v) { fw=v; }
    void set_analog_left_delta(float v) { lt=v; }
    float analog_forward_delta() const { return fw; }
    float analog_left_delta() const { return lt; }
    float when() const { return time; }
};
template<class T> T* impl_ptr(void* p) { return static_cast<T*>(p); }
struct field {
    struct rep { void* elements[32]{}; } storage;
    rep* m_rep{&storage};
    int m_current_size{};
    std::array<subtick_move_step,32> steps{};
};
struct angles {
    float yaw{},pitch{},roll{};
    float y() const { return yaw; }
    void set_x(float v) {pitch=v;}
    void set_y(float v) {yaw=v;}
    void set_z(float v) {roll=v;}
};
struct base {
    field moves;
    float fw{},lt{};
    angles view{};
    bool has_view{true};
    int subtick_moves_size() const { return moves.m_current_size; }
    field* mutable_subtick_moves() { return &moves; }
    subtick_move_step* mutable_subtick_moves(int i) {return impl_ptr<subtick_move_step>(moves.storage.elements[i]);}
    angles* mutable_viewangles() {return has_view ? &view : nullptr;}
    float forwardmove() const { return fw; }
    float leftmove() const { return lt; }
    void set_forwardmove(float v) { fw=v; }
    void set_leftmove(float v) { lt=v; }
    const angles* viewangles() const { return has_view ? &view : nullptr; }
};
}
namespace fireman_tests {struct command;}
namespace systems {
struct prediction {
    struct state {
        struct axes {
            float x{},y{},z{};
            axes operator+(axes v) const {return {x+v.x,y+v.y,z+v.z};}
            axes operator*(float f) const {return {x*f,y*f,z*f};}
        } last_movement_impulses,networked_origin,networked_velocity;
        int flags{};
    } value;
    const state& pre() const { return value; }
    // Frame de yaw dos impulsos: gravado no fim do create_move, lido no tick
    // seguinte por quem reusa last_movement_impulses como vetor (airstrafe).
    float applied_yaw{};
    bool has_applied_yaw{};
    void set_last_applied_yaw(float y) { applied_yaw=y; has_applied_yaw=true; }
    void clear_last_applied_yaw() { has_applied_yaw=false; }
} g_prediction;
struct input {
    using usercmd=fireman_tests::command;
    int fail_after{32};
    proto::subtick_move_step* acquire_subtick_step(proto::field* field) {
        if (!field || field->m_current_size >= fail_after) return nullptr;
        auto i=field->m_current_size++;
        auto* step=&field->steps[i];
        *step={};
        field->storage.elements[i]=step;
        return step;
    }
} g_input;
}

void finalize(proto::base* final_base) {
// Generated directly from cheat.cpp by run_movement_tests.py, not a copy of the algorithm.
#include "movement_finalization.inc"
}

#include "fireman_cases.hpp"
#include "fireman_feature_cases.hpp"

int main() {
    _set_error_mode(_OUT_TO_STDERR);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    fireman_tests::run();
    fireman_tests::run_feature();
    using features::movement::detail::make_subtick_schedule;
    for (int used=-1;used<=33;++used) {
        for (int quantum=0;quantum<=4096;++quantum) {
            float last=static_cast<float>(quantum)/4096.0f;
            auto schedule=make_subtick_schedule(last,used);
            if (used<0 || used>=28 || last>=63.0f/64.0f) {
                assert(schedule.count==0);
                continue;
            }
            assert(schedule.count>=0 && schedule.count<=16);
            assert(schedule.count+used<=28);
            float previous=last;
            for (int i=1;i<=schedule.count;++i) {
                float when=schedule.when(i);
                assert(when>previous && when<1.0f);
                assert(when*64.0f==std::floor(when*64.0f));
                previous=when;
            }
        }
    }
    assert(make_subtick_schedule(std::numeric_limits<float>::quiet_NaN(),0).count==0);
    assert(make_subtick_schedule(std::numeric_limits<float>::infinity(),0).count==0);
    assert(make_subtick_schedule(-0.1f,0).count==0);

    // Press, release, reverse and diagonal changes with a yaw-only chain must
    // arrive this tick, while preserving the command's shared step budget.
    for (float before : {-1.0f,0.0f,1.0f}) for (float after : {-1.0f,0.0f,1.0f}) {
        proto::base base;
        base.fw=after; base.lt=-after;
        systems::g_prediction.value.last_movement_impulses={before,-before,0.0f};
        for (int i=0;i<16;++i) {
            auto* step=systems::g_input.acquire_subtick_step(&base.moves);
            step->time=static_cast<float>(16-i)/64.0f;
        }
        finalize(&base);
        float fw=before,lt=-before,prev=-1;
        for (int i=0;i<base.moves.m_current_size;++i) {
            auto* step=proto::impl_ptr<proto::subtick_move_step>(base.moves.storage.elements[i]);
            assert(step->when()>=prev); prev=step->when();
            fw+=step->fw;lt+=step->lt;
        }
        assert(fw==after && lt==-after);
        assert(base.fw==0 && base.lt==0);
        assert(base.moves.m_current_size==(before==after?16:17));
    }
    // Existing analog chains are authoritative; never apply their delta twice.
    proto::base chain;
    chain.fw=1.0f;
    systems::g_prediction.value.last_movement_impulses={};
    auto* intentional=systems::g_input.acquire_subtick_step(&chain.moves);
    intentional->fw=0.25f;
    finalize(&chain);
    assert(chain.moves.m_current_size==1 && intentional->fw==0.25f);

    // Equal-time button transitions retain insertion order after stable sorting.
    proto::base buttons;
    for (int i=0;i<3;++i) {
        auto* step=systems::g_input.acquire_subtick_step(&buttons.moves);
        step->time=i==0?0.75f:0.5f; step->set_button(i);
    }
    finalize(&buttons);
    assert(proto::impl_ptr<proto::subtick_move_step>(buttons.moves.storage.elements[0])->button()==1);
    assert(proto::impl_ptr<proto::subtick_move_step>(buttons.moves.storage.elements[1])->button()==2);
    assert(proto::impl_ptr<proto::subtick_move_step>(buttons.moves.storage.elements[2])->button()==0);

    // O yaw que sai no pb tem que ser gravado, porque e o frame em que os
    // impulsos deste tick foram escritos. Sem ele o airstrafe reusa
    // last_movement_impulses como vetor num frame de yaw diferente do que os
    // gerou, e o wishdir simulado diverge do aplicado (bhop + yaw girando).
    proto::base stamped;
    stamped.view.yaw=137.5f;
    systems::g_prediction.clear_last_applied_yaw();
    finalize(&stamped);
    assert(systems::g_prediction.has_applied_yaw);
    assert(systems::g_prediction.applied_yaw==137.5f);

    // Sem viewangles nao da para afirmar frame nenhum: tem que invalidar, nao
    // deixar o valor velho passar por atual.
    proto::base unstamped;
    unstamped.has_view=false;
    finalize(&unstamped);
    assert(!systems::g_prediction.has_applied_yaw);

    std::cout << "PASS: 143395 schedule cases, invalid inputs, key transitions, analog-chain isolation, stable ordering and applied-yaw stamping\n";
}
