#pragma once
#include <cstddef>
#include <cstdint>

namespace features::movement::recorder::native {
// Reads a bounded snapshot; never invokes an engine function or caches its pointers.
// Unsupported native layouts, incomplete signon and background maps fail closed.
bool read_current_map(std::uintptr_t engine_client, char* out, std::size_t capacity) noexcept;
}
