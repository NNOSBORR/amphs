#include <pch/pch.hpp>
#include <core/features/changer/sync_identity.hpp>
#include <core/features/features.hpp>
#include <core/features/changer/synchronization.hpp>
#include <core/features/changer/sync_protocol.hpp>
#include <core/features/changer/sync_snapshot.hpp>
#include <core/features/changer/equipment.hpp>
#include <core/features/changer/cosmetics.hpp>
#include <utilities/session/session.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/diag.hpp>
#include <protection/game_addresses.hpp>
#include <winhttp.h>
#include <condition_variable>
#include <thread>

namespace features::changer::synchronization {
namespace {
using clock = std::chrono::steady_clock;
enum class connection { off, login, waiting, connecting, connected, unavailable, failed };
std::atomic<connection> state{connection::off};
std::mutex mutex;
std::mutex game_mutex;
bool terminated{};
std::condition_variable wake;
std::thread worker;
bool stopping{};
std::uint64_t epoch{};
struct message { std::string body, token; std::uint64_t epoch{}; bool enabled{}; } outgoing;
struct remote_loadout { loadout items; bool badge{}; };
using peer_map = std::unordered_map<std::uint64_t,remote_loadout>;
std::shared_ptr<const peer_map> received;
clock::time_point received_at{}, submitted_at{};
bool was_enabled{};
std::uint64_t self_id{};

struct http_handle {
    HINTERNET value{};
    ~http_handle() {if(value) WinHttpCloseHandle(value);}
    void reset(HINTERNET next=nullptr) {if(value) WinHttpCloseHandle(value); value=next;}
};
// The worker owns one session/connection for its whole lifetime. Tearing down
// and renegotiating TLS every two seconds costs a full handshake per poll and
// reads, at an edge, exactly like a flood from a single client.
http_handle live_session, live_host;
void drop_connection() {live_host.reset();live_session.reset();}
struct response {DWORD status{},error{}; bool json{},from_app{}; std::string body,origin;};
// A denial produced before PHP (edge CDN, corporate proxy, local filter) answers
// with HTML the protocol parser discards. Keep a printable trace of who replied.
std::string trace(const response& r) {
    std::string out;
    for(const char c:r.body) {
        if(out.size()>=160) break;
        out+=(c>=0x20 && c<0x7f)?c:' ';
    }
    while(!out.empty() && out.back()==' ') out.pop_back();
    return std::string{r.from_app?"produced_by=site ":"produced_by=intermediary "}+"server='"+r.origin+"' body='"+out+"'";
}
response exchange(const message& msg) {
    response result;
    const auto deadline=clock::now()+std::chrono::seconds{8};
    if (!live_session.value) {
        live_session.reset(WinHttpOpen(L"Mozilla/5.0 (Windows NT 10.0; Win64; x64)",WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0));
        if (!live_session.value) return result;
        WinHttpSetTimeouts(live_session.value,1500,1500,1500,1500);
        live_host.reset();
    }
    if (!live_host.value) {
        live_host.reset(WinHttpConnect(live_session.value,L"amphs.club",INTERNET_DEFAULT_HTTPS_PORT,0));
        if (!live_host.value) return result;
    }
    http_handle request{WinHttpOpenRequest(live_host.value,L"POST",L"/api/synchronization.php",nullptr,nullptr,nullptr,WINHTTP_FLAG_SECURE)};
    if (!request.value) return result;
    DWORD redirects=WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(request.value,WINHTTP_OPTION_REDIRECT_POLICY,&redirects,sizeof(redirects));
    const auto headers=L"Content-Type: application/json\r\nAccept: application/json\r\nAuthorization: Bearer "+std::wstring(msg.token.begin(),msg.token.end())+L"\r\n";
    if (!WinHttpSendRequest(request.value,headers.c_str(),static_cast<DWORD>(headers.size()),
        const_cast<char*>(msg.body.data()),static_cast<DWORD>(msg.body.size()),static_cast<DWORD>(msg.body.size()),0) ||
        !WinHttpReceiveResponse(request.value,nullptr)) {result.error=GetLastError();drop_connection();return result;}
    DWORD size=sizeof(result.status);
    WinHttpQueryHeaders(request.value,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,nullptr,&result.status,&size,nullptr);
    wchar_t content_type[256]{};size=sizeof(content_type);
    if(WinHttpQueryHeaders(request.value,WINHTTP_QUERY_CONTENT_TYPE,nullptr,content_type,&size,nullptr))
        result.json=std::wstring_view(content_type).find(L"application/json")!=std::wstring_view::npos;
    // The site stamps this on every response it generates itself. Its absence
    // means the reply was synthesised before PHP ever ran.
    wchar_t marker[64]{};size=sizeof(marker);
    result.from_app=WinHttpQueryHeaders(request.value,WINHTTP_QUERY_CUSTOM,L"X-Frame-Options",marker,&size,WINHTTP_NO_HEADER_INDEX)!=FALSE;
    wchar_t server[128]{};size=sizeof(server);
    if(WinHttpQueryHeaders(request.value,WINHTTP_QUERY_SERVER,nullptr,server,&size,nullptr)) {
        const std::wstring_view view{server};
        for(const wchar_t c:view) if(c>=0x20 && c<0x7f) result.origin+=static_cast<char>(c);
    }
    char buffer[8192]; DWORD count{};
    while (WinHttpReadData(request.value,buffer,sizeof(buffer),&count) && count) {
        if(result.body.size()+count>5*1024*1024 || clock::now()>deadline) {result.status=0;result.body.clear();drop_connection();return result;}
        result.body.append(buffer,count);
    }
    return result;
}

// "def:paint" for every skinned entry, so the log shows what really travels.
std::string painted(const nlohmann::json& snapshot) {
    std::string out;
    for(const char* team:{"ct","t"}) {
        out+=team;out+='[';
        const auto side=snapshot.find(team);
        if(side!=snapshot.end() && side->is_object())
            for(const auto& [def,s]:side->items()) {
                const auto p=s.find("p");
                if(p!=s.end() && p->is_number_integer() && p->get<int>()) {out+=def;out+=':';out+=std::to_string(p->get<int>());out+=' ';}
            }
        out+="] ";
    }
    return out;
}
std::string painted(const loadout& items) {
    return painted(nlohmann::json{{"ct",encode_map(items.ct)},{"t",encode_map(items.t)}});
}

void run() {
    std::unique_lock lock{mutex};
    auto next=clock::now();
    connection reported=connection::off;
    std::size_t reported_peers{};
    DWORD reported_http{};
    unsigned failures{};
    std::string reported_payload;
    while (!stopping) {
        wake.wait_until(lock,next,[&]{return stopping;});
        if(stopping) break;
        const auto msg=outgoing;
        if(msg.body.empty()) {next=clock::now()+std::chrono::milliseconds{100};continue;}
        lock.unlock();
        const auto reply=exchange(msg);
        std::unordered_map<std::uint64_t,remote_loadout> peers;
        bool valid=false;
        // No exceptions at runtime (manual-mapped DLL): parse and walk the reply
        // with type checks only.
        if(reply.status==200) {
            const auto j=nlohmann::json::parse(reply.body,nullptr,false);
            const auto success=j.find("success"),version=j.find("version"),rows=j.find("peers");
            valid=j.is_object() && success!=j.end() && success->is_boolean() && success->get<bool>() &&
                version!=j.end() && version->is_number_integer() && version->get<int>()==2 &&
                rows!=j.end() && rows->is_array() && rows->size()<=64;
            if(valid) for(const auto& row:*rows) {
                const auto sid=row.find("steam_id"),items=row.find("loadout"),badge=row.find("badge");
                if(!row.is_object() || sid==row.end() || !sid->is_string() || items==row.end() ||
                    badge==row.end() || !badge->is_boolean()) {valid=false;break;}
                const auto id=steam_id(sid->get_ref<const std::string&>());
                remote_loadout peer;
                if(!id || peers.contains(id) || !decode_loadout(*items,peer.items)) {valid=false;break;}
                peer.badge=badge->get<bool>();
                peers.emplace(id,std::move(peer));
            }
        }
        if(valid && reported_payload!=reply.body) {
            reported_payload=reply.body;
            for(const auto& [id,peer]:peers)
                diag::writef(diag::level::info,"[synchronization] received ct=%zu t=%zu agents=%d/%d hat=%d eyewear=%d painted=%s",peer.items.ct.size(),peer.items.t.size(),peer.items.ct_agent,peer.items.t_agent,peer.items.acc.hat,peer.items.acc.eyewear,painted(peer.items).c_str());
        }
        lock.lock();
        if(msg.epoch==epoch) {
            if(msg.enabled && valid) {received=std::make_shared<const peer_map>(std::move(peers));received_at=clock::now();state=connection::connected;}
            else {
                // A transient transport error does not revoke a still-valid lease.
                // Authentication failures and expiry always discard the snapshot.
                if(reply.status==401 || !msg.enabled || clock::now()-received_at>=std::chrono::seconds{10}) {received.reset();received_at={};}
                if(msg.enabled) state=(reply.status==400 || reply.status==404)?connection::unavailable:connection::failed;
            }
            if(!msg.enabled && outgoing.epoch==msg.epoch) outgoing={};
            const auto count=received?received->size():0;
            if(state.load()!=reported || count!=reported_peers || reply.status!=reported_http) {
                reported=state.load();reported_peers=count;reported_http=reply.status;
                diag::writef(diag::level::info,"[synchronization] state=%d http=%lu peers=%zu response=%s transport_error=%lu",static_cast<int>(reported),reply.status,count,reply.json?"json":"non-json",reply.error);
                // The protocol only ever answers JSON. Anything else was written by
                // an intermediary and its body is the only way to name it.
                if(reply.status && !reply.json) {
                    diag::writef(diag::level::info,"[synchronization] denial from intermediary: http=%lu request_bytes=%zu %s",reply.status,msg.body.size(),trace(reply).c_str());
                    // Dump the exact rejected request once, so it can be replayed
                    // verbatim from outside the game and compared.
                    static bool dumped{};
                    if(!dumped) {
                        char directory[MAX_PATH]{};
                        if(GetTempPathA(MAX_PATH,directory)) {
                            std::ofstream file{std::string{directory}+"amphs_sync_denied.json",std::ios::binary|std::ios::trunc};
                            if(file) {file.write(msg.body.data(),static_cast<std::streamsize>(msg.body.size()));dumped=true;}
                        }
                    }
                }
            }
        }
        failures=valid?0:std::min(failures+1,5u);
        // Avoid hammering a hosting denial. Keep normal exchanges at 0.5 Hz;
        // consecutive failures back off to 30 seconds without disabling TLS/auth.
        next=clock::now()+std::chrono::milliseconds{valid?2000:std::min(60000u,2000u<<failures)};
    }
}

bool catalog_valid(const skin_map& skins) {
    int gloves{},knives{};
    for(const auto& [def,s]:skins) {
        const auto* item=g_econ_item_system.find_def(def);
        if(!item) return false;
        using category=econ_item_system::item_category;
        if(item->category!=category::gun && item->category!=category::knife && item->category!=category::glove) return false;
        if(item->category==category::glove && ++gloves>1) return false;
        if(item->category==category::knife && ++knives>1) return false;
        if(s.paint_kit_id && std::none_of(g_econ_item_system.skins().begin(),g_econ_item_system.skins().end(),
            [&](const auto& kit){return kit.def_index==def && kit.paint_kit_id==s.paint_kit_id;})) return false;
        for(const auto& sticker:s.stickers) if(sticker.active() && !g_econ_item_system.find_sticker_kit(sticker.kit)) return false;
        if(s.keychain.active() && !g_econ_item_system.find_keychain(s.keychain.id)) return false;
    }
    return true;
}

// Save values, never copies of engine-owned containers or allocation pointers.
struct saved_item {
    std::uintptr_t entity{},iv{},pawn{};
    std::uint32_t handle{},pawn_handle{};
    std::uint32_t override_account{};
    bool glove{},knife{};
    std::uint16_t def{};
    int paint{};
    cosmetics::saved_attributes attributes;
    struct field {std::uintptr_t address{}; std::vector<std::byte> value;};
    std::vector<field> fields;
    template<class T> bool save(std::uintptr_t address) {
        const auto value=memory::safe_read<T>(address);
        if(!value) return false;
        field f{address,std::vector<std::byte>(sizeof(T))};
        std::memcpy(f.value.data(),&*value,sizeof(T));fields.push_back(std::move(f));return true;
    }
    bool capture() {
        def=memory::safe_read<std::uint16_t>(iv+SCHEMA("C_EconItemView","m_iItemDefinitionIndex"_hash)).value_or(0);
        if((!def && !glove) || !cosmetics::capture(iv,attributes)) return false;
        if(!save<std::uint16_t>(iv+SCHEMA("C_EconItemView","m_iItemDefinitionIndex"_hash)) ||
           !save<std::uint64_t>(iv+SCHEMA("C_EconItemView","m_iItemID"_hash)) ||
           !save<std::uint32_t>(iv+SCHEMA("C_EconItemView","m_iItemIDHigh"_hash)) ||
           !save<std::uint32_t>(iv+SCHEMA("C_EconItemView","m_iItemIDLow"_hash)) ||
           !save<std::uint32_t>(iv+SCHEMA("C_EconItemView","m_iAccountID"_hash)) ||
           !save<bool>(iv+SCHEMA("C_EconItemView","m_bInitialized"_hash)) ||
           !save<bool>(iv+SCHEMA("C_EconItemView","m_bDisallowSOC"_hash)) ||
           !save<bool>(iv+SCHEMA("C_EconItemView","m_bRestoreCustomMaterialAfterPrecache"_hash))) return false;
        if(glove) return true;
        paint=memory::safe_read<int>(entity+SCHEMA("C_EconEntity","m_nFallbackPaintKit"_hash)).value_or(0);
        return save<int>(entity+SCHEMA("C_EconEntity","m_nFallbackPaintKit"_hash)) &&
            save<int>(entity+SCHEMA("C_EconEntity","m_nFallbackSeed"_hash)) &&
            save<float>(entity+SCHEMA("C_EconEntity","m_flFallbackWear"_hash)) &&
            save<int>(entity+SCHEMA("C_EconEntity","m_nFallbackStatTrak"_hash));
    }
    void restore() {
        if(systems::g_entities.lookup(glove?pawn_handle:handle)!=entity) return;
        // A newer native inventory update owns the item if our marker is gone.
        const auto live_id=memory::safe_read<std::uint64_t>(iv+SCHEMA("C_EconItemView","m_iItemID"_hash)).value_or(0);
        if(!is_item(live_id) || static_cast<std::uint32_t>(live_id >> 16)!=override_account) return;
        if(!cosmetics::restore(iv,attributes)) return;
        for(const auto& f:fields) for(std::size_t i=0;i<f.value.size();++i)
            if(!memory::safe_write<std::byte>(f.address+i,f.value[i])) return;
        if(glove) {
            memory::safe_write<bool>(pawn+SCHEMA("C_CSPlayerPawn","m_bNeedToReApplyGloves"_hash),true);
            memory::call_vfunc<void>(pawn,10,1);return;
        }
        if(knife) {
            // Restore subclass and model through the same native resolver as knives.
            knives restorer; restorer.refresh_restored(entity,iv,def,paint);
        } else {guns restorer;restorer.refresh_restored(entity,paint);}
        cosmetics::add_keychain_entity(entity,iv);
    }
};
struct player_state {
    systems::local::snapshot target;
    std::uint32_t pawn_handle{};
    std::optional<float> spawn;
    bool ready{};
    bool hands_ready{};
    std::vector<std::uint32_t> weapon_handles;
    skin_map skins;
    guns weapons; gloves hands; knives knife;
    std::unordered_map<std::uint32_t,saved_item> originals;
    void restore() {for(auto& [id,item]:originals)item.restore();originals.clear();}
};
std::unordered_map<std::uint64_t,player_state> players;
struct validation {skin_map map; bool valid{}; std::size_t catalog_size{};};
std::unordered_map<std::uint64_t,validation> validations;

bool wants(const skin_map& skins,std::uint16_t def) {
    const auto* item=g_econ_item_system.find_def(def);
    if(!item) return false;
    if(item->category==econ_item_system::item_category::gun)return skins.contains(def);
    return std::any_of(skins.begin(),skins.end(),[&](const auto& entry){
        const auto* selected=g_econ_item_system.find_def(entry.first);
        return selected && selected->category==item->category;});
}
bool capture_items(player_state& p) {
    bool ready=true;
    p.weapon_handles.clear();
    p.hands_ready=false;
    std::unordered_map<std::uint32_t,saved_item> current;
    const auto pawn=p.target.pawn;
    auto add=[&](std::uint32_t handle,std::uintptr_t entity,bool glove) {
        if(!entity)return;
        if(current.contains(handle))return;
        if(!glove) {
            const auto owner=memory::safe_read<std::uint32_t>(entity+SCHEMA("C_BaseEntity","m_hOwnerEntity"_hash)).value_or(0);
            if(!owner || systems::g_entities.lookup(owner)!=pawn)return;
        }
        const auto iv=glove?pawn+SCHEMA("C_CSPlayerPawn","m_EconGloves"_hash):
            entity+SCHEMA("C_EconEntity","m_AttributeManager"_hash)+SCHEMA("C_AttributeContainer","m_Item"_hash);
        const auto def=memory::safe_read<std::uint16_t>(iv+SCHEMA("C_EconItemView","m_iItemDefinitionIndex"_hash)).value_or(0);
        // Default gloves may have no definition until the first override.
        const auto glove_wanted=glove && std::any_of(p.skins.begin(),p.skins.end(),[](const auto& entry){
            const auto* d=g_econ_item_system.find_def(entry.first);return d && d->category==econ_item_system::item_category::glove;});
        if(!glove_wanted && !wants(p.skins,def))return;
        if(auto old=p.originals.find(handle);old!=p.originals.end() && old->second.entity==entity) {
            const auto live_id=memory::safe_read<std::uint64_t>(iv+SCHEMA("C_EconItemView","m_iItemID"_hash));
            if(live_id && is_item(*live_id)) {
                current.emplace(handle,std::move(old->second));p.originals.erase(old);return;
            }
            // A fresh server inventory snapshot supersedes the saved baseline.
            p.originals.erase(old);
        }
        saved_item item;item.entity=entity;item.iv=iv;item.pawn=pawn;item.handle=handle;item.pawn_handle=p.pawn_handle;item.glove=glove;
        item.override_account=static_cast<std::uint32_t>(memory::safe_read<std::uint64_t>(p.target.controller+SCHEMA("CBasePlayerController","m_steamID"_hash)).value_or(0));
        const auto* d=g_econ_item_system.find_def(def);item.knife=d && d->category==econ_item_system::item_category::knife;
        if(item.capture())current.emplace(handle,std::move(item));else ready=false;
    };
    add(0xffffffffu,pawn,true);
    const auto services=memory::safe_read<std::uintptr_t>(pawn+SCHEMA("C_BasePlayerPawn","m_pWeaponServices"_hash)).value_or(0);
    if(services) {
        const auto active=memory::safe_read<std::uint32_t>(services+SCHEMA("CPlayer_WeaponServices","m_hActiveWeapon"_hash)).value_or(0);
        if(active && active!=0xffffffffu)add(active,systems::g_entities.lookup(active),false);
        const auto base=services+SCHEMA("CPlayer_WeaponServices","m_hMyWeapons"_hash);
        const auto count=memory::safe_read<int>(base).value_or(-1);
        const auto data=memory::safe_read<std::uintptr_t>(base+8).value_or(0);
        if(count<0 || count>64 || (count && !data)) ready=false;
        else for(int i=0;i<count;++i) {
            const auto value=memory::safe_read<std::uint32_t>(data+i*4);
            if(!value){ready=false;break;}
            const auto handle=*value;
            if(handle && handle!=0xffffffffu)add(handle,systems::g_entities.lookup(handle),false);
        }
    }
    // The active handle and owner cache also cover incomplete/dormant weapon lists.
    for(const auto& item:systems::g_entities.get_by_type(systems::entities::type::item)) {
        if(!item.ptr || !item.handle_known || systems::g_entities.lookup(item.handle)!=item.ptr)continue;
        const auto owner=memory::safe_read<std::uint32_t>(item.ptr+SCHEMA("C_BaseEntity","m_hOwnerEntity"_hash)).value_or(0);
        if(owner && systems::g_entities.lookup(owner)==pawn)add(item.handle,item.ptr,false);
    }
    for(auto& [handle,item]:p.originals)item.restore();
    p.originals=std::move(current);
    for(const auto& [handle,item]:p.originals) {
        if(item.glove)p.hands_ready=true;
        else p.weapon_handles.push_back(handle);
    }
    return ready;
}
}

const char* status() {
    switch(state.load()) {
    case connection::off:return "Disconnected";
    case connection::login:return "Login required";
    case connection::waiting:return "Waiting for a match";
    case connection::connecting:return "Connecting...";
    case connection::connected:return "Connected";
    case connection::unavailable:return "Server update required";
    default:return "Reconnecting...";
    }
}
bool participant(std::uint64_t id) {
    std::lock_guard lock{mutex};
    if(!received)return false;
    const auto it=received->find(id);
    return clock::now()-received_at<std::chrono::seconds{10} && it!=received->end() && it->second.badge;
}
std::string agent_model(std::uint64_t id,int team) {
    if(!settings::g_misc.synchronization.value || (team!=2 && team!=3))return {};
    std::int16_t def{};
    {
        std::lock_guard lock{mutex};
        if(!received || clock::now()-received_at>=std::chrono::seconds{10})return {};
        const auto peer=received->find(id);if(peer==received->end())return {};
        def=peer->second.items.agent(team);
    }
    const auto* item=g_econ_item_system.find_def(def);
    if(!item || item->category!=econ_item_system::item_category::agent ||
        (item->team() && item->team()!=team))return {};
    // The network sends a catalog ID, never a filesystem/model path.
    return item->model_player;
}
bool skin(std::uint32_t account,std::uint16_t def,settings::changer::applied_skin& out) {
    std::lock_guard lock{mutex};
    // Color callbacks can be on material workers. Publish only the game-validated map.
    extern std::unordered_map<std::uint32_t,skin_map> palettes;
    const auto peer=palettes.find(account);if(peer==palettes.end())return false;
    const auto entry=peer->second.find(static_cast<std::int16_t>(def));if(entry==peer->second.end())return false;
    out=entry->second;return true;
}
std::unordered_map<std::uint32_t,skin_map> palettes;
bool peer_accessories(std::uint64_t id,accessories& out) {
    if(!settings::g_misc.synchronization.value)return false;
    std::lock_guard lock{mutex};
    if(!received || clock::now()-received_at>=std::chrono::seconds{10})return false;
    const auto peer=received->find(id);
    if(peer==received->end() || !peer->second.items.acc.any())return false;
    out=peer->second.items.acc;return true;
}
namespace {
float bounded(float value,float fallback,float low,float high) {return std::isfinite(value)?std::clamp(value,low,high):fallback;}
accessory_fit fit_of(const settings::esp::local_accessories::fit& f) {
    return {bounded(f.scale.value,1.f,.25f,3.f),bounded(f.height.value,0.f,-15.f,15.f),bounded(f.forward.value,0.f,-15.f,15.f),
        bounded(f.side.value,0.f,-15.f,15.f),bounded(f.pitch.value,0.f,-180.f,180.f),bounded(f.yaw.value,0.f,-180.f,180.f),bounded(f.roll.value,0.f,-180.f,180.f)};
}
// The local hat/eyewear selection, published so other amphs users render it.
std::optional<accessories> local_accessories() {
    const auto& cfg=settings::g_esp.m_local_accessories;
    if(!cfg.enabled.value)return std::nullopt;
    accessories a{std::clamp(cfg.hat.value,0,63),std::clamp(cfg.eyewear.value,0,63),fit_of(cfg.hat_fit),fit_of(cfg.eyewear_fit)};
    if(!a.any())return std::nullopt;
    return a;
}
}

void tick(int stage) {
    std::lock_guard game_lock{game_mutex};
    if(terminated)return;
    // 2026-11-10: Synchronization e o icone no placar sairam do popup da conta
    // (pedido do dono). Sem controle na tela, uma config antiga com eles ligados
    // nao pode manter a conexao nem o icone: ficam sempre desligados. O resto do
    // tick segue rodando so pra derrubar a sessao que estiver aberta.
    settings::g_misc.synchronization.value=false;
    settings::g_misc.amphs_badge.value=false;
    const auto local=systems::g_local.get();
    const bool enabled=settings::g_misc.synchronization.value;
    const auto id=local.controller?memory::safe_read<std::uint64_t>(local.controller+SCHEMA("CBasePlayerController","m_steamID"_hash)).value_or(0):0;
    if(stage==6) {
        const auto now=clock::now();
        if(enabled!=was_enabled || id!=self_id) {
            std::lock_guard lock{mutex};++epoch;received.reset();received_at={};palettes.clear();outgoing={};
            if(was_enabled && self_id) outgoing={nlohmann::json{{"version",2},{"action","leave"},{"steam_id",std::to_string(self_id)}}.dump(),session::api_token(),epoch,false};
            submitted_at={};was_enabled=enabled;self_id=id;
            state=!enabled?connection::off:connection::connecting;
        }
        const auto controllers=systems::g_entities.get_by_type(systems::entities::type::player);
        if(enabled)changer::loadout::touch(); // Keep the native bridge alive with the menu closed.
        if(enabled && now-submitted_at>=std::chrono::milliseconds{500}) {
            const auto token=session::api_token();
            if(token.empty())state=connection::login;
            else if(!id || !local.is_valid())state=connection::waiting;
            else {
                auto roster=nlohmann::json::array();
                for(const auto& c:controllers)if(c.ptr) {
                    const auto sid=memory::safe_read<std::uint64_t>(c.ptr+SCHEMA("CBasePlayerController","m_steamID"_hash)).value_or(0);
                    if(sid!=id && steam_id(std::to_string(sid)) && roster.size()<64)roster.push_back(std::to_string(sid));
                }
                const auto inventory=changer::loadout::get();
                // Never publish an unavailable inventory as an intentional unequip.
                if(!inventory.valid) {
                    std::lock_guard lock{mutex};outgoing={};state=connection::waiting;
                } else {
                const auto kind_of=[](std::int16_t def,int team) {
                    const auto* item=g_econ_item_system.find_def(def);
                    if(!item || (item->team() && item->team()!=team))return 0;
                    using cat=econ_item_system::item_category;
                    return item->category==cat::gun?1:item->category==cat::knife?2:item->category==cat::glove?3:item->category==cat::agent?4:0;
                };
                auto snapshot=inventory_snapshot(inventory,kind_of,equipment::local_skin);
                for(int team:{3,2})
                    apply_overrides(snapshot,team,settings::g_changer.skins.for_team(team),
                        team==3?settings::g_changer.agents.ct_def:settings::g_changer.agents.t_def,kind_of);
                static nlohmann::json last_snapshot;
                if(snapshot!=last_snapshot) {
                    last_snapshot=snapshot;
                    diag::writef(diag::level::info,"[synchronization] publish inventory ct=%zu t=%zu agents=%d/%d painted=%s",snapshot["ct"].size(),snapshot["t"].size(),snapshot["agents"]["ct"].get<int>(),snapshot["agents"]["t"].get<int>(),painted(snapshot).c_str());
                }
                auto published=snapshot;
                if(const auto acc=local_accessories())published["acc"]=encode_accessories(*acc);
                const auto body=nlohmann::json{{"version",2},{"action","exchange"},{"steam_id",std::to_string(id)},
                    {"badge",settings::g_misc.amphs_badge.value},{"roster",roster},{"loadout",published}}.dump();
                std::lock_guard lock{mutex};outgoing={body,token,epoch,true};
                if(!worker.joinable()){stopping=false;worker=std::thread(run);}
                }
            }
            submitted_at=now;
        }
        std::shared_ptr<const peer_map> peers;
        {std::lock_guard lock{mutex};if(enabled && now-received_at<std::chrono::seconds{10})peers=received;}
        std::erase_if(validations,[&](const auto& v){return !peers || !peers->contains(v.first);});
        // Retain the original changer's native render/lifecycle gates. Transport
        // can continue during a cinematic, but engine material work must wait.
        const bool render_ready=local.is_valid() && systems::g_view.has_camera() && !systems::g_local.is_in_cinematic();
        static clock::time_point last_diagnostic{};
        const bool diagnostic=enabled && now-last_diagnostic>=std::chrono::seconds{10};
        if(diagnostic) {
            last_diagnostic=now;
            diag::writef(diag::level::info,"[synchronization] runtime inventory=%d local=%d camera=%d cinematic=%d controllers=%zu peers=%zu",changer::loadout::get().valid,local.is_valid(),systems::g_view.has_camera(),systems::g_local.is_in_cinematic(),controllers.size(),peers?peers->size():0);
        }
        if(!render_ready)return;
        // Reconcile transfers before applying ANY recipient. Otherwise iteration
        // order can let the new owner capture the previous owner's override.
        for(auto it=players.begin();it!=players.end();) {
            auto& p=it->second;
            if(!peers || !peers->contains(it->first)) {
                p.restore();
                {std::lock_guard lock{mutex};palettes.erase(static_cast<std::uint32_t>(it->first));}
                it=players.erase(it);continue;
            }
            for(auto item=p.originals.begin();item!=p.originals.end();) {
                if(item->second.glove){++item;continue;}
                const auto owner=memory::safe_read<std::uint32_t>(item->second.entity+SCHEMA("C_BaseEntity","m_hOwnerEntity"_hash));
                if(owner && systems::g_entities.lookup(*owner)!=p.target.pawn) {
                    item->second.restore();item=p.originals.erase(item);
                } else ++item;
            }
            ++it;
        }
        std::unordered_set<std::uint64_t> live;
        for(const auto& controller:controllers) {
            if(!controller.ptr || controller.ptr==local.controller)continue;
            const auto sid=memory::safe_read<std::uint64_t>(controller.ptr+SCHEMA("CBasePlayerController","m_steamID"_hash)).value_or(0);
            if(!peers)break;
            const auto peer=peers->find(sid);if(peer==peers->end())continue;
            const auto handle=memory::safe_read<std::uint32_t>(controller.ptr+SCHEMA("CBasePlayerController","m_hPawn"_hash)).value_or(0);
            const auto pawn=systems::g_entities.lookup(handle);
            if(diagnostic)diag::writef(diag::level::info,"[synchronization] peer match pawn=%d ct=%zu t=%zu",pawn!=0,peer->second.items.ct.size(),peer->second.items.t.size());
            if(!pawn)continue;
            const auto team=memory::safe_read<int>(pawn+SCHEMA("C_BaseEntity","m_iTeamNum"_hash)).value_or(0);
            if((team!=2 && team!=3) || memory::safe_read<int>(pawn+SCHEMA("C_BaseEntity","m_iHealth"_hash)).value_or(0)<=0)continue;
            const auto& map=peer->second.items.for_team(team);
            auto check=validations.find(sid);
            const auto catalog_size=g_econ_item_system.skins().size();
            if(check==validations.end() || check->second.map!=map || check->second.catalog_size!=catalog_size) {
                check=validations.insert_or_assign(sid,validation{map,catalog_valid(map),catalog_size}).first;
                if(!check->second.valid) diag::writef(diag::level::info,"[synchronization] rejected incompatible loadout (team=%d items=%zu)",team,map.size());
            }
            if(!check->second.valid)continue;
            live.insert(sid);
            auto& p=players[sid];
            const auto spawn=memory::safe_read<float>(pawn+SCHEMA("C_CSPlayerPawnBase","m_flLastSpawnTimeIndex"_hash));
            if(p.pawn_handle!=handle || p.spawn!=spawn || p.target.team!=team) {p.restore();p=player_state{};}
            const bool changed=!p.ready || p.skins!=map;
            p.pawn_handle=handle;p.spawn=spawn;p.target={};p.target.pawn=pawn;p.target.controller=controller.ptr;p.target.team=team;p.target.is_alive=true;
            if(changed) {
                // Preserve the native baseline and refresh timers across palette edits.
                // capture_items restores only items no longer selected or owned.
                p.skins=map;
                std::lock_guard lock{mutex};palettes[static_cast<std::uint32_t>(sid)]=map;
            }
            const bool captured=capture_items(p);
            p.ready=true;
            if(changed)diag::writef(diag::level::info,"[synchronization] applying team=%d selected=%zu weapons=%zu gloves=%d complete=%d",team,map.size(),p.weapon_handles.size(),p.hands_ready,captured);
            // A glove that cannot be snapshotted must not block valid weapons.
            // Only handles with a saved baseline may be changed by the remote pass.
            p.weapons.update_player(p.target,p.skins,p.weapon_handles);
        }
        for(auto it=players.begin();it!=players.end();) {
            if(live.contains(it->first)){++it;continue;}
            it->second.restore();
            {std::lock_guard lock{mutex};palettes.erase(static_cast<std::uint32_t>(it->first));}
            it=players.erase(it);
        }
    } else if(stage==7) for(auto& [id,p]:players) {
        if(!local.is_valid() || !systems::g_view.has_camera() || systems::g_local.is_in_cinematic())break;
        if(!p.ready || systems::g_entities.lookup(p.pawn_handle)!=p.target.pawn)continue;
        if(p.hands_ready)p.hands.update_player(p.target,p.skins);
        p.knife.update_player(p.target,p.skins,p.weapon_handles);
    }
}
void level_shutdown() {
    std::lock_guard game_lock{game_mutex};
    // Level teardown invalidates entity ownership: discard snapshots without touching them.
    players.clear();validations.clear();
    std::lock_guard lock{mutex};++epoch;received.reset();palettes.clear();received_at={};outgoing={};submitted_at={};self_id=0;
    state=settings::g_misc.synchronization.value?connection::waiting:connection::off;
}
void shutdown() {
    std::lock_guard game_lock{game_mutex};terminated=true;
    {std::lock_guard lock{mutex};stopping=true;outgoing={};++epoch;}
    wake.notify_all();if(worker.joinable())worker.join();
    for(auto& [id,p]:players)p.restore();players.clear();validations.clear();
    std::lock_guard lock{mutex};received.reset();palettes.clear();state=connection::off;
}
}

namespace features::changer {
void guns::refresh_restored(std::uintptr_t weapon,int paint) {m_remote=true;rebuild_paint(weapon,0,1,0,g_econ_item_system.find_paint_kit(paint));}
void knives::refresh_restored(std::uintptr_t weapon,std::uintptr_t iv,std::uint16_t def,int paint) {m_remote=true;update_model(weapon,iv,def);rebuild_paint(weapon,0,0,g_econ_item_system.find_paint_kit(paint));}
}
