#include <cassert>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <vector>
namespace math {struct vector3{float x{},y{},z{};};}
#include "../project/core/features/movement/texture_contact_probe.hpp"
namespace d=features::movement::detail;
struct hit {float fraction{1.f};math::vector3 normal{},position{0,0,36};bool all_solid{};};
struct box {math::vector3 mins{},maxs{};};
struct probe {
    box bbox{{-16,-16,0},{16,16,72}};
    const std::vector<box>* geometry{};
    int* calls{};
    bool invalid{};
    hit trace(math::vector3 a,math::vector3 b) const {
        ++*calls;
        if(invalid) return {std::numeric_limits<float>::quiet_NaN()};
        hit best{};
        for(const auto& shape:*geometry) {
            // Minkowski expansion: exact swept box against each static box.
            const float lo[]{shape.mins.x-bbox.maxs.x,shape.mins.y-bbox.maxs.y,shape.mins.z-bbox.maxs.z};
            const float hi[]{shape.maxs.x-bbox.mins.x,shape.maxs.y-bbox.mins.y,shape.maxs.z-bbox.mins.z};
            const float from[]{a.x,a.y,a.z},to[]{b.x,b.y,b.z};
            float enter=-1.e30f,leave=1.e30f;math::vector3 normal{};bool miss=false;
            for(int axis=0;axis<3;++axis) {
                const float delta=to[axis]-from[axis];
                if(std::fabs(delta)<1.e-7f) {if(from[axis]<lo[axis]||from[axis]>hi[axis]) {miss=true;break;} continue;}
                float first=(lo[axis]-from[axis])/delta,last=(hi[axis]-from[axis])/delta;
                if(first>last) std::swap(first,last);
                if(first>enter) {enter=first;normal={};const float sign=delta>0?-1.f:1.f;
                    if(axis==0)normal.x=sign;else if(axis==1)normal.y=sign;else normal.z=sign;}
                leave=std::min(leave,last);
            }
            if(miss||enter>leave||leave<0||enter>=best.fraction||enter>1) continue;
            if(enter<0) return {0,{}, {},true};
            best.fraction=enter;best.normal=normal;
        }
        return best;
    }
};
int main() {
    _set_error_mode(_OUT_TO_STDERR);_set_abort_behavior(0,_WRITE_ABORT_MSG|_CALL_REPORTFAULT);
    const math::vector3 from{-18,0,0},to{-14,0,0};
    const auto shape=[](float low,float high){return box{{0,-64,low},{8,64,high}};};
    std::vector<box> geometry;int calls=0;probe p{};p.geometry=&geometry;p.calls=&calls;
    const auto check=[&](d::texture_contact_zone expected) {
        calls=0;const auto result=d::probe_texture_contact_zone(p,from,to);
        assert(result.zone==expected);assert(result.traces==calls&&calls<=3);
    };
    geometry={shape(71,74)};check(d::texture_contact_zone::head);
    geometry={shape(-2,1)};check(d::texture_contact_zone::foot);
    geometry={shape(30,40)};check(d::texture_contact_zone::body_or_multiple);
    geometry={shape(-10,80)};check(d::texture_contact_zone::body_or_multiple);
    geometry={shape(71,74),shape(-2,1)};check(d::texture_contact_zone::body_or_multiple);
    geometry.clear();check(d::texture_contact_zone::none);
    geometry={shape(53,56)};p.bbox.maxs.z=54;check(d::texture_contact_zone::head);
    p.invalid=true;check(d::texture_contact_zone::unknown);p.invalid=false;
    calls=0;assert(d::probe_texture_contact_zone(p,from,to,2).zone==d::texture_contact_zone::unknown&&calls==0);
    calls=0;assert(d::probe_texture_contact_zone(p,from,from).zone==d::texture_contact_zone::unknown&&calls==0);
    std::cout<<"PASS: full hull differential contact localization (head,foot,body,multiple,standing,crouched), centred hit.position ignored, invalid and trace budget\n";
}
