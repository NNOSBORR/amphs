#include <pch/pch.hpp>
#include <filesystem>
#include <core/settings.hpp>
#define private public
#include <core/systems/systems.hpp>
#undef private
#include "../project/core/player_list.cpp"
#include <iostream>
namespace xui::binds {void register_setting(setting*){}}
namespace logging::console {void print_raw(const char*){}}
namespace fixture {
struct controller {std::uint64_t pad{},id{};const char* name{};std::uint8_t team{};bool alive{};std::uint32_t ping{};std::uint8_t rank_type{};int rating{};};
struct pawn {std::uint64_t pad{};std::uint32_t controller_handle{};};
std::vector<systems::entities::cached> entities;
std::unordered_map<std::uint32_t,std::uintptr_t> handles;
}
std::uint32_t systems::schemas::lookup(const char*,std::uint32_t field) {
    using fixture::controller;
    if(field=="m_steamID"_hash)return offsetof(controller,id);
    if(field=="m_sSanitizedPlayerName"_hash)return offsetof(controller,name);
    if(field=="m_iTeamNum"_hash)return offsetof(controller,team);
    if(field=="m_bPawnIsAlive"_hash)return offsetof(controller,alive);
    if(field=="m_iPing"_hash)return offsetof(controller,ping);
    if(field=="m_iCompetitiveRankType"_hash)return offsetof(controller,rank_type);
    if(field=="m_iCompetitiveRanking"_hash)return offsetof(controller,rating);
    if(field=="m_hController"_hash)return offsetof(fixture::pawn,controller_handle);
    return 0;
}
std::vector<systems::entities::cached> systems::entities::get_by_type(type) const{return fixture::entities;}
std::uintptr_t systems::entities::lookup(std::uint32_t handle) const {
    const auto it=fixture::handles.find(handle);return it==fixture::handles.end()?0:it->second;
}
void require(bool ok,const char* msg){if(!ok){std::cerr<<msg<<'\n';std::exit(1);}}
int main() {
    constexpr auto id=76561197960278073ULL;
    fixture::controller self{0,id,"Self",2,true,16},enemy{0,id+1,"Enemy",3,false,39},bot{0,0,"Bot",3,true,0};
    const auto ptr=[](auto& p){return reinterpret_cast<std::uintptr_t>(&p);};
    auto local_controller=ptr(self);
    addresses::globals::local_player_controller=reinterpret_cast<std::uintptr_t>(&local_controller);
    systems::g_local.m_snapshot.controller=ptr(self);systems::g_local.m_snapshot.is_team_mode=true;systems::g_local.m_snapshot.view_team=2;
    const auto add=[&](fixture::controller& c,int index){systems::entities::cached e{};e.ptr=ptr(c);e.index=index;e.handle=index;fixture::entities.push_back(e);fixture::handles[index]=e.ptr;};
    add(self,1);add(enemy,2);add(bot,3);
    auto collect=[] {player_list::next_update={};player_list::update();return player_list::snapshot();};
    auto list=collect();require(list.size()==3 && list[0].local && !list[0].enemy && list[1].enemy && !list[1].alive,"Game-thread roster includes dead players and self");
    require(list[1].name=="Enemy" && list[1].ping==39 && list[2].id==0,"Safe names/ping/bots");
    enemy.rank_type=11;enemy.rating=17200;list=collect();require(list[1].premier_rating==17200,"Premier rating reads current controller data");
    enemy.rank_type=12;enemy.rating=18;list=collect();require(list[1].premier_rating==-1,"Competitive rank is not displayed as Premier rating");
    enemy.rank_type=11;enemy.rating=0;list=collect();require(list[1].premier_rating==0,"Unranked Premier retains explicit zero");
    enemy.rating=-1;list=collect();require(list[1].premier_rating==-1,"Missing Premier rating stays unknown");
    player_list::preferences p;p.whitelist=true;p.disable_visuals=true;
    require(player_list::set(id+1,p),"Save identity preferences");
    fixture::pawn pawn{0,2};
    require(player_list::ignored_controller(ptr(enemy)) && player_list::hidden_controller(ptr(enemy)) && player_list::hidden_pawn(ptr(pawn)),"Whitelist and visuals gates resolve account identity");
    enemy.id=id+2;
    require(!player_list::ignored_controller(ptr(enemy)) && !player_list::hidden_pawn(ptr(pawn)),"Recycled controller/pawn slots cannot inherit old preferences");
    enemy.id=id+1;require(player_list::ignored_controller(ptr(enemy)),"Same account retains whitelist after reconnect");
    require(!player_list::hidden_controller(1) && !player_list::hidden_pawn(1),"Invalid engine pointers fail safely");
    enemy.name=reinterpret_cast<const char*>(1);list=collect();require(list.size()==3 && list[1].name=="unknown player","Unreadable engine string does not crash");
    auto* inaccessible=VirtualAlloc(nullptr,4096,MEM_COMMIT|MEM_RESERVE,PAGE_NOACCESS);
    require(inaccessible!=nullptr,"No-access page allocation");enemy.name=static_cast<const char*>(inaccessible);
    list=collect();require(list[1].name=="unknown player","Unmapped/revoked string pages are safe");VirtualFree(inaccessible,0,MEM_RELEASE);
    enemy.name="\xe6\xb5\x8b\xe8\xaf\x95";list=collect();require(list[1].name==enemy.name,"Non-ASCII player names survive validation");
    systems::g_local.m_snapshot.is_team_mode=false;list=collect();require(!list[0].enemy,"Deathmatch must never list self as enemy");
    enemy.team=2;
    list=collect();require(list[1].enemy,"Deathmatch includes same-team opponents");
    systems::g_local.m_snapshot={};
    player_list::collected-=std::chrono::seconds(3);
    std::reverse(fixture::entities.begin(),fixture::entities.end());
    list=collect();
    require(list.size()==3 && list[0].id==id && list[1].id==id+1 && list[1].enemy,"Respawn preserves current controller roster, stable order and FFA grouping");
    local_controller=0;
    require(collect().size()==3,"Brief controller gap preserves recent value-only roster");
    player_list::collected-=std::chrono::seconds(3);
    require(collect().empty(),"Disconnected controller expires the stale roster");
    local_controller=ptr(self);collect();
    fixture::entities.erase(fixture::entities.begin()+1);
    list=collect();require(list.size()==2 && std::none_of(list.begin(),list.end(),[&](const auto& p){return p.id==id+1;}),"Departed account removed on next collection");
    fixture::entities.assign(100,fixture::entities.front());require(collect().size()==64,"Bounded roster");
    player_list::clear();require(player_list::snapshot().empty(),"Level shutdown clears publication immediately");
    RegDeleteTreeW(HKEY_CURRENT_USER,player_list::registry_path);
    std::cout<<"PASS: production game-thread collector, safe reads, dead/bot/self groups, identity gates, slot reuse and disconnect\n";
}
