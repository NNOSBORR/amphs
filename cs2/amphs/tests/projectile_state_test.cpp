#include "../project/core/features/esp/projectile_state.hpp"
#include <cassert>
#include <iostream>
#include <limits>

struct Toggle { bool value{}, armed{}; int identity{}; };
template<class T> struct Value { T value{}; };
struct Indicator {
    Toggle enabled,timer,effect_timer,effect_icon,offscreen,glow,damage_self,damage_enemy;
    Toggle compact_damage;
    Value<float> offscreen_radius_x,offscreen_radius_y,offscreen_size,arrow_width,arrow_height;
    Value<int> arc_color,icon_color,background_color;
    Value<float> glow_strength;
    Toggle show_distance;
    Value<int> style,pointer,damage_color,self_color;
    Value<float> ring_thickness,danger_pulse;
};
struct Display { Value<int> display,text_color,icon_color; Value<float> max_distance; };
struct Overlay {
    std::array<Display,5> groups;
    std::array<Toggle,5> toggles;
    struct Indicators {
        std::array<Indicator,6> groups;
        Indicator& get_group(unsigned n) { return groups.at(n); }
    } m_indicator;
    Display& get_group(unsigned n) { return groups.at(n); }
    Toggle& group_toggle(unsigned n) { return toggles.at(n); }
};
int main()
{
    using namespace features::esp::projectile_state;
    assert(remaining(640,10,7)==7);
    assert(remaining(640,13,7)==4); // Joining/viewing an already-burning effect.
    assert(remaining(640,17,7)==0);
    assert(remaining(640,20,7)==0); // Reaching zero is NOT a visibility transition.
    assert(!remaining(0,10,7));
    assert(!remaining(640,1,7)); // Stale entity after clock/map reset.
    assert(!remaining(640,std::numeric_limits<float>::quiet_NaN(),7));
    assert(!remaining(640,10,-7));
    assert((indicator_ids==std::array<unsigned,5>{0,3,4,1,5}));
    for(unsigned source=0;source<5;++source) {
        Overlay o{};
        for(unsigned i=0;i<5;++i) o.toggles[i].identity=100+i;
        for(unsigned i=0;i<6;++i) {
            auto& d=o.m_indicator.groups[i];
            d.enabled.identity=200+i; d.effect_timer.identity=300+i;
            d.effect_icon.identity=400+i;
        }
        o.toggles[source].value=o.toggles[source].armed=true;
        auto& d=o.groups[source]; d.display.value=2;d.max_distance.value=175;
        d.text_color.value=12;d.icon_color.value=13;
        auto& s=o.m_indicator.get_group(indicator_ids[source]);
        s.enabled.value=s.enabled.armed=true;
        s.effect_timer.value=s.effect_timer.armed=true;
        s.effect_icon.value=s.effect_icon.armed=true;
        s.offscreen.value=s.offscreen.armed=true;
        s.timer.value=true;s.glow.value=true;s.damage_self.value=true;s.damage_enemy.value=true;
        s.compact_damage.value=s.compact_damage.armed=true;
        s.offscreen_radius_x.value=320;s.offscreen_radius_y.value=210;s.offscreen_size.value=24;
        s.arrow_width.value=30;s.arrow_height.value=18;
        s.arc_color.value=44;s.icon_color.value=45;s.background_color.value=46;s.glow_strength.value=.7f;
        s.show_distance.value=true;s.style.value=3;s.pointer.value=2;s.ring_thickness.value=2.5f;
        s.danger_pulse.value=.4f;s.damage_color.value=47;s.self_color.value=48;
        apply_to_all(o,source);
        for(unsigned i=0;i<5;++i) {
            assert(o.toggles[i].value && o.toggles[i].armed && o.toggles[i].identity==100+i);
            assert(o.groups[i].display.value==2 && o.groups[i].max_distance.value==175);
            assert(o.groups[i].text_color.value==12 && o.groups[i].icon_color.value==13);
        }
        for(unsigned i=0;i<6;++i) {
            const auto& t=o.m_indicator.groups[i];
            assert(t.enabled.value && t.enabled.armed && t.enabled.identity==200+i);
            assert(t.effect_timer.value && t.effect_timer.armed && t.effect_timer.identity==300+i);
            assert(t.effect_icon.value && t.effect_icon.armed && t.effect_icon.identity==400+i);
            assert(t.offscreen.value && t.timer.value && t.glow.value);
            assert(t.damage_self.value && t.damage_enemy.value);
            assert(t.compact_damage.value && t.compact_damage.armed);
            assert(t.offscreen_radius_x.value==320 && t.offscreen_radius_y.value==210 && t.offscreen_size.value==24);
            assert(t.arrow_width.value==30 && t.arrow_height.value==18);
            assert(t.arc_color.value==44 && t.icon_color.value==45 && t.background_color.value==46);
            assert(t.glow_strength.value==.7f);
            assert(t.show_distance.value && t.style.value==3 && t.pointer.value==2);
            assert(t.ring_thickness.value==2.5f && t.danger_pulse.value==.4f);
            assert(t.damage_color.value==47 && t.self_color.value==48);
        }
        apply_to_all(o,99); // Invalid selection is a no-op, not an out-of-range read.
    }
    std::cout<<"PASS: tick-based effect countdown, invalid clocks, 5 group mappings, bulk settings and registration identities\n";
}
