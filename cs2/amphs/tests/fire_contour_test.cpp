#include "../project/core/features/esp/fire_contour.hpp"
#include <cassert>
#include <chrono>
#include <iostream>
#include <limits>
using namespace features::esp::fire_contour;

float perimeter(const std::vector<segment>& segments) {
    float result=0;for(auto e:segments) {assert(finite(e.a)&&finite(e.b));result+=distance_xy(e.a,e.b);}return result;
}
int main()
{
    assert(build({}).empty());
    std::vector<cell> cells{{{0,0,0},{0,0,0},{0,0,1},20},{{80,0,0},{0,0,0},{0,0,1},20}};
    auto joined=build(cells);
    assert(!joined.empty());
    assert(std::fabs(perimeter(joined)-(160+2*3.14159265f*20))<5);
    for(auto edge:joined) {
        const auto p=mix(edge.a,edge.b,.5f);
        if(p.x>5 && p.x<75) assert(std::fabs(p.y)>18); // No interior rings along spread links.
    }
    // Without a parent link these separated patches retain separate outlines.
    cells[1].parent=cells[1].center;
    auto separated=build(cells);
    assert(std::fabs(perimeter(separated)-4*3.14159265f*20)<8);
    for(auto e:separated) {
        const auto p=mix(e.a,e.b,.5f);
        assert(p.x<21 || p.x>59);
    }
    // L-shaped expansion must not become a convex hull crossing the empty corner.
    cells={{{0,0,0},{0,0,0},{0,0,1},12},{{80,0,0},{0,0,0},{0,0,1},12},{{80,80,0},{80,0,0},{0,0,1},12}};
    for(auto e:build(cells)) {
        const auto p=mix(e.a,e.b,.5f);
        const float horizontal=std::hypot(p.x-std::clamp(p.x,0.0f,80.0f),p.y);
        const float vertical=std::hypot(p.x-80,p.y-std::clamp(p.y,0.0f,80.0f));
        if(std::fabs(std::min(horizontal,vertical)-12)>=1.5f)
            std::cerr<<"Corner error at "<<p.x<<","<<p.y<<": "<<std::min(horizontal,vertical)-12<<"\n";
        assert(std::fabs(std::min(horizontal,vertical)-12)<1.5f);
    }
    cells={{{0,0,0},{0,0,0},{0,0,1},20},{{0,0,64},{0,0,64},{0,0,1},20}};
    auto floors=build(cells);
    assert(std::fabs(perimeter(floors)-4*3.14159265f*20)<8);
    for(auto e:floors) assert(e.a.z==e.b.z && (e.a.z==0 || e.a.z==64));
    cells[0].radius=std::numeric_limits<float>::quiet_NaN();cells[1].center.x=1e30f;
    assert(build(cells).empty());
    cells.clear();
    for(int i=0;i<64;++i) {
        point p{float(i%8)*40,float(i/8)*40,0};
        point parent=i%8?point{p.x-40,p.y,0}:p;
        cells.push_back({p,parent,{0,0,1},30});
    }
    const auto start=std::chrono::steady_clock::now();
    auto large=build(cells);assert(!large.empty() && large.size()<3000);
    const auto large_ms=std::chrono::duration<float,std::milli>(std::chrono::steady_clock::now()-start).count();

    std::vector<std::array<point,3>> fill;
    auto area=[](const auto& mesh) {
        float sum=0;
        for(const auto& t:mesh) sum+=std::fabs((t[1].x-t[0].x)*(t[2].y-t[0].y)-(t[1].y-t[0].y)*(t[2].x-t[0].x))*.5f;
        return sum;
    };
    cells={{{0,0,0},{0,0,0},{0,0,1},20},{{80,0,0},{0,0,0},{0,0,1},20}};
    build(cells,&fill);
    // Capsule union, not two overlapping disks or a convex hull of all fires.
    assert(std::fabs(area(fill)-(80*40+3.14159265f*400))<45);
    assert(fill.size()<500);
    cells={{{0,0,0},{0,0,0},{0,0,1},12},{{80,0,0},{0,0,0},{0,0,1},12},{{80,80,0},{80,0,0},{0,0,1},12}};
    build(cells,&fill);
    for(const auto& t:fill) {
        const auto p=mix(mix(t[0],t[1],.5f),t[2],1.0f/3.0f);
        const float horizontal=std::hypot(p.x-std::clamp(p.x,0.0f,80.0f),p.y);
        const float vertical=std::hypot(p.x-80,p.y-std::clamp(p.y,0.0f,80.0f));
        // Match the existing outline's 1.5-unit marching-grid tolerance.
        if(std::min(horizontal,vertical)>=13.5f)
            std::cerr<<"Fill outside at "<<p.x<<","<<p.y<<" distance "<<std::min(horizontal,vertical)<<'\n';
        assert(std::min(horizontal,vertical)<13.5f);
    }
    cells={{{0,0,0},{0,0,0},{0,0,1},20},{{0,0,64},{0,0,64},{0,0,1},20}};
    build(cells,&fill);
    for(const auto& t:fill) assert(t[0].z==t[1].z && t[1].z==t[2].z && (t[0].z==0 || t[0].z==64));
    build({},&fill);assert(fill.empty());

    // Flame-cell heights can form multiple floating bands over one flat floor.
    cells={{{0,0,12},{0,0,12},{0,0,1},38},{{50,0,52},{0,0,12},{0,0,1},38},{{100,0,16},{50,0,52},{0,0,1},38}};
    const auto ground=ground_cells(cells,[](point p,point& normal) {normal={0,0,1};return point{p.x,p.y,1.5f};});
    assert(ground[1].parent==ground[0].center && ground[2].parent==ground[1].center);
    const auto smooth=build(ground,&fill,12);
    const auto loops=paths(smooth);
    assert(loops.size()==1 && loops.front().size()==smooth.size()+1);
    for(const auto& t:fill) for(const auto& p:t) assert(std::fabs(p.z-1.5f)<.01f);
    assert(distance_xy(loops.front().front(),loops.front().back())<.04f);
    // Real floors remain separate after projection, even at the same XY.
    cells={{{0,0,12},{0,0,12},{0,0,1},38},{{0,0,92},{0,0,92},{0,0,1},38}};
    const auto levels=ground_cells(cells,[](point p,point& normal) {normal={0,0,1};return point{p.x,p.y,p.z>64?65.5f:1.5f};});
    assert(paths(build(levels,&fill,12)).size()==2);
    std::cout<<"PASS: joined outline, no internal rings, concave corner, separate floors, invalid data, 64-cell budget ("
        <<large_ms<<" ms), non-overlapping fill and empty corners\n";
}
