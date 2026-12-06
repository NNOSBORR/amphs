#include <pch/pch.hpp>
#include <core/features/misc/region_changer.hpp>
#include <external/config.hpp>
#include <utilities/manual_resolver/manual_resolver.hpp>
#include <condition_variable>
#include <fstream>
#include <set>
#include <thread>
#include <winhttp.h>
#include <shellapi.h>
#pragma comment(lib,"winhttp.lib")
#pragma comment(lib,"shell32.lib")
#pragma comment(lib,"advapi32.lib")

namespace features::misc::region_changer {
namespace {
using clock=std::chrono::steady_clock;
constexpr std::string_view k_rule_prefix="amphs_region_";
constexpr std::size_t k_max_response=4*1024*1024;

enum class job {none,refresh,refetch,apply,unblock};

std::mutex mutex;
std::condition_variable wake;
std::thread worker;
std::atomic<bool> stopping{};
job pending{job::none};
std::vector<bool> pending_allowed;
snapshot data;
std::atomic<std::uint64_t> versions{};
bool config_loaded{};

void bump_list() {++data.list_version;versions.fetch_add(1);}
void bump_ping() {++data.ping_version;versions.fetch_add(1);}
void set_status(state s,std::string message) {
    std::lock_guard lock(mutex);data.status=s;data.message=std::move(message);bump_list();
}

// ─── SDR config ─────────────────────────────────────────────────────────────
struct internet_handle {
    HINTERNET value{};
    ~internet_handle(){if(value) WinHttpCloseHandle(value);}
};

bool download_config(std::string& body,std::string& error) {
    internet_handle session{WinHttpOpen(L"amphs-region/1.0",WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0)};
    if(!session.value) {error="network init failed";return false;}
    WinHttpSetTimeouts(session.value,5000,5000,5000,8000);
    internet_handle connection{WinHttpConnect(session.value,L"api.steampowered.com",INTERNET_DEFAULT_HTTPS_PORT,0)};
    if(!connection.value) {error="steam api unreachable";return false;}
    internet_handle request{WinHttpOpenRequest(connection.value,L"GET",L"/ISteamApps/GetSDRConfig/v1/?appid=730",
        nullptr,WINHTTP_NO_REFERER,WINHTTP_DEFAULT_ACCEPT_TYPES,WINHTTP_FLAG_SECURE)};
    if(!request.value) {error="request failed";return false;}
    if(!WinHttpSendRequest(request.value,WINHTTP_NO_ADDITIONAL_HEADERS,0,WINHTTP_NO_REQUEST_DATA,0,0,0) ||
        !WinHttpReceiveResponse(request.value,nullptr)) {error="network/tls error";return false;}
    DWORD status{},size=sizeof(status);
    if(!WinHttpQueryHeaders(request.value,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX,&status,&size,WINHTTP_NO_HEADER_INDEX) || status!=200) {
        error="steam api http "+std::to_string(status);return false;
    }
    const auto deadline=clock::now()+std::chrono::seconds(15);
    for(;;) {
        char buffer[16384];DWORD read{};
        if(clock::now()>deadline) {error="response timed out";return false;}
        if(!WinHttpReadData(request.value,buffer,sizeof(buffer),&read)) {error="incomplete response";return false;}
        if(!read) break;
        if(body.size()+read>k_max_response) {error="response too large";return false;}
        body.append(buffer,read);
    }
    return true;
}

// "Alibaba Cloud Chengdu - Mobile (China)" -> "Chengdu (China)": varios pops
// no mesmo lugar (provedor/operadora/bairro) viram uma regiao so no menu.
std::string group_label(std::string desc) {
    for(const std::string_view prefix:{"Alibaba Cloud ","Tencent ","Datapacket ","Hetzner "})
        if(desc.starts_with(prefix)) desc.erase(0,prefix.size());
    if(const auto dash=desc.find(" - ");dash!=std::string::npos) {
        const auto paren=desc.find(" (",dash);
        desc.erase(dash,paren==std::string::npos?std::string::npos:paren-dash);
    }
    return desc;
}
std::string slug(std::string_view label) {
    std::string out;
    for(const unsigned char c:label) if(std::isalnum(c)) out.push_back(static_cast<char>(std::tolower(c)));
    return out.substr(0,40);
}
bool valid_ipv4(const std::string& ip) {
    if(ip.empty() || ip.size()>15) return false;
    int dots{};
    for(const char c:ip) {if(c=='.') ++dots;else if(c<'0' || c>'9') return false;}
    return dots==3;
}
bool valid_code(const std::string& code) {
    return code.size()>=3 && code.size()<=4 &&
        std::all_of(code.begin(),code.end(),[](unsigned char c){return std::islower(c) || std::isdigit(c);});
}

bool parse_config(const std::string& body,std::vector<region>& out,std::string& error) {
    try {
        const auto j=nlohmann::json::parse(body);
        const auto pops=j.find("pops");
        if(pops==j.end() || !pops->is_object()) {error="config without pops";return false;}
        std::vector<region> groups;
        for(const auto& [code,pop]:pops->items()) {
            if(!valid_code(code) || !pop.is_object()) continue;
            const auto relays=pop.find("relays");
            if(relays==pop.end() || !relays->is_array() || relays->empty()) continue; // sem relay = nada a bloquear
            const auto label=group_label(pop.value("desc",code));
            const auto key=slug(label);
            if(key.empty()) continue;
            auto it=std::find_if(groups.begin(),groups.end(),[&](const region& r){return r.key==key;});
            if(it==groups.end()) {groups.push_back({key,label});it=groups.end()-1;}
            it->codes.push_back(code);
            for(const auto& relay:*relays) {
                if(!relay.is_object() || !relay.contains("ipv4") || !relay["ipv4"].is_string()) continue;
                auto ip=relay["ipv4"].get<std::string>();
                if(valid_ipv4(ip) && std::find(it->ips.begin(),it->ips.end(),ip)==it->ips.end()) it->ips.push_back(std::move(ip));
            }
        }
        std::erase_if(groups,[](const region& r){return r.ips.empty();});
        if(groups.empty() || groups.size()>256) {error="unexpected relay list";return false;}
        out=std::move(groups);
        return true;
    } catch(...) {error="bad config json";return false;}
}

// ─── firewall ───────────────────────────────────────────────────────────────
// As regras do netsh ficam serializadas no registro ("...|Active=TRUE|...|Name=x|"),
// e essa chave e legivel por usuario comum — da pra saber o estado sem UAC.
std::set<std::string> read_blocked() {
    std::set<std::string> out;
    HKEY key{};
    if(RegOpenKeyExW(HKEY_LOCAL_MACHINE,L"SYSTEM\\CurrentControlSet\\Services\\SharedAccess\\Parameters\\FirewallPolicy\\FirewallRules",
        0,KEY_READ,&key)!=ERROR_SUCCESS) return out;
    DWORD max_name{},max_data{};
    RegQueryInfoKeyW(key,nullptr,nullptr,nullptr,nullptr,nullptr,nullptr,nullptr,&max_name,&max_data,nullptr,nullptr);
    std::wstring name(max_name+2,L'\0');
    std::vector<wchar_t> value(max_data/sizeof(wchar_t)+2);
    const std::wstring marker=L"|Name="+std::wstring(k_rule_prefix.begin(),k_rule_prefix.end());
    for(DWORD i=0;i<100000;++i) {
        DWORD name_len=static_cast<DWORD>(name.size()),type{},data_len=static_cast<DWORD>((value.size()-1)*sizeof(wchar_t));
        const auto status=RegEnumValueW(key,i,name.data(),&name_len,nullptr,&type,reinterpret_cast<BYTE*>(value.data()),&data_len);
        if(status==ERROR_NO_MORE_ITEMS) break;
        if(status!=ERROR_SUCCESS || type!=REG_SZ) continue;
        value[std::min<std::size_t>(data_len/sizeof(wchar_t),value.size()-1)]=L'\0';
        const std::wstring_view rule{value.data()};
        const auto at=rule.find(marker);
        if(at==std::wstring_view::npos || rule.find(L"|Active=TRUE|")==std::wstring_view::npos) continue;
        const auto begin=at+marker.size();
        const auto end=rule.find(L'|',begin);
        std::string rule_key;
        for(const auto c:rule.substr(begin,end==std::wstring_view::npos?std::wstring_view::npos:end-begin))
            if(c<128 && std::isalnum(static_cast<int>(c))) rule_key.push_back(static_cast<char>(c));
        if(!rule_key.empty()) out.insert(rule_key);
    }
    RegCloseKey(key);
    return out;
}

// netsh precisa de admin e o cs2 roda sem. Um .cmd com tudo e um unico runas:
// o Windows mostra o prompt UAC uma vez por apply.
bool run_elevated(const std::string& script,std::string& error) {
    wchar_t temp[MAX_PATH]{};
    if(!GetTempPathW(MAX_PATH,temp)) {error="no temp dir";return false;}
    const std::wstring path=std::wstring(temp)+L"amphs_region.cmd";
    {
        std::ofstream file(path,std::ios::binary|std::ios::trunc);
        if(!file) {error="cannot write script";return false;}
        file<<script;
    }
    wchar_t cmd[MAX_PATH]{};
    GetSystemDirectoryW(cmd,MAX_PATH);
    const std::wstring exe=std::wstring(cmd)+L"\\cmd.exe";
    const std::wstring params=L"/c \"\""+path+L"\"\"";
    SHELLEXECUTEINFOW info{sizeof(info)};
    info.fMask=SEE_MASK_NOCLOSEPROCESS|SEE_MASK_FLAG_NO_UI;
    info.lpVerb=L"runas";
    info.lpFile=exe.c_str();
    info.lpParameters=params.c_str();
    info.nShow=SW_HIDE;
    const bool started=ShellExecuteExW(&info) && info.hProcess;
    if(!started) {
        error=GetLastError()==ERROR_CANCELLED?"admin prompt cancelled":"could not start netsh ("+std::to_string(GetLastError())+")";
        DeleteFileW(path.c_str());
        return false;
    }
    // espera fatiada: um UAC ignorado nao pode segurar o unload
    auto wait=WAIT_TIMEOUT;
    for(int i=0;i<450 && wait==WAIT_TIMEOUT && !stopping;++i) wait=WaitForSingleObject(info.hProcess,200);
    DWORD code=1;
    GetExitCodeProcess(info.hProcess,&code);
    CloseHandle(info.hProcess);
    DeleteFileW(path.c_str());
    if(wait!=WAIT_OBJECT_0) {error="netsh timed out";return false;}
    if(code!=0) {error="netsh failed ("+std::to_string(code)+")";return false;}
    return true;
}

std::string delete_line(const std::string& key) {
    return "netsh advfirewall firewall delete rule name=\""+std::string(k_rule_prefix)+key+"\" >nul 2>&1\r\n";
}

// ─── ping (ISteamNetworkingUtils do jogo) ──────────────────────────────────
// O steamnetworkingsockets.dll do CS2 e anterior ao header publico atual: NAO tem
// InitRelayNetworkAccess, entao tudo anda -1 (7 CheckPingDataUpToDate,
// 8 GetPingToDataCenter, 10 GetPOPCount, 11 GetPOPList). Indice errado aqui nao
// e so "valor lixo": a funcao pega o lock global do SDR, estoura com argumento
// lixo e o lock fica preso — o jogo inteiro congela (2026-09-28). Por isso so
// chama se o comeco de cada funcao bater com o disasm conferido; senao, sem ping.
using lib_fn=void*(*)();
using check_fn=bool(*)(void*,float);
using ping_fn=int(*)(void*,std::uint32_t,std::uint32_t*);
using count_fn=int(*)(void*);
using list_fn=int(*)(void*,std::uint32_t*,int);

enum class probe {unknown,ok,bad};
probe utils_state{probe::unknown};

constexpr int k_check_index=7,k_ping_index=8,k_count_index=10,k_list_index=11;
struct prologue {int index;std::initializer_list<std::uint8_t> bytes;};
const prologue k_prologues[]{
    {k_check_index,{0x40,0x53,0x48,0x83,0xEC,0x30,0x48,0x8B,0xD9,0x0F,0x29,0x74,0x24,0x20}},  // movaps xmm6: float arg
    {k_ping_index,{0x48,0x89,0x5C,0x24,0x18,0x57,0x48,0x83,0xEC,0x20,0x33,0xC9,0x49,0x8B,0xD8}}, // r8 = pViaRelayPoP
    {k_count_index,{0x48,0x83,0xEC,0x28,0x33,0xD2,0x48,0x8D,0x0D}},                           // sem argumentos
    {k_list_index,{0x48,0x89,0x74,0x24,0x10,0x57,0x48,0x83,0xEC,0x20,0x48,0x8B,0xF2,0x41,0x8B,0xF8}}, // rdx list, r8d size
};

std::uint32_t pop_id(const std::string& code) {
    std::uint32_t id=(std::uint32_t(std::uint8_t(code[0]))<<16)|(std::uint32_t(std::uint8_t(code[1]))<<8)|std::uint8_t(code[2]);
    if(code.size()>3) id|=std::uint32_t(std::uint8_t(code[3]))<<24;
    return id;
}
template<class T> T vfunc(void* self,int index) {return reinterpret_cast<T>((*static_cast<void***>(self))[index]);}

bool seh_matches(void* self,int index,const std::uint8_t* bytes,std::size_t size) {
    __try {return std::memcmp((*static_cast<void***>(self))[index],bytes,size)==0;}
    __except(EXCEPTION_EXECUTE_HANDLER) {return false;}
}
void* utils() {
    if(utils_state==probe::bad) return nullptr;
    const auto module=manual_resolver::get_module(L"steamnetworkingsockets.dll");
    if(!module) return nullptr;
    const auto lib=reinterpret_cast<lib_fn>(manual_resolver::get_proc(module,"SteamNetworkingUtils_LibV4"));
    auto u=lib?lib():nullptr;
    if(!u || utils_state==probe::ok) return u;
    for(const auto& p:k_prologues) if(!seh_matches(u,p.index,p.bytes.begin(),p.bytes.size())) {
        utils_state=probe::bad;return nullptr;
    }
    utils_state=probe::ok;
    return u;
}

// Layout ja conferido; ainda assim a lista de POPs do jogo tem que conter os da config.
bool has_known_pops(void* u,const std::vector<region>& regions) {
    const auto count=vfunc<count_fn>(u,k_count_index)(u);
    if(count<=0 || count>1024) return false; // relay network pode nao ter subido ainda
    std::vector<std::uint32_t> list(1024);
    const auto n=std::min(vfunc<list_fn>(u,k_list_index)(u,list.data(),1024),1024);
    if(n<=0) return false;
    int hits{};
    for(const auto& r:regions) for(const auto& c:r.codes)
        if(std::find(list.begin(),list.begin()+n,pop_id(c))!=list.begin()+n) ++hits;
    return hits>=3;
}

void update_pings(bool force) {
    std::vector<region> regions;
    {std::lock_guard lock(mutex);regions=data.regions;}
    auto u=utils();
    if(!u || regions.empty() || !has_known_pops(u,regions)) return;
    if(force) vfunc<check_fn>(u,k_check_index)(u,0.0f);
    std::vector<int> pings;
    for(const auto& r:regions) {
        int best=-1;
        for(const auto& c:r.codes) {std::uint32_t via{};const auto p=vfunc<ping_fn>(u,k_ping_index)(u,pop_id(c),&via);if(p>=0 && p<5000 && (best<0 || p<best)) best=p;}
        pings.push_back(best);
    }
    std::lock_guard lock(mutex);
    if(data.regions.size()!=pings.size()) return;
    bool changed=!data.ping_available;
    data.ping_available=true;
    for(std::size_t i=0;i<pings.size();++i) if(data.regions[i].ping!=pings[i]) {data.regions[i].ping=pings[i];changed=true;}
    if(changed) bump_ping();
}

// ─── jobs ───────────────────────────────────────────────────────────────────
void apply_blocked_flags(const std::set<std::string>& blocked) {
    for(auto& r:data.regions) r.blocked=blocked.contains(r.key);
}

void do_refresh(bool refetch) {
    if(refetch || !config_loaded) {
        set_status(state::loading,"fetching valve relay list...");
        std::string body,error;
        std::vector<region> regions;
        if(!download_config(body,error) || !parse_config(body,regions,error)) {
            set_status(state::failed,error);return;
        }
        {
            std::lock_guard lock(mutex);
            data.regions=std::move(regions);
            data.ping_available=false;
        }
        config_loaded=true;
        update_pings(false);
        std::lock_guard lock(mutex);
        // ordem fixa depois do load: mais perto primeiro, desconhecido no fim
        std::stable_sort(data.regions.begin(),data.regions.end(),[](const region& a,const region& b){
            if((a.ping<0)!=(b.ping<0)) return b.ping<0;
            if(a.ping!=b.ping) return a.ping<b.ping;
            return a.label<b.label;
        });
    }
    const auto blocked=read_blocked();
    std::lock_guard lock(mutex);
    apply_blocked_flags(blocked);
    data.status=state::ready;
    const auto n=std::count_if(data.regions.begin(),data.regions.end(),[](const region& r){return r.blocked;});
    data.message=n?std::to_string(n)+" regions blocked":"no regions blocked";
    bump_list();
}

void do_write(const std::vector<bool>& allowed,bool unblock) {
    set_status(state::applying,"waiting for admin prompt...");
    std::vector<region> regions;
    {std::lock_guard lock(mutex);regions=data.regions;}
    std::string script="@echo off\r\nset FAIL=0\r\n";
    std::set<std::string> removed;
    for(const auto& key:read_blocked()) {script+=delete_line(key);removed.insert(key);}
    for(const auto& r:regions) if(!removed.contains(r.key)) script+=delete_line(r.key);
    int blocked{};
    if(!unblock) for(std::size_t i=0;i<regions.size();++i) {
        if(i<allowed.size() && allowed[i]) continue;
        std::string ips;
        for(const auto& ip:regions[i].ips) {if(!ips.empty()) ips+=',';ips+=ip;}
        script+="netsh advfirewall firewall add rule name=\""+std::string(k_rule_prefix)+regions[i].key+
            "\" dir=out action=block protocol=any remoteip="+ips+" >nul\r\nif errorlevel 1 set FAIL=1\r\n";
        ++blocked;
    }
    script+="exit /b %FAIL%\r\n";
    std::string error;
    const bool ok=run_elevated(script,error);
    const auto now_blocked=read_blocked();
    {
        std::lock_guard lock(mutex);
        apply_blocked_flags(now_blocked);
        data.status=ok?state::ready:state::failed;
        data.message=ok?(unblock || !blocked?std::string("all regions unblocked"):std::to_string(blocked)+" blocked - requeue"):error;
        bump_list();
    }
    // o jogo so descobre que o relay sumiu no proximo ping: forca agora
    if(ok) update_pings(true);
}

void run() {
    std::unique_lock lock(mutex);
    while(!stopping) {
        const bool woke=wake.wait_for(lock,std::chrono::seconds(3),[]{return stopping || pending!=job::none;});
        if(stopping) break;
        const auto current=woke?pending:job::none;
        const auto allowed=pending_allowed;
        pending=job::none;
        lock.unlock();
        try {
            switch(current) {
            case job::refresh: do_refresh(false);break;
            case job::refetch: do_refresh(true);break;
            case job::apply: do_write(allowed,false);break;
            case job::unblock: do_write({},true);break;
            case job::none: if(config_loaded) update_pings(false);break;
            }
        } catch(...) {set_status(state::failed,"region changer error");}
        lock.lock();
    }
}

void post(job j,std::vector<bool> allowed={}) {
    std::lock_guard lock(mutex);
    if(stopping) return;
    if(data.status==state::loading || data.status==state::applying) return;
    pending=j;pending_allowed=std::move(allowed);
    if(!worker.joinable()) worker=std::thread(run);
    wake.notify_all();
}
}

void request_refresh(bool refetch) {post(refetch?job::refetch:job::refresh);}
void apply(const std::vector<bool>& allowed) {post(job::apply,allowed);}
void unblock_all() {post(job::unblock);}

snapshot get() {std::lock_guard lock(mutex);return data;}
std::uint64_t version() {return versions.load();}

void shutdown() {
    {std::lock_guard lock(mutex);stopping=true;}
    wake.notify_all();
    if(worker.joinable()) worker.join();
}
}
