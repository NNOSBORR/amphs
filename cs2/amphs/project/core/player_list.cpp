#include <pch/pch.hpp>
#include <core/player_list.hpp>
#include <external/config.hpp>
#ifndef AMPHS_PREVIEW
#include <core/systems/systems.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/memory/memory.hpp>
#endif

namespace player_list {
namespace {
std::mutex mutex;
std::unordered_map<std::uint64_t, preferences> saved;
std::vector<entry> players;
std::chrono::steady_clock::time_point collected{}, next_update{};
bool loaded{};
bool team_mode{true}; // retained across local pawn replacement, reset with the level
std::string status;
#ifdef AMPHS_PLAYER_LIST_TEST
const std::wstring registry_location=L"Software\\amphs\\Tests\\PlayerList-"+std::to_wstring(GetCurrentProcessId());
const auto registry_path=registry_location.c_str();
#else
constexpr auto registry_path=L"Software\\amphs\\PlayerList";
#endif
constexpr std::size_t max_entries=4096, max_bytes=2*1024*1024;

void load_locked() {
    if(loaded) return;
    loaded=true;
#if defined(AMPHS_PREVIEW) && !defined(AMPHS_PLAYER_LIST_TEST)
    return; // standalone preview never reads/writes the user's player database
#endif
    DWORD bytes{}, type{};
    auto error=RegGetValueW(HKEY_CURRENT_USER,registry_path,L"Players",RRF_RT_REG_SZ,&type,nullptr,&bytes);
    if(error==ERROR_FILE_NOT_FOUND) return;
    if(error!=ERROR_SUCCESS || bytes>max_bytes || bytes<sizeof(wchar_t) || bytes%sizeof(wchar_t)) {
        status="Player database could not be read; changes are not saved."; return;
    }
    std::wstring text(bytes/sizeof(wchar_t),L'\0');
    if(RegGetValueW(HKEY_CURRENT_USER,registry_path,L"Players",RRF_RT_REG_SZ,nullptr,text.data(),&bytes)!=ERROR_SUCCESS) {
        status="Player database could not be read; changes are not saved."; return;
    }
    try {
        // dump() escapes non-ASCII so the registry payload is always ASCII.
        const auto j=nlohmann::json::parse(std::string(text.begin(),text.end()-1));
        if(!j.is_object() || j.value("version",0)!=1 || !j.at("players").is_array() || j.at("players").size()>max_entries)
            throw std::runtime_error("Invalid player database");
        std::unordered_map<std::uint64_t, preferences> pending;
        for(const auto& item:j.at("players")) {
            const auto id=item.at("id").get<std::uint64_t>();
            preferences p;
            p.whitelist=item.at("whitelist").get<bool>();
            p.cheater=item.at("cheater").get<bool>();
            p.disable_visuals=item.at("disable_visuals").get<bool>();
            p.alias=item.at("alias").get<std::string>();
            p.color=item.at("color").get<std::uint32_t>();
            if(!valid_id(id) || p.alias.size()>96) throw std::runtime_error("Invalid player entry");
            pending[id]=std::move(p);
        }
        saved=std::move(pending);
    } catch(...) {status="Player database is invalid; original data preserved.";}
}
bool save_locked() {
#if defined(AMPHS_PREVIEW) && !defined(AMPHS_PLAYER_LIST_TEST)
    return true;
#endif
    // Do not overwrite an unreadable database with a partial/empty replacement.
    if(!status.empty()) return false;
    try {
        nlohmann::json rows=nlohmann::json::array();
        for(const auto& [id,p]:saved) rows.push_back({{"id",id},{"whitelist",p.whitelist},
            {"cheater",p.cheater},{"disable_visuals",p.disable_visuals},{"alias",p.alias},{"color",p.color}});
        const auto text=nlohmann::json{{"version",1},{"players",rows}}.dump(-1,' ',true);
        const std::wstring wide(text.begin(),text.end());
        if((wide.size()+1)*sizeof(wchar_t)>max_bytes) return false;
        return RegSetKeyValueW(HKEY_CURRENT_USER,registry_path,L"Players",REG_SZ,wide.c_str(),
            static_cast<DWORD>((wide.size()+1)*sizeof(wchar_t)))==ERROR_SUCCESS;
    } catch(...) {return false;}
}
#ifndef AMPHS_PREVIEW
template<class T> T field(std::uintptr_t base, int offset, T fallback={}) {
    return base && offset>0 ? memory::safe_read<T>(base+offset).value_or(fallback) : fallback;
}
std::uint64_t controller_id(std::uintptr_t controller) {
    return field<std::uint64_t>(controller,SCHEMA("CBasePlayerController","m_steamID"_hash));
}
bool read_name(const char* pointer,char* out,std::size_t capacity) {
    // Copy engine bytes through the scalar SEH reader before string validation.
    // This also supports UTF-8 names which the generic ASCII-prefix guard rejects.
    if(!pointer || !out || capacity<2) return false;
    char local[128]{};std::size_t length{};
    const auto limit=std::min(sizeof(local)-1,capacity-1);
    for(;length<limit;++length) {
        const auto value=memory::safe_read<unsigned char>(reinterpret_cast<std::uintptr_t>(pointer)+length);
        if(!value || (*value>0 && *value<32) || *value==127) {out[0]=0;return false;}
        if(!*value) break;
        local[length]=static_cast<char>(*value);
    }
    // A bounded name may end inside a UTF-8 codepoint; keep the valid prefix.
    int wide_length=0;
    for(int trim=0;length && trim<4;++trim) {
        wide_length=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,local,static_cast<int>(length),nullptr,0);
        if(wide_length) break;
        if(length!=limit-static_cast<std::size_t>(trim)) break;
        local[--length]=0;
    }
    if(!wide_length) {out[0]=0;return false;}
    if(!memory::safe_string(local,out,capacity)) {std::copy_n(local,length,out);out[length]=0;}
    return true;
}
#endif
}
preferences get(std::uint64_t id) {
    if(!valid_id(id)) return {};
    const std::scoped_lock lock(mutex); load_locked();
    const auto it=saved.find(id); return it==saved.end()?preferences{}:it->second;
}
bool set(std::uint64_t id, preferences value) {
    if(!valid_id(id) || value.alias.size()>96) return false;
    const std::scoped_lock lock(mutex); load_locked();
    if(!status.empty() || (!saved.contains(id) && saved.size()>=max_entries)) return false;
    auto previous=saved;
    if(value.empty()) saved.erase(id); else saved[id]=std::move(value);
    if(save_locked()) return true;
    saved=std::move(previous);return false;
}
bool reset_all() {
    const std::scoped_lock lock(mutex);load_locked();
    if(!status.empty()) return false;
    auto previous=std::move(saved);saved.clear();
    if(save_locked()) return true;
    saved=std::move(previous);return false;
}
std::string storage_status() {const std::scoped_lock lock(mutex);load_locked();return status;}
std::vector<entry> snapshot() {
    const std::scoped_lock lock(mutex);
    if(std::chrono::steady_clock::now()-collected>std::chrono::seconds(2)) return {};
    return players;
}
void clear() {const std::scoped_lock lock(mutex);players.clear();collected={};next_update={};team_mode=true;}
void update() {
#ifndef AMPHS_PREVIEW
    const auto now=std::chrono::steady_clock::now();
    if(now<next_update) return;
    next_update=now+std::chrono::milliseconds(250);
    const auto local=systems::g_local.get();
    // The combat snapshot disappears while a pawn respawns. The controller
    // remains the lobby identity and does not depend on a live/observed pawn.
    const auto controller=memory::safe_read<std::uintptr_t>(addresses::globals::local_player_controller).value_or(0);
    if(!controller) return; // short transition keeps values; snapshot() expires stale data
    if(local.controller==controller) team_mode=local.is_team_mode;
    const auto local_team=field<std::uint8_t>(controller,SCHEMA("C_BaseEntity","m_iTeamNum"_hash));
    std::vector<entry> next;
    const auto roster=systems::g_entities.get_by_type(systems::entities::type::player);
    std::size_t checked{};
    for(const auto& c:roster) {
        if(checked++>=64) break;
        if(!c.ptr) continue;
        entry p;
        p.id=controller_id(c.ptr);
        if(!valid_id(p.id)) p.id=0;
        p.key=p.id?p.id:(0x8000000000000000ULL | static_cast<std::uint32_t>(c.handle));
        char name[128]{};
        const auto ptr=field<const char*>(c.ptr,SCHEMA("CCSPlayerController","m_sSanitizedPlayerName"_hash));
        const bool named=read_name(ptr,name,sizeof(name));
        if(!p.id && !named) continue;
        p.name=name[0]?name:"unknown player";
        p.team=field<std::uint8_t>(c.ptr,SCHEMA("C_BaseEntity","m_iTeamNum"_hash));
        p.local=c.ptr==controller;
        p.enemy=!p.local && p.team>=2 && (!team_mode || p.team!=local_team);
        p.alive=field<bool>(c.ptr,SCHEMA("CCSPlayerController","m_bPawnIsAlive"_hash));
        const auto ping=field<std::uint32_t>(c.ptr,SCHEMA("CCSPlayerController","m_iPing"_hash),UINT32_MAX);
        p.ping=ping<=9999?static_cast<int>(ping):-1;
        const auto rank_type=field<std::uint8_t>(c.ptr,SCHEMA("CCSPlayerController","m_iCompetitiveRankType"_hash));
        const auto rating=field<int>(c.ptr,SCHEMA("CCSPlayerController","m_iCompetitiveRanking"_hash),-1);
        if(rank_type==11 && rating>=0 && rating<=100000) p.premier_rating=rating;
        next.push_back(std::move(p));
    }
    const std::scoped_lock lock(mutex);
    // Entity-cache insertion order can change during respawns. Keep existing
    // identities in their previous row order and append newly joined accounts.
    std::unordered_map<std::uint64_t,std::size_t> order;
    for(std::size_t i=0;i<players.size();++i) order.emplace(players[i].key,i);
    const auto rank=[&](const entry& p){const auto it=order.find(p.key);return it==order.end()?players.size():it->second;};
    std::stable_sort(next.begin(),next.end(),[&](const auto& a,const auto& b){return rank(a)<rank(b);});
    players=std::move(next);collected=now;
#endif
}
bool ignored_controller(std::uintptr_t controller) {
#ifndef AMPHS_PREVIEW
    return get(controller_id(controller)).whitelist;
#else
    return false;
#endif
}
bool hidden_controller(std::uintptr_t controller) {
#ifndef AMPHS_PREVIEW
    return get(controller_id(controller)).disable_visuals;
#else
    return false;
#endif
}
bool hidden_pawn(std::uintptr_t pawn) {
#ifndef AMPHS_PREVIEW
    const auto handle=field<std::uint32_t>(pawn,SCHEMA("C_BasePlayerPawn","m_hController"_hash),0xffffffff);
    if(handle==0xffffffff || !handle) return false;
    return hidden_controller(systems::g_entities.lookup(handle));
#else
    return false;
#endif
}
}
