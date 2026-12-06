#include <core/features/movement/recorder_map.hpp>
#include <Windows.h>
#include <array>
#include <cassert>
#include <cstring>
#include <iostream>

namespace {
struct fixture {
    alignas(16) std::array<unsigned char,4096> data{};
    template<class T>void put(std::size_t offset,T value){std::memcpy(data.data()+offset,&value,sizeof(value));}
    std::uintptr_t address(std::size_t offset=0){return reinterpret_cast<std::uintptr_t>(data.data()+offset);}
    void relative(std::size_t body,unsigned operand,std::size_t target){put<std::int32_t>(body+operand,static_cast<std::int32_t>(target-body-operand-4));}
    fixture(){
        const unsigned char game[]{0x48,0x8b,0x05,0,0,0,0,0x48,0x85,0xc0,0x74,0x15,0x80,0xb8,
            0,0,0,0,0,0x75,0x0c,0x83,0xb8,0,0,0,0,6,0x7c,3,0xb0,1,0xc3,0x32,0xc0,0xc3};
        const unsigned char connected[]{0x48,0x8b,0x05,0,0,0,0,0x48,0x85,0xc0,0x74,0x0b,0x83,0xb8,
            0,0,0,0,2,0x0f,0x9d,0xc0,0xc3,0xc3};
        // Captured instruction forms from engine2.dll; RIP operands are relocated below.
        const unsigned char map[]{0x48,0x83,0xec,0x28,0xe8,0,0,0,0,0x84,0xc0,0x74,0x0c,
            0x48,0x8d,0x05,0,0,0,0,0x48,0x83,0xc4,0x28,0xc3,0x48,0x8b,0x0d,0,0,0,0,
            0x48,0x85,0xc9,0x74,0x23,0x83,0xb9,0,0,0,0,2,0x7c,0x1a,0x48,0x8b,0x89,0,0,0,0,
            0x48,0x8d,0x05,0,0,0,0,0x48,0x85,0xc9,0x48,0x0f,0x45,0xc1,0x48,0x83,0xc4,0x28,0xc3,
            0x48,0x8d,0x05,0,0,0,0,0x48,0x83,0xc4,0x28,0xc3};
        put<std::uintptr_t>(0,address(0x100));
        put<std::uintptr_t>(0x100+39*8,address(0x400));put<std::uintptr_t>(0x100+40*8,address(0x440));
        put<std::uintptr_t>(0x100+64*8,address(0x480));put<std::uintptr_t>(0x100+65*8,address(0x500));
        std::memcpy(data.data()+0x400,game,sizeof(game));std::memcpy(data.data()+0x440,connected,sizeof(connected));
        std::memcpy(data.data()+0x480,map,sizeof(map));std::memcpy(data.data()+0x500,map,sizeof(map));
        relative(0x400,3,0x40);relative(0x440,3,0x40);put<std::uintptr_t>(0x40,address(0x800));
        put<std::uint32_t>(0x400+14,0x68);put<std::uint32_t>(0x400+23,0x60);put<std::uint32_t>(0x440+14,0x60);
        for(const auto start:{0x480,0x500}){
            relative(start,5,0x680);relative(start,28,0x40);relative(start,56,0x630);relative(start,75,0x630);
            put<std::uint32_t>(start+39,0x60);
        }
        relative(0x480,16,0x640);relative(0x500,16,0x660);
        put<std::uint32_t>(0x480+49,0x40);put<std::uint32_t>(0x500+49,0x48);
        std::memcpy(data.data()+0x640,"Dedicated Server",sizeof("Dedicated Server"));
        std::memcpy(data.data()+0x660,"dedicated",sizeof("dedicated"));
        put<std::uintptr_t>(0x840,address(0x900));put<std::uintptr_t>(0x848,address(0xa00));put<int>(0x860,6);
        set_map("de_mirage");
    }
    void set_map(const char* value){
        std::strcpy(reinterpret_cast<char*>(data.data()+0xa00),value);
        std::strcpy(reinterpret_cast<char*>(data.data()+0x900),"maps/");
        std::strcat(reinterpret_cast<char*>(data.data()+0x900),value);
        std::strcat(reinterpret_cast<char*>(data.data()+0x900),".vpk");
    }
    bool read(char* out,std::size_t size){return features::movement::recorder::native::read_current_map(address(),out,size);}
};
}
int main(){
    using features::movement::recorder::native::read_current_map;
    char out[129]{};
    {fixture f;assert(f.read(out,sizeof(out))&&std::strcmp(out,"de_mirage")==0);
        f.set_map("workshop/1234567890/surf_route");assert(f.read(out,sizeof(out))&&std::strcmp(out,"workshop/1234567890/surf_route")==0);}
    for(int state:{-1,0,1,2,3,4,5,7}){fixture f;f.put<int>(0x860,state);assert(!f.read(out,sizeof(out))&&out[0]==0);}
    for(unsigned char background:{1,2,255}){fixture f;f.data[0x868]=background;assert(!f.read(out,sizeof(out)));}
    assert(!read_current_map(0,out,sizeof(out)));assert(!read_current_map(1,out,sizeof(out)));
    {fixture f;assert(!f.read(nullptr,129));assert(!f.read(reinterpret_cast<char*>(1),129));assert(!f.read(out,1));assert(!f.read(out,4097));}
    for(std::size_t offset:{0u,0x40u,0x840u,0x848u,0x100u+39*8,0x100u+40*8,0x100u+64*8,0x100u+65*8}){
        fixture f;f.put<std::uintptr_t>(offset,1);assert(!f.read(out,sizeof(out)));}
    {fixture f;f.data[0x500+63]=0x90;assert(!f.read(out,sizeof(out)));}
    {fixture f;f.relative(0x500,28,0x48);assert(!f.read(out,sizeof(out)));}
    {fixture f;f.put<std::uint32_t>(0x500+39,0x64);assert(!f.read(out,sizeof(out)));}
    {fixture f;f.put<std::uint32_t>(0x500+49,0x50);assert(!f.read(out,sizeof(out)));}
    {fixture f;f.data[0x640]='X';assert(!f.read(out,sizeof(out)));}
    {fixture f;f.data[0x630]='X';assert(!f.read(out,sizeof(out)));}
    {fixture f;f.data[0x900+5]='X';assert(!f.read(out,sizeof(out)));}
    {fixture f;f.data[0xa00]=0;assert(!f.read(out,sizeof(out)));}
    {fixture f;f.data[0xa01]='\n';assert(!f.read(out,sizeof(out)));}
    {fixture f;std::memset(f.data.data()+0xa00,'x',129);assert(!f.read(out,sizeof(out)));}
    {fixture f;assert(!f.read(out,8));assert(out[0]==0);}
    // Optimized reads crossing into inaccessible pages must be caught, without engine calls.
    auto* guarded=static_cast<unsigned char*>(VirtualAlloc(nullptr,8192,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE));
    assert(guarded);DWORD old{};assert(VirtualProtect(guarded+4096,4096,PAGE_NOACCESS,&old));
    {fixture f;guarded[4095]='x';f.put<std::uintptr_t>(0x848,reinterpret_cast<std::uintptr_t>(guarded+4095));assert(!f.read(out,sizeof(out)));}
    {fixture f;f.put<std::uintptr_t>(0x100+65*8,reinterpret_cast<std::uintptr_t>(guarded+4095));assert(!f.read(out,sizeof(out)));}
    VirtualFree(guarded,0,MEM_RELEASE);
    std::cout<<"Recorder map reader /O2 /EHa tests passed: relocated layout, map/path agreement, signon/background gates, bad pointers, invalid opcodes and guard-page faults.\n";
}
