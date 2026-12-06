#pragma once
// GERADO por tools/ghost_hp/make_weapon_bounds.py - nao editar a mao.
// Chams ghost hp na arma: AABB do modelo no espaco do osso raiz (osso 0),
// x = coronha -> cano. O PS corta a arma ao longo de x pela municao/recarga.
#include <cstdint>
namespace features::world::ghost_weapon_bounds {
struct entry { std::uint16_t def; float x0, x1, z0, z1; };
inline constexpr entry k_entries[]{
    { 1, -4.31f, 7.24f, -4.85f, 1.81f }, // deagle
    { 2, -2.53f, 9.02f, -2.05f, 5.15f }, // elite
    { 3, -3.48f, 4.61f, -4.63f, 0.98f }, // fiveseven
    { 4, -3.42f, 4.57f, -4.26f, 0.90f }, // glock18
    { 7, -14.62f, 23.13f, -9.46f, 1.54f }, // ak47
    { 9, -16.30f, 38.28f, -6.36f, 4.44f }, // awp
    { 10, -19.33f, 16.37f, -9.78f, 3.83f }, // famas
    { 11, -17.18f, 25.66f, -6.76f, 4.34f }, // g3sg1
    { 13, -12.52f, 20.45f, -9.53f, 1.69f }, // galilar
    { 14, -19.07f, 28.73f, -9.26f, 10.89f }, // m249
    { 16, -16.84f, 18.54f, -8.39f, 3.12f }, // m4a4
    { 17, -7.93f, 5.37f, -11.18f, 1.01f }, // mac10
    { 19, -14.31f, 6.07f, -5.57f, 3.22f }, // p90
    { 23, -8.88f, 21.73f, -9.34f, 3.09f }, // mp5sd
    { 24, -16.61f, 12.89f, -11.81f, 2.86f }, // ump45
    { 25, -14.55f, 22.63f, -10.13f, 0.55f }, // xm1014
    { 26, -15.48f, 16.05f, -7.16f, 1.63f }, // bizon
    { 27, -10.83f, 15.53f, -8.23f, 2.41f }, // mag7
    { 28, -19.05f, 23.31f, -9.14f, 2.72f }, // negev
    { 29, -6.95f, 19.32f, -5.27f, 0.05f }, // sawedoff
    { 30, -3.59f, 9.78f, -7.77f, 2.41f }, // tec9
    { 31, -4.87f, 4.85f, -6.11f, 0.82f }, // taser
    { 32, -3.05f, 4.23f, -4.47f, 1.12f }, // hkp2000
    { 33, -6.90f, 9.06f, -8.32f, 3.43f }, // mp7
    { 34, -16.95f, 5.27f, -10.00f, 0.53f }, // mp9
    { 35, -15.32f, 24.86f, -7.63f, 0.71f }, // nova
    { 36, -3.35f, 4.65f, -4.40f, 1.13f }, // p250
    { 38, -16.65f, 27.40f, -6.55f, 4.67f }, // scar20
    { 39, -13.25f, 23.09f, -8.50f, 4.15f }, // sg556
    { 40, -18.36f, 32.80f, -8.14f, 4.48f }, // ssg08
    { 60, -17.15f, 30.31f, -8.45f, 3.34f }, // m4a1_silencer
    { 61, -4.10f, 13.74f, -5.05f, 1.86f }, // usp_silencer
    { 63, -3.87f, 7.03f, -5.70f, 1.10f }, // cz75a
    { 64, -4.94f, 11.69f, -4.68f, 2.49f }, // revolver
};
[[nodiscard]] inline const entry* find( std::uint16_t def )
{
    for ( const auto& e : k_entries ) if ( e.def == def ) return &e;
    return nullptr;
}
} // namespace features::world::ghost_weapon_bounds
