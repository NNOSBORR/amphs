#pragma once

#include <algorithm>
#include <cstdint>
#include <string_view>

// amphs port: kill effect catalog, split in two sources:
//   game   - stock vpk systems played as-is (only intensity: stacked copies)
//   custom - systems we author/embed (tools/soulfx, effects.hpp, killfx.hpp), served
//            from the embedded byte arrays via the service_read hook; each one declares
//            which knobs the menu exposes through its control-point contract.
namespace features::misc::killfx {

	enum class source : std::uint8_t { game, custom };

	enum flags : std::uint8_t
	{
		none      = 0,
		color_cp1 = 1 << 0, // CP1 = RGB tint 0..255
		color_cp2 = 1 << 1, // CP2 = RGB tint 0..255 (soul fade)
		motion    = 1 << 2, // CP1 tint, CP2.x size, CP3 = (lifetime s, rise speed u/s, accel u/s^2)
		bound     = 1 << 3, // CP0 bound to the victim entity (ragdoll follows); with contract
		                    // also CP6 (character snapshot for model emission, killfx_dissolve)
		retired   = 1 << 4, // hidden from the menu; saved configs fall back (resolve)
		contract  = 1 << 5, // tools/killfx_common/CONTRACT.md: CP1 tint, CP2 (size, density),
		                    // CP3 (duration, speed), CP4 killer eye; destroyed after life_ms
	};

	struct effect
	{
		const char* name;
		const char* path;
		source src;
		std::uint8_t flags;
		std::uint32_t life_ms{ 800 };              // contract: authored length at duration 1
		std::uint8_t r{ 255 }, g{ 255 }, b{ 255 }; // contract: default tint
	};

	// Config stores the INDEX into this table: append new entries, never reorder or
	// delete. A bad effect is flagged `retired` (its embedded bytes can go away).
	inline constexpr effect k_effects[]
	{
		{ "he explosion",      "particles/explosions_fx/explosion_hegrenade_brief.vpcf", source::game, none },
		{ "basic explosion",   "particles/explosions_fx/explosion_basic.vpcf", source::game, none },
		{ "c4 explosion",      "particles/explosions_fx/explosion_c4_500.vpcf", source::game, none },
		{ "lightning blue",    "particles/embedded/lightblue.vpcf", source::custom, retired },
		{ "lightning green",   "particles/embedded/lightgreen.vpcf", source::custom, retired },
		{ "lightning purple",  "particles/embedded/lightpurple.vpcf", source::custom, retired },
		{ "explosion blue",    "particles/embedded/expblue.vpcf", source::custom, retired },
		{ "poxian explosion",  "particles/embedded/poxian.vpcf", source::custom, retired },
		{ "blue time",         "particles/embedded/bluetime.vpcf", source::custom, none },
		{ "blood splatter",    "particles/embedded/bloodsplat.vpcf", source::custom, retired },
		{ "blood pool",        "particles/embedded/bloodpool.vpcf", source::custom, retired },
		{ "spark",             "particles/embedded/envspark.vpcf", source::custom, none },
		{ "storm lightning",   "particles/rain_fx/storm_lightning_01_thin.vpcf", source::game, none },
		{ "electric spark",    "particles/generic_fx/fx_electricspark_flare.vpcf", source::game, none },
		{ "ricochet sparks",   "particles/impact_fx/impact_armor_ricochet.vpcf", source::game, none },
		{ "glass shatter",     "particles/impact_fx/impact_glass_flash.vpcf", source::game, none },
		{ "water splash",      "particles/water_impact/water_splash_03.vpcf", source::game, none },
		{ "blood burst",       "particles/blood_impact/blood_impact_headshot.vpcf", source::game, none },
		{ "flashbang pop",     "particles/explosions_fx/explosion_flashbang.vpcf", source::game, none },
		{ "incendiary burst",  "particles/inferno_fx/incendiary_explosion.vpcf", source::game, none },
		{ "bumpmine",          "particles/explosions_fx/bumpmine_detonate.vpcf", source::game, none },
		{ "money burst",       "particles/money_fx/moneycrate_burst_money.vpcf", source::game, none },
		{ "confetti",          "particles/weapons/cs_weapon_fx/confetti_balloons.vpcf", source::game, none },
		{ "chicken poof",      "particles/critters/chicken/chicken_gone_feathers_cheaper.vpcf", source::game, none },
		{ "gas explosion",     "particles/survival_fx/gas_cannister_impact.vpcf", source::game, none },
		{ "kill stars",        "particles/embedded/killstars.vpcf", source::custom, color_cp1 },
		{ "soul fade",         "particles/embedded/fade.vpcf", source::custom, color_cp2 | bound },
		{ "soul rise",         "particles/embedded/soul_rise_v1.vpcf", source::custom, motion },
		{ "angel soul",        "particles/embedded/soul_angel_v1.vpcf", source::custom, motion },
		// tools/killfx_<group> (CONTRACT.md); life_ms = authored length at duration 1
		{ "zeus strike", "particles/embedded/killfx_zeus_strike_v1.vpcf", source::custom, contract, 3500, 150, 200, 255 },
		{ "orbital laser", "particles/embedded/killfx_orbital_laser_v1.vpcf", source::custom, contract, 3900, 255, 90, 30 },
		{ "black hole", "particles/embedded/killfx_cosmic_blackhole_v1.vpcf", source::custom, contract, 3700, 170, 60, 255 },
		{ "supernova", "particles/embedded/killfx_cosmic_supernova_v1.vpcf", source::custom, contract, 3050, 255, 210, 140 },
		{ "disintegrate", "particles/embedded/killfx_dissolve_ash_v1.vpcf", source::custom, contract | bound, 3700, 255, 128, 48 },
		{ "glitch", "particles/embedded/killfx_dissolve_glitch_v1.vpcf", source::custom, contract | bound, 2200, 0, 230, 255 },
		{ "reaper", "particles/embedded/killfx_reaper_scythe_v1.vpcf", source::custom, contract, 3600, 140, 255, 90 },
		{ "flaming skull", "particles/embedded/killfx_reaper_skull_v1.vpcf", source::custom, contract, 3600, 255, 110, 25 }, // v2 10-06: crown folded into the root (v1 crashed: InheritFromParentParticles)
		{ "hell portal", "particles/embedded/killfx_inferno_portal_v1.vpcf", source::custom, contract, 4300, 255, 70, 20 },
		{ "meteor", "particles/embedded/killfx_inferno_meteor_v1.vpcf", source::custom, contract, 4100, 255, 110, 30 },
		{ "ice prison", "particles/embedded/killfx_nature_ice_v1.vpcf", source::custom, contract, 3100, 170, 230, 255 },
		{ "petal storm", "particles/embedded/killfx_nature_petals_v1.vpcf", source::custom, contract, 4100, 255, 170, 205 },
		{ "soul harvest", "particles/embedded/killfx_spirit_harvest_v1.vpcf", source::custom, contract, 2800, 160, 240, 255 },
		{ "swarm", "particles/embedded/killfx_spirit_swarm_v1.vpcf", source::custom, contract, 4400, 35, 125, 255 },
	};

