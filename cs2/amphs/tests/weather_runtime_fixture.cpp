// Engine boundary fixture. The runner inserts the production weather class/body below.
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <array>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <map>
#include <numbers>
#include <optional>
#include <string>
#include "core/features/world/weather_types.hpp"
#include "core/features/world/weather_controls.hpp"
#include "core/features/world/sky_lightning.hpp"
namespace math { struct vector3 { float x{}, y{}, z{}; }; }
namespace diag {
    struct probe_scope {};
    enum class level { info, warning, error };
    template<class... A> void writef(level, const char*, A...) {}
    void write(level, const char*) {}
}
namespace fixture {
    struct rules_t { float round{1}; } rules;
    struct node_t { math::vector3 origin{10, 20, 30}; } node;
    struct pawn_t { std::uintptr_t node_ptr{reinterpret_cast<std::uintptr_t>(&node)}; } pawn;
    std::uintptr_t rules_ptr = reinterpret_cast<std::uintptr_t>(&rules), manager = 123;
    bool valid = true, camera = true;
    double lightning_time{};
    struct effect { std::string path; std::uintptr_t owner; std::array<math::vector3, 10> cp{}; int transforms{}; };
    std::map<std::uint32_t, effect> live;
    std::uint32_t next_handle = 1, rejected = 0;
    unsigned creates{}, destroys{};
    std::string invalid_path;
    void init(void*, const char*) {}
    void load(std::uintptr_t, void*, const char*) {}
    void create(std::uintptr_t owner, std::uint32_t* handle, const char* path, int, long long, long long, long long, int) {
        ++creates;
        if (path == invalid_path) return;
        *handle = next_handle++;
        live.emplace(*handle, effect{path, owner});
    }
    bool cp(std::uintptr_t owner, std::uint32_t handle, int index, const math::vector3* value, int) {
        assert(live.at(handle).owner == owner);
        if (handle == rejected) return false;
        live.at(handle).cp.at(index) = *value;
        return true;
    }
    bool transform(std::uintptr_t owner, std::uint32_t handle, int, const void*, int) {
        assert(live.at(handle).owner == owner);
        ++live.at(handle).transforms;
        return handle != rejected;
    }
    void destroy(std::uintptr_t owner, std::uint32_t handle, bool, bool) {
        assert(live.at(handle).owner == owner); // stale handles must never reach another manager
        live.erase(handle);
        ++destroys;
    }
    std::uint32_t handle(world_weather::type id) {
        for (const auto& [h, effect] : live)
            if (effect.path == world_weather::effects[world_weather::index(id)].path) return h;
        return 0;
    }
}
namespace addresses::globals {
    const auto game_rules = reinterpret_cast<std::uintptr_t>(&fixture::rules_ptr);
    const auto particle_manager = reinterpret_cast<std::uintptr_t>(&fixture::manager);
    const std::uintptr_t resource_system = 456;
}
namespace patterns {
    const auto init_particle_path_buffer_alt = reinterpret_cast<std::uintptr_t>(&fixture::init);
    const auto resource_system_load = reinterpret_cast<std::uintptr_t>(&fixture::load);
    const auto particle_create_effect = reinterpret_cast<std::uintptr_t>(&fixture::create);
    const auto particle_set_control_point = reinterpret_cast<std::uintptr_t>(&fixture::cp);
    const auto particle_set_transform = reinterpret_cast<std::uintptr_t>(&fixture::transform);
    const auto particle_destroy_effect = reinterpret_cast<std::uintptr_t>(&fixture::destroy);
}
#define PATTERN(x) (x)
#define SCHEMA(a,b) 0
namespace memory {
    template<class T> std::optional<T> safe_read(std::uintptr_t address) {
        if (!address) return {};
        T result; std::memcpy(&result, reinterpret_cast<void*>(address), sizeof(T)); return result;
    }
    template<class R, class... A> R call(std::uintptr_t address, A... args) {
        return reinterpret_cast<R(*)(A...)>(address)(args...);
    }
}
namespace systems {
    struct local_t {
        local_t& get() { return *this; }
        bool is_valid() { return fixture::valid; }
        std::uintptr_t view_pawn() { return reinterpret_cast<std::uintptr_t>(&fixture::pawn); }
    } g_local;
    struct view_t { bool has_camera() { return fixture::camera; } math::vector3 angles() { return {-35,90,0}; } math::vector3 origin() { return node_origin(); } static math::vector3 node_origin() { auto p=fixture::node.origin; p.z+=64; return p; } } g_view;
}
namespace settings {
    template<class T> struct setting { T value; };
    struct weather_t {
        setting<bool> enabled{true}, wind{false}, collision{false};
        setting<bool> lightning{false};
        setting<float> lightning_interval{3}, lightning_intensity{1};
        setting<float> wind_direction{0}, wind_strength{0}, wind_turbulence{0}, quantity{100}, speed{1};
        struct rgb { int r{255}, g{255}, b{255}; };
        setting<rgb> color{};
        struct effect_controls {
            setting<float> quantity{100}, speed{1}, size{1};
            setting<rgb> color{};
        };
        std::array<effect_controls, world_weather::effects.size()> per_effect{};
        std::array<bool, world_weather::effects.size()> effects{};
        void migrate_selection() {} // real migration is exercised by weather_settings_test.cpp
        void migrate_controls() {} // real migration is exercised by weather_settings_test.cpp
    };
    struct world_t { weather_t m_weather; } g_world;
}
// PRODUCTION_CLASS
// PRODUCTION_BODY
int main() {
    using namespace fixture;
    using world_weather::type;
    auto& cfg = settings::g_world.m_weather;
    features::world::weather weather;
    auto select = [&](type id, bool enabled) { cfg.effects[world_weather::index(id)] = enabled; };
    auto frame = [&] { weather.on_frame_stage_notify(); };
    select(type::sakura, true); frame();
    const auto sakura = handle(type::sakura);
    assert(sakura && live.size() == 1);
    select(type::fireflies, true); select(type::autumn_leaves, true); select(type::rain, true); frame();
    assert(live.size() == 4 && handle(type::sakura) == sakura);
    const auto firefly = handle(type::fireflies), rain = handle(type::rain);
    assert(live.at(rain).transforms == 1 && live.at(firefly).transforms == 0);
    for (auto& effect : cfg.per_effect) { effect.quantity.value = 245; effect.speed.value = 2.3f; }
    frame();
    for (const auto& [h, e] : live) assert(e.cp[2].x == 2.45f && e.cp[2].y == 2.3f);
    auto& leaf = cfg.per_effect[world_weather::index(type::sakura)];
    auto& bug = cfg.per_effect[world_weather::index(type::fireflies)];
    leaf.quantity.value = 300; leaf.speed.value = .2f; leaf.size.value = 2; leaf.color.value = {255,100,150};
    bug.quantity.value = 10; bug.speed.value = 1.5f; bug.size.value = .5f; bug.color.value = {80,255,30};
    frame();
    assert(live.at(sakura).cp[2].x == 3 && live.at(sakura).cp[2].y == .2f && live.at(sakura).cp[4].x == 2);
    assert(live.at(firefly).cp[2].x == .1f && live.at(firefly).cp[2].y == 1.5f && live.at(firefly).cp[4].x == .5f);
    assert(live.at(sakura).cp[1].x == 255 && live.at(firefly).cp[1].x == 80);
    assert(handle(type::sakura) == sakura && handle(type::fireflies) == firefly);
    leaf.size.value = std::numeric_limits<float>::quiet_NaN(); frame();
    assert(live.at(sakura).cp[4].x == 1 && live.at(firefly).cp[4].x == .5f);
    assert(live.at(sakura).cp[3].x == 0 && live.at(sakura).cp[2].z == 0);
    cfg.wind.value = true; cfg.wind_strength.value = 2; cfg.wind_direction.value = 90;
    cfg.collision.value = true; frame();
    assert(std::abs(live.at(sakura).cp[3].x) < .001f && live.at(sakura).cp[3].y == 12);
    assert(live.at(sakura).cp[2].z == 1 && live.at(rain).cp[3].z == -900);
    cfg.wind.value = false; cfg.collision.value = false; frame();
    assert(live.at(sakura).cp[3].y == 0 && live.at(sakura).cp[2].z == 0);
    assert(handle(type::sakura) == sakura); // environment controls never recreate particles
    select(type::autumn_leaves, false); frame();
    assert(live.size() == 3 && handle(type::fireflies) == firefly && handle(type::sakura) == sakura);
    rejected = firefly; frame();
    const auto after_failure = creates;
    frame(); frame();
    assert(live.size() == 2 && creates == after_failure && handle(type::sakura) == sakura);
    select(type::fireflies, false); frame(); select(type::fireflies, true); frame();
    assert(live.size() == 3 && handle(type::fireflies) != firefly);
    cfg.effects.fill(false); frame(); assert(live.empty());
    cfg.effects.fill(true); frame(); assert(live.size() == world_weather::effects.size());
    const auto before_round = destroys;
    ++rules.round; frame();
    assert(destroys == before_round + world_weather::effects.size());
    assert(live.size() == world_weather::effects.size());
    cfg.enabled.value = false; frame(); assert(live.empty());
    const auto after_disable = destroys; weather.release(); assert(destroys == after_disable);
    cfg.enabled.value = true; frame(); assert(live.size() == world_weather::effects.size());
    // A replaced manager may have already destroyed all effects; never touch its old handles.
    live.clear(); ++manager; const auto before_manager = creates; frame();
    assert(creates == before_manager && live.empty());
    ++rules.round; frame(); assert(live.size() == world_weather::effects.size());
    camera = false; frame(); assert(live.empty()); camera = true;
    // One unavailable effect has bounded retries, independent of successful siblings.
    cfg.effects.fill(false); select(type::sakura, true); select(type::fireflies, true);
    invalid_path = world_weather::effects[world_weather::index(type::fireflies)].path;
    const auto before_retry = creates; frame();
    auto& failed = weather.m_particles[world_weather::index(type::fireflies)];
    frame(); assert(creates == before_retry + 2); // retry delay enforced
    failed.next_attempt = {}; frame(); failed.next_attempt = {}; frame(); failed.next_attempt = {}; frame();
    assert(creates == before_retry + 4 && live.size() == 1 && handle(type::sakura));
    weather.release(); assert(live.empty());
    // Lightning works with the particle master off and spawns just one world bolt
    // for the same event that drives sky exposure, never one bolt per frame.
    cfg.enabled.value=false;cfg.lightning.value=true;invalid_path.clear();
    const auto frequency=features::world::sky_lightning::frequency_for_interval(cfg.lightning_interval.value);
    double strike_start=-1;
    for(double t=0;t<3;t+=.001) {
        const auto strike=features::world::sky_lightning::event_at(t,frequency);
        if(strike.age>.025 && strike.age<.027) {strike_start=t;break;}
    }
    assert(strike_start>=0);lightning_time=strike_start;frame();
    assert(live.size()==1);
    const auto bolt=live.begin()->first;
    assert(live.at(bolt).path=="particles/embedded/lightning_native_v3.vpcf");
    const auto bolt_origin=live.at(bolt).cp[0];
    assert(bolt_origin.z>500 && bolt_origin.z<1600 && live.at(bolt).cp[8].x>0);
    assert(live.at(bolt).cp[1].z < bolt_origin.z-400);
    for(int i=0;i<3;++i) assert(live.at(bolt).cp[3+i*2].z < live.at(bolt).cp[2+i*2].z);
    assert(live.at(bolt).cp[9].z==255);
    const auto fixed_points=live.at(bolt).cp;
    const auto bolt_creates=creates;
    node.origin.x+=100;lightning_time+=.1;frame();frame();
    assert(creates==bolt_creates && live.at(bolt).cp[0].x==bolt_origin.x);
    for(int i=0;i<8;++i) assert(live.at(bolt).cp[i].x==fixed_points[i].x && live.at(bolt).cp[i].z==fixed_points[i].z);
    lightning_time=strike_start+.60;frame();assert(live.at(bolt).cp[8].x>0 && live.at(bolt).cp[8].x<.4f);
    lightning_time=strike_start+.1;
    cfg.enabled.value=true;cfg.effects.fill(false);select(type::sakura,true);frame();
    const auto companion=handle(type::sakura);assert(companion && live.size()==2);
    cfg.lightning.value=false;frame();assert(live.size()==1 && handle(type::sakura)==companion);
    cfg.lightning.value=true;frame();assert(live.size()==2);
    // Manager replacement invalidates old bolt ownership without destroying via a new manager.
    live.clear();++manager;frame();assert(live.empty() && weather.m_lightning.faulted);
    ++rules.round;frame();assert(live.size()==2);
    lightning_time=strike_start+.8;frame();assert(live.size()==1 && handle(type::sakura));
    weather.release();assert(live.empty());
    std::cout << "PASS: independent particle controls/lifecycle and synchronized world-space lightning, one bolt per event, fixed origin, toggles, map ownership\n";
}
