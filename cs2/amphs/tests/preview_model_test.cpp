#include <core/features/preview/comparison_model.hpp>
#include <core/features/preview/comparison.hpp>
#include <array>
#include <atomic>
#include <cassert>
#include <iostream>
#include <thread>
#include <vector>

namespace preview = features::preview;
struct scene {
    std::uintptr_t entity{};
    std::uint32_t handle{};
    bool alive{true};
    std::array<float,12> animated_transform{};
};
scene primary{100,0x10081}, follower{200,0x20082};
preview::comparison_model shared;
preview::comparison_model::owner key{1,primary.entity,primary.handle};
auto address(scene& s) { return reinterpret_cast<std::uintptr_t>(&s); }
bool validate(std::uintptr_t candidate,const preview::comparison_model::owner& owner) {
    if (candidate != address(primary) && candidate != address(follower)) return false;
    const auto& s = *reinterpret_cast<const scene*>(candidate);
    return s.alive && s.entity == owner.entity && s.handle == owner.handle;
}
namespace features::preview {
    std::uintptr_t comparison_scene_object(std::uintptr_t entity,std::uintptr_t candidate) {
        const int side = entity == primary.entity ? 1 : entity == follower.entity ? 0 : -1;
        return shared.select(key,side,candidate,validate);
    }
}
namespace settings::esp {
    int to_visible_cham(int material) { return material; }
    int to_occluded_cham(int material) { return material+100; }
}
struct layer { struct { bool value; } enabled; int color; struct { int value; } material; };
struct config { layer primary, secondary, overlay; };
struct draw { std::uintptr_t model,view; std::array<float,12> transform; };
std::vector<draw> draws;
void __fastcall generate(std::uintptr_t,std::uintptr_t model,std::uintptr_t view,std::uintptr_t) {
    const auto& scene = *reinterpret_cast<const ::scene*>(model);
    draws.push_back({model,view,scene.animated_transform});
}
struct renderer {
    template<class F> void apply_layer(std::uintptr_t output,F original,std::uintptr_t a1,
        std::uintptr_t model,std::uintptr_t view,int,int) { original(a1,model,view,output); }
    template<class F> void apply_overlay(std::uintptr_t output,F original,std::uintptr_t a1,
        std::uintptr_t model,std::uintptr_t view,int,int) { original(a1,model,view,output); }
    bool draw_side(int comparison,const config& cfg) {
        const auto owner_entity = comparison ? primary.entity : follower.entity;
        const auto scene_object = comparison ? address(primary) : address(follower);
        const std::uintptr_t scene_view = comparison ? 11 : 22, primitive_buffer=0, a1=0;
        const auto original_fn = generate;
        #include "preview_model_branch.inc"
        return false;
    }
};
int main() {
    renderer r;
    config cfg{{{true},1,{1}},{{true},2,{2}},{{true},3,{3}}};
    assert(!shared.select(key,0,address(follower),validate)); // follower arrives first
    assert(!shared.ready(key));
    assert(shared.select(key,1,address(primary),validate)==address(primary));
    assert(!shared.ready(key));
    assert(shared.select(key,0,address(follower),validate)==address(primary));
    assert(shared.ready(key));

    // Independent native animations deliberately diverge. Both actual pass
    // callbacks must still consume the SAME changing source, in either order.
    for (int frame=0;frame<120;++frame) {
        for (int bone=0;bone<12;++bone) {
            primary.animated_transform[bone]=frame*.125f+bone;
            follower.animated_transform[bone]=-frame*2.f-bone-100;
        }
        for (int mask=0;mask<8;++mask) {
            cfg.primary.enabled.value=bool(mask&1); cfg.secondary.enabled.value=bool(mask&2);
            cfg.overlay.enabled.value=bool(mask&4);
            draws.clear();
            r.draw_side(frame%2,cfg);r.draw_side(1-frame%2,cfg);
            assert(draws.size()==2+bool(mask&4));
            bool visible=false,hidden=false;
            for(const auto& d:draws) {
                assert(d.model==address(primary));
                assert(d.transform==primary.animated_transform);
                visible|=d.view==11;hidden|=d.view==22;
            }
            assert(visible && hidden); // both halves retain the model even with chams off
        }
    }
    shared.clear();draws.clear();
    assert(r.draw_side(0,cfg) && draws.empty());
    assert(r.draw_side(1,cfg) && draws.size()==2);
    assert(r.draw_side(0,cfg) && shared.ready(key));
    const auto stale=key;
    ++key.generation;
    assert(!shared.ready(key));
    assert(!shared.select(key,0,address(follower),validate));
    assert(shared.select(key,1,address(primary),validate)==address(primary));
    assert(shared.select(key,0,address(follower),validate)==address(primary));
    assert(!shared.ready(stale));
    primary.handle+=0x8000; // same address, recycled native handle
    assert(!shared.select(key,0,address(follower),validate));
    key.handle=primary.handle;
    assert(!shared.select(key,0,address(follower),validate));
    assert(shared.select(key,1,address(primary),validate));
    assert(!shared.select(key,1,address(follower),validate)); // wrong owner nomination
    assert(!shared.ready(key));
    assert(shared.select(key,1,address(primary),validate));
    primary.alive=false;
    assert(!shared.select(key,0,address(follower),validate));
    primary.alive=true;
    assert(!shared.select(key,-1,address(primary),validate));
    assert(shared.select(key,1,address(primary),validate));

    std::atomic_bool ok{true};
    std::vector<std::thread> workers;
    for(int i=0;i<8;++i) workers.emplace_back([&,i] {
        for(int j=0;j<1000;++j)
            if(shared.select(key,i%2,i%2?address(primary):address(follower),validate)!=address(primary)) ok=false;
    });
    for(auto& worker:workers) worker.join();
    assert(ok && shared.ready(key));
    shared.clear();assert(!shared.ready(key));
    assert(!shared.select(key,0,address(follower),validate));
    std::cout<<"PASS: production preview passes share one live animated object for 120 frames/8 configurations; both draw orders, view preservation, generation/serial/deletion guards and 8 workers\n";
}
