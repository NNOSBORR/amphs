"""World theme (world visuals > world theme): tabela de temas + miniaturas.

Cada tema = 2 superficies (chao, parede), cada uma um par de texturas do PROPRIO
jogo (pak01): cor + normal/roughness. O empacotamento e o mesmo nas 5 familias
de shader do mapa (conferido 10-14 decodificando os vtex_c: RG = normal, B =
roughness, nos dois lados — lightmappedgeneric g_tLayer1NormalRoughness,
environment g_tNormal1, vertexlitgeneric/complex g_tNormal), entao um par serve
pra qualquer material; a DLL so escolhe o nome do parametro por familia.

Escolha das texturas: folhas de contato de ~600 candidatas (materiais do pak01
por palavra-chave, sem alpha-test/translucido/emissivo), 10-14.

Saida:
  project/core/features/world/world_theme_table.hpp        (superficies + temas + tint)
  project/core/rendering/impl/menu/world_theme_thumbs.hpp  (JPEG: tema 240x120 chao | parede,
                                                            superficie 96x96 pro modo custom)

Superficie = par (cor, normal) sem repeticao, na ordem em que aparece nos temas,
com o nome do 1o tema que a usa ("Winter floor"). O modo custom do menu salva o
INDICE da superficie e o tema salva o indice do tema: tema novo SO no fim, e
nunca trocar a textura de um tema que ja existe (desloca as superficies).

uso: python gen_themes.py   (Pillow + numpy + lz4; CS2 em ../material_thumbs/vpk.py)
"""
import io
import os
import sys

from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "material_thumbs"))
import vpk  # noqa: E402
import vtex  # noqa: E402

ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
TABLE = os.path.join(ROOT, "project", "core", "features", "world", "world_theme_table.hpp")
THUMBS = os.path.join(ROOT, "project", "core", "rendering", "impl", "menu", "world_theme_thumbs.hpp")

FLAT = "materials/default/default_normal_tga_7be39f77.vtex"

