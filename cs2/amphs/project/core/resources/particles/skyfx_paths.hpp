#pragma once
#include <string_view>

// Sky objects particle layers (tools/worldfx/generate_sky.py + build_sky.ps1).
// Compiled bytes live in worldfx.hpp; embedded.hpp maps these paths to them.
//
// Control points (identical for every layer):
//   CP0 = position. Dome layers (stars/meteors/aurora/clouds): eye + vertical offset,
//         particles spawn around it and stay position-locked to it.
//         Object layers (moon/galaxy): the object's centre, particles locked to it.
//   CP1 = RGB tint 0..255 (multiplies the baked look; white = designed look).
//   CP2 = (x density 0..2 [emit rate/count, aurora: extra curtains, live],
//          y simulation speed [clamped to 0.05..20 inside the vpcf], z unused).
//   CP3 = (x dome radius / object distance in units, y/z unused). Sizes scale with it,
//         so the angular size is constant; it must be > 0 (0 = invisible).
//   CP4 = (x size scale, y alpha 0..1, z unused).
namespace resources::particles::skyfx {
    inline constexpr std::string_view stars   = "particles/embedded/sky_stars_v1.vpcf";
    inline constexpr std::string_view meteors = "particles/embedded/sky_meteors_v1.vpcf";
    inline constexpr std::string_view aurora  = "particles/embedded/sky_aurora_v1.vpcf";   // parent + 2 child curtains
    inline constexpr std::string_view moon    = "particles/embedded/sky_moon_v1.vpcf";
    inline constexpr std::string_view clouds  = "particles/embedded/sky_clouds_v1.vpcf";
    inline constexpr std::string_view galaxy  = "particles/embedded/sky_galaxy_v1.vpcf";   // parent + disc child

    // Children / textures (resolved by the resource hook, never created directly).
    inline constexpr std::string_view aurora_band1 = "particles/embedded/sky_aurora_band1_v1.vpcf";
    inline constexpr std::string_view aurora_band2 = "particles/embedded/sky_aurora_band2_v1.vpcf";
    inline constexpr std::string_view galaxy_disc  = "particles/embedded/sky_galaxy_disc_v1.vpcf";
    inline constexpr std::string_view tex_star     = "materials/particles/amphs_sky_v1/sky_star.vtex";
    inline constexpr std::string_view tex_glow     = "materials/particles/amphs_sky_v1/sky_glow.vtex";
    inline constexpr std::string_view tex_moon     = "materials/particles/amphs_sky_v1/sky_moon.vtex";
    inline constexpr std::string_view tex_aurora   = "materials/particles/amphs_sky_v1/sky_aurora.vtex";
    inline constexpr std::string_view tex_galaxy   = "materials/particles/amphs_sky_v1/sky_galaxy.vtex";

    // Order matches world_sky::layers (stars, meteors, aurora, moon, clouds, galaxy).
    inline constexpr std::string_view layers[] = { stars, meteors, aurora, moon, clouds, galaxy };
}
