#pragma once
#include <cstdint>
#include <type_traits>
#include <cstddef>

#pragma pack(push, 8)
namespace media {
    constexpr std::uint32_t protocol_version = 1;
    constexpr unsigned cover_size = 128;
    enum class command : std::uint32_t { none, previous, toggle, next };
    struct snapshot {
        std::int32_t error{};
        std::uint64_t updated{}, identity{}, art_revision{};
        bool available{}, playing{}, previous{}, toggle{}, next{}, has_art{};
        double position{}, duration{};
        char title[512]{}, artist[512]{}, source[256]{};
        std::uint8_t cover[cover_size * cover_size * 4]{};
    };
    // Shared only under the named mutex. The render thread never waits on it.
    struct shared_state {
        std::uint32_t version{protocol_version};
        std::uint64_t heartbeat{}, command_identity{};
        command pending{};
        char preferred_source[256]{};
        snapshot track{};
    };
    static_assert(std::is_trivially_copyable_v<shared_state>);
    static_assert(sizeof(snapshot)==66872 && offsetof(snapshot,cover)==1336);
    static_assert(sizeof(shared_state)==67160 && offsetof(shared_state,track)==288);
}
#pragma pack(pop)