# (nome, (cor chao, normal chao), (cor parede, normal parede), tint rgb ou None)
THEMES = [
    ("Winter", ("materials/ground/snow01_color_tga_6a8dfcdf.vtex", "materials/ground/snow01_normal_psd_1dd48397.vtex"),
        ("materials/brick/brickwall_snow01_color_psd_6d5d418a.vtex", "materials/brick/brickwall_snow01_normal_psd_d24c9717.vtex"), None),
    ("Jungle", ("materials/shared_base/grass/grass_001_color_psd_965df08d.vtex", "materials/shared_base/grass/grass_001_normal_psd_23ce18a3.vtex"),
        ("materials/de_ancient/hr_ancient_wall_stone_03_grey_color_tga_66927877.vtex", "materials/de_ancient/hr_ancient_wall_stone_03_grey_normal_tga_585d4b14.vtex"), None),
    ("Desert", ("materials/anubis/sand_ground01_color_tga_7ab7f1f9.vtex", "materials/anubis/sand_ground01_nrm_normal_tga_6b0825b2.vtex"),
        ("materials/de_anubis/sandstone_wall01_color_tga_cbda8c3e.vtex", "materials/de_anubis/sandstone_wall01_nrm_normal_tga_b25ad608.vtex"), None),
    ("Ruins", ("materials/de_ancient/hr_ancient_ground_rock_02_color_tga_1eb9fdb4.vtex", "materials/de_ancient/hr_ancient_ground_rock_02_normal_tga_334a0c9c.vtex"),
        ("materials/de_ancient/hr_ancient_wall_stone_04_grey_color_tga_8ae32cbc.vtex", "materials/de_ancient/hr_ancient_wall_stone_04_grey_normal_tga_ea4612f5.vtex"), None),
    ("Industrial", ("materials/de_overpass/metal/steel_ground_plate_2_color_tga_95210d03.vtex", "materials/de_overpass/metal/steel_ground_plate_2_normal_tga_3fdcaa47.vtex"),
        ("materials/concrete/hr_c/hr_concrete_wall_stainmap_001_color_psd_bcdbd38a.vtex", "materials/concrete/hr_c/hr_concrete_wall_001_normal_psd_e82e9ba6.vtex"), None),
    ("Village", ("materials/de_dust/hr_dust/hr_dust_ground_dirt_rough_01_color_tga_ab018d30.vtex", "materials/de_dust/hr_dust/hr_dust_ground_dirt_rough_01_normal_tga_79d11f.vtex"),
        ("materials/cs_italy/hpe_plaster_tan_wall_color_psd_1719bbd6.vtex", FLAT), None),
    ("Palace", ("materials/de_mirage/marble/de_mirage_marble_01_color_psd_7342b537.vtex", "materials/de_mirage/marble/de_mirage_marble_01_normal_psd_8f926943.vtex"),
        ("materials/anubis/stone_floor02_color_tga_f14a4d2c.vtex", "materials/anubis/stone_floor02_nrm_normal_tga_7fee671d.vtex"), None),
    ("Tiles", ("materials/tile/tile_int_02_color_psd_20512dff.vtex", FLAT),
        ("materials/shared_base/tile/wall_tile_ceramic_003_color_psd_bbe5abbf.vtex", "materials/shared_base/tile/wall_tile_ceramic_003_normal_psd_a0ed2f3e.vtex"), None),
    ("Brick city", ("materials/cs_italy/cobblestone/cobblestone_grass_blend_1_002_psd_b5e18fe2.vtex", "materials/cs_italy/cobblestone/cobblestone_grass_blend_1_normal_tga_3fdef1b5.vtex"),
        ("materials/de_inferno/brick/inferno_brick_02_color_tga_3a6a1bbf.vtex", "materials/de_inferno/brick/inferno_brick_02_normal_tga_10184268.vtex"), None),
    ("Bunker", ("materials/concrete/hr_c/hr_concrete_floor_001_color_psd_197daf44.vtex", "materials/concrete/hr_c/hr_concrete_floor_001_normals_normal_psd_be2a6cf1.vtex"),
        ("materials/concrete/drainage_concreteceiling_01_color_tga_4bcb74c5.vtex", FLAT), None),
    ("Cabin", ("materials/de_train/hr_train_s2/wood/hrts2_wood_floor_boards_01_paint_red_color_psd_b25680f1.vtex", "materials/de_train/hr_train_s2/wood/hrts2_wood_floor_boards_01_paint_normal_psd_185dd615.vtex"),
        ("materials/hr_massive/wood_planks_2_color_psd_97621f9b.vtex", "materials/hr_massive/wood_planks_2_normal_psd_3f013e70.vtex"), None),
    ("Rust", ("materials/metal/metalhull003a_color_psd_80d5ae03.vtex", FLAT),
        ("materials/de_train/trainyard_metalwall04_color_tga_16f37f47.vtex", "materials/de_train/trainyard_metalwall04_normal_tga_77c4ec57.vtex"), None),
    ("Swamp", ("materials/de_overpass/construction/gravel_mud_blend_1_color_tga_8e29068a.vtex", "materials/de_overpass/construction/gravel_mud_blend_1_normal_tga_401e9d49.vtex"),
        ("materials/de_ancient/hr_ancient_wall_stone_01_moss_color_tga_8b680e28.vtex", "materials/de_ancient/hr_ancient_wall_stone_01_moss_normal_tga_a3e21dac.vtex"), None),
    ("Urban", ("materials/asphalt/hr_c/hr_asphalt_001_color_psd_64a0e897.vtex", "materials/asphalt/hr_c/hr_asphalt_001_normal_psd_18eec9f5.vtex"),
        ("materials/cs_italy/plasterwall04_color_tga_adabca6.vtex", "materials/cs_italy/plasterwall04_normal_tga_309f37f1.vtex"), None),
    ("Temple", ("materials/anubis/stone_floor03_color_psd_f01bdf96.vtex", "materials/anubis/stone_floor03_nrm_normal_tga_2f310cb0.vtex"),
        ("materials/anubis/sandstone_wall03_color_tga_607bc8b4.vtex", "materials/anubis/sandstone_wall03_nrm_normal_tga_24eb4a2b.vtex"), None),
    ("Italy", ("materials/cs_italy/cobblestone/italy_cobblestone_01_color_tga_1c6e6659.vtex", "materials/cs_italy/cobblestone/italy_cobblestone_01_normal_tga_28df659a.vtex"),
        ("materials/cs_italy/hpe_plaster_yellow_wall_color_tga_c8e06647.vtex", FLAT), None),
    ("Lab", ("materials/shared_base/tile/wall_tile_ceramic_001_color_psd_45deadc6.vtex", "materials/shared_base/tile/wall_tile_ceramic_001_normal_psd_ed807d4f.vtex"),
        ("materials/metal/hr_metal/hr_metal_corrugated_001b_color_psd_a58d1fe0.vtex", "materials/metal/hr_metal/hr_metal_corrugated_001b_normal_psd_4299dc38.vtex"), None),
    ("Office", ("materials/buildings/carpet001_color_psd_5f1a799.vtex", "materials/buildings/carpet001_rough_psd_1652e919.vtex"),
        ("materials/concrete/hr_c/hr_concrete_wall_painted_002_color_psd_d01b928a.vtex", "materials/concrete/hr_c/hr_concrete_wall_painted_002_rough_psd_870763e3.vtex"), None),
    ("Construction", ("materials/concrete/hr_c/hr_concrete_roof_001_color_psd_adaad75f.vtex", FLAT),
        ("materials/wood/plywood02_color_psd_876d2785.vtex", FLAT), None),
    ("Volcanic", ("materials/de_overpass/asphalt/asphalt_road_worn_01_color_tga_5ec865c7.vtex", "materials/de_overpass/asphalt/asphalt_road_worn_01_normal_tga_3dacc6c3.vtex"),
        ("materials/cs_italy/brickwall01_color_tga_f5983248.vtex", "materials/cs_italy/brickwall01_normal_tga_31f0268c.vtex"), (0.62, 0.32, 0.26)),
    ("Beach", ("materials/de_anubis/sand_ground01_color_tga_a1d2a89c.vtex", "materials/de_anubis/sand_ground01_nrm_normal_tga_7d5dcb8.vtex"),
        ("materials/hr_massive/wood_planks_1_color_psd_c5f79ba4.vtex", "materials/hr_massive/wood_planks_1_normal_psd_c3ff78fe.vtex"), None),
    ("Castle", ("materials/de_anubis/hr_stone_ground01_color_tga_67c33673.vtex", "materials/de_dust/hr_dust/hr_dust_stone_ground_01_normal_psd_b455f74f.vtex"),
        ("materials/cs_italy/brickwall01_color_tga_f5983248.vtex", "materials/cs_italy/brickwall01_normal_tga_31f0268c.vtex"), None),
    ("Train yard", ("materials/de_train/train_gravel_floor_01_color_tga_26dc4061.vtex", FLAT),
        ("materials/de_train/trainyard_metalwall01_color_tga_d4e4581a.vtex", "materials/de_train/trainyard_metalwall01_normal_tga_7721e37a.vtex"), None),
    ("Terracotta", ("materials/de_inferno/ground/inferno_tile_floor_03_color_tga_4eda7952.vtex", "materials/de_inferno/ground/inferno_tile_floor_03_normal_tga_79b802d8.vtex"),
        ("materials/de_inferno/plaster/inferno_plaster_05_color_tga_1a0ee966.vtex", "materials/de_inferno/plaster/inferno_plaster_05_normal_tga_2afe059a.vtex"), None),
    ("Mud brick", ("materials/de_dust/hr_dust/hr_dust_ground_dirt_rough_02_color_psd_1fef26ef.vtex", "materials/de_dust/hr_dust/hr_dust_ground_dirt_rough_02_normal_tga_b1208cb9.vtex"),
        ("materials/de_dust/hr_dust/hr_dust_mudbrick_plaster_smooth_01_color_tga_46eff006.vtex", "materials/de_dust/hr_dust/hr_dust_mudbrick_plaster_smooth_01_normal_tga_817eb306.vtex"), None),
    ("Mosaic", ("materials/de_dust/dusttile03_color_tga_8818b39d.vtex", FLAT),
        ("materials/anubis/hr_plaster_wall01_color_tga_7f224eae.vtex", "materials/de_dust/hr_dust/hr_dust_plaster_05_normal_psd_32964e28.vtex"), None),
    ("Frozen", ("materials/ground/snow01_color_tga_6a8dfcdf.vtex", "materials/ground/snow01_normal_psd_1dd48397.vtex"),
        ("materials/de_overpass/tile/ceramic_subway_tile_1_psd_7b6d684.vtex", "materials/de_overpass/tile/ceramic_subway_tile_1_normal_tga_5950d5b2.vtex"), (0.70, 0.86, 1.0)),
    ("Golden", ("materials/de_mirage/marble/de_mirage_marble_01_color_psd_7342b537.vtex", "materials/de_mirage/marble/de_mirage_marble_01_normal_psd_8f926943.vtex"),
        ("materials/anubis/stone_floor02_color_tga_f14a4d2c.vtex", "materials/anubis/stone_floor02_nrm_normal_tga_7fee671d.vtex"), (1.0, 0.80, 0.42)),
    ("Obsidian", ("materials/tile/tilefloor005a_color_tga_3770e1bf.vtex", FLAT),
        ("materials/cs_italy/ironmetal01_color_tga_2aefcd23.vtex", FLAT), (0.55, 0.52, 0.62)),
    ("Garden", ("materials/de_overpass/nature/wild_grass_2_color_psd_be9cd244.vtex", "materials/de_overpass/nature/wild_grass_2_normal_tga_a56e9d5a.vtex"),
        ("materials/shared_base/brick/brick_white_002_color_psd_cbb00a5a.vtex", "materials/shared_base/brick/brick_white_002_normal_psd_8018408d.vtex"), None),
    # 10-14 lote 2
    ("Herringbone", ("materials/de_overpass/ground/herringbone_tile_1_color_psd_323738e0.vtex", "materials/de_overpass/ground/herringbone_tile_1_normal_psd_34f7aeb1.vtex"),
        ("materials/shared_base/brick/brick_soviet_white_01b_color_tga_4605b7c1.vtex", "materials/shared_base/brick/brick_soviet_white_01b_normal_tga_f04254fa.vtex"), None),
    ("Moroccan", ("materials/de_dust/hr_dust/hr_dust_tile_01_color_psd_8fa5e519.vtex", "materials/de_dust/hr_dust/hr_dust_tile_01_normal_psd_6222d113.vtex"),
        ("materials/anubis/hr_plaster_wall01_color_tga_7f224eae.vtex", "materials/de_dust/hr_dust/hr_dust_plaster_05_normal_psd_32964e28.vtex"), None),
    ("Azulejo", ("materials/cs_italy/italy_tile_stairs/italy_tile_stairs_color_psd_a6f0760a.vtex", "materials/cs_italy/italy_tile_stairs/italy_tile_stairs_normal_psd_7d2e2a2e.vtex"),
        ("materials/cs_italy/hpe_plaster_blue_wall_color_tga_20049834.vtex", "materials/default/default_normal_tga_7be39f77.vtex"), None),
    ("Diamond", ("materials/cs_italy/ground/tile_floor_diamond_1_color_psd_87178d3c.vtex", "materials/cs_italy/ground/tile_floor_diamond_1_normal_psd_2a6f774a.vtex"),
        ("materials/anubis/hr_plaster_wall01_top_color_tga_da2e7277.vtex", "materials/de_dust/hr_dust/hr_dust_plaster_05_normal_psd_32964e28.vtex"), None),
    ("Subway", ("materials/de_overpass/tile/tile_floor_2a_color_tga_d6412ede.vtex", "materials/de_overpass/tile/tile_floor_2a_normal_tga_68dfee15.vtex"),
        ("materials/de_overpass/tile/ceramic_subway_tile_1_psd_7b6d684.vtex", "materials/de_overpass/tile/ceramic_subway_tile_1_normal_tga_5950d5b2.vtex"), None),
    ("Mall", ("materials/de_mirage/tile/tile_ver4_diffuse_color_psd_f7aedb89.vtex", "materials/default/default_normal_tga_7be39f77.vtex"),
        ("materials/de_nuke/hr_nuke/concrete_wall_001b_painted_color_psd_a8cb704d.vtex", "materials/de_nuke/hr_nuke/concrete_wall_001b_painted_normal_psd_ae0b804a.vtex"), None),
    ("Parking", ("materials/de_train/hr_train_s2/asphalt/hrts2_asphalt_01_color_psd_d3e9b957.vtex", "materials/de_train/hr_train_s2/asphalt/hrts2_asphalt_01_normal_psd_79787eb7.vtex"),
        ("materials/concrete/hr_c/hr_concrete_wall_005_color_psd_fa93ec21.vtex", "materials/default/default_normal_tga_7be39f77.vtex"), None),
    ("Factory", ("materials/metal/hr_metal/hr_metal_floor_001_color_psd_37714b52.vtex", "materials/metal/hr_metal/hr_metal_floor_001_normal_psd_95bc2578.vtex"),
        ("materials/shared_base/metal/metal_corrugated_002_color_tga_fcb28423.vtex", "materials/shared_base/metal/metal_corrugated_002_normal_tga_ebe4923.vtex"), None),
    ("Shipping", ("materials/concrete/hr_c/hr_concrete_floor_05_color_psd_9c3571fe.vtex", "materials/concrete/hr_c/hr_concrete_floor_05_normal_psd_4809d19c.vtex"),
        ("materials/metal/metal_corrugated03a_color_psd_5e0d1d6.vtex", "materials/metal/corrugated-ssbump_normal_tga_2600d7de.vtex"), None),
    ("Barn", ("materials/de_anubis/models/market/hay_pile_color_tga_a4d2441a.vtex", "materials/de_anubis/models/market/hay_pile_nrm_normal_tga_5c72206b.vtex"),
        ("materials/wood/wood_int_02_color_psd_7f942dd4.vtex", "materials/default/default_normal_tga_7be39f77.vtex"), None),
    ("Dock", ("materials/wood/planks/wood_planks_worn_01_color_psd_ea1ab6a7.vtex", "materials/wood/planks/wood_planks_worn_01_normal_tga_f217b3ec.vtex"),
        ("materials/wood/woodbeam001a_color_psd_b68dd437.vtex", "materials/default/default_normal_tga_7be39f77.vtex"), None),
    ("Attic", ("materials/wood/plywood_ext_02_color_tga_54c9c3c3.vtex", "materials/default/default_normal_tga_7be39f77.vtex"),
        ("materials/wood/woodsiding_ext_05_color_psd_a2c79e23.vtex", "materials/default/default_normal_tga_7be39f77.vtex"), None),
    ("Saloon", ("materials/cs_italy/wood/italy_wood_floor_blend_1_color_tga_64f64528.vtex", "materials/cs_italy/wood/italy_wood_floor_blend_1_normal_tga_16f84c7d.vtex"),
        ("materials/wood/planks/wood_planks_clean_01_color_psd_733b62c7.vtex", "materials/wood/planks/wood_planks_clean_01_normal_tga_b23608f1.vtex"), None),
    ("Rome", ("materials/de_overpass/buildings/stone_cladding_blend_1_a_color_psd_81aca68c.vtex", "materials/de_overpass/buildings/stone_cladding_blend_1_normal_tga_70f81777.vtex"),
        ("materials/cs_italy/hpe_italy_stone01_bottom_color_tga_1c15967b.vtex", "materials/default/default_normal_tga_7be39f77.vtex"), None),
    ("Fortress", ("materials/stone/ground/stone_ground_mud_01_color_psd_f1c9a20e.vtex", "materials/stone/ground/stone_ground_mud_01a_normal_tga_41e0f7bf.vtex"),
        ("materials/de_ancient/hr_ancient_roof_stone_01_grey_color_tga_c34a1a7.vtex", "materials/de_ancient/hr_ancient_roof_stone_01_grey_normal_tga_a121a87c.vtex"), None),
    ("Pharaoh", ("materials/de_anubis/stone_floor01_color_tga_3dd7d4f9.vtex", "materials/de_anubis/stone_floor01_nrm_normal_tga_43725aad.vtex"),
        ("materials/anubis/sandstone_wall01_color_psd_f94ca08e.vtex", "materials/anubis/sandstone_wall01_nrm_normal_tga_dfd4ef0e.vtex"), None),
    ("Aztec", ("materials/de_aztec/hr_aztec/hr_aztec_ground_paver_02_color_psd_50feb350.vtex", "materials/de_aztec/hr_aztec/hr_aztec_ground_paver_02_normal_tga_45c87d4d.vtex"),
        ("materials/de_aztec/hr_aztec/hr_aztec_wall_stone_03_moss_color_psd_7dbc622a.vtex", "materials/de_aztec/hr_aztec/hr_aztec_wall_stone_03_moss_normal_tga_3108a37c.vtex"), None),
    ("Overgrown", ("materials/nature/ground_grass01_color_tga_c9e0434a.vtex", "materials/default/default_normal_tga_7be39f77.vtex"),
        ("materials/de_ancient/hr_ancient_wall_stone_04_moss_color_tga_bcd97f70.vtex", "materials/de_ancient/hr_ancient_wall_stone_04_moss_normal_tga_2d0d947.vtex"), None),
    ("Forest", ("materials/nature/hr_c/hr_mulch_001_color_psd_971ae5e8.vtex", "materials/default/default_normal_tga_7be39f77.vtex"),
        ("materials/cs_italy/pwood1_color_tga_cb73a474.vtex", "materials/cs_italy/pwood1_normal_tga_91cb8606.vtex"), None),
    ("Quarry", ("materials/de_overpass/construction/gravel_mud_blend_1_a_color_tga_fcbdc320.vtex", "materials/de_overpass/construction/gravel_mud_blend_1_a_normal_tga_fe75f4d9.vtex"),
        ("materials/anubis/models/structures/cliff_wall005_color_psd_30f6e9f6.vtex", "materials/anubis/models/structures/cliff_wall003_normal_psd_58ca3859.vtex"), None),
    ("Canyon", ("materials/de_dust/groundsand03_color_tga_9413caef.vtex", "materials/default/default_normal_tga_7be39f77.vtex"),
        ("materials/anubis/models/structures/cliff_wall003_color_psd_23326a63.vtex", "materials/anubis/models/structures/cliff_wall003_normal_psd_58ca3859.vtex"), (1.0, 0.82, 0.66)),
    ("Tundra", ("materials/ground/snow01_color_tga_6a8dfcdf.vtex", "materials/ground/snow01_normal_psd_1dd48397.vtex"),
        ("materials/de_train/hr_train_s2/rock/hrts2_rock_ballast_01_color_psd_672a9bd1.vtex", "materials/de_train/hr_train_s2/rock/hrts2_rock_ballast_01_normal_psd_3a4b7e7e.vtex"), None),
    ("Slum", ("materials/de_dust/hr_dust/hr_dust_ground_dirt_rough_02_color_tga_6fbfdba4.vtex", "materials/de_dust/hr_dust/hr_dust_ground_dirt_rough_02_normal_tga_b1208cb9.vtex"),
        ("materials/cs_italy/plaster/plaster_damaged_01_color_tga_dcdbfe99.vtex", "materials/cs_italy/plaster/plaster_damaged_01_normal_tga_c9bd97bd.vtex"), None),
    ("Soviet", ("materials/cs_italy/ground/sidewalk_concrete_slab_02b_color_tga_d7df8402.vtex", "materials/cs_italy/ground/sidewalk_concrete_slab_02b_normal_tga_c9aa8d87.vtex"),
        ("materials/shared_base/brick/brick_soviet_white_01c_color_tga_1ccafd28.vtex", "materials/shared_base/brick/brick_soviet_white_01c_normal_tga_c2afdf61.vtex"), None),
    ("Hospital", ("materials/shared_base/tile/floor_tile_vinyl_001_color_tga_b01137b6.vtex", "materials/shared_base/tile/floor_tile_vinyl_001_normal_tga_5f509c01.vtex"),
        ("materials/shared_base/tile/wall_tile_ceramic_001_color_psd_45deadc6.vtex", "materials/shared_base/tile/wall_tile_ceramic_001_normal_psd_ed807d4f.vtex"), None),
    ("Prison", ("materials/concrete/hr_c/hr_concrete_floor_05_dirty_color_psd_9ac4f622.vtex", "materials/default/default_normal_tga_7be39f77.vtex"),
        ("materials/brick/hr_brick/vertigo/hr_brick_white_01_color_psd_e618d81f.vtex", "materials/brick/hr_brick/vertigo/hr_brick_white_01_normal_psd_385a4902.vtex"), None),
    ("Bazaar", ("materials/de_dust/hr_dust/hr_dust_tile_02_color_psd_3f539f25.vtex", "materials/default/default_normal_tga_7be39f77.vtex"),
        ("materials/de_dust/hr_dust/hr_dust_mudbrick_plaster_rough_01_color_tga_6ea2d311.vtex", "materials/de_dust/hr_dust/hr_dust_mudbrick_plaster_rough_01_normal_tga_81b10bbf.vtex"), None),
    ("Riviera", ("materials/de_inferno/ground/inferno_tile_floor_02_color_tga_68eb4690.vtex", "materials/de_inferno/ground/inferno_tile_floor_02_normal_tga_de2be588.vtex"),
        ("materials/cs_italy/hpe_plaster_blue_wall_color_tga_20049834.vtex", "materials/default/default_normal_tga_7be39f77.vtex"), None),
    ("Diner", ("materials/models/props/de_train/hr_train_s2/train_floors/train_floor_vinyl_checker_01_color_psd_84993afc.vtex", "materials/models/props/de_train/hr_train_s2/train_floors/train_floor_vinyl_checker_01_normal_psd_11886b8e.vtex"),
        ("materials/de_overpass/concrete/painted_concrete_1_blue_color_tga_8aee7234.vtex", "materials/de_overpass/concrete/painted_concrete_1_normal_tga_dcf7b524.vtex"), None),
    ("School", ("materials/models/props/de_train/hr_train_s2/train_floors/train_floor_vinyl_checker_01_white_color_psd_e7fe8479.vtex", "materials/models/props/de_train/hr_train_s2/train_floors/train_floor_vinyl_checker_01_normal_psd_11886b8e.vtex"),
        ("materials/de_overpass/concrete/painted_concrete_1_green_color_tga_18c7ab59.vtex", "materials/de_overpass/concrete/painted_concrete_1_normal_tga_34b3f5bb.vtex"), None),
    ("Warehouse", ("materials/de_train/hr_train_s2/concrete/hrts2_concrete_floor_01_color_psd_f49973d2.vtex", "materials/de_train/hr_train_s2/concrete/hrts2_concrete_floor_01_normal_psd_c7d1c06.vtex"),
        ("materials/de_train/hr_train_s2/metal/hrts2_metal_panelling_01_color_psd_9fa4ffb0.vtex", "materials/de_train/hr_train_s2/metal/hrts2_metal_panelling_01_normal_psd_a3869d5.vtex"), None),
    ("Gym", ("materials/ar_baggage/baggage_rubber_floor_dots_01_color_psd_a316a9fd.vtex", "materials/ar_baggage/baggage_rubber_floor_dots_01_normal_psd_32848ac4.vtex"),
        ("materials/de_overpass/concrete/painted_concrete_1_red_color_tga_5c5d3bc0.vtex", "materials/de_overpass/concrete/painted_concrete_1_normal_tga_34b3f5bb.vtex"), None),
    ("Chrome", ("materials/metal/hr_metal/hr_metal_duct_001_color_psd_9f80d036.vtex", "materials/metal/hr_metal/hr_metal_duct_001_normals_normal_psd_1047c179.vtex"),
        ("materials/metal/hr_metal/hr_metal_corrugated_002b_color_psd_940342d3.vtex", "materials/metal/hr_metal/hr_metal_corrugated_001_normal_psd_952e707.vtex"), (0.85, 0.92, 1.0)),
    ("Neon", ("materials/de_overpass/tile/tile_floor_2a_color_tga_d6412ede.vtex", "materials/de_overpass/tile/tile_floor_2a_normal_tga_68dfee15.vtex"),
        ("materials/de_overpass/tile/ceramic_subway_tile_1_psd_7b6d684.vtex", "materials/de_overpass/tile/ceramic_subway_tile_1_normal_tga_5950d5b2.vtex"), (1.0, 0.35, 0.9)),
    ("Toxic", ("materials/de_overpass/construction/gravel_mud_blend_1_color_tga_8e29068a.vtex", "materials/de_overpass/construction/gravel_mud_blend_1_normal_tga_401e9d49.vtex"),
        ("materials/de_train/trainyard_metalwall04_color_tga_16f37f47.vtex", "materials/de_train/trainyard_metalwall04_normal_tga_77c4ec57.vtex"), (0.55, 1.0, 0.35)),
    ("Blood", ("materials/de_mirage/marble/de_mirage_marble_01_color_psd_7342b537.vtex", "materials/de_mirage/marble/de_mirage_marble_01_normal_psd_8f926943.vtex"),
        ("materials/de_inferno/brick/inferno_brick_02_color_tga_3a6a1bbf.vtex", "materials/de_inferno/brick/inferno_brick_02_normal_tga_10184268.vtex"), (1.0, 0.25, 0.25)),
    ("Candy", ("materials/tile/tile_int_02_color_psd_20512dff.vtex", "materials/default/default_normal_tga_7be39f77.vtex"),
        ("materials/shared_base/brick/brick_white_002_color_psd_cbb00a5a.vtex", "materials/shared_base/brick/brick_white_002_normal_psd_8018408d.vtex"), (1.0, 0.62, 0.86)),
    ("Ocean", ("materials/de_anubis/sand_ground01_color_tga_a1d2a89c.vtex", "materials/de_anubis/sand_ground01_nrm_normal_tga_7d5dcb8.vtex"),
        ("materials/de_overpass/tile/ceramic_subway_tile_1_psd_7b6d684.vtex", "materials/de_overpass/tile/ceramic_subway_tile_1_normal_tga_5950d5b2.vtex"), (0.45, 0.75, 1.0)),
    ("Midnight", ("materials/de_overpass/asphalt/asphalt_road_worn_01_color_tga_5ec865c7.vtex", "materials/de_overpass/asphalt/asphalt_road_worn_01_normal_tga_3dacc6c3.vtex"),
        ("materials/concrete/drainage_concreteceiling_01_color_tga_4bcb74c5.vtex", "materials/default/default_normal_tga_7be39f77.vtex"), (0.4, 0.45, 0.8)),
    ("Rose gold", ("materials/de_mirage/marble/de_mirage_marble_01_color_psd_7342b537.vtex", "materials/de_mirage/marble/de_mirage_marble_01_normal_psd_8f926943.vtex"),
        ("materials/metal/hr_metal/hr_metal_duct_001_color_psd_9f80d036.vtex", "materials/metal/hr_metal/hr_metal_duct_001_normals_normal_psd_1047c179.vtex"), (1.0, 0.74, 0.64)),
    ("Emerald", ("materials/de_mirage/marble/de_mirage_marble_01_color_psd_7342b537.vtex", "materials/de_mirage/marble/de_mirage_marble_01_normal_psd_8f926943.vtex"),
        ("materials/anubis/stone_floor02_color_tga_f14a4d2c.vtex", "materials/anubis/stone_floor02_nrm_normal_tga_7fee671d.vtex"), (0.45, 1.0, 0.62)),
    ("Sepia", ("materials/cs_italy/cobblestone/cobblestone_grass_blend_1_002_psd_b5e18fe2.vtex", "materials/cs_italy/cobblestone/cobblestone_grass_blend_1_normal_tga_3fdef1b5.vtex"),
        ("materials/de_inferno/brick/inferno_brick_02_color_tga_3a6a1bbf.vtex", "materials/de_inferno/brick/inferno_brick_02_normal_tga_10184268.vtex"), (0.92, 0.76, 0.56)),
    ("Ash", ("materials/de_overpass/construction/gravel_mud_blend_1_a_color_tga_fcbdc320.vtex", "materials/de_overpass/construction/gravel_mud_blend_1_a_normal_tga_fe75f4d9.vtex"),
        ("materials/de_ancient/hr_ancient_roof_stone_01_grey_color_tga_c34a1a7.vtex", "materials/de_ancient/hr_ancient_roof_stone_01_grey_normal_tga_a121a87c.vtex"), (0.5, 0.5, 0.52)),
]

