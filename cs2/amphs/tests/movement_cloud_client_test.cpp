#include <external/nlohmann/json.hpp>
#include <utilities/movement_cloud/movement_cloud.hpp>
#include <core/features/movement/recorder_format.hpp>
#include <algorithm>
#include <cassert>
#include <cstring>
#include <cwchar>
#include <deque>
#include <functional>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

using DWORD = unsigned long;
using HINTERNET = void*;
constexpr int WINHTTP_ACCESS_TYPE_DEFAULT_PROXY=0, INTERNET_DEFAULT_HTTPS_PORT=443,
    WINHTTP_FLAG_SECURE=1, WINHTTP_OPTION_REDIRECT_POLICY_NEVER=0, WINHTTP_OPTION_REDIRECT_POLICY=1,
    WINHTTP_QUERY_STATUS_CODE=2, WINHTTP_QUERY_FLAG_NUMBER=4, WINHTTP_QUERY_CONTENT_TYPE=8;
constexpr const wchar_t* WINHTTP_NO_PROXY_NAME=nullptr;
constexpr const wchar_t* WINHTTP_NO_PROXY_BYPASS=nullptr;
constexpr const wchar_t* WINHTTP_NO_REFERER=nullptr;
constexpr const wchar_t** WINHTTP_DEFAULT_ACCEPT_TYPES=nullptr;
namespace fixture {
using json=nlohmann::json;
struct reply {DWORD code{200};std::wstring type{L"application/json"};std::string body;bool fail_read{};};
std::deque<reply> replies;
reply live;
std::size_t cursor{};
int requests{};
int fail_stage{}, live_handles{};
std::vector<std::function<void()>> tasks;
std::string token="test-account-a";
std::function<void()> after_read;
std::string auth_header;
std::vector<json> sent;
bool redirects_disabled{};
struct queued_thread {
    template<class F> explicit queued_thread(F&& fn){tasks.emplace_back(std::forward<F>(fn));}
    void detach(){}
};
void drive() {assert(tasks.size()==1);auto task=std::move(tasks.front());tasks.clear();task();}
void feed(json value) {replies.push_back({200,L"application/json",value.dump(),false});}
json metadata(int id=1) {return {{"id",id},{"name","route"},{"map","de_mirage"},{"duration",1.f/64},
    {"author","Alice"},{"is_public",false},{"owned",true}};}
json library() {return {{"success",true},{"version",1},{"page",1},{"pages",1},{"entries",json::array({metadata()})}};}
std::string route() {
    features::movement::recorder::route r;r.id="route-id";r.name="route";r.map="de_mirage";r.frames.emplace_back();
    return features::movement::recorder::serialize(r);
}
json download() {auto data=metadata();data["data"]=route();return {{"success",true},{"version",1},{"record",data}};}
void expect_status(const char* part) {
    const auto snapshot=movement_cloud::get_snapshot();
    if (snapshot.status.find(part)==std::string::npos)
        std::cerr << "Expected status containing: " << part << "; received: " << snapshot.status << '\n';
    assert(!snapshot.busy);assert(snapshot.status.find(part)!=std::string::npos);
}
}
namespace session {std::string api_token(){return fixture::token;}}
namespace diag {enum class level{info,warning,error};template<class... T>void writef(level,const char*,T...) {}}
DWORD GetLastError(){return 12029;}
HINTERNET WinHttpOpen(const wchar_t*,int,const wchar_t*,const wchar_t*,int){if(fixture::fail_stage==1)return nullptr;++fixture::live_handles;return reinterpret_cast<void*>(1);}
bool WinHttpSetTimeouts(HINTERNET,int,int,int,int){return fixture::fail_stage!=4;}
HINTERNET WinHttpConnect(HINTERNET,const wchar_t*,int,int){if(fixture::fail_stage==2)return nullptr;++fixture::live_handles;return reinterpret_cast<void*>(2);}
HINTERNET WinHttpOpenRequest(HINTERNET,const wchar_t*,const wchar_t*,const wchar_t*,const wchar_t*,const wchar_t**,int){if(fixture::fail_stage==3)return nullptr;++fixture::live_handles;return reinterpret_cast<void*>(3);}
bool WinHttpCloseHandle(HINTERNET){--fixture::live_handles;return true;}
bool WinHttpSetOption(HINTERNET,int,const void*,DWORD){fixture::redirects_disabled=true;return fixture::fail_stage!=5;}
bool WinHttpSendRequest(HINTERNET,const wchar_t* headers,DWORD,void* body,DWORD bytes,DWORD,int){
    if(fixture::fail_stage==6)return false;
    assert(!fixture::replies.empty());fixture::live=std::move(fixture::replies.front());fixture::replies.pop_front();
    fixture::cursor=0;++fixture::requests;fixture::sent.push_back(fixture::json::parse(std::string(static_cast<char*>(body),bytes)));
    const std::wstring h=headers;fixture::auth_header={h.begin(),h.end()};return true;
}
bool WinHttpReceiveResponse(HINTERNET,void*){return fixture::fail_stage!=7;}
bool WinHttpQueryHeaders(HINTERNET,int query,const wchar_t*,void* out,DWORD* size,void*){
    if(fixture::fail_stage==8)return false;
    if(fixture::fail_stage==9&&query==WINHTTP_QUERY_CONTENT_TYPE)return false;
    if(query==(WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER)){*static_cast<DWORD*>(out)=fixture::live.code;return true;}
    const auto bytes=(fixture::live.type.size()+1)*sizeof(wchar_t);if(bytes>*size)return false;
    std::memcpy(out,fixture::live.type.c_str(),bytes);*size=static_cast<DWORD>(bytes);return true;
}
bool WinHttpReadData(HINTERNET,void* out,DWORD bytes,DWORD* read){
    if(fixture::live.fail_read)return false;
    const auto count=std::min<std::size_t>(bytes,fixture::live.body.size()-fixture::cursor);
    std::memcpy(out,fixture::live.body.data()+fixture::cursor,count);fixture::cursor+=count;*read=static_cast<DWORD>(count);
    if(fixture::after_read){auto action=std::move(fixture::after_read);fixture::after_read={};action();}
    return true;
}
#include "movement_cloud_client.inc"

