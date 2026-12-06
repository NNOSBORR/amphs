#include <pch/pch.hpp>
#include <core/systems/systems.hpp>
#include <core/features/esp/history_material.hpp>
#include <utilities/logging/logging.hpp>
#include <utilities/memory/memory.hpp>
#include <map>
#include <iostream>
#include <cstdio>
#include <barrier>
#include <thread>
static void require(bool ok,const char* why){if(!ok){std::cerr<<why<<'\n';std::exit(1);}}
namespace {
struct entry {std::array<float,4> value{};char pad10[24]{};const char* name{};char pad30[16]{};};
static_assert(sizeof(entry)==0x40 && offsetof(entry,name)==0x28);
struct material {std::vector<entry> params;std::string kv;};
std::vector<std::unique_ptr<material>> objects;
unsigned loads{};
std::mutex test_load_mutex;
}
void logging::console::print_raw(const char*){}
void xui::binds::register_setting(xui::setting*){}
bool systems::materials::read_kv_table(std::uintptr_t mat,int& count,std::uintptr_t& table){
    if(!mat)return false;auto* m=reinterpret_cast<material*>(mat);
    count=int(m->params.size());table=reinterpret_cast<std::uintptr_t>(m->params.data());return count>0;
}
bool systems::materials::read_kv_name(std::uintptr_t address,char* out,std::size_t size){
    auto* e=reinterpret_cast<entry*>(address);if(!e->name)return false;
    return strcpy_s(out,size,e->name)==0;
}
std::string systems::materials::get_texture_path(std::uintptr_t){return {};}
std::uintptr_t systems::materials::load(const char* source,const char*){
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    std::scoped_lock lock(test_load_mutex);
    ++loads;auto m=std::make_unique<material>();m->kv=source;
    const auto at=m->kv.find("g_vOverrideColor = [");
    if(at!=std::string::npos){entry e{};e.name="g_vOverrideColor";
        require(std::sscanf(m->kv.c_str()+at,"g_vOverrideColor = [%f, %f, %f, %f]",&e.value[0],&e.value[1],&e.value[2],&e.value[3])==4,"Encoded wire RGBA");m->params.push_back(e);}
    const auto result=reinterpret_cast<std::uintptr_t>(m.get());objects.push_back(std::move(m));return result;
}
std::uintptr_t systems::materials::find(settings::esp::cham_ids id){return 1000+unsigned(id);}
std::uintptr_t systems::materials::find_history(settings::esp::cham_ids id){return 2000+unsigned(id);}
void systems::materials::reset_rose_warp(){}
void systems::materials::reset_prism_vortex(){}
#include "material_review_under_test.inc"
int main(){
    using M=systems::materials;using ids=settings::esp::cham_ids;
    material original;entry tint{};tint.name="g_vColorTint";tint.value={.1f,.2f,.3f,.75f};original.params.push_back(tint);
    const auto cloned=M::emit_translucent_kv(reinterpret_cast<std::uintptr_t>(&original));
    require(cloned.find("g_vColorTint = [0.1, 0.2, 0.3, 0.75]")!=std::string::npos,"Clone must preserve fourth vector component");
    require(M::emit_translucent_kv(0).empty(),"Invalid source must not turn into an empty-but-valid material");
    const auto before=loads;require(M::get_or_create_clone(0)==0 && loads==before,"Failed parameter table must not call native material creation");
    const auto a=M::find_colored(ids::wireframe,{255,0,0,255},10,0);
    const auto b=M::find_colored(ids::wireframe,{0,255,0,255},11,0);
    const auto overlay=M::find_colored(ids::wireframe,{0,0,255,128},10,1);
    const auto invisible=M::find_colored(ids::wireframe_ignorez,{255,255,0,255},10,0);
    require(a!=b && a!=overlay && a!=invisible,"Deferred scene/pass colors must not alias");
    auto* ma=reinterpret_cast<material*>(a);auto* mb=reinterpret_cast<material*>(b);
    require(ma->params[0].value==std::array<float,4>{1,0,0,1},"Initial wire uniform must use selected color");
    require(M::find_colored(ids::wireframe,{0,255,0,255},10,0)==b,"Changing color must select the material compiled with the new RGBA");
    require(M::find_colored(ids::wireframe,{255,0,0,255},999,4)==a,"Identical immutable colors may be shared across scenes and passes");
    const auto count=loads;
    for(unsigned n=0;n<1000;++n){const auto v=std::uint8_t(n%16);const xdraw::color color{v,std::uint8_t(v*3),std::uint8_t(v*7),std::uint8_t(v*11)};
        const auto ptr=M::find_colored(ids::wireframe,color,n,0);
        require(reinterpret_cast<material*>(ptr)->params[0].value==color.to_float(),"Selected color must be present at native material creation, not written into stale source KV later");}
    require(loads==count+16 && ma->params[0].value==std::array<float,4>{1,0,0,1} && mb->params[0].value==std::array<float,4>{0,1,0,1},"Repeated colors must reuse materials and leave previously compiled colors unchanged");
    const auto gray=M::find_colored(ids::wireframe,{128,128,128,64},10,0);
    auto* mg=reinterpret_cast<material*>(gray);
    require(std::abs(mg->params[0].value[0]-128.f/255)<.0001f && std::abs(mg->params[0].value[3]-64.f/255)<.0001f,"Native color expression expects sRGB input and linear alpha");
    require(M::find_colored(ids::wireframe,{128,128,128,65},10,0)!=gray,"Opacity participates in the immutable material key");
    const auto history=M::find_colored(ids::wireframe,{255,0,0,255},10,0,true);
    require(history!=a && reinterpret_cast<material*>(history)->kv.find("F_DISABLE_Z_WRITE = 1")!=std::string::npos,"History uses a separate depth-read-only material");
    require(reinterpret_cast<material*>(invisible)->kv.find("F_NO_ZTEST = 1")!=std::string::npos,"Invisible native wire must keep its depth policy");
    std::array<std::uintptr_t,8> clones{};std::barrier start(8);std::vector<std::thread> workers;
    const auto clone_loads=loads;
    for(unsigned i=0;i<clones.size();++i)workers.emplace_back([&,i]{start.arrive_and_wait();clones[i]=M::get_or_create_clone(reinterpret_cast<std::uintptr_t>(&original));});
    for(auto& worker:workers)worker.join();
    require(loads==clone_loads+1 && clones[0]!=0 && std::all_of(clones.begin(),clones.end(),[&](auto p){return p==clones[0];}),"Concurrent bots must publish and use exactly one clone per source material");
    M::clear_clones();const auto fresh=M::find_colored(ids::wireframe,{255,0,0,255},10,0);
    require(fresh!=a,"Map shutdown must invalidate wire material pointers");
    std::cout<<"PASS: clone RGBA/rejection, concurrent clone creation, immutable compiled wire colors, 1000 selections reusing 16 colors, gamma/alpha/history and map reset\n";
}
