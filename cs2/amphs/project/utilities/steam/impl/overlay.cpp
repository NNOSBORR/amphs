#include <pch/pch.hpp>
#include <utilities/steam/overlay.hpp>
#include <utilities/manual_resolver/manual_resolver.hpp>

namespace steam {
bool open_overlay_web_page(const char* url) {
    if(!url || !std::string_view(url).starts_with("https://")) return false;
    const auto module=manual_resolver::get_module(L"steam_api64.dll");
    if(!module) return false;
    using get_interface=void* (__cdecl*)();
    using is_enabled=bool (__cdecl*)(void*);
    using activate=void (__cdecl*)(void*,const char*,int);
    const auto friends=reinterpret_cast<get_interface>(manual_resolver::get_proc(module,"SteamAPI_SteamFriends_v018"));
    const auto utils=reinterpret_cast<get_interface>(manual_resolver::get_proc(module,"SteamAPI_SteamUtils_v010"));
    const auto enabled=reinterpret_cast<is_enabled>(manual_resolver::get_proc(module,"SteamAPI_ISteamUtils_IsOverlayEnabled"));
    const auto open=reinterpret_cast<activate>(manual_resolver::get_proc(module,"SteamAPI_ISteamFriends_ActivateGameOverlayToWebPage"));
    if(!friends || !utils || !enabled || !open) return false;
    const auto friends_api=friends();const auto utils_api=utils();
    if(!friends_api || !utils_api || !enabled(utils_api)) return false;
    open(friends_api,url,0); // k_EActivateGameOverlayToWebPageMode_Default
    return true;
}
}
