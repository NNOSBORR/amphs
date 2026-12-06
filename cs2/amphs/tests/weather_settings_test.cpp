#include <pch/pch.hpp>
#include <core/settings.hpp>
#include <iostream>
#include <cassert>

void amphs_box_bg(xdraw::draw_list&,std::uintptr_t,float,float,float,float,float){}
static std::string key(const char* name) { return std::format("{:08x}", config::detail::make_key("weather", name)); }
int main() {
    config::initialize();
    auto& include_hud = settings::g_world.m_scene.god_rays_include_hud;
    assert(!include_hud.value);
    const auto hud_key=std::format("{:08x}",config::detail::make_key("scene","god rays include HUD"));
    auto legacy_hud_profile=config::to_json();
    legacy_hud_profile["fields"].erase(hud_key);
    include_hud.value=include_hud.armed=true;
    const auto hud_profile=config::to_json();
    assert(config::from_json(legacy_hud_profile) && !include_hud.value);
    assert(config::from_json(hud_profile) && include_hud.value);
    assert(config::from_json(legacy_hud_profile) && !include_hud.value);
    auto& scene=settings::g_world.m_scene;
    scene.chromatic_aberration_falloff.value=.93f;
    const auto chroma_profile=config::to_json();
    scene.chromatic_aberration_falloff.value=0;
    assert(config::from_json(chroma_profile));
    assert(scene.chromatic_aberration_falloff.value==.93f);
    auto old_chroma=chroma_profile;
    old_chroma["fields"].erase(std::format("{:08x}",config::detail::make_key("scene","chromatic aberration edge focus")));
    assert(config::from_json(old_chroma));
    assert(scene.chromatic_aberration_falloff.value==.65f);
    auto& w = settings::g_world.m_weather;
    assert(w.enabled.name == "particles world");
    assert(w.quantity.value == 100 && w.speed.value == 1);
    auto old = config::to_json();
    assert(old["fields"].contains(key("weather")));
    assert(!old["fields"].contains(key("particles world")));
    old["fields"].erase(key("quantity"));
    old["fields"].erase(key("speed"));
    old["fields"].erase(key("effects"));
    old["fields"].erase(key("selection initialized"));
    old["fields"][key("weather")] = {{"v",true},{"a",true},{"b",{{"k",'K'},{"m",0}}}};
    assert(config::from_json(old));
    assert(w.enabled.value && w.enabled.armed);
    assert(w.quantity.value == 100 && w.speed.value == 1);
    w.migrate_selection();
    assert(w.effects[0]);
    for (std::size_t i = 1; i < world_weather::effects.size(); ++i) assert(!w.effects[i]);
    w.enabled.bind.key = 'K';
    w.type.value = world_weather::type::amphetamine;
    w.quantity.value = 245;
    w.speed.value = 2.3f;
    for (std::size_t i = 0; i < world_weather::effects.size(); ++i) w.effects[i] = i % 2 == 0;
    const auto saved = config::to_json();
    auto previous_mix = saved;
    previous_mix["fields"][key("effects")].erase(previous_mix["fields"][key("effects")].end()-1);
    assert(config::from_json(previous_mix));
    w.migrate_selection();
    assert(!w.effects[9]); // added themes stay off when loading the old nine-effect format
    for (std::size_t i=0;i<9;++i) assert(w.effects[i] == (i%2==0));
    assert(config::from_json(old));
    assert(config::from_json(saved));
    assert(w.enabled.value && w.enabled.bind.key == 'K');
    assert(w.type.value == world_weather::type::amphetamine);
    assert(w.quantity.value == 245 && w.speed.value == 2.3f);
    w.migrate_selection();
    for (std::size_t i = 0; i < world_weather::effects.size(); ++i) assert(w.effects[i] == (i % 2 == 0));
    // An empty selection is intentional and must survive saving and reloading.
    for (auto& flag : w.effects.values) flag = false;
    const auto empty = config::to_json();
    for (auto& flag : w.effects.values) flag = true;
    const auto all = config::to_json();
    assert(config::from_json(empty));
    w.migrate_selection();
    for (auto flag : w.effects.values) assert(!flag);
    assert(config::from_json(all));
    w.migrate_selection();
    for (auto flag : w.effects.values) assert(flag);
    // Loading an old profile after a new mix resets the migration marker.
    for (const auto& effect : world_weather::effects) {
        old["fields"][key("type")] = static_cast<int>(effect.id);
        assert(config::from_json(old));
        assert(!w.selection_initialized.value);
        w.migrate_selection();
        for (std::size_t i = 0; i < world_weather::effects.size(); ++i)
            assert(w.effects[i] == (world_weather::effects[i].id == effect.id));
    }
    old["fields"][key("type")] = 3; // retired ID
    assert(config::from_json(old));
    w.migrate_selection();
    assert(w.effects[0]);
    for (std::size_t i = 1; i < world_weather::effects.size(); ++i) assert(!w.effects[i]);
    // Older global controls seed every effect once, including when loaded after a new profile.
    auto legacy = config::to_json();
    legacy["fields"].erase(key("lightning interval"));
    legacy["fields"].erase(key("per effect initialized"));
    legacy["fields"][key("quantity")] = 230.0f;
    legacy["fields"][key("speed")] = .4f;
    assert(config::from_json(legacy));
    w.migrate_controls();
    for (const auto& effect : w.per_effect) {
        assert(effect.quantity.value == 230 && effect.speed.value == .4f && effect.size.value == 1);
        assert(effect.color.value.r == w.color.value.r);
    }
    auto& leaf = w.per_effect[world_weather::index(world_weather::type::autumn_leaves)];
    auto& bug = w.per_effect[world_weather::index(world_weather::type::fireflies)];
    leaf.quantity.value = 300; leaf.speed.value = .2f; leaf.size.value = 2; leaf.color.value = {255,120,30,255};
    bug.quantity.value = 10; bug.speed.value = 1.5f; bug.size.value = .5f; bug.color.value = {80,255,30,255};
    w.lightning.value = w.lightning.armed = true;
    w.lightning_frequency.value = 7; w.lightning_intensity.value = 2.2f;
    w.lightning_interval.value = 2.5f;
    const auto individual = config::to_json();
    assert(config::from_json(legacy)); w.migrate_controls();
    assert(leaf.quantity.value == 230 && bug.quantity.value == 230);
    assert(!w.lightning.value);
    assert(w.lightning_interval.value == 3.0f); // old profiles receive the shorter default
    assert(config::from_json(individual)); w.migrate_controls();
    assert(leaf.quantity.value == 300 && leaf.speed.value == .2f && leaf.size.value == 2 && leaf.color.value.r == 255);
    assert(bug.quantity.value == 10 && bug.speed.value == 1.5f && bug.size.value == .5f && bug.color.value.r == 80);
    assert(w.lightning.value && w.lightning_frequency.value == 7 && w.lightning_intensity.value == 2.2f);
    assert(w.lightning_interval.value == 2.5f);
    std::cout << "PASS: legacy migration, independent quantity/speed/size/color roundtrip, lightning settings, mix isolation\n";
}
