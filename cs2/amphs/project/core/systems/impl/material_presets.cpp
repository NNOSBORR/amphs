#include <pch/pch.hpp>
#include "../material_presets.hpp"

#ifndef AMPHS_PREVIEW
#include <utilities/logging/logging.hpp>
#endif

#include <filesystem>
#include <cwctype>

// Ver material_presets.hpp. Regras desta unidade (DLL manual-mapped):
//  - nada de throw/catch: filesystem so com error_code, numero so com strtof/strtol;
//  - nada de static local com inicializacao dinamica (threadSafeInit esta off):
//    todo estado e global de namespace;
//  - o KV3 que vai pro engine e SEMPRE re-emitido a partir dos parametros ja
//    validados, nunca o texto cru do arquivo — arquivo quebrado vira preset
//    invalido (flat), nao entrada estranha no LoadKV3.

namespace systems::material_presets {

	namespace {

		constexpr const char* k_kv3_header =
			"<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} "
			"format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->\n";

		constexpr const char* k_file_header =
			"// amphs.club material preset (visuals > materials). The file name is the preset name.\n"
			"// shaders: csgo_unlitgeneric.vfx csgo_complex.vfx csgo_character.vfx csgo_effects.vfx generic.vfx solidcolor.vfx tools_wireframe.vfx csgo_weapon_sticker.vfx\n"
			"// F_* = shader flag (int), g_fl* = float, g_v* = [x, y, z, w], g_b* = 0/1, g_n* = int, g_t* = resource:\"materials/....vtex\"\n"
			"// The occluded (through walls) twin is generated automatically.\n"
			"// Animation (amphs_* keys, never sent to the engine): amphs_speed, amphs_direction (deg), amphs_scale, amphs_fps,\n"
			"//   amphs_sequence = \"folder under game/csgo with .vtex_c frames\", amphs_sequence_param = \"g_tColor\".\n"
			"// Native sheet flipbook: F_TEXTURE_ANIMATION = 1, g_vAnimationGrid = [cols, rows], g_nNumAnimationCells, g_flAnimationTimePerFrame.\n";

		// mesmo corpo do "flat" embutido: ponto de partida do "new preset"
		constexpr const char* k_flat_template = R"#(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
			format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
			{
				shader = "csgo_unlitgeneric.vfx"
				F_RENDER_BACKFACES = 0
				F_PAINT_VERTEX_COLORS = 1
				F_TRANSLUCENT = 1
				F_BLEND_MODE = 1
				g_vColorTint = [1.0, 1.0, 1.0, 1.0]
				g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
				g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
			})#";


		// ── pack animado ─────────────────────────────────────────────────────
		// So texturas que JA existem nos VPKs do CS2 (nada embutido na DLL).
		// Semeado uma vez em %APPDATA%\amphs.club\materials (marcador .pack_v1);
		// depois sao presets comuns: editaveis, exportaveis, apagaveis.
		// Parametros conferidos contra os vmat_c do proprio jogo (decodificados
		// do pak01): csgo_complex consome g_vTexCoordScrollSpeed e
		// g_vSelfIllumScrollSpeed; csgo_effects g_vMask{1,2,3}PanSpeed/Scale e
		// g_vTexCoordScrollSpeed; csgo_unlitgeneric g_vTexCoordScrollSpeed/
		// Offset/Scale. Flipbook nativo (F_TEXTURE_ANIMATION) existe em
		// complex/unlitgeneric.
#define AMP_STAR "materials/particle/tile/tile_starfield.vtex"
#define AMP_CL1 "materials/particle/tile/tile_clouds_01.vtex"
#define AMP_CL2 "materials/particle/tile/tile_clouds_02.vtex"
#define AMP_PLASMA "materials/particle/tile/tile_noise_plasma.vtex"
#define AMP_VEINS "materials/particle/tile/tile_noise_01.vtex"
#define AMP_CELL "materials/particle/tile/tile_noise_cellular.vtex"
#define AMP_CELLP "materials/particle/tile/tile_noise_cellular_painted.vtex"
#define AMP_ROCK "materials/particle/tile/tile_noise_cellular_painted_darkseer.vtex"
#define AMP_GAUSS "materials/particle/tile/tile_noise_gaussian.vtex"
#define AMP_ELEC "materials/particle/tile/tile_electric_01.vtex"
#define AMP_DIGI "materials/particle/tile/tile_digital.vtex"
#define AMP_SPECTRUM "items/assets/stickers/workshop/example_spectrum_tga_8031342a.vtex"
#define AMP_WHITE "materials/dev/primary_white_color_tga_21186c76.vtex"
#define AMP_NORMAL "materials/default/default_normal_tga_7652cb.vtex"
#define AMP_MASK "materials/default/default_mask_tga_fde710a5.vtex"
#define AMP_MASK2 "materials/default/default_mask_tga_344101f8.vtex"
// lote 2 (10-07): alpha conferido no pak01 — scan_lines/fogo/hex/holo/perola/beam_hollow
// sao opacos (255); arcos eletricos tem alpha so no raio (ok em aditivo)
#define AMP_SCAN "materials/particle/scan_lines.vtex"
#define AMP_FIRE "materials/particle/beam_fire_02_color_psd_2409f145.vtex"
#define AMP_HEX "items/assets/paintkits/workshop/example_anodized_multi_tga_7c6dd643.vtex"
#define AMP_SWIRL "items/assets/paintkits/set_graphic_design/ht_peaks_rainbow_overlay_texture_psd_5a1e4050.vtex"
#define AMP_PEARL "items/assets/paintkits/volatile_02/patterns/gradient_cyan_purple_color_psd_6cb787e1.vtex"
#define AMP_BEAMS "materials/particle/tile/tile_beam_hollow.vtex"
#define AMP_ARCS "materials/particle/electrical/electrical_arc03.vtex"
#define AMP_SMOKE "materials/effects/smoke/smoke_cloud_detail_psd_d364e06d.vtex"
#define AMP_GLITTER "materials/effects/squares_glitter_color_psd_8d090324.vtex"
// galaxy 1024 com mips (assets/galaxy, gravadas pela DLL em csgo/materials/chams/galaxy):
// as tile_* do VPK sao 512 BC1 com NO_LOD (1 mip) e pixelavam no boneco
#define AMP_GALAXY_NEBULA "materials/chams/galaxy/galaxy_nebula_png_f5bc6f79.vtex"
#define AMP_GALAXY_STARS "materials/chams/galaxy/galaxy_stars_png_399b72c6.vtex"

#define AMP_EFFECTS_HEAD( additive, tint, boost, opacity ) \
	"shader = \"csgo_effects.vfx\"\n F_ADDITIVE_BLEND = " additive "\n F_BLEND_MODE = 1\n F_TRANSLUCENT = 1\n" \
	" g_vColorTint = " tint "\n g_flColorBoost = " boost "\n g_flOpacityScale = " opacity "\n"
#define AMP_FLAT_FRESNEL " g_flFresnelExponent = 1.0\n g_flFresnelFalloff = 1.0\n g_flFresnelMin = 1.0\n g_flFresnelMax = 1.0\n"
#define AMP_COMPLEX_TAIL \
	" g_flMetalness = 0.0\n g_bFogEnabled = 0\n" \
	" g_tNormal = resource:\"" AMP_NORMAL "\"\n g_tAmbientOcclusion = resource:\"" AMP_MASK "\"\n g_tTintMask = resource:\"" AMP_MASK "\"\n"
#define AMP_TEX( name, path ) " " name " = resource:\"" path "\"\n"
// csgo_weapon_sticker (holo/foil/glitter reais): receita do csgo_gold_coin_holo.vmat_c
// (adesivo aplicado num MODELO, nao em arma) com a mascara/cor do adesivo brancas = corpo
// todo. Espectros 1024x256 com mips dos adesivos de major (o default_holospectrum e 4x4 preto).
#define AMP_HOLO_SPECTRUM "stickers/cologne2026/full_holospectrum_psd_c16bd7ce.vtex"
#define AMP_HOLO_COIN "models/inventory_items/csgo_coin/csgo_gold_coin_holospectrum_psd_d086c3ca.vtex"
#define AMP_HOLO_SHA "stickers/sha2024/holospectrum_psd_e164a5c2.vtex"
#define AMP_STICKER_WHITE "materials/default/default_ao_tga_559f1ac6.vtex"
#define AMP_STICKER_HEAD( holo, metallic, glitter, tint, sfx_boost ) \
	" shader = \"csgo_weapon_sticker.vfx\"\n g_bEnableSticker0 = 1\n" \
	" g_bHolographicSticker0 = " holo "\n g_bMetallicSticker0 = " metallic "\n g_bGlitterSticker0 = " glitter "\n" \
	" g_bPaperBackingSticker0 = 0\n g_bAutomaticPBRColorFittingSticker0 = 1\n g_bClampSpectrumVSticker0 = 1\n g_bFogEnabled = 1\n" \
	" g_flSticker0Wear = 0.0\n g_fWearScratchesSticker0 = 0.0\n g_vWearBiasSticker0 = [0.001, -4.0, 0.0, 0.0]\n" \
	" g_flColorBoostSticker0 = 1.0\n g_flSfxColorBoostSticker0 = " sfx_boost "\n g_flTintSaturateSticker0 = 1.0\n" \
	" g_vColorTint = [1.0, 1.0, 1.0, 0.0]\n g_vColorTintSticker0 = " tint "\n" \
	AMP_TEX( "g_tColor", "materials/default/default_color_tga_72dcfbfd.vtex" ) \
	AMP_TEX( "g_tNormal", "materials/default/default_normal_tga_7be61377.vtex" ) \
	AMP_TEX( "g_tMetalness", "materials/default/default_metal_tga_af1d7118.vtex" ) \
	AMP_TEX( "g_tAmbientOcclusion", AMP_STICKER_WHITE ) \
	AMP_TEX( "g_tSticker0", AMP_STICKER_WHITE ) AMP_TEX( "g_tSfxMaskSticker0", AMP_STICKER_WHITE ) \
	AMP_TEX( "g_tNormalRoughnessSticker0", "materials/default/default_normal_tga_4c6e7391.vtex" ) \
	AMP_TEX( "g_tGlitterNormalSticker0", "materials/default/stickers/squares_glitter_normal_tga_25145674.vtex" ) \
	AMP_TEX( "g_tStickerScratches", "materials/default/stickers/sticker_default_scratches_psd_a9ad199b.vtex" )
// borda acesa (mesmos valores do energy shield, que ja renderiza em jogo)
#define AMP_RIM_FRESNEL " g_flFresnelExponent = 1.5\n g_flFresnelFalloff = 2.0\n g_flFresnelMin = 1.0\n g_flFresnelMax = 0.35\n"

		struct pack_entry { const char* name; const char* body; };

