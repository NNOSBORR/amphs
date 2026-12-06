// Local test-only PE host. Maps ONLY the fixture passed by the test runner into
// this process. It never opens another process or loads a game/production DLL.
#include <Windows.h>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <vector>

int main(int argc,char** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS|SEM_NOGPFAULTERRORBOX);
    if(argc!=3)return 20;
    using fixture_fn=int(*)();
    if(std::strcmp(argv[1],"normal")==0) {
        const auto dll=LoadLibraryA(argv[2]);if(!dll)return 21;
        const auto run=reinterpret_cast<fixture_fn>(GetProcAddress(dll,"CloudErrorFixture"));
        if(!run)return 22;const auto result=run();FreeLibrary(dll);return result;
    }
    if(std::strcmp(argv[1],"mapped")!=0)return 23;
    std::ifstream stream(argv[2],std::ios::binary);
    std::vector<char> file((std::istreambuf_iterator<char>(stream)),{});
    if(file.size()<sizeof(IMAGE_DOS_HEADER))return 24;
    const auto dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(file.data());
    if(dos->e_magic!=IMAGE_DOS_SIGNATURE||dos->e_lfanew<=0||
       static_cast<std::size_t>(dos->e_lfanew)+sizeof(IMAGE_NT_HEADERS64)>file.size())return 25;
    const auto headers=reinterpret_cast<const IMAGE_NT_HEADERS64*>(file.data()+dos->e_lfanew);
    if(headers->Signature!=IMAGE_NT_SIGNATURE||headers->OptionalHeader.Magic!=IMAGE_NT_OPTIONAL_HDR64_MAGIC)return 26;
    if(headers->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_TLS].Size)return 27;
    auto* image=static_cast<unsigned char*>(VirtualAlloc(nullptr,headers->OptionalHeader.SizeOfImage,
        MEM_COMMIT|MEM_RESERVE,PAGE_EXECUTE_READWRITE));if(!image)return 28;
    std::memcpy(image,file.data(),headers->OptionalHeader.SizeOfHeaders);
    const auto sections=IMAGE_FIRST_SECTION(headers);
    for(unsigned i=0;i<headers->FileHeader.NumberOfSections;++i){
        if(static_cast<std::size_t>(sections[i].PointerToRawData)+sections[i].SizeOfRawData>file.size())return 29;
        std::memcpy(image+sections[i].VirtualAddress,file.data()+sections[i].PointerToRawData,sections[i].SizeOfRawData);
    }
    const auto delta=reinterpret_cast<std::uintptr_t>(image)-headers->OptionalHeader.ImageBase;
    const auto reloc=headers->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    for(std::size_t offset=0;offset<reloc.Size;){
        const auto block=reinterpret_cast<const IMAGE_BASE_RELOCATION*>(image+reloc.VirtualAddress+offset);
        if(block->SizeOfBlock<sizeof(*block)||offset+block->SizeOfBlock>reloc.Size)return 30;
        const auto entries=reinterpret_cast<const WORD*>(block+1);
        for(std::size_t i=0;i<(block->SizeOfBlock-sizeof(*block))/sizeof(WORD);++i){
            const auto type=entries[i]>>12;
            if(type==IMAGE_REL_BASED_DIR64)*reinterpret_cast<std::uintptr_t*>(image+block->VirtualAddress+(entries[i]&0xfff))+=delta;
            else if(type!=IMAGE_REL_BASED_ABSOLUTE)return 31;
        }
        offset+=block->SizeOfBlock;
    }
    const auto imports=headers->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    for(auto descriptor=reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(image+imports.VirtualAddress);descriptor->Name;++descriptor){
        const auto dependency=LoadLibraryA(reinterpret_cast<const char*>(image+descriptor->Name));if(!dependency)return 32;
        auto source=reinterpret_cast<const IMAGE_THUNK_DATA64*>(image+(descriptor->OriginalFirstThunk?descriptor->OriginalFirstThunk:descriptor->FirstThunk));
        auto target=reinterpret_cast<IMAGE_THUNK_DATA64*>(image+descriptor->FirstThunk);
        for(;source->u1.AddressOfData;++source,++target){
            const auto name=IMAGE_SNAP_BY_ORDINAL64(source->u1.Ordinal)
                ?reinterpret_cast<const char*>(IMAGE_ORDINAL64(source->u1.Ordinal))
                :reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(image+source->u1.AddressOfData)->Name;
            const auto function=GetProcAddress(dependency,name);if(!function)return 33;target->u1.Function=reinterpret_cast<ULONGLONG>(function);
        }
    }
    const auto exceptions=headers->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    const auto table=reinterpret_cast<PRUNTIME_FUNCTION>(image+exceptions.VirtualAddress);
    if(!RtlAddFunctionTable(table,exceptions.Size/sizeof(RUNTIME_FUNCTION),reinterpret_cast<DWORD64>(image)))return 34;
    const auto entry=reinterpret_cast<BOOL(WINAPI*)(HINSTANCE,DWORD,void*)>(image+headers->OptionalHeader.AddressOfEntryPoint);
    if(!entry(reinterpret_cast<HINSTANCE>(image),DLL_PROCESS_ATTACH,nullptr))return 35;
    const auto exports=reinterpret_cast<const IMAGE_EXPORT_DIRECTORY*>(image+headers->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT].VirtualAddress);
    const auto names=reinterpret_cast<const DWORD*>(image+exports->AddressOfNames);
    const auto ordinals=reinterpret_cast<const WORD*>(image+exports->AddressOfNameOrdinals);
    const auto functions=reinterpret_cast<const DWORD*>(image+exports->AddressOfFunctions);
    fixture_fn run{};
    for(DWORD i=0;i<exports->NumberOfNames;++i)
        if(std::strcmp(reinterpret_cast<const char*>(image+names[i]),"CloudErrorFixture")==0)
            run=reinterpret_cast<fixture_fn>(image+functions[ordinals[i]]);
    if(!run)return 36;
    const auto result=run();
    entry(reinterpret_cast<HINSTANCE>(image),DLL_PROCESS_DETACH,nullptr);
    RtlDeleteFunctionTable(table);VirtualFree(image,0,MEM_RELEASE);
    return result;
}
