// Texture Bug wall strafe math (texture_bug_strafe.hpp): the push projects the
// magic on the motion, points into the wall, keeps the locked parallel when
// moving straight at the face, and the glide detector matches the reference.
#include <cassert>
#include <cmath>
#include <iostream>

namespace math { struct vector3 { float x{},y{},z{}; }; }
#include "../project/core/features/movement/texture_bug_strafe.hpp"

int main() {
    using namespace features::movement::detail;
    constexpr float deg=3.14159265f/180.f;
    // Turn: 0 at/below the magic, 90 - acos(m/s) above it.
    assert(tb_turn_angle(20.f,tb_magic_default)==0.f);
    assert(tb_turn_angle(tb_magic_default,tb_magic_default)==0.f);
    for(const float speed:{60.f,120.f,250.f,400.f}) {
        const float turn=tb_turn_angle(speed,tb_magic_default);
        assert(turn>0.f && turn<90.f);
        // Wall on the left of a +x glide (normal -y): wish toward +y, v.wish = magic.
        const float parallel=tb_pick_parallel(-90.f,0.f,0.f,false);
        assert(std::fabs(tb_yaw(parallel))<1e-3f);
        const bool left=tb_wall_left(parallel,0.f,-1.f);
        assert(left);
        const float wish=tb_wish_yaw(parallel,left,turn);
        const float along=speed*std::cos(wish*deg),into=std::sin(wish*deg);
        assert(std::fabs(along-tb_magic_default)<1e-2f);
        assert(into>0.f);
        // Mirror: wall on the right (normal +y) -> wish toward -y.
        const bool right_left=tb_wall_left(parallel,0.f,1.f);
        assert(!right_left);
        const float wish_r=tb_wish_yaw(parallel,right_left,turn);
        assert(std::sin(wish_r*deg)<0.f && std::fabs(speed*std::cos(wish_r*deg)-tb_magic_default)<1e-2f);
    }
    // Parallel follows the motion; straight at the wall it keeps the lock.
    assert(std::fabs(tb_yaw(tb_pick_parallel(0.f,80.f,0.f,false)-90.f))<1e-3f);
    assert(std::fabs(tb_yaw(tb_pick_parallel(0.f,-80.f,0.f,false)+90.f))<1e-3f);
    assert(std::fabs(tb_yaw(tb_pick_parallel(0.f,182.f,-90.f,true)+90.f))<1e-3f);
    assert(std::fabs(tb_yaw(tb_pick_parallel(0.f,178.f,90.f,true)-90.f))<1e-3f);
    // Glide signature (reference detector).
    assert(tb_glide_vz(0.2f,-30.f) && tb_glide_vz(-6.25f,-300.f) && tb_glide_vz(-40.f,-41.f));
    assert(!tb_glide_vz(-50.f,-37.5f) && !tb_glide_vz(120.f,132.5f));
    std::cout<<"PASS: texture bug wall strafe math (magic projection, wall side, parallel lock, glide signature)\n";
}