		constexpr pack_entry k_pack[ ]{
			// nebulosa colorida (1024 + mips) rolando devagar + estrelas em self-illum na direcao oposta (parallax)
			{ "anim galaxy", "{\n shader = \"csgo_complex.vfx\"\n F_SELF_ILLUM = 1\n F_RENDER_BACKFACES = 1\n"
				" g_vColorTint = [1.3, 1.2, 1.4]\n g_flModelTintAmount = 0.0\n g_flOpacityScale = 1.0\n"
				" g_flSelfIllumBrightness = 4.0\n g_flSelfIllumScale = 1.0\n g_vSelfIllumTint = [0.85, 0.9, 1.0]\n g_flSelfIllumAlbedoFactor = 0.0\n"
				" g_vSelfIllumScrollSpeed = [-0.015, 0.01]\n g_vTexCoordScale = [1.2, 1.2]\n g_vTexCoordScrollSpeed = [0.01, 0.004]\n"
				AMP_COMPLEX_TAIL AMP_TEX( "g_tColor", AMP_GALAXY_NEBULA ) AMP_TEX( "g_tSelfIllumMask", AMP_GALAXY_STARS ) "}\n" },
			// overlay aditivo: estrelas so aparecem onde as duas nuvens se cruzam
			{ "anim nebula glow", "{\n " AMP_EFFECTS_HEAD( "1", "[0.6, 0.35, 1.0, 1.0]", "6.0", "0.9" ) AMP_FLAT_FRESNEL
				" g_vTexCoordScrollSpeed = [0.01, 0.02]\n g_vMask1Scale = [1.0, 1.0]\n g_vMask1PanSpeed = [0.03, 0.015]\n"
				" g_vMask2Scale = [0.7, 0.7]\n g_vMask2PanSpeed = [-0.02, 0.025]\n"
				AMP_TEX( "g_tColor", AMP_GALAXY_STARS ) AMP_TEX( "g_tMask1", AMP_CL1 ) AMP_TEX( "g_tMask2", AMP_CL2 ) AMP_TEX( "g_tMask3", AMP_MASK2 ) "}\n" },
			// plasma laranja x duas mascaras de ruido subindo em velocidades diferentes = chama
			{ "anim fire", "{\n " AMP_EFFECTS_HEAD( "1", "[1.0, 0.45, 0.1, 1.0]", "7.0", "1.0" ) AMP_FLAT_FRESNEL
				" g_vTexCoordScrollSpeed = [0.0, -0.25]\n g_vMask1Scale = [1.5, 1.5]\n g_vMask1PanSpeed = [0.02, -0.45]\n"
				" g_vMask2Scale = [2.0, 3.0]\n g_vMask2PanSpeed = [-0.03, -0.7]\n"
				AMP_TEX( "g_tColor", AMP_PLASMA ) AMP_TEX( "g_tMask1", AMP_CL1 ) AMP_TEX( "g_tMask2", AMP_GAUSS ) AMP_TEX( "g_tMask3", AMP_MASK2 ) "}\n" },
			// rocha escura + veios incandescentes (self-illum) escorrendo devagar
			{ "anim lava", "{\n shader = \"csgo_complex.vfx\"\n F_SELF_ILLUM = 1\n F_RENDER_BACKFACES = 1\n"
				" g_vColorTint = [0.3, 0.07, 0.03]\n g_flModelTintAmount = 0.0\n g_flOpacityScale = 1.0\n"
				" g_flSelfIllumBrightness = 6.0\n g_flSelfIllumScale = 1.0\n g_vSelfIllumTint = [1.0, 0.38, 0.06]\n g_flSelfIllumAlbedoFactor = 0.0\n"
				" g_vSelfIllumScrollSpeed = [0.012, 0.008]\n g_vTexCoordScale = [2.0, 2.0]\n g_vTexCoordScrollSpeed = [0.004, 0.002]\n"
				AMP_COMPLEX_TAIL AMP_TEX( "g_tColor", AMP_ROCK ) AMP_TEX( "g_tSelfIllumMask", AMP_VEINS ) "}\n" },
			// teia eletrica rapida, mascaras de ruido fazem os arcos piscarem
			{ "anim electric", "{\n " AMP_EFFECTS_HEAD( "1", "[0.45, 0.75, 1.0, 1.0]", "10.0", "1.0" ) AMP_FLAT_FRESNEL
				" g_vTexCoordScrollSpeed = [-0.12, 0.2]\n g_vMask1Scale = [1.2, 1.2]\n g_vMask1PanSpeed = [0.4, 0.25]\n"
				" g_vMask2Scale = [0.8, 0.8]\n g_vMask2PanSpeed = [-0.3, 0.2]\n"
				AMP_TEX( "g_tColor", AMP_ELEC ) AMP_TEX( "g_tMask1", AMP_GAUSS ) AMP_TEX( "g_tMask2", AMP_CL1 ) AMP_TEX( "g_tMask3", AMP_MASK2 ) "}\n" },
			// plasma magenta: o mesmo ruido em duas escalas cruzando
			{ "anim plasma", "{\n " AMP_EFFECTS_HEAD( "1", "[0.9, 0.3, 1.0, 1.0]", "8.0", "1.0" ) AMP_FLAT_FRESNEL
				" g_vTexCoordScrollSpeed = [0.05, -0.04]\n g_vMask1Scale = [0.7, 0.7]\n g_vMask1PanSpeed = [0.08, 0.11]\n"
				" g_vMask2Scale = [1.0, 1.0]\n g_vMask2PanSpeed = [-0.06, 0.05]\n"
				AMP_TEX( "g_tColor", AMP_PLASMA ) AMP_TEX( "g_tMask1", AMP_PLASMA ) AMP_TEX( "g_tMask2", AMP_CL1 ) AMP_TEX( "g_tMask3", AMP_MASK2 ) "}\n" },
			// duas camadas celulares em sentidos opostos = caustica de piscina
			{ "anim water", "{\n shader = \"csgo_complex.vfx\"\n F_SELF_ILLUM = 1\n F_RENDER_BACKFACES = 1\n F_TRANSLUCENT = 1\n"
				" g_vColorTint = [0.08, 0.35, 0.6]\n g_flModelTintAmount = 0.0\n g_flOpacityScale = 0.85\n"
				" g_flSelfIllumBrightness = 2.5\n g_flSelfIllumScale = 1.0\n g_vSelfIllumTint = [0.45, 0.9, 1.0]\n g_flSelfIllumAlbedoFactor = 0.0\n"
				" g_vSelfIllumScrollSpeed = [-0.025, 0.035]\n g_vTexCoordScale = [2.0, 2.0]\n g_vTexCoordScrollSpeed = [0.03, 0.015]\n"
				AMP_COMPLEX_TAIL AMP_TEX( "g_tColor", AMP_CELL ) AMP_TEX( "g_tSelfIllumMask", AMP_CELLP ) "}\n" },
			// faixa de espectro do sticker holo rolando (offset trava na faixa do arco-iris)
			{ "anim rainbow", "{\n shader = \"csgo_unlitgeneric.vfx\"\n F_TRANSLUCENT = 1\n F_BLEND_MODE = 1\n"
				" g_vColorTint = [1.0, 1.0, 1.0, 1.0]\n g_vTexCoordScale = [0.6, 0.17]\n g_vTexCoordOffset = [0.0, 0.79]\n"
				" g_vTexCoordScrollSpeed = [0.12, 0.0]\n" AMP_TEX( "g_tColor", AMP_SPECTRUM ) "}\n" },
			// espectro + brilho de plasma correndo por cima = holografico
			{ "anim holo shimmer", "{\n shader = \"csgo_complex.vfx\"\n F_SELF_ILLUM = 1\n F_RENDER_BACKFACES = 1\n"
				" g_vColorTint = [1.0, 1.0, 1.0]\n g_flModelTintAmount = 0.0\n g_flOpacityScale = 1.0\n"
				" g_flSelfIllumBrightness = 2.0\n g_flSelfIllumScale = 1.0\n g_vSelfIllumTint = [1.0, 1.0, 1.0]\n g_flSelfIllumAlbedoFactor = 1.0\n"
				" g_vSelfIllumScrollSpeed = [0.06, 0.09]\n g_vTexCoordScale = [0.6, 0.17]\n g_vTexCoordOffset = [0.0, 0.79]\n g_vTexCoordScrollSpeed = [0.08, 0.0]\n"
				AMP_COMPLEX_TAIL AMP_TEX( "g_tColor", AMP_SPECTRUM ) AMP_TEX( "g_tSelfIllumMask", AMP_PLASMA ) "}\n" },
			// circuito esticado na vertical: o self-illum desce rapido = chuva digital
			{ "anim matrix", "{\n shader = \"csgo_complex.vfx\"\n F_SELF_ILLUM = 1\n F_RENDER_BACKFACES = 1\n"
				" g_vColorTint = [0.02, 0.2, 0.05]\n g_flModelTintAmount = 0.0\n g_flOpacityScale = 1.0\n"
				" g_flSelfIllumBrightness = 4.0\n g_flSelfIllumScale = 1.0\n g_vSelfIllumTint = [0.3, 1.0, 0.35]\n g_flSelfIllumAlbedoFactor = 0.0\n"
				" g_vSelfIllumScrollSpeed = [0.0, -0.5]\n g_vTexCoordScale = [5.0, 0.6]\n g_vTexCoordScrollSpeed = [0.0, -0.05]\n"
				AMP_COMPLEX_TAIL AMP_TEX( "g_tColor", AMP_DIGI ) AMP_TEX( "g_tSelfIllumMask", AMP_DIGI ) "}\n" },
			// celulas azuis aditivas com borda (fresnel) e pulso de ruido
			{ "anim energy shield", "{\n " AMP_EFFECTS_HEAD( "1", "[0.3, 0.7, 1.0, 1.0]", "6.0", "1.0" )
				" g_flFresnelExponent = 1.5\n g_flFresnelFalloff = 2.0\n g_flFresnelMin = 1.0\n g_flFresnelMax = 0.35\n"
				" g_vTexCoordScrollSpeed = [0.02, 0.05]\n g_vMask1Scale = [1.0, 1.0]\n g_vMask1PanSpeed = [0.06, 0.1]\n"
				" g_vMask2Scale = [0.8, 0.8]\n g_vMask2PanSpeed = [-0.05, 0.04]\n"
				AMP_TEX( "g_tColor", AMP_CELL ) AMP_TEX( "g_tMask1", AMP_GAUSS ) AMP_TEX( "g_tMask2", AMP_CL1 ) AMP_TEX( "g_tMask3", AMP_MASK2 ) "}\n" },
			// fumaca translucida (nao aditiva) subindo
			{ "anim smoke", "{\n " AMP_EFFECTS_HEAD( "0", "[0.7, 0.7, 0.75, 1.0]", "1.5", "0.8" ) " F_RENDER_BACKFACES = 1\n" AMP_FLAT_FRESNEL
				" g_vTexCoordScrollSpeed = [0.02, -0.06]\n g_vMask1Scale = [0.8, 0.8]\n g_vMask1PanSpeed = [0.03, -0.08]\n"
				" g_vMask2Scale = [1.3, 1.3]\n g_vMask2PanSpeed = [-0.04, -0.05]\n"
				AMP_TEX( "g_tColor", AMP_CL1 ) AMP_TEX( "g_tMask1", AMP_CL2 ) AMP_TEX( "g_tMask2", AMP_GAUSS ) AMP_TEX( "g_tMask3", AMP_MASK2 ) "}\n" },
			// sequencia de quadros (pasta): os 96 quadros do prism vortex que a DLL ja embute
			{ "anim prism flow", "{\n shader = \"csgo_unlitgeneric.vfx\"\n amphs_fps = 24.0\n"
				" amphs_sequence = \"materials/chams/prism_vortex\"\n amphs_sequence_param = \"g_tColor\"\n"
				" F_RENDER_BACKFACES = 0\n F_PAINT_VERTEX_COLORS = 1\n F_TRANSLUCENT = 1\n F_BLEND_MODE = 1\n"
				" g_vColorTint = [1.0, 1.0, 1.0, 1.0]\n" AMP_TEX( "g_tColor", AMP_WHITE ) AMP_TEX( "g_tNormal", AMP_NORMAL ) "}\n" },

			// ── lote 2 (10-07): mesmas receitas acima, texturas/cores/movimento novos ──
			// holograma: linhas de varredura descendo + ruido piscando, borda acesa
			{ "anim hologram", "{\n " AMP_EFFECTS_HEAD( "1", "[0.25, 0.85, 1.0, 1.0]", "7.0", "0.9" ) AMP_RIM_FRESNEL
				" g_vTexCoordScrollSpeed = [0.0, -0.18]\n g_vMask1Scale = [1.0, 1.0]\n g_vMask1PanSpeed = [0.0, 0.9]\n"
				" g_vMask2Scale = [0.6, 0.6]\n g_vMask2PanSpeed = [0.05, -0.12]\n"
				AMP_TEX( "g_tColor", AMP_SCAN ) AMP_TEX( "g_tMask1", AMP_GAUSS ) AMP_TEX( "g_tMask2", AMP_CL1 ) AMP_TEX( "g_tMask3", AMP_MASK2 ) "}\n" },
			// aurora: faixas de luz verde/ciano ondulando sobre perola escura
			{ "anim aurora", "{\n shader = \"csgo_complex.vfx\"\n F_SELF_ILLUM = 1\n F_RENDER_BACKFACES = 1\n"
				" g_vColorTint = [0.1, 0.18, 0.35]\n g_flModelTintAmount = 0.0\n g_flOpacityScale = 1.0\n"
				" g_flSelfIllumBrightness = 5.0\n g_flSelfIllumScale = 1.0\n g_vSelfIllumTint = [0.25, 1.0, 0.65]\n g_flSelfIllumAlbedoFactor = 0.0\n"
				" g_vSelfIllumScrollSpeed = [0.06, 0.0]\n g_vTexCoordScale = [1.0, 1.5]\n g_vTexCoordScrollSpeed = [0.0, 0.03]\n"
				AMP_COMPLEX_TAIL AMP_TEX( "g_tColor", AMP_PEARL ) AMP_TEX( "g_tSelfIllumMask", AMP_BEAMS ) "}\n" },
			// inferno: textura de fogo subindo + nuvem incandescente por cima
			{ "anim inferno", "{\n shader = \"csgo_complex.vfx\"\n F_SELF_ILLUM = 1\n F_RENDER_BACKFACES = 1\n"
				" g_vColorTint = [1.0, 0.55, 0.25]\n g_flModelTintAmount = 0.0\n g_flOpacityScale = 1.0\n"
				" g_flSelfIllumBrightness = 5.0\n g_flSelfIllumScale = 1.0\n g_vSelfIllumTint = [1.0, 0.42, 0.08]\n g_flSelfIllumAlbedoFactor = 1.0\n"
				" g_vSelfIllumScrollSpeed = [0.015, -0.22]\n g_vTexCoordScale = [1.5, 1.5]\n g_vTexCoordScrollSpeed = [0.0, -0.12]\n"
				AMP_COMPLEX_TAIL AMP_TEX( "g_tColor", AMP_FIRE ) AMP_TEX( "g_tSelfIllumMask", AMP_CL2 ) "}\n" },
			// redemoinho iridescente (paintkit holo) com brilho de nuvem correndo
			{ "anim iridescent swirl", "{\n shader = \"csgo_complex.vfx\"\n F_SELF_ILLUM = 1\n F_RENDER_BACKFACES = 1\n"
				" g_vColorTint = [1.0, 1.0, 1.0]\n g_flModelTintAmount = 0.0\n g_flOpacityScale = 1.0\n"
				" g_flSelfIllumBrightness = 2.5\n g_flSelfIllumScale = 1.0\n g_vSelfIllumTint = [1.0, 1.0, 1.0]\n g_flSelfIllumAlbedoFactor = 1.0\n"
				" g_vSelfIllumScrollSpeed = [0.04, -0.03]\n g_vTexCoordScale = [1.0, 1.0]\n g_vTexCoordScrollSpeed = [0.025, 0.015]\n"
				AMP_COMPLEX_TAIL AMP_TEX( "g_tColor", AMP_SWIRL ) AMP_TEX( "g_tSelfIllumMask", AMP_CL1 ) "}\n" },
			// escudo hexagonal: colmeia ciano aditiva + borda acesa + pulso de ruido
			{ "anim hex shield", "{\n " AMP_EFFECTS_HEAD( "1", "[0.35, 0.8, 1.0, 1.0]", "5.0", "0.9" ) AMP_RIM_FRESNEL
				" g_vTexCoordScrollSpeed = [0.0, 0.03]\n g_vMask1Scale = [0.8, 0.8]\n g_vMask1PanSpeed = [0.05, 0.12]\n"
				" g_vMask2Scale = [1.2, 1.2]\n g_vMask2PanSpeed = [-0.04, 0.06]\n"
				AMP_TEX( "g_tColor", AMP_HEX ) AMP_TEX( "g_tMask1", AMP_GAUSS ) AMP_TEX( "g_tMask2", AMP_CL2 ) AMP_TEX( "g_tMask3", AMP_MASK2 ) "}\n" },
			// tempestade: arcos violeta correndo pelo corpo (alpha so no raio)
			{ "anim thunder", "{\n " AMP_EFFECTS_HEAD( "1", "[0.6, 0.45, 1.0, 1.0]", "12.0", "1.0" ) AMP_RIM_FRESNEL
				" g_vTexCoordScrollSpeed = [0.08, -0.3]\n g_vMask1Scale = [1.0, 1.0]\n g_vMask1PanSpeed = [0.5, 0.3]\n"
				" g_vMask2Scale = [0.7, 0.7]\n g_vMask2PanSpeed = [-0.35, 0.25]\n"
				AMP_TEX( "g_tColor", AMP_ARCS ) AMP_TEX( "g_tMask1", AMP_GAUSS ) AMP_TEX( "g_tMask2", AMP_CL1 ) AMP_TEX( "g_tMask3", AMP_MASK2 ) "}\n" },
			// toxico: celulas verdes borbulhando, aditivo
			{ "anim toxic", "{\n " AMP_EFFECTS_HEAD( "1", "[0.45, 1.0, 0.2, 1.0]", "7.0", "1.0" ) AMP_FLAT_FRESNEL
				" g_vTexCoordScrollSpeed = [0.0, -0.06]\n g_vMask1Scale = [1.2, 1.2]\n g_vMask1PanSpeed = [0.03, -0.14]\n"
				" g_vMask2Scale = [0.8, 0.8]\n g_vMask2PanSpeed = [-0.02, -0.09]\n"
				AMP_TEX( "g_tColor", AMP_CELLP ) AMP_TEX( "g_tMask1", AMP_PLASMA ) AMP_TEX( "g_tMask2", AMP_CL2 ) AMP_TEX( "g_tMask3", AMP_MASK2 ) "}\n" },
			// fantasma: fumaca palida translucida (nao aditiva) com borda
			{ "anim ghost", "{\n " AMP_EFFECTS_HEAD( "0", "[0.75, 0.85, 1.0, 1.0]", "1.6", "0.55" ) " F_RENDER_BACKFACES = 1\n" AMP_RIM_FRESNEL
				" g_vTexCoordScrollSpeed = [0.01, -0.04]\n g_vMask1Scale = [0.9, 0.9]\n g_vMask1PanSpeed = [0.02, -0.06]\n"
				" g_vMask2Scale = [1.4, 1.4]\n g_vMask2PanSpeed = [-0.03, -0.04]\n"
				AMP_TEX( "g_tColor", AMP_SMOKE ) AMP_TEX( "g_tMask1", AMP_CL1 ) AMP_TEX( "g_tMask2", AMP_GAUSS ) AMP_TEX( "g_tMask3", AMP_MASK2 ) "}\n" },
			// synthwave: perola rosa/ciano + linhas de varredura magenta descendo
			{ "anim synthwave", "{\n shader = \"csgo_complex.vfx\"\n F_SELF_ILLUM = 1\n F_RENDER_BACKFACES = 1\n"
				" g_vColorTint = [0.8, 0.35, 1.0]\n g_flModelTintAmount = 0.0\n g_flOpacityScale = 1.0\n"
				" g_flSelfIllumBrightness = 3.5\n g_flSelfIllumScale = 1.0\n g_vSelfIllumTint = [1.0, 0.25, 0.85]\n g_flSelfIllumAlbedoFactor = 0.0\n"
				" g_vSelfIllumScrollSpeed = [0.0, -0.08]\n g_vTexCoordScale = [1.0, 1.0]\n g_vTexCoordScrollSpeed = [0.0, 0.04]\n"
				AMP_COMPLEX_TAIL AMP_TEX( "g_tColor", AMP_PEARL ) AMP_TEX( "g_tSelfIllumMask", AMP_SCAN ) "}\n" },
			// confete: quadradinhos coloridos (opaco: o alpha da textura tem buracos)
			{ "anim glitter", "{\n shader = \"csgo_unlitgeneric.vfx\"\n F_TRANSLUCENT = 0\n F_BLEND_MODE = 0\n"
				" g_vColorTint = [1.0, 1.0, 1.0, 1.0]\n g_vTexCoordScale = [2.0, 2.0]\n g_vTexCoordOffset = [0.0, 0.0]\n"
				" g_vTexCoordScrollSpeed = [0.05, 0.035]\n" AMP_TEX( "g_tColor", AMP_GLITTER ) "}\n" },

			// ── holo / foil / glitter REAIS (csgo_weapon_sticker): a cor muda com o angulo ──
			{ "holo prism", "{\n" AMP_STICKER_HEAD( "1", "0", "0", "[1.0, 1.0, 1.0, 0.0]", "1.5" )
				AMP_TEX( "g_tHoloSpectrumSticker0", AMP_HOLO_SPECTRUM ) "}\n" },
			{ "holo chrome", "{\n" AMP_STICKER_HEAD( "1", "1", "0", "[1.0, 1.0, 1.0, 0.0]", "1.2" )
				AMP_TEX( "g_tHoloSpectrumSticker0", AMP_HOLO_COIN ) "}\n" },
			{ "holo glitter", "{\n" AMP_STICKER_HEAD( "1", "0", "1", "[1.0, 1.0, 1.0, 0.0]", "1.5" ) " g_flGlitterScaleSticker0 = 2.0\n"
				AMP_TEX( "g_tHoloSpectrumSticker0", AMP_HOLO_SHA ) "}\n" },
			{ "foil chrome", "{\n" AMP_STICKER_HEAD( "0", "1", "0", "[0.85, 0.87, 0.9, 0.0]", "1.0" )
				AMP_TEX( "g_tHoloSpectrumSticker0", AMP_HOLO_SPECTRUM ) "}\n" },
			{ "foil gold", "{\n" AMP_STICKER_HEAD( "0", "1", "0", "[1.0, 0.76, 0.33, 0.0]", "1.0" )
				AMP_TEX( "g_tHoloSpectrumSticker0", AMP_HOLO_SPECTRUM ) "}\n" },
			{ "glitter pink", "{\n" AMP_STICKER_HEAD( "0", "0", "1", "[1.0, 0.45, 0.8, 0.0]", "1.0" ) " g_flGlitterScaleSticker0 = 2.0\n"
				AMP_TEX( "g_tHoloSpectrumSticker0", AMP_HOLO_SPECTRUM ) "}\n" },
		};

