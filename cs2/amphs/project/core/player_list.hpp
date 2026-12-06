#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace player_list {
// Only public individual Steam accounts may become persistent identities/URLs.
inline bool valid_id(std::uint64_t id) {
    return (id >> 32) == 0x01100001 && static_cast<std::uint32_t>(id) != 0;
}
inline std::string profile_url(std::uint64_t id, bool csrep) {
    return valid_id(id) ? std::string(csrep ? "https://csrep.gg/player/" :
        "https://steamcommunity.com/profiles/") + std::to_string(id) : std::string{};
}
inline std::string steam3(std::uint64_t id) {
    return valid_id(id) ? "[U:1:" + std::to_string(static_cast<std::uint32_t>(id)) + "]" : "unavailable";
}
struct preferences {
    bool whitelist{}, cheater{}, disable_visuals{};
    std::string alias;
    std::uint32_t color{0xff9bdd87}; // RGBA bytes, whitelist name color
    bool empty() const { return !whitelist && !cheater && !disable_visuals && alias.empty() && color==0xff9bdd87; }
};
struct entry {
    std::uint64_t id{}, key{};
    std::string name;
    int team{}, ping{-1};
    bool local{}, enemy{}, alive{};
    int premier_rating{-1}; // -1 unavailable, 0 unranked; only rank type 11
};
preferences get(std::uint64_t id);
bool set(std::uint64_t id, preferences value);
bool reset_all();
std::string storage_status();
std::vector<entry> snapshot();
void update(); // game thread: no entity pointers are published to the menu
void clear();
bool ignored_controller(std::uintptr_t controller);
bool hidden_controller(std::uintptr_t controller);
bool hidden_pawn(std::uintptr_t pawn);
}
