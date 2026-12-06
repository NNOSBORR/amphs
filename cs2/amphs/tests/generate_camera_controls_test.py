"""Exercise the production camera methods against bounded fake engine memory."""
from pathlib import Path
import sys

source = (Path(__file__).parents[1] / 'project/core/features/misc/impl/camera.cpp').read_text(encoding='utf-8')
def method(name):
    start = source.index('void camera::' + name + '(')
    brace = source.index('{', start)
    depth = 1
    end = brace + 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end]

prefix = r'''
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <optional>
#include <string_view>
#include <cstdlib>
constexpr std::string_view operator""_hash(const char* p, std::size_t n) { return {p,n}; }
static int schema(std::string_view name) {
    if(name == "m_bIsScoped") return 8;
    if(name == "m_flFOVSensitivityAdjust") return 16;
    std::abort();
}
#define SCHEMA(c,f) schema(f)
struct c_convar { float m_value = 1; } ratio;
#define CONVAR(n) (&ratio)
namespace addresses::globals { inline std::uintptr_t cvar=1; }
template<class T> struct val { T value{}; };
namespace settings {
struct {
    struct { val<bool> change_fov{true}, scoped_fov_override{false}; val<float> fov{110}, scoped_fov{0}; } m_camera;
} g_misc;
}
namespace systems {
struct snapshot { std::uintptr_t pawn{}; bool is_alive=true; int team=3; } local;
struct { bool cinematic=false; snapshot get()const{return local;} bool is_in_cinematic()const{return cinematic;} } g_local;
}
std::array<std::byte,64> pawn{};
std::array<std::byte,0x500> view{};
namespace memory {
int writes=0;
bool valid(std::uintptr_t a,std::size_t n) {
    auto within=[&](const void* p,std::size_t size) { auto begin=reinterpret_cast<std::uintptr_t>(p); return a>=begin && n<=size && a-begin<=size-n; };
    return within(pawn.data(),pawn.size()) ||
        within(view.data(),view.size()) || within(&ratio,sizeof(ratio));
}
template<class T> std::optional<T> safe_read(std::uintptr_t a) {
    if(!valid(a,sizeof(T)))return {}; T result;std::memcpy(&result,reinterpret_cast<void*>(a),sizeof(T));return result;
}
template<class T> bool safe_write(std::uintptr_t a,T value) {
    if(!valid(a,sizeof(T)))return false;std::memcpy(reinterpret_cast<void*>(a),&value,sizeof(T));++writes;return true;
}
}
namespace features::misc {
constexpr std::ptrdiff_t k_fov_offset=0x498;
struct camera {
    mutable bool m_cached_scoped=false;
    mutable float m_cached_target_fov=0, m_cached_fov_sensitivity=-1;
    void update_fov_sensitivity(std::uintptr_t)const;
    void do_fov_change(std::uintptr_t,std::uintptr_t)const;
};
'''
suffix = r'''
}
void require(bool ok,const char* message) { if(!ok){std::cerr<<message<<'\n';std::exit(1);} }
int main() {
    features::misc::camera camera;
    auto p=reinterpret_cast<std::uintptr_t>(pawn.data()), v=reinterpret_cast<std::uintptr_t>(view.data());
    systems::local.pawn=p;
    auto& cfg=settings::g_misc.m_camera;
    auto prepare=[&](bool scoped,float fov,float sensitivity) {
        memory::safe_write(p+8,scoped);memory::safe_write(v+0x498,fov);memory::safe_write(p+16,sensitivity);memory::writes=0;
    };
    auto fov=[&]{return *memory::safe_read<float>(v+0x498);};
    auto sensitivity=[&]{return *memory::safe_read<float>(p+16);};
    prepare(false,90,1);camera.do_fov_change(v,p);
    require(fov()==110 && std::fabs(sensitivity()-110.f/90)<.0001f,"Unscoped custom FOV/sensitivity must apply");
    // Native zoom levels must survive every ordinary FOV setting, with or without
    // a stale nonzero zoom slider value saved while its toggle is off.
    for(float custom:{60.f,90.f,110.f,130.f}) for(float native:{40.f,10.f}) for(float stored:{0.f,75.f}) {
        cfg.fov.value=custom;cfg.scoped_fov.value=stored;
        prepare(true,native,native/90.f);
        camera.do_fov_change(v,p);camera.update_fov_sensitivity(p);
        require(fov()==native && sensitivity()==native/90.f && memory::writes==0,"Native zoom 1/2 must be untouched when override is off");
    }
    cfg.scoped_fov_override.value=true;cfg.scoped_fov.value=30;
    prepare(true,10,.1f);camera.do_fov_change(v,p);
    require(fov()==30 && std::fabs(sensitivity()-1.f/3)<.0001f,"Explicit scoped override must apply");
    cfg.scoped_fov.value=0;prepare(true,10,.12f);camera.do_fov_change(v,p);camera.update_fov_sensitivity(p);
    require(memory::writes==0,"Zero zoom override must preserve native behavior even with a stale true toggle");
    cfg.scoped_fov.value=std::numeric_limits<float>::quiet_NaN();
    camera.do_fov_change(v,p);camera.update_fov_sensitivity(p);require(memory::writes==0,"Invalid FOV must not corrupt camera or sensitivity");
    cfg.change_fov.value=false;prepare(false,90,1);camera.do_fov_change(v,p);camera.update_fov_sensitivity(p);
    require(memory::writes==0,"Disabled FOV must leave camera untouched");
    cfg.change_fov.value=true;camera.do_fov_change(v,0);camera.update_fov_sensitivity(1);
    require(memory::writes==0,"Invalid/nonlocal pawn must not be written");

    std::cout<<"PASS: native zoom 1/2, explicit override, sensitivity, invalid inputs\n";
}
'''
Path(sys.argv[1]).write_text(prefix + '\n'.join(method(n) for n in ('update_fov_sensitivity', 'do_fov_change')) + suffix, encoding='utf-8')