		// Gemeo atras da parede dos presets csgo_weapon_sticker (o shader nao tem
		// F_DISABLE_Z_BUFFERING): csgo_complex com o espectro como cor + brilho
		// proprio, entao a silhueta continua holo/foil atraves da parede.
		constexpr const char* k_sticker_occluded_base =
			"{\n shader = \"csgo_complex.vfx\"\n F_SELF_ILLUM = 1\n F_RENDER_BACKFACES = 1\n"
			" g_vColorTint = [1.0, 1.0, 1.0]\n g_flModelTintAmount = 0.0\n g_flOpacityScale = 1.0\n"
			" g_flSelfIllumBrightness = 1.5\n g_flSelfIllumScale = 1.0\n g_vSelfIllumTint = [1.0, 1.0, 1.0]\n g_flSelfIllumAlbedoFactor = 1.0\n"
			" g_vSelfIllumScrollSpeed = [0.0, 0.0]\n g_vTexCoordScale = [1.0, 1.0]\n g_vTexCoordScrollSpeed = [0.04, 0.0]\n"
			AMP_COMPLEX_TAIL AMP_TEX( "g_tColor", AMP_HOLO_SPECTRUM ) AMP_TEX( "g_tSelfIllumMask", AMP_STICKER_WHITE ) "}\n";

