#include <pch/pch.hpp>
#include "../player_trail.hpp"
#include <core/settings.hpp>
#ifndef AMPHS_PREVIEW
#include <core/systems/systems.hpp>
#include <utilities/memory/memory.hpp>
#endif
#include <array>
#include <chrono>
#include <cmath>
#include <numbers>

namespace features::movement::player_trail {
#ifndef AMPHS_PREVIEW
namespace {
using clock_type=std::chrono::steady_clock;
struct point {float x{},y{},z{};float time{};};
constexpr std::size_t capacity=1024;
std::array<point,capacity> points{};   // Ring buffer, oldest at head.
std::size_t head{},count{};
float seconds() {static const auto epoch=clock_type::now();return std::chrono::duration<float>(clock_type::now()-epoch).count();}
const point& at(std::size_t i) {return points[(head+i)%capacity];}
void push(const point& p) {
    if(count==capacity){head=(head+1)%capacity;--count;}
    points[(head+count)%capacity]=p;++count;
}
void drop_front(){head=(head+1)%capacity;--count;}
float span(const point& a,const point& b){return std::sqrt((a.x-b.x)*(a.x-b.x)+(a.y-b.y)*(a.y-b.y)+(a.z-b.z)*(a.z-b.z));}

std::optional<math::vector3> origin_of(std::uintptr_t pawn) {
    // Scene node origin is the interpolated render position: smooth every frame.
    const auto node=memory::safe_read<std::uintptr_t>(pawn+SCHEMA("C_BaseEntity","m_pGameSceneNode"_hash));
    if(!node||!*node)return std::nullopt;
    const auto value=memory::safe_read<math::vector3>(*node+SCHEMA("CGameSceneNode","m_vecAbsOrigin"_hash));
    if(!value||!std::isfinite(value->x)||!std::isfinite(value->y)||!std::isfinite(value->z))return std::nullopt;
    return value;
}
xdraw::color hsv(float h,float s,float v,float a) {
    h=h-std::floor(h);
    const float r=std::clamp(std::fabs(h*6.f-3.f)-1.f,0.f,1.f);
    const float g=std::clamp(2.f-std::fabs(h*6.f-2.f),0.f,1.f);
    const float b=std::clamp(2.f-std::fabs(h*6.f-4.f),0.f,1.f);
    const auto c=[&](float x){return static_cast<std::uint8_t>(std::clamp((1.f-s+x*s)*v*255.f,0.f,255.f));};
    return {c(r),c(g),c(b),static_cast<std::uint8_t>(std::clamp(a,0.f,255.f))};
}
// Centripetal-free uniform Catmull-Rom; enough for a smooth ribbon at 2+ u spacing.
point spline(const point& p0,const point& p1,const point& p2,const point& p3,float t) {
    const float t2=t*t,t3=t2*t;
    const auto f=[&](float a,float b,float c,float d){return .5f*(2.f*b+(-a+c)*t+(2.f*a-5.f*b+4.f*c-d)*t2+(-a+3.f*b-3.f*c+d)*t3);};
    return {f(p0.x,p1.x,p2.x,p3.x),f(p0.y,p1.y,p2.y,p3.y),f(p0.z,p1.z,p2.z,p3.z),p1.time+(p2.time-p1.time)*t};
}
}

void reset(){head=count=0;}

void draw(xdraw::draw_list& draw_list,std::uintptr_t pawn,bool alive) {
    const auto& cfg=settings::g_movement.m_trail;
    if(!cfg.enabled.value||!cfg.draws_line()||!pawn||!alive||!systems::g_view.has_camera()){reset();return;}
    const auto origin=origin_of(pawn);
    if(!origin){reset();return;}
    const float now=seconds();
    const float lifetime=std::clamp(cfg.lifetime.value,.2f,10.f);
    const float max_length=std::clamp(cfg.length.value,32.f,4096.f);
    const point live{origin->x,origin->y,origin->z+2.f,now};

    if(count) {
        const auto& last=at(count-1);
        const float moved=span(last,live);
        if(moved>160.f)reset();                          // Teleport, respawn or map change.
        else if(moved>=2.f)push(live);
        else if(now-last.time>.25f&&moved>.25f)push(live); // Slow creep still extends the line.
    }
    while(count&&now-at(0).time>lifetime)drop_front();
    // Standing still expires every point: restart from the player. The trim
    // below indexes count-1 and must never run on an empty buffer (it spun
    // ~2^64 times and froze the game).
    if(!count)push(live);
    // Trim the tail to the configured distance, measured from the player.
    if(count>1) {
        float length=span(at(count-1),live);
        std::size_t keep_from=0;
        for(std::size_t i=count-1;i>0;--i) {
            length+=span(at(i),at(i-1));
            if(length>max_length){keep_from=i-1;break;}
        }
        while(keep_from--)drop_front();
    }
    if(count<2)return;

    // Smooth polyline from oldest to the live origin.
    std::vector<point> path;path.reserve(count*3+2);
    const auto get=[&](std::ptrdiff_t i)->point {
        if(i<0)return at(0);
        if(static_cast<std::size_t>(i)>=count)return live;
        return at(static_cast<std::size_t>(i));
    };
    const auto total=static_cast<std::ptrdiff_t>(count);
    for(std::ptrdiff_t i=0;i<total;++i) {
        const auto p0=get(i-1),p1=get(i),p2=get(i+1),p3=get(i+2);
        path.push_back(p1);
        if(span(p1,p2)>6.f)for(int k=1;k<3;++k)path.push_back(spline(p0,p1,p2,p3,static_cast<float>(k)/3.f));
    }
    path.push_back(live);

    // Distance from the player along the line, for the length fade.
    std::vector<float> along(path.size());
    for(std::size_t i=path.size()-1;i>0;--i)along[i-1]=along[i]+span(path[i],path[i-1]);
    const float line_length=std::max(along.front(),1.f);

    const float width=std::clamp(cfg.width.value,.5f,8.f);
    const auto& base=cfg.color.value;
    const float speed=std::clamp(cfg.rainbow_speed.value,.1f,5.f);
    auto& glow=xdraw::get_glow(xdraw::layer::bottom);
    auto previous=systems::g_view.project({path[0].x,path[0].y,path[0].z});
    for(std::size_t i=1;i<path.size();++i) {
        const auto next=systems::g_view.project({path[i].x,path[i].y,path[i].z});
        if(systems::g_view.projection_valid(previous)&&systems::g_view.projection_valid(next)) {
            const float d=along[i]/max_length,age=(now-path[i].time)/lifetime;
            // Smoothstep fades by distance and by age; the head is fully opaque.
            const float fd=1.f-std::clamp(d,0.f,1.f),fa=1.f-std::clamp(age,0.f,1.f);
            const float fade=fd*fd*(3.f-2.f*fd)*(fa*fa*(3.f-2.f*fa));
            const float alpha=static_cast<float>(base.a)*fade;
            if(alpha>=1.f) {
                const auto tint=cfg.rainbow.value?hsv(now*.25f*speed+along[i]/line_length*.8f,.65f,1.f,alpha)
                    :xdraw::color{base.r,base.g,base.b,static_cast<std::uint8_t>(alpha)};
                const float thickness=width*(.35f+.65f*fd);
                if(cfg.glow.value)glow.line(previous.x,previous.y,next.x,next.y,xdraw::color{tint.r,tint.g,tint.b,static_cast<std::uint8_t>(alpha*.8f)},thickness+3.f);
                draw_list.line(previous.x,previous.y,next.x,next.y,tint,thickness);
            }
        }
        previous=next;
    }
}
#else
void reset(){}
void draw(xdraw::draw_list&,std::uintptr_t,bool){}
#endif
}
