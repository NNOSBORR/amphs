#include <cassert>
#include <cstdlib>
#include <iostream>
namespace math { struct vector3 {float x{},y{},z{};vector3 operator+(vector3 v)const{return{x+v.x,y+v.y,z+v.z};}vector3 operator*(float s)const{return{x*s,y*s,z*s};}}; }
#include "../project/core/features/movement/edgebug_approach.hpp"
namespace d=features::movement::detail;
struct hit {bool all_solid{};float fraction{1};math::vector3 normal{};};
const auto plane=[](math::vector3 a,math::vector3 b,float) {
    hit h;if(a.z<0 || b.z>=a.z || b.z>0) return h;
    const float t=a.z/(a.z-b.z);const auto p=a+d::surf_sub(b,a)*t;
    if(p.x<=16 && std::fabs(p.y)<48) {h.fraction=t;h.normal={0,0,1};}return h;
};
int main() {
    _set_error_mode(_OUT_TO_STDERR);_set_abort_behavior(0,_WRITE_ABORT_MSG|_CALL_REPORTFAULT);
    const d::world_edge_segment edge{{0,-32,.25f},{0,32,.25f},{1,0,0}};
    const d::surf_physics physics{800,12,250,30,1,.7f};
    int failures=0;
    for(auto start : {std::pair{math::vector3{10,50,200},math::vector3{0,0,-50}},
                       std::pair{math::vector3{10,0,64},math::vector3{100,0,100}}}) {
      for(bool digital:{false,true}) {
        auto at=start.first,vel=start.second;bool caught=false;int controlled=0;
        for(int tick=0;tick<64 && !caught;++tick) {
            const float yaw=std::remainder(tick*73.f,360.f);
            const auto plan=d::approach_edge(at,vel,{-16,-16,0},{16,16,72},edge,yaw,digital,physics,64,384,plane);
            if(!plan.valid) break;
            ++controlled;
            const auto c=plan.control;const float angle=(yaw+c.yaw_delta)*std::numbers::pi_v<float>/180.f;
            math::vector3 wish{std::cos(angle)*c.forward-std::sin(angle)*c.left,std::sin(angle)*c.forward+std::cos(angle)*c.left,0};
            float mag=std::hypot(wish.x,wish.y);vel.z-=6.25f;
            if(mag>0.0001f) {wish=wish*(1.f/mag);const float speed=250.f*std::min(1.f,mag);
              const float gain=std::min(std::max(0.f,std::min(30.f,speed)-d::surf_dot(vel,wish)),12.f*speed/64.f);vel=vel+wish*gain;}
            auto next=at+vel*(1.f/64.f);bool touched=false;
            if(at.z>=0 && next.z<=0 && vel.z<0) {
              const float t=at.z/(at.z-next.z);const auto p=at+vel*(t/64.f);
              if(p.x<=16 && std::fabs(p.y)<48) {vel.z=0;next=p+vel*((1.f-t)/64.f);touched=true;}
            }
            at=next;vel.z-=6.25f;
            caught=touched && at.x>16 && std::fabs(vel.z+6.25f)<.0001f;
        }
        std::cout<<"start_y="<<start.first.y<<" start_vz="<<start.second.z<<" digital="<<digital<<" controlled="<<controlled<<" caught="<<caught<<"\n";
        if(!caught) ++failures;
      }
    }
    return failures?1:0;
}



