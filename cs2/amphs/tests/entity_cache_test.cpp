#include "../project/core/systems/entity_cache.hpp"
#include <cassert>
#include <iostream>

struct Entry {
    std::uintptr_t ptr{};
    unsigned schema_hash{};
    std::int16_t index{};
    unsigned type{};
    std::uint32_t handle{};
    bool handle_known{true};
};
int main()
{
    using namespace systems::entity_cache;
    std::vector<Entry> entries;
    Entry first{0x10000,1,42,1,(1u<<15)|42u,true};
    publish(entries,first);
    publish(entries,first);
    assert(entries.size()==1);
    // A replacement arriving before the old remove must become visible.
    Entry second{0x20000,2,42,1,(2u<<15)|42u,true};
    publish(entries,second);
    assert(entries.size()==1 && entries[0].ptr==second.ptr);
    remove(entries,first.ptr,first.handle);
    assert(entries.size()==1 && entries[0].ptr==second.ptr);
    // Allocator can reuse both address and slot. Serial still distinguishes it.
    Entry third=second;third.handle=(3u<<15)|42u;
    publish(entries,third);
    remove(entries,second.ptr,second.handle);
    assert(entries.size()==1 && entries[0].handle==third.handle);
    // Repeated pickup/drop with both event orders, retaining another entity.
    publish(entries,Entry{0x30000,3,77,1,(1u<<15)|77u,true});
    for(unsigned serial=4;serial<104;++serial) {
        const auto old=entries[0];
        Entry next{serial%2?0x20000u:0x40000u,1,42,1,(serial<<15)|42u,true};
        if(serial%2) {
            remove(entries,old.ptr,old.handle);
            publish(entries,next);
        } else {
            publish(entries,next);
            remove(entries,old.ptr,old.handle);
        }
        const auto found=std::find_if(entries.begin(),entries.end(),[](auto e){return e.index==42;});
        assert(entries.size()==2 && found!=entries.end() && found->handle==next.handle);
        // Keep the fixture's old-reference selection stable after swap erase.
        if(entries[0].index!=42) std::swap(entries[0],entries[1]);
    }
    Entry untracked{0x50000,0,42,0,(105u<<15)|42u,true};
    publish(entries,untracked,false);
    assert(entries.size()==1 && entries[0].index==77);
    // Startup enumeration only knows an index, so accept its actual removal.
    Entry snapshot{0x60000,1,100,1,100,false};
    publish(entries,snapshot);
    remove(entries,snapshot.ptr,(17u<<15)|100u);
    assert(entries.size()==1 && entries[0].index==77);
    remove(entries,0x99999,(1u<<15)|77u); // Wrong pointer cannot remove a live entry.
    assert(entries.size()==1);
    std::cout<<"PASS: duplicate add, slot reuse, late remove, same-address serial reuse, 100 pickup/drop cycles, snapshot removal\n";
}
