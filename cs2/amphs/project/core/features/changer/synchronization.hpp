#pragma once
#include <cstdint>
#include <core/settings.hpp>

namespace features::changer::synchronization {
    void tick(int stage);
    void level_shutdown();
    void shutdown();
    const char* status();
    bool participant(std::uint64_t steam_id);
    std::string agent_model(std::uint64_t steam_id, int team);
    // A copy keyed by account and definition; never borrow network-thread state.
    bool skin(std::uint32_t account, std::uint16_t def, settings::changer::applied_skin& out);
    // Hat/eyewear a synced peer published (sync_protocol.hpp has the definition).
    struct accessories;
    bool peer_accessories(std::uint64_t steam_id, accessories& out);
}
