#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <vector>
#include <core/features/changer/refresh_state.hpp>
#include <core/features/changer/sync_identity.hpp>
#include <utilities/fnv1a.hpp>

static void require(bool ok, const char* why) {
    if (!ok) { std::cerr << "FAIL: " << why << '\n'; std::exit(1); }
}
namespace settings::changer {
    struct applied_skin {
        int paint_kit_id{38}, seed{}; float wear{0.1f}; bool stattrak{}, custom_colors{};
        std::uint32_t colors[4]{};
        bool operator==(const applied_skin&) const = default;
    };
    struct skin_map_field {
        using map_type = std::map<int, applied_skin>;
        map_type values;
        const map_type& for_team(int) { return values; }
    };
}
namespace settings { struct { changer::skin_map_field skins; } g_changer; }
namespace systems {
    struct local {
        struct snapshot { std::uintptr_t pawn{}, controller{}; bool is_alive{true}; int team{3}; } value;
        auto get() const { return value; }
        bool is_in_cinematic() const { return false; }
    } g_local;
    struct {
        std::map<std::uint32_t, std::uintptr_t> handles;
        std::uintptr_t lookup(std::uint32_t h) { auto i=handles.find(h); return i==handles.end()?0:i->second; }
        const char* get_schema_name(std::uintptr_t) { return "C_CS2HudModelWeapon"; }
    } g_entities;
}
namespace features::changer {
    struct econ_item_system {
        enum class item_category { knife, gun };
        struct item_def { std::int16_t def_index; item_category category{item_category::knife}; };
        struct paint_kit { bool legacy_model{}; };
        std::map<int,item_def> defs;
        const item_def* find_def(int d) { auto i=defs.find(d); return i==defs.end()?nullptr:&i->second; }
        const paint_kit* find_paint_kit(int) { static paint_kit pk; return &pk; }
    } g_econ_item_system;
    int preview_updates{};
    void mark_update_pending(update_source) { ++preview_updates; }
    namespace cosmetics {
        bool matches(std::uintptr_t,const settings::changer::applied_skin&) { return true; }
        void apply(std::uintptr_t,const settings::changer::applied_skin&) {}
    }
}
namespace fixture {
    constexpr std::uintptr_t pawn=0x10000, controller=0x20000, weapon=0x30000,
        services=0x40000, handles=0x50000, node=0x60000;
    constexpr std::uintptr_t iv=weapon+0x1000;
    std::map<std::uintptr_t,std::array<std::byte,8192>> regions;
    std::map<int,std::string> paths;
    std::string model;
    int notifications{}, sets{}, paint_updates{};
    bool fail_path{}, fail_set{}, fail_subclass{};
    auto fixture_time=std::chrono::steady_clock::time_point{}+std::chrono::seconds(100);
    auto now() { return fixture_time; }
    std::size_t offset(std::uint32_t field) {
        if (field=="m_AttributeManager"_hash) return 0x1000;
        if (field=="m_Item"_hash || field=="m_modelState"_hash) return 0;
        static const std::array names{
            "m_pWeaponServices"_hash,"m_hMyWeapons"_hash,"m_hActiveWeapon"_hash,
            "m_iItemDefinitionIndex"_hash,"m_nSubclassID"_hash,"m_nFallbackPaintKit"_hash,
            "m_nFallbackSeed"_hash,"m_flFallbackWear"_hash,"m_nFallbackStatTrak"_hash,
            "m_iItemIDHigh"_hash,"m_iItemIDLow"_hash,"m_iItemID"_hash,"m_iAccountID"_hash,
            "m_bInitialized"_hash,"m_bDisallowSOC"_hash,"m_steamID"_hash,
            "m_bRestoreCustomMaterialAfterPrecache"_hash,"m_pGameSceneNode"_hash,
            "m_ModelName"_hash,"m_hHudModelArms"_hash,"m_pChild"_hash,"m_pOwner"_hash,
            "m_pNextSibling"_hash,"m_flLastSpawnTimeIndex"_hash,
            "m_iWeaponGameplayAnimState"_hash,"m_flWeaponGameplayAnimStateTimestamp"_hash,
            "m_bInspectShouldLoop"_hash,"m_bInspectPending"_hash,"m_flInspectCancelCompleteTime"_hash};
        auto i=std::find(names.begin(),names.end(),field);
        require(i!=names.end(),"Unknown schema field"); return 16*(i-names.begin()+1);
    }
    std::byte* pointer(std::uintptr_t p,std::size_t size) {
        for(auto& [base,bytes]:regions)
            if(p>=base && p+size<=base+bytes.size())return bytes.data()+(p-base);
        return nullptr;
    }
}
namespace patterns {
    enum {weapon_get_viewmodel=1,weapon_get_model_path,set_player_model,weapon_set_mesh_group_mask,
        weapon_update_composite_material,weapon_update_skin,econ_item_view_invalidate_description};
}
namespace memory {
    template<class T> std::optional<T> safe_read(std::uintptr_t p) {
        auto* b=fixture::pointer(p,sizeof(T));if(!b)return {};T v;std::memcpy(&v,b,sizeof v);return v;
    }
    template<class T> T read(std::uintptr_t p) {return safe_read<T>(p).value_or(T{});}
    template<class T> void write(std::uintptr_t p,T v) {
        auto* b=fixture::pointer(p,sizeof(T));require(b!=nullptr,"Out-of-range write");std::memcpy(b,&v,sizeof v);
    }
    template<class T> bool safe_write(std::uintptr_t p,T v) {
        if(!fixture::pointer(p,sizeof(T)))return false;write(p,v);return true;
    }
    bool safe_string(const char* p,char* out,std::size_t n) {
        if(!p || reinterpret_cast<std::uintptr_t>(p)<0x10000)return false;
        auto len=std::strlen(p);if(len>=n)return false;std::memcpy(out,p,len+1);return true;
    }
    template<class R,class... A> R call(int f,A... args) {
        auto tuple=std::make_tuple(args...);
        const auto object=static_cast<std::uintptr_t>(std::get<0>(tuple));
        if constexpr (std::is_same_v<R,const char*>) {
            require(f==patterns::weapon_get_model_path,"Unexpected pointer-returning call");
            if(fixture::fail_path)return reinterpret_cast<const char*>(1);
            return fixture::paths[read<std::uint16_t>(object+fixture::offset("m_iItemDefinitionIndex"_hash))].c_str();
        } else {
            if(f==patterns::weapon_get_viewmodel) {
                ++fixture::notifications;
                if(!fixture::fail_subclass)write<std::uintptr_t>(object+fixture::offset("m_nSubclassID"_hash)+8,0xabcdef);
            }
            if(f==patterns::weapon_update_skin)++fixture::paint_updates;
            if constexpr (sizeof...(A)==2) {
                using Second=std::tuple_element_t<1,decltype(tuple)>;
                if constexpr (std::is_convertible_v<Second,const char*>) {
                    require(f==patterns::set_player_model,"Unexpected string call");++fixture::sets;
                    if(!fixture::fail_set) {
                        fixture::model=std::get<1>(tuple);
                        write<std::uintptr_t>(fixture::node+fixture::offset("m_ModelName"_hash),reinterpret_cast<std::uintptr_t>(fixture::model.c_str()));
                    }
                }
            }
        }
    }
    template<class R,class... A> R call_vfunc(A...) {}
}
namespace logging::console {
    unsigned inspect_logs{}, last_rewinds{};
    struct phase_event { std::string phase; unsigned activity, presses, releases, suppressed; bool held; };
    std::vector<phase_event> phases;
    template<class... A>void print(const char* format, A&&... args) {
        if constexpr(sizeof...(A)==16) {
            const auto fields=std::make_tuple(args...);
            phases.push_back({std::get<0>(fields),std::get<4>(fields),std::get<12>(fields),
                std::get<13>(fields),std::get<15>(fields),std::get<10>(fields)});
        }
        if (std::string_view(format).starts_with("[changer] knife inspect ")) {
            ++inspect_logs;
            if constexpr(sizeof...(A)==7) last_rewinds=static_cast<unsigned>(std::get<6>(std::make_tuple(args...)));
        }
    }
}
#define SCHEMA(type,field) fixture::offset(field)
#define PATTERN(value) (value)
#define xs(value) value
#include "knife_animation_under_test.inc"

