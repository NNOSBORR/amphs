#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <array>
#include <cassert>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <optional>
#include <ranges>
#include <string>
#include <vector>
#include <external/nlohmann/json.hpp>

namespace math {
struct vector3 {float x{},y{},z{};vector3 operator+(vector3 v)const{return{x+v.x,y+v.y,z+v.z};}vector3 operator-(vector3 v)const{return{x-v.x,y-v.y,z-v.z};}vector3 operator*(float f)const{return{x*f,y*f,z*f};}};
namespace helpers {float deg_to_rad(float d){return d*0.01745329252f;}}
}
namespace xdraw{struct draw_list{};}
namespace cstypes {
constexpr float tick_interval=1.0f/64;
#include "native_buttons.inc"
namespace entity_flags{constexpr int on_ground=1;}
enum class weapon_type {grenade};
}
namespace proto {
struct angle {float pitch{},yaw{},roll{};float x()const{return pitch;}float y()const{return yaw;}void set_x(float v){pitch=v;}void set_y(float v){yaw=v;}void set_z(float v){roll=v;}};
struct step {std::uint64_t button{};bool pressed{};float when{},fw{},lt{};void set_button(std::uint64_t v){button=v;}void set_pressed(bool v){pressed=v;}void set_when(float v){when=v;}void set_analog_forward_delta(float v){fw=v;}void set_analog_left_delta(float v){lt=v;}};
struct base {angle view;std::vector<step> steps;float fw{},lt{};angle* viewangles(){return &view;}angle* mutable_viewangles(){return &view;}float forwardmove()const{return fw;}float leftmove()const{return lt;}void set_forwardmove(float v){fw=v;}void set_leftmove(float v){lt=v;}std::vector<step>* mutable_subtick_moves(){return &steps;}};
struct entry {angle view;angle* view_angles(){return &view;}angle* mutable_view_angles(){return &view;}};
struct message {base value;entry history[2];base* mutable_base(){return &value;}int input_history_size(){return 2;}entry* mutable_input_history(int i){return &history[i];}};
}
namespace systems {
struct input {
 struct usercmd {struct bits{std::uint64_t value{},value_changed{},value_scroll{};}buttons;proto::message csgo_user_cmd;};
 math::vector3 view{};math::vector3 get_view_angles(){return view;}void set_view_angles(math::vector3 v){view=v;}
 void desubtick(usercmd* c){c->csgo_user_cmd.value.steps.clear();}
 proto::step* acquire_subtick_step(std::vector<proto::step>* s){s->emplace_back();return &s->back();}
} g_input;
struct local {struct snapshot {std::uintptr_t pawn{100},controller{200};bool is_alive{true};};snapshot get(){return {};}bool is_in_cinematic(){return false;}}g_local;
struct prediction {struct state {math::vector3 networked_origin{},networked_velocity{};int flags{1};} state;const auto& pre(){return state;}}g_prediction;
struct entities {enum class type {projectile};struct entity{std::uintptr_t ptr;};std::vector<entity> get_by_type(type){return {};}}g_entities;
}
namespace memory {
float power=1,throw_time=0,duck=0;bool pin=true;
template<class T>T read(std::uintptr_t address){
 if constexpr(std::is_same_v<T,bool>)return pin;
 if constexpr(std::is_same_v<T,float>){if(address==1001)return power;if(address==1002)return throw_time;if(address==3004)return duck;}
 if constexpr(std::is_same_v<T,std::uintptr_t>)return 3000;
 return {};
}
}
constexpr int schema(std::string_view s){return s=="m_flThrowStrength"?1:s=="m_fThrowTime"?2:s=="m_flDuckAmount"?4:3;}
#define SCHEMA(type,name) schema(name)
constexpr std::string_view operator""_hash(const char* s,size_t n){return {s,n};}
namespace settings {
template<class T>struct field{T value;};
struct config {field<bool> enabled{true},auto_throw{true},auto_record{false},auto_save{false},auto_move{true},show_manual{true},auto_presets{true};field<float> aim_time{0},activation_radius{160};};
struct misc {config m_grenade_helper;}g_misc;
}
namespace features::combat {struct shared {struct context {cstypes::weapon_type weapon_type{cstypes::weapon_type::grenade};std::uintptr_t weapon{1000},weapon_vdata{500};}context;const auto& ctx(){return context;}}g_shared;}
#include "helper_class.inc"
#include "cloud_class.inc"
namespace features::misc {
using nade=grenade_helper::nade;using lineup=grenade_helper::lineup;
#include "helper_body.inc"
}
namespace grenade_cloud {
#include "cloud_body.inc"
}

