#include <algorithm>
#include <atomic>
#include <chrono>
#include <deque>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <array>
#include <cassert>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <tuple>
#include <type_traits>
#include <utility>
#include <core/features/changer/equipment_catalog.hpp>
#include <core/features/changer/inventory_item.hpp>
#include <core/features/changer/inventory_binding.hpp>
#include <core/features/changer/refresh_state.hpp>
namespace binding = features::changer::equipment::native;

#define IMAGE_DOS_SIGNATURE 0x5a4d
#define IMAGE_NT_SIGNATURE 0x4550
#define EXCEPTION_EXECUTE_HANDLER 1
namespace fixture {
constexpr std::uintptr_t base = 0x100000000, inventory = 0x200000000, shared = 0x200001000,
    types = 0x200002000, cache = 0x200003000, objects = 0x200004000,
    system = 0x200010000, schema = 0x200020000, attributes = 0x200030000;
std::map<std::uintptr_t, std::vector<unsigned char>> blocks;
int allocations{}, created{}, destroyed{}, equip_calls{}, notifications{}, equipped_team{}, equipped_slot{};
bool accept_add{true}, accept_equip{true}, equip_was_local{};
std::uint64_t equipped_id{};
std::map<int, std::uint32_t> applied_attributes;
bool equip_flag();
unsigned char* locate(std::uintptr_t at, std::size_t size) {
    auto i = blocks.upper_bound(at);
    if (i == blocks.begin()) return nullptr;
    --i;
    if (at - i->first > i->second.size() || size > i->second.size() - (at - i->first)) return nullptr;
    return i->second.data() + at - i->first;
}
template<class T> void put(std::uintptr_t at, T value) {
    auto* p = locate(at, sizeof(T)); assert(p); std::memcpy(p, &value, sizeof(T));
}
template<class T> T get(std::uintptr_t at) {
    T v{}; auto* p = locate(at, sizeof(T)); assert(p); std::memcpy(&v, p, sizeof(T)); return v;
}
template<class T> std::uintptr_t argument(T v) {
    if constexpr (std::is_pointer_v<T>) return reinterpret_cast<std::uintptr_t>(v);
    else return static_cast<std::uintptr_t>(v);
}
std::uintptr_t call(std::uintptr_t fn, std::span<const std::uintptr_t> args) {
    if (fn == 1) return system;
    if (fn == base + binding::create_item) {
        ++allocations;
        const auto obj = std::uintptr_t{0x300000000} + allocations * 0x1000;
        blocks[obj].resize(0x100);
        put(obj, base + binding::item_vtable);
        return obj;
    }
    assert(fn == base + binding::set_attribute && args.size() == 3);
    applied_attributes[static_cast<int>((args[1] - attributes - 0x4000) / 0x10)] =
        *reinterpret_cast<const std::uint32_t*>(args[2]);
    return 0;
}
std::uintptr_t virtual_call(std::uintptr_t instance, std::size_t index, std::span<const std::uintptr_t> args) {
    if (instance == base + binding::manager_rva) {
        if (index == 72) return inventory;
        assert(index == 69 && args.size() == 3);
        equip_was_local = equip_flag();
        equipped_team = static_cast<int>(args[0]); equipped_slot = static_cast<int>(args[1]);
        ++equip_calls; equipped_id = args[2]; return accept_equip;
    }
    if (instance == cache) {
        assert(index == 1 && args.size() == 1);
        if (!accept_add) return false;
        const int count = get<int>(cache + 8);
        put(objects + count * 8, args[0]); put(cache + 8, count + 1); ++created; return true;
    }
    if (instance == inventory) {
        assert(index == 0 && args.size() == 3 && args[2] == 4);
        ++notifications; return 0;
    }
    assert(index == 0 && args.size() == 1 && args[0] == 1); ++destroyed; return 0;
}
}
namespace memory {
template<class T> std::optional<T> safe_read(std::uintptr_t at) {
    const auto* p = fixture::locate(at, sizeof(T));
    if (!p) return {};
    T value{}; std::memcpy(&value, p, sizeof(T)); return value;
}
template<class T> bool safe_write(std::uintptr_t at, T value) {
    if (!fixture::locate(at, sizeof(T))) return false;
    fixture::put(at, value); return true;
}
std::uintptr_t get_module_base(std::string_view) { return fixture::base; }
template<class T, class... Args> T call(std::uintptr_t fn, Args... args) {
    const std::array<std::uintptr_t, sizeof...(Args)> values{fixture::argument(args)...};
    const auto result = fixture::call(fn, values);
    if constexpr (!std::is_void_v<T>) return static_cast<T>(result);
}
template<class T, class... Args> T call_vfunc(std::uintptr_t instance, std::size_t index, Args... args) {
    const std::array<std::uintptr_t, sizeof...(Args)> values{fixture::argument(args)...};
    const auto result = fixture::virtual_call(instance, index, values);
    if constexpr (!std::is_void_v<T>) return static_cast<T>(result);
}
}
namespace addresses::globals { constexpr std::uintptr_t item_system = 1; }
namespace logging::console { template<class... Args> void print(Args&&...) {} }
namespace features::changer {
struct fake_econ {
    struct def { int loadout_slot{54}; } definition;
    std::vector<equipment::entry> entries;
    const auto& equipment_items() const { return entries; }
    const def* find_def(std::int16_t) const { return &definition; }
} g_econ_item_system;
namespace loadout { void touch() {} }
}
namespace fixture { int popups{}; }
namespace features::changer::equipment {
void reset_skin_registry() {}
void popup(std::string_view, std::string_view) { ++fixture::popups; }
}
#include "equipment_impl.inc"
bool fixture::equip_flag() { return features::changer::equipment::equipping_locally(); }

