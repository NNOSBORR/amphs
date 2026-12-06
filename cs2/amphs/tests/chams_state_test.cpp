#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <iostream>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace math {
struct vector3 {
    float x{}, y{}, z{};
    float distance(const vector3& other) const { return std::abs(x - other.x); }
};
}
namespace systems {
struct bones { struct data { math::vector3 position{}; }; };
struct local_state {
    bool is_alive{true};
    std::uintptr_t pawn{900}, controller{901};
    bool is_this_other_team(int team) const { return team == 3; }
};
struct { local_state state; local_state get() const { return state; } } g_local;
struct entities {
    enum class type { player };
    struct entry { std::uintptr_t ptr; };
    std::vector<entry> players;
    std::unordered_map<std::uint32_t, std::uintptr_t> pawns;
    auto get_by_type(type) const { return players; }
    std::uintptr_t lookup(std::uint32_t handle) const {
        const auto it = pawns.find(handle);
        return it == pawns.end() ? 0 : it->second;
    }
} g_entities;
}
namespace memory {
std::unordered_map<std::uintptr_t, std::vector<unsigned char>> values;
template<class T> void write(std::uintptr_t address, T value) {
    auto& bytes = values[address]; bytes.resize(sizeof(T));
    std::memcpy(bytes.data(), &value, sizeof(T));
}
template<class T> std::optional<T> safe_read(std::uintptr_t address) {
    const auto it = values.find(address);
    if (it == values.end() || it->second.size() != sizeof(T)) return std::nullopt;
    T result; std::memcpy(&result, it->second.data(), sizeof(T)); return result;
}
template<class T> T read(std::uintptr_t address) { return safe_read<T>(address).value(); }
}
std::uintptr_t schema(std::string_view name) {
    if (name.find("m_pGameSceneNode") != name.npos) return 0x10;
    if (name.find("m_bPawnIsAlive") != name.npos) return 0x20;
    if (name.find("m_hPawn") != name.npos) return 0x30;
    if (name.find("m_iTeamNum") != name.npos) return 0x40;
    if (name.find("m_iHealth") != name.npos) return 0x50;
    if (name.find("m_vecAbsOrigin") != name.npos) return 0x60;
    if (name.find("m_modelState") != name.npos) return 0x100;
    assert(false); return 0;
}
#define SCHEMA(type, member) schema(#member)
namespace addresses::globals { constexpr std::uintptr_t global_vars = 100; }
namespace settings {
template<class T> struct val { T value{}; };
struct enabled { bool value{true}; bool any() const { return value; } };
struct config {
    enabled onshot, backtrack;
    val<float> onshot_fade_time{1.0f};
    val<bool> backtrack_trail{true}, backtrack_trail_fade{true};
    val<int> backtrack_trail_count{6};
};
struct { struct { config m_chams; } m_player; } g_esp;
}
#include "chams_declarations.inc"
#include "chams_lifecycle.inc"

using chams = features::esp::player::chams;
std::uintptr_t next_object = 1;
std::unordered_set<std::uintptr_t> live_objects;
std::unordered_map<std::uintptr_t, float> pose_positions;
void chams::backtrack::object::create(std::uintptr_t target) {
    pawn = target; scene_object = next_object++; live_objects.insert(scene_object);
}
void chams::backtrack::object::destroy() {
    if (scene_object) { assert(live_objects.erase(scene_object) == 1); pose_positions.erase(scene_object); }
    scene_object = 0;
}
void chams::backtrack::object::setup_bones(systems::bones::data* bones, int count) const {
    assert(count > 0 && count <= 128); pose_positions[scene_object] = bones[0].position.x;
}

