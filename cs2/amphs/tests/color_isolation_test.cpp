#include <pch/pch.hpp>
#include <core/features/features.hpp>
#include <core/features/changer/paintkit_colors.hpp>
#include <core/features/preview/preview_item.hpp>
#include <core/features/preview/item_identity.hpp>
#include <iostream>
#include <core/features/changer/sync_identity.hpp>
#include <cstring>

static void require(bool value,const char* message) {
    if(!value) {std::cerr<<message<<'\n';std::exit(1);}
}
struct fixture_item {std::array<std::byte,48> bytes{};};
static std::array<fixture_item,10> items;
static std::uintptr_t set_item(int index,std::uint64_t id,std::uint16_t def) {
    auto& b=items[index].bytes;
    std::memcpy(b.data()+16,&id,8);std::memcpy(b.data()+32,&def,2);
    return reinterpret_cast<std::uintptr_t>(b.data());
}
namespace fixture_memory {
    template<class T> std::optional<T> safe_read(std::uintptr_t address) {
        for(auto& item:items) {
            auto start=reinterpret_cast<std::uintptr_t>(item.bytes.data());
            if(address>=start && address+sizeof(T)<=start+item.bytes.size()) {
                T value;std::memcpy(&value,reinterpret_cast<void*>(address),sizeof(T));return value;
            }
        }
        return {};
    }
}
namespace fixture_logging::console {template<class... T> void print(T&&...) {}}
static std::unordered_map<std::uint16_t,settings::changer::applied_skin> skins;
static std::unordered_map<std::uint64_t,settings::changer::applied_skin> previews;
static std::vector<std::uint32_t> appended;
static std::vector<std::string> appended_names;
static std::uint16_t active_def=516;
namespace features::preview::item {
    bool color_override(std::uint64_t id,settings::changer::applied_skin& out) {
        if(auto it=previews.find(id);it!=previews.end()) {out=it->second;return true;}return false;
    }
}
static std::unordered_map<std::uint64_t,settings::changer::applied_skin> remote_colors;
namespace features::changer::synchronization {
 bool skin(std::uint32_t account,std::uint16_t def,settings::changer::applied_skin& out) {
  auto it=remote_colors.find(item_id(account,def));if(it==remote_colors.end())return false;out=it->second;return true;
 }
}
static std::unordered_map<std::uint64_t,settings::changer::applied_skin> local_inventory_colors;
namespace features::changer::equipment {
    bool local_skin(std::uint64_t id,settings::changer::applied_skin& out) {
        if (auto it=local_inventory_colors.find(id);it!=local_inventory_colors.end()) {out=it->second;return true;}
        return false;
    }
}
namespace features::changer {
    static const settings::changer::applied_skin* skin_for_def(std::uint16_t def) {
        auto it=skins.find(def);return it!=skins.end() && it->second.custom_colors?&it->second:nullptr;
    }
    static const settings::changer::applied_skin* active_weapon_skin() {return skin_for_def(active_def);}
    static const settings::changer::applied_skin* selected_glove_skin() {return nullptr;}
    const econ_item_system::item_def* econ_item_system::find_def(std::int16_t def) const {
        static item_def known;
        if(!def)return nullptr;
        known.category=def==5032?item_category::glove:(def==516?item_category::knife:item_category::gun);return &known;
    }
    static void publish_glove_palette(std::uintptr_t,const settings::changer::applied_skin&) {}
    static constexpr const char* k_weapon_names[4]{"g_vColor0","g_vColor1","g_vColor2","g_vColor3"};
    static bool append_color4(void*,const char* name,std::uint32_t color) {appended.push_back(color);appended_names.emplace_back(name);return true;}
}
#define SCHEMA(type,field) ((field)=="m_iItemID"_hash ? 16 : (field)=="m_iAccountID"_hash ? 40 : 32)
#include "color_isolation_under_test.inc"
#undef SCHEMA
int main() {
    constexpr std::uint64_t faux=0xf000000000000010ull;
    auto& knife=skins[516];knife.custom_colors=true;
    for(auto& c:knife.colors)c=0xff0000ff;
    skins[61].custom_colors=false;
    auto& rifle=skins[9];rifle.custom_colors=true;
    for(auto& c:rifle.colors)c=0xff00ff00;
    auto knife_item=set_item(0,faux,516),pistol_item=set_item(1,faux,61),rifle_item=set_item(2,faux,9);
    auto native_item=set_item(3,1234,516),preview_item=set_item(4,5678,61);
    auto tinted_preview=set_item(5,5679,61);
    previews[5678]=skins[61];previews[5679]=rifle;
    auto inject=[](std::uintptr_t item) {appended.clear();appended_names.clear();int vector;features::changer::g_paintkit_colors.inject_at(&vector,item);};
    const auto remote_id=features::changer::synchronization::item_id(123,516);
    const auto other_id=features::changer::synchronization::item_id(456,516);
    auto remote_view=set_item(8,remote_id,516),other_view=set_item(9,other_id,516);
    std::uint32_t account=123;std::memcpy(items[8].bytes.data()+40,&account,4);
    account=456;std::memcpy(items[9].bytes.data()+40,&account,4);
    remote_colors[remote_id]=rifle;remote_colors[other_id]=knife;
    inject(remote_view);require(appended==std::vector<std::uint32_t>(4,0xff00ff00),"Remote knife must use its owner's palette");
    inject(other_view);require(appended==std::vector<std::uint32_t>(4,0xff0000ff),"Second peer must keep independent colors");
    remote_colors[remote_id].custom_colors=false;inject(remote_view);require(appended.empty(),"Remote OFF must not use local knife colors");
    remote_colors.erase(remote_id);inject(remote_view);require(appended.empty(),"Expired peer must not fall back to local colors");

    inject(knife_item);require(appended==std::vector<std::uint32_t>(4,0xff0000ff),"Knife must retain its own custom colors");
    inject(pistol_item);require(appended.empty(),"Untinted pistol inherited the active knife color during switching");
    inject(rifle_item);require(appended==std::vector<std::uint32_t>(4,0xff00ff00),"Tinted gun must use its own color, not the knife color");
    inject(0);require(appended.empty(),"Missing build item must not borrow active weapon colors");
    inject(1);require(appended.empty(),"Unreadable build item must not borrow active weapon colors");
    inject(native_item);require(appended.empty(),"Real inventory item must not inherit local overrides");
    local_inventory_colors[1234]=rifle;
    inject(native_item);require(appended==std::vector<std::uint32_t>(4,0xff00ff00),"Locally added inventory item must retain its own tint");
    local_inventory_colors[1234].custom_colors=false;
    inject(native_item);require(appended.empty(),"Untinted local inventory item must not inherit a knife tint");
    inject(preview_item);require(appended.empty(),"Untinted preview must remain untinted");
    inject(tinted_preview);require(appended==std::vector<std::uint32_t>(4,0xff00ff00),"Preview must retain its item-scoped override");
    // Native factory Init returns a view with zero IDs; its separate lookup token
    // is not m_iItemID. Reproduce that real contract before the handoff.
    constexpr auto slot=features::preview::item::first_slot;
    auto zero_view=set_item(5,0,61);
    previews[slot]=rifle;
    inject(zero_view);require(appended.empty(),"Zero-ID factory view reproduces missing preview tint");
    std::uint64_t internal_id=0;std::uint32_t high=0,low=0;
    auto read_id=[&]{return std::optional{internal_id};};
    auto read_part=[&](bool h){return std::optional{h?high:low};};
    auto write_id=[&](std::uint64_t value){internal_id=value;std::memcpy(items[5].bytes.data()+16,&value,8);return true;};
    auto write_part=[&](bool h,std::uint32_t value){(h?high:low)=value;return true;};
    require(features::preview::item::bind_identity(slot,read_id,read_part,write_id,write_part),"Bind native temporary token to view");
    require(internal_id==slot && high==std::uint32_t(slot>>32) && low==std::uint32_t(slot),"All identity fields must agree");
    inject(zero_view);require(appended==std::vector<std::uint32_t>(4,0xff00ff00),"Factory view must receive the editor colors after handoff");
    previews[slot].custom_colors=false;
    inject(zero_view);require(appended.empty(),"Turning custom colors off restores native paint on same preview slot");
    require(!features::preview::item::bind_identity(1234,read_id,read_part,write_id,write_part),"Never change real inventory identity");
    internal_id=0;high=low=0;
    auto fail_low=[&](bool h,std::uint32_t v){if(!h&&v)return false;(h?high:low)=v;return true;};
    require(!features::preview::item::bind_identity(slot,read_id,read_part,write_id,fail_low) && internal_id==0 && high==0 && low==0,"Failed partial identity writes must roll back");
    for(int i=0;i<100;++i) {active_def=516;inject(pistol_item);require(appended.empty(),"Repeated switches leaked knife tint");active_def=61;inject(knife_item);require(appended.size()==4 && appended[0]==0xff0000ff,"Knife tint must not depend on active-weapon timing");}
    auto glove_preview=set_item(6,6789,5032),other_glove=set_item(7,6790,5032);
    previews[6789]=rifle;previews[6790]=knife;
    previews[6789].wear=.01f;
    inject(glove_preview);
    require(appended==std::vector<std::uint32_t>(4,0xff00ff00),"Glove composite identity must contain its palette, not only wear");
    const auto stable_names=appended_names;
    require(std::all_of(stable_names.begin(),stable_names.end(),[](const auto& name){return name.starts_with("amphs_glove_color_");}),
        "Glove cache fields must not replace native wear, seed or shader inputs");
    for(int channel=0;channel<4;++channel) {
        const auto before=appended;
        previews[6789].colors[channel]^=0x00000100u;
        inject(glove_preview);
        require(appended!=before && appended_names==stable_names && appended[channel]==previews[6789].colors[channel],
            "Every one-byte palette edit must change native composite inputs at fixed wear");
        require(previews[6789].wear==.01f,"Palette cache identity must not edit saved wear");
    }
    inject(other_glove);require(appended==std::vector<std::uint32_t>(4,0xff0000ff),"Other glove/preview must keep an independent cache identity");
    previews[6789].custom_colors=false;inject(glove_preview);
    require(appended.empty(),"Colors OFF must restore the native glove input list");
    std::cout<<"PASS: production tint injection isolation and glove palette cache inputs, all four channels at fixed wear, OFF and independent previews\n";
}
