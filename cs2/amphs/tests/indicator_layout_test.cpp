#include "../project/core/features/esp/indicator_layout.hpp"
#include <cassert>
#include <numbers>
#include <iostream>
#include <limits>
using namespace features::esp::indicator_layout;
int main() {
    // Source axes: at yaw 0, +X is forward and -Y is right. Test translated
    // event/player positions at every yaw, not positions relative to map zero.
    for(int yaw=-180;yaw<=180;yaw+=5) {
        const float a=yaw*std::numbers::pi_v<float>/180;
        const float fx=std::cos(a),fy=std::sin(a),rx=fy,ry=-fx;
        for(int side=-1;side<=1;side+=2) {
            const float player_x=1583,player_y=-2761;
            const float event_x=player_x+rx*side*300;
            const float event_y=player_y+ry*side*300;
            auto b=bearing(event_x-player_x,event_y-player_y,static_cast<float>(yaw));
            assert(b && std::cos(*b)*side>.999f);
        }
        assert(std::sin(*bearing(fx*100,fy*100,static_cast<float>(yaw)))<-.999f);
        assert(std::sin(*bearing(-fx*100,-fy*100,static_cast<float>(yaw)))>.999f);
    }
    assert(!bearing(0,0,0));
    assert(!bearing(std::numeric_limits<float>::quiet_NaN(),1,0));
    const auto right=offscreen(1920,1080,0,260,180,18,11);
    assert(right.x==1220 && right.y==540);
    const auto down=offscreen(1920,1080,std::numbers::pi_v<float>/2,260,180,18,11);
    assert(std::abs(down.x-960)<.001f && down.y==720);
    for(int i=0;i<360;++i) {
        const auto p=offscreen(640,480,i*std::numbers::pi_v<float>/180,800,500,32,26);
        assert(p.x>=90 && p.x<=550 && p.y>=110 && p.y<=370);
    }
    const auto tiny=offscreen(64,64,0,800,500,32,26);
    assert(tiny.x==32 && tiny.y==32);
    auto d=select_damage(0,0); assert(d.hp==0 && !d.secondary_self);
    d=select_damage(30,0); assert(d.hp==30 && d.primary_self && !d.secondary_self);
    d=select_damage(30,70); assert(d.hp==70 && !d.primary_self && d.secondary_self);
    d=select_damage(-1,70); assert(d.hp==70 && !d.secondary_self);
    d=select_damage(10,-1); assert(d.hp==10 && d.primary_self);
    std::cout<<"Indicator placement and damage label tests passed.\n";
}
