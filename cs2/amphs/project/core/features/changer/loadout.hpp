#pragma once

#include <array>
#include <charconv>
#include <atomic>
#include <chrono>
#include <mutex>
#include <core/settings.hpp>

namespace features::changer::loadout {
    // Order mirrors the game's loadout: 5 pistols, 5 mid-tier, 5 rifles, side rail.
    inline constexpr std::array<const char*, 23> slots{
        "secondary0", "secondary1", "secondary2", "secondary3", "secondary4",
        "smg0", "smg1", "smg2", "smg3", "smg4",
        "rifle0", "rifle1", "rifle2", "rifle3", "rifle4",
        "customplayer", "clothing_hands", "melee", "equipment2", "c4", "musickit", "flair0", "spray0"
    };
    struct equipped_item {
        std::uint64_t id{};
        std::int16_t def{};
        std::string image{};
        settings::changer::applied_skin skin{};
        bool operator==(const equipped_item&) const = default;
    };
    struct snapshot {
        std::array<std::array<equipped_item, slots.size()>, 2> teams{}; // CT, T
        std::uint64_t revision{};
        bool valid{};
        const auto& for_team(int team) const { return teams[team == 2 ? 1 : 0]; }
        const equipped_item* find(int team, std::int16_t def) const {
            for (const auto& item : for_team(team)) if (item.def == def && item.id) return &item;
            return nullptr;
        }
    };
    inline std::mutex mutex;
    inline snapshot published;
    inline std::chrono::steady_clock::time_point received;
    inline std::atomic<std::chrono::steady_clock::rep> requested{};
    inline void touch() { requested.store(std::chrono::steady_clock::now().time_since_epoch().count()); }
    inline bool wanted() {
        const auto time = std::chrono::steady_clock::time_point{std::chrono::steady_clock::duration{requested.load()}};
        return std::chrono::steady_clock::now() - time < std::chrono::seconds{2};
    }
    inline snapshot get() {
        std::lock_guard lock{mutex};
        auto result = published;
        result.valid = result.valid && std::chrono::steady_clock::now() - received < std::chrono::seconds{3};
        return result;
    }
    inline void clear() { std::lock_guard lock{mutex}; published = {}; received = {}; }

    // All-or-nothing publication: an unavailable API must never look like an unequip.
    // Sem excecao (DLL manual-mapped: throw nao acha catch): tipo errado = rejeita.
    inline bool ingest(std::string_view payload) {
        if (payload.size() > 65536) return false;
        using codec = settings::changer::skin_map_field;
        const auto j = nlohmann::json::parse(payload, nullptr, false);
        if (j.is_discarded() || !j.is_array() || j.size() != 2) return false;
        snapshot next;
        for (std::size_t t = 0; t < 2; ++t) {
            if (!j[t].is_array() || j[t].size() != slots.size()) return false;
            for (std::size_t s = 0; s < slots.size(); ++s) {
                const auto& row = j[t][s];
                auto& item = next.teams[t][s];
                if (!row.is_object()) return false;
                const auto id_field = row.find("id");
                if (id_field == row.end() || !id_field->is_string()) return false;
                const auto& id = id_field->get_ref<const std::string&>();
                if (id.empty() || id.size() > 20) return false;
                const auto [end, error] = std::from_chars(id.data(), id.data() + id.size(), item.id);
                if (error != std::errc{} || end != id.data() + id.size()) return false;
                const int def = codec::field(row, "def", -1);
                if (def < 0 || def > 32767 || (item.id && !def)) return false;
                item.def = static_cast<std::int16_t>(def);
                if (const auto image = row.find("image"); image != row.end() && image->is_string())
                    item.image = image->get<std::string>();
                constexpr std::string_view image_prefix = "file://{images}/";
                if (item.image.starts_with(image_prefix)) item.image.erase(0, image_prefix.size());
                if (item.image.ends_with(".png")) item.image.resize(item.image.size()-4);
                if (item.image.size() > 512 || !item.image.starts_with("econ/") ||
                    item.image.find("..") != std::string::npos || item.image.find(':') != std::string::npos)
                    item.image.clear();
                item.skin.paint_kit_id = std::clamp(codec::field(row, "paint", 0), 0, 1000000);
                item.skin.seed = std::clamp(codec::field(row, "seed", 0), 0, 1000);
                item.skin.wear = std::clamp(codec::field(row, "wear", .01f), 0.0f, 1.0f);
                item.skin.stattrak = codec::field(row, "stattrak", false);
                // Reuse the config's cosmetic decoder, preserving native stickers/charms
                // when the user starts an override from an equipped item.
                nlohmann::json cosmetic = nlohmann::json::object();
                if (const auto st = row.find("st"); st != row.end() && st->is_array()) cosmetic["st"] = *st;
                if (const auto kc = row.find("kc"); kc != row.end() && kc->is_object()) cosmetic["kc"] = *kc;
                settings::changer::applied_skin cosmetics;
                if (codec::read_skin(cosmetic, cosmetics)) {
                    item.skin.stickers = cosmetics.stickers;
                    item.skin.keychain = cosmetics.keychain;
                }
            }
        }
        std::lock_guard lock{mutex};
        next.revision = published.revision + (!published.valid || published.teams != next.teams ? 1 : 0);
        next.valid = true;
        published = std::move(next);
        received = std::chrono::steady_clock::now();
        return true;
    }
}