		// ── base por shader (troca de shader no editor) ───────────────────────
		// Cada uma e a mesma receita de um material embutido que ja renderiza
		// em chams (flat, weed, iridescent, outlines, matte, bloom, wireframe),
		// com valores neutros. Na mesma ordem de k_shaders.
		constexpr const char* k_shader_bases[ ]{
			// csgo_unlitgeneric
			"{\n shader = \"csgo_unlitgeneric.vfx\"\n F_RENDER_BACKFACES = 0\n F_PAINT_VERTEX_COLORS = 1\n F_TRANSLUCENT = 1\n F_BLEND_MODE = 1\n"
			" g_vColorTint = [1.0, 1.0, 1.0, 1.0]\n g_vTexCoordScale = [1.0, 1.0]\n g_vTexCoordScrollSpeed = [0.0, 0.0]\n"
			AMP_TEX( "g_tColor", AMP_WHITE ) AMP_TEX( "g_tNormal", AMP_NORMAL ) "}\n",
			// csgo_complex
			"{\n shader = \"csgo_complex.vfx\"\n F_SELF_ILLUM = 1\n F_RENDER_BACKFACES = 1\n"
			" g_vColorTint = [1.0, 1.0, 1.0]\n g_flModelTintAmount = 0.0\n g_flOpacityScale = 1.0\n"
			" g_flSelfIllumBrightness = 1.0\n g_flSelfIllumScale = 1.0\n g_vSelfIllumTint = [1.0, 1.0, 1.0]\n g_flSelfIllumAlbedoFactor = 1.0\n"
			" g_vSelfIllumScrollSpeed = [0.0, 0.0]\n g_vTexCoordScale = [1.0, 1.0]\n g_vTexCoordScrollSpeed = [0.0, 0.0]\n"
			AMP_COMPLEX_TAIL AMP_TEX( "g_tColor", AMP_WHITE ) AMP_TEX( "g_tSelfIllumMask", AMP_WHITE ) "}\n",
			// csgo_character
			"{\n shader = \"csgo_character.vfx\"\n F_IRIDESCENCE = 1\n F_CLOTH_SHADING = 1\n F_RENDER_BACKFACES = 1\n F_DISABLE_Z_PREPASS = 1\n"
			" g_vColorTint = [1.0, 1.0, 1.0]\n g_flModelTintAmount = 1.0\n g_flOpacityScale = 1.0\n"
			" g_vTexCoordScale = [1.0, 1.0]\n g_vTexCoordScrollSpeed = [0.0, 0.0]\n"
			" g_flIridescentStrength = 1.5\n g_flIridescentFresnelStrength = 4.0\n g_flIridescentHueShift = 0.5\n"
			" g_flSheenScale = 2.0\n g_flSheenTintColor = [1.0, 1.0, 1.0]\n"
			" g_fContrast = 0.35\n g_fBrightness = 1.25\n g_fSaturation = 1.2\n g_flAmbientOcclusionMasking = 0.0\n g_bFogEnabled = 0\n"
			AMP_TEX( "g_tColor", AMP_WHITE ) AMP_TEX( "g_tNormal", AMP_NORMAL ) AMP_TEX( "g_tMetalness", AMP_MASK2 )
			AMP_TEX( "g_tAmbientOcclusion", AMP_MASK ) AMP_TEX( "g_tIridescentThickness_Mask", AMP_WHITE ) "}\n",
			// csgo_effects
			"{\n " AMP_EFFECTS_HEAD( "0", "[1.0, 1.0, 1.0, 1.0]", "1.0", "1.0" ) AMP_FLAT_FRESNEL
			" g_vTexCoordScrollSpeed = [0.0, 0.0]\n g_vMask1Scale = [1.0, 1.0]\n g_vMask1PanSpeed = [0.0, 0.0]\n"
			" g_vMask2Scale = [1.0, 1.0]\n g_vMask2PanSpeed = [0.0, 0.0]\n"
			AMP_TEX( "g_tColor", AMP_WHITE ) AMP_TEX( "g_tMask1", AMP_MASK ) AMP_TEX( "g_tMask2", AMP_MASK ) AMP_TEX( "g_tMask3", AMP_MASK2 ) "}\n",
			// generic
			"{\n shader = \"generic.vfx\"\n g_vColorTint = [1.0, 1.0, 1.0, 1.0]\n"
			AMP_TEX( "g_tColor", AMP_WHITE ) AMP_TEX( "g_tNormal", AMP_NORMAL ) "}\n",
			// solidcolor
			"{\n shader = \"solidcolor.vfx\"\n F_DISABLE_Z_WRITE = 0\n g_vColorTint = [1.0, 1.0, 1.0]\n}\n",
			// tools_wireframe
			"{\n shader = \"tools_wireframe.vfx\"\n F_WIREFRAME = 1\n F_TRANSLUCENT = 1\n F_ALPHA_TEST = 0\n F_NO_ZTEST = 0\n F_NO_CULLING = 0\n"
			" g_DepthBiasAmount = 0.0\n g_LineThickness = 1.0\n g_OverrideColorFactor = 1.0\n g_vOverrideColor = [1.0, 1.0, 1.0, 1.0]\n}\n",
			// csgo_weapon_sticker: holografico liso no corpo todo
			"{\n" AMP_STICKER_HEAD( "1", "0", "0", "[1.0, 1.0, 1.0, 0.0]", "1.5" ) AMP_TEX( "g_tHoloSpectrumSticker0", AMP_HOLO_SPECTRUM ) "}\n",
		};
		static_assert( std::size( k_shader_bases ) == std::size( k_shaders ) );

		constexpr std::size_t k_max_file_bytes = 256 * 1024;
		constexpr std::size_t k_max_files = 256;

		std::mutex g_mutex;
		std::vector<preset> g_presets;
		std::array<std::string, k_slots> g_slot_names;
		std::array<std::string, k_slots> g_last_emit;
		std::array<std::atomic<std::uint32_t>, k_slots> g_revision{};
		std::atomic<std::uint32_t> g_revision_counter{ 0 };
		std::wstring g_dir;
		bool g_loaded{};
		bool g_pack_checked{};

		void log( const std::string& text )
		{
#ifndef AMPHS_PREVIEW
			logging::console::print_raw( text.c_str( ) );
#else
			(void) text;
#endif
		}

		std::string narrow( std::wstring_view w )
		{
			if ( w.empty( ) )
				return {};
			const auto n = WideCharToMultiByte( CP_UTF8, 0, w.data( ), static_cast< int >( w.size( ) ), nullptr, 0, nullptr, nullptr );
			if ( n <= 0 )
				return {};
			std::string s( static_cast< std::size_t >( n ), '\0' );
			WideCharToMultiByte( CP_UTF8, 0, w.data( ), static_cast< int >( w.size( ) ), s.data( ), n, nullptr, nullptr );
			return s;
		}

		std::wstring widen( std::string_view s )
		{
			if ( s.empty( ) )
				return {};
			const auto n = MultiByteToWideChar( CP_UTF8, 0, s.data( ), static_cast< int >( s.size( ) ), nullptr, 0 );
			if ( n <= 0 )
				return {};
			std::wstring w( static_cast< std::size_t >( n ), L'\0' );
			MultiByteToWideChar( CP_UTF8, 0, s.data( ), static_cast< int >( s.size( ) ), w.data( ), n );
			return w;
		}

		std::string_view trim( std::string_view s )
		{
			while ( !s.empty( ) && ( s.front( ) == ' ' || s.front( ) == '\t' || s.front( ) == '\r' || s.front( ) == '\n' ) )
				s.remove_prefix( 1 );
			while ( !s.empty( ) && ( s.back( ) == ' ' || s.back( ) == '\t' || s.back( ) == '\r' || s.back( ) == '\n' || s.back( ) == ';' || s.back( ) == ',' ) )
				s.remove_suffix( 1 );
			return s;
		}

		bool starts_with( std::string_view s, std::string_view p )
		{
			return s.size( ) >= p.size( ) && s.substr( 0, p.size( ) ) == p;
		}

