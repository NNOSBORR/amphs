#include <pch/pch.hpp>
#include <core/features/changer/cosmetics.hpp>
#include <core/features/changer/cosmetic_match.hpp>
#include <core/features/changer/refresh_state.hpp>
#include <core/features/preview/viewport.hpp>
#include <iostream>
#include <cstring>
#include <map>

static void require(bool ok, const char* message) {
    if (!ok) { std::cerr << message << '\n'; std::exit(1); }
}
struct engine_fixture {
    std::array<std::byte, 0x230> view{};
    std::array<std::byte, 0x48*64> attributes{};
    int count=0;
    int writes=0;
    void sync() {
        std::memcpy(view.data()+0x210,&count,4);
        const auto data=reinterpret_cast<std::uintptr_t>(attributes.data());
        std::memcpy(view.data()+0x218,&data,8);
    }
    std::uintptr_t item() { return reinterpret_cast<std::uintptr_t>(view.data()); }
    std::map<std::uint16_t,std::uint32_t> values() const {
        std::map<std::uint16_t,std::uint32_t> out;
        for (int i=0;i<count;++i) {
            std::uint16_t def;std::uint32_t bits;
            std::memcpy(&def,attributes.data()+i*0x48+0x30,2);
            std::memcpy(&bits,attributes.data()+i*0x48+0x34,4);
            out[def]=bits;
        }
        return out;
    }
    void save(std::map<std::uint16_t,std::uint32_t> data) {
        count=0;
        for(auto [def,bits]:data) {
            require(count<64,"Fixture capacity exceeded");
            std::memcpy(attributes.data()+count*0x48+0x30,&def,2);
            std::memcpy(attributes.data()+count*0x48+0x34,&bits,4);
            ++count;
        }
        sync();
    }
    bool valid(std::uintptr_t p,std::size_t size) const {
        const auto v=reinterpret_cast<std::uintptr_t>(view.data());
        const auto a=reinterpret_cast<std::uintptr_t>(attributes.data());
        return (p>=v && p+size<=v+view.size()) || (p>=a && p+size<=a+attributes.size());
    }
} engine;
namespace fixture_memory {
    template<class T> std::optional<T> safe_read(std::uintptr_t p) {
        if(!engine.valid(p,sizeof(T))) return {};
        T value;std::memcpy(&value,reinterpret_cast<void*>(p),sizeof(T));return value;
    }
    template<class T> bool safe_write(std::uintptr_t p,T value) {
        if(!engine.valid(p,sizeof(T))) return false;
        std::memcpy(reinterpret_cast<void*>(p),&value,sizeof(T));return true;
    }
    template<class T> void call(std::uintptr_t, std::uintptr_t item, int def) {
        require(item==engine.item(),"Wrong item target");auto data=engine.values();data.erase(def);engine.save(data);++engine.writes;
    }
    template<class T> void call(std::uintptr_t, std::uintptr_t item, const char* name, float value) {
        require(item==engine.item(),"Wrong item target");
        const std::map<std::string,int> ids{{"set item texture prefab",6},{"set item texture seed",7},{"set item texture wear",8},
            {"kill eater",80},{"kill eater score type",81},{"keychain slot 0 id",299},{"keychain slot 0 offset x",300},
            {"keychain slot 0 offset y",301},{"keychain slot 0 offset z",302},{"keychain slot 0 seed",306},
            {"sticker slot 0 id",113},{"sticker slot 0 wear",114},{"sticker slot 0 scale",115},{"sticker slot 0 rotation",116}};
        const auto found=ids.find(name);require(found!=ids.end(),"Unexpected attribute setter name");
        auto data=engine.values();data[found->second]=std::bit_cast<std::uint32_t>(value);engine.save(data);++engine.writes;
    }
}
namespace logging::console { template<class... T> void print(T&&...) {} }
#define PATTERN(x) 1
#include "cosmetics_under_test.inc"
#undef PATTERN

