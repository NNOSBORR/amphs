#include <pch/pch.hpp>
#include <core/player_list.hpp>
#include <core/player_reputation.hpp>
#include <external/config.hpp>
#include <condition_variable>
#include <thread>
#include <winhttp.h>
#include <wincred.h>
#pragma comment(lib,"winhttp.lib")

namespace player_reputation {
namespace {
using clock=std::chrono::steady_clock;
struct cached {result value;clock::time_point retry;};
std::mutex mutex;
std::condition_variable wake;
std::unordered_map<std::uint64_t,cached> cache;
std::thread worker;
std::uint64_t pending{}, active{};
bool stopping{};
clock::time_point next_request{};
constexpr std::size_t max_response=1024*1024;
std::string clean(std::string s) {
    if(s.size()>120) s.resize(120);
    for(auto& c:s) if(static_cast<unsigned char>(c)<32 || c==127) c=' ';
    return s;
}
int number(const nlohmann::json& j,const char* key,int max=1000000) {
    const auto it=j.find(key);
    if(it==j.end() || !it->is_number()) return -1;
    const auto n=it->get<double>();
    return std::isfinite(n) && n>=0 && n<=max?static_cast<int>(n):-1;
}
result failure(std::string message) {result r;r.status=state::unavailable;r.message=std::move(message);return r;}
struct internet_handle {
    HINTERNET value{};
    ~internet_handle(){if(value) WinHttpCloseHandle(value);}
};
std::string csrep_key() {
    PCREDENTIALW credential{};
    if(!CredReadW(L"amphs/CSREP",CRED_TYPE_GENERIC,0,&credential)) return {};
    std::string key;
    if(credential->CredentialBlobSize>0 && credential->CredentialBlobSize<=2048)
        key.assign(reinterpret_cast<const char*>(credential->CredentialBlob),credential->CredentialBlobSize);
    CredFree(credential);
    if(std::any_of(key.begin(),key.end(),[](unsigned char c){return c<33 || c>126;})) {
        SecureZeroMemory(key.data(),key.size());return {};
    }
    return key;
}
result fetch(std::uint64_t id) {
    auto key=csrep_key();
    struct secret_scope {std::string& value;~secret_scope(){SecureZeroMemory(value.data(),value.size());}} erase_key{key};
    const bool direct=!key.empty();
    const auto error=[&](std::string message){auto r=failure(std::move(message));r.source=direct?"CSREP v2":"TrustNetwork";return r;};
    internet_handle session{WinHttpOpen(L"amphs-player-list/1.0",WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0)};
    if(!session.value) return error("Network initialization failed");
    if(!WinHttpSetTimeouts(session.value,3000,3000,3000,3000)) return error("Timeout setup failed");
    internet_handle connection{WinHttpConnect(session.value,direct?L"csrep.gg":L"rep.csspanel.dev",INTERNET_DEFAULT_HTTPS_PORT,0)};
    if(!connection.value) return error("Connection unavailable");
    const auto path=std::wstring(direct?L"/api/players/":L"/players/")+std::to_wstring(id);
    internet_handle request{WinHttpOpenRequest(connection.value,L"GET",path.c_str(),nullptr,
        WINHTTP_NO_REFERER,WINHTTP_DEFAULT_ACCEPT_TYPES,WINHTTP_FLAG_SECURE)};
    if(!request.value) return error("Request unavailable");
    DWORD redirects=WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if(!WinHttpSetOption(request.value,WINHTTP_OPTION_REDIRECT_POLICY,&redirects,sizeof(redirects))) return error("Redirect policy setup failed");
    std::wstring headers=L"Accept: application/json";
    if(direct) headers+=L"\r\nX-API-Key: "+std::wstring(key.begin(),key.end());
    const bool sent=WinHttpSendRequest(request.value,headers.c_str(),-1,WINHTTP_NO_REQUEST_DATA,0,0,0);
    SecureZeroMemory(key.data(),key.size());SecureZeroMemory(headers.data(),headers.size()*sizeof(wchar_t));
    if(!sent ||
        !WinHttpReceiveResponse(request.value,nullptr)) return error("Network/TLS error; no verdict");
    DWORD status{}, size=sizeof(status);
    if(!WinHttpQueryHeaders(request.value,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX,&status,&size,WINHTTP_NO_HEADER_INDEX) || status!=200)
        return error("Service unavailable (HTTP "+std::to_string(status)+")");
    std::string body;
    const auto deadline=clock::now()+std::chrono::seconds(8);
    for(;;) {
        char buffer[8192];DWORD read{};
        if(clock::now()>deadline) return error("Response timed out");
        if(!WinHttpReadData(request.value,buffer,sizeof(buffer),&read)) return error("Incomplete response");
        if(!read) break;
        if(body.size()+read>max_response) return error("Response exceeded limit");
        body.append(buffer,read);
    }
    auto result=direct?parse_csrep(id,body):parse(id,body);
    if(direct) result.source="CSREP v2";
    return result;
}
void run() {
    std::unique_lock lock(mutex);
    while(!stopping) {
        wake.wait(lock,[]{return stopping || pending;});
        if(stopping) break;
        if(wake.wait_until(lock,next_request,[]{return stopping;})) break;
        const auto id=pending;pending=0;active=id;
        lock.unlock();
        result response;
        try{response=fetch(id);}catch(...){response=failure("Reputation request failed");}
        lock.lock();active=0;
        const auto success=response.status==state::ready;
        cache[id]={std::move(response),clock::now()+(success?std::chrono::minutes(10):std::chrono::minutes(1))};
        next_request=clock::now()+std::chrono::seconds(2);
    }
}
}
bool has_csrep_key() {
    auto key=csrep_key();const bool has=!key.empty();SecureZeroMemory(key.data(),key.size());return has;
}
result parse_csrep(std::uint64_t id,const std::string& text) {
    if(!player_list::valid_id(id) || text.size()>max_response) return failure("Invalid response identity/size");
    try {
        const auto j=nlohmann::json::parse(text);
        if(j.at("status")!="OK") return failure("CSREP returned an error");
        const auto& p=j.at("result");
        if(!p.is_object() || p.at("id").get<std::string>()!=std::to_string(id)) return failure("Response belongs to another player");
        result r;r.source="CSREP v2";r.provisional=false;
        if(p.value("redacted",false)) {r.status=state::no_data;r.message="Private/redacted profile; no verdict";return r;}
        r.hours=number(p,"cs2_hours");
        if(p.contains("refreshed_at") && p["refreshed_at"].is_string()) r.fetched_at=clean(p["refreshed_at"].get<std::string>());
        if(p.contains("ranks") && p["ranks"].is_object()) for(const auto& [mode,rank]:p["ranks"].items()) {
            if(r.ranks.size()>=8) break;
            if(!rank.is_object()) continue;
            const auto current=number(rank,"current"),peak=number(rank,"peak");
            if(mode=="premier" && current>=0 && current<=100000) r.premier_elo=current;
            if(current>=0 || peak>=0) r.ranks.push_back(clean(mode)+": "+(current>=0?std::to_string(current):"unknown")+
                (peak>=0?" (peak "+std::to_string(peak)+")":""));
        }
        // v2 documents reputation as an opaque object: never invent its keys or a probability.
        if(p.contains("autoflag") && p["autoflag"].is_object()) {
            const auto& flag=p["autoflag"];
            r.autoflag=flag.contains("id") && flag["id"].is_string() && !flag["id"].get<std::string>().empty();
        }
        if(p.contains("autoflag") && !p["autoflag"].is_null() && !p["autoflag"].is_object()) return failure("Unexpected CSREP flag format");
        if(p.contains("bans")) {
            if(!p["bans"].is_array()) return failure("Unexpected CSREP ban format");
            for(const auto& ban:p["bans"]) {
                if(r.factors.size()>=16) break;
                if(ban.contains("deleted_at") && !ban["deleted_at"].is_null()) continue;
                auto label=clean(ban.value("source",std::string{"unknown"}))+" / "+clean(ban.value("type",std::string{"ban"}));
                if(ban.contains("ends_at") && ban["ends_at"].is_string()) label+="; ends "+clean(ban["ends_at"].get<std::string>());
                r.factors.push_back(label);
            }
        }
        r.status=state::ready;return r;
    } catch(...) {return failure("Invalid CSREP v2 response");}
}
result parse(std::uint64_t id,const std::string& text) {
    if(!player_list::valid_id(id) || text.size()>max_response) return failure("Invalid response identity/size");
    try {
        const auto j=nlohmann::json::parse(text);
        if(j.at("steamid").get<std::string>()!=std::to_string(id)) return failure("Response belongs to another player");
        const auto& communities=j.at("communities");
        const auto& csrep=j.at("csrep");
        if(!communities.is_object() || (!csrep.is_null() && !csrep.is_object())) return failure("Invalid response format");
        result r;
        r.communities=static_cast<int>(communities.size());
        const bool profile=csrep.is_object() && !csrep.empty() && !csrep.value("redacted",false);
        if(!profile && communities.empty()) {r.status=state::no_data;r.message="Insufficient data; no verdict";return r;}
        const auto& trust=j.at("trust");
        r.score=number(trust,"score",100);
        r.level=trust.at("level").get<std::string>();
        if(r.score<0 || (r.level!="trusted" && r.level!="neutral" && r.level!="caution" && r.level!="risky"))
            return failure("Invalid reputation score");
        r.provisional=trust.value("provisional",true);
        r.fetched_at=clean(j.at("fetchedAt").get<std::string>());
        if(profile) {
            r.csrep_score=number(csrep,"trust_rating",100);
            r.hours=number(csrep,"cs2_hours");
            r.faceit_elo=number(csrep,"faceit_elo");
            r.premier_elo=number(csrep,"premier_elo");
        }
        const auto& factors=trust.at("calculation").at("factors");
        if(!factors.is_array()) return failure("Invalid score breakdown");
        for(const auto& factor:factors) {
            if(r.factors.size()>=16) break;
            const int count=number(factor,"count");
            if(count>0) r.factors.push_back(clean(factor.at("label").get<std::string>())+" x"+std::to_string(count));
        }
        r.status=state::ready;return r;
    }catch(...){return failure("Invalid reputation response");}
}
result get(std::uint64_t id) {
    const std::scoped_lock lock(mutex);
    const auto it=cache.find(id);return it==cache.end()?result{}:it->second.value;
}
void request(std::uint64_t id) {
    if(!player_list::valid_id(id)) return;
    const std::scoped_lock lock(mutex);
    if(stopping || id==active || id==pending) return;
    const auto it=cache.find(id);
    if(it!=cache.end() && clock::now()<it->second.retry) return;
    if(pending) cache.erase(pending); // only the most recently selected player is queued
    if(cache.size()>=128) {
        auto oldest=cache.end();
        for(auto p=cache.begin();p!=cache.end();++p) if(p->first!=active &&
            (oldest==cache.end() || p->second.retry<oldest->second.retry)) oldest=p;
        if(oldest!=cache.end()) cache.erase(oldest);
    }
    cache[id].value.status=state::loading;pending=id;
    if(!worker.joinable()) {
        try{worker=std::thread(run);}catch(...){pending=0;cache[id]={failure("Worker unavailable"),clock::now()+std::chrono::minutes(1)};return;}
    }
    wake.notify_one();
}
void shutdown() {
    {const std::scoped_lock lock(mutex);stopping=true;pending=0;}
    wake.notify_all();if(worker.joinable()) worker.join();
}
}
