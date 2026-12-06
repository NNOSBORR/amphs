#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <string>
#include <vector>
#include <cstdlib>
#define xs(text) text
namespace logging::console {template<class...T> void print(T&&...) {}}
namespace settings {
namespace changer {struct applied_skin {float wear{.25f}; int paint_kit_id{44}; std::uint32_t colors[2]{12,34};};}
struct model_field {
    std::map<std::int16_t,std::string> values;
    void set(std::int16_t def,const std::string& path) {values[def]=path;}
    template<class F> void erase_if(F filter) {std::erase_if(values,[&](auto& entry){return filter(entry.first);});}
};
struct {model_field weapon_models;} g_changer;
}
namespace fixture {
bool accept=true, blacklisted=false;
struct request {std::int16_t def;settings::changer::applied_skin skin;int team;};
std::vector<request> requests;
std::string root;
}
namespace features::changer {
class econ_item_system {
public:
    enum class item_category {gun,knife,agent};
    struct item {item_category category; std::string model_player;};
    std::map<std::int16_t,item> items{{42,{item_category::knife,"default"}},{508,{item_category::knife,"m9"}},
        {507,{item_category::knife,"karambit"}},{7,{item_category::gun,"ak47"}},{5037,{item_category::agent,"agent"}}};
    const item* find_def(std::int16_t def) {const auto i=items.find(def);return i==items.end()?nullptr:&i->second;}
} g_econ_item_system;
namespace weapon_model {
struct entry {std::string rel,key;}; std::vector<entry> g_models; std::mutex g_models_mutex;
std::string key_for(const std::string& model) {return model;}
bool fits(const entry& model,const std::string& key) {return model.key==key;}
}
namespace player_model {
std::string csgo_root() {return fixture::root;}
bool is_blacklisted(const std::string&) {return fixture::blacklisted;}
}
namespace equipment {
bool request_skin(std::int16_t def,const settings::changer::applied_skin& skin,int team) {
    fixture::requests.push_back({def,skin,team}); return fixture::accept;
}
}
namespace random_loadout {
bool equip_both(std::int16_t def,const settings::changer::applied_skin& skin) {
    if(!fixture::accept) return false;
    equipment::request_skin(def,skin,2); return equipment::request_skin(def,skin,3);
}
}
}
enum class skins_page {grid,browser};
struct {skins_page current{skins_page::browser};std::int16_t browsing_def{42},model_filter{};bool weapon_model_mode{true};} skins_ui;
struct {int target{42};std::int16_t def{508};std::string path{"m9.vmdl"};} model_inspection;
settings::changer::applied_skin skin_view(std::int16_t def) {return {.wear=.25f,.paint_kit_id=def,.colors={12,34}};}
int active_loadout_team() {return 3;}
#include "weapon_model_apply_under_test.inc"
void require(bool okay,const char* message) {if(!okay){std::cerr<<message<<'\n';std::exit(1);}}
void reset(std::int16_t def=508,const std::string& path="m9.vmdl") {
    fixture::accept=true;fixture::blacklisted=false;fixture::requests.clear();
    skins_ui.current=skins_page::browser;skins_ui.browsing_def=42;skins_ui.model_filter=0;skins_ui.weapon_model_mode=true;
    model_inspection.target=42;model_inspection.def=def;model_inspection.path=path;
    settings::g_changer.weapon_models.values.clear();
}
int main() {
    namespace wm=features::changer::weapon_model;
    fixture::root=(std::filesystem::current_path()/"weapon_model_apply_fixture").string();
    std::filesystem::create_directories(fixture::root);
    wm::g_models={{"m9.vmdl","m9"},{"karambit.vmdl","karambit"},{"ak47.vmdl","ak47"},{"missing.vmdl","m9"}};
    for(const auto& path:{"m9.vmdl","karambit.vmdl","ak47.vmdl"}) std::ofstream(std::filesystem::path{fixture::root}/(std::string{path}+"_c"))<<"fixture";
    for(const auto& pair:std::vector<std::pair<std::int16_t,std::string>>{{508,"m9.vmdl"},{507,"karambit.vmdl"},{7,"ak47.vmdl"}}) {
        reset(pair.first,pair.second);
        require(apply_inspected_weapon_model(),"Selected pack must queue independently of browsed default knife42");
        require(fixture::requests.size()==1 && fixture::requests[0].def==pair.first && fixture::requests[0].team==3,
            "REGRESSION: Add must queue inspected508/507/gun, never unrelated browsed42");
        require(settings::g_changer.weapon_models.values.at(pair.first)==pair.second && !settings::g_changer.weapon_models.values.contains(42),
            "Custom path must be committed to its matching selected base");
        require(fixture::requests[0].skin.paint_kit_id==pair.first && fixture::requests[0].skin.colors[1]==34,
            "Apply must preserve selected-base skin attributes");
        require(skins_ui.browsing_def==pair.first && model_inspection.target==pair.first,"Browser follows accepted selected base");
    }
    reset();require(apply_inspected_weapon_model(true),"Both-team apply must queue");
    require(fixture::requests.size()==2 && fixture::requests[0].def==508 && fixture::requests[1].def==508
        && fixture::requests[0].team==2 && fixture::requests[1].team==3,"Both-team apply must use same inspected base");
    reset();fixture::accept=false;settings::g_changer.weapon_models.values[508]="existing.vmdl";
    require(!apply_inspected_weapon_model(),"Rejected queue must report failure");
    require(settings::g_changer.weapon_models.values.at(508)=="existing.vmdl" && skins_ui.browsing_def==42,"Rejected queue must not change equipment configuration or browser");
    for(const auto& bad:{"missing.vmdl","uncatalogued.vmdl","ak47.vmdl"}) {
        reset(508,bad);require(!apply_inspected_weapon_model() && fixture::requests.empty() && settings::g_changer.weapon_models.values.empty(),
            "Missing, stale or incompatible pack must not queue or commit");
    }
    reset();fixture::blacklisted=true;require(!apply_inspected_weapon_model() && fixture::requests.empty(),"Quarantined pack must not queue");
    reset();skins_ui.weapon_model_mode=false;require(!apply_inspected_weapon_model() && fixture::requests.empty(),"Normal skin mode must not apply a stale model draft");
    reset(42,"");settings::g_changer.weapon_models.values={{508,"m9.vmdl"},{507,"karambit.vmdl"},{7,"ak47.vmdl"}};
    require(apply_inspected_weapon_model(),"Explicit stock selection must queue");
    require(!settings::g_changer.weapon_models.values.contains(508) && !settings::g_changer.weapon_models.values.contains(507)
        && settings::g_changer.weapon_models.values.at(7)=="ak47.vmdl","Stock knife must clear only knife overrides");
    std::cout<<"PASS: production apply selected508/507/gun vs browser42, both teams, skin preservation, rejected queue, invalid pack, stock\n";
}