int main() {
    // Match displayed aspect at every supersample recovery step and DPI size.
    for (const auto dims : {std::pair{560u,192u}, {641u,219u}, {320u,640u}, {1120u,384u}}) {
        for (const float factor : {4.f,2.f,1.5f,1.25f,1.f}) {
            const auto v=features::preview::render_viewport(dims.first,dims.second,factor);
            require(v.width<=2048 && v.height<=2048,"Preview exceeded its composition limit");
            const auto scale=static_cast<float>(std::max(v.width,v.height))/std::max(dims.first,dims.second);
            require(std::abs(v.width-dims.first*scale)<=.51f && std::abs(v.height-dims.second*scale)<=.51f,
                "Preview quantization changed the weapon framing");
        }
    }
    const auto high=features::preview::render_viewport(560,192,4.f);
    require(high.width==2048 && high.height==702,"Small weapon modal must receive the higher resolution");
    const auto fallback=features::preview::render_viewport(560,192,1.f);
    require(fallback.width<high.width && fallback.height<high.height,"Composition recovery must reduce resolution");
    namespace cosmetics=features::changer::cosmetics;
    using scope=cosmetics::attribute_scope;
    auto bits=[](float f){return std::bit_cast<std::uint32_t>(f);};
    engine.sync();
    settings::changer::applied_skin skin;
    skin.paint_kit_id=1144;skin.seed=42;skin.wear=.01f;
    skin.keychain.enabled=true;skin.keychain.id=12;skin.keychain.seed=456;
    cosmetics::apply(engine.item(),skin,scope::live_weapon);
    auto live=engine.values();
    require(live.at(6)==bits(1144.f) && live.at(7)==bits(42.f) && live.at(8)==bits(.01f),"Live charm must retain native paint attributes, not only fallbacks");
    require(live.at(299)==12 && live.at(306)==456,"Charm ID and seed must use integer bits");
    require(cosmetics::matches(engine.item(),skin,false,scope::live_weapon),"Roundtrip must match through real attribute reader");
    require(cosmetics::set_keychain_id(engine.item(),0),"Deferred ID write must succeed");
    require(cosmetics::matches(engine.item(),skin,true,scope::live_weapon),"Zero ID during attachment delay must not rebuild");
    require(!cosmetics::matches(engine.item(),skin,false,scope::live_weapon),"Zero ID is a mismatch outside the delay");
    require(cosmetics::set_keychain_id(engine.item(),12),"Attachment completion must succeed");
    const auto before_sync=engine.values();
    cosmetics::saved_attributes baseline;
    require(cosmetics::capture(engine.item(),baseline),"Synchronization baseline capture failed");
    auto remote_skin=skin;remote_skin.paint_kit_id=180;remote_skin.seed=900;remote_skin.keychain.id=37;
    remote_skin.stickers[0]={true,4,.3f,1.f,0.f,0.f,0.f};
    cosmetics::apply(engine.item(),remote_skin,scope::live_weapon);
    require(engine.values()!=before_sync,"Remote fixture did not alter native attributes");
    require(cosmetics::restore(engine.item(),baseline) && engine.values()==before_sync,
        "Disabling sync must restore exact paint float bits and original attachment integer bits");
    skin.keychain.id=23;skin.keychain.offset_x=2.f;skin.paint_kit_id=174;skin.wear=.23f;skin.stattrak=true;
    cosmetics::apply(engine.item(),skin,scope::live_weapon);
    live=engine.values();
    require(live.at(6)==bits(174.f) && live.at(299)==23 && live.at(300)==bits(2.f),"Changing charm must preserve the newly selected paint");
    require(live.contains(80) && live.contains(81),"StatTrak remains with live attributes");
    { const auto serialized = cosmetics::inventory_attributes(skin);
      std::map<std::uint16_t,std::uint32_t> inventory(serialized.begin(),serialized.end());
      require(inventory==live,"Native inventory creation must serialize exactly the live paint/charm/StatTrak bits"); }

    skin.keychain.enabled=false;skin.stattrak=false;
    cosmetics::apply(engine.item(),skin,scope::live_weapon);live=engine.values();
    require(!live.contains(299) && !live.contains(306) && !live.contains(80) && live.at(6)==bits(174.f),"Removing charm/StatTrak must retain paint");
    require(!cosmetics::set_keychain_id(engine.item(),12),"Missing ID must not falsely report attachment success");

    // Native preview factory can omit default attrs and use its own tint wear.
    engine.save({{6,bits(1144.f)},{8,bits(.010013f)},{299,12},{306,456},{305,987}});
    const auto native=engine.values();engine.writes=0;
    skin.keychain.enabled=true;skin.keychain.id=99;
    cosmetics::apply(engine.item(),skin,scope::preview_stickers);
    require(engine.values()==native && engine.writes==0,"Preview postprocessing must not rewrite native paint or charm");
    skin.stickers[0].enabled=true;skin.stickers[0].kit=5;
    cosmetics::apply(engine.item(),skin,scope::preview_stickers);
    live=engine.values();
    for(auto [id,value]:native) require(live.at(id)==value,"Sticker editing changed a factory-owned attribute");
    require(live.at(113)==5,"Preview sticker editing still works");
    skin.stickers[0].enabled=false;skin.keychain.enabled=false;
    cosmetics::apply(engine.item(),skin,scope::preview_stickers);
    require(engine.values()==native,"Removing a sticker must not strip the factory charm");


    // Native material assembly (client 2026-10-03, sub_180789770) uses
    // markup[schema, defaulting to slot] + offset. Placement sub_180E6D410
    // uses markup[selected_slot] + offset. Those positions must agree after
    // leaving placement and after editing another slot, including holes.
    constexpr float base_x[]{.08f,.22f,.41f,.65f,.79f};
    constexpr float base_y[]{.12f,.35f,.20f,.48f,.61f};
    for (const auto mask : {1u,2u,4u,8u,16u,25u,31u}) {
        settings::changer::applied_skin placed;
        for (int slot=0;slot<5;++slot) {
            auto& sticker=placed.stickers[slot];
            sticker.enabled=(mask & (1u<<slot))!=0;
            sticker.kit=101+slot;
            sticker.offset_x=.013f*(slot+1);
            sticker.offset_y=-.011f*(slot+1);
            sticker.rotation=15.f*slot;
        }
        for (const auto attribute_scope : {scope::live_weapon,scope::preview_stickers}) {
            cosmetics::detail::desired_list attrs;
            cosmetics::detail::collect(placed,attrs,attribute_scope);
            std::map<int,std::uint32_t> values;
            for (const auto& attr:attrs) values[attr.definition]=attr.bits;
            for (int slot=0;slot<5;++slot) {
                if (!(mask & (1u<<slot))) {
                    require(!values.contains(290+slot),"Empty slot acquired placement attributes");
                    continue;
                }
                const auto schema=values.at(290+slot);
                require(schema<5,"Invalid native sticker markup index");
                const auto x=std::bit_cast<float>(values.at(278+slot*2));
                const auto y=std::bit_cast<float>(values.at(279+slot*2));
                require(std::abs(base_x[schema]+x-(base_x[slot]+placed.stickers[slot].offset_x))<.00001f
                    && std::abs(base_y[schema]+y-(base_y[slot]+placed.stickers[slot].offset_y))<.00001f,
                    "Sticker jumps to another markup origin after native drag/rebuild");
            }
        }
    }

    // Execute the rebuild decision extracted from guns.cpp, not a copied model.
    using namespace std::chrono_literals;
    features::changer::material_refresh refresh;
    const auto start=std::chrono::steady_clock::time_point{};
    require(live_rebuild(refresh,start,true,false,false),"First application must build");refresh.complete(start);
    // Reproduce the runtime log: paint/identity/settings stay unchanged but
    // an auxiliary attribute comparison reports false every frame. Five
    // seconds must pass without recreating the already-installed attachment.
    for(int ms=8;ms<5000;ms+=8)
        require(!live_rebuild(refresh,start+std::chrono::milliseconds(ms),false,false,false),"Unchanged charm was periodically rebuilt due to auxiliary attributes");
    require(live_rebuild(refresh,start+5010ms,true,false,false),"Editing charm position/seed/ID must still rebuild immediately");
    refresh.complete(start+5010ms);
    require(!live_rebuild(refresh,start+5020ms,false,false,false,false),"Identity repair respects its material cooldown");
    require(live_rebuild(refresh,start+5310ms,false,false,false),"Pending network repair must not be lost after fields are restamped");
    refresh.complete(start+5310ms);
    require(live_rebuild(refresh,start+5320ms,false,true,false),"Wiped paint must still be restored immediately");
    auto applied_skin = skin;
    skin.keychain.offset_x += .5f;
    refresh.complete(start+5320ms);
    require(live_rebuild(refresh,start+5330ms,!(applied_skin==skin),false,false),"Full settings comparison must detect explicit charm positioning edits");

    struct cache_state {
        std::unordered_map<std::uint32_t,int> m_originals, m_material_retries, m_attribute_waits;
        std::vector<std::uint32_t> m_weapon_handles{10,20};
        std::unordered_map<std::uint32_t,int> m_applied_weapons{{10,1},{20,2}};
        std::unordered_map<std::uint32_t,int> m_material_refresh{{10,3},{20,4}};
        std::unordered_map<std::uint32_t,int> m_pending_keychains{{10,5},{20,6}};
        std::unordered_map<std::uint32_t,int> m_applied_keychains{{10,7},{20,8}};
        std::uint32_t m_last_active_handle=10;
    } caches;
    reconcile_handles(caches,{10,20,30}); // Buy a different weapon/grenade.
    require(caches.m_applied_weapons.at(10)==1 && caches.m_material_refresh.at(10)==3
        && caches.m_pending_keychains.at(10)==5 && caches.m_applied_keychains.at(10)==7,
        "Acquiring another weapon must preserve the held charm and its pending deadline");
    reconcile_handles(caches,{10,30}); // Drop another weapon.
    require(caches.m_applied_weapons.size()==1 && caches.m_material_refresh.size()==1
        && caches.m_pending_keychains.size()==1 && caches.m_applied_keychains.size()==1
        && caches.m_last_active_handle==10,"Only dropped weapon caches should be removed");
    reconcile_handles(caches,{});
    require(caches.m_applied_weapons.empty() && caches.m_material_refresh.empty()
        && caches.m_pending_keychains.empty() && caches.m_applied_keychains.empty(),"Dropped handles must not leave attachment state behind");
    std::cout<<"PASS: production attribute roundtrips, paint/charm preservation, preview ownership and stable attachments and network repair\n";
}
