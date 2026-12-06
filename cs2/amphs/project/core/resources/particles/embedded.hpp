#pragma once
#include <span>
#include <string_view>
#include "effects.hpp"
#include "weather.hpp"
#include "killfx.hpp"
#include "soulfx.hpp"
#include "worldfx.hpp"
#include "tracerfx.hpp"
#include "nadefx.hpp"
#include "playerfx.hpp"
#include "skinfx.hpp"
#include "skyfx_paths.hpp"
#include "skyfx_cosmic.hpp"
#include "skyfx_light.hpp"
#include "skyfx_extra.hpp"
#include "bloodfx.hpp"
#include "killfx_zeus.hpp"
#include "killfx_cosmic.hpp"
#include "killfx_dissolve.hpp"
#include "killfx_reaper.hpp"
#include "killfx_inferno.hpp"
#include "killfx_nature.hpp"
#include "killfx_spirit.hpp"
#include "infernofx.hpp"
#include "hefx.hpp"
#include "c4fx.hpp"
#include "rainfx.hpp"
#include "petfx.hpp"

namespace resources::particles {
    // Accept full engine paths and compiled suffixes, but never partial filenames.
    constexpr bool resource_matches(std::string_view filename, std::string_view path) {
        if (filename.ends_with("_c")) filename.remove_suffix(2);
        return filename.ends_with(path) && (filename.size() == path.size() ||
            filename[filename.size() - path.size() - 1] == '/');
    }
    inline std::span<const unsigned char> embedded_resource(std::string_view filename) {
        if (resource_matches(filename, "particles/embedded/lightning_native_v3.vpcf")) return {worldfx::lightning_native_v3_effect};
        if (resource_matches(filename, "particles/embedded/lightning_sky_v4.vpcf")) return {worldfx::lightning_sky_v4_effect};
        if (resource_matches(filename, "particles/embedded/lightning_branch0_v3.vpcf")) return {worldfx::lightning_branch0_v3_effect};
        if (resource_matches(filename, "particles/embedded/lightning_branch1_v3.vpcf")) return {worldfx::lightning_branch1_v3_effect};
        if (resource_matches(filename, "particles/embedded/lightning_branch2_v3.vpcf")) return {worldfx::lightning_branch2_v3_effect};
        if (resource_matches(filename, "particles/embedded/lightning_v2.vpcf")) return {worldfx::lightning_effect};
        if (resource_matches(filename, "materials/particles/amphs_world_v2/lightning.vtex")) return {worldfx::lightning_texture};
        // sky objects (tools/worldfx/generate_sky.py; same strings as skyfx_paths.hpp)
        if (resource_matches(filename, "particles/embedded/sky_stars_v1.vpcf")) return {worldfx::sky_stars_v1_effect};
        if (resource_matches(filename, "particles/embedded/sky_meteors_v1.vpcf")) return {worldfx::sky_meteors_v1_effect};
        if (resource_matches(filename, "particles/embedded/sky_aurora_v1.vpcf")) return {worldfx::sky_aurora_v1_effect};
        if (resource_matches(filename, "particles/embedded/sky_aurora_band1_v1.vpcf")) return {worldfx::sky_aurora_band1_v1_effect};
        if (resource_matches(filename, "particles/embedded/sky_aurora_band2_v1.vpcf")) return {worldfx::sky_aurora_band2_v1_effect};
        if (resource_matches(filename, "particles/embedded/sky_moon_v1.vpcf")) return {worldfx::sky_moon_v1_effect};
        if (resource_matches(filename, "particles/embedded/sky_clouds_v1.vpcf")) return {worldfx::sky_clouds_v1_effect};
        if (resource_matches(filename, "particles/embedded/sky_galaxy_v1.vpcf")) return {worldfx::sky_galaxy_v1_effect};
        if (resource_matches(filename, "particles/embedded/sky_galaxy_disc_v1.vpcf")) return {worldfx::sky_galaxy_disc_v1_effect};
        if (resource_matches(filename, "materials/particles/amphs_sky_v1/sky_star.vtex")) return {worldfx::sky_star_texture};
        if (resource_matches(filename, "materials/particles/amphs_sky_v1/sky_glow.vtex")) return {worldfx::sky_glow_texture};
        if (resource_matches(filename, "materials/particles/amphs_sky_v1/sky_moon.vtex")) return {worldfx::sky_moon_texture};
        if (resource_matches(filename, "materials/particles/amphs_sky_v1/sky_aurora.vtex")) return {worldfx::sky_aurora_texture};
        if (resource_matches(filename, "materials/particles/amphs_sky_v1/sky_galaxy.vtex")) return {worldfx::sky_galaxy_texture};
        // cosmic sky objects (tools/skyfx_cosmic: black hole, ringed planet, eclipse + children/textures)
        if (resource_matches(filename, "particles/embedded/sky_blackhole_v1.vpcf")) return {skyfx_cosmic::sky_blackhole_v1_effect};
        if (resource_matches(filename, "particles/embedded/sky_blackhole_debris_v1.vpcf")) return {skyfx_cosmic::sky_blackhole_debris_v1_effect};
        if (resource_matches(filename, "particles/embedded/sky_planet_v1.vpcf")) return {skyfx_cosmic::sky_planet_v1_effect};
        if (resource_matches(filename, "particles/embedded/sky_planet_shimmer_v1.vpcf")) return {skyfx_cosmic::sky_planet_shimmer_v1_effect};
        if (resource_matches(filename, "particles/embedded/sky_eclipse_v1.vpcf")) return {skyfx_cosmic::sky_eclipse_v1_effect};
        if (resource_matches(filename, "particles/embedded/sky_eclipse_corona_v1.vpcf")) return {skyfx_cosmic::sky_eclipse_corona_v1_effect};
        if (resource_matches(filename, "particles/embedded/sky_eclipse_rays_v1.vpcf")) return {skyfx_cosmic::sky_eclipse_rays_v1_effect};
        if (resource_matches(filename, "materials/particles/amphs_skyfx_cosmic/cosmic_glow.vtex")) return {skyfx_cosmic::cosmic_glow_texture};
        if (resource_matches(filename, "materials/particles/amphs_skyfx_cosmic/cosmic_dot.vtex")) return {skyfx_cosmic::cosmic_dot_texture};
        if (resource_matches(filename, "materials/particles/amphs_skyfx_cosmic/cosmic_disc.vtex")) return {skyfx_cosmic::cosmic_disc_texture};
        if (resource_matches(filename, "materials/particles/amphs_skyfx_cosmic/bh_lens.vtex")) return {skyfx_cosmic::bh_lens_texture};
        if (resource_matches(filename, "materials/particles/amphs_skyfx_cosmic/bh_ring.vtex")) return {skyfx_cosmic::bh_ring_texture};
        if (resource_matches(filename, "materials/particles/amphs_skyfx_cosmic/bh_disk.vtex")) return {skyfx_cosmic::bh_disk_texture};
        if (resource_matches(filename, "materials/particles/amphs_skyfx_cosmic/planet.vtex")) return {skyfx_cosmic::planet_texture};
        if (resource_matches(filename, "materials/particles/amphs_skyfx_cosmic/planet_sparkle.vtex")) return {skyfx_cosmic::planet_sparkle_texture};
        if (resource_matches(filename, "materials/particles/amphs_skyfx_cosmic/eclipse_corona.vtex")) return {skyfx_cosmic::eclipse_corona_texture};
        if (resource_matches(filename, "materials/particles/amphs_skyfx_cosmic/eclipse_ring.vtex")) return {skyfx_cosmic::eclipse_ring_texture};
        if (resource_matches(filename, "materials/particles/amphs_skyfx_cosmic/eclipse_rays.vtex")) return {skyfx_cosmic::eclipse_rays_texture};
        // light sky objects (tools/skyfx_light: birds, rainbow + secondary bow child, light shafts)
        if (resource_matches(filename, "particles/embedded/sky_birds_v1.vpcf")) return {skyfx_light::sky_birds_v1_effect};
        if (resource_matches(filename, "particles/embedded/sky_rainbow_v1.vpcf")) return {skyfx_light::sky_rainbow_v1_effect};
        if (resource_matches(filename, "particles/embedded/sky_rainbow2_v1.vpcf")) return {skyfx_light::sky_rainbow2_v1_effect};
        if (resource_matches(filename, "particles/embedded/sky_lightshafts_v1.vpcf")) return {skyfx_light::sky_lightshafts_v1_effect};
        if (resource_matches(filename, "materials/particles/amphs_skyfx_light/birds.vtex")) return {skyfx_light::birds_texture};
        if (resource_matches(filename, "materials/particles/amphs_skyfx_light/rainbow.vtex")) return {skyfx_light::rainbow_texture};
        if (resource_matches(filename, "materials/particles/amphs_skyfx_light/rainbow2.vtex")) return {skyfx_light::rainbow2_texture};
        if (resource_matches(filename, "materials/particles/amphs_skyfx_light/shaft.vtex")) return {skyfx_light::shaft_texture};
        // extra sky objects (tools/skyfx_extra: nebula, comet, planets, constellations, satellites, storm, sun + children/textures)
        if (resource_matches(filename, "particles/embedded/sky_comet_tail_v1.vpcf")) return {skyfx_extra::sky_comet_tail_v1_effect};
        if (resource_matches(filename, "particles/embedded/sky_comet_v1.vpcf")) return {skyfx_extra::sky_comet_v1_effect};
        if (resource_matches(filename, "particles/embedded/sky_constellations_stars_v1.vpcf")) return {skyfx_extra::sky_constellations_stars_v1_effect};
        if (resource_matches(filename, "particles/embedded/sky_constellations_v1.vpcf")) return {skyfx_extra::sky_constellations_v1_effect};
        if (resource_matches(filename, "particles/embedded/sky_nebula_stars_v1.vpcf")) return {skyfx_extra::sky_nebula_stars_v1_effect};
        if (resource_matches(filename, "particles/embedded/sky_nebula_v1.vpcf")) return {skyfx_extra::sky_nebula_v1_effect};
        if (resource_matches(filename, "particles/embedded/sky_planets_v1.vpcf")) return {skyfx_extra::sky_planets_v1_effect};
        if (resource_matches(filename, "particles/embedded/sky_satellites_plane_v1.vpcf")) return {skyfx_extra::sky_satellites_plane_v1_effect};
        if (resource_matches(filename, "particles/embedded/sky_satellites_v1.vpcf")) return {skyfx_extra::sky_satellites_v1_effect};
        if (resource_matches(filename, "particles/embedded/sky_storm_v1.vpcf")) return {skyfx_extra::sky_storm_v1_effect};
        if (resource_matches(filename, "particles/embedded/sky_sun_rays_v1.vpcf")) return {skyfx_extra::sky_sun_rays_v1_effect};
        if (resource_matches(filename, "particles/embedded/sky_sun_v1.vpcf")) return {skyfx_extra::sky_sun_v1_effect};
        if (resource_matches(filename, "materials/particles/amphs_skyfx_extra/comet_head.vtex")) return {skyfx_extra::comet_head_texture};
        if (resource_matches(filename, "materials/particles/amphs_skyfx_extra/comet_tail.vtex")) return {skyfx_extra::comet_tail_texture};
        if (resource_matches(filename, "materials/particles/amphs_skyfx_extra/extra_dot.vtex")) return {skyfx_extra::extra_dot_texture};
        if (resource_matches(filename, "materials/particles/amphs_skyfx_extra/extra_line.vtex")) return {skyfx_extra::extra_line_texture};
        if (resource_matches(filename, "materials/particles/amphs_skyfx_extra/extra_plane.vtex")) return {skyfx_extra::extra_plane_texture};
        if (resource_matches(filename, "materials/particles/amphs_skyfx_extra/nebula_dust.vtex")) return {skyfx_extra::nebula_dust_texture};
        if (resource_matches(filename, "materials/particles/amphs_skyfx_extra/nebula_gas.vtex")) return {skyfx_extra::nebula_gas_texture};
        if (resource_matches(filename, "materials/particles/amphs_skyfx_extra/planets.vtex")) return {skyfx_extra::planets_texture};
        if (resource_matches(filename, "materials/particles/amphs_skyfx_extra/storm_cloud.vtex")) return {skyfx_extra::storm_cloud_texture};
        if (resource_matches(filename, "materials/particles/amphs_skyfx_extra/storm_flash.vtex")) return {skyfx_extra::storm_flash_texture};
        if (resource_matches(filename, "materials/particles/amphs_skyfx_extra/sun_disc.vtex")) return {skyfx_extra::sun_disc_texture};
        if (resource_matches(filename, "materials/particles/amphs_skyfx_extra/sun_halo.vtex")) return {skyfx_extra::sun_halo_texture};
        if (resource_matches(filename, "materials/particles/amphs_skyfx_extra/sun_rays.vtex")) return {skyfx_extra::sun_rays_texture};
        if (resource_matches(filename, "particles/embedded/snow.vpcf")) return {weather::snow};
        if (resource_matches(filename, "particles/embedded/rain.vpcf")) return {weather::rain};
        if (resource_matches(filename, "particles/embedded/stars.vpcf")) return {weather::stars};
        if (resource_matches(filename, "particles/embedded/sakura_v2.vpcf")) return {worldfx::sakura_effect};
        if (resource_matches(filename, "particles/embedded/ash_v2.vpcf")) return {worldfx::ash_effect};
        if (resource_matches(filename, "particles/embedded/butterflies_v2.vpcf")) return {worldfx::butterflies_effect};
        if (resource_matches(filename, "materials/particles/amphs_world_v2/sakura.vtex")) return {worldfx::sakura_texture};
        if (resource_matches(filename, "materials/particles/amphs_world_v2/ash.vtex")) return {worldfx::ash_texture};
        if (resource_matches(filename, "materials/particles/amphs_world_v2/butterflies.vtex")) return {worldfx::butterflies_texture};
        if (resource_matches(filename, "particles/embedded/snow_controlled.vpcf")) return {worldfx::snow_controlled_effect};
        if (resource_matches(filename, "particles/embedded/rain_controlled.vpcf")) return {worldfx::rain_controlled_effect};
        // rain with ground impact (tools/rainfx): parent = rain_controlled + splash/droplets/ripple/mist children
        if (resource_matches(filename, "particles/embedded/rain_fx_v3.vpcf")) return {rainfx::rain_fx_v3_effect};
        if (resource_matches(filename, "particles/embedded/rain_splash_v3.vpcf")) return {rainfx::rain_splash_v3_effect};
        if (resource_matches(filename, "particles/embedded/rain_droplets_v3.vpcf")) return {rainfx::rain_droplets_v3_effect};
        if (resource_matches(filename, "particles/embedded/rain_ripple_v3.vpcf")) return {rainfx::rain_ripple_v3_effect};
        if (resource_matches(filename, "particles/embedded/rain_mist_v3.vpcf")) return {rainfx::rain_mist_v3_effect};
        if (resource_matches(filename, "materials/particles/amphs_rainfx/ripple.vtex")) return {rainfx::ripple_texture};
        // rain v4 (2026-10-28, tools/rainfx): rings high above the player, CP3 tilted gravity, refractive ripples
        if (resource_matches(filename, "particles/embedded/rain_fx_v4.vpcf")) return {rainfx::rain_fx_v4_effect};
        if (resource_matches(filename, "particles/embedded/rain_drip_v4.vpcf")) return {rainfx::rain_drip_v4_effect};
        if (resource_matches(filename, "particles/embedded/rain_ripple_v4.vpcf")) return {rainfx::rain_ripple_v4_effect};
        if (resource_matches(filename, "particles/embedded/rain_mist_v4.vpcf")) return {rainfx::rain_mist_v4_effect};
        if (resource_matches(filename, "particles/embedded/stars_controlled.vpcf")) return {worldfx::stars_controlled_effect};
        if (resource_matches(filename, "particles/embedded/amphetamine_v2.vpcf")) return {worldfx::amphetamine_effect};
        if (resource_matches(filename, "particles/embedded/fireflies_v2.vpcf")) return {worldfx::fireflies_effect};
        if (resource_matches(filename, "particles/embedded/hearts_v2.vpcf")) return {worldfx::hearts_effect};
        if (resource_matches(filename, "materials/particles/amphs_world_v2/hearts.vtex")) return {worldfx::hearts_texture};
        if (resource_matches(filename, "particles/embedded/shooting_stars_v2.vpcf")) return {worldfx::shooting_stars_effect};
        if (resource_matches(filename, "materials/particles/amphs_world_v2/shooting_stars.vtex")) return {worldfx::shooting_stars_texture};
        if (resource_matches(filename, "particles/embedded/autumn_leaves_v2.vpcf")) return {worldfx::autumn_leaves_effect};
        if (resource_matches(filename, "materials/particles/amphs_world_v2/fireflies.vtex")) return {worldfx::fireflies_texture};
        if (resource_matches(filename, "materials/particles/amphs_world_v2/autumn_leaves.vtex")) return {worldfx::autumn_leaves_texture};
        if (resource_matches(filename, "particles/embedded/capsule_v2.vpcf")) return {worldfx::capsule_effect};
        if (resource_matches(filename, "particles/embedded/tablet_v2.vpcf")) return {worldfx::tablet_effect};
        if (resource_matches(filename, "particles/embedded/syringe_v2.vpcf")) return {worldfx::syringe_effect};
        if (resource_matches(filename, "materials/particles/amphs_world_v2/capsule.vtex")) return {worldfx::capsule_texture};
        if (resource_matches(filename, "materials/particles/amphs_world_v2/tablet.vtex")) return {worldfx::tablet_texture};
        if (resource_matches(filename, "materials/particles/amphs_world_v2/syringe.vtex")) return {worldfx::syringe_texture};
        if (resource_matches(filename, "particles/embedded/killstars.vpcf")) return {effects::killstars};
        if (resource_matches(filename, "particles/embedded/kill.vpcf")) return {effects::killstars};
        if (resource_matches(filename, "particles/embedded/tracer.vpcf")) return {effects::tracer};
        if (resource_matches(filename, "particles/embedded/tracer_laser.vpcf")) return {tracerfx::laser};
        if (resource_matches(filename, "particles/embedded/tracer_energy.vpcf")) return {tracerfx::energy};
        if (resource_matches(filename, "particles/embedded/tracer_lightning.vpcf")) return {tracerfx::lightning};
        if (resource_matches(filename, "particles/embedded/tracer_plasma.vpcf")) return {tracerfx::plasma};
        if (resource_matches(filename, "particles/embedded/tracer_wave.vpcf")) return {tracerfx::wave};
        if (resource_matches(filename, "particles/embedded/tracer_smoke.vpcf")) return {tracerfx::smoke};
        if (resource_matches(filename, "particles/embedded/tracer_fire.vpcf")) return {tracerfx::fire};
        if (resource_matches(filename, "particles/embedded/tracer_pearls.vpcf")) return {tracerfx::pearls};
        if (resource_matches(filename, "particles/embedded/tracer_solid.vpcf")) return {tracerfx::solid};
        if (resource_matches(filename, "particles/embedded/tracer_stars.vpcf")) return {tracerfx::stars};
        if (resource_matches(filename, "particles/embedded/tracer_stars_c0.vpcf")) return {tracerfx::stars_c0};
        if (resource_matches(filename, "particles/embedded/tracer_stars_c1.vpcf")) return {tracerfx::stars_c1};
        // grenade trail (tools/nadefx): 4 styles + 2 child systems, each with an _xray copy
        // (no depth test, "through walls"), stock textures only (no .vtex)
        if (resource_matches(filename, "particles/embedded/nade_trail_glow_v1.vpcf")) return {nadefx::glow_v1};
        if (resource_matches(filename, "particles/embedded/nade_trail_smoke_v1.vpcf")) return {nadefx::smoke_v1};
        if (resource_matches(filename, "particles/embedded/nade_trail_sparks_v1.vpcf")) return {nadefx::sparks_v1};
        if (resource_matches(filename, "particles/embedded/nade_trail_sparks_child_v1.vpcf")) return {nadefx::sparks_child_v1};
        if (resource_matches(filename, "particles/embedded/nade_trail_comet_v1.vpcf")) return {nadefx::comet_v1};
        if (resource_matches(filename, "particles/embedded/nade_trail_comet_head_v1.vpcf")) return {nadefx::comet_head_v1};
        if (resource_matches(filename, "particles/embedded/nade_trail_glow_v1_xray.vpcf")) return {nadefx::glow_v1_xray};
        if (resource_matches(filename, "particles/embedded/nade_trail_smoke_v1_xray.vpcf")) return {nadefx::smoke_v1_xray};
        if (resource_matches(filename, "particles/embedded/nade_trail_sparks_v1_xray.vpcf")) return {nadefx::sparks_v1_xray};
        if (resource_matches(filename, "particles/embedded/nade_trail_sparks_child_v1_xray.vpcf")) return {nadefx::sparks_child_v1_xray};
        if (resource_matches(filename, "particles/embedded/nade_trail_comet_v1_xray.vpcf")) return {nadefx::comet_v1_xray};
        if (resource_matches(filename, "particles/embedded/nade_trail_comet_head_v1_xray.vpcf")) return {nadefx::comet_head_v1_xray};
        // player trail particles (tools/playerfx): 9 styles + 2 child systems
        if (resource_matches(filename, "particles/embedded/player_fx_aura_v2.vpcf")) return {playerfx::aura_v2};
        if (resource_matches(filename, "particles/embedded/player_fx_aura_spark_v2.vpcf")) return {playerfx::aura_spark_v2};
        if (resource_matches(filename, "particles/embedded/player_fx_confetti_v2.vpcf")) return {playerfx::confetti_v2};
        if (resource_matches(filename, "particles/embedded/player_fx_glitter_v2.vpcf")) return {playerfx::glitter_v2};
        if (resource_matches(filename, "particles/embedded/player_fx_embers_v2.vpcf")) return {playerfx::embers_v2};
        if (resource_matches(filename, "particles/embedded/player_fx_leaves_v2.vpcf")) return {playerfx::leaves_v2};
        if (resource_matches(filename, "particles/embedded/player_fx_leaves_dead_v2.vpcf")) return {playerfx::leaves_dead_v2};
        if (resource_matches(filename, "particles/embedded/player_fx_orbs_v2.vpcf")) return {playerfx::orbs_v2};
        if (resource_matches(filename, "particles/embedded/player_fx_dust_v2.vpcf")) return {playerfx::dust_v2};
        if (resource_matches(filename, "particles/embedded/player_fx_stars_v2.vpcf")) return {playerfx::stars_v2};
        if (resource_matches(filename, "particles/embedded/player_fx_snow_v2.vpcf")) return {playerfx::snow_v2};
        // skin fx (tools/skinfx, generated table: every style + child system)
        for (const auto& e : skinfx::k_entries)
            if (resource_matches(filename, e.path)) return {e.data, e.size};
        // blood color (tools/bloodfx, generated table: systems + decal materials/textures)
        if (filename.find("bloodfx") != std::string_view::npos)
            for (const auto& e : bloodfx::k_entries)
                if (resource_matches(filename, e.path)) return {e.data, e.size};
        if (resource_matches(filename, "particles/embedded/sparks.vpcf")) return {effects::sparks};
        if (resource_matches(filename, "particles/embedded/fade.vpcf")) return {effects::fade};
        // soul rise / angel soul kill effects (tools/soulfx)
        if (resource_matches(filename, "particles/embedded/soul_rise_v1.vpcf")) return {soulfx::soul_rise_v1_effect};
        if (resource_matches(filename, "particles/embedded/soul_angel_v1.vpcf")) return {soulfx::soul_angel_v1_effect};
        if (resource_matches(filename, "particles/embedded/soul_rise_wisps_v1.vpcf")) return {soulfx::soul_rise_wisps_v1_effect};
        if (resource_matches(filename, "particles/embedded/soul_rise_sparkles_v1.vpcf")) return {soulfx::soul_rise_sparkles_v1_effect};
        if (resource_matches(filename, "particles/embedded/soul_rise_burst_v1.vpcf")) return {soulfx::soul_rise_burst_v1_effect};
        if (resource_matches(filename, "materials/particles/amphs_soulfx/soul_ghost.vtex")) return {soulfx::soul_ghost_texture};
        if (resource_matches(filename, "materials/particles/amphs_soulfx/soul_angel.vtex")) return {soulfx::soul_angel_texture};
        if (resource_matches(filename, "materials/particles/amphs_soulfx/soul_wisp.vtex")) return {soulfx::soul_wisp_texture};
        if (resource_matches(filename, "materials/particles/amphs_soulfx/soul_spark.vtex")) return {soulfx::soul_spark_texture};
        if (resource_matches(filename, "particles/embedded/halo.vpcf")) return {effects::halo};
        if (resource_matches(filename, "particles/embedded/bluetime.vpcf")) return {killfx::bluetime};
        if (resource_matches(filename, "particles/embedded/envspark.vpcf")) return {killfx::env_spark};
        // molotov / incendiary fire color (tools/infernofx, generated table: tintable stock tree)
        if (filename.find("inferno_tint_") != std::string_view::npos)
            for (const auto& e : infernofx::k_entries)
                if (resource_matches(filename, e.path)) return {e.data, e.size};
        // HE grenade explosion color (tools/hefx, generated table: tintable stock tree)
        if (filename.find("embedded/hefx/") != std::string_view::npos)
            for (const auto& e : hefx::k_entries)
                if (resource_matches(filename, e.path)) return {e.data, e.size};
        // C4 LED light color (tools/c4fx, generated table: tintable stock tree)
        if (filename.find("embedded/c4fx/") != std::string_view::npos)
            for (const auto& e : c4fx::k_entries)
                if (resource_matches(filename, e.path)) return {e.data, e.size};
        // 3D pets (tools/petfx: vmdl/vmat/vtex compilados de cada peca)
        if (filename.find("models/amphs/pets/") != std::string_view::npos)
            for (const auto& e : petfx::k_entries)
                if (resource_matches(filename, e.path)) return {e.data, e.size};
        // custom kill effects (tools/killfx_<group>, generated tables: systems + textures)
        if (filename.find("killfx_") != std::string_view::npos) {
            for (const auto& e : killfx_zeus::k_entries)
                if (resource_matches(filename, e.path)) return {e.data, e.size};
            for (const auto& e : killfx_cosmic::k_entries)
                if (resource_matches(filename, e.path)) return {e.data, e.size};
            for (const auto& e : killfx_dissolve::k_entries)
                if (resource_matches(filename, e.path)) return {e.data, e.size};
            for (const auto& e : killfx_reaper::k_entries)
                if (resource_matches(filename, e.path)) return {e.data, e.size};
            for (const auto& e : killfx_inferno::k_entries)
                if (resource_matches(filename, e.path)) return {e.data, e.size};
            for (const auto& e : killfx_nature::k_entries)
                if (resource_matches(filename, e.path)) return {e.data, e.size};
            for (const auto& e : killfx_spirit::k_entries)
                if (resource_matches(filename, e.path)) return {e.data, e.size};
        }
        return {};
    }
}