	inline constexpr int k_effect_count{ static_cast< int >( sizeof( k_effects ) / sizeof( k_effects[ 0 ] ) ) };

	inline constexpr int k_kill_stars_index{ 25 };
	inline constexpr int k_soul_fade_index{ 26 };
	inline constexpr int k_soul_rise_index{ 27 };
	inline constexpr int k_angel_soul_index{ 28 };
	static_assert( std::string_view{ k_effects[ k_kill_stars_index ].path } == "particles/embedded/killstars.vpcf", "kill stars slot moved" );
	static_assert( std::string_view{ k_effects[ k_soul_fade_index ].path } == "particles/embedded/fade.vpcf", "soul fade slot moved" );
	static_assert( std::string_view{ k_effects[ k_soul_rise_index ].path } == "particles/embedded/soul_rise_v1.vpcf", "soul rise slot moved" );
	static_assert( std::string_view{ k_effects[ k_angel_soul_index ].path } == "particles/embedded/soul_angel_v1.vpcf", "angel soul slot moved" );

	[[nodiscard]] constexpr bool has( int index, std::uint8_t flag )
	{
		return index >= 0 && index < k_effect_count && ( k_effects[ index ].flags & flag ) != 0;
	}

	// Saved index -> playable index: out of range or retired falls back to the
	// first live entry of the same source (soul rise for the retired custom ones).
	[[nodiscard]] constexpr int resolve( int index )
	{
		if ( index < 0 || index >= k_effect_count )
		{
			return 0;
		}

		if ( !( k_effects[ index ].flags & retired ) )
		{
			return index;
		}

		return k_effects[ index ].src == source::custom ? k_soul_rise_index : 0;
	}

	// Menu helpers: the live entries of one source, in table order.
	[[nodiscard]] constexpr int list( source src, int* out_indices, const char** out_names )
	{
		auto n = 0;
		for ( auto i = 0; i < k_effect_count; ++i )
		{
			if ( k_effects[ i ].src != src || ( k_effects[ i ].flags & retired ) )
			{
				continue;
			}

			out_indices[ n ] = i;
			out_names[ n ] = k_effects[ i ].name;
			++n;
		}

		return n;
	}

	[[nodiscard]] constexpr bool supports_color( int index )
	{
		return has( index, color_cp1 | color_cp2 | motion | contract );
	}

	// Soul motion (tools/soulfx CP3). Authored: 2.3 s, 53 u/s + 26 u/s^2 = ~190 u,
	// which felt too fast: speed 1.0 in the menu plays it at 0.55 of that (~4.2 s).
	// speed scales time (lifetime / speed), height scales distance; solving
	// h = v*t + a*t^2/2 for both keeps the same easing at any setting.
	struct soul_motion
	{
		float lifetime;
		float velocity;
		float accel;
	};

	[[nodiscard]] constexpr soul_motion solve_soul_motion( float speed, float height )
	{
		speed = std::clamp( speed, 0.2f, 3.0f ) * 0.55f;
		height = std::clamp( height, 0.2f, 2.6f );
		return { 2.3f / speed, 53.0f * height * speed, 26.0f * height * speed * speed };
	}

} // namespace features::misc::killfx
