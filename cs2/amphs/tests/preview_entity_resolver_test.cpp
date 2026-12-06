#include <cstdint>
#include <cstddef>
#include <optional>
#include <unordered_map>
#include <iostream>
#include <cstdlib>
namespace memory {
std::unordered_map<std::uintptr_t,std::uint64_t> cells;
template<class T> std::optional<T> safe_read(std::uintptr_t address) {
    const auto found=cells.find(address);
    if(found==cells.end()) return std::nullopt;
    return static_cast<T>(found->second);
}
}
namespace systems {
struct entity_fixture {
    std::unordered_map<std::uint32_t,std::uintptr_t> by_handle;
    std::uintptr_t lookup(std::uint32_t handle) const {
        const auto found=by_handle.find(handle);
        return found==by_handle.end()?0:found->second;
    }
} g_entities;
}
namespace preview {enum class presentation {weapon,player};}
#include "preview_entity_resolver_under_test.inc"
void require(bool okay,const char* message) {if(!okay){std::cerr<<message<<'\n';std::exit(1);}}
int main() {
    constexpr std::uintptr_t panel=0x100000, entity=0x200000, identity=0x300000, entries=0x400000;
    constexpr std::uint32_t handle=0x18027;
    systems::g_entities.by_handle[handle]=entity;
    memory::cells[entity+0x10]=identity;
    memory::cells[identity+0x10]=handle;
    // Verified installed ITEM layout: 8D0 is CUtlString, 8F8 is direct EHANDLE.
    // A populated path field must never be interpreted as the entity handle.
    memory::cells[panel+0x8D0]=0xABCDEF00;
    memory::cells[panel+0x8F8]=handle;
    auto* pointer=reinterpret_cast<void*>(panel);
    require(custom_panel_entity(pointer,preview::presentation::weapon)==entity,
        "REGRESSION: item panel+8F8 must resolve with non-handle CUtlString at+8D0");
    require(resolve_preview_entity_from_panel(pointer)==entity,"Sticker/composite resolver must use item layout too");
    memory::cells[identity+0x10]=handle+0x8000;
    require(custom_panel_entity(pointer,preview::presentation::weapon)==0,"Reused slot with wrong serial must be rejected");
    memory::cells[identity+0x10]=handle;
    for(auto invalid:{0xFFFFFFFFu,0xFFFFFFFEu}) {
        memory::cells[panel+0x8F8]=invalid;
        require(custom_panel_entity(pointer,preview::presentation::weapon)==0,"Invalid item handle must be rejected");
    }
    memory::cells.erase(panel+0x8F8);
    require(custom_panel_entity(pointer,preview::presentation::weapon)==0,"Missing item handle must be rejected");
    require(custom_panel_entity(nullptr,preview::presentation::weapon)==0,"Null panel must be rejected");
    // PLAYER retains its separate active-index + render-entry-array layout.
    memory::cells[panel+0x8EC]=2;
    memory::cells[panel+0x8F8]=entries;
    memory::cells[entries+2*0xA0]=handle;
    require(custom_panel_entity(pointer,preview::presentation::player)==entity,"Player array layout must remain intact");
    memory::cells[panel+0x8EC]=64;
    require(custom_panel_entity(pointer,preview::presentation::player)==0,"Out-of-range player index must be rejected");
    std::cout<<"PASS: actual ITEM resolver direct8F8, string-field decoy, serial/invalid checks, separate PLAYER array\n";
}
