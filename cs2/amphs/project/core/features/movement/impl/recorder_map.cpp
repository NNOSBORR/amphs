#include "../recorder_map.hpp"
#include <Windows.h>

namespace features::movement::recorder::native {
namespace {
constexpr unsigned char connected_body[]{0x48,0x8b,0x05,0,0,0,0,0x48,0x85,0xc0,
    0x74,0x0b,0x83,0xb8,0,0,0,0,2,0x0f,0x9d,0xc0,0xc3,0xc3};
constexpr unsigned char in_game_body[]{0x48,0x8b,0x05,0,0,0,0,0x48,0x85,0xc0,
    0x74,0x15,0x80,0xb8,0,0,0,0,0,0x75,0x0c,0x83,0xb8,0,0,0,0,6,
    0x7c,3,0xb0,1,0xc3,0x32,0xc0,0xc3};
constexpr unsigned char map_body[]{0x48,0x83,0xec,0x28,0xe8,0,0,0,0,0x84,0xc0,0x74,0x0c,
    0x48,0x8d,0x05,0,0,0,0,0x48,0x83,0xc4,0x28,0xc3,
    0x48,0x8b,0x0d,0,0,0,0,0x48,0x85,0xc9,0x74,0x23,0x83,0xb9,0,0,0,0,2,
    0x7c,0x1a,0x48,0x8b,0x89,0,0,0,0,0x48,0x8d,0x05,0,0,0,0,
    0x48,0x85,0xc9,0x48,0x0f,0x45,0xc1,0x48,0x83,0xc4,0x28,0xc3,
    0x48,0x8d,0x05,0,0,0,0,0x48,0x83,0xc4,0x28,0xc3};
template<class T> T read(std::uintptr_t address) noexcept {
    return *reinterpret_cast<const volatile T*>(address);
}
std::uintptr_t relative(std::uintptr_t body, unsigned operand) noexcept {
    return body + operand + 4 + read<std::int32_t>(body + operand);
}
bool literal(std::uintptr_t pointer, const char* expected, std::size_t bytes) noexcept {
    for(std::size_t i=0;i<bytes;++i) if(read<unsigned char>(pointer+i)!=static_cast<unsigned char>(expected[i]))return false;
    return true;
}
bool map_matches(std::uintptr_t body) noexcept {
    for(unsigned i=0;i<sizeof(map_body);++i) {
        if((i>=5&&i<9)||(i>=16&&i<20)||(i>=28&&i<32)||(i>=39&&i<43)||
           (i>=49&&i<53)||(i>=56&&i<60)||(i>=75&&i<79))continue;
        if(read<unsigned char>(body+i)!=map_body[i])return false;
    }
    return true;
}
}
bool read_current_map(std::uintptr_t engine_client,char* out,std::size_t capacity) noexcept {
    // This translation unit deliberately uses /EHa, including in optimized tests:
    // native page faults must reach this SEH handler even through inlined leaf reads.
    __try {
        if(!out||capacity<2||capacity>4096)return false;
        out[0]=0;
        if(!engine_client)return false;
        const auto table=read<std::uintptr_t>(engine_client);
        const auto game=read<std::uintptr_t>(table+39*sizeof(std::uintptr_t));
        const auto connected=read<std::uintptr_t>(table+40*sizeof(std::uintptr_t));
        const auto full=read<std::uintptr_t>(table+64*sizeof(std::uintptr_t));
        const auto short_name=read<std::uintptr_t>(table+65*sizeof(std::uintptr_t));
        for(unsigned i=0;i<sizeof(connected_body);++i) {
            if((i>=3&&i<7)||(i>=14&&i<18))continue;
            if(read<unsigned char>(connected+i)!=connected_body[i])return false;
        }
        for(unsigned i=0;i<sizeof(in_game_body);++i) {
            if((i>=3&&i<7)||(i>=14&&i<18)||(i>=23&&i<27))continue;
            if(read<unsigned char>(game+i)!=in_game_body[i])return false;
        }
        if(!map_matches(full)||!map_matches(short_name))return false;
        const auto slot=relative(connected,3);
        const auto signon=read<std::uint32_t>(connected+14);
        const auto background=read<std::uint32_t>(game+14);
        const auto full_offset=read<std::uint32_t>(full+49);
        const auto short_offset=read<std::uint32_t>(short_name+49);
        if(!slot||signon>0x10000||signon%4||background>0x400000||
           (background>=signon&&background<signon+4)||full_offset>0x10000||full_offset%8||
           short_offset!=full_offset+8||short_offset+8>signon)return false;
        if(relative(game,3)!=slot||relative(full,28)!=slot||relative(short_name,28)!=slot||
           read<std::uint32_t>(game+23)!=signon||read<std::uint32_t>(full+39)!=signon||
           read<std::uint32_t>(short_name+39)!=signon)return false;
        if(relative(full,5)!=relative(short_name,5)||
           !literal(relative(full,16),"Dedicated Server",sizeof("Dedicated Server"))||
           !literal(relative(short_name,16),"dedicated",sizeof("dedicated")))return false;
        const auto empty=relative(full,56);
        if(relative(full,75)!=empty||relative(short_name,56)!=empty||relative(short_name,75)!=empty||
           read<unsigned char>(empty)!=0)return false;
        const auto client=read<std::uintptr_t>(slot);
        if(!client||read<int>(client+signon)!=6||read<unsigned char>(client+background)!=0)return false;
        const auto raw=read<std::uintptr_t>(client+short_offset);
        const auto path=read<std::uintptr_t>(client+full_offset);
        if(!raw||!path)return false;
        char name[129]{};
        std::size_t length{};
        for(;length<sizeof(name);++length) {
            const auto c=read<unsigned char>(raw+length);
            if(!c)break;
            if(c<32||c==127||length==sizeof(name)-1)return false;
            name[length]=static_cast<char>(c);
        }
        if(!length||length>=capacity)return false;
        // Writer proof: CNetworkGameClientBase formats maps/<short name>.vpk.
        // Cross-check both independently populated fields to reject incoherent reads.
        if(!literal(path,"maps/",5))return false;
        for(std::size_t i=0;i<length;++i)if(read<unsigned char>(path+5+i)!=static_cast<unsigned char>(name[i]))return false;
        if(!literal(path+5+length,".vpk",sizeof(".vpk")))return false;
        if(read<std::uintptr_t>(slot)!=client||read<int>(client+signon)!=6||
           read<unsigned char>(client+background)!=0||read<std::uintptr_t>(client+short_offset)!=raw||
           read<std::uintptr_t>(client+full_offset)!=path)return false;
        for(std::size_t i=0;i<=length;++i)out[i]=name[i];
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
}
