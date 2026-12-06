#pragma once
#include <array>
#include <cstdint>

namespace features::changer::equipment::native {
// Installed client.dll, 2026-11-23 update (PatchVersion 1.42.0.1, build 26879581). Creation and
// match equip must use the same verified revision; accepting a timestamp alone is not sufficient.
inline constexpr std::uint32_t client_timestamp = 0x6b04b843;
inline constexpr std::uint32_t client_size = 0x2996000;
inline constexpr std::uintptr_t manager_rva = 0x24d1bb0;
inline constexpr std::uintptr_t manager_vtable = 0x1c07b88;
inline constexpr std::uintptr_t inventory_vtable = 0x1c07ac0;
inline constexpr std::uintptr_t item_vtable = 0x1d0fcd8;
inline constexpr std::uintptr_t cache_vtable = 0x1d9f210;
inline constexpr std::uintptr_t equip_item = 0x83a9b0;
inline constexpr std::uintptr_t local_inventory = 0x83ccc0;
inline constexpr std::uintptr_t item_type = 0x1139fb0;
inline constexpr std::uintptr_t cache_add = 0x1627ef0;
inline constexpr std::uintptr_t create_item = 0x10de420;
inline constexpr std::uintptr_t set_attribute = 0x10e65b0;
inline constexpr std::uintptr_t unlock_target = 0x768770;
inline constexpr std::uintptr_t unlock_return = 0x83aead;
inline constexpr std::array<std::uint8_t,13> unlock_branch{
    0x84,0xc0,0x75,0x09,0x83,0xfd,0x38,0x0f,0x85,0x82,0xfb,0xff,0xff};
inline constexpr std::array<std::uint8_t,15> unlock_prologue{
    0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x6c,0x24,0x18,0x48,0x89,0x74,0x24,0x20};

[[nodiscard]] std::uintptr_t verified_client();
[[nodiscard]] bool verified_unlock(std::uintptr_t base);
}
