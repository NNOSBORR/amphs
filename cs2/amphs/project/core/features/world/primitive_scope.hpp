#pragma once
#include <cstdint>
#include <vector>
#include <utilities/tls.hpp>

namespace features::world {
    // Primitive arrays are borrowed for a synchronous descriptor draw. Do not
    // leave our replacement material in the engine array for another pass to
    // classify, or retain its address across frames/map teardown.
    struct primitive_original {
        std::uintptr_t address{}, material{}, material_copy{};
        std::uint32_t color{};
    };
    inline utilities::tls_var<std::vector<primitive_original>> primitive_restore_pool;

    class primitive_scope {
    public:
        primitive_scope(std::uintptr_t batch, int count, bool enabled) {
            if (!enabled || !batch || count <= 0 || count > (1 << 20)) return;
            saved.swap(primitive_restore_pool.get());
            saved.clear();
            saved.reserve(static_cast<std::size_t>(count));
            for (int i=0; i<count; ++i) {
                const auto address=batch+static_cast<std::size_t>(i)*0x70;
                const auto material=memory::safe_read<std::uintptr_t>(address+0x20);
                const auto material_copy=memory::safe_read<std::uintptr_t>(address+0x28);
                const auto color=memory::safe_read<std::uint32_t>(address+0x50);
                if (!material || !material_copy || !color) return;
                saved.push_back({address,*material,*material_copy,*color});
            }
            valid=true;
        }
        primitive_scope(const primitive_scope&)=delete;
        primitive_scope& operator=(const primitive_scope&)=delete;
        ~primitive_scope() {
            if (valid) for (const auto& entry:saved) {
                (void)memory::safe_write(entry.address+0x20,entry.material);
                (void)memory::safe_write(entry.address+0x28,entry.material_copy);
                (void)memory::safe_write(entry.address+0x50,entry.color);
            }
            if (!saved.empty() || saved.capacity()) {
                saved.clear();
                auto& pool=primitive_restore_pool.get();
                if (saved.capacity()>pool.capacity()) saved.swap(pool);
            }
        }
        [[nodiscard]] bool ready() const { return valid; }
    private:
        std::vector<primitive_original> saved;
        bool valid{};
    };
}
