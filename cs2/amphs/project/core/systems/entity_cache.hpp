#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>

namespace systems::entity_cache {
// An index is a reusable slot, not an entity identity.
template<class Entry>
void publish(std::vector<Entry>& entries, const Entry& incoming, bool tracked=true)
{
    const auto it=std::find_if(entries.begin(),entries.end(),
        [&](const auto& e){return e.index==incoming.index;});
    if(it!=entries.end()) {
        if(tracked) *it=incoming;
        else { *it=entries.back(); entries.pop_back(); }
    }
    else if(tracked) entries.push_back(incoming);
}

template<class Entry>
void remove(std::vector<Entry>& entries, std::uintptr_t pointer, std::uint32_t handle)
{
    const auto index=static_cast<std::int16_t>(handle & 0x7fff);
    const auto it=std::find_if(entries.begin(),entries.end(),[&](const auto& e){
        return e.index==index && e.ptr==pointer && (!e.handle_known || e.handle==handle);
    });
    if(it!=entries.end()) { *it=entries.back(); entries.pop_back(); }
}
}
