#include <pch/pch.hpp>
#include "movement_cloud.hpp"
#include <utilities/session/session.hpp>
#include <utilities/diag.hpp>
#include <core/features/movement/recorder_format.hpp>
#include <winhttp.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <climits>
#include <functional>
#include <mutex>
#include <memory>
#include <thread>

#pragma comment(lib, "winhttp.lib")

namespace movement_cloud {
namespace {
using json = nlohmann::json;
constexpr std::size_t max_route_bytes = 8 * 1024 * 1024;
constexpr std::size_t max_wire_bytes = 20 * 1024 * 1024;
std::mutex mutex;
snapshot current;
std::string pending, pending_pose, last_token;
constexpr std::size_t max_pose_bytes = 10 * 1024 * 1024;
// Base64 charset and length only; the recorder validates the decoded skeleton.
bool pose_valid(const std::string& value) {
    return !value.empty() && value.size() <= max_pose_bytes && value.size() % 4 == 0 &&
        std::all_of(value.begin(), value.end(), [](unsigned char c) {
            return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '+' || c == '/' || c == '='; });
}
int pending_id{};
std::uint64_t next_request_id{};
void account_changed(const std::string& token) {
    current.entries.clear();current.publications.clear();current.last_operation={};
    pending.clear();pending_pose.clear();pending_id=0;last_token=token;
    current.status="Cloud account changed; refresh library";
}
scope current_scope{scope::mine};
std::string current_search;
struct handle {
    HINTERNET value{};
    ~handle() { if (value) WinHttpCloseHandle(value); }
};
bool text_valid(const std::string& s, std::size_t max, bool empty = false) {
    if ((!empty && s.empty()) || s.size() > max) return false;
    for (std::size_t i = 0; i < s.size();) {
        const auto first = static_cast<unsigned char>(s[i++]);
        if (first < 32 || first == 127) return false;
        if (first < 0x80) continue;
        unsigned need{}, code{}, minimum{};
        if (first >= 0xc2 && first <= 0xdf) { need = 1; code = first & 0x1f; minimum = 0x80; }
        else if (first >= 0xe0 && first <= 0xef) { need = 2; code = first & 0xf; minimum = 0x800; }
        else if (first >= 0xf0 && first <= 0xf4) { need = 3; code = first & 7; minimum = 0x10000; }
        else return false;
        if (i + need > s.size()) return false;
        for (unsigned n = 0; n < need; ++n) {
            const auto c = static_cast<unsigned char>(s[i++]);
            if ((c & 0xc0) != 0x80) return false;
            code = (code << 6) | (c & 0x3f);
        }
        if (code < minimum || code > 0x10ffff || (code >= 0xd800 && code <= 0xdfff)) return false;
    }
    return true;
}
bool fail(std::string& error, std::string message) {
    error = std::move(message);
    return false;
}
bool network_failure(std::string& error, const char* message) {
    diag::writef(diag::level::warning, "[movement cloud] WinHTTP failure code=%lu", GetLastError());
    return fail(error, message);
}
bool bounded_json(const std::string& value, json& output, std::string& error) {
    unsigned depth{}; bool quoted{}, escaped{};
    for (const unsigned char c : value) {
        if (quoted) { if (escaped) escaped = false; else if (c == '\\') escaped = true; else if (c == '"') quoted = false; continue; }
        if (c == '"') quoted = true;
        else if (c == '{' || c == '[') { if (++depth > 48) return fail(error, "Cloud JSON nesting exceeds limit"); }
        else if (c == '}' || c == ']') { if (!depth) return fail(error, "Invalid movement cloud response"); --depth; }
    }
    if (depth || quoted) return fail(error, "Invalid movement cloud response");
    output = json::parse(value, nullptr, false);
    return !output.is_discarded() || fail(error, "Invalid movement cloud response");
}
bool request(const json& body, const std::string& token, json& result, std::string& error) {
    const auto data = body.dump(-1, ' ', false, json::error_handler_t::replace);
    diag::writef(diag::level::info, "[movement cloud] request begin bytes=%zu", data.size());
    if (data.size() > max_wire_bytes) return fail(error, "Recording exceeds upload limit");
    handle session_h{WinHttpOpen(L"amphs.club/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
    if (!session_h.value) return network_failure(error, "Cloud connection unavailable");
    if (!WinHttpSetTimeouts(session_h.value, 2500, 2500, 3000, 3000)) return network_failure(error, "Cloud request setup failed");
    handle host{WinHttpConnect(session_h.value, L"amphs.club", INTERNET_DEFAULT_HTTPS_PORT, 0)};
    if (!host.value) return network_failure(error, "Cloud connection unavailable");
    handle req{WinHttpOpenRequest(host.value, L"POST", L"/api/movement.php", nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)};
    if (!req.value) return network_failure(error, "Cloud connection unavailable");
    DWORD redirects = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if (!WinHttpSetOption(req.value, WINHTTP_OPTION_REDIRECT_POLICY, &redirects, sizeof(redirects)))
        return network_failure(error, "Cloud request setup failed");
    const auto headers = L"Content-Type: application/json\r\nAccept: application/json\r\nAuthorization: Bearer " +
        std::wstring(token.begin(), token.end()) + L"\r\n";
    if (!WinHttpSendRequest(req.value, headers.c_str(), static_cast<DWORD>(headers.size()),
        const_cast<char*>(data.data()), static_cast<DWORD>(data.size()), static_cast<DWORD>(data.size()), 0) ||
        !WinHttpReceiveResponse(req.value, nullptr)) return network_failure(error, "Cloud request timed out or failed");
    DWORD status{}, size = sizeof(status);
    if (!WinHttpQueryHeaders(req.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        nullptr, &status, &size, nullptr)) return network_failure(error, "Invalid cloud HTTP response");
    diag::writef(diag::level::info, "[movement cloud] response headers http=%lu", status);
    if (status == 401 || status == 403) return fail(error, "Cloud session expired or access denied; sign in again");
    wchar_t type[256]{};
    size = sizeof(type);
    if (!WinHttpQueryHeaders(req.value, WINHTTP_QUERY_CONTENT_TYPE, nullptr, type, &size, nullptr) ||
        std::wstring_view(type).find(L"application/json") == std::wstring_view::npos)
        return fail(error, status == 404 ? "Movement cloud is not deployed on the server yet" : "Movement cloud returned an invalid content type");
    std::string response;
    char buffer[16384];
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    for (;;) {
        DWORD count{};
        if (std::chrono::steady_clock::now() > deadline) return fail(error, "Cloud response timed out");
        if (!WinHttpReadData(req.value, buffer, sizeof(buffer), &count)) return network_failure(error, "Cloud download interrupted");
        if (!count) break;
        if (response.size() + count > max_wire_bytes) return fail(error, "Cloud response exceeds size limit");
        response.append(buffer, count);
    }
    diag::writef(diag::level::info, "[movement cloud] response http=%lu bytes=%zu", status, response.size());
    if (!bounded_json(response, result, error)) return false;
    if (!result.is_object() || !result.contains("success") || !result["success"].is_boolean())
        return fail(error, "Invalid movement cloud response");
    if (status != 200 || !result["success"].get<bool>()) {
        std::string message = "Cloud request failed (HTTP " + std::to_string(status) + ")";
        if (result.contains("error") && result["error"].is_string()) {
            const auto value = result["error"].get<std::string>();
            if (text_valid(value, 160)) message = value;
        }
        return fail(error, message);
    }
    if (!result.contains("version") || !result["version"].is_number_integer() || result["version"] != 1)
        return fail(error, "Unsupported movement cloud protocol");
    return true;
}
bool int_between(const json& j, int low, int high) {
    return j.is_number_integer() && j >= low && j <= high;
}
bool parse_entry(const json& j, entry& e, std::string& error) {
    if (!j.is_object() || !j.contains("id") || !int_between(j["id"], 1, INT_MAX) ||
        !j.contains("name") || !j["name"].is_string() || !j.contains("author") || !j["author"].is_string() ||
        !j.contains("map") || !j["map"].is_string() || !j.contains("duration") || !j["duration"].is_number() ||
        !j.contains("is_public") || !j["is_public"].is_boolean() || !j.contains("owned") || !j["owned"].is_boolean())
        return fail(error, "Invalid cloud recording metadata");
    e = entry{j["id"].get<int>(), j["name"].get<std::string>(), j["author"].get<std::string>(),
        j["map"].get<std::string>(), j["duration"].get<float>(), j["is_public"].get<bool>(), j["owned"].get<bool>()};
    if (!text_valid(e.name, 60) || !text_valid(e.author, 128) || !text_valid(e.map, 128) ||
        !std::isfinite(e.duration) || e.duration <= 0 || e.duration > 128.001f)
        return fail(error, "Invalid cloud recording metadata");
    return true;
}
bool valid_route(const std::string& value, features::movement::recorder::route* output = nullptr) {
    if (value.empty() || value.size() > max_route_bytes) return false;
    features::movement::recorder::route parsed;
    std::string error;
    if (!features::movement::recorder::deserialize(value, parsed, error)) return false;
    if (output) *output = std::move(parsed);
    return true;
}
bool refresh_worker(scope which, const std::string& search, int page, const std::string& token, std::string& error) {
    json result;
    if (!request({{"version", 1}, {"action", "list"}, {"scope", which == scope::mine ? "mine" : "public"},
        {"search", search}, {"page", page}}, token, result, error)) return false;
    if (!result.contains("entries") || !result["entries"].is_array() || result["entries"].size() > 20 ||
        !result.contains("page") || !int_between(result["page"], 1, 1000000) ||
        !result.contains("pages") || !int_between(result["pages"], 1, 1000000) || result["page"] > result["pages"])
        return fail(error, "Invalid cloud library response");
    std::vector<entry> entries;
    for (const auto& value : result["entries"]) {
        entry e;
        if (!parse_entry(value, e, error)) return false;
        if ((which == scope::mine && !e.owned) || (which == scope::public_routes && !e.is_public))
            return fail(error, "Invalid cloud library visibility");
        entries.push_back(std::move(e));
    }
    if (session::api_token() != token) return fail(error, "Cloud account changed; refresh library");
    std::scoped_lock lock{mutex};
    if (last_token != token) return fail(error, "Cloud account changed; refresh library");
    current.entries = std::move(entries);
    current.page = result["page"].get<int>();
    current.pages = result["pages"].get<int>();
    return true;
}
template<class F> std::uint64_t submit(const char* status, F fn, std::function<void()> prepare = {},
    operation action = operation::none, int remote_id = 0) {
    auto token = session::api_token();
    std::uint64_t request_id{};
    {
        std::scoped_lock lock{mutex};
        if (current.busy) return 0;
        if (token != last_token) { account_changed(token); }
        if (!text_valid(token, 4096) || std::any_of(token.begin(), token.end(), [](unsigned char c) { return c >= 127; })) {
            current.status = "Sign in through the loader to use movement cloud"; return 0;
        }
        if (prepare) prepare();
        current.busy = true;request_id=++next_request_id;
        current.status = status;
    }
    diag::writef(diag::level::info, "[movement cloud] queued operation=%s", status);
    try {
        std::thread([fn = std::move(fn), token = std::move(token),request_id,action,remote_id]() mutable {
            operation_result completed{request_id,action,remote_id};
            std::string error;
            bool succeeded = false;
            diag::writef(diag::level::info, "[movement cloud] worker begin");
            try {
                if (session::api_token() != token) error = "Cloud account changed; request cancelled";
                else succeeded = fn(token, error, completed);
            }
            catch (const std::exception& e) { error = e.what(); }
            catch (...) { error = "Movement cloud request failed"; }
            diag::writef(diag::level::info, "[movement cloud] worker end success=%d", succeeded ? 1 : 0);
            std::scoped_lock lock{mutex};
            current.busy = false;
            const auto active_token=session::api_token();
            if(active_token!=token||last_token!=token){if(last_token!=active_token)account_changed(active_token);return;}
            if(action!=operation::none){completed.success=succeeded;completed.message=error.empty()?(succeeded?"Cloud operation complete":"Movement cloud request failed"):error;current.last_operation=std::move(completed);}
            current.status = succeeded ? (error.empty()?"Cloud up to date":std::move(error)) : (error.empty() ? "Movement cloud request failed" : std::move(error));
        }).detach();
    } catch (...) {
        std::scoped_lock lock{mutex};
        current.busy = false;
        current.status = "Could not start cloud worker";
        if(action!=operation::none)current.last_operation={request_id,action,remote_id,{},false,current.status};
    }
    return request_id;
}
bool refresh_after_change(const std::string& token, std::string& error) {
    scope which; std::string search; int page;
    { std::scoped_lock lock{mutex}; which = current_scope; search = current_search; page = current.page; }
    return refresh_worker(which, search, page, token, error);
}
}
snapshot get_snapshot() {
    const auto token = session::api_token();
    std::scoped_lock lock{mutex};
    if (token != last_token) { account_changed(token); }
    return current;
}
void refresh(scope which, std::string search, int page) {
    if (!text_valid(search, 60, true)) {
        std::scoped_lock lock{mutex};
        if (!current.busy) { current.entries.clear(); current.status = "Invalid movement search text"; }
        return;
    }
    page = std::clamp(page, 1, 1000000);
    submit("Loading movement library...", [which, search, page](const std::string& token, std::string& error, operation_result&) {
        return refresh_worker(which, search, page, token, error);
    }, [which, search, page] {
        current_scope = which; current_search = search;
        current.entries.clear(); current.page = page; current.pages = 1;
    });
}
std::uint64_t load(int id) {
    if (id <= 0) return 0;
    return submit("Downloading recording...", [id](const std::string& token, std::string& error, operation_result&) {
        json response;
        if (!request({{"version", 1}, {"action", "load"}, {"id", id}}, token, response, error)) return false;
        if (!response.contains("record") || !response["record"].is_object()) return fail(error, "Missing cloud recording");
        const auto& record = response["record"];
        entry metadata;
        if (!parse_entry(record, metadata, error)) return false;
        if (metadata.id != id || (!metadata.is_public && !metadata.owned) ||
            !record.contains("data") || !record["data"].is_string()) return fail(error, "Invalid cloud recording");
        auto data = record["data"].get<std::string>();
        features::movement::recorder::route parsed;
        if (!valid_route(data, &parsed)) return fail(error, "Unsupported or oversized cloud recording");
        if (parsed.name != metadata.name || parsed.map != metadata.map || std::fabs(parsed.duration() - metadata.duration) > .001f)
            return fail(error, "Cloud recording metadata does not match its contents");
        // A skeleton is optional: routes published before it existed have none.
        std::string pose;
        if (record.contains("pose") && record["pose"].is_string() && pose_valid(record["pose"].get_ref<const std::string&>()))
            pose = record["pose"].get<std::string>();
        if (session::api_token() != token) return fail(error, "Cloud account changed; download cancelled");
        std::scoped_lock lock{mutex};
        if (last_token != token) return fail(error, "Cloud account changed; download cancelled");
        pending = std::move(data);pending_pose=std::move(pose);pending_id=id;
        return true;
    }, []{pending.clear();pending_pose.clear();pending_id=0;}, operation::download, id);
}
bool take_pending(std::string& route_json) {int ignored{};return take_pending(route_json,ignored);}
bool take_pending(std::string& route_json,int& remote_id) {std::string ignored;return take_pending(route_json,remote_id,ignored);}
bool take_pending(std::string& route_json,int& remote_id,std::string& pose) {
    const auto token = session::api_token();
    std::scoped_lock lock{mutex};
    if (token != last_token) { account_changed(token); }
    if (pending.empty()) return false;
    route_json = std::move(pending);pose=std::move(pending_pose);remote_id=pending_id;pending_id=0; pending.clear();pending_pose.clear(); return true;
}
std::uint64_t upload(std::string name, std::string map, float duration, std::string route_json, bool is_public, int update_id, std::string pose) {
    if (!pose.empty() && !pose_valid(pose)) pose.clear(); // Publish the route without a ghost.
    return submit("Uploading recording...", [name = std::move(name), map = std::move(map), duration,
        route_json = std::move(route_json), is_public, update_id, pose = std::move(pose)](const std::string& token, std::string& error, operation_result& completed) mutable {
        features::movement::recorder::route parsed;
        if (!text_valid(name, 60) || !text_valid(map, 128) || !std::isfinite(duration) || duration <= 0 || duration > 128.001f ||
            update_id < 0 || !valid_route(route_json, &parsed)) return fail(error, "Invalid recording or recording exceeds cloud limits");
        if (parsed.map != map || std::fabs(parsed.duration() - duration) > .001f)
            return fail(error, "Recording metadata does not match its contents");
        completed.local_id=parsed.id;
        if(!update_id){
            std::scoped_lock lock{mutex};
            if(last_token!=token)return fail(error,"Cloud account changed; upload cancelled");
            const auto link=std::find_if(current.publications.begin(),current.publications.end(),[&](const publication& p){return p.local_id==parsed.id;});
            if(link!=current.publications.end())update_id=link->remote_id;
        }
        // The name input can rename the uploaded copy without changing the local route.
        parsed.name = name;
        const auto upload_data = features::movement::recorder::serialize(parsed);
        if (upload_data.empty()) return fail(error, "Could not serialize cloud recording");
        json body{{"version", 1}, {"action", update_id ? "update" : "create"}, {"id", update_id},
            {"name", name}, {"map", map}, {"duration", duration}, {"data", upload_data}, {"is_public", is_public}};
        if (!pose.empty()) body["pose"] = pose;
        json response;
        if (!request(body, token, response, error)) return false;
        if(!response.contains("id")||!int_between(response["id"],1,INT_MAX)||
            (update_id&&response["id"]!=update_id))return fail(error,"Invalid upload confirmation");
        const int remote=response["id"].get<int>();
        if(session::api_token()!=token)return fail(error,"Cloud account changed; upload result discarded");
        {
            std::scoped_lock lock{mutex};
            if(last_token!=token)return fail(error,"Cloud account changed; upload result discarded");
            std::erase_if(current.publications,[&](const publication& p){return p.local_id==parsed.id;});
            if(current.publications.size()>=256)current.publications.erase(current.publications.begin());
            current.publications.push_back({parsed.id,remote,is_public});
        }
        completed.remote_id=remote;
        // The mutation is already committed. A failed list refresh must not
        // misreport it as unpublished or encourage creating a second copy.
        std::string refresh_error;
        if(!refresh_after_change(token,refresh_error))error="Recording uploaded; "+refresh_error;
        return true;
    }, {}, operation::upload);
}
void visibility(int id, bool is_public) {
    if (id <= 0) return;
    submit("Updating recording visibility...", [id, is_public](const std::string& token, std::string& error, operation_result&) {
        json response;
        if (!request({{"version", 1}, {"action", "visibility"}, {"id", id}, {"is_public", is_public}}, token, response, error)) return false;
        if(session::api_token()!=token)return fail(error,"Cloud account changed; visibility result discarded");
        {std::scoped_lock lock{mutex};if(last_token!=token)return fail(error,"Cloud account changed; visibility result discarded");
            for(auto& link:current.publications)if(link.remote_id==id)link.is_public=is_public;}
        return refresh_after_change(token, error);
    });
}
void remove(int id) {
    if (id <= 0) return;
    submit("Deleting cloud recording...", [id](const std::string& token, std::string& error, operation_result&) {
        json response;
        if (!request({{"version", 1}, {"action", "delete"}, {"id", id}}, token, response, error)) return false;
        if(session::api_token()!=token)return fail(error,"Cloud account changed; delete result discarded");
        {std::scoped_lock lock{mutex};if(last_token!=token)return fail(error,"Cloud account changed; delete result discarded");
            std::erase_if(current.publications,[&](const publication& link){return link.remote_id==id;});}
        return refresh_after_change(token, error);
    });
}
}