		bool valid_key( std::string_view k )
		{
			if ( k.empty( ) || k.size( ) > 64 )
				return false;
			for ( const auto c : k )
			{
				if ( !( ( c >= 'a' && c <= 'z' ) || ( c >= 'A' && c <= 'Z' ) || ( c >= '0' && c <= '9' ) || c == '_' ) )
					return false;
			}
			return true;
		}

		// caminho de recurso: so o que o engine aceitaria e nada que feche aspas
		bool sanitize_resource( std::string& path )
		{
			std::string out{};
			for ( const auto c : path )
			{
				if ( c == '\\' )
				{
					out.push_back( '/' );
					continue;
				}
				if ( !( ( c >= 'a' && c <= 'z' ) || ( c >= 'A' && c <= 'Z' ) || ( c >= '0' && c <= '9' ) || c == '_' || c == '/' || c == '.' || c == '-' ) )
					return false;
				out.push_back( c );
			}
			if ( out.size( ) > 2 && out.ends_with( "_c" ) )
				out.resize( out.size( ) - 2 );
			if ( out.empty( ) || out.size( ) > 240 || out.find( ".." ) != std::string::npos )
				return false;
			path = std::move( out );
			return true;
		}

		bool sanitize_folder( std::string& path )
		{
			std::string out{};
			for ( const auto c : path )
			{
				const auto ch = c == '\\' ? '/' : c;
				if ( !( ( ch >= 'a' && ch <= 'z' ) || ( ch >= 'A' && ch <= 'Z' ) || ( ch >= '0' && ch <= '9' ) || ch == '_' || ch == '/' || ch == '.' || ch == '-' ) )
					return false;
				out.push_back( ch );
			}
			while ( !out.empty( ) && out.back( ) == '/' )
				out.pop_back( );
			if ( out.empty( ) || out.size( ) > 200 || out.find( ".." ) != std::string::npos || out.front( ) == '/' )
				return false;
			path = std::move( out );
			return true;
		}

		bool parse_float( std::string_view s, float& out )
		{
			s = trim( s );
			if ( s.empty( ) || s.size( ) > 48 )
				return false;
			if ( s == "true" ) { out = 1.0f; return true; }
			if ( s == "false" ) { out = 0.0f; return true; }
			char buf[ 64 ]{};
			std::memcpy( buf, s.data( ), s.size( ) );
			char* end{};
			const auto v = std::strtof( buf, &end );
			if ( end == buf )
				return false;
			while ( *end == ' ' || *end == '\t' || *end == 'f' )
				++end;
			if ( *end != '\0' || !std::isfinite( v ) )
				return false;
			out = v;
			return true;
		}

		std::string fmt_float( float v )
		{
			if ( !std::isfinite( v ) )
				v = 0.0f;
			auto s = std::format( "{:.6f}", v );
			while ( s.size( ) > 1 && s.back( ) == '0' && s[ s.size( ) - 2 ] != '.' )
				s.pop_back( );
			return s;
		}

		bool shader_allowed( std::string_view shader )
		{
			for ( const auto* s : k_shaders )
			{
				if ( shader == s )
					return true;
			}
			return false;
		}

		bool is_color_name( std::string_view n )
		{
			return n.find( "Color" ) != std::string_view::npos || n.find( "Tint" ) != std::string_view::npos;
		}

		bool valid_preset_name( std::string_view n )
		{
			if ( n.empty( ) || n.size( ) > 48 || n == "slots" )
				return false;
			for ( const auto c : n )
			{
				if ( !( ( c >= 'a' && c <= 'z' ) || ( c >= 'A' && c <= 'Z' ) || ( c >= '0' && c <= '9' ) || c == '_' || c == '-' || c == ' ' || c == '.' ) )
					return false;
			}
			return n.front( ) != ' ' && n.front( ) != '.' && n.back( ) != ' ' && n.back( ) != '.';
		}

		std::uint32_t fnv( std::string_view s )
		{
			std::uint32_t h = 0x811c9dc5u;
			for ( const auto c : s )
			{
				h ^= static_cast< std::uint8_t >( c );
				h *= 0x01000193u;
			}
			return h;
		}

		const std::wstring& dir_locked( )
		{
			if ( g_dir.empty( ) )
			{
				wchar_t buf[ MAX_PATH ]{};
				const auto n = GetEnvironmentVariableW( L"APPDATA", buf, MAX_PATH );
				std::wstring base = ( n > 0 && n < MAX_PATH ) ? std::wstring{ buf } : std::wstring{ L"." };
				base += L"\\amphs.club";
				CreateDirectoryW( base.c_str( ), nullptr );
				base += L"\\materials";
				CreateDirectoryW( base.c_str( ), nullptr );
				g_dir = base;
			}
			return g_dir;
		}

		std::wstring file_path_locked( std::string_view name )
		{
			return dir_locked( ) + L"\\" + widen( name ) + L".kv3";
		}

		bool read_file( const std::wstring& path, std::string& out )
		{
			std::error_code ec{};
			const auto size = std::filesystem::file_size( path, ec );
			if ( ec || size > k_max_file_bytes )
				return false;
			std::ifstream f( path, std::ios::binary );
			if ( !f )
				return false;
			out.assign( static_cast< std::size_t >( size ), '\0' );
			if ( size )
				f.read( out.data( ), static_cast< std::streamsize >( size ) );
			return !f.fail( ) || f.eof( );
		}

		bool write_file( const std::wstring& path, const std::string& text )
		{
			std::ofstream f( path, std::ios::binary | std::ios::trunc );
			if ( !f )
				return false;
			f.write( text.data( ), static_cast< std::streamsize >( text.size( ) ) );
			f.close( );
			return !f.fail( );
		}

		void load_slots_locked( )
		{
			for ( auto& s : g_slot_names )
				s.clear( );
			std::string text{};
			if ( !read_file( dir_locked( ) + L"\\slots.txt", text ) )
				return;
			std::size_t pos{};
			while ( pos < text.size( ) )
			{
				auto end = text.find( '\n', pos );
				if ( end == std::string::npos )
					end = text.size( );
				const auto line = trim( std::string_view{ text }.substr( pos, end - pos ) );
				pos = end + 1;
				const auto sp = line.find( ' ' );
				if ( sp == std::string_view::npos )
					continue;
				char buf[ 8 ]{};
				const auto num = line.substr( 0, std::min<std::size_t>( sp, 7 ) );
				std::memcpy( buf, num.data( ), num.size( ) );
				char* e{};
				const auto slot = std::strtol( buf, &e, 10 );
				const auto name = trim( line.substr( sp + 1 ) );
				if ( e == buf || slot < 0 || slot >= static_cast< long >( k_slots ) || !valid_preset_name( name ) )
					continue;
				g_slot_names[ static_cast< std::size_t >( slot ) ] = std::string( name );
			}
		}

		void save_slots_locked( )
		{
			std::string text = "# slot name  (keeps saved configs pointing at the same preset; do not edit while the game runs)\n";
			for ( std::size_t i = 0; i < k_slots; ++i )
			{
				if ( !g_slot_names[ i ].empty( ) )
					text += std::format( "{} {}\n", i, g_slot_names[ i ] );
			}
			if ( !write_file( dir_locked( ) + L"\\slots.txt", text ) )
				log( "[mat presets] failed to write slots.txt" );
		}

		// Atualiza revisoes: slot cujo KV3 emitido mudou ganha revisao nova
		// (o engine recria); slot sem preset valido vai pra 0 (engine usa flat).
		void publish_locked( bool force_slot = false, int forced = -1 )
		{
			std::array<std::string, k_slots> now{};
			for ( const auto& p : g_presets )
			{
				if ( p.slot >= 0 && p.slot < static_cast< int >( k_slots ) && p.error.empty( ) )
					now[ static_cast< std::size_t >( p.slot ) ] = serialize( p );
			}
			for ( std::size_t s = 0; s < k_slots; ++s )
			{
				const auto changed = now[ s ] != g_last_emit[ s ] || ( force_slot && forced == static_cast< int >( s ) );
				if ( !changed )
					continue;
				g_last_emit[ s ] = now[ s ];
				g_revision[ s ].store( now[ s ].empty( ) ? 0u : g_revision_counter.fetch_add( 1 ) + 1u, std::memory_order_release );
			}
		}

		// Escreve os presets do pack que ainda nao existem. `force` = botao
		// "restore animated pack" (ignora o marcador, nunca sobrescreve arquivo).
		int seed_pack_locked( bool force, bool overwrite = false, std::string_view only = {} )
		{
			const auto& dir = dir_locked( );
			const auto marker = dir + L"\\.pack_v1";
			if ( !force && GetFileAttributesW( marker.c_str( ) ) != INVALID_FILE_ATTRIBUTES )
				return 0;
			int written{};
			for ( const auto& e : k_pack )
			{
				if ( !only.empty( ) && only != e.name )
					continue;
				const auto path = dir + L"\\" + widen( e.name ) + L".kv3";
				if ( !overwrite && GetFileAttributesW( path.c_str( ) ) != INVALID_FILE_ATTRIBUTES )
					continue;
				preset p{};
				if ( !parse( e.body, p ) )
				{
					log( std::format( "[mat presets] pack '{}' invalid: {}", e.name, p.error ) );
					continue;
				}
				p.name = e.name;
				if ( write_file( path, serialize( p ) ) )
					++written;
			}
			write_file( marker, "amphs.club animated material pack v1. The anim * presets are rewritten from the DLL every session; edits are saved as copies.\n" );
			log( std::format( "[mat presets] animated pack: {} preset(s) written", written ) );
			return written;
		}

		// Volta o arquivo do original do pack (o scan seguinte recarrega e
		// republica o slot com a versao da DLL).
		void restore_original_locked( std::string_view name )
		{
			seed_pack_locked( true, true, name );
		}

