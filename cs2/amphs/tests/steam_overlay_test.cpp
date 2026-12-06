#include <pch/pch.hpp>
#include <iostream>
namespace fixture {
bool module_present=true,overlay_enabled=true,interfaces_present=true;
std::string missing_export,opened_url;
int calls{},mode{-1};
int friends_token{},utils_token{};
void* __cdecl friends(){return interfaces_present?&friends_token:nullptr;}
void* __cdecl utils(){return interfaces_present?&utils_token:nullptr;}
bool __cdecl enabled(void* p){return p==&utils_token && overlay_enabled;}
void __cdecl activate(void* p,const char* url,int value){if(p!=&friends_token)std::exit(2);++calls;opened_url=url;mode=value;}
HMODULE module(LPCWSTR name){return module_present && std::wstring_view(name)==L"steam_api64.dll"?reinterpret_cast<HMODULE>(1):nullptr;}
FARPROC resolve(HMODULE,const char* name){
    if(missing_export==name)return nullptr;
    if(std::string_view(name)=="SteamAPI_SteamFriends_v018")return reinterpret_cast<FARPROC>(&friends);
    if(std::string_view(name)=="SteamAPI_SteamUtils_v010")return reinterpret_cast<FARPROC>(&utils);
    if(std::string_view(name)=="SteamAPI_ISteamUtils_IsOverlayEnabled")return reinterpret_cast<FARPROC>(&enabled);
    if(std::string_view(name)=="SteamAPI_ISteamFriends_ActivateGameOverlayToWebPage")return reinterpret_cast<FARPROC>(&activate);
    return nullptr;
}
}
// Compile the production wrapper, substituting only the Windows export boundary.
#define GetModuleHandleW fixture::module
#define GetProcAddress fixture::resolve
#include "../project/utilities/steam/impl/overlay.cpp"
#undef GetModuleHandleW
#undef GetProcAddress
void require(bool ok,const char* message){if(!ok){std::cerr<<message<<'\n';std::exit(1);}}
int main(){
    const char* url="https://csrep.gg/player/76561197960278073";
    require(steam::open_overlay_web_page(url) && fixture::calls==1 && fixture::opened_url==url && fixture::mode==0,"Correct Steam interface, URL and default browser mode");
    fixture::overlay_enabled=false;require(!steam::open_overlay_web_page(url),"Disabled overlay rejected");fixture::overlay_enabled=true;
    fixture::module_present=false;require(!steam::open_overlay_web_page(url),"Standalone preview fails safely");fixture::module_present=true;
    fixture::interfaces_present=false;require(!steam::open_overlay_web_page(url),"Uninitialized Steam rejected");fixture::interfaces_present=true;
    for(const auto* symbol:{"SteamAPI_SteamFriends_v018","SteamAPI_SteamUtils_v010","SteamAPI_ISteamUtils_IsOverlayEnabled","SteamAPI_ISteamFriends_ActivateGameOverlayToWebPage"}){
        fixture::missing_export=symbol;require(!steam::open_overlay_web_page(url),"Missing exports fail safely");
    }
    fixture::missing_export.clear();
    require(!steam::open_overlay_web_page(nullptr) && !steam::open_overlay_web_page("file:///test") && fixture::calls==1,"Invalid URLs and failed attempts never open a browser");
    std::cout<<"PASS: production Steam overlay wrapper, exact API arguments, disabled/missing interfaces and invalid URLs\n";
}
