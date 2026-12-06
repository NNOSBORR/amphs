#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using namespace std::string_literals;
constexpr std::uint64_t operator""_hash(const char* s, std::size_t n) {
    // Stable disjoint synthetic offsets; only engine field storage is stubbed.
    std::uint64_t h = 0;
    for (std::size_t i = 0; i < n; ++i) h = h * 31 + s[i];
    return (h & 0xffff) * 8;
}
#define SCHEMA(type, field) field
#define PATTERN(value) (value)
#define xs(value) value
namespace patterns { inline std::uintptr_t set_player_model=1, init_particle_path_buffer=2, resource_system_precache=3; }
namespace addresses::globals { inline std::uintptr_t resource_system=1; }
namespace fake {
std::uint64_t tick=10000, next=0x10000000;
std::unordered_map<std::uintptr_t,std::uint64_t> cells;
std::unordered_map<std::uintptr_t,std::string> strings;
std::vector<std::pair<std::uintptr_t,std::string>> calls;
std::unordered_set<std::string> blacklist;
std::string fail, fallback, invalid;
bool replace_node=false, mutate_on_precache=false;
std::uintptr_t mutation_pawn{};
int precaches=0, cycles=0;
std::uintptr_t name_slot(std::uintptr_t pawn) {
    return cells.at(pawn+"m_pGameSceneNode"_hash)+"m_modelState"_hash+"m_ModelName"_hash;
}
std::string name(std::uintptr_t pawn) { return strings.at(cells.at(name_slot(pawn))); }
void model(std::uintptr_t pawn, const std::string& name, bool replace=false) {
    if (!cells.contains(pawn+"m_pGameSceneNode"_hash) || replace) {
        if (cells.contains(pawn+"m_pGameSceneNode"_hash)) cells.erase(name_slot(pawn));
        cells[pawn+"m_pGameSceneNode"_hash]=(next+=0x100000);
    }
    const auto ptr=(next+=0x100000);
    strings[ptr]=name;
    cells[name_slot(pawn)]=ptr;
}
void set_model(std::uintptr_t pawn, const char* path) {
    calls.emplace_back(pawn,path);
    if (fail==path) { if (!fallback.empty()) model(pawn,fallback,replace_node); return; }
    model(pawn,path,replace_node);
}
void expect(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
}
std::uint64_t GetTickCount64() { return fake::tick; }
namespace memory {
template<class T> std::optional<T> safe_read(std::uintptr_t address) {
    const auto it=fake::cells.find(address);
    if(it==fake::cells.end()) return {};
    return static_cast<T>(it->second);
}
template<class T> T read(std::uintptr_t address) {
    return static_cast<T>(fake::cells.at(address));
}
std::string read_string(std::uintptr_t ptr) {
    const auto it=fake::strings.find(ptr);
    return it==fake::strings.end() ? "" : it->second;
}
bool safe_string(const char* ptr,char* out,std::size_t capacity) {
    const auto value=read_string(reinterpret_cast<std::uintptr_t>(ptr));
    if(value.empty() || value.size()>=capacity)return false;
    std::memcpy(out,value.c_str(),value.size()+1);return true;
}
template<class R,class... Args> R call(std::uintptr_t address,Args... args) {
    const auto tuple=std::make_tuple(args...);
    if constexpr(sizeof...(Args)==2) {
        if constexpr(std::is_integral_v<std::tuple_element_t<0,decltype(tuple)>>) {
            if(address==patterns::set_player_model) fake::set_model(std::get<0>(tuple),std::get<1>(tuple));
        }
    } else if constexpr(sizeof...(Args)==3) {
        if(address==patterns::resource_system_precache) {
            ++fake::precaches;
            if(fake::mutate_on_precache) fake::model(fake::mutation_pawn,"server_changed.vmdl",true);
        }
    }
}
}
namespace logging::console { template<class... T> void print(T&&...) {} }
namespace settings {
template<class T> struct field { T value{}; };
struct model_override { field<bool> enabled; field<std::string> path; };
struct { struct { model_override m_enemy_model,m_team_model; } m_player; } g_esp;
struct { model_override player_model; } g_changer;
}
namespace systems {
namespace entities { enum class type { player }; }
struct entry { std::uintptr_t ptr; };
struct {
    std::vector<entry> players;
    std::unordered_map<std::uint32_t,std::uintptr_t> pawns;
    auto& get_by_type(entities::type) { return players; }
    std::uintptr_t lookup(std::uint32_t handle) {
        const auto it=pawns.find(handle); return it==pawns.end()?0:it->second;
    }
} g_entities;
struct snapshot {
    std::uintptr_t controller=0x100000,pawn=0x200000,observer_pawn=0;
    bool valid=true;
    bool is_valid() const { return valid; }
    bool is_this_other_team(int team) const { return team==2; }
};
struct { snapshot data; snapshot get() { return data; } bool is_in_cinematic(){return false;} } g_local;
}
namespace features::changer {
namespace synchronization {
std::string selected_agent;
std::string agent_model(std::uint64_t,int team){return team==2?selected_agent:std::string{};}
}
struct agents { static void cycle_weapon_owners(std::uintptr_t){++fake::cycles;} };
namespace player_model {
std::atomic<bool> g_warm_done=true;
bool is_blacklisted(const std::string& path){return fake::blacklist.contains(path);}
bool validate(const std::string& path,int& missing,int& total){total=1;missing=path==fake::invalid?1:0;return true;}
void add_to_blacklist(const std::string& path){fake::blacklist.insert(path);}
void mark_applying(const std::string&){}
void confirm_apply_ok(){}
}
}
#include "player_models_class.inc"
#include "player_models_impl.inc"

int main() try {
    using fake::expect;
    constexpr std::uintptr_t enemy=0x400000, ally=0x600000;
    auto add=[](std::uint32_t handle,std::uintptr_t pawn,int team,const char* model) {
        const auto controller=pawn+0x100000;
        systems::g_entities.players.push_back({controller});
        systems::g_entities.pawns[handle]=pawn;
        fake::cells[controller+"m_bPawnIsAlive"_hash]=1;
        fake::cells[controller+"m_hPawn"_hash]=handle;
        fake::cells[pawn+"m_iHealth"_hash]=100;
        fake::cells[pawn+"m_iTeamNum"_hash]=team;
        fake::model(pawn,model);
    };
    add(10,enemy,2,"enemy_original.vmdl"); add(20,ally,3,"ally_original.vmdl");
    auto& ec=settings::g_esp.m_player.m_enemy_model;
    auto& ac=settings::g_esp.m_player.m_team_model;
    ec.enabled.value=true;ec.path.value="a.vmdl";
    ac.enabled.value=true;ac.path.value="ally.vmdl";
    features::changer::player_models models;
    auto frame=[&]{++fake::tick;models.on_frame_stage_notify();};
    frame(); expect(fake::name(enemy)=="a.vmdl" && fake::name(ally)=="ally.vmdl","initial independent apply");
    ec.path.value="b.vmdl";frame();
    expect(fake::name(enemy)=="b.vmdl","A -> B must update same living pawn immediately");
    expect(fake::name(ally)=="ally.vmdl","enemy change must not change ally");
    ec.enabled.value=false;ac.enabled.value=false;frame();
    expect(fake::name(enemy)=="enemy_original.vmdl" && fake::name(ally)=="ally_original.vmdl","OFF restores each original, never previous custom");
    auto calls=fake::calls.size();frame();expect(fake::calls.size()==calls,"OFF is idempotent");

    fake::replace_node=true;
    for(int i=0;i<10;++i) {
        ec.enabled.value=ac.enabled.value=true;ec.path.value="a.vmdl";ac.path.value="ally.vmdl";frame();
        ac.path.value="ally_b.vmdl";ec.path.value="b.vmdl";frame();
        expect(fake::name(ally)=="ally_b.vmdl" && fake::name(enemy)=="b.vmdl","both categories hot-swap after scene node replacement");
        ec.path.value.clear();ac.enabled.value=false;frame();
        expect(fake::name(enemy)=="enemy_original.vmdl" && fake::name(ally)=="ally_original.vmdl","none/OFF after repeated swaps");
    }
    ec.path.value="a.vmdl";frame();
    calls=fake::calls.size();frame();expect(fake::calls.size()==calls,"unchanged successful model must not be reapplied");
    fake::model(enemy,"new_server_original.vmdl",true);frame();
    ec.enabled.value=false;frame();expect(fake::name(enemy)=="new_server_original.vmdl","server baseline must supersede original");

    ec.enabled.value=true;ec.path.value="a.vmdl";frame();
    fake::fail="b.vmdl";ec.path.value="b.vmdl";frame();calls=fake::calls.size();
    for(int i=0;i<30;++i)frame();expect(fake::calls.size()==calls,"failed apply must not loop every frame");
    fake::fail.clear();fake::tick+=1000;frame();expect(fake::name(enemy)=="b.vmdl","failed apply retries after resource becomes ready");
    fake::fail="new_server_original.vmdl";ec.enabled.value=false;frame();calls=fake::calls.size();frame();
    expect(fake::calls.size()==calls && fake::name(enemy)=="b.vmdl","failed restore retains state and is throttled");
    fake::fail.clear();fake::tick+=1000;frame();expect(fake::name(enemy)=="new_server_original.vmdl","restore retry uses saved original");

    ec.enabled.value=true;ec.path.value="a.vmdl";frame();
    fake::fail="b.vmdl";fake::fallback="error.vmdl";ec.path.value="b.vmdl";frame();
    expect(fake::name(enemy)=="error.vmdl","simulate native load fallback");
    ec.enabled.value=false;fake::fail.clear();fake::fallback.clear();frame();
    expect(fake::name(enemy)=="new_server_original.vmdl","OFF restores original even after error fallback");

    ec.enabled.value=true;ec.path.value="a.vmdl";frame();
    systems::g_local.data.observer_pawn=enemy;frame();ec.enabled.value=false;frame();
    systems::g_local.data.observer_pawn=0;frame();
    expect(fake::name(enemy)=="new_server_original.vmdl","spectator skip preserves baseline for later restore");
    ec.enabled.value=true;frame();
    fake::cells[enemy+"m_iHealth"_hash]=0;frame();ec.enabled.value=false;
    fake::cells[enemy+"m_iHealth"_hash]=100;frame();
    expect(fake::name(enemy)=="new_server_original.vmdl","temporarily dead pawn preserves restoration");

    ec.enabled.value=true;frame();fake::invalid="bad.vmdl";ec.path.value=fake::invalid;frame();frame();
    expect(fake::name(enemy)=="new_server_original.vmdl","blacklisted selection restores old override");
    ec.path.value="a.vmdl";addresses::globals::resource_system=0;calls=fake::calls.size();frame();
    expect(fake::calls.size()==calls,"no SetModel without precache service");addresses::globals::resource_system=1;
    fake::mutate_on_precache=true;fake::mutation_pawn=enemy;frame();
    expect(fake::calls.size()==calls,"no SetModel after identity/model changed during precache");fake::mutate_on_precache=false;
    frame();ec.enabled.value=false;frame();expect(fake::name(enemy)=="server_changed.vmdl","fresh baseline after precache race");

    ec.enabled.value=true;frame();systems::g_entities.pawns[10]=0x800000;
    fake::cells[0x800000+"m_iHealth"_hash]=100;fake::cells[0x800000+"m_iTeamNum"_hash]=2;
    fake::model(0x800000,"replacement_original.vmdl");frame();ec.enabled.value=false;frame();
    expect(fake::name(0x800000)=="replacement_original.vmdl","reused handle cannot restore previous pawn baseline");
    models.on_level_shutdown();calls=fake::calls.size();frame();expect(fake::calls.size()==calls,"level shutdown discards old states");
    features::changer::synchronization::selected_agent="native_agent_a.vmdl";frame();
    expect(fake::name(0x800000)=="native_agent_a.vmdl","sync agent applies independently of custom model settings");
    features::changer::synchronization::selected_agent="native_agent_b.vmdl";frame();
    expect(fake::name(0x800000)=="native_agent_b.vmdl","sync agent changes live");
    ec.enabled.value=true;ec.path.value="user_override.vmdl";frame();
    expect(fake::name(0x800000)=="user_override.vmdl","explicit viewer override wins over sync");
    ec.enabled.value=false;frame();expect(fake::name(0x800000)=="native_agent_b.vmdl","sync resumes after viewer override off");
    features::changer::synchronization::selected_agent.clear();frame();
    expect(fake::name(0x800000)=="replacement_original.vmdl","sync expiry restores actual server model");
    std::cout<<"PASS: production enemy/ally model lifecycle, hot swaps, OFF, retry, identity and scene-node lifetime\n";
    return 0;
} catch(const std::exception& e) {std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}
