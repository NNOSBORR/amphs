#pragma once
#include <cstdint>
#include <string>
#include <vector>
namespace player_reputation {
enum class state { idle, loading, ready, unavailable, no_data };
struct result {
    state status{state::idle};
    int score{-1}, csrep_score{-1}, hours{-1}, faceit_elo{-1}, premier_elo{-1}, communities{};
    bool provisional{true}, autoflag{};
    std::string source{"TrustNetwork"}, level, fetched_at, message;
    std::vector<std::string> factors;
    std::vector<std::string> ranks;
};
result parse(std::uint64_t expected_id, const std::string& json);
result parse_csrep(std::uint64_t expected_id, const std::string& json);
bool has_csrep_key();
result get(std::uint64_t id);
void request(std::uint64_t id);
void shutdown();
}
