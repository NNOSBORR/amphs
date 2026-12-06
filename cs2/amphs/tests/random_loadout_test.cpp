#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <unordered_set>
#include <vector>
#include <core/features/changer/random_rules.hpp>
namespace settings {
template<class T> struct field { T value{}; };
struct changer {
 struct sticker { bool enabled{}; int kit{}; };
 struct charm { bool enabled{}; int id{},seed{}; };
 struct applied_skin { int paint_kit_id{},seed{}; float wear{.01f}; std::array<sticker,5> stickers{}; charm keychain{}; };
 struct prefs {
  field<int> team{},rarity{},wear{1},theme{},stickers{};
  field<bool> weapons{true},knives{true},gloves{true},agents{true},music{},medals{},graffiti{},charms{},per_round{};
  field<std::string> tag{};
 } random_loadout;
} g_changer;
}
namespace features::changer {
namespace equipment {
enum class category {music,medal,graffiti};
struct entry { category type; int def; };
struct submitted {int def,team; settings::changer::applied_skin skin;};
inline std::vector<submitted> received;
inline bool occupied{},failure{};
bool idle(){return !occupied;}
bool failed(){return failure;}
std::string status(){return "Native equip failed";}
bool request(const entry& item){received.push_back({item.def,0,{}});occupied=true;return true;}
bool request_skin(std::int16_t def,const settings::changer::applied_skin& skin,int team){received.push_back({def,team,skin});occupied=true;return true;}
}
struct econ_item_system {
 enum class item_category {gun,knife,glove,agent,other};
 struct item_def {std::int16_t def_index; item_category category; int side{}; std::string image_inventory{"image"}; int team()const{return side;}};
 struct paint_kit {int id; float wear_min{},wear_max{1}; std::string name,name_token,localized_name;};
 struct skin_entry {std::int16_t def_index;int paint_kit_id;};
 struct kit {int id;};
 std::vector<item_def> defs{{9,item_category::gun},{7,item_category::gun,2},{16,item_category::gun,3},{500,item_category::knife,0,""},{5030,item_category::glove,0,""},{6000,item_category::agent,3,""},{6001,item_category::agent,2,""},{49,item_category::other,2}};
 std::vector<paint_kit> paints{{10,.18f,.8f,"red"},{11,0.f,.06f,"blue"},{12,0.f,1.f,"red"},{10018,.06f,.8f,"red glove"}};
 std::vector<skin_entry> entries{{9,10},{9,11},{9,12},{7,12},{16,12},{500,12},{5030,10018}};
 std::vector<const item_def*> knife,glove,agent;
 std::vector<kit> stickers{{1},{2}},chains{{3}};
 std::vector<equipment::entry> extra{{equipment::category::music,1314},{equipment::category::medal,900},{equipment::category::graffiti,1348}};
 econ_item_system(){knife={&defs[3]};glove={&defs[4]};agent={&defs[5],&defs[6]};}
 auto& skins(){return entries;} auto& knives(){return knife;} auto& gloves(){return glove;} auto& agents(){return agent;}
 auto& sticker_kits(){return stickers;} auto& keychains(){return chains;} auto& equipment_items(){return extra;}
 const item_def* find_def(std::int16_t def){for(auto& d:defs)if(d.def_index==def)return &d;return nullptr;}
 const paint_kit* find_paint_kit(int id){for(auto& p:paints)if(p.id==id)return &p;return nullptr;}
 // Production combined_rarity is the zero-based menu color index (Covert = 5).
 int combined_rarity(int def,int kit){return def==5030?6:kit==11?4:5;}
} g_econ_item_system;
namespace loadout {
struct item {std::int16_t def{};};
struct snapshot {bool valid{true};std::array<std::array<item,23>,2> teams{};const auto& for_team(int t)const{return teams[t==2?1:0];}};
inline snapshot current;
void touch(){} snapshot get(){return current;}
}
}
#include "random_loadout_body.inc"
void check(bool pass,const char* why){if(!pass){std::cerr<<why<<'\n';std::exit(1);}}
int main(){
 namespace r=features::changer::random_loadout; namespace e=features::changer::equipment; namespace l=features::changer::loadout;
 auto& p=settings::g_changer.random_loadout;
 auto reset=[&]{r::cancel();p={};e::received.clear();e::occupied=e::failure=false;l::current={};l::current.teams[0][0].def=9;l::current.teams[1][0].def=9;r::rng.seed(42);};
 auto drain=[&]{for(int i=0;i<100 && r::active();++i){r::tick();e::occupied=false;}check(!r::active(),"Queue must finish");};
 reset();p.weapons.value=p.knives.value=p.agents.value=false;p.rarity.value=6;
 r::request();drain();check(e::received.size()==2,"Valid gloves without a base icon must be selected for both teams under Covert + FN");
 for(auto& item:e::received)check(item.def==5030 && item.skin.paint_kit_id==10018 && item.skin.wear>=.06f && item.skin.wear<.07f,"FN gloves use the narrow compatible wear interval");
 reset();p.rarity.value=6;p.stickers.value=5;p.charms.value=true;p.music.value=p.medals.value=p.graffiti.value=true;
 r::request();drain();check(e::received.size()==11,"Both sides: four categories each plus three shared slots");
 for(const auto& item:e::received){
  if(item.def==9){check(item.skin.paint_kit_id==12,"Covert + FN exclude wrong rarity and wear");check(item.skin.wear>=0 && item.skin.wear<.07f,"Wear range");check(item.skin.stickers[4].enabled && item.skin.keychain.id==3,"Attachment preferences");}
  if(item.def==6000)check(item.team==3,"CT agent only");if(item.def==6001)check(item.team==2,"T agent only");
 }
 for(int rarity=1;rarity<=6;++rarity) {
  reset();p.rarity.value=rarity;r::request();drain();
  check(std::count_if(e::received.begin(),e::received.end(),[](const auto& item){return item.def==5030;})==2,"Weapon rarity must never exclude gloves");
  check(std::count_if(e::received.begin(),e::received.end(),[](const auto& item){return item.def==500;})==2,"Weapon rarity must never exclude knives");
  for(auto& item:e::received) if(item.def==9)check(features::changer::g_econ_item_system.combined_rarity(item.def,item.skin.paint_kit_id)==rarity-1,"Rarity selection maps to zero-based menu index");
 }
 reset();p.team.value=1;r::request();drain();for(auto& item:e::received)check(item.team==3,"CT-only never equips T");
 reset();p.knives.value=p.gloves.value=p.agents.value=false;p.theme.value=2;p.rarity.value=6;r::request();drain();check(e::received.empty(),"Empty filter never falls back to unrestricted");
 reset();r::on_round_start();check(!r::active(),"Per-round off by default");p.per_round.value=true;r::on_round_start();check(r::active(),"Per-round opt-in");drain();
 reset();p.per_round.value=true;
 for(int round=0;round<20;++round){r::on_round_start();drain();}
 check(r::wardrobe.size()==8,"Round rotation must bound its native item wardrobe");
 check(e::received.size()==160,"Every round equips all enabled team slots");
 p.team.value=1;r::on_round_start();drain();check(r::wardrobe.size()==1,"Preference changes invalidate the round wardrobe");
 reset();settings::changer::applied_skin draft;draft.paint_kit_id=12;draft.keychain={true,3,987};
 check(r::equip_both(9,draft),"Common weapon accepted");draft.keychain.seed=0;r::tick();check(e::received.size()==1,"One operation at a time");r::tick();check(e::received.size()==1,"Await native completion");
 e::occupied=false;drain();check(e::received.size()==2 && e::received[0].team==3 && e::received[1].team==2,"Both-team sequence");check(e::received[1].skin.keychain.seed==987,"Immutable snapshot includes charm");check(!r::equip_both(7,draft),"Exclusive item cannot equip both");
 reset();r::equip_both(9,draft);r::tick();e::occupied=false;e::failure=true;r::tick();check(!r::active() && e::received.size()==1,"Stop on native failure");
 reset();l::current.valid=false;r::request();r::tick();check(e::received.empty(),"Wait for native loadout");r::cancel();drain();check(e::received.empty(),"Cancel before catalog resolves");
 check(!r::wear_range(.15f,.38f,2),"Upper wear boundary belongs to next condition");check(r::name_matches("CRIMSON web",1,"web") && !r::name_matches("blue",1,""),"Theme and search intersect");
 std::cout<<"Random loadout and both-team queue tests passed\n";
}
