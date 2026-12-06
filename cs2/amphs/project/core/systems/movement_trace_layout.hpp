#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <optional>

namespace systems::detail {
    // Decode the movement service's trace-context LEA at the native callsite,
    // rather than keeping a class-layout offset from an older CS2 build.
    inline std::optional<std::uint32_t> movement_trace_offset(
        const std::array<std::uint8_t,56>& code,std::uintptr_t address,std::uintptr_t target) {
        if(!address || !target || code[0]!=0x48 || code[1]!=0x8d || code[2]!=0x8b
            || code[47]!=0xe8 || code[52]!=0x44 || code[53]!=0x0f || code[54]!=0x2f || code[55]!=0x6d)
            return {};
        std::int32_t offset{},relative{};
        std::memcpy(&offset,code.data()+3,sizeof(offset));
        std::memcpy(&relative,code.data()+48,sizeof(relative));
        if(offset<0x100 || offset>0x4000 || (offset&7)
            || address+52+static_cast<std::uintptr_t>(relative)!=target) return {};
        return static_cast<std::uint32_t>(offset);
    }
}
