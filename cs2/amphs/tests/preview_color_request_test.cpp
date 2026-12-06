#include <pch/pch.hpp>
// Test the real request builder/queue. Engine-dependent functions are not invoked.
#include <core/features/features.hpp>
#include <core/features/preview/preview_item.hpp>
#include <core/features/preview/material_key.hpp>
#include "preview_request_under_test.inc"
#include <iostream>

namespace features::changer {
    const econ_item_system::paint_kit* econ_item_system::find_paint_kit(int) const { return nullptr; }
    static std::uint32_t fixture_pattern_generation{};
    std::uint32_t paintkit_colors::pattern_generation() { return fixture_pattern_generation; }
}
static void require(bool condition, const char* message) {
    if (!condition) { std::cerr << message << '\n'; std::exit(1); }
}
struct live_refresh_fixture {
    struct {bool dirty{};bool pending() const {return dirty;}} m_life;
    bool m_last_custom_colors=true;
    std::chrono::steady_clock::time_point m_last_tint_update{};
    unsigned applied{};
    void tick(bool attrs_ok,const settings::changer::applied_skin* selected_skin,
        std::chrono::steady_clock::time_point now) {
#include "glove_refresh_gate_under_test.inc"
        ++applied;
        m_last_tint_update=now;
    }
};
int main() {
    namespace preview = features::preview;
    namespace item = features::preview::item;
    settings::changer::applied_skin skin;
    skin.paint_kit_id = 42;
    skin.custom_colors = true;
    skin.colors[1] = 0xff0000ffu;
    skin.keychain.enabled = true;
    skin.keychain.id = 12;
    skin.keychain.seed = 456;
    auto request = preview::make_weapon_request(516, skin);
    require(!request.custom_model && request.model_path.empty(), "Official weapon must not inherit a custom model");
    require(request.custom_colors && request.colors[1] == skin.colors[1], "Color must reach the preview request");
    item::detail::g_initialized.store(true);
    item::request(request);
    const auto first = item::latest_revision();
    require(first != 0, "First request must queue");
    require(item::detail::g_pending.sticker_state.keychain == skin.keychain, "Preview edits must retain the equipped charm");
    const auto data = item::detail::g_pending.source_protobuf;
    const auto native_data = item::detail::g_pending.protobuf;
    const auto material_wear = item::detail::g_pending.material_wear;
    require(material_wear != request.wear, "Tint palette must use the preview's generated wear key");
    const auto saved_wear = request.wear;
    item::request(request);
    require(item::latest_revision() == first, "Same color must not cause a rebuild");
    item::detail::g_processed_revision = first; // Previous frame finished and retired.
    request.colors[1] = 0xff00ff00u;
    item::request(request);
    require(item::latest_revision() == first+1, "Color-only edit must queue even with identical protobuf");
    require(item::detail::g_pending.source_protobuf == data, "Color must not change the user's canonical seed/wear/pattern");
    require(item::detail::g_pending.protobuf != native_data, "A color-only edit needs a distinct native composite cache key");
    require(item::detail::g_pending.material_wear != material_wear, "Published palette key must change with the composite key");
    require(request.wear == saved_wear, "Preview cache isolation must not mutate the caller's wear");
    require(item::detail::g_pending.sticker_state.colors[1] == 0xff00ff00u, "Queue must retain the sampled color");
    const auto sampled = item::latest_revision();
    const auto sampled_time = item::detail::g_pending_changed;
    for(unsigned i=1;i<=120;++i) {
        request.colors[1]=0xff000000u+i;
        item::request(request);
        require(item::latest_revision()==sampled, "Continuous color drag must let the sampled preview finish");
        require(item::detail::g_pending_changed==sampled_time, "Dragging must not restart the settle timer");
    }
    item::detail::g_processed_revision=sampled;
    item::detail::g_result_locked.store(true);
    item::request(request);
    require(item::latest_revision()==sampled, "Building/retiring preview must keep its palette snapshot");
    item::detail::g_result_locked.store(false);
    item::request(request);
    require(item::latest_revision()==sampled+1 && item::detail::g_pending.sticker_state.colors[1]==request.colors[1],
        "After retirement the newest/final drag color must be sampled");
    request.counter_terrorist = true;
    item::request(request);
    require(item::latest_revision() == first+3, "Team changes must immediately supersede a color build");
    request.custom_colors = false;
    item::request(request);
    require(item::latest_revision() == first+4, "Turning custom colors off must immediately supersede a color build");
    require(item::detail::g_pending.protobuf == item::detail::g_pending.source_protobuf, "Turning colors off must restore the original material key");
    require(item::detail::g_pending.material_wear == request.wear, "Turning colors off must restore the original palette wear");
    request.inventory_item_id = 18000000000000000001ull;
    item::request(request);
    require(item::detail::g_pending.inventory_item_id == request.inventory_item_id, "Native inventory ID must stay exact");
    require(item::latest_revision() == first+5, "Native item change must reach the queue");
    const auto official_revision = item::latest_revision();
    request.custom_model = true;
    request.model_path = "characters/custom/agent_a.vmdl";
    request.mode = preview::presentation::player;
    item::request(request);
    require(item::latest_revision() == official_revision+1, "Custom inspection must supersede a pending official item");
    require(item::detail::g_pending.custom_model && item::detail::g_pending.model_path == request.model_path,
        "Custom identity must survive the request queue");
    const auto custom_revision = item::latest_revision();
    item::request(request);
    require(item::latest_revision() == custom_revision, "Identical custom model must not rebuild each frame");
    request.model_path = "characters/custom/agent_b.vmdl";
    item::request(request);
    require(item::latest_revision() == custom_revision+1, "Different model with the same base agent must rebuild");
    request.custom_model = false;
    item::request(request);
    require(item::latest_revision() == custom_revision+2, "Leaving custom mode must rebuild even when model path is unchanged");
    require(!item::detail::g_pending.custom_model, "Official agent must not retain custom mode");
    require(skin.custom_colors && skin.colors[1] == 0xff0000ffu && skin.keychain.id == 12,
        "Inspecting custom models must not mutate equipped colors or accessories");
    item::detail::g_color_overrides[123] = skin;
    settings::changer::applied_skin copy;
    require(item::color_override(123,copy) && copy.colors[1] == skin.colors[1], "Temporary item colors must be copied");
    copy.colors[1] = 0;
    require(item::color_override(123,copy) && copy.colors[1] == skin.colors[1], "Reader must not mutate the published colors");
    require(!item::color_override(124,copy), "Unrelated item ID must not receive preview colors");
    request = preview::make_weapon_request(516, skin);
    item::request(request);
    const auto pattern_before = item::latest_revision();
    const auto pattern_protobuf = item::detail::g_pending.source_protobuf;
    ++features::changer::fixture_pattern_generation;
    item::request(request);
    require(item::latest_revision() == pattern_before, "New recolored texture must not interrupt an in-flight material build");
    item::detail::g_processed_revision = pattern_before;
    item::detail::g_result_locked.store(false);
    item::request(request);
    require(item::latest_revision() == pattern_before+1, "Completed recolored texture must rebuild a settled unchanged palette");
    require(item::detail::g_pending.pattern_generation == features::changer::fixture_pattern_generation,
        "Queue must retain the newly available pattern generation");
    require(item::detail::g_pending.sticker_state.colors[1] == skin.colors[1]
        && item::detail::g_pending.source_protobuf == pattern_protobuf,
        "Pattern availability must preserve selected colors and canonical item attributes");
    live_refresh_fixture live;
    const auto origin=std::chrono::steady_clock::time_point{std::chrono::seconds{1}};
    for(int ms=0;ms<2000;ms+=8) live.tick(true,&skin,origin+std::chrono::milliseconds{ms});
    require(live.applied==5, "Continuous live recoloring must leave gaps for preview composition");
    live.tick(true,&skin,origin+std::chrono::milliseconds{2000});
    require(live.applied==6, "Final live color must be applied within the next refresh interval");
    live.tick(false,&skin,origin+std::chrono::milliseconds{2001});
    require(live.applied==7, "Item/attribute changes must bypass color throttling");
    live.m_life.dirty=true;
    live.tick(true,&skin,origin+std::chrono::milliseconds{2002});
    require(live.applied==8, "Respawn must bypass color throttling");
    live.m_life.dirty=false;skin.custom_colors=false;
    live.tick(true,&skin,origin+std::chrono::milliseconds{2003});
    require(live.applied==9, "Turning colors off must bypass color throttling");
    std::cout << "PASS: actual preview builder/queue, color-only changes, team changes, native IDs and color isolation\n";
}
