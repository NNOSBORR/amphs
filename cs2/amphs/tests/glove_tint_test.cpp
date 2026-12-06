#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <core/settings.hpp>
#include <core/systems/systems.hpp>
#include <core/features/changer/glove_tint.hpp>
#include <core/features/preview/material_key.hpp>
#include <iostream>

static void require(bool ok,const char* message) {if(!ok){std::cerr<<message<<'\n';std::exit(1);}}
namespace fixture_logging::console {template<class... T> void print(T&&...) {}}
static bool fixture_string(const char* input,char* out,std::size_t size) {
    if (reinterpret_cast<std::uintptr_t>(input)<4096) return false;
    const auto len=std::strlen(input);if(len>=size)return false;std::memcpy(out,input,len+1);return true;
}
static bool native_ok=true;
static std::uint8_t __fastcall native_variable_resolve(
    std::uintptr_t context,std::uintptr_t state,std::uintptr_t source,
    std::uintptr_t desc,std::uintptr_t input,std::uintptr_t output,int count,
    std::uintptr_t material,std::uint64_t limits,std::uintptr_t expressions,std::uintptr_t variable) {
    require(context==0x111&&state==0x222&&source==0x333&&desc&&input==0x555&&output&&material,
        "Native resolver register and stack arguments shifted");
    require(count>=1&&count<=4&&limits==0x3f0000003e800000ull&&expressions==0xaaa&&variable==0xbbb,
        "Native resolver trailing arguments were dropped or truncated");
    return native_ok;
}
struct native_resolver {
    template<class T,class... Args>T call(Args... args){
        // Match the actual trampoline call rather than accepting any argument
        // list and returning true, which hid the broken ABI in the old fixture.
        return reinterpret_cast<T(*)(Args...)>(&native_variable_resolve)(args...);
    }
} g_jmp_param_resolve;
using features::changer::g_glove_tints;
using features::changer::g_glove_trace_remaining;
#include "glove_tint_under_test.inc"
struct item_fixture {std::uintptr_t* table;float wear;};
static float __fastcall native_get_wear(std::uintptr_t view,float fallback) {
    require(fallback==0.f,"Native GetWear requires an explicit float default in XMM1");
    return reinterpret_cast<item_fixture*>(view)->wear;
}
struct material_fixture {
    std::array<std::byte,0x40> object{},entry{};
    struct {int count=1;std::uint32_t padding{};std::uintptr_t entries{};} parameters;
    explicit material_fixture(float wear) {
        parameters.entries=reinterpret_cast<std::uintptr_t>(entry.data());
        auto ptr=reinterpret_cast<std::uintptr_t>(&parameters);
        std::memcpy(object.data()+0x20,&ptr,sizeof(ptr));
        const char* name="g_fWearProgress";
        std::memcpy(entry.data()+0x28,&name,sizeof(name));
        set_wear(wear);
    }
    void set_wear(float wear){std::memcpy(entry.data(),&wear,sizeof(wear));}
    std::uintptr_t address(){return reinterpret_cast<std::uintptr_t>(object.data());}
};
int main() {
    std::uintptr_t table[6]{};table[5]=reinterpret_cast<std::uintptr_t>(&native_get_wear);
    const auto first=features::preview::material_key_wear(.01f,features::preview::next_material_generation());
    const auto second=features::preview::material_key_wear(.01f,features::preview::next_material_generation());
    require(first!=second,"Live and preview material generations must be distinct");
    settings::changer::applied_skin live,preview;
    live.custom_colors=preview.custom_colors=true;
    const std::uint32_t colors[]{0xff0000ff,0xff00ff00,0xffff0000,0xff808080};
    std::copy(std::begin(colors),std::end(colors),std::begin(live.colors));
    std::fill(std::begin(preview.colors),std::end(preview.colors),0xff00ffff);
    item_fixture a{table,first},b{table,second};
    publish_glove_palette(reinterpret_cast<std::uintptr_t>(&a),live);
    publish_glove_palette(reinterpret_cast<std::uintptr_t>(&b),preview);
    auto resolve=[](std::uintptr_t material,const char* name,float* values,int count){
        return on_material_param_resolve(0x111,0x222,0x333,reinterpret_cast<std::uintptr_t>(name),0x555,
            reinterpret_cast<std::uintptr_t>(values),count,material,0x3f0000003e800000ull,0xaaa,0xbbb);
    };
    material_fixture live_material(first),preview_material(second),untinted(.01f);
    const auto live_address=live_material.address(),preview_address=preview_material.address();
    // Actual shader expressions transform wear. Resolved wear cannot identify
    // the raw generation key. Preview also works without any wear callback.
    float transformed_wear=.0999f;
    resolve(live_address,"g_fWearProgress",&transformed_wear,1);
    for(int i=0;i<8;++i){
        float out[]{.2f,.3f,.4f,.9f};
        const auto name=std::string("g_vColorTint")+char('1'+i);
        require(resolve(live_address,name.c_str(),out,4),"Native success must be preserved");
        const auto c=colors[i%4];
        require(out[0]==float(c&255)/255.f&&out[1]==float((c>>8)&255)/255.f&&out[2]==float((c>>16)&255)/255.f,"Each glove swatch must reach both corresponding shader channels");
        require(out[3]==.9f,"Tint must preserve the engine's fourth component");
    }
    float out[]{.2f,.3f,.4f};resolve(preview_address,"g_vColorTint2",out,3);
    require(out[0]==1&&out[1]==1&&out[2]==0,"Preview generation must not overwrite equipped glove palette");
    const auto unchanged=[&](const char* name,int count,std::uintptr_t material=0){
        if(!material)material=live_address;
        float values[]{.2f,.3f,.4f};resolve(material,name,values,count);
        require(values[0]==.2f&&values[1]==.3f&&values[2]==.4f,"Unrelated, unsupported or untinted inputs must retain native values");
    };
    unchanged("g_vColorTint",3);unchanged("g_vColorTint9",3);unchanged("g_vColorTint1",2);unchanged("g_vColorTint1",3,untinted.address());
    native_ok=false;unchanged("g_vColorTint1",3);native_ok=true;
    live_material.set_wear(.01f);unchanged("g_vColorTint1",3); // OFF / recycled native material.
    live_material.set_wear(first);
    live_material.parameters.count=4097;unchanged("g_vColorTint1",3);
    live_material.parameters.count=0;unchanged("g_vColorTint1",3);
    live_material.parameters.count=1;live_material.parameters.entries=0;unchanged("g_vColorTint1",3);
    live_material.parameters.entries=reinterpret_cast<std::uintptr_t>(live_material.entry.data());
    g_glove_tints.clear();unchanged("g_vColorTint1",3);
    for(float wear:{0.f,.0001f,.01f,.99f,1.f}) {
        const auto keyed=features::preview::material_key_wear(wear,features::preview::next_material_generation());
        require(keyed>=.0001f&&keyed<=1.f&&keyed!=wear,"Tint rebuild key must remain valid at wear endpoints");
    }
    std::cout<<"PASS: production glove raw-input lookup, transformed wear, tint before wear callback, eleven-argument ABI, eight channels/four colors, preview isolation, OFF/reuse, bounded tables, map reset and wear endpoints\n";
}
