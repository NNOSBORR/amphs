#include <pch/pch.hpp>
#include <core/settings.hpp>
#include <core/systems/systems.hpp>
#include <core/features/esp/primitive_buffer.hpp>
#include <core/features/esp/viewmodel_passes.hpp>
#include <core/features/esp/glove_passes.hpp>
#include <core/features/esp/history_material.hpp>
#include <iostream>

using generate_fn=void(__fastcall*)(std::uintptr_t,std::uintptr_t,std::uintptr_t,std::uintptr_t);
namespace features::esp::player {
struct test_chams {
    void player_order_test(std::uintptr_t,generate_fn,bool);
    void single_player_test(std::uintptr_t,generate_fn);
    bool apply_clone(std::uintptr_t,generate_fn,std::uintptr_t,std::uintptr_t,std::uintptr_t,systems::materials::clone_type);
    void on_sort_primitives(std::uintptr_t,std::uint32_t);
    void apply_layer(std::uintptr_t,generate_fn,std::uintptr_t,std::uintptr_t,std::uintptr_t,const xdraw::color&,settings::esp::cham_ids,bool=false);
    void apply_overlay(std::uintptr_t,generate_fn,std::uintptr_t,std::uintptr_t,std::uintptr_t,const xdraw::color&,settings::esp::cham_ids,bool=false);
};
}
std::uintptr_t systems::materials::find(settings::esp::cham_ids id) {
    return id==static_cast<settings::esp::cham_ids>(255)?0:1000+static_cast<unsigned>(id);
}
std::uintptr_t systems::materials::find_history(settings::esp::cham_ids id) {
    return id==static_cast<settings::esp::cham_ids>(255)?0:2000+static_cast<unsigned>(id);
}
std::uintptr_t systems::materials::find_colored(settings::esp::cham_ids id,const xdraw::color&,std::uintptr_t,unsigned,bool historical) {
    return historical?find_history(id):find(id);
}
static bool fail_clone = false;
std::uintptr_t systems::materials::get_or_create_clone(std::uintptr_t material,clone_type type) {
    if(type!=clone_type::translucent) std::abort();
    return fail_clone ? 0 : material+100;
}
#include "history_material_templates.inc"
#include "viewmodel_chams_under_test.inc"
static void require(bool ok,const char* message){if(!ok){std::cerr<<message<<'\n';std::exit(1);}}
namespace d=features::esp::detail;
using ids=settings::esp::cham_ids;
static std::array<d::mesh_primitive,2> fixed;
static std::array<d::mesh_primitive,8> overflow;
static d::primitive_output_buffer buffer;
static void reset(){fixed={};overflow={};buffer={reinterpret_cast<std::uintptr_t>(fixed.data()),2,0,0,0,reinterpret_cast<std::uintptr_t>(overflow.data()),8,0};}
static void __fastcall original(std::uintptr_t,std::uintptr_t scene_object,std::uintptr_t,std::uintptr_t) {
    auto& entry=buffer.fixed_count<buffer.fixed_capacity?fixed[buffer.fixed_count++]:overflow[buffer.overflow_count++];
    entry.material=entry.material_copy=77;entry.color=0xffffffff;entry.opacity=1;
    entry.scene_object=scene_object;
    entry.draw_order=scene_object==10?-7:(scene_object==20?42:(scene_object==21?300:0));
}
#include "chams_occlusion_render_test.hpp"
int main(){
    for(const auto& [name,source]:history_templates) {
        const auto kv=d::history_material(std::string(source));
        for(const std::string_view flag:{"F_DISABLE_Z_WRITE","F_DISABLE_Z_PREPASS"}) {
            const auto at=kv.find(flag);require(at!=std::string::npos,"History material requires depth write/prepass overrides");
            const auto value=kv.find_first_not_of(" \t",kv.find('=',at)+1);
            require(kv[value]=='1' && kv.find(flag,at+flag.size())==std::string::npos,"Depth overrides must be enabled exactly once");
        }
        for(const std::string_view property:{"shader","F_DISABLE_Z_BUFFERING","F_IGNOREZ","g_tColor"}) {
            const auto at=source.find(property);if(at==std::string_view::npos) continue;
            const auto line=source.substr(at,source.find('\n',at)-at);
            require(kv.find(line)!=std::string::npos,"History must preserve selected shader/texture and depth-test policy");
        }
    }
    features::esp::player::test_chams chams;
    // The opaque native comparator may leave all draw-last passes interleaved
    // by bot/material. Do not pre-sort them by priority before exercising repair.
    for(bool mixed:{false,true}) for(unsigned camera=0;camera<128;++camera) {
        std::vector<d::mesh_primitive> primitives;
        for(unsigned bot=0;bot<6;++bot)for(unsigned mesh=0;mesh<3;++mesh)for(int pass=0;pass<4;++pass){
            d::mesh_primitive p{};p.scene_object=bot+1;p.material=primitives.size()+100;
            p.material_copy=p.material;p.color=0xaabb0000+unsigned(p.material);p.opacity=.75f;
            p.flags=d::primitive_draw_last;p.draw_order=pass;primitives.push_back(p);
        }
        if(mixed)for(unsigned i=0;i<5;++i){d::mesh_primitive p{};p.material=200+i;p.draw_order=100-int(i);primitives.push_back(p);}
        unsigned seed=camera+1;
        for(std::size_t i=primitives.size()-1;i>0;--i){seed=seed*1664525+1013904223;std::swap(primitives[i],primitives[seed%(i+1)]);}
        auto expected=primitives;
        // Independent stable insertion oracle: native non-last order is kept,
        // and equal-priority layers keep their original relative order.
        const auto rank=[](const auto& p){return (p.flags&d::primitive_draw_last)?p.draw_order+1:0;};
        for(std::size_t i=1;i<expected.size();++i)for(std::size_t j=i;j && rank(expected[j])<rank(expected[j-1]);--j)std::swap(expected[j],expected[j-1]);
        chams.on_sort_primitives(reinterpret_cast<std::uintptr_t>(primitives.data()),static_cast<unsigned>(primitives.size()));
        require(std::memcmp(primitives.data(),expected.data(),primitives.size()*sizeof(d::mesh_primitive))==0,
            "Camera-dependent bot/mesh permutations must draw every invisible pass before restoration/wire/overlay, preserve ties and retain all primitive fields");
        chams.on_sort_primitives(reinterpret_cast<std::uintptr_t>(primitives.data()),static_cast<unsigned>(primitives.size()));
        require(std::memcmp(primitives.data(),expected.data(),primitives.size()*sizeof(d::mesh_primitive))==0,"Already repaired ordering must remain unchanged");
    }
    std::cout<<"PASS: 256 multi-bot camera permutations, all-last/mixed queues, stable ties and unchanged primitive data\n";
    test_chams_pixels(chams);
    auto& player=settings::g_esp.m_player.m_chams;
    for(bool overlay:{false,true}) {
        reset();
        player.enemy.primary.enabled.value=false;
        player.enemy.secondary.enabled.value=true;
        player.enemy.overlay.enabled.value=overlay;
        player.enemy.secondary.material.value=ids::wireframe;
        player.enemy.overlay.material.value=ids::flat;
        chams.single_player_test(reinterpret_cast<std::uintptr_t>(&buffer),original);
        require(buffer.count()==(overlay?3:2),"Invisible-only must preserve an original-appearance visible pass, with or without overlay");
        require(fixed[0].material==1000+static_cast<unsigned>(ids::wireframe_ignorez),"Invisible wireframe must resolve to its own native no-Z-test twin");
        require(fixed[1].material==177 && fixed[1].material_copy==177 && fixed[1].color==0xffffffff,
            "Visible restoration must clone the actual original material and retain its tint");
        std::vector<d::mesh_primitive> ordered;
        for(int i=0;i<buffer.count();++i) ordered.push_back(*memory::safe_read<d::mesh_primitive>(buffer.at(i)));
        std::stable_sort(ordered.begin(),ordered.end(),[](const auto& a,const auto& b){return a.draw_order<b.draw_order;});
        chams.on_sort_primitives(reinterpret_cast<std::uintptr_t>(ordered.data()),static_cast<unsigned>(ordered.size()));
        require(ordered[0].material==fixed[0].material && ordered[1].material==177,
            "Native ordering and final partition must draw original appearance AFTER invisible chams");
        require(!overlay || ordered.back().draw_order==2,"Overlay must remain above restoration");
    }
    reset();
    fail_clone=true;
    player.enemy.primary.enabled.value=false;player.enemy.secondary.enabled.value=true;player.enemy.overlay.enabled.value=false;
    chams.single_player_test(reinterpret_cast<std::uintptr_t>(&buffer),original);
    require(buffer.count()==1 && fixed[0].material==77,"Failed visible restoration must roll back ignore-Z and draw the original only");
    reset();player.enemy.primary.enabled.value=true;player.enemy.primary.material.value=ids::wireframe;
    chams.single_player_test(reinterpret_cast<std::uintptr_t>(&buffer),original);
    require(buffer.count()==2 && fixed[1].material==1000+static_cast<unsigned>(ids::wireframe),"Wireframe must not depend on skin clone creation or fall back to a solid model");
    fail_clone=false;
    reset();
    player.enemy.primary.enabled.value=true;player.enemy.primary.material.value=ids::wireframe;
    chams.single_player_test(reinterpret_cast<std::uintptr_t>(&buffer),original);
    require(buffer.count()==2 && fixed[1].material==1000+static_cast<unsigned>(ids::wireframe),
        "Visible wireframe must not append an original skin underneath its lines");
    require(fixed[0].draw_order<fixed[1].draw_order,"Occluded pass must remain before visible wire");
    reset();player.enemy.secondary.enabled.value=false;
    chams.single_player_test(reinterpret_cast<std::uintptr_t>(&buffer),original);
    require(buffer.count()==1 && fixed[0].material==1000+static_cast<unsigned>(ids::wireframe),"Visible-only wireframe must generate exactly one hollow wire pass");
    player.enemy.secondary.enabled.value=true;
    reset();
    player.enemy.primary.material.value=ids::flat;player.enemy.secondary.material.value=ids::flat;
    chams.single_player_test(reinterpret_cast<std::uintptr_t>(&buffer),original);
    require(fixed[0].draw_order==0 && fixed[1].draw_order==1 && (fixed[0].flags&d::primitive_draw_last) && (fixed[1].flags&d::primitive_draw_last),
        "Flat + Flat must explicitly sort invisible before visible in the same partition");
    std::cout<<"PASS: invisible-only clone rollback, hollow visible wire and explicit Flat + Flat ordering\n";
    require(settings::esp::to_visible_cham(ids::wireframe_ignorez)==ids::wireframe,"Wireframe config round trip");
    std::cout<<"PASS: invisible-only restores depth-visible original appearance; wireframe mapping and pass ordering\n";
    player.backtrack.primary.enabled.value=player.backtrack.secondary.enabled.value=player.backtrack.overlay.enabled.value=true;
    player.backtrack.primary.material.value=player.backtrack.secondary.material.value=player.backtrack.overlay.material.value=ids::flat;
    player.enemy.primary.material.value=player.enemy.secondary.material.value=player.enemy.overlay.material.value=ids::flat;
    for(bool trail:{false,true}) for(int mode=1;mode<=3;++mode) {
        reset();player.backtrack_trail.value=trail;player.backtrack_trail_fade.value=true;
        player.enemy.primary.enabled.value=(mode&1)!=0;player.enemy.secondary.enabled.value=(mode&2)!=0;
        player.enemy.overlay.enabled.value=true;
        chams.player_order_test(reinterpret_cast<std::uintptr_t>(&buffer),original,trail);
        std::vector<d::mesh_primitive> primitives;
        for(int i=0;i<buffer.count();++i) {
            auto primitive=*memory::safe_read<d::mesh_primitive>(buffer.at(i));
            require(primitive.scene_object==10?primitive.material<2000:primitive.material>=2000,"Only historical poses must use the depth-read-only material variant");
            require((primitive.scene_object==10)==bool(primitive.flags&d::primitive_draw_last),"Only current chams may enter the foreground partition, including historical overlays");
            if(primitive.scene_object!=10) require(primitive.draw_order==i%3,"Historical invisible/visible/overlay use explicit priorities despite inherited native orders");
            else require(primitive.draw_order>=3 && primitive.draw_order<=5,"Every current layer must outrank every historical layer in the native comparator");
            primitives.push_back(primitive);
        }
        // Native comparator reads signed draw_order before materials and flags.
        std::stable_sort(primitives.begin(),primitives.end(),[](const auto& a,const auto& b){return a.draw_order<b.draw_order;});
        require(primitives.back().scene_object==10 && primitives.back().draw_order==5,"Native numeric ordering must put the current overlay last");
        // Also exercise the post-sort repair independently of native ordering.
        std::stable_partition(primitives.begin(),primitives.end(),[](const auto& p){return p.scene_object==10;});
        chams.on_sort_primitives(reinterpret_cast<std::uintptr_t>(primitives.data()),primitives.size());
        bool current=false;int ghosts=0;
        for(const auto& p:primitives) {
            if(p.scene_object==10) current=true;
            else {require(!current,"Backtrack/trail must remain behind current visible AND invisible chams");++ghosts;}
        }
        require(ghosts==(trail?6:3),"Keep every historical layer across the fixed/overflow boundary");
        require(primitives.back().scene_object==10 && primitives.back().draw_order==5,"Current overlay stays above its own base layers");
    }
    std::cout<<"PASS: actual player pass generation keeps backtrack/trail behind visible/invisible current chams and retains both overlay orders\n";
    auto& cfg=settings::g_esp.m_viewmodel.weapon;
    auto& glow=settings::g_esp.m_viewmodel.glow;
    require(glow.enabled.name=="glow chams"&&glow.enabled.category=="viewmodel glow","Viewmodel glow must have its own saved setting identity");
    auto render=[&](bool glow_on){
        reset();d::viewmodel_passes(cfg,glow_on?&glow:nullptr,
            [&](auto c,auto m){chams.apply_layer(reinterpret_cast<std::uintptr_t>(&buffer),original,0,0,0,c,m);},
            [&](auto c,auto m){chams.apply_overlay(reinterpret_cast<std::uintptr_t>(&buffer),original,0,0,0,c,m);},
            [&]{original(0,0,0,0);});
    };
    cfg.secondary.enabled.value=true;cfg.primary.enabled.value=cfg.overlay.enabled.value=false;
    require(!d::viewmodel_active(cfg,false),"Removed invisible layer must not activate viewmodel chams");
    settings::finalize_binds();
    require(cfg.primary.enabled.value&&!cfg.secondary.enabled.value&&!cfg.secondary.enabled.bind.key,"Legacy invisible profile migrates into the remaining main control");
    for(auto material:{ids::flat,ids::metallic,ids::matte,ids::weed,ids::outlines,ids::glow,ids::glass,ids::chrome,ids::wireframe}) {
        cfg.primary.material.value=material;cfg.primary.color.value={210,40,80,255};render(false);
        require(buffer.count()==1&&fixed[0].material==1000+static_cast<unsigned>(material),"Primary pass must use the chosen material, not only glow");
        require(fixed[0].material_copy==fixed[0].material&&fixed[0].color==std::uint32_t(cfg.primary.color.value),"Both material pointers and tint must agree");
    }
    cfg.overlay.enabled.value=true;cfg.overlay.material.value=ids::flat;cfg.primary.material.value=ids::flat;
    render(true);
    require(buffer.count()==3&&fixed[0].flags==0&&(fixed[1].flags&8)&&(overflow[0].flags&8),"Base, overlay and independent glow must survive fixed/overflow buffer boundary");
    require(overflow[0].material==1000+static_cast<unsigned>(ids::fresnel_glow),"Independent glow uses its own pass");
    // Same material in both roles reproduces global material-cache ambiguity.
    std::array<d::mesh_primitive,3> sorted{fixed[1],overflow[0],fixed[0]};
    chams.on_sort_primitives(reinterpret_cast<std::uintptr_t>(sorted.data()),sorted.size());
    require(sorted[0].flags==0&&(sorted[1].flags&8)&&(sorted[2].flags&8),"Overlay ordering must follow the individual primitive even with shared material IDs");
    require(sorted[1].material==fixed[1].material&&sorted[2].material==overflow[0].material,"Overlay order must be stable");
    cfg.primary.enabled.value=false;cfg.overlay.enabled.value=false;render(true);
    require(buffer.count()==2&&fixed[0].material==77&&(fixed[1].flags&8),"Glow-only keeps the normal skin beneath it");
    cfg.overlay.enabled.value=true;cfg.overlay.material.value=ids::metallic;render(false);
    require(buffer.count()==2&&fixed[0].material==77&&fixed[1].material==1000+static_cast<unsigned>(ids::metallic),"Overlay-only supports non-glow materials");
    cfg.overlay.material.value=static_cast<ids>(255);render(false);
    require(buffer.count()==1&&fixed[0].material==77,"Missing overlay material keeps original rendering");
    cfg.primary.enabled.value=true;cfg.primary.material.value=static_cast<ids>(255);cfg.overlay.enabled.value=false;render(false);
    require(buffer.count()==1&&fixed[0].material==77,"Missing base material keeps original rendering");
    d::viewmodel_prepass depth;
    require(depth.update(10,100,0x2d,true)==0x25,"Viewmodel chams must disable inherited prepass bit");
    require(depth.update(10,100,0x65,false)==0x6d,"Disable restores only the saved bit and preserves unrelated flags");
    require(depth.update(10,100,0x25,true)==0x25&&depth.update(10,100,0x25,false)==0x25,"Originally disabled prepass stays disabled");
    depth.update(10,100,0x2d,true);
    require(depth.update(10,101,0x25,false)==0x25,"Recycled scene pointer must not inherit old owner flags");
    depth.update(10,101,0x2d,true);depth.clear();
    require(depth.update(10,101,0x25,false)==0x25,"Map reset forgets stale objects without dereferencing them");
    auto& arms=settings::g_esp.m_viewmodel.arms;
    auto& gloves=settings::g_esp.m_viewmodel.gloves;
    require(d::glove_material_name("characters/models/shared/arms/glove_sporty/materials/glove_sporty_left.vmat") &&
        !d::glove_material_name("characters/models/shared/arms/ct_sleeve.vmat"),"Installed glove paths must be distinct from sleeves");
    auto mixed_original=[&]{
        for(auto mat:{77u,88u,89u}) {
            auto& entry=buffer.fixed_count<buffer.fixed_capacity?fixed[buffer.fixed_count++]:overflow[buffer.overflow_count++];
            entry.material=entry.material_copy=mat;entry.color=0xffffffff;entry.opacity=1;
        }
    };
    auto mixed_render=[&]{
        reset();original(0,0,0,0); // An earlier scene's primitive must survive.
        d::glove_passes(reinterpret_cast<std::uintptr_t>(&buffer),arms,gloves,settings::g_esp.m_viewmodel.gloves_overlay,mixed_original,
            [](auto material){return material==88;},[](auto material,const auto&,unsigned){return systems::materials::find(material);});
    };
    arms.primary.enabled.value=false;arms.overlay.enabled.value=false;
    gloves.enabled.value=true;gloves.material.value=ids::metallic;gloves.color.value={220,20,80,255};
    mixed_render();
    require(buffer.count()==4 && fixed[0].material==77 && fixed[1].material==77 && overflow[1].material==89 &&
        overflow[0].material==1000+static_cast<unsigned>(ids::metallic),"Glove-only must preserve sleeves and earlier scenes across overflow");
    require(overflow[0].material_copy==overflow[0].material && overflow[0].color==std::uint32_t(gloves.color.value),"Gloves must use their own material and color");
    arms.primary.enabled.value=true;arms.primary.material.value=ids::flat;
    arms.overlay.enabled.value=true;arms.overlay.material.value=ids::glow;
    mixed_render();
    require(buffer.count()==6 && fixed[1].material==1000+static_cast<unsigned>(ids::flat) &&
        overflow[0].material==1000+static_cast<unsigned>(ids::metallic) &&
        (overflow[2].flags&8) && (overflow[3].flags&8),"Arms base and overlay must exclude glove meshes and compact the appended pass");
    gloves.enabled.value=false;mixed_render();
    require(overflow[0].material==88 && buffer.count()==6,"Disabling glove chams restores the glove skin while arm chams remain enabled");
    gloves.enabled.value=true;gloves.material.value=static_cast<ids>(255);mixed_render();
    require(overflow[0].material==88,"Missing glove material preserves the original skin");
    config::initialize();
    require(!gloves.enabled.value,"Blank profile must leave glove chams disabled");
    gloves.enabled.value=true;gloves.material.value=ids::chrome;gloves.color.value={60,90,120,230};
    const auto glove_profile=config::to_json();
    gloves.enabled.value=false;gloves.material.value=ids::flat;gloves.color.value={1,2,3,4};
    require(config::from_json(glove_profile) && gloves.enabled.value && gloves.material.value==ids::chrome &&
        std::uint32_t(gloves.color.value)==std::uint32_t(xdraw::color{60,90,120,230}),"Glove toggle/material/color must round-trip independently");
    require(!glow.enabled.value&&glow.target.value==0,"Blank profile leaves glow disabled with both targets ready");
    glow.enabled.value=true;glow.target.value=2;glow.color.value={20,50,190,220};
    const auto saved=config::to_json();
    glow.enabled.value=false;glow.target.value=1;glow.color.value={1,2,3,4};
    require(config::from_json(saved)&&glow.enabled.value&&glow.target.value==2&&std::uint32_t(glow.color.value)==std::uint32_t(xdraw::color{20,50,190,220}),"Glow toggle, target and color must round-trip through real profile serialization");
    std::cout<<"PASS: production viewmodel passes/material choice, overlay ordering, buffer overflow, missing-material fallback, exact prepass restore, pointer reuse and legacy config migration\n";
}
