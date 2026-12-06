#pragma once
#include <cstdint>

namespace features::preview::item {
    constexpr std::uint64_t first_slot = 0x7fff7fff7fff7fffull;
    constexpr std::uint64_t second_slot = 0x7fff7fff7fff7ffeull;
    // The factory returns a Panorama lookup token separately from the view.
    // Its native Init leaves m_iItemID/High/Low at zero. Material builders read
    // the view's ID, so publish the SAME temporary identity before scene handoff.
    // Read/write adapters keep the transaction testable without touching the game.
    template<class Read64, class Read32, class Write64, class Write32>
    bool bind_identity(std::uint64_t id, Read64 read_id, Read32 read_part, Write64 write_id, Write32 write_part) {
        if(id != first_slot && id != second_slot)return false;
        const auto old_id=read_id();const auto high=read_part(true),low=read_part(false);
        if(!old_id || !high || !low)return false;
        if(*old_id && *old_id!=id)return false; // never re-identify inventory objects
        if(!write_id(id))return false;
        if(write_part(true,static_cast<std::uint32_t>(id>>32)) && write_part(false,static_cast<std::uint32_t>(id)))return true;
        write_id(*old_id);write_part(true,*high);write_part(false,*low);
        return false;
    }
}
