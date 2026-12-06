#include <pch/pch.hpp>
#include "../project/core/player_reputation.cpp"
#include <iostream>
int main() {
    // Public example identity from the provider README. No API secret is used.
    if(player_reputation::has_csrep_key()) {std::cout<<"SKIP: CSREP credential configured; no authenticated smoke request\n";return 0;}
    constexpr std::uint64_t id=76561198869203626ULL;
    const auto start=std::chrono::steady_clock::now();
    player_reputation::request(id);
    if(std::chrono::steady_clock::now()-start>std::chrono::milliseconds(200)) return 1;
    player_reputation::result r;
    for(int n=0;n<300;++n) {
        r=player_reputation::get(id);
        if(r.status!=player_reputation::state::loading) break;
        Sleep(100);
    }
    player_reputation::shutdown();
    if(r.status==player_reputation::state::loading || r.status==player_reputation::state::idle) return 2;
    std::cout<<"PASS: asynchronous production WinHTTP request and clean worker shutdown; source="<<r.source<<" state="<<static_cast<int>(r.status)<<" message="<<r.message<<'\n';
}
