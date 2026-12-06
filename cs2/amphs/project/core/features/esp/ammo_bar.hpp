#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

namespace features::esp::ammo_bar {
inline bool valid(int ammo,int capacity) {return ammo>=0 && capacity>0 && capacity<=1000;}
template<class Read> std::pair<int,int> read(std::uintptr_t weapon,std::uintptr_t vdata,
    int clip_offset,int capacity_offset,Read&& read_int) {
    if(!weapon || !vdata || clip_offset<=0 || capacity_offset<=0)return {-1,0};
    return {read_int(weapon+clip_offset).value_or(-1),read_int(vdata+capacity_offset).value_or(0)};
}
// Independent from health, bounded even after stalls or a weapon change.
class animation {
    std::uintptr_t pawn_{},weapon_{};
    int capacity_{};
    float fraction_{};
    bool initialized_{};
public:
    float update(int ammo,int capacity,std::uintptr_t pawn,std::uintptr_t weapon,float dt) {
        if(!valid(ammo,capacity)){initialized_=false;return 0;}
        const float target=std::clamp(static_cast<float>(ammo)/capacity,0.0f,1.0f);
        if(!initialized_ || pawn_!=pawn || weapon_!=weapon || capacity_!=capacity ||
            !std::isfinite(fraction_) || !std::isfinite(dt) || dt<0 || dt>.25f || ammo>=capacity) {
            fraction_=target;
        } else {
            fraction_+=(target-fraction_)*(1.0f-std::exp(-18.0f*dt));
        }
        initialized_=true;pawn_=pawn;weapon_=weapon;capacity_=capacity;
        return std::clamp(fraction_,0.0f,1.0f);
    }
};
}