int main() {
    constexpr std::uintptr_t pawn = 0x1000, controller = 0x2000, node = 0x3000, buffer = 0x4000, globals = 0x5000;
    memory::write(addresses::globals::global_vars, globals);
    memory::write(globals + 0x30, 10.0f);
    memory::write(pawn + 0x10, node);
    memory::write(pawn + 0x40, 3);
    memory::write(pawn + 0x50, 100);
    memory::write(controller + 0x20, true);
    memory::write(controller + 0x30, std::uint32_t{1});
    memory::write(node + 0x60, math::vector3{100.0f});
    systems::g_entities.players = {{controller}};
    systems::g_entities.pawns[1] = pawn;
    auto& history = features::combat::g_shared.lc();
    auto populate = [&] {
        auto& records = history.m_records[pawn]; records.clear();
        for (int i = 0; i < 16; ++i) {
            auto& rec = records.emplace_back(); rec.was_valid = true; rec.bone_count = 128;
            rec.origin.x = float(90 - i); rec.bones[0].position.x = rec.origin.x;
        }
    };
    populate();
    const auto sampled = history.get_chams_records(pawn, 6);
    assert(sampled.size() == 6 && sampled.front().origin.x == 90 && sampled.back().origin.x == 75);
    assert(history.get_chams_records(pawn, 1).front().origin.x == 75);
    assert(history.get_chams_records(pawn, 999).size() == 16);
    history.m_records.clear();
    assert(sampled.front().bones[0].position.x == 90); // owned after history deletion

    populate();
    chams::backtrack bt;
    bt.update(); assert(bt.get_objects(pawn)->size() == 6 && live_objects.size() == 6);
    const auto reused = bt.get_objects(pawn)->front().scene_object;
    bt.update(); assert(bt.get_objects(pawn)->front().scene_object == reused);
    settings::g_esp.m_player.m_chams.backtrack_trail_count.value = 2;
    bt.update(); assert(bt.get_objects(pawn)->size() == 2 && live_objects.size() == 2);
    settings::g_esp.m_player.m_chams.backtrack_trail.value = false;
    bt.update(); assert(bt.get_objects(pawn)->size() == 1 && live_objects.size() == 1);
    assert(pose_positions[bt.get_objects(pawn)->front().scene_object] == 75);
    memory::write(controller + 0x20, false);
    bt.update(); assert(!bt.get_objects(pawn) && live_objects.empty());
    memory::write(controller + 0x20, true);
    bt.update(); bt.shutdown(); assert(live_objects.empty());

    // Hit arrives, then the death update erases history before frame stage.
    chams::onshot shot;
    shot.push(pawn); history.m_records.clear(); memory::write(pawn + 0x50, 0);
    shot.update(); assert(shot.has_active(pawn) && shot.get_alpha(pawn) == 1.0f);
    const auto frozen = shot.get_scene_object(pawn);
    assert(pose_positions[frozen] == 90);
    memory::write(globals + 0x30, 10.5f); shot.update();
    assert(shot.has_active(pawn) && std::abs(shot.get_alpha(pawn) - .5f) < .001f);
    // Missing history and skeleton must not erase an already active fade.
    shot.push(pawn); shot.update(); assert(shot.get_scene_object(pawn) == frozen);
    memory::write(globals + 0x30, 11.0f); shot.update(); assert(!shot.has_active(pawn));

    // A first, fatal hit after history was cleared can use the evaluated skeleton.
    memory::write(node + 0x180, buffer); memory::write(node + 0x18c, 128);
    for (int i = 0; i < 128; ++i)
        memory::write(buffer + i * sizeof(systems::bones::data), systems::bones::data{{42.0f}});
    shot.push(pawn); shot.update(); assert(shot.has_active(pawn));
    assert(pose_positions[shot.get_scene_object(pawn)] == 42);
    const auto refreshed = shot.get_scene_object(pawn);
    shot.push(pawn); shot.update(); assert(shot.get_scene_object(pawn) == refreshed);
    settings::g_esp.m_player.m_chams.onshot.value = false;
    shot.update(); assert(!shot.has_active(pawn) && live_objects.empty());
    settings::g_esp.m_player.m_chams.onshot.value = true;
    shot.push(pawn); shot.shutdown(); shot.update(); assert(live_objects.empty());
    memory::write(node + 0x18c, 4097);
    shot.push(pawn); shot.update(); assert(live_objects.empty());
    std::cout << "PASS: sampled history, owned poses, trail resize/reuse/death/shutdown, fatal hit, fade expiry, fallback, disable and bounds\n";
}
