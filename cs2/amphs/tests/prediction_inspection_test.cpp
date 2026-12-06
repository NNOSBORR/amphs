#include <array>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <vector>
#include <utilities/fnv1a.hpp>

namespace memory {
    template<class T> T read(std::uintptr_t p) { T v; std::memcpy(&v, reinterpret_cast<void*>(p), sizeof v); return v; }
    template<class T> void write(std::uintptr_t p, T v) { std::memcpy(reinterpret_cast<void*>(p), &v, sizeof v); }
}
bool missing_inspection{};
#include "prediction_inspection_under_test.inc"

static void require(bool pass, const char* reason) {
    if (!pass) { std::cerr << "FAIL: " << reason << '\n'; std::exit(1); }
}
int main() {
    for (bool early_exit : {false, true}) {
        for (std::uint16_t activity : {50, 1000, 1001}) {
            std::array<std::uint8_t, 0x4000> weapon_bytes{}, services_bytes{};
            weapon_bytes.fill(0x5a); services_bytes.fill(0x36);
            const auto weapon = reinterpret_cast<std::uintptr_t>(weapon_bytes.data());
            const auto services = reinterpret_cast<std::uintptr_t>(services_bytes.data());
            memory::write(weapon + 0x19a8, activity);
            memory::write(weapon + 0x19ac, 123.5f);
            memory::write(weapon + 0x19b0, 124.25f);
            memory::write(weapon + 0x19b4, true);
            memory::write(weapon + 0x19b5, false);
            memory::write(services + 0x15d8, true);
            const auto expected_weapon = weapon_bytes;
            const auto expected_services = services_bytes;
            {
                systems::detail::state_guard guard;
                save_weapon(guard, weapon, services);
                // Native PostThink can consume inspect, advance the timestamp,
                // finish/cancel inspection and defer the next graph update.
                memory::write<std::uint16_t>(weapon + 0x19a8, 1000);
                memory::write(weapon + 0x19ac, 123.515625f);
                memory::write(weapon + 0x19b0, 0.0f);
                memory::write(weapon + 0x19b4, false);
                memory::write(weapon + 0x19b5, true);
                memory::write(services + 0x15d8, false);
                if (!early_exit) guard.restore();
            }
            require(weapon_bytes == expected_weapon, "speculative inspection leaked into real weapon/graph input");
            require(services_bytes == expected_services, "speculative inspect-block flag leaked into real weapon services");
        }
    }
    // Schema misses return zero. Never accidentally restore an object header.
    missing_inspection = true;
    std::array<std::uint8_t, 0x4000> weapon{}, services{};
    {
        systems::detail::state_guard guard;
        save_weapon(guard, reinterpret_cast<std::uintptr_t>(weapon.data()), reinterpret_cast<std::uintptr_t>(services.data()));
        weapon[0] = 7; services[0] = 9;
    }
    require(weapon[0] == 7 && services[0] == 9, "missing field restored object header");
    std::cout << "PASS: production prediction restores inspection, early exits and missing schema\n";
}
