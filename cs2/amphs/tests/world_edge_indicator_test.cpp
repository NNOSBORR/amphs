#include <cassert>
#include <cstdlib>
#include <iostream>
#include <limits>
namespace math {
struct vector3 {
    float x{},y{},z{};
    vector3 operator+(vector3 v) const {return {x+v.x,y+v.y,z+v.z};}
    vector3 operator*(float s) const {return {x*s,y*s,z*s};}
};
}
#include "../project/core/features/movement/world_edge_indicator.hpp"
namespace d=features::movement::detail;
struct hit {float fraction{1};math::vector3 normal{};bool all_solid{};};
hit box(math::vector3 a,math::vector3 b) {
    const float lo[]{-40,-32,-64},hi[]{56,48,32};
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
    if(enter>leave || leave<0 || enter>1) return {};
    if(enter<0) return {0,{},true};
    return {enter,normal,false};
}
math::vector3 rotate(math::vector3 v,float angle) {
    return {std::cos(angle)*v.x-std::sin(angle)*v.y,std::sin(angle)*v.x+std::cos(angle)*v.y,v.z};
}
int main() {
    _set_error_mode(_OUT_TO_STDERR);_set_abort_behavior(0,_WRITE_ABORT_MSG|_CALL_REPORTFAULT);
    // Finite world box: draw its actual top boundaries, never hull-expanded
    // lines at +/-16 or grid-cell diagonals cutting across its corners.
    for(float angle:{0.f,.31f,.78539816f}) {
        d::world_edge_scan scan;
        int calls=0,sides=0,side_hits=0,views=0;bool ready=false;
        const auto trace=[&](math::vector3 a,math::vector3 b) {
            ++calls;auto h=box(rotate(a,-angle),rotate(b,-angle));h.normal=rotate(h.normal,angle);
            if(a.z==b.z) {++sides;side_hits+=h.fraction<1 && !h.all_solid;}
            if(a.z==112.f)++views;
            return h;
        };
        for(int command=1;command<=80 && !ready;++command) {
            const int before=calls;
            ready=scan.advance(1,command,{-64,-64,48},trace,24);
            assert(calls-before<=24 && scan.last_traces<=24);
        }
        if(!ready || scan.segments.empty()) std::cerr<<"angle="<<angle<<" calls="<<calls<<" sides="<<sides<<" side_hits="<<side_hits<<" views="<<views<<" ready="<<ready<<'\n';
        assert(ready && !scan.segments.empty());
        for(const auto& segment:scan.segments) {
            assert(std::fabs(std::hypot(segment.outward.x,segment.outward.y)-1.f)<.001f);
            const auto local_normal=rotate(segment.outward,-angle);
            assert(std::fabs(local_normal.x)>.99f || std::fabs(local_normal.y)>.99f);
            for(auto p:{segment.a,segment.b,(segment.a+segment.b)*.5f}) {
                p=rotate(p,-angle);
                const float error=std::min({std::fabs(p.x+40),std::fabs(p.x-56),std::fabs(p.y+32),std::fabs(p.y-48)});
                assert(error<.15f && std::fabs(p.z-32.25f)<.01f);
                assert(p.x>=-40.2f && p.x<=56.2f && p.y>=-32.2f && p.y<=48.2f);
            }
        }
        scan.advance(2,81,{1000,1000,48},trace,24);
        assert(scan.segments.empty());
    }
    // Infinite ground and smooth slopes do not acquire fabricated ledges.
    for(float slope:{0.f,.4f}) {
        d::world_edge_scan scan;bool ready=false;
        const auto plane=[&](math::vector3 a,math::vector3 b) {
            const float numerator=slope*a.x-a.z,denominator=(b.z-a.z)-slope*(b.x-a.x);
            if(std::fabs(denominator)<1e-7f) return hit{};
            const float t=numerator/denominator;
            const float length=std::hypot(slope,1.f);
            return t>=0 && t<1 ? hit{t,{-slope/length,0,1.f/length},false} : hit{};
        };
        for(int i=1;i<40&&!ready;++i)ready=scan.advance(1,i,{0,0,48},plane);
        assert(ready && scan.segments.empty());
    }
    // Unreadable traces fail closed. Occlusion must suppress an otherwise
    // visible contour, including endpoints and not just its midpoint.
    for(bool invalid:{false,true}) {
        d::world_edge_scan scan;bool ready=false;
        const auto trace=[&](math::vector3 a,math::vector3 b) {
            if(invalid)return hit{std::numeric_limits<float>::quiet_NaN(),{},false};
            if(a.z==112.f) return hit{.25f,{1,0,0},false};
            return box(a,b);
        };
        for(int i=1;i<80&&!ready;++i)ready=scan.advance(1,i,{-64,-64,48},trace);
        assert(ready && scan.segments.empty());
    }
    std::cout<<"PASS: world-aligned and rotated box contours, exact corners, no flat-floor/ramp edges, occlusion, reset and per-command budget\n";
}
