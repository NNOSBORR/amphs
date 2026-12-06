#pragma once
#include <cstdint>

namespace features::changer::synchronization {
    // A separate synthetic namespace avoids sharing the local item's composite key.
    constexpr std::uint64_t item_id(std::uint32_t account, std::uint16_t def) {
        return 0xf001000000000000ull | (std::uint64_t{account} << 16) | def;
    }
    constexpr bool is_item(std::uint64_t id) {
        return (id >> 48) == 0xf001;
    }
}
