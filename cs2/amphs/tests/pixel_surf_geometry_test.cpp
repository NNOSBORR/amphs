#include <cassert>
#include <cstdlib>
#include <iostream>
#include <optional>
namespace math {
struct vector3 {
    float x{},y{},z{};
    vector3 operator+(vector3 v) const {return {x+v.x,y+v.y,z+v.z};}
    vector3 operator*(float f) const {return {x*f,y*f,z*f};}
};
}
#include "../project/core/features/movement/pixel_surf_prediction.hpp"
#include "../project/core/features/movement/surf_edge_contact.hpp"
#include "../project/core/features/movement/pixel_surf_entry.hpp"
namespace d=features::movement::detail;
struct hit {float fraction{1};math::vector3 normal{};bool all_solid{};};

// Swept player AABB against an actual finite box. Inset behavior follows hull
// dimensions, rather than returning a special canned answer to inset probes.
std::optional<hit> sweep_box(math::vector3 from,math::vector3 to,bool inset,
    math::vector3 box_min,math::vector3 box_max) {
    const float half=inset?14.f:16.f;
    const float low[]={box_min.x-half,box_min.y-half,box_min.z-72.f};
    const float high[]={box_max.x+half,box_max.y+half,box_max.z};
    const float a[]={from.x,from.y,from.z},b[]={to.x,to.y,to.z};
    float enter=-1.e30f,leave=1.e30f;
    math::vector3 normal{};
    for(int axis=0;axis<3;++axis) {
        const float delta=b[axis]-a[axis];
        if(std::fabs(delta)<1.e-7f) {
            if(a[axis]<=low[axis] || a[axis]>=high[axis]) return hit{};
            continue;
        }
        float t1=(low[axis]-a[axis])/delta,t2=(high[axis]-a[axis])/delta;
        const float sign=delta>0?-1.f:1.f;
        if(t1>t2) std::swap(t1,t2);
        if(t1>enter) {enter=t1;normal={};if(axis==0)normal.x=sign;else if(axis==1)normal.y=sign;else normal.z=sign;}
        leave=std::min(leave,t2);
    }
    if(enter>leave || leave<0 || enter>1) return hit{};
    if(enter<0) return hit{0,{},true};
    return hit{enter,normal,false};
}
std::optional<hit> box_trace(math::vector3 from,math::vector3 to,bool inset) {
    return sweep_box(from,to,inset,{0,-128,0},{64,128,8});
}
std::optional<hit> wall_lip_trace(math::vector3 from,math::vector3 to,bool inset) {
    const auto shelf=box_trace(from,to,inset);
    const auto wall=sweep_box(from,to,inset,{.25f,-128,8},{64,128,128});
    if(wall->all_solid || shelf->all_solid) return hit{0,{},true};
    return wall->fraction<shelf->fraction ? wall : shelf;
}

