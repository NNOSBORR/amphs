#pragma once
#include <string>
#include <vector>
#include <cstdint>

// This service stores recordings separately from user configurations. Calls enqueue
// bounded background work; snapshots and pending downloads are copied under a lock.
namespace movement_cloud {
enum class scope { mine, public_routes };
struct entry {
    int id{};
    std::string name, author, map;
    float duration{};
    bool is_public{}, owned{};
};
struct publication { std::string local_id; int remote_id{}; bool is_public{}; };
enum class operation { none, download, upload };
struct operation_result {
    std::uint64_t request_id{};
    operation action{};
    int remote_id{};
    std::string local_id;
    bool success{};
    std::string message;
};
struct snapshot {
    std::vector<entry> entries;
    std::string status;
    bool busy{};
    int page{1}, pages{1};
    std::vector<publication> publications;
    operation_result last_operation;
};
snapshot get_snapshot();
void refresh(scope which, std::string search = {}, int page = 1);
std::uint64_t load(int id);
bool take_pending(std::string& route_json);
bool take_pending(std::string& route_json, int& remote_id);
// Also returns the optional ghost skeleton (encoded; empty when the route has none).
bool take_pending(std::string& route_json, int& remote_id, std::string& pose);
// `pose` is the optional encoded ghost skeleton (see recorder_pose_share.hpp).
std::uint64_t upload(std::string name, std::string map, float duration, std::string route_json,
            bool is_public = false, int update_id = 0, std::string pose = {});
void visibility(int id, bool is_public);
void remove(int id);
}
