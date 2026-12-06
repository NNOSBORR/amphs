#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <utility>
#include <unordered_map>
#include <iostream>
#include <cstdlib>
#include <core/features/misc/viewmodel_removal.hpp>

static void require(bool value, const char* message) {
    if (!value) { std::cerr << message << '\n'; std::exit(1); }
}
struct Entity;
struct Node { Node* parent{}; Entity* owner{}; std::uint64_t mask{0x53}; };
struct Entity { Node* node{}; const char* name{}; };
#define SCHEMA(cls, field) (field == "m_pGameSceneNode"_hash ? offsetof(Entity,node) : field == "m_pParent"_hash ? offsetof(Node,parent) : offsetof(Node,owner))
namespace memory {
    template<class T> T read(std::uintptr_t address) { T out{}; std::memcpy(&out,reinterpret_cast<void*>(address),sizeof(out)); return out; }
    template<class T> std::optional<T> safe_read(std::uintptr_t address) { return address ? std::optional<T>{read<T>(address)} : std::nullopt; }
    bool safe_string(const char* source,char* out,std::size_t capacity) {
        if (!source) return false;
        std::strncpy(out,source,capacity-1);out[capacity-1]=0;return true;
    }
}
namespace systems {
    struct entities {
        std::unordered_map<std::uint32_t,Entity*> objects;
        std::uintptr_t lookup(std::uint32_t handle) { return reinterpret_cast<std::uintptr_t>(objects[handle]); }
        const char* get_schema_name(std::uintptr_t entity) { return reinterpret_cast<Entity*>(entity)->name; }
    } g_entities;
    struct model_preview { template<class... A> void on_generate_primitives(A...){} } g_model_preview;
}
struct c_convar { struct { bool i1{}; std::array<unsigned char,7> adjacent{1,2,3,4,5,6,7}; } m_value; };
struct Cvars {
    std::unordered_map<std::uint32_t,c_convar*> values;
    c_convar* find(std::uint32_t hash) { return values[hash]; }
};
namespace addresses::globals { inline Cvars* cvar{}; }
namespace settings {
    struct Setting { bool value{}; };
    struct { struct { Setting hands,weapon,decals,fullbright; } m_removals; } g_misc;
}
namespace features::misc {
    class removals {
        struct saved_decal_cvar { c_convar* cvar{}; bool original{}; };
        std::array<saved_decal_cvar,2> m_decal_saved{};
        void apply_fullbright(bool) {}
    public:
        void apply_decals(bool);
        void on_frame_stage_notify();
        bool should_hide_viewmodel(std::uintptr_t,std::uint32_t) const;
    } g_removals;
}
static int original_calls{},chams_calls{};
using Original=void(__fastcall*)(std::uintptr_t,std::uintptr_t,std::uintptr_t,std::uintptr_t);
static void __fastcall original(std::uintptr_t,std::uintptr_t,std::uintptr_t,std::uintptr_t) { ++original_calls; }
namespace features::esp {
    struct chams {
        struct pose { bool is_active(std::uintptr_t) { return false; } } poses;
        pose& bt(){return poses;} pose& os(){return poses;}
        template<class... A> bool on_generate_primitives(A...) { ++chams_calls; return false; }
    };
    namespace player { inline chams g_chams; }
    namespace item { inline chams g_chams; }
}
namespace diag { struct exception_scope { explicit exception_scope(const char*){} }; }
// performance mode: o hook mede custo e o removals reusa o caminho dos decals.
namespace features::misc::performance {
    enum class bucket { overlay, game, world, chams, count };
    struct cost_scope { explicit cost_scope(bucket){} void pause(){} void resume(){} };
    inline bool decals_disabled() noexcept { return false; }
}
namespace hooks {
    struct cheat {
        struct trampoline {
            template<class T> T original() { return &::original; }
            template<class T,class... A> T call(A... args) { return ::original(args...); }
        };
        inline static trampoline m_generate_primitives;
        static void __fastcall generate_primitives(std::uintptr_t,std::uintptr_t,std::uintptr_t,std::uintptr_t);
    };
}
#include "removals_under_test.inc"