int main() {
    _set_error_mode(_OUT_TO_STDERR);
    _set_abort_behavior(0,_WRITE_ABORT_MSG|_CALL_REPORTFAULT);
    const d::surf_physics physics{800,12,250,30,1,.7f};
    const math::vector3 origin{-16.25f,0,10},velocity{0,80,-80};
    auto end=origin+velocity*(2.f/64.f);end.z-=400.f*(2.f/64.f)*(2.f/64.f);
    assert(!d::find_surf_target(origin,end,.7f,box_trace));
    int calls=0;
    auto trace=[&](auto from,auto to,bool inset){++calls;return box_trace(from,to,inset);};
    const auto edge=d::find_nearby_surf_target(origin,end,.7f,2.f,trace);
    assert(edge && !edge->corner && edge->normal.x<-.99f && calls<=48);
    // Do not brake the player's 80 u/s along the lip to reach a fixed XY point.
    const auto input=d::surf_target_input(d::surf_sub(edge->position,origin),velocity,edge->normal,{0,1,0},false,physics);
    assert(input.x>0 && input.y==0);
    for(bool digital:{false,true}) {
        auto forecast=d::forecast_surf(origin,velocity,d::make_surf_control(input.x,input.y,0,digital),0,physics,box_trace);
        assert(forecast.valid && forecast.contacts>0 && forecast.velocity.y>=80.f);
        assert(forecast.origin.y>origin.y && forecast.origin.x>-16.f && forecast.origin.x<-14.f);
        // Once acquired, repeat discovery/control/sweeps while travelling along
        // the finite lip. A one-frame contact is insufficient to call it surfing.
        for(int tick=0;tick<20;++tick) {
            auto next=forecast.origin+forecast.velocity*(2.f/64.f);
            next.z-=400.f*(2.f/64.f)*(2.f/64.f);
            auto target=d::find_nearby_surf_target(forecast.origin,next,.7f,2.f,box_trace);
            assert(target);
            auto steer=d::surf_target_input(d::surf_sub(target->position,forecast.origin),forecast.velocity,
                target->normal,{0,1,0},target->corner,physics);
            forecast=d::forecast_surf(forecast.origin,forecast.velocity,
                d::make_surf_control(steer.x,steer.y,0,digital),0,physics,box_trace);
            assert(forecast.valid && forecast.catchable && forecast.velocity.y>=80.f);
            assert(std::fabs(forecast.origin.z-8.f)<.001f);
        }
    }
    auto corner=d::find_nearby_surf_target({-16.25f,-144.25f,10},{-16.25f,-144.25f,7},.7f,2.f,box_trace);
    assert(corner && corner->corner && corner->normal.x<0 && corner->normal.y<0);
    // A quarter-unit lip protrudes from a wall. The wall is encountered before
    // the supporting top; an inward neighbor probe starts inside solid wall.
    // Both are ordinary geometry, not reasons to discard the exposed lip.
    const math::vector3 approach{80,80,-80};
    auto lip_end=origin+approach*(2.f/64.f);lip_end.z-=400.f/1024.f;
    const auto first=wall_lip_trace(origin,lip_end,false);
    assert(first && first->fraction<1 && first->normal.x<-.99f);
    const auto lip=d::find_nearby_surf_target(origin,lip_end,.7f,2.f,wall_lip_trace);
    assert(lip && lip->normal.x<-.99f && !lip->corner);
    assert(lip->position.x>-16.f && lip->position.x<-15.75f);
    // At a centered lip, tangential travel must survive even with no held key.
    auto neutral=d::surf_target_input({},velocity,{-1,0,0},{},false,physics);
    assert(neutral.x==0 && neutral.y==0);
    // Broad platforms and walls without a reachable top cannot become catches.
    assert(!d::find_nearby_surf_target({20,0,10},{20,0,7},.7f,2.f,box_trace));
    assert(!d::find_nearby_surf_target({-16.25f,0,4},{-16.25f,0,1},.7f,2.f,box_trace));
    auto interrupted=[](auto,auto,bool)->std::optional<hit>{return {};};
    assert(!d::find_nearby_surf_target(origin,end,.7f,2.f,interrupted));
    // Acquisition has to reach the old local scan of an actual finite face.
    // It is not a modified surf/retention controller.
    struct entry_probe {
        bool invalid{},grounded{};
        hit trace(math::vector3 a,math::vector3 b) const {
            if(invalid) return {0,{},true};
            auto result=*wall_lip_trace(a,b,false);
            if(grounded && b.z<a.z) return {0,{0,0,1},false};
            return result;
        }
    };
    for(float yaw : {0.f,45.f,90.f,135.f,180.f,-45.f,-90.f}) {
        int calls=0;
        auto entry=d::find_pixel_entry(entry_probe{},{-22,0,40},{0,80,-20},yaw,physics,&calls);
        assert(entry && calls<=d::pixel_entry_trace_limit);
        // Full-strength key, heading carried by the command yaw (<=22.5 deg turn).
        const float radians=(yaw+entry->yaw_delta)*std::numbers::pi_v<float>/180.f;
        const float wx=std::cos(radians)*entry->forward-std::sin(radians)*entry->left;
        assert(wx>0.f && entry->ticks<=d::pixel_entry_horizon && entry->distance>5.f && entry->distance<=16.f);
        assert(std::fabs(entry->yaw_delta)<=22.51f && entry->encoding>=0);
    }
    const auto entry_corner=d::find_pixel_entry(entry_probe{},{-22,-150,40},{0,80,-20},0,physics);
    assert(entry_corner && entry_corner->forward>0.f && entry_corner->ticks<=d::pixel_entry_horizon);
    assert(!d::find_pixel_entry(entry_probe{},{-60,0,40},{0,80,-20},0,physics));
    assert(!d::find_pixel_entry(entry_probe{},{-22,141,40},{0,200,-20},0,physics));
    assert(!d::find_pixel_entry(entry_probe{},{-22,0,40},{-200,0,-20},0,physics));
    assert(!d::find_pixel_entry(entry_probe{true,false},{-22,0,40},{0,80,-20},0,physics));
    assert(!d::find_pixel_entry(entry_probe{false,true},{-22,0,40},{0,80,-20},0,physics));
    std::cout<<"PASS: finite box swept hull, off-path edge acquisition, preserved along-edge speed, unsupported wall rejection\n";
}
