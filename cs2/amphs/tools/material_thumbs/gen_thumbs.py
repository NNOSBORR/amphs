# Gera material_thumbs.hpp: nome, caminho VPK, categoria e miniatura JPEG 64x64.
import os,sys,io,re
sys.path.insert(0,os.path.dirname(os.path.abspath(__file__)))
import vpk, vtex
from PIL import Image, ImageStat
P=os.path.join(os.path.dirname(os.path.abspath(__file__)),"..","..","project","core","rendering","impl","menu","material_thumbs.hpp")
T="materials/particle/tile/"
H="items/assets/stickers/community/"
M="materials/metal/"
PATTERNS=[("white (solid)","materials/dev/primary_white_color_tga_21186c76"),
("starfield",T+"tile_starfield"),("clouds",T+"tile_clouds_01"),("clouds 2",T+"tile_clouds_02"),("plasma",T+"tile_noise_plasma"),
("veins",T+"tile_noise_01"),("cells",T+"tile_noise_cellular"),("cells painted",T+"tile_noise_cellular_painted"),
("rock",T+"tile_noise_cellular_painted_darkseer"),("noise",T+"tile_noise_gaussian"),("electric",T+"tile_electric_01"),
("digital",T+"tile_digital"),("rainbow","items/assets/stickers/workshop/example_spectrum_tga_8031342a"),("water waves","materials/dev/water_waves"),
("squiggle",T+"tile_beam_squigly"),("beams",T+"tile_beam_hollow"),
("tv static","materials/dev/film_grain_noise_tga_ee035d08"),("grid","materials/dev/gray_grid_8_color_tga_2bcb1c0a"),
("fine grid","materials/dev/graygrid_color_tga_c7c95e0a"),("glitter","materials/dev/rain_ripples"),("vhs","materials/dev/replay_noise_color_psd_8d05cbbe"),
("stripes","materials/dev/retake_gradient_psd_6bba7e99"),("sparkle","materials/dev/snow_sparkle"),("droplets","materials/dev/water_droplets"),
("dust","materials/effects/dust_sheet_001_trans_psd_4bd1313d"),("stone","materials/effects/dust_sheet_002_trans_psd_26325966"),
("camo","materials/effects/smoke/smoke_cloud_detail_psd_d364e06d"),("candy","materials/effects/squares_glitter_color_psd_8d090324"),
("lightning web","materials/particle/beam_crack_04"),("cracks","materials/particle/beam_crack_05"),("gold bolt","materials/particle/beam_crack_06"),
("decay","materials/particle/beam_decay01"),("bumps","materials/particle/beam_edge_01"),("fire","materials/particle/beam_fire_02_color_psd_2409f145"),
("rope","materials/particle/beam_steelcable"),("arcs","materials/particle/electrical/electrical_arc03"),("moon","materials/particle/env_sun/moon"),
("smoke wisps","materials/particle/flames/beam_flame"),("money","materials/particle/money/cash_money_100bill"),
("swirl","materials/particle/particle_smoke_swirl"),("scanlines","materials/particle/scan_lines")]
HOLO=[("holo swirl","items/assets/paintkits/set_graphic_design/ht_peaks_rainbow_overlay_texture_psd_5a1e4050"),
("titanium","items/assets/paintkits/set_realism_camo/aq_titanium_rainbow_albedo_texture_psd_e57f4f8e"),
("titanium ramp","items/assets/paintkits/set_realism_camo/aq_titanium_rainbow_color_ramp_psd_61f31dfd"),
("titanium ramp 2","items/assets/paintkits/set_realism_camo/aq_titanium_rainbow_color_ramp_psd_6bf6face"),
("pearl","items/assets/paintkits/volatile_02/patterns/gradient_cyan_purple_color_psd_6cb787e1"),
("anodized rings","items/assets/paintkits/workshop/example_anodized_air_tga_9f54bfc1"),
("anodized hex","items/assets/paintkits/workshop/example_anodized_multi_tga_7c6dd643"),
("holo wave",H+"auto_racing/holo_cone_zone_holo_spectrum_tga_4ee23ce1"),("holo bands",H+"auto_racing/holo_engine_start_holo_spectrum_tga_cdba6413"),
("holo stripes",H+"auto_racing/holo_neo_hold_holo_spectrum_tga_204cd47a"),("holo sunset",H+"auto_racing/holo_neo_rush_holo_spectrum_tga_63f64f6d"),
("holo prism",H+"community_2024/holo_loving_eyes_holo_spectrum_tga_8a01f062"),("holo neon",H+"community_2025/holo_bomb_planted_holo_spectrum_tga_11d8deaa"),
("holo chrome",H+"community_2025/holo_chrome_dome_holo_spectrum_tga_9c867807"),("holo spectrum",H+"community_2025/holo_cutie_holo_spectrum_tga_b4f81bce"),
("holo flow",H+"community_2025/holo_froggles_holo_spectrum_tga_37b04e5e"),("holo chevrons",H+"elemental_craft/holo_rainbow_trail_holo_spectrum_tga_9fefea05"),
("dragon scales",H+"elemental_craft/lenticular_blood_one_spectrum_tga_5ee1843b"),("holo streak",H+"fruits_veggies/holo_knife_streak_holo_spectrum_tga_ed752333"),
("holo rays",H+"jackass/holo_jackass_holo_spectrum_tga_d2d6a5f2"),("holo blue",H+"jackass/holo_radiograph_holo_spectrum_tga_ed912cfe"),
("holo bars",H+"jackass/holo_zzzap_holo_spectrum_tga_e8579fed"),("liquid gold",H+"jackass/lenticular_poo_cocktail_holo_spectrum_tga_fdbfb7d4"),
("holo glitch",H+"sugarface2/holo_clavis_holo_spectrum_tga_11c6e43a")]
METAL=[("bronze plate",M+"drtrimc_color_tga_1d4d0820"),("corrugated",M+"hr_metal/hr_metal_corrugated_001_detail_color_psd_28d28e7b"),
("steel panel",M+"hr_metal/hr_metal_duct_001_color_psd_9f80d036"),("tread plate",M+"hr_metal/hr_metal_floor_001_color_psd_37714b52"),
("dark tread",M+"hr_metal/hr_metal_floor_001_dark_color_psd_53246893"),("knurled",M+"hr_metal/hr_metal_floor_dots_color_psd_87feff35"),
("ribbed",M+"hr_metal/hr_metal_trim_003_color_psd_614baad4"),("brushed steel",M+"hr_metal/hr_metal_trim_004_color_psd_51403e38"),
("rusty steel",M+"ibeam_color_psd_68e4bdc1"),("rust",M+"ibeama_color_tga_d0b7b095"),("carbon weave",M+"metalfence004a_color_tga_4682ac4"),
("mesh",M+"metalfence007a_color_tga_3d813f6"),("worn metal",M+"metalhull003a_color_psd_80d5ae03"),("dark steel",M+"metaltrack001a_color_tga_2ab886ea"),
("vent",M+"metalvent005a_color_tga_31d4e31a"),("scratched",M+"metalwall001a_color_tga_1a048f30"),("copper",M+"vertigo_ibeam_color_psd_f92de7c8")]
items=[(l,p,0) for l,p in PATTERNS]+[(l,p,1) for l,p in HOLO]+[(l,p,2) for l,p in METAL]
d=os.path.join(vpk.CS2,"pak01_dir.vpk"); e=vpk.entries(d)
out=["#pragma once","","// Seletor de textura do editor de materiais: nome + caminho (VPK do CS2) +",
"// categoria + miniatura JPEG 64x64 embutida. GERADO por gen_thumbs.py a partir",
"// do pak01 (vtex_c decodificado); o material usa a textura do jogo.","",
"#include <cstdint>","#include <span>","","namespace rendering::material_thumbs {",""]
total=0
for i,(label,path,cat) in enumerate(items):
    if i==0: im=Image.new("RGB",(64,64),(228,228,232))
    else:
        t,img=vtex.decode(vpk.extract(d,e[path+".vtex_c"]))
        rgba=img.convert("RGBA"); bg=Image.new("RGBA",rgba.size,(0,0,0,255)); bg.alpha_composite(rgba)
        comp=bg.convert("RGB"); raw=img.convert("RGB")
        if cat==1 or (sum(ImageStat.Stat(comp).mean)/3<12 and sum(ImageStat.Stat(raw).mean)/3>30): comp=raw
        im=comp.resize((64,64),Image.LANCZOS)
    b=io.BytesIO(); im.save(b,"JPEG",quality=85); data=b.getvalue(); total+=len(data)
    out.append(f"\tinline constexpr std::uint8_t k_thumb_{i}[ ]{{ " + ", ".join(str(x) for x in data) + " };")
out+=["","\t// 0 = patterns, 1 = holo, 2 = metal","\tinline constexpr const char* k_categories[ ]{ \"all\", \"patterns\", \"holo\", \"metal\" };","",
"\tstruct entry","\t{","\t\tconst char* label;","\t\tconst char* path;","\t\tint category;","\t\tstd::span<const std::uint8_t> thumb;","\t};","","\tinline constexpr entry k_entries[ ]{"]
for i,(label,path,cat) in enumerate(items):
    out.append(f'\t\t{{ "{label}", "{path}.vtex", {cat}, k_thumb_{i} }},')
out+=["\t};","","} // namespace rendering::material_thumbs"]
open(P,"w",newline="\n").write("\n".join(out)+"\n")
print(len(items),"entries",total,"bytes")