int main() {
    auto& cfg=settings::g_misc.m_removals;
    Node arms_node,weapon_node,glove_node,charm_node;
    Entity arms{&arms_node,"C_CS2HudModelArms"},weapon{&weapon_node,"C_CS2HudModelWeapon"};
    Entity glove{&glove_node,"C_CS2HudModelAddon"},charm{&charm_node,"C_CS2HudModelAddon"};
    Entity dropped{nullptr,"C_WeaponAK47"},preview{nullptr,"C_CSGO_PreviewPlayer"};
    arms_node.owner=&arms;weapon_node={&arms_node,&weapon,2};glove_node={&arms_node,&glove,0x34};charm_node={&weapon_node,&charm,1};
    systems::g_entities.objects={{1,&arms},{2,&weapon},{3,&glove},{4,&charm},{5,&dropped},{6,&preview}};
    std::array<std::byte,0xc8> scene{};
    auto draw=[&](std::uint32_t owner) {
        std::memcpy(scene.data()+0xc0,&owner,sizeof(owner));original_calls=chams_calls=0;
        hooks::cheat::generate_primitives(0,reinterpret_cast<std::uintptr_t>(scene.data()),0,0);
        return original_calls;
    };
    for(int cycle=0;cycle<10;++cycle) {
        cfg.hands.value=true;cfg.weapon.value=false;
        require(draw(1)==0 && chams_calls==0,"Hands removal must gate the real hook before chams");
        require(draw(3)==0 && draw(2)==1 && draw(4)==1,"Gloves follow hands; weapon and charm remain visible");
        cfg.hands.value=false;
        require(draw(1)==1 && draw(3)==1,"Hands/gloves must return on the very next draw without recreating entities");
        cfg.weapon.value=true;
        require(draw(2)==0 && draw(4)==0 && draw(1)==1 && draw(3)==1,"Weapon/charm removal must be independent from hands");
        require(draw(5)==1 && draw(6)==1,"Dropped world weapons and preview models must remain visible");
        cfg.weapon.value=false;
        require(draw(2)==1 && draw(4)==1,"Weapon/charm must return without dropping or switching the weapon");
    }
    require(arms_node.mask==0x53 && weapon_node.mask==2 && glove_node.mask==0x34,"Removal must not mutate mesh masks or detach addons");
    cfg.hands.value=cfg.weapon.value=true;
    glove_node.parent=&glove_node;
    require(draw(3)==1,"Invalid/cyclic addon hierarchy must fail open");
    glove_node.parent=nullptr;require(draw(3)==1,"Missing addon parent must be safe");
    arms.name=nullptr;require(draw(1)==1,"Missing schema names must preserve original rendering");

    Cvars engine;c_convar opaque,translucent;opaque.m_value.i1=true;translucent.m_value.i1=false;
    engine.values={{"r_csgo_render_decals"_hash,&opaque}};addresses::globals::cvar=&engine;
    cfg.decals.value=true;features::misc::g_removals.on_frame_stage_notify();
    require(!opaque.m_value.i1,"Decal drawing must turn off");
    engine.values["r_csgo_render_decals_on_translucent"_hash]=&translucent;
    opaque.m_value.i1=true;features::misc::g_removals.on_frame_stage_notify();
    require(!opaque.m_value.i1 && !translucent.m_value.i1,"Reassert suppression and retry late convar registration");
    cfg.decals.value=false;features::misc::g_removals.on_frame_stage_notify();
    require(opaque.m_value.i1 && !translucent.m_value.i1,"Restore exact original decal settings, including originally disabled passes");
    require(opaque.m_value.adjacent==std::array<unsigned char,7>{1,2,3,4,5,6,7},"Boolean overrides must not overwrite adjacent union bytes");
    opaque.m_value.i1=false;translucent.m_value.i1=true;
    features::misc::g_removals.apply_decals(true);features::misc::g_removals.apply_decals(false);
    require(!opaque.m_value.i1 && translucent.m_value.i1,"A second cycle must capture fresh values; shutdown must restore them");
    addresses::globals::cvar=nullptr;features::misc::g_removals.apply_decals(true);features::misc::g_removals.apply_decals(false);
    std::cout << "PASS: production render hook immediate hands/weapon/glove/charm toggles, preserved world/preview, bounded hierarchy, and exact decal restoration\n";
}