using GH=features::misc::grenade_helper;
using namespace cstypes::command_buttons;
int failures{};
#define CHECK(expr) do{if(!(expr)){std::cerr<<"FAIL line "<<__LINE__<<": " #expr "\n";++failures;}}while(false)
void reset(){settings::g_misc.m_grenade_helper={};systems::g_prediction.state={};systems::g_prediction.state.flags=1;systems::g_input.view={};memory::power=1;memory::pin=true;memory::throw_time=0;memory::duck=0;}
void technique_tests(){
 const std::pair<const char*,int> cases[]{
 {"Middle of the line",0},{"Aim at the middle of the wall",0},
 {"Middle click jump throw",1},{"Middle Click Jump throw",1},
 {"middle powered jump throw",1},{"middle jump throw",1},{"right-click throw",2}};
 for(auto [text,power]:cases){GH::lineup l;l.desc=text;features::misc::apply_technique(l);CHECK(static_cast<int>(l.power)==power);}
 GH::lineup crouch;crouch.desc="Stand in corner, crouch and throw";features::misc::apply_technique(crouch);CHECK(crouch.crouch);
 struct packed{const char* map;int type,flags;float sx,sy,sz,pitch,yaw,lx,ly,lz;const char* name;const char* desc;};
 const packed rows[]{
#include "grenade_pack.inc"
 };
 int mirage{};
 for(const auto& r:rows){GH::lineup l;l.desc=r.desc;features::misc::apply_technique(l);CHECK(static_cast<int>(l.power)==((r.flags>>4)&3));CHECK(l.crouch==bool(r.flags&4));CHECK(l.manual==bool(r.flags&8));if(std::string_view(r.map)=="de_mirage")++mirage;}
 CHECK(mirage>10);std::cout<<"Checked "<<std::size(rows)<<" presets, including "<<mirage<<" on Mirage\n";
}
void execution_tests(){
 for(int ticks:{0,1,8,128})for(int delay:{0,1,3})for(int strength:{0,1,2}){
  reset();GH h;GH::lineup l;l.type=GH::nade::smoke;l.origin=GH::source::custom;l.run_ticks=ticks;l.jump=true;l.jump_delay_ticks=delay;l.power=static_cast<GH::strength>(strength);l.pitch=-30;l.yaw=47;h.m_lineups.push_back(l);h.m_target=0;h.m_phase=GH::phase::pull;
  memory::power= strength==0?1.0f:strength==1?0.5f:0.0f;
  int running{},jump_tick=-1,release_tick=-1;std::uint64_t last{};
  for(int tick=0;tick<180;++tick){
   systems::input::usercmd c;c.buttons.value=in_jump|in_duck|in_sprint|in_attack|in_second_attack;c.buttons.value_changed=~0ull;c.buttons.value_scroll=~0ull;
   const auto before=h.m_phase;h.on_create_move(&c);
   if(before==GH::phase::run){++running;CHECK(c.csgo_user_cmd.value.fw==1);}
   CHECK(!(c.buttons.value&in_second_attack)||strength!=0);CHECK(!(c.buttons.value&in_attack)||strength!=2);
   CHECK(!(c.buttons.value&in_sprint));CHECK(!(c.buttons.value&in_duck));
   for(const auto& step:c.csgo_user_cmd.value.steps){if(step.button==in_jump&&step.pressed)jump_tick=tick;if(step.button==in_attack&&!step.pressed)release_tick=tick;if(step.button==in_second_attack&&!step.pressed)release_tick=tick;}
   if(tick>0)CHECK((c.buttons.value_changed&(in_jump|in_attack|in_second_attack|in_forward|in_back|in_moveleft|in_moveright))==((last^c.buttons.value)&(in_jump|in_attack|in_second_attack|in_forward|in_back|in_moveleft|in_moveright)));
   CHECK(c.csgo_user_cmd.history[1].view.pitch==l.pitch);last=c.buttons.value;
   if(release_tick>=0)break;
  }
  CHECK(running==ticks);CHECK(jump_tick>=0);CHECK(release_tick-jump_tick==delay);
 }
 reset();GH h;GH::lineup l;l.type=GH::nade::smoke;h.m_lineups.push_back(l);h.m_target=0;h.m_phase=GH::phase::pull;h.m_phase_ticks=129;systems::g_prediction.state.networked_origin.x=10;systems::input::usercmd c;h.on_create_move(&c);CHECK(h.m_phase==GH::phase::pull);CHECK(c.buttons.value&in_attack);
}
void recording_tests(){
 for(int run:{0,1,9})for(int delay:{0,1,3}){
  reset();GH h;systems::input::usercmd c;
  auto record=[&](int index,float speed,bool grounded,std::uint64_t buttons){auto& pre=systems::g_prediction.state;pre.networked_origin={float(index),2,3};pre.networked_velocity={speed,0,0};pre.flags=grounded?1:0;c.buttons.value=buttons;c.csgo_user_cmd.value.fw=(buttons&in_forward)?1.0f:0.0f;h.record_tick(&c,{},1000,0);};
  for(int i=0;i<3;++i)record(0,0,true,in_attack);
  for(int i=0;i<run;++i)record(i,i?30.0f:0.0f,true,in_attack|in_forward);
  record(run,run?30.0f:0.0f,true,in_jump|(run?in_forward:0)|(delay?in_attack:0));
  for(int i=1;i<=delay;++i)record(run+i,run?30.0f:0.0f,false,(run?in_forward:0)|(i==delay?0:in_attack));
  memory::throw_time=1;record(100,0,false,0);
  CHECK(h.m_recent.size()==1);if(h.m_recent.empty())continue;const auto& l=h.m_recent[0];CHECK(l.jump);CHECK(l.jump_delay_ticks==delay);CHECK(l.run_ticks==run);CHECK(!l.manual);CHECK(l.stand.x==0);
 }
 // Curved movement is not silently replayed as a straight run.
 reset();GH h;for(int i=0;i<7;++i){systems::input::usercmd c;c.buttons.value=(i<6?in_attack:0)|in_forward;c.csgo_user_cmd.value.fw=1;c.csgo_user_cmd.value.view.yaw=i<4?70.0f:0;systems::g_prediction.state.networked_velocity.x=i<3?0:50;h.record_tick(&c,{},1000,0);}memory::throw_time=1;systems::input::usercmd c;h.record_tick(&c,{},1000,0);CHECK(h.m_recent.size()==1);CHECK(h.m_recent[0].manual);
}
void persistence_tests(){
 reset();std::filesystem::create_directories("library");GH h;h.m_map="de_mirage";GH::lineup l;l.id="fixture";l.name="run jump";l.origin=GH::source::custom;l.stand={13,25,37};l.pitch=-12;l.yaw=130;l.jump=true;l.jump_delay_ticks=3;l.run_ticks=19;l.strafe=-1;l.crouch=true;l.power=GH::strength::middle;l.power_fraction=.5;h.m_lineups.push_back(l);CHECK(h.save_custom_locked());
 std::ifstream f("library/amphs_de_mirage.txt");std::string saved((std::istreambuf_iterator<char>(f)),{});f.close();features::misc::kv_value doc;features::misc::kv_parser parser(saved);CHECK(parser.parse(doc));std::vector<GH::lineup> loaded;features::misc::collect_lineups(doc,"de_mirage",GH::source::custom,loaded);CHECK(loaded.size()==1);if(!loaded.empty()){const auto& r=loaded[0];CHECK(r.jump&&r.crouch);CHECK(r.jump_delay_ticks==3);CHECK(r.run_ticks==19&&r.strafe==-1);CHECK(r.stand.x==13&&r.stand.y==25&&r.stand.z==37);CHECK(r.power==GH::strength::middle);CHECK(r.power_fraction==.5f);}
 // Simulate replacement failure: lock the destination against delete/write.
 HANDLE lock=CreateFileW(L"library/amphs_de_mirage.txt",GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);CHECK(lock!=INVALID_HANDLE_VALUE);h.m_recent.push_back(l);h.m_recent[0].id="second";h.request_save_recent("second","new");h.process_requests();CHECK(h.m_recent.size()==1);CHECK(h.m_lineups.size()==1);CloseHandle(lock);
 std::ifstream after("library/amphs_de_mirage.txt");std::string unchanged((std::istreambuf_iterator<char>(after)),{});CHECK(saved==unchanged);
 // Saving before landing updates the durable record rather than losing the result.
 after.close();h.m_track.entity=42;h.m_track.last={200,300,400};h.finish_recent_locked("fixture");CHECK(h.m_lineups[0].has_land);CHECK(h.m_lineups[0].land.y==300);
 // Auto-save writes technique immediately, before any projectile/landing exists.
 reset();settings::g_misc.m_grenade_helper.auto_save.value=true;GH automatic;automatic.m_map="de_mirage";
 for(int i=0;i<4;++i){systems::input::usercmd command;command.buttons.value=i<3?in_attack:0;automatic.record_tick(&command,{},1000,0);}
 memory::throw_time=1;systems::input::usercmd command;automatic.record_tick(&command,{},1000,0);CHECK(automatic.m_recent.empty());CHECK(automatic.m_lineups.size()==1);CHECK(automatic.m_track.active);CHECK(!automatic.m_lineups[0].has_land);
 // An async import must retain the source map, even after changing maps.
 GH imports;imports.m_map="de_mirage";imports.request_import(l,"de_dust2");imports.process_requests();CHECK(imports.m_lineups.empty());
 // Removing AmphsStrength must not discard independent movement fields.
 const auto start=saved.find("\t\tAmphsStrength");saved.erase(start,saved.find('\n',start)-start+1);features::misc::kv_value independent;features::misc::kv_parser p(saved);CHECK(p.parse(independent));loaded.clear();features::misc::collect_lineups(independent,"de_mirage",GH::source::custom,loaded);CHECK(loaded.size()==1);CHECK(loaded[0].run_ticks==19);CHECK(loaded[0].jump_delay_ticks==3);
}
void cloud_tests(){
 using json=nlohmann::json;grenade_cloud::item in;in.type=0;in.stand[0]=12;in.pitch=-20;in.yaw=80;in.jump=true;in.jump_delay_ticks=2;in.run_ticks=12;in.strafe=1;in.power_fraction=.5f;
 json wire={{"id",1},{"name","fixture"},{"map","de_mirage"},{"data",grenade_cloud::to_data(in)}};grenade_cloud::item parsed;CHECK(grenade_cloud::parse_item(wire,parsed));CHECK(parsed.jump&&parsed.jump_delay_ticks==2&&parsed.run_ticks==12&&parsed.strafe==1);
 wire["data"]["jump"]="1";CHECK(grenade_cloud::parse_item(wire,parsed));CHECK(parsed.jump);
 for(json bad:{json("garbage"),json("12garbage"),json("nan"),json(1e300)}){auto broken=wire;broken["data"]["sx"]=bad;CHECK(!grenade_cloud::parse_item(broken,parsed));}
 for(auto key:{"type","strength","run_ticks","strafe"}){auto broken=wire;broken["data"][key]=1e200;CHECK(!grenade_cloud::parse_item(broken,parsed));}
 auto broken=wire;broken["data"].erase("yaw");CHECK(!grenade_cloud::parse_item(broken,parsed));
}
int main(){technique_tests();execution_tests();recording_tests();persistence_tests();cloud_tests();if(failures){std::cerr<<failures<<" failed checks\n";return 1;}std::cout<<"PASS: grenade techniques, actual command transitions, recording, disk roundtrip/failure and API codec\n";}