		void scan_locked( )
		{
			if ( !g_pack_checked )
			{
				// originais do pack sao somente leitura: a cada sessao voltam a
				// ser exatamente o que esta na DLL (edicao vira copia no save)
				g_pack_checked = true;
				seed_pack_locked( true, true );
			}
			const auto& dir = dir_locked( );
			load_slots_locked( );

			std::vector<preset> found{};
			std::error_code ec{};
			std::filesystem::directory_iterator it( dir, ec );
			const std::filesystem::directory_iterator end{};
			while ( !ec && it != end && found.size( ) < k_max_files )
			{
				const auto& entry = *it;
				std::error_code fec{};
				if ( entry.is_regular_file( fec ) && !fec )
				{
					auto ext = entry.path( ).extension( ).wstring( );
					for ( auto& c : ext )
						c = static_cast< wchar_t >( towlower( c ) );
					if ( ext == L".kv3" )
					{
						preset p{};
						p.name = narrow( entry.path( ).stem( ).wstring( ) );
						std::string text{};
						if ( !valid_preset_name( p.name ) )
						{
							p.error = "bad file name (use letters, digits, space, _ - .)";
						}
						else if ( !read_file( entry.path( ).wstring( ), text ) )
						{
							p.error = "could not read file (max 256 KB)";
						}
						else
						{
							parse( text, p );
						}
						if ( !p.name.empty( ) )
							found.push_back( std::move( p ) );
					}
				}
				it.increment( ec );
			}

			std::sort( found.begin( ), found.end( ), [ ]( const preset& a, const preset& b )
				{
					return _stricmp( a.name.c_str( ), b.name.c_str( ) ) < 0;
				} );

			// slot fixo por nome
			auto table_changed = false;
			for ( auto& p : found )
			{
				for ( std::size_t s = 0; s < k_slots; ++s )
				{
					if ( g_slot_names[ s ] == p.name )
					{
						p.slot = static_cast< int >( s );
						break;
					}
				}
			}
			for ( auto& p : found )
			{
				if ( p.slot >= 0 || !valid_preset_name( p.name ) )
					continue;
				auto assign = [ & ]( ) -> bool
					{
						const auto start = fnv( p.name ) % k_slots;
						for ( std::size_t i = 0; i < k_slots; ++i )
						{
							const auto s = ( start + i ) % k_slots;
							if ( g_slot_names[ s ].empty( ) )
							{
								g_slot_names[ s ] = p.name;
								p.slot = static_cast< int >( s );
								return true;
							}
						}
						return false;
					};
				if ( !assign( ) )
				{
					// tabela cheia: libera slots de presets que sumiram do disco
					for ( auto& s : g_slot_names )
					{
						const auto alive = std::any_of( found.begin( ), found.end( ), [ & ]( const preset& q ) { return q.name == s; } );
						if ( !alive )
							s.clear( );
					}
					if ( !assign( ) )
					{
						p.error = "no free slot (64 presets max)";
						continue;
					}
				}
				table_changed = true;
			}
			if ( table_changed )
				save_slots_locked( );

			g_presets = std::move( found );
			publish_locked( );

			int invalid{};
			for ( const auto& p : g_presets )
			{
				if ( !p.error.empty( ) )
				{
					++invalid;
					log( std::format( "[mat presets] '{}' invalid: {} -> flat fallback", p.name, p.error ) );
				}
				else if ( p.skipped_lines )
				{
					log( std::format( "[mat presets] '{}' slot {}: {} unreadable line(s) ignored", p.name, p.slot, p.skipped_lines ) );
				}
			}
			log( std::format( "[mat presets] scanned {}: {} preset(s), {} invalid", narrow( dir ), g_presets.size( ), invalid ) );
		}

		preset* find_locked( std::string_view name )
		{
			for ( auto& p : g_presets )
			{
				if ( p.name == name )
					return &p;
			}
			return nullptr;
		}