namespace fixture {
    void base_knife(std::uint16_t def,std::uint32_t handle) {
        regions[weapon]={};regions[node]={};
        memory::write<std::uint16_t>(iv+offset("m_iItemDefinitionIndex"_hash),def);
        memory::write<std::uint32_t>(weapon+offset("m_nSubclassID"_hash),features::changer::detail::make_subclass_token(def));
        memory::write<std::uintptr_t>(weapon+offset("m_nSubclassID"_hash)+8,0xaaaa);
        memory::write<std::uint64_t>(iv+offset("m_iItemID"_hash),123456+def);
        memory::write<std::uintptr_t>(weapon+offset("m_pGameSceneNode"_hash),node);
        model=paths[def];memory::write<std::uintptr_t>(node+offset("m_ModelName"_hash),reinterpret_cast<std::uintptr_t>(model.c_str()));
        memory::write<std::uint32_t>(handles,handle);
        memory::write<std::uint32_t>(services+offset("m_hActiveWeapon"_hash),handle);
        systems::g_entities.handles.clear();systems::g_entities.handles[handle]=weapon;
    }
    void reset() {
        regions.clear();for(auto p:{pawn,controller,weapon,services,handles,node})regions[p]={};
        notifications=sets=paint_updates=0;fail_path=fail_set=fail_subclass=false;
        fixture_time=std::chrono::steady_clock::time_point{}+std::chrono::seconds(100);
        systems::g_local.value={pawn,controller,true,3};
        memory::write<std::uintptr_t>(pawn+offset("m_pWeaponServices"_hash),services);
        memory::write<float>(pawn+offset("m_flLastSpawnTimeIndex"_hash),1.f);
        memory::write<int>(services+offset("m_hMyWeapons"_hash),1);
        memory::write<std::uintptr_t>(services+offset("m_hMyWeapons"_hash)+8,handles);
        memory::write<std::uintptr_t>(controller+offset("m_steamID"_hash),1234);
        base_knife(42,101);
    }
}
int main() {
    using namespace fixture;using namespace features::changer;
    const std::array reported{507,515,525,516,523,518,517,520,500};
    for(auto def:{42,59,507,515,525,516,523,518,517,520,500}) {
        g_econ_item_system.defs.emplace(def,econ_item_system::item_def{static_cast<std::int16_t>(def)});
        paths[def]="weapons/knife_"+std::to_string(def)+".vmdl";
    }
    for(auto def:reported) {
        reset();knives k;settings::changer::skin_map_field::map_type skins;skins[def]={};
        auto tick=[&]{k.update_player(systems::g_local.value,skins);};
        tick();require(notifications==1 && sets==1 && paint_updates==1,"Initial knife must apply model and paint");
        const auto loop_at=weapon+offset("m_bInspectShouldLoop"_hash);
        memory::write<bool>(loop_at,true);
        k.reconcile_inspection();require(memory::read<bool>(loop_at),"No input sample must not override inspection");
        k.on_inspect_input(1ull<<35);require(memory::read<bool>(loop_at),"Held inspection must still loop");
        memory::write<std::uint16_t>(weapon+offset("m_iWeaponGameplayAnimState"_hash),1000);
        memory::write<float>(weapon+offset("m_flWeaponGameplayAnimStateTimestamp"_hash),17.f);
        memory::write<bool>(weapon+offset("m_bInspectPending"_hash),true);
        auto expected=regions.at(weapon);
        expected[offset("m_bInspectShouldLoop"_hash)]=std::byte{};
        k.on_inspect_input(0);
        require(regions.at(weapon)==expected,"Release must clear only continuation, preserving inspect activity/time/pending");
        for(int n=0;n<100;++n) {
            fixture_time+=std::chrono::milliseconds(10);
            k.on_inspect_input(0);
            memory::write<bool>(loop_at,true); // delayed server snapshot
            k.reconcile_inspection();
            require(!memory::read<bool>(loop_at),"Delayed network loop flag must not restart released inspection");
        }
        k.on_inspect_input(1ull<<35);
        require(!memory::read<bool>(loop_at),"Held input must not synthesize inspection or loop");
        memory::write<bool>(loop_at,true);k.reconcile_inspection();
        require(memory::read<bool>(loop_at),"Second press must preserve native held loop");
        k.on_inspect_input(0);fixture_time+=std::chrono::milliseconds(251);
        memory::write<bool>(loop_at,true);k.reconcile_inspection();
        require(memory::read<bool>(loop_at),"Stale commands must not control a render frame");
        k.on_inspect_input(0);
        memory::write<std::uint32_t>(services+offset("m_hActiveWeapon"_hash),999);
        memory::write<bool>(loop_at,true);k.reconcile_inspection();
        require(memory::read<bool>(loop_at),"Holstered knife must not be changed");
        k.on_inspect_input(0); // gun command must invalidate the knife input ownership
        memory::write<std::uint32_t>(services+offset("m_hActiveWeapon"_hash),101);
        k.reconcile_inspection();require(memory::read<bool>(loop_at),"Input from another weapon must not control this knife");
        k.on_inspect_input(0);
        systems::g_local.value.is_alive=false;memory::write<bool>(loop_at,true);k.reconcile_inspection();
        require(memory::read<bool>(loop_at),"Dead pawn must not correct inspection");
        systems::g_local.value.is_alive=true;
        // Captured online sequence: same released start repeatedly returns
        // after inspect-end, which then acquires a new timestamp each replay.
        const auto activity_at=weapon+offset("m_iWeaponGameplayAnimState"_hash);
        const auto stamp_at=weapon+offset("m_flWeaponGameplayAnimStateTimestamp"_hash);
        const auto pending_at=weapon+offset("m_bInspectPending"_hash);
        const auto cancel_at=weapon+offset("m_flInspectCancelCompleteTime"_hash);
        auto animation=[&](std::uint16_t activity,float stamp) {
            memory::write<std::uint16_t>(activity_at,activity);memory::write<float>(stamp_at,stamp);
        };
        auto matches_animation=[&](std::uint16_t activity,float stamp) {
            return memory::read<std::uint16_t>(activity_at)==activity && memory::read<float>(stamp_at)==stamp;
        };
        k.on_inspect_input(1ull<<35);
        memory::write<bool>(pending_at,false);memory::write<bool>(loop_at,false);
        animation(1000,202.484375f);k.on_inspect_input(0);
        animation(1001,203.4375f);k.reconcile_inspection();
        for(int n=0;n<100;++n) {
            animation(1000,202.484375f);const auto snapshot=regions.at(weapon);
            k.reconcile_inspection();
            auto normalized=snapshot;const std::uint16_t end=1001;const float first_end=203.4375f;
            std::memcpy(normalized.data()+offset("m_iWeaponGameplayAnimState"_hash),&end,sizeof end);
            std::memcpy(normalized.data()+offset("m_flWeaponGameplayAnimStateTimestamp"_hash),&first_end,sizeof first_end);
            require(regions.at(weapon)==normalized,"Replayed released start must retain first end activity/time only");
            animation(1001,204.f+n/64.f);k.reconcile_inspection();
            require(matches_animation(1001,203.4375f),"Repeated end timestamps must not restart the graph");
        }
        animation(50,208.421875f);k.reconcile_inspection();
        animation(1000,202.484375f);k.reconcile_inspection();
        require(matches_animation(50,208.421875f),"Completed inspection must not resume from its old start");
        animation(1001,209.f);k.reconcile_inspection();
        require(matches_animation(50,208.421875f),"Completed inspection must not replay its end");
        // New input and a distinct authoritative start remain legitimate.
        k.on_inspect_input(1ull<<35);animation(1000,300.f);k.reconcile_inspection();
        require(matches_animation(1000,300.f),"Held/new inspection must remain native");
        k.on_inspect_input(0);animation(1001,301.f);k.reconcile_inspection();
        animation(1000,310.f);k.reconcile_inspection();
        require(matches_animation(1000,310.f),"Different inspect-start timestamps must not be suppressed");
        animation(1001,311.f);k.reconcile_inspection();
        memory::write<float>(cancel_at,312.f);animation(1000,310.f);k.reconcile_inspection();
        require(matches_animation(1000,310.f),"Native cancellation must release inspect progress ownership");
        memory::write<float>(cancel_at,0.f);k.reconcile_inspection();
        animation(1001,313.f);k.reconcile_inspection();
        memory::write<bool>(pending_at,true);animation(1000,310.f);k.reconcile_inspection();
        require(matches_animation(1000,310.f),"Pending native inspection must remain authoritative");
        memory::write<bool>(pending_at,false);k.reconcile_inspection();
        animation(1001,314.f);k.reconcile_inspection();
        k.on_inspect_input(1ull);animation(11,315.f);k.reconcile_inspection();
        require(matches_animation(11,315.f),"Attack/draw state must never be pinned to inspection");
        k.on_inspect_input(0);animation(1000,320.f);k.reconcile_inspection();
        animation(1001,321.f);k.reconcile_inspection();
        fixture_time+=std::chrono::milliseconds(251);animation(1000,320.f);k.reconcile_inspection();
        require(matches_animation(1000,320.f),"Stale input must abandon cached inspection progress");
        k.on_inspect_input(0);animation(1001,321.f);k.reconcile_inspection();
        memory::write<std::uint32_t>(services+offset("m_hActiveWeapon"_hash),999);k.on_inspect_input(0);
        memory::write<std::uint32_t>(services+offset("m_hActiveWeapon"_hash),101);
        animation(1000,320.f);k.on_inspect_input(0);
        require(matches_animation(1000,320.f),"Holstering must abandon old inspection progress");
        animation(1001,321.f);k.reconcile_inspection();
        k.on_inspect_input(1ull<<13);animation(1000,320.f);k.reconcile_inspection();
        require(matches_animation(1000,320.f),"Reload cancel must not be overwritten by cached progress");
        k.on_inspect_input(0);animation(50,322.f);
        for(int n=0;n<128;++n)tick();
        require(notifications==1 && sets==1 && paint_updates==1,"Stable frames must not reset the model/material");
        for(int n=0;n<128;++n) {
            fixture_time+=std::chrono::milliseconds(16);
            memory::write<std::uint16_t>(iv+offset("m_iItemDefinitionIndex"_hash),42);tick();
            require(memory::read<std::uint16_t>(iv+offset("m_iItemDefinitionIndex"_hash))==def,"Server definition must still be repaired");
        }
        require(notifications==1 && sets==1 && paint_updates==1,"Definition-only network drift must not notify subclass or set model");
        // Subclass repair is still necessary, but an already correct model must remain intact.
        memory::write<std::uint32_t>(weapon+offset("m_nSubclassID"_hash),detail::make_subclass_token(42));tick();
        require(notifications==2 && sets==1 && paint_updates==1,"Subclass repair must not redundantly call SetModel/paint");
        skins[def].seed=7;skins[def].wear=.8f;tick();
        require(paint_updates==2 && notifications==2 && sets==1,"Paint edits must preserve model animation");
        int other=def==515?507:515;skins.clear();skins[other]={};tick();
        require(model==paths[other] && notifications==3 && sets==2 && paint_updates==3,"Selecting another knife must change model and material");
        skins.clear();tick();require(model==paths[42],"Unequip must restore original model");
        memory::write<bool>(loop_at,true);k.on_inspect_input(0);k.reconcile_inspection();
        require(memory::read<bool>(loop_at),"Removing the override must restore native control of inspection");
        require(memory::read<std::uint64_t>(iv+offset("m_iItemID"_hash))==123498,"Unequip must restore original inventory ID");
    }
    // Read-only, rate-bounded evidence must preserve native inspect/held-input
    // state even when timestamps rewind. It is not an animation-loop override.
    reset();knives trace;settings::changer::skin_map_field::map_type trace_skins;trace_skins[515]={};
    trace.update_player(systems::g_local.value,trace_skins);
    memory::write<std::uint16_t>(weapon+offset("m_iWeaponGameplayAnimState"_hash),1000);
    memory::write<float>(weapon+offset("m_flWeaponGameplayAnimStateTimestamp"_hash),30.f);
    memory::write<bool>(weapon+offset("m_bInspectShouldLoop"_hash),true);
    memory::write<bool>(weapon+offset("m_bInspectPending"_hash),true);
    trace.update_player(systems::g_local.value,trace_skins);
    const auto logs_before=logging::console::inspect_logs;
    for(int n=0;n<100;++n) {
        fixture_time+=std::chrono::milliseconds(5);
        const float stamp=n%2?30.f:29.f;
        memory::write<float>(weapon+offset("m_flWeaponGameplayAnimStateTimestamp"_hash),stamp);
        const auto expected=regions.at(weapon);
        trace.update_player(systems::g_local.value,trace_skins);
        require(regions.at(weapon)==expected,"Inspection diagnostics must never modify native state");
    }
    require(logging::console::inspect_logs==logs_before,"Inspection logging must be rate bounded");
    fixture_time+=std::chrono::seconds(1);trace.update_player(systems::g_local.value,trace_skins);
    require(logging::console::inspect_logs==logs_before+1 && logging::console::last_rewinds==50,"Inspection trace must retain timestamp rewinds across throttled frames");
    // One physical tap followed by a server-side restart must remain observable
    // as one press, with the mutation attributed to the first phase observing it.
    fixture_time+=std::chrono::seconds(1);
    trace.on_inspect_input(1ull<<35);
    trace.on_inspect_input(0);
    memory::write<std::uint16_t>(weapon+offset("m_iWeaponGameplayAnimState"_hash),50);
    trace.trace_inspection_phase("render-before");
    memory::write<std::uint16_t>(weapon+offset("m_iWeaponGameplayAnimState"_hash),1000);
    memory::write<float>(weapon+offset("m_flWeaponGameplayAnimStateTimestamp"_hash),35.f);
    const auto phase_expected=regions;
    trace.trace_inspection_phase("net7-after");
    require(regions==phase_expected,"Phase diagnostics must not write any game memory");
    const auto& event=logging::console::phases.back();
    require(event.phase=="net7-after" && event.activity==1000 && event.presses==1 && event.releases==1 && !event.held,
        "Restart after release must not be mislabeled as a second press");
    auto phase_count=logging::console::phases.size();
    for(int n=0;n<1000;++n)trace.trace_inspection_phase("render-after");
    require(logging::console::phases.size()==phase_count,"Stable states must not log each frame");
    fixture_time+=std::chrono::seconds(1);phase_count=logging::console::phases.size();
    for(int n=0;n<100;++n) {
        memory::write<float>(weapon+offset("m_flWeaponGameplayAnimStateTimestamp"_hash),40.f+n);
        trace.trace_inspection_phase("net7-after");
    }
    require(logging::console::phases.size()==phase_count+32,"Phase output must be capped at 32 changes per second");
    fixture_time+=std::chrono::seconds(1);
    memory::write<float>(weapon+offset("m_flWeaponGameplayAnimStateTimestamp"_hash),150.f);
    trace.trace_inspection_phase("render-before");
    require(logging::console::phases.back().suppressed==68,"Rate limiting must disclose missing events");
    memory::write<std::uint32_t>(services+offset("m_hActiveWeapon"_hash),999);
    phase_count=logging::console::phases.size();trace.trace_inspection_phase("holstered");
    require(logging::console::phases.size()==phase_count,"Holstered knife must not emit active-knife diagnostics");
    reset();knives k;settings::changer::skin_map_field::map_type skins;skins[515]={};
    auto tick=[&]{k.update_player(systems::g_local.value,skins);};
    fail_path=true;tick();require(sets==0,"Invalid engine string must not reach SetModel");
    fail_path=false;tick();require(model==paths[515],"Failed model path must be retried even when fields match");
    base_knife(59,202);tick();skins.clear();tick();
    require(model==paths[59] && memory::read<std::uint64_t>(iv+offset("m_iItemID"_hash))==123515,"New entity serial must have its own original snapshot");
    skins[507]={};tick();base_knife(42,202);
    memory::write<float>(pawn+offset("m_flLastSpawnTimeIndex"_hash),2.f);tick();skins.clear();tick();
    require(model==paths[42],"Respawn on same pawn/handle must capture a fresh original");
    reset();knives retry;skins[515]={};fail_set=true;retry.update_player(systems::g_local.value,skins);
    fail_set=false;retry.update_player(systems::g_local.value,skins);
    require(model==paths[515] && notifications==1,"Retry SetModel without repeating subclass notification");
    // A visual reset can occur independently of the definition/subclass fields.
    model=paths[42];memory::write<std::uintptr_t>(node+offset("m_ModelName"_hash),reinterpret_cast<std::uintptr_t>(model.c_str()));
    retry.update_player(systems::g_local.value,skins);
    require(model==paths[515] && notifications==1,"Actual model drift must be repaired even with matching item fields");
    auto before=paint_updates;
    fixture_time+=std::chrono::milliseconds(50);
    memory::write<std::uint32_t>(iv+offset("m_iItemIDHigh"_hash),0);
    retry.update_player(systems::g_local.value,skins);
    require(paint_updates==before,"Network repair inside cooldown must not rebuild immediately");
    fixture_time+=std::chrono::milliseconds(250);
    retry.update_player(systems::g_local.value,skins);
    require(paint_updates==before+1,"Pending material repair must survive matching fields");
    fixture_time+=std::chrono::seconds(10);retry.update_player(systems::g_local.value,skins);
    require(paint_updates==before+1,"No periodic material rebuild without drift");
    before=paint_updates;
    for(int n=0;n<64;++n) {
        fixture_time+=std::chrono::milliseconds(10);
        memory::write<int>(weapon+offset("m_nFallbackPaintKit"_hash),0);
        retry.update_player(systems::g_local.value,skins);
        require(memory::read<int>(weapon+offset("m_nFallbackPaintKit"_hash))==38,"Fallback repair must not wait for material cooldown");
    }
    require(paint_updates-before<=3,"Repeated fallback resets must not spam material rebuilds");
    skins.clear();fail_set=true;retry.update_player(systems::g_local.value,skins);
    fail_set=false;retry.update_player(systems::g_local.value,skins);
    require(model==paths[42],"Failed restore must retain the original snapshot for retry");
    skins[515]={};
    reset();knives missing;fail_subclass=true;
    memory::write<std::uintptr_t>(weapon+offset("m_nSubclassID"_hash)+8,0);
    missing.update_player(systems::g_local.value,skins);
    require(paint_updates==0,"Paint must wait for a valid model/subclass");
    fail_subclass=false;missing.update_player(systems::g_local.value,skins);
    require(paint_updates==1 && model==paths[515],"Missing subclass data must be retried");
    reset();knives life;life.update_player(systems::g_local.value,skins);
    systems::g_local.value.is_alive=false;life.update_player(systems::g_local.value,skins);
    systems::g_local.value.is_alive=true;base_knife(59,101);life.update_player(systems::g_local.value,skins);
    skins.clear();life.update_player(systems::g_local.value,skins);
    require(model==paths[59],"Death must invalidate the previous original even if spawn time is unchanged");
    skins[515]={};
    // Remote rendering uses the same model guards without touching local HUD state.
    reset();knives remote;auto remote_local=systems::g_local.value;systems::g_local.value.pawn=0x90000;
    std::array<std::uint32_t,1> remote_handles{101};remote.update_player(remote_local,skins,remote_handles);
    memory::write<std::uint16_t>(iv+offset("m_iItemDefinitionIndex"_hash),42);
    remote.update_player(remote_local,skins,remote_handles);
    require(notifications==1 && sets==1,"Remote definition drift must preserve model too");
    memory::write<bool>(weapon+offset("m_bInspectShouldLoop"_hash),true);
    remote.on_inspect_input(0);remote.reconcile_inspection();
    require(memory::read<bool>(weapon+offset("m_bInspectShouldLoop"_hash)),"Remote knife must keep its owner's loop state");
    std::cout << "PASS: production knife lifecycle/model guards; all nine reported definitions, drift, edits, restore, failure/retry and remote path.\n";
}
