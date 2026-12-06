#pragma once
#include <array>
#include <cstdint>
#include <span>

namespace features::esp::sound_detail::native {
    // Installed client: C_BaseAnimGraph footstep path. RBX is the emitter;
    // [RSP+0x70] is the copied ground/contact point. Observe AFTER the audio
    // submission (and its volume/hash gates), never before the audibility gate.
    inline constexpr char pattern[] = "client.dll:405553574154488DAC2418FDFFFF4881ECE8030000440F299C24800300004D8BE0440F28DB8BFA488BD9";
    inline constexpr std::size_t submit_offset=0x636;
    inline constexpr std::size_t hook_offset=0x63b;
    inline constexpr std::size_t point_stack_offset=0x70;
    inline bool compatible(std::span<const std::uint8_t> code) {
        constexpr std::array<std::uint8_t,29> before{0xc7,0x45,0xd0,4,0,0,0,0xc6,0x45,0xcc,8,
            0xc7,0x45,0xc8,1,0,0,0,0xc7,0x45,0xd4,4,0,0,0,0x0f,0x29,0x45,0x80};
        constexpr std::array<std::uint8_t,13> volume_gate{0xf3,0x0f,0x10,0,0x0f,0x2f,0xc6,0x0f,0x87,0x76,6,0,0};
        constexpr std::array<std::uint8_t,10> after{0x83,0x7d,0xd4,8,0x76,9,0x48,0x8b,0x4d,0xd8};
        // Check the stack copy of the supplied footstep coordinate as well as
        // the success callsite. An update must fail closed instead of guessing.
        constexpr std::array<std::uint8_t,10> copy{0xf2,0x0f,0x11,0x44,0x24,0x70,0x89,0x44,0x24,0x78};
        if(code.size()<hook_offset+after.size() || code[submit_offset]!=0xe8) return false;
        for(std::size_t i=0;i<before.size();++i) if(code[0x619+i]!=before[i]) return false;
        for(std::size_t i=0;i<after.size();++i) if(code[hook_offset+i]!=after[i]) return false;
        for(std::size_t i=0;i<copy.size();++i) if(code[0xa9+i]!=copy[i]) return false;
        for(std::size_t i=0;i<volume_gate.size();++i) if(code[0x599+i]!=volume_gate[i]) return false;
        return true;
    }
}
