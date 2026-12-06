#include <pch/pch.hpp>
#include <core/settings.hpp>
#include <core/features/esp/player_visibility.hpp>
#include <iostream>
#include <limits>

static void check(bool ok,const char* why) { if(!ok) { std::cerr<<why<<'\n'; std::exit(1); } }
static std::string key(const xui::setting& s) { return std::format("{:08x}",config::detail::make_key(s.category,s.name)); }
int main() {
    using namespace features::esp::player_visibility;
    for(bool master:{false,true}) for(bool known:{false,true})
        check(enabled(master,known)==(master && known),"Master/visibility gate mismatch");
    check(trace_visible(42,42,.3f,false),"Target hit should be visible");
    check(trace_visible(0,42,1,false),"Unobstructed endpoint should be visible");
    check(!trace_visible(0,42,.98f,false),"Wall near target must remain occluded");
    check(!trace_visible(99,42,.5f,false),"Wrong entity before endpoint");
    check(!trace_visible(42,42,1,true),"Solid trace should not be visible");
    check(!trace_visible(0,42,std::numeric_limits<float>::quiet_NaN(),false),"Invalid trace");
    const xdraw::color green{0,255,0,255},red{255,0,0,180};
    check(color(true,green,red).g==255 && color(true,green,red).r==0,"Visible color mixed");
    check(color(false,green,red).r==255 && color(false,green,red).a==180,"Invisible color changed");
    config::initialize();
    struct appearance { xui::setting* master; config::col* visible; config::col* invisible; };
    std::vector<appearance> appearances;
    for(int team=0;team<2;++team) {
        auto& ov=settings::g_esp.m_player.m_overlay[team];
        check(!ov.m_box.enabled.value && !ov.m_skeleton.enabled.value,"Blank profile enabled ESP");
        appearances.push_back({&ov.m_box.enabled,&ov.m_box.visible_color,&ov.m_box.occluded_color});
        appearances.push_back({&ov.m_skeleton.enabled,&ov.m_skeleton.visible_color,&ov.m_skeleton.occluded_color});
    }
    auto saved=config::to_json();
    for(std::size_t i=0;i<appearances.size();++i) {
        auto& a=appearances[i];
        a.master->value=a.master->armed=(i%2==0);
        a.visible->value=(i<2)?green:red;
        a.invisible->value=(i<2)?red:green;
    }
    const auto custom=config::to_json();
    check(config::from_json(saved),"Config load failed");
    check(config::from_json(custom),"Custom config load failed");
    auto verify=[&] {
        for(std::size_t i=0;i<appearances.size();++i) {
            const auto& a=appearances[i];
            check(a.master->value==(i%2==0) && a.master->armed==a.master->value,"Master state not persisted");
            const auto v=(i<2)?green:red, o=(i<2)?red:green;
            check(a.visible->value.r==v.r && a.visible->value.g==v.g && a.visible->value.a==v.a,"Visible color not persisted");
            check(a.invisible->value.r==o.r && a.invisible->value.g==o.g && a.invisible->value.a==o.a,"Invisible color not persisted");
        }
    };
    verify();
    // Obsolete flags from the short-lived filter UI must not suppress either state.
    auto obsolete=custom;
    for(const auto& a:appearances) for(const char* name:{"show visible","show invisible"}) {
        const auto k=std::format("{:08x}",config::detail::make_key(a.master->category,name));
        check(!custom["fields"].contains(k),"Obsolete control still registered");
        obsolete["fields"][k]=saved["fields"][key(*a.master)];
    }
    check(config::from_json(obsolete),"Config with obsolete flags failed");
    verify();
    std::cout<<"PASS: master gate, unmixed colors, traces, existing color/master roundtrip and ignored obsolete flags\n";
}