int main(int argc, char** argv) {
    using namespace features::changer;
    using namespace fixture;
    assert(equipment::parse_catalog("\"items_game\" { \"items\" {").empty());
    const auto parsed = equipment::parse_catalog(R"KV("items_game" {
        "prefabs" { "coin" {"flexible_loadout_slot" "flair0"} "child" {"prefab" "coin"} }
        "items" {"874" {"prefab" "child" "image_inventory" "econ/a" "name" "Coin"}
            "1314" {"flexible_loadout_slot" "musickit"} "1349" {"flexible_loadout_slot" "spray0"}}
        "music_definitions" {"3" {"name" "Old" "image_inventory" "econ/old"}}
        "music_definitions" {"3" {"name" "New" "image_inventory" "econ/new"}}
        "sticker_kits" {"9" {"item_name" "#SprayKit_test" "sticker_material" "test/a"}
            "10" {"item_name" "#StickerKit_test" "sticker_material" "test/b"}}
    })KV");
    assert(parsed.size() == 3);
    assert(std::count_if(parsed.begin(), parsed.end(), [](const auto& e) {return e.name == "New";}) == 1);
    assert(std::count_if(parsed.begin(), parsed.end(), [](const auto& e) {return e.type == equipment::category::graffiti;}) == 1);
    if (argc > 1) {
        std::ifstream file(argv[1], std::ios::binary); assert(file);
        const std::string text{std::istreambuf_iterator<char>(file), {}};
        const auto catalog = equipment::parse_catalog(text);
        for (const auto kind : {equipment::category::music, equipment::category::medal, equipment::category::graffiti}) {
            const auto n = std::count_if(catalog.begin(), catalog.end(), [&](const auto& e) {return e.type == kind;});
            std::cout << "category " << static_cast<int>(kind) << ": " << n << '\n'; assert(n > 50);
        }
    }
    blocks[base].resize(binding::client_size);
    for (const auto p : {inventory, shared, types, cache, objects, fixture::system, schema}) blocks[p].resize(0x1000);
    blocks[attributes].resize(0x10000);
    put<std::uint16_t>(base, IMAGE_DOS_SIGNATURE); put<std::uint32_t>(base + 0x3c, 0x100);
    put<std::uint32_t>(base + 0x100, IMAGE_NT_SIGNATURE);
    put<std::uint32_t>(base + 0x108, binding::client_timestamp); put<std::uint32_t>(base + 0x150, binding::client_size);
    put(base + binding::manager_vtable + 69 * 8, base + binding::equip_item); put(base + binding::manager_vtable + 72 * 8, base + binding::local_inventory);
    put(base + binding::item_vtable + 8, base + binding::item_type); put(base + binding::cache_vtable + 8, base + binding::cache_add);
    put(base + binding::create_item, std::array<std::uint8_t,9>{0x48,0x83,0xec,0x28,0xb9,0x48,0,0,0});
    put(base + binding::set_attribute, std::array<std::uint8_t,10>{0x48,0x89,0x6c,0x24,0x20,0x57,0x41,0x56,0x41,0x57});
    put(base + binding::manager_rva, base + binding::manager_vtable); put(inventory, base + binding::inventory_vtable);
    // Use the current binding for the simulated image, but execute the actual
    // guard and prove a matching PE header cannot hide bad code/vtables.
    assert(binding::verified_client() == base);
    put<std::uintptr_t>(base + binding::manager_vtable + 69 * 8, 0);
    assert(binding::verified_client() == 0);
    put(base + binding::manager_vtable + 69 * 8, base + binding::equip_item);
    put<std::uint8_t>(base + binding::create_item, 0);
    assert(binding::verified_client() == 0);
    put<std::uint8_t>(base + binding::create_item, 0x48);
    assert(binding::verified_client() == base);
    put<std::uint64_t>(inventory + 0x10, 76561198000000000ull); put<std::uint32_t>(inventory + 0x18, 1);
    put(inventory + 0x68, shared); put<int>(shared + 0x10, 1); put(shared + 0x18, types);
    put(types, cache); put(cache, base + binding::cache_vtable); put<int>(cache + 0x78, 1); put(cache + 0x10, objects);
    put(fixture::system + 8, schema); put<int>(schema + 0x150, 300); put(schema + 0x158, attributes);
    for (int id : {113, 166, 232, 233}) put(attributes + id * 8, attributes + 0x4000 + id * 0x10);
    g_econ_item_system.entries = parsed;
    const auto music = *std::find_if(parsed.begin(), parsed.end(), [](const auto& e) {return e.type == equipment::category::music;});
    assert(equipment::request(music)); assert(!equipment::request(music)); equipment::tick();
    assert(created == 1 && notifications == 1 && equip_calls == 1 && allocations == 1);
    assert(applied_attributes.at(166) == 3);
    const auto first_id = equipped_id;
    for (int frame = 0; frame < 1000; ++frame) equipment::tick();
    assert(equip_calls == 1); // No automatic reapplication or bouncing attachments.
    assert(equipment::request(music)); equipment::tick();
    assert(created == 1 && equipped_id == first_id && allocations == 1);
    const auto spray = *std::find_if(parsed.begin(), parsed.end(), [](const auto& e) {return e.type == equipment::category::graffiti;});
    assert(equipment::request(spray)); equipment::tick();
    assert(applied_attributes.at(113) == 9 && applied_attributes.at(232) == 50 && applied_attributes.at(233) == 1);
    assert(created == 2 && equipped_id != first_id);
    put<std::uint32_t>(base + 0x108, 0); assert(equipment::request(music)); equipment::tick();
    assert(created == 2 && equip_calls == 3 && equipment::status().find("compatibility") != std::string::npos);
    put<std::uint32_t>(base + 0x108, binding::client_timestamp);
    const auto medal = *std::find_if(parsed.begin(), parsed.end(), [](const auto& e) {return e.type == equipment::category::medal;});
    accept_add = false; assert(equipment::request(medal)); equipment::tick(); assert(destroyed == 1 && created == 2);
    accept_add = true; accept_equip = false; assert(equipment::request(medal)); equipment::tick(); assert(created == 3);
    accept_equip = true; assert(equipment::request(medal)); equipment::tick(); assert(created == 3 && destroyed == 1);
    auto invalid = medal; invalid.def = 999; assert(!equipment::request(invalid));
    // The skin path shares the actual native allocator/cache/equip implementation.
    put<int>(schema + 0x150, 500);
    for (int id : {6,7,8,80,81,299,300,301,302,306}) put(attributes + id * 8, attributes + 0x4000 + id * 0x10);
    equipment::local_item weapon;
    weapon.skin = true; weapon.item.def = 61; weapon.item.rarity = 5;
    weapon.team = 3; weapon.slot = 2; weapon.fingerprint = "skin:61:paint1144:charm12";
    weapon.attributes = {{6,0x448f0000u},{8,0x3c23d70au},{299,12},{300,0x40000000u},{306,456}};
    std::uint64_t registered{};
    int commits{};
    weapon.on_equipped = [&]{++commits;};
    weapon.on_added = [&](std::uint64_t id){registered=id;};
    assert(equipment::submit_skin(weapon)); assert(!equipment::submit_skin(weapon));
    equipment::tick();
    assert(created == 4 && equipped_team == 3 && equipped_slot == 2 && registered == equipped_id);
    assert(applied_attributes.at(6) == 0x448f0000u && applied_attributes.at(299) == 12 && applied_attributes.at(306) == 456);
    assert(commits==1);
    const auto ct_id = equipped_id;
    weapon.team = 2; weapon.slot = 5;
    assert(equipment::submit_skin(weapon)); equipment::tick();
    assert(created == 4 && equipped_id == ct_id && equipped_team == 2 && equipped_slot == 5);
    weapon.fingerprint += ":other-paint";
    assert(equipment::submit_skin(weapon)); equipment::tick();
    assert(created == 5 && equipped_id != ct_id);
    const auto before_idle = equip_calls;
    for (int frame=0; frame<1000; ++frame) equipment::tick();
    assert(equip_calls == before_idle);
    weapon.team = 0; assert(!equipment::submit_skin(weapon));
    weapon.team = 3; weapon.slot = 57; assert(!equipment::submit_skin(weapon));
    weapon.slot = 2; weapon.attributes = {{9999,1}}; weapon.fingerprint += ":bad-attribute";
    assert(equipment::submit_skin(weapon)); equipment::tick();
    assert(created == 5 && equipment::failed() && commits==3);
    weapon.attributes={{306,456}}; weapon.fingerprint += ":equip-rejection";
    accept_equip=false;
    assert(equipment::submit_skin(weapon)); equipment::tick();
    assert(equipment::failed() && commits==3); // No live application before successful native equip.
    accept_equip=true;
    assert(equipment::submit_skin(weapon)); equipment::tick();
    assert(commits==4);
    // Ours equips are flagged so the native equip detour never treats them as a user choice.
    assert(equip_was_local && !equipment::equipping_locally());
    // User adds are marked "New"; restorations are not.
    auto fresh = equipment::take_fresh();
    assert(!fresh.empty() && equipment::take_fresh().empty());
    // GC reload: the cache loses every local object. The probe notices, bumps the
    // generation, and a restoration recreates the item with a NEVER reused id.
    const auto generation = equipment::inventory_generation();
    const auto highest_before = equipped_id;
    put<int>(cache + 8, 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    equipment::tick();
    assert(equipment::inventory_generation() > generation);
    equipment::local_item restored = weapon;
    restored.fingerprint = "skin:61:restored"; restored.attributes = {{306,456}};
    std::uint64_t restored_id{};
    int restored_commits{};
    restored.on_added = [&](std::uint64_t id){restored_id=id;};
    restored.on_equipped = [&]{++restored_commits;};
    assert(equipment::submit_restore({restored}));
    assert(equipment::restores_pending() == 1);
    equipment::tick();
    assert(restored_id > highest_before && equipped_id == restored_id && restored_commits == 1);
    assert(equipment::take_fresh().empty());
    // Add-only restoration (collection item that was not equipped): no equip call.
    auto add_only = restored; add_only.fingerprint = "skin:61:add-only"; add_only.equip = false; add_only.slot = -1;
    const auto calls_before = equip_calls;
    assert(equipment::submit_restore({add_only})); equipment::tick();
    assert(equip_calls == calls_before && equipment::restores_pending() == 0);
    // A user request always runs before queued restorations.
    assert(equipment::submit_restore({restored, add_only}));
    auto urgent = weapon; urgent.fingerprint = "skin:61:urgent"; urgent.attributes = {{306,456}};
    assert(equipment::submit_skin(urgent)); equipment::tick();
    assert(equipment::restores_pending() == 2 && equipment::status().starts_with("Added and equipped"));
    for (int frame = 0; frame < 4; ++frame) equipment::tick();
    assert(equipment::restores_pending() == 0);
    assert(equipment::item_definition(0xf000000000000000ull | 7) == 7);
    // Game inventory never delivered by the GC (no owner): the request waits in
    // the queue with one native notice instead of dying with "Try again".
    const std::uint64_t account = 76561198000000000ull;
    put<std::uint64_t>(inventory + 0x10, 0);
    auto offline = weapon; offline.fingerprint = "skin:61:offline"; offline.attributes = {{306,456}};
    const auto created_before = created; const auto popups_before = popups;
    assert(equipment::submit_skin(offline)); equipment::tick();
    assert(created == created_before && !equipment::idle() && popups == popups_before + 1);
    assert(equipment::status().starts_with("Waiting for the CS2 inventory"));
    for (int frame = 0; frame < 50; ++frame) equipment::tick(); // inside the 1 s hold
    assert(created == created_before && !equipment::idle() && popups == popups_before + 1);
    // A new request replaces the waiting one and runs at once.
    auto replacement = offline; replacement.fingerprint = "skin:61:offline-replacement";
    put<std::uint64_t>(inventory + 0x10, account);
    assert(equipment::submit_skin(replacement)); equipment::tick();
    assert(created == created_before + 1 && equipment::idle() && equipment::status().starts_with("Added and equipped"));
    // A waiting request is applied by itself once the inventory arrives.
    put<std::uint64_t>(inventory + 0x10, 0);
    auto delayed = offline; delayed.fingerprint = "skin:61:offline-delayed";
    assert(equipment::submit_skin(delayed)); equipment::tick();
    assert(!equipment::idle() && popups == popups_before + 1); // notice is rate limited
    put<std::uint64_t>(inventory + 0x10, account);
    equipment::tick(); assert(created == created_before + 1 && !equipment::idle());
    std::this_thread::sleep_for(std::chrono::milliseconds(1100)); equipment::tick();
    assert(created == created_before + 2 && equipment::idle() && equipment::status().starts_with("Added and equipped"));
    std::cout << "PASS: schema catalog, native queue, ownership, deduplication, attributes, version guard, equip retry and offline inventory queue\n";
}
