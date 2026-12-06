#pragma once
// GERADO por tools/hq_textures/make_hq.py — nao editar a mao.
// Texturas do VPK sem mipmaps (pixelavam nos chams) remasterizadas com mips.
// A DLL grava em csgo/materials/chams/hq/ (prepare_hq em materials.cpp) e
// material_presets::hq_texture troca o caminho do VPK pelo HQ no emit.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc23-extensions"
namespace systems::detail::hq_blobs {
inline constexpr unsigned char clouds_01[] = {
#embed "../../../../assets/hq/clouds_01.vtex_c"
};
inline constexpr unsigned char clouds_02[] = {
#embed "../../../../assets/hq/clouds_02.vtex_c"
};
inline constexpr unsigned char noise_plasma[] = {
#embed "../../../../assets/hq/noise_plasma.vtex_c"
};
inline constexpr unsigned char noise_veins[] = {
#embed "../../../../assets/hq/noise_veins.vtex_c"
};
inline constexpr unsigned char noise_cellular[] = {
#embed "../../../../assets/hq/noise_cellular.vtex_c"
};
inline constexpr unsigned char noise_cellular_painted[] = {
#embed "../../../../assets/hq/noise_cellular_painted.vtex_c"
};
inline constexpr unsigned char noise_rock[] = {
#embed "../../../../assets/hq/noise_rock.vtex_c"
};
inline constexpr unsigned char noise_gaussian[] = {
#embed "../../../../assets/hq/noise_gaussian.vtex_c"
};
inline constexpr unsigned char digital[] = {
#embed "../../../../assets/hq/digital.vtex_c"
};
inline constexpr unsigned char electric[] = {
#embed "../../../../assets/hq/electric.vtex_c"
};
inline constexpr unsigned char beam_hollow[] = {
#embed "../../../../assets/hq/beam_hollow.vtex_c"
};
inline constexpr unsigned char beam_squigly[] = {
#embed "../../../../assets/hq/beam_squigly.vtex_c"
};
inline constexpr unsigned char beam_flame[] = {
#embed "../../../../assets/hq/beam_flame.vtex_c"
};
inline constexpr unsigned char film_grain[] = {
#embed "../../../../assets/hq/film_grain.vtex_c"
};
inline constexpr unsigned char replay_noise[] = {
#embed "../../../../assets/hq/replay_noise.vtex_c"
};
inline constexpr unsigned char rain_ripples[] = {
#embed "../../../../assets/hq/rain_ripples.vtex_c"
};
inline constexpr unsigned char snow_sparkle[] = {
#embed "../../../../assets/hq/snow_sparkle.vtex_c"
};
inline constexpr unsigned char water_droplets[] = {
#embed "../../../../assets/hq/water_droplets.vtex_c"
};
inline constexpr unsigned char water_waves[] = {
#embed "../../../../assets/hq/water_waves.vtex_c"
};
inline constexpr unsigned char holo_swirl[] = {
#embed "../../../../assets/hq/holo_swirl.vtex_c"
};
inline constexpr unsigned char titanium[] = {
#embed "../../../../assets/hq/titanium.vtex_c"
};
inline constexpr unsigned char titanium_ramp[] = {
#embed "../../../../assets/hq/titanium_ramp.vtex_c"
};
inline constexpr unsigned char titanium_ramp_2[] = {
#embed "../../../../assets/hq/titanium_ramp_2.vtex_c"
};
inline constexpr unsigned char anodized_rings[] = {
#embed "../../../../assets/hq/anodized_rings.vtex_c"
};
inline constexpr unsigned char anodized_hex[] = {
#embed "../../../../assets/hq/anodized_hex.vtex_c"
};
inline constexpr unsigned char glitter[] = {
#embed "../../../../assets/hq/glitter.vtex_c"
};
struct entry { const char* vpk; const char* hq; const char* file; const unsigned char* data; unsigned long long size; };
inline constexpr entry k_entries[]{
	{ "materials/particle/tile/tile_clouds_01.vtex", "materials/chams/hq/clouds_01.vtex", "clouds_01.vtex_c", clouds_01, sizeof( clouds_01 ) },
	{ "materials/particle/tile/tile_clouds_02.vtex", "materials/chams/hq/clouds_02.vtex", "clouds_02.vtex_c", clouds_02, sizeof( clouds_02 ) },
	{ "materials/particle/tile/tile_noise_plasma.vtex", "materials/chams/hq/noise_plasma.vtex", "noise_plasma.vtex_c", noise_plasma, sizeof( noise_plasma ) },
	{ "materials/particle/tile/tile_noise_01.vtex", "materials/chams/hq/noise_veins.vtex", "noise_veins.vtex_c", noise_veins, sizeof( noise_veins ) },
	{ "materials/particle/tile/tile_noise_cellular.vtex", "materials/chams/hq/noise_cellular.vtex", "noise_cellular.vtex_c", noise_cellular, sizeof( noise_cellular ) },
	{ "materials/particle/tile/tile_noise_cellular_painted.vtex", "materials/chams/hq/noise_cellular_painted.vtex", "noise_cellular_painted.vtex_c", noise_cellular_painted, sizeof( noise_cellular_painted ) },
	{ "materials/particle/tile/tile_noise_cellular_painted_darkseer.vtex", "materials/chams/hq/noise_rock.vtex", "noise_rock.vtex_c", noise_rock, sizeof( noise_rock ) },
	{ "materials/particle/tile/tile_noise_gaussian.vtex", "materials/chams/hq/noise_gaussian.vtex", "noise_gaussian.vtex_c", noise_gaussian, sizeof( noise_gaussian ) },
	{ "materials/particle/tile/tile_digital.vtex", "materials/chams/hq/digital.vtex", "digital.vtex_c", digital, sizeof( digital ) },
	{ "materials/particle/tile/tile_electric_01.vtex", "materials/chams/hq/electric.vtex", "electric.vtex_c", electric, sizeof( electric ) },
	{ "materials/particle/tile/tile_beam_hollow.vtex", "materials/chams/hq/beam_hollow.vtex", "beam_hollow.vtex_c", beam_hollow, sizeof( beam_hollow ) },
	{ "materials/particle/tile/tile_beam_squigly.vtex", "materials/chams/hq/beam_squigly.vtex", "beam_squigly.vtex_c", beam_squigly, sizeof( beam_squigly ) },
	{ "materials/particle/flames/beam_flame.vtex", "materials/chams/hq/beam_flame.vtex", "beam_flame.vtex_c", beam_flame, sizeof( beam_flame ) },
	{ "materials/dev/film_grain_noise_tga_ee035d08.vtex", "materials/chams/hq/film_grain.vtex", "film_grain.vtex_c", film_grain, sizeof( film_grain ) },
	{ "materials/dev/replay_noise_color_psd_8d05cbbe.vtex", "materials/chams/hq/replay_noise.vtex", "replay_noise.vtex_c", replay_noise, sizeof( replay_noise ) },
	{ "materials/dev/rain_ripples.vtex", "materials/chams/hq/rain_ripples.vtex", "rain_ripples.vtex_c", rain_ripples, sizeof( rain_ripples ) },
	{ "materials/dev/snow_sparkle.vtex", "materials/chams/hq/snow_sparkle.vtex", "snow_sparkle.vtex_c", snow_sparkle, sizeof( snow_sparkle ) },
	{ "materials/dev/water_droplets.vtex", "materials/chams/hq/water_droplets.vtex", "water_droplets.vtex_c", water_droplets, sizeof( water_droplets ) },
	{ "materials/dev/water_waves.vtex", "materials/chams/hq/water_waves.vtex", "water_waves.vtex_c", water_waves, sizeof( water_waves ) },
	{ "items/assets/paintkits/set_graphic_design/ht_peaks_rainbow_overlay_texture_psd_5a1e4050.vtex", "materials/chams/hq/holo_swirl.vtex", "holo_swirl.vtex_c", holo_swirl, sizeof( holo_swirl ) },
	{ "items/assets/paintkits/set_realism_camo/aq_titanium_rainbow_albedo_texture_psd_e57f4f8e.vtex", "materials/chams/hq/titanium.vtex", "titanium.vtex_c", titanium, sizeof( titanium ) },
	{ "items/assets/paintkits/set_realism_camo/aq_titanium_rainbow_color_ramp_psd_61f31dfd.vtex", "materials/chams/hq/titanium_ramp.vtex", "titanium_ramp.vtex_c", titanium_ramp, sizeof( titanium_ramp ) },
	{ "items/assets/paintkits/set_realism_camo/aq_titanium_rainbow_color_ramp_psd_6bf6face.vtex", "materials/chams/hq/titanium_ramp_2.vtex", "titanium_ramp_2.vtex_c", titanium_ramp_2, sizeof( titanium_ramp_2 ) },
	{ "items/assets/paintkits/workshop/example_anodized_air_tga_9f54bfc1.vtex", "materials/chams/hq/anodized_rings.vtex", "anodized_rings.vtex_c", anodized_rings, sizeof( anodized_rings ) },
	{ "items/assets/paintkits/workshop/example_anodized_multi_tga_7c6dd643.vtex", "materials/chams/hq/anodized_hex.vtex", "anodized_hex.vtex_c", anodized_hex, sizeof( anodized_hex ) },
	{ "materials/effects/squares_glitter_color_psd_8d090324.vtex", "materials/chams/hq/glitter.vtex", "glitter.vtex_c", glitter, sizeof( glitter ) },
};
} // namespace systems::detail::hq_blobs
#pragma clang diagnostic pop
