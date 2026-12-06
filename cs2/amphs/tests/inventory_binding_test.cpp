#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>
#include <core/features/changer/inventory_binding.hpp>
#define IMAGE_DOS_SIGNATURE 0x5a4d
#define IMAGE_NT_SIGNATURE 0x4550
namespace fixture {
constexpr std::uintptr_t base=0x180000000;
std::vector<std::uint8_t> image;
std::uintptr_t caller{};
int originals{}, creates{}, enables{};
bool allow_create=true;
void* return_address() { return reinterpret_cast<void*>(caller); }
}
namespace memory {
std::uintptr_t get_module_base(const char*) { return fixture::base; }
template<class T> std::optional<T> safe_read(std::uintptr_t p) {
    if(p<fixture::base || p-fixture::base>fixture::image.size() ||
       sizeof(T)>fixture::image.size()-(p-fixture::base)) return {};
    T value; std::memcpy(&value, fixture::image.data()+p-fixture::base, sizeof value);return value;
}
}
namespace settings::changer { struct applied_skin {}; }
namespace logging::console { template<class... A> void print(A&&...) {} }
namespace hooking {
struct jmp {
    bool enabled{};
    bool create(void* target, void*) {
        assert(reinterpret_cast<std::uintptr_t>(target)==fixture::base+features::changer::equipment::native::unlock_target);
        ++fixture::creates;return fixture::allow_create;
    }
    void enable() {enabled=true;++fixture::enables;}
    bool is_enabled() const {return enabled;}
    template<class T> T call(void*) {++fixture::originals;return false;}
};
}
#include "inventory_binding_under_test.inc"

int main() {
    using namespace fixture;
    using namespace features::changer::equipment;
    std::ifstream file("inventory_client_image.bin",std::ios::binary);assert(file);
    image.assign(std::istreambuf_iterator<char>(file),{});
    assert(native::verified_client()==base && native::verified_unlock(base));
    assert(!native::verified_unlock(0));
    // Independently changing header, each vtable binding, or either native
    // entry point must reject the image BEFORE allocation/equip or hooking.
    const auto pe=memory::safe_read<std::uint32_t>(base+0x3c).value();
    for(auto rva:std::array<std::uintptr_t,9>{0,pe,pe+8,pe+24+56,
        native::manager_vtable+69*8,native::manager_vtable+72*8,
        native::item_vtable+8,native::cache_vtable+8,native::create_item}) {
        image[rva]^=1; assert(native::verified_client()==0); image[rva]^=1;
    }
    image[native::set_attribute]^=1;assert(!native::verified_client());image[native::set_attribute]^=1;
    // A lookalike call site is insufficient: opcode AND actual rel32 target,
    // following branch AND target prologue must all match.
    for(auto rva:{native::unlock_return-5,native::unlock_return-4,
                  native::unlock_return,native::unlock_target}) {
        image[rva]^=1;
        assert(!native::verified_unlock(base));
        unlock_attempted=false;install_unlock();assert(creates==0 && enables==0);
        image[rva]^=1;
    }
    unlock_attempted=false;install_unlock();assert(creates==1 && enables==1);
    install_unlock();assert(creates==1); // idempotent
    caller=base+native::unlock_return;
    assert(allow_loadout(nullptr) && originals==0);
    caller+=1;
    assert(!allow_loadout(nullptr) && originals==1); // all other consumers keep native result
    std::cout<<"PASS: installed PE bindings, rejected drift, scoped match unlock and idempotent installation\n";
}