		void set_int( std::vector<param>& params, std::string_view name, int value )
		{
			for ( auto& p : params )
			{
				if ( p.name == name )
				{
					p.kind = param_kind::flag;
					p.comps = 1;
					p.v[ 0 ] = static_cast< float >( value );
					return;
				}
			}
			param p{};
			p.name = std::string( name );
			p.kind = param_kind::flag;
			p.v[ 0 ] = static_cast< float >( value );
			params.push_back( std::move( p ) );
		}

	} // namespace

	// ── parse / emit ────────────────────────────────────────────────────────

	void prepare_editor_fields( param& p )
	{
		auto m = 0.0f;
		const auto n = std::clamp( p.comps, 1, 4 );
		for ( int i = 0; i < n; ++i )
			m = std::max( m, std::abs( p.v[ i ] ) );
		constexpr float k_nice[ ]{ 1.0f, 2.0f, 5.0f, 10.0f, 20.0f, 50.0f, 100.0f, 250.0f, 500.0f, 1000.0f, 5000.0f };
		const auto want = std::max( 1.0f, m * 2.0f );
		p.range = want;
		for ( const auto r : k_nice )
		{
			if ( r >= want )
			{
				p.range = r;
				break;
			}
		}
		p.intensity = 1.0f;
		if ( p.kind == param_kind::vector && p.comps >= 3 && is_color_name( p.name ) )
			p.intensity = std::max( 1.0f, std::max( { p.v[ 0 ], p.v[ 1 ], p.v[ 2 ] } ) );
	}

	param make_param( std::string_view name )
	{
		param p{};
		p.name = std::string( name );
		if ( starts_with( name, "F_" ) )
		{
			p.kind = param_kind::flag;
			p.v[ 0 ] = 1.0f;
		}
		else if ( starts_with( name, "g_b" ) )
		{
			p.kind = param_kind::boolean;
			p.v[ 0 ] = 1.0f;
		}
		else if ( starts_with( name, "g_n" ) )
		{
			p.kind = param_kind::integer;
		}
		else if ( starts_with( name, "g_t" ) )
		{
			p.kind = param_kind::texture;
			p.text = "materials/dev/primary_white_color_tga_21186c76.vtex";
		}
		else if ( starts_with( name, "g_v" ) || is_color_name( name ) )
		{
			p.kind = param_kind::vector;
			if ( is_color_name( name ) )
			{
				p.comps = 4;
				p.v[ 0 ] = p.v[ 1 ] = p.v[ 2 ] = p.v[ 3 ] = 1.0f;
			}
			else
			{
				p.comps = 2;
				if ( name.find( "Scale" ) != std::string_view::npos )
					p.v[ 0 ] = p.v[ 1 ] = 1.0f;
			}
		}
		else
		{
			p.kind = param_kind::number;
			p.v[ 0 ] = 1.0f;
		}
		prepare_editor_fields( p );
		return p;
	}

	bool parse( std::string_view text, preset& out )
	{
		out.shader.clear( );
		out.params.clear( );
		out.error.clear( );
		out.skipped_lines = 0;
		out.anim = {};

		// tira comentarios (<!-- -->, //, #) fora de aspas
		std::string body{};
		body.reserve( text.size( ) );
		auto in_quote = false;
		for ( std::size_t i = 0; i < text.size( ); ++i )
		{
			const auto c = text[ i ];
			if ( !in_quote )
			{
				if ( text.substr( i, 4 ) == "<!--" )
				{
					const auto e = text.find( "-->", i + 4 );
					if ( e == std::string_view::npos )
						break;
					i = e + 2;
					continue;
				}
				if ( text.substr( i, 2 ) == "//" || c == '#' )
				{
					while ( i < text.size( ) && text[ i ] != '\n' )
						++i;
					body.push_back( '\n' );
					continue;
				}
			}
			if ( c == '"' )
				in_quote = !in_quote;
			if ( c == '\n' )
				in_quote = false;
			body.push_back( c );
		}

		const auto open = body.find( '{' );
		const auto close = body.rfind( '}' );
		if ( open == std::string::npos || close == std::string::npos || close < open )
		{
			out.error = "missing { } block";
			return false;
		}
		const auto inner = std::string_view{ body }.substr( open + 1, close - open - 1 );
		if ( inner.find( '{' ) != std::string_view::npos || inner.find( '}' ) != std::string_view::npos )
		{
			out.error = "nested blocks are not supported";
			return false;
		}

		std::size_t pos{};
		while ( pos <= inner.size( ) )
		{
			auto end = inner.find( '\n', pos );
			if ( end == std::string_view::npos )
				end = inner.size( );
			const auto line = trim( inner.substr( pos, end - pos ) );
			pos = end + 1;
			if ( line.empty( ) )
				continue;

			const auto eq = line.find( '=' );
			if ( eq == std::string_view::npos )
			{
				++out.skipped_lines;
				continue;
			}
			const auto key = trim( line.substr( 0, eq ) );
			auto val = trim( line.substr( eq + 1 ) );
			if ( !valid_key( key ) || val.empty( ) )
			{
				++out.skipped_lines;
				continue;
			}

			if ( starts_with( key, "amphs_" ) )
			{
				const auto quoted = val.size( ) >= 2 && val.front( ) == '"' && val.back( ) == '"';
				auto str = quoted ? std::string( val.substr( 1, val.size( ) - 2 ) ) : std::string{};
				float f{};
				const auto num = !quoted && parse_float( val, f );
				if ( key == "amphs_speed" && num )
					out.anim.speed = std::clamp( f, 0.0f, 20.0f );
				else if ( key == "amphs_direction" && num )
					out.anim.direction = std::clamp( f, -360.0f, 360.0f );
				else if ( key == "amphs_scale" && num )
					out.anim.scale = std::clamp( f, 0.05f, 32.0f );
				else if ( key == "amphs_fps" && num )
					out.anim.fps = std::clamp( f, 0.0f, 120.0f );
				else if ( key == "amphs_sequence" && quoted && ( str.empty( ) || sanitize_folder( str ) ) )
					out.anim.sequence = str;
				else if ( key == "amphs_sequence_param" && quoted && valid_key( str ) )
					out.anim.sequence_param = str;
				else
					++out.skipped_lines;
				continue;
			}

			if ( key == "shader" )
			{
				if ( val.size( ) >= 2 && val.front( ) == '"' && val.back( ) == '"' )
					out.shader = std::string( val.substr( 1, val.size( ) - 2 ) );
				else
					++out.skipped_lines;
				continue;
			}

			param p{};
			p.name = std::string( key );

			if ( starts_with( val, "resource:" ) )
				val = trim( val.substr( 9 ) );

			if ( val.front( ) == '"' )
			{
				// so textura aceita string
				if ( val.size( ) < 2 || val.back( ) != '"' || !( starts_with( key, "g_t" ) || line.find( "resource:" ) != std::string_view::npos ) )
				{
					++out.skipped_lines;
					continue;
				}
				p.kind = param_kind::texture;
				p.text = std::string( val.substr( 1, val.size( ) - 2 ) );
				if ( !sanitize_resource( p.text ) )
				{
					++out.skipped_lines;
					continue;
				}
			}
			else if ( val.front( ) == '[' )
			{
				const auto rb = val.find( ']' );
				if ( rb == std::string_view::npos )
				{
					++out.skipped_lines;
					continue;
				}
				auto list = val.substr( 1, rb - 1 );
				p.kind = param_kind::vector;
				p.comps = 0;
				auto ok = true;
				while ( !list.empty( ) && ok )
				{
					const auto comma = list.find( ',' );
					const auto item = list.substr( 0, comma );
					if ( p.comps >= 4 )
						break;
					float f{};
					ok = parse_float( item, f );
					if ( ok )
						p.v[ p.comps++ ] = f;
					if ( comma == std::string_view::npos )
						break;
					list.remove_prefix( comma + 1 );
				}
				if ( !ok || p.comps == 0 )
				{
					++out.skipped_lines;
					continue;
				}
			}
			else
			{
				float f{};
				if ( !parse_float( val, f ) )
				{
					++out.skipped_lines;
					continue;
				}
				p.v[ 0 ] = f;
				if ( starts_with( key, "F_" ) )
					p.kind = param_kind::flag;
				else if ( starts_with( key, "g_b" ) )
					p.kind = param_kind::boolean;
				else if ( starts_with( key, "g_n" ) )
					p.kind = param_kind::integer;
				else
					p.kind = param_kind::number;
			}

			prepare_editor_fields( p );

			auto replaced = false;
			for ( auto& q : out.params )
			{
				if ( q.name == p.name )
				{
					q = p;
					replaced = true;
					break;
				}
			}
			if ( !replaced )
			{
				if ( out.params.size( ) >= k_max_params )
				{
					++out.skipped_lines;
					continue;
				}
				out.params.push_back( std::move( p ) );
			}
		}

		if ( out.shader.empty( ) )
			out.error = "missing shader = \"...\"";
		else if ( !shader_allowed( out.shader ) )
			out.error = std::format( "shader '{}' is not in the allowed list", out.shader );

		return out.error.empty( );
	}

	namespace {

		void emit_params( std::string& s, const std::vector<param>& params )
		{
			for ( const auto& q : params )
			{
				if ( !valid_key( q.name ) )
					continue;
				switch ( q.kind )
				{
				case param_kind::flag:
				case param_kind::integer:
					s += std::format( "\t{} = {}\n", q.name, static_cast< long >( std::lround( std::isfinite( q.v[ 0 ] ) ? q.v[ 0 ] : 0.0f ) ) );
					break;
				case param_kind::boolean:
					s += std::format( "\t{} = {}\n", q.name, q.v[ 0 ] != 0.0f ? 1 : 0 );
					break;
				case param_kind::number:
					s += std::format( "\t{} = {}\n", q.name, fmt_float( q.v[ 0 ] ) );
					break;
				case param_kind::vector:
				{
					const auto n = std::clamp( q.comps, 1, 4 );
					s += std::format( "\t{} = [", q.name );
					for ( int i = 0; i < n; ++i )
					{
						if ( i )
							s += ", ";
						s += fmt_float( q.v[ i ] );
					}
					s += "]\n";
					break;
				}
				case param_kind::texture:
				{
					auto path = q.text;
					if ( sanitize_resource( path ) )
						s += std::format( "\t{} = resource:\"{}\"\n", q.name, path );
					break;
				}
				}
			}
		}

		bool is_motion_vector( const param& q )
		{
			return q.kind == param_kind::vector && q.comps >= 2
				&& ( q.name.find( "ScrollSpeed" ) != std::string::npos || q.name.find( "PanSpeed" ) != std::string::npos );
		}

		bool is_scale_vector( const param& q )
		{
			return q.kind == param_kind::vector && q.comps >= 2
				&& ( q.name == "g_vTexCoordScale" || q.name == "g_vDetailTexCoordScale"
					|| ( starts_with( q.name, "g_vMask" ) && q.name.ends_with( "Scale" ) ) );
		}

		// speed/direction/scale/fps -> parametros reais do shader. O GPU nao
		// relê KV depois de compilado, entao cada mudanca vira material novo
		// (so no apply/save/slider do editor, nunca por frame).
		void apply_animation( const preset& p, std::vector<param>& params )
		{
			const auto& a = p.anim;
			const auto rad = a.direction * 0.017453292f;
			const auto c = std::cos( rad ), sn = std::sin( rad );
			auto has_scale = false;
			for ( auto& q : params )
			{
				if ( is_motion_vector( q ) )
				{
					const auto x = q.v[ 0 ], y = q.v[ 1 ];
					q.v[ 0 ] = ( x * c - y * sn ) * a.speed;
					q.v[ 1 ] = ( x * sn + y * c ) * a.speed;
				}
				else if ( is_scale_vector( q ) )
				{
					q.v[ 0 ] *= a.scale;
					q.v[ 1 ] *= a.scale;
					has_scale |= q.name == "g_vTexCoordScale";
				}
				else if ( q.name == "g_flAnimationTimePerFrame" )
				{
					const auto base = a.fps > 0.0f ? 1.0f / a.fps : q.v[ 0 ];
					q.v[ 0 ] = a.speed > 0.001f ? base / a.speed : 100000.0f;
				}
			}
			if ( a.scale != 1.0f && !has_scale
				&& ( p.shader == "csgo_complex.vfx" || p.shader == "csgo_unlitgeneric.vfx" || p.shader == "csgo_character.vfx" ) )
			{
				param q{};
				q.name = "g_vTexCoordScale";
				q.kind = param_kind::vector;
				q.comps = 2;
				q.v[ 0 ] = q.v[ 1 ] = a.scale;
				params.push_back( std::move( q ) );
			}
		}

	} // namespace

	std::string emit( const preset& p, bool occluded, std::string_view texture_override )
	{
		if ( occluded && p.shader == k_sticker_shader )
		{
			preset f{};
			if ( parse( k_sticker_occluded_base, f ) )
			{
				bool holo{ true };
				std::string spectrum{};
				const float* tint{};
				for ( const auto& q : p.params )
				{
					if ( q.name == "g_bHolographicSticker0" ) holo = q.v[ 0 ] != 0.0f;
					else if ( q.name == "g_tHoloSpectrumSticker0" ) spectrum = q.text;
					else if ( q.name == "g_vColorTintSticker0" ) tint = q.v;
				}
				for ( auto& q : f.params )
				{
					// foil/glitter sem holo: metal liso na cor do adesivo
					if ( q.name == "g_tColor" && !holo ) q.text = AMP_STICKER_WHITE;
					else if ( q.name == "g_tColor" && !spectrum.empty( ) ) q.text = spectrum;
					else if ( q.name == "g_vColorTint" && tint ) std::copy( tint, tint + 3, q.v );
				}
				f.anim = p.anim;
				return emit( f, true, {} );
			}
		}

		auto params = p.params;
		apply_animation( p, params );

		if ( !texture_override.empty( ) )
		{
			auto done = false;
			for ( auto& q : params )
			{
				if ( q.name == p.anim.sequence_param )
				{
					q.kind = param_kind::texture;
					q.text = std::string( texture_override );
					done = true;
				}
			}
			if ( !done )
			{
				param q{};
				q.name = p.anim.sequence_param;
				q.kind = param_kind::texture;
				q.text = std::string( texture_override );
				params.push_back( std::move( q ) );
			}
		}

		// Espectros dos stickers holo/lenticular (e o example_spectrum) tem o
		// alpha ZERADO: no sticker eles sao so a cor do brilho. Como opacidade
		// deixavam o modelo invisivel ("preto"). Com essa textura de cor o
		// material sai opaco, ignorando o alpha (conferido no pak01: alpha 0..1).
		const auto alpha_less = std::any_of( params.begin( ), params.end( ), [ ]( const param& q )
			{
				return q.kind == param_kind::texture && q.name == "g_tColor"
					&& starts_with( q.text, "items/assets/stickers/" ) && q.text.find( "spectrum" ) != std::string::npos;
			} );
		if ( alpha_less )
		{
			set_int( params, "F_TRANSLUCENT", 0 );
			set_int( params, "F_BLEND_MODE", 0 );
		}

		if ( occluded )
		{
			set_int( params, "F_DISABLE_Z_BUFFERING", 1 );
			set_int( params, "F_DISABLE_Z_WRITE", 1 );
			if ( p.shader == "solidcolor.vfx" )
				set_int( params, "F_IGNOREZ", 1 );
			if ( p.shader == "tools_wireframe.vfx" )
				set_int( params, "F_NO_ZTEST", 1 );
		}

		std::string s = k_kv3_header;
		s += "{\n";
		s += std::format( "\tshader = \"{}\"\n", p.shader );
		emit_params( s, params );
		s += "}\n";
		return s;
	}

	std::string serialize( const preset& p )
	{
		std::string s = k_file_header;
		s += k_kv3_header;
		s += "{\n";
		s += std::format( "\tshader = \"{}\"\n", p.shader );
		const animation def{};
		if ( p.anim.speed != def.speed )
			s += std::format( "\tamphs_speed = {}\n", fmt_float( p.anim.speed ) );
		if ( p.anim.direction != def.direction )
			s += std::format( "\tamphs_direction = {}\n", fmt_float( p.anim.direction ) );
		if ( p.anim.scale != def.scale )
			s += std::format( "\tamphs_scale = {}\n", fmt_float( p.anim.scale ) );
		if ( p.anim.fps != def.fps )
			s += std::format( "\tamphs_fps = {}\n", fmt_float( p.anim.fps ) );
		if ( !p.anim.sequence.empty( ) )
		{
			s += std::format( "\tamphs_sequence = \"{}\"\n", p.anim.sequence );
			s += std::format( "\tamphs_sequence_param = \"{}\"\n", p.anim.sequence_param );
		}
		emit_params( s, p.params );
		s += "}\n";
		return s;
	}

	bool is_animated( const preset& p )
	{
		if ( !p.anim.sequence.empty( ) )
			return true;
		for ( const auto& q : p.params )
		{
			if ( is_motion_vector( q ) && ( q.v[ 0 ] != 0.0f || q.v[ 1 ] != 0.0f ) )
				return true;
			if ( q.name == "F_TEXTURE_ANIMATION" && q.v[ 0 ] != 0.0f )
				return true;
		}
		return false;
	}

	// ── API ────────────────────────────────────────────────────────────────

	std::wstring directory( )
	{
		const std::scoped_lock lock( g_mutex );
		return dir_locked( );
	}

	void ensure_loaded( )
	{
		const std::scoped_lock lock( g_mutex );
		if ( g_loaded )
			return;
		g_loaded = true;
		scan_locked( );
	}

	void refresh( )
	{
		const std::scoped_lock lock( g_mutex );
		g_loaded = true;
		scan_locked( );
	}

	std::vector<combo_entry> combo_entries( )
	{
		ensure_loaded( );
		const std::scoped_lock lock( g_mutex );
		// custom primeiro, animados depois (cada grupo em ordem alfabetica)
		std::vector<combo_entry> out{};
		out.reserve( g_presets.size( ) );
		for ( const auto pass_animated : { false, true } )
		{
			for ( const auto& p : g_presets )
			{
				if ( p.slot < 0 || is_animated( p ) != pass_animated )
					continue;
				out.push_back( { std::format( "{}{}", display_name( p ), p.error.empty( ) ? "" : " (invalid)" ),
					settings::esp::make_custom_cham( static_cast< std::uint8_t >( p.slot ) ), pass_animated } );
			}
		}
		return out;
	}

	std::vector<preset> snapshot( )
	{
		ensure_loaded( );
		const std::scoped_lock lock( g_mutex );
		return g_presets;
	}

	bool get( std::string_view name, preset& out )
	{
		ensure_loaded( );
		const std::scoped_lock lock( g_mutex );
		if ( const auto* p = find_locked( name ) )
		{
			out = *p;
			return true;
		}
		return false;
	}

	bool apply( const preset& p, std::string& message )
	{
		const std::scoped_lock lock( g_mutex );
		auto* cur = find_locked( p.name );
		if ( !cur || cur->slot < 0 )
		{
			message = "preset not found (refresh?)";
			return false;
		}
		if ( !shader_allowed( p.shader ) )
		{
			message = "shader not allowed";
			return false;
		}
		cur->shader = p.shader;
		cur->params = p.params;
		cur->anim = p.anim;
		cur->anim.speed = std::clamp( cur->anim.speed, 0.0f, 20.0f );
		cur->anim.direction = std::clamp( cur->anim.direction, -360.0f, 360.0f );
		cur->anim.scale = std::clamp( cur->anim.scale, 0.05f, 32.0f );
		cur->anim.fps = std::clamp( cur->anim.fps, 0.0f, 120.0f );
		if ( !cur->anim.sequence.empty( ) && !sanitize_folder( cur->anim.sequence ) )
			cur->anim.sequence.clear( );
		if ( !valid_key( cur->anim.sequence_param ) )
			cur->anim.sequence_param = "g_tColor";
		cur->error.clear( );
		publish_locked( true, cur->slot );
		message = std::format( "applied '{}' (slot {})", cur->name, cur->slot );
		log( std::format( "[mat presets] apply '{}' slot {} rev {}", cur->name, cur->slot, g_revision[ static_cast< std::size_t >( cur->slot ) ].load( ) ) );
		return true;
	}

	bool save( const preset& p, std::string& message, std::string* saved_as )
	{
		if ( !valid_preset_name( p.name ) )
		{
			message = "invalid preset name";
			return false;
		}
		if ( !shader_allowed( p.shader ) )
		{
			message = "shader not allowed";
			return false;
		}
		if ( is_pack( p.name ) )
		{
			// original do pack: grava uma copia e devolve o original da DLL
			std::string copy_name{};
			{
				const std::scoped_lock lock( g_mutex );
				const auto base = std::format( "{} copy", p.name );
				copy_name = base;
				for ( int n = 2; find_locked( copy_name ) && n < 100; ++n )
					copy_name = std::format( "{} {}", base, n );
				if ( find_locked( copy_name ) )
				{
					message = "too many copies of this preset";
					return false;
				}
				auto copy = p;
				copy.name = copy_name;
				const auto path = file_path_locked( copy_name );
				if ( !write_file( path, serialize( copy ) ) )
				{
					message = "could not write file";
					return false;
				}
				log( std::format( "[mat presets] '{}' is a built-in pack preset -> saved as copy '{}'", p.name, copy_name ) );
				restore_original_locked( p.name );
				scan_locked( );
			}
			if ( saved_as )
				*saved_as = copy_name;
			message = std::format( "saved as '{}' (original kept)", copy_name );
			return true;
		}
		{
			const std::scoped_lock lock( g_mutex );
			const auto path = file_path_locked( p.name );
			if ( !write_file( path, serialize( p ) ) )
			{
				message = "could not write file";
				log( std::format( "[mat presets] save '{}' FAILED (write {})", p.name, narrow( path ) ) );
				return false;
			}
			log( std::format( "[mat presets] saved '{}' -> {}", p.name, narrow( path ) ) );
		}
		if ( !apply( p, message ) )
			return false;
		if ( saved_as )
			*saved_as = p.name;
		message = std::format( "saved '{}'", p.name );
		return true;
	}

	bool is_pack( std::string_view name )
	{
		for ( const auto& e : k_pack )
		{
			if ( name == e.name )
				return true;
		}
		return false;
	}

	bool reset_to_default( std::string_view name, std::string& message )
	{
		if ( !is_pack( name ) )
		{
			message = "only built-in pack presets have a default";
			return false;
		}
		const std::scoped_lock lock( g_mutex );
		seed_pack_locked( true, true, name );
		scan_locked( );
		if ( auto* cur = find_locked( name ) )
			publish_locked( true, cur->slot );
		message = std::format( "'{}' reset to default", name );
		return true;
	}

	bool remove( std::string_view name, std::string& message )
	{
		if ( is_pack( name ) )
		{
			message = "built-in pack presets can't be deleted";
			return false;
		}
		const std::scoped_lock lock( g_mutex );
		auto* cur = find_locked( name );
		if ( !cur )
		{
			message = "preset not found";
			return false;
		}
		if ( !DeleteFileW( file_path_locked( name ).c_str( ) ) )
		{
			message = "could not delete file";
			return false;
		}
		for ( auto& s : g_slot_names )
		{
			if ( s == name )
				s.clear( );
		}
		save_slots_locked( );
		log( std::format( "[mat presets] deleted '{}'", name ) );
		message = std::format( "deleted '{}'", name );
		scan_locked( );
		return true;
	}

	void convert_shader( preset& p, std::string_view shader )
	{
		int idx = -1;
		for ( int i = 0; i < k_shader_count; ++i )
		{
			if ( shader == k_shaders[ i ] )
				idx = i;
		}
		if ( idx < 0 )
			return;

		preset base{};
		if ( !parse( k_shader_bases[ idx ], base ) )
			return;

		const auto find_in = [ ]( std::vector<param>& v, std::string_view n ) -> param*
			{
				for ( auto& q : v )
				{
					if ( q.name == n )
						return &q;
				}
				return nullptr;
			};

		// portaveis: so entram se a base do shader novo ja tem o parametro
		constexpr const char* k_portable[ ]{
			"g_vColorTint", "g_tColor", "g_vTexCoordScale", "g_vTexCoordScrollSpeed", "g_vTexCoordOffset",
			"g_flOpacityScale", "F_RENDER_BACKFACES", "F_TRANSLUCENT"
		};
		for ( const auto* key : k_portable )
		{
			auto* from = find_in( p.params, key );
			auto* to = find_in( base.params, key );
			if ( !from || !to || from->kind != to->kind )
				continue;
			const auto comps = to->comps;
			*to = *from;
			if ( to->kind == param_kind::vector )
			{
				to->comps = comps;
				if ( comps >= 4 && from->comps < 4 )
					to->v[ 3 ] = 1.0f;
			}
		}
		// offset nao esta nas bases mas vale em quem tem g_vTexCoordScale
		if ( auto* off = find_in( p.params, "g_vTexCoordOffset" ); off && find_in( base.params, "g_vTexCoordScale" ) && !find_in( base.params, "g_vTexCoordOffset" ) )
			base.params.push_back( *off );
		// wireframe: a cor e g_vOverrideColor
		if ( shader == "tools_wireframe.vfx" )
		{
			if ( auto* tint = find_in( p.params, "g_vColorTint" ); tint && tint->kind == param_kind::vector )
			{
				if ( auto* ov = find_in( base.params, "g_vOverrideColor" ) )
				{
					for ( int c = 0; c < 3; ++c )
						ov->v[ c ] = std::clamp( tint->v[ c ], 0.0f, 1.0f );
				}
			}
		}

		for ( auto& q : base.params )
			prepare_editor_fields( q );
		p.shader = base.shader;
		p.params = std::move( base.params );
		// sequencia so faz sentido com textura de cor
		if ( !p.anim.sequence.empty( ) && !find_in( p.params, p.anim.sequence_param ) )
			p.anim.sequence.clear( );
	}

	std::string display_name( const preset& p )
	{
		if ( is_animated( p ) )
		{
			std::string_view n = p.name;
			if ( n.size( ) > 5 && n.substr( 0, 5 ) == "anim " )
				n.remove_prefix( 5 );
			return std::format( "animated: {}", n );
		}
		return std::format( "custom: {}", p.name );
	}

	bool create( std::string_view name_in, const char* kv_text, std::string& message, std::string* final_name )
	{
		const auto base = std::string( trim( name_in ) );
		if ( !valid_preset_name( base ) )
		{
			message = "name: letters, digits, space, _ - . (max 48)";
			return false;
		}

		preset p{};
		if ( !parse( kv_text ? kv_text : k_flat_template, p ) )
		{
			message = std::format( "source material invalid: {}", p.error );
			return false;
		}

		const std::scoped_lock lock( g_mutex );
		if ( !g_loaded )
		{
			g_loaded = true;
			scan_locked( );
		}

		auto name = base;
		for ( int n = 2; find_locked( name ) && n < 100; ++n )
			name = std::format( "{}_{}", base, n );
		if ( find_locked( name ) || name.size( ) > 48 )
		{
			message = "name already exists";
			return false;
		}

		p.name = name;
		const auto path = file_path_locked( name );
		if ( !write_file( path, serialize( p ) ) )
		{
			message = "could not write file";
			log( std::format( "[mat presets] create '{}' FAILED (write {})", name, narrow( path ) ) );
			return false;
		}
		log( std::format( "[mat presets] created '{}' -> {}", name, narrow( path ) ) );
		scan_locked( );
		if ( final_name )
			*final_name = name;
		message = std::format( "created '{}'", name );
		return true;
	}

	bool reload( std::string_view name, preset& out, std::string& message )
	{
		const std::scoped_lock lock( g_mutex );
		auto* cur = find_locked( name );
		if ( !cur )
		{
			message = "preset not found";
			return false;
		}
		std::string text{};
		preset p{};
		p.name = cur->name;
		p.slot = cur->slot;
		if ( !read_file( file_path_locked( name ), text ) )
		{
			message = "could not read file";
			return false;
		}
		parse( text, p );
		p.slot = cur->slot;
		*cur = p;
		publish_locked( true, cur->slot );
		out = p;
		message = p.error.empty( ) ? std::format( "reloaded '{}'", p.name ) : std::format( "invalid: {}", p.error );
		log( std::format( "[mat presets] reload '{}' {}", p.name, p.error.empty( ) ? std::string( "ok" ) : p.error ) );
		return p.error.empty( );
	}

	std::uint32_t revision( std::size_t slot )
	{
		return slot < k_slots ? g_revision[ slot ].load( std::memory_order_acquire ) : 0u;
	}

	bool get_slot( std::size_t slot, preset& out )
	{
		const std::scoped_lock lock( g_mutex );
		for ( const auto& p : g_presets )
		{
			if ( p.slot == static_cast< int >( slot ) && p.error.empty( ) )
			{
				out = p;
				return true;
			}
		}
		return false;
	}

	int restore_pack( bool overwrite )
	{
		const std::scoped_lock lock( g_mutex );
		const auto n = seed_pack_locked( true, overwrite );
		scan_locked( );
		return n;
	}

	bool build( std::size_t slot, std::string& visible_kv, std::string& occluded_kv, std::vector<std::string>& textures, std::string& name )
	{
		const std::scoped_lock lock( g_mutex );
		for ( const auto& p : g_presets )
		{
			if ( p.slot != static_cast< int >( slot ) || !p.error.empty( ) )
				continue;
			visible_kv = emit( p, false );
			occluded_kv = emit( p, true );
			textures.clear( );
			for ( const auto& q : p.params )
			{
				auto path = q.text;
				if ( q.kind == param_kind::texture && sanitize_resource( path ) )
					textures.push_back( std::move( path ) );
			}
			name = p.name;
			return true;
		}
		return false;
	}

} // namespace systems::material_presets