int main(){
    using namespace fixture;
    using movement_cloud::scope;
    movement_cloud::get_snapshot(); // Synchronize the initial account as the cloud panel does.
    movement_cloud::refresh(scope::mine,std::string("bad\xc3",4));expect_status("Invalid movement search");
    assert(tasks.empty()&&requests==0);
    feed(library());movement_cloud::refresh(scope::mine);
    assert(movement_cloud::get_snapshot().busy&&requests==0); // render thread only queued work
    drive();assert(movement_cloud::get_snapshot().entries.size()==1);
    assert(redirects_disabled&&auth_header.find("Authorization: Bearer test-account-a")!=std::string::npos);
    // Scope changes cannot present a stale private list after a failed public request.
    replies.push_back({404,L"text/html","not found"});movement_cloud::refresh(scope::public_routes);drive();
    expect_status("not deployed");assert(movement_cloud::get_snapshot().entries.empty());
    replies.push_back({404,L"application/json",R"({"success":false,"version":1,"error":"Recording unavailable."})"});
    movement_cloud::load(999);drive();expect_status("Recording unavailable");
    for(DWORD status:{401ul,403ul}){replies.push_back({status,L"application/json","{}"});movement_cloud::refresh(scope::mine);drive();expect_status("sign in again");}
    replies.push_back({200,L"text/html","login page"});movement_cloud::refresh(scope::mine);drive();expect_status("content type");
    replies.push_back({200,L"application/json","{"});movement_cloud::refresh(scope::mine);drive();expect_status("Invalid movement");
    std::string nested="0";for(int i=0;i<60;++i)nested="["+nested+"]";
    replies.push_back({200,L"application/json",nested});movement_cloud::refresh(scope::mine);drive();expect_status("nesting");
    replies.push_back({200,L"application/json",std::string(20*1024*1024+1,' ')});movement_cloud::refresh(scope::mine);drive();expect_status("size limit");
    replies.push_back({200,L"application/json","{}",true});movement_cloud::refresh(scope::mine);drive();expect_status("interrupted");
    auto bad=library();bad["version"]=2;feed(bad);movement_cloud::refresh(scope::mine);drive();expect_status("protocol");
    bad=library();bad["entries"][0]["owned"]=false;feed(bad);movement_cloud::refresh(scope::mine);drive();expect_status("visibility");
    bad=library();bad["entries"][0]["duration"]=200;feed(bad);movement_cloud::refresh(scope::mine);drive();expect_status("metadata");
    feed(library());after_read=[] {token="test-account-b";};movement_cloud::refresh(scope::mine);drive();
    expect_status("account changed");assert(movement_cloud::get_snapshot().entries.empty());
    feed(download());movement_cloud::load(1);drive();std::string route_json;
    token="test-account-c";assert(!movement_cloud::take_pending(route_json));
    feed(download());movement_cloud::load(1);drive();assert(movement_cloud::take_pending(route_json)&&!route_json.empty());
    assert(!movement_cloud::take_pending(route_json));
    bad=download();bad["record"]["id"]=2;feed(bad);movement_cloud::load(1);drive();expect_status("Invalid cloud recording");
    bad=download();bad["record"]["data"]=R"({"version":1,"frames":[{}]})";feed(bad);
    movement_cloud::load(1);drive();expect_status("Unsupported");assert(!movement_cloud::take_pending(route_json));
    token.clear();const auto before=requests;movement_cloud::refresh(scope::mine);
    assert(tasks.empty()&&requests==before);expect_status("Sign in");
    token="test-account-d";
    movement_cloud::refresh(scope::mine);token="test-account-e";drive();expect_status("account changed");assert(requests==before);
    movement_cloud::upload("route","de_mirage",1.f/64,"{}");drive();expect_status("Invalid recording");assert(requests==before);
    // Publishing is an explicit user action; mutation then library reload stays on the worker.
    feed({{"success",true},{"version",1},{"id",1}});feed(library());
    const auto private_request=movement_cloud::upload("Unsaved new name","de_mirage",1.f/64,route(),false);assert(private_request&&requests==before);
    assert(movement_cloud::load(4)==0); // Busy rejection has no accepted operation ID.
    drive();expect_status("up to date");
    const auto& uploaded=sent[sent.size()-2];assert(uploaded["name"]=="Unsaved new name"&&uploaded["is_public"]==false);
    assert(json::parse(uploaded["data"].get<std::string>())["name"]=="Unsaved new name");
    auto confirmed=movement_cloud::get_snapshot();
    assert(confirmed.last_operation.request_id==private_request&&confirmed.last_operation.success&&confirmed.last_operation.local_id=="route-id");
    assert(confirmed.publications.size()==1&&confirmed.publications[0].remote_id==1&&!confirmed.publications[0].is_public);
    // A successful mutation remains confirmed even if its following list refresh fails.
    feed({{"success",true},{"version",1},{"id",1}});
    replies.push_back({503,L"application/json",R"({"success":false,"version":1,"error":"Refresh unavailable"})"});
    const auto publish_request=movement_cloud::upload("Published","de_mirage",1.f/64,route(),true);drive();
    confirmed=movement_cloud::get_snapshot();
    assert(confirmed.last_operation.request_id==publish_request&&confirmed.last_operation.success&&confirmed.last_operation.message.find("uploaded")!=std::string::npos);
    assert(confirmed.publications.size()==1&&confirmed.publications[0].is_public);
    assert(sent[sent.size()-2]["action"]=="update"&&sent[sent.size()-2]["id"]==1);
    feed(library());movement_cloud::refresh(scope::mine);drive();
    assert(movement_cloud::get_snapshot().last_operation.request_id==publish_request); // Refresh never overwrites upload outcome.
    // Invalid confirmation is not a newly published link.
    token="upload-malformed-account";
    feed({{"success",true},{"version",1}});
    const auto malformed_request=movement_cloud::upload("route","de_mirage",1.f/64,route(),true);drive();
    confirmed=movement_cloud::get_snapshot();
    assert(confirmed.last_operation.request_id==malformed_request&&!confirmed.last_operation.success&&confirmed.publications.empty());
    // A response belonging to a switched account cannot publish a link/outcome.
    feed({{"success",true},{"version",1},{"id",7}});after_read=[]{token="upload-next-account";};
    movement_cloud::upload("route","de_mirage",1.f/64,route(),true);drive();
    confirmed=movement_cloud::get_snapshot();assert(confirmed.publications.empty()&&confirmed.last_operation.request_id==0);
    feed(download());const auto add_request=movement_cloud::load(1);drive();
    confirmed=movement_cloud::get_snapshot();assert(confirmed.last_operation.request_id==add_request&&confirmed.last_operation.remote_id==1&&confirmed.last_operation.success);
    int downloaded_id{};assert(movement_cloud::take_pending(route_json,downloaded_id)&&downloaded_id==1);
    // New Add clears any unconsumed prior download even when the new one fails.
    feed(download());movement_cloud::load(1);drive();
    replies.push_back({404,L"application/json",R"({"success":false,"version":1,"error":"Recording unavailable"})"});
    const auto missing_request=movement_cloud::load(99);drive();
    confirmed=movement_cloud::get_snapshot();assert(confirmed.last_operation.request_id==missing_request&&!confirmed.last_operation.success&&confirmed.last_operation.remote_id==99);
    assert(!movement_cloud::take_pending(route_json,downloaded_id));
    const auto requests_before_invalid_text=requests;
    movement_cloud::upload(std::string("bad\xc3",4),"de_mirage",1.f/64,route(),false);drive();expect_status("Invalid recording");
    assert(requests==requests_before_invalid_text);
    for(int stage=1;stage<=9;++stage){
        fail_stage=stage;if(stage>=7)feed(library());
        movement_cloud::refresh(scope::mine);drive();
        assert(!movement_cloud::get_snapshot().busy&&movement_cloud::get_snapshot().status!="Cloud up to date");
        assert(live_handles==0);
    }
    fail_stage=0;
    // Exercise the shared parser's malformed cases in the same mapped DLL, not
    // merely behind a desktop EXE's functioning C++ exception metadata.
    namespace rec=features::movement::recorder;
    const auto valid=json::parse(route());
    auto reject=[&](const json& value){rec::route output;output.name="unchanged";std::string error;
        assert(!rec::deserialize(value.dump(),output,error)&&output.name=="unchanged"&&!error.empty());};
    for(const auto* key:{"id","name","map","tick_interval","gravity","frames"}){
        auto broken=valid;broken.erase(key);reject(broken);
        for(const json& type:std::vector<json>{nullptr,true,"wrong",json::object()}){
            broken=valid;broken[key]=type;
            if((std::string_view(key)=="id"||std::string_view(key)=="name"||std::string_view(key)=="map")&&type=="wrong")continue;
            reject(broken);
        }
    }
    for(const auto* key:{"p","v","impulses","angles","move","buttons","flags","events","subticks"}){
        auto broken=valid;broken["frames"][0].erase(key);reject(broken);
        broken=valid;broken["frames"][0][key]=nullptr;reject(broken);
    }
    for(const json& bad_button:std::vector<json>{-1,1.5,"jump",true,nullptr}){
        auto broken=valid;broken["frames"][0]["buttons"][0]=bad_button;reject(broken);
    }
    for(const json& bad_duck:std::vector<json>{-2,-.5,1.01,"1",true,nullptr}){
        auto broken=valid;broken["frames"][0]["duck_amount"]=bad_duck;reject(broken);
    }
    for(float duck:std::array{-1.f,0.f,.35f,1.f}) {
        auto crouched=valid;crouched["frames"][0]["duck_amount"]=duck;
        rec::route decoded;std::string error;
        assert(rec::deserialize(crouched.dump(),decoded,error));
        assert(decoded.frames.front().duck_amount==duck);
        assert(rec::deserialize(rec::serialize(decoded),decoded,error));
        assert(decoded.frames.front().duck_amount==duck);
    }
    auto broken=valid;broken["frames"][0]["subticks"]=json::array({json::array({.2,2,true,0,0,0,0,127})});
    for(unsigned index=0;index<8;++index){auto malformed=broken;malformed["frames"][0]["subticks"][0][index]=nullptr;reject(malformed);}
    rec::route output;std::string parser_error;
    assert(!rec::deserialize(std::string(1000,'[')+std::string(1000,']'),output,parser_error));
    assert(!rec::deserialize("{",output,parser_error));
    assert(rec::deserialize(route(),output,parser_error));
    output.name=std::string("bad\xc3",4);assert(rec::serialize(output).empty());
    output.name="Rota \xf0\x9f\x8f\x83";assert(!rec::serialize(output).empty());
    assert(live_handles==0&&replies.empty());
    std::cout<<"Movement client tests passed: queued I/O, TLS redirect policy, HTTP/schema/size errors, private account isolation, stale jobs and validated downloads.\n";
    return 0;
}