THUMB_W, THUMB_H = 240, 120
SURF = 96


def decode(dirfile, entries, path):
    _, img = vtex.decode(vpk.extract(dirfile, entries[path + "_c"]))
    return img.convert("RGB")


def tinted(img, tint):
    if not tint:
        return img
    r, g, b = img.split()
    return Image.merge("RGB", [ch.point(lambda v, k=k: min(255, int(v * k))) for ch, k in zip((r, g, b), tint)])


def half(img, tint):
    # textura inteira em 240 px e o meio recortado: escala parecida entre temas
    img = img.resize((THUMB_W, THUMB_W), Image.LANCZOS)
    x = (THUMB_W - THUMB_W // 2) // 2
    y = (THUMB_W - THUMB_H) // 2
    return tinted(img.crop((x, y, x + THUMB_W // 2, y + THUMB_H)), tint)


def jpeg(img):
    b = io.BytesIO()
    img.save(b, "JPEG", quality=84)
    return b.getvalue()


def array(name, data):
    return f"\tinline constexpr std::uint8_t {name}[ ]{{ " + ", ".join(str(x) for x in data) + " };"


def main():
    dirfile = os.path.join(vpk.CS2, "pak01_dir.vpk")
    entries = vpk.entries(dirfile)
    for name, floor, wall, _ in THEMES:
        for p in (*floor, *wall):
            if p + "_c" not in entries:
                raise SystemExit(f"{name}: {p} nao existe no pak01")

    # superficies sem repeticao (chave = textura de cor + normal)
    surfaces, index_of, themes = [], {}, []
    for name, floor, wall, tint in THEMES:
        ids = []
        for role, s in (("floor", floor), ("walls", wall)):
            if s not in index_of:
                index_of[s] = len(surfaces)
                surfaces.append((f"{name} {role}", s))
            ids.append(index_of[s])
        themes.append((name, ids[0], ids[1], tint))

    images = {}
    for _, s in surfaces:
        images[s] = decode(dirfile, entries, s[0])

    theme_thumbs = []
    for name, floor, wall, tint in THEMES:
        im = Image.new("RGB", (THUMB_W, THUMB_H))
        im.paste(half(images[floor], tint), (0, 0))
        im.paste(half(images[wall], tint), (THUMB_W // 2, 0))
        ImageDraw.Draw(im).line([(THUMB_W // 2, 0), (THUMB_W // 2, THUMB_H)], fill=(18, 18, 22), width=2)
        theme_thumbs.append(jpeg(im))
    surface_thumbs = []
    for _, s in surfaces:
        surface_thumbs.append(jpeg(images[s].resize((SURF * 2, SURF * 2), Image.LANCZOS).crop((SURF // 2, SURF // 2, SURF // 2 + SURF, SURF // 2 + SURF))))

    t = ["#pragma once", "",
         "// World theme: GERADO por tools/world_themes/gen_themes.py (nao editar a mao).",
         "// Superficie = texturas do pak01: cor + normal/roughness (RG normal, B",
         "// roughness). Tema = superficie do chao + das paredes + tint (multiplica a",
         "// cor). Indices vao pro config: so ACRESCENTAR no fim.", "",
         "#include <array>", "", "namespace features::world::world_theme {", "",
         "\tstruct surface_textures", "\t{", "\t\tconst char* name;", "\t\tconst char* color;", "\t\tconst char* normal;", "\t};", "",
         f"\tinline constexpr std::array<surface_textures, {len(surfaces)}> k_surfaces{{ {{"]
    for label, s in surfaces:
        t.append(f'\t\t{{ "{label}", "{s[0]}", "{s[1]}" }},')
    t += ["\t} };", "",
          "\tstruct theme_entry", "\t{", "\t\tconst char* name;", "\t\tint floor;", "\t\tint wall;",
          "\t\tstd::array<float, 3> tint;", "\t};", "",
          f"\tinline constexpr std::array<theme_entry, {len(themes)}> k_themes{{ {{"]
    for name, f, w, tint in themes:
        tr = tint or (1.0, 1.0, 1.0)
        t.append(f'\t\t{{ "{name}", {f}, {w}, {{ {tr[0]:.2f}f, {tr[1]:.2f}f, {tr[2]:.2f}f }} }},')
    t += ["\t} };", "", "} // namespace features::world::world_theme", ""]
    open(TABLE, "w", newline="\n").write("\n".join(t))

    h = ["#pragma once", "",
         "// Miniaturas do world theme: tema = JPEG 240x120 (chao | parede, tint aplicado),",
         "// superficie = JPEG 96x96 (modo custom). GERADO por tools/world_themes/gen_themes.py;",
         "// mesma ordem de world_theme_table.hpp.", "",
         "#include <cstdint>", "#include <span>", "", "namespace rendering::world_theme_thumbs {", ""]
    for i, data in enumerate(theme_thumbs):
        h.append(array(f"k_theme_{i}", data))
    for i, data in enumerate(surface_thumbs):
        h.append(array(f"k_surface_{i}", data))
    h += ["", f"\tinline constexpr std::span<const std::uint8_t> k_thumbs[ {len(theme_thumbs)} ]{{"]
    h += [f"\t\tk_theme_{i}," for i in range(len(theme_thumbs))]
    h += ["\t};", "", f"\tinline constexpr std::span<const std::uint8_t> k_surface_thumbs[ {len(surface_thumbs)} ]{{"]
    h += [f"\t\tk_surface_{i}," for i in range(len(surface_thumbs))]
    h += ["\t};", "", "} // namespace rendering::world_theme_thumbs", ""]
    open(THUMBS, "w", newline="\n").write("\n".join(h))

    # folha pra conferir as miniaturas dos temas
    cols = 6
    sheet = Image.new("RGB", (THUMB_W * cols, (THUMB_H + 16) * ((len(theme_thumbs) + cols - 1) // cols)), (20, 20, 24))
    dr = ImageDraw.Draw(sheet)
    for i, data in enumerate(theme_thumbs):
        x, y = (i % cols) * THUMB_W, (i // cols) * (THUMB_H + 16)
        sheet.paste(Image.open(io.BytesIO(data)), (x, y))
        dr.text((x + 4, y + THUMB_H + 2), f"{i} {THEMES[i][0]}", fill=(230, 230, 230))
    sheet.save(os.path.join(HERE, "preview_sheet.jpg"), quality=85)
    print(len(themes), "themes,", len(surfaces), "surfaces,",
          sum(map(len, theme_thumbs)) + sum(map(len, surface_thumbs)), "bytes of thumbs")


if __name__ == "__main__":
    main()
