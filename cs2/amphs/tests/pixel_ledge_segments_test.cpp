#include <cassert>
#include <cstdlib>
#include <iostream>
#include <optional>
namespace math {
struct vector3 {
    float x{},y{},z{};
    vector3 operator+(vector3 v) const {return {x+v.x,y+v.y,z+v.z};}
    vector3 operator*(float s) const {return {x*s,y*s,z*s};}
};
}
#include "../project/core/features/movement/pixel_ledge_segments.hpp"
#include "../project/core/features/movement/pixel_surf_forecast.hpp"
namespace d=features::movement::detail;
struct hit {float fraction{1};math::vector3 normal{};bool all_solid{};};
hit box(math::vector3 a,math::vector3 b) {
    const float lo[]{0,-256,-64},hi[]{128,256,0};
    const float start[]{a.x,a.y,a.z},end[]{b.x,b.y,b.z};
    float enter=-1e30f,leave=1e30f;math::vector3 normal{};
    for(int i=0;i<3;++i) {
        const float delta=end[i]-start[i];
        if(std::fabs(delta)<1e-7f) {if(start[i]<lo[i]||start[i]>hi[i]) return {};continue;}
        float first=(lo[i]-start[i])/delta,last=(hi[i]-start[i])/delta;
        const float sign=delta>0?-1.f:1.f;
        if(first>last)std::swap(first,last);
        if(first>enter) {enter=first;normal={};if(i==0)normal.x=sign;else if(i==1)normal.y=sign;else normal.z=sign;}
        leave=std::min(leave,last);
    }
    if(enter>leave||leave<0||enter>1) return {};
    if(enter<0) return {0,{},true};
    return {enter,normal,false};
}
int main() {
    _set_error_mode(_OUT_TO_STDERR);_set_abort_behavior(0,_WRITE_ABORT_MSG|_CALL_REPORTFAULT);
    std::array<d::world_edge_segment,64> merged{};
    const auto segment=[](float x,float y,float z,float end){return d::world_edge_segment{{x,y,z},{x,end,z},{-1,0,0}};};
    // Reverse endpoints, unsorted touching intervals and overlap form one line.
    std::array chain{segment(0,16,0,32),segment(0,0,0,-16),segment(0,16,0,0),segment(0,-8,0,8)};
    assert(d::merge_pixel_ledge_segments(chain,merged)==1);
    assert(std::fabs(std::fabs(merged[0].b.y-merged[0].a.y)-48.f)<.001f);
    // A real gap, a parallel nearby face, height step and corner stay separate.
    std::array separate{segment(0,0,0,16),segment(0,16.25f,0,32),segment(.25f,0,0,16),segment(0,0,.25f,16),
        d::world_edge_segment{{0,16,0},{16,16,0},{0,-1,0}}};
    assert(d::merge_pixel_ledge_segments(separate,merged)==5);
    assert(d::merge_pixel_ledge_segments({},merged)==0);
    // Actual point-scanner output: many grid fragments describe one long wall.
    d::world_edge_scan scanner;bool ready=false;
    for(int tick=1;tick<=100&&!ready;++tick) ready=scanner.advance(1,tick,{-32,0,48},box,32);
    assert(ready&&scanner.segments.size()>2);
    const int count=d::merge_pixel_ledge_segments(scanner.segments,merged);
    assert(count==1);
    const float length=std::fabs(merged[0].b.y-merged[0].a.y);
    assert(length>=224.f);
    const auto target=[](d::world_edge_segment edge) {
        edge.a=edge.a+edge.outward*16.f+math::vector3{0,0,-.25f};
        edge.b=edge.b+edge.outward*16.f+math::vector3{0,0,-.25f};
        return d::pixel_target{edge.outward,d::surf_dot(edge.a,edge.outward),edge.a,true,true,edge.b};
    };
    // At a scanner seam, sideways motion should preserve more speed along the
    // continuous wall. Treating the first tiny triangle as a real endpoint
    // instead introduces a braking input before the jumping player arrives.
    const d::surf_physics physics{800,12,250,30,1,.7f};
    const math::vector3 at{-28,-32,20},velocity{0,100,-50};
    const d::world_edge_segment* fragment=nullptr;
    for(const auto& edge:scanner.segments)
        if(std::min(edge.a.y,edge.b.y)<=-32.f&&std::max(edge.a.y,edge.b.y)>=-32.f) {fragment=&edge;break;}
    assert(fragment);
    const auto before=d::pixel_approach_wish(target(*fragment),16,.05f,1,at,velocity,physics,0,0);
    const auto after=d::pixel_approach_wish(target(merged[0]),16,.05f,1,at,velocity,physics,0,0);
    auto old_velocity=velocity,new_velocity=velocity;
    d::pixel_air(physics,before).apply(old_velocity,1.f/64.f);
    d::pixel_air(physics,after).apply(new_velocity,1.f/64.f);
    std::cout<<"scanner fragments="<<scanner.segments.size()<<" merged="<<count<<" length="<<length
        <<" lateral before="<<old_velocity.y<<" after="<<new_velocity.y<<std::endl;
    assert(old_velocity.y<velocity.y-1.f);
    assert(new_velocity.y>old_velocity.y+30.f);
    // In-place use is safe and the physical outside endpoints are unchanged.
    std::copy(scanner.segments.begin(),scanner.segments.end(),merged.begin());
    assert(d::merge_pixel_ledge_segments(std::span<const d::world_edge_segment>(merged.data(),scanner.segments.size()),merged)==1);
    assert(std::fabs(std::fabs(merged[0].b.y-merged[0].a.y)-length)<.001f);
    std::cout<<"PASS: scanner contour continuity, reduced artificial lateral brake, finite endpoints, gaps, corners, height and parallel-face isolation\n";
}
