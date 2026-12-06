"""Pacote HQ das texturas de material (visuals > materials).

Problema: varias texturas do VPK que os presets/seletor usam vem SEM mipmaps
(tile_* com flag NO_LOD, paintkits BC7 de 1 mip, dev/*): no boneco longe serrilham
e "pixelam". Aqui cada uma e decodificada do pak01, desblocada (blur leve contra o
bloco BC1), redimensionada com Lanczos SEM quebrar a emenda (resize do tile 3x3 e
recorte do meio) e recompilada pelo resourcecompiler com cadeia de mips (Box).

Saida:
  content/csgo_addons/amphs_hq/materials/chams/hq/<nome>.png + .vtex  (fonte)
  assets/hq/<nome>.vtex_c                                             (embutido)
  project/core/systems/impl/hq_textures_blobs.hpp                     (#embed + tabela)

A DLL grava os vtex_c em csgo/materials/chams/hq/ e o material_presets troca o
caminho do VPK pelo HQ so na hora de emitir pro engine (arquivo do preset nao muda).

uso: python make_hq.py            (precisa Pillow + numpy + lz4; CS2 em vpk.CS2)
"""
import os
import sys
import shutil
import subprocess

import numpy as np
from PIL import Image, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "material_thumbs"))
import vpk  # noqa: E402
import vtex  # noqa: E402

ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
# vpk.CS2 = .../game/csgo
CS2_ROOT = os.path.dirname(os.path.dirname(vpk.CS2))
CONTENT = os.path.join(CS2_ROOT, "content", "csgo_addons", "amphs_hq", "materials", "chams", "hq")
GAME_OUT = os.path.join(CS2_ROOT, "game", "csgo_addons", "amphs_hq", "materials", "chams", "hq")
RC = os.path.join(CS2_ROOT, "game", "bin", "win64", "resourcecompiler.exe")
ASSETS = os.path.join(ROOT, "assets", "hq")
HEADER = os.path.join(ROOT, "project", "core", "systems", "impl", "hq_textures_blobs.hpp")

T = "materials/particle/tile/"
PK = "items/assets/paintkits/"
# (caminho no VPK sem .vtex, nome HQ, tamanho alvo (w, h) ou None = mesmo, formato)
# DXT1 = sem alpha, DXT5 = alpha util (particulas/aditivos), BC7 = paintkit (cor fina)
ITEMS = [
    (T + "tile_clouds_01", "clouds_01", (512, 512), "DXT1"),
    (T + "tile_clouds_02", "clouds_02", (512, 512), "DXT1"),
    (T + "tile_noise_plasma", "noise_plasma", (512, 512), "DXT1"),
    (T + "tile_noise_01", "noise_veins", (1024, 1024), "DXT1"),
    (T + "tile_noise_cellular", "noise_cellular", (512, 512), "DXT1"),
    (T + "tile_noise_cellular_painted", "noise_cellular_painted", (512, 512), "DXT1"),
    (T + "tile_noise_cellular_painted_darkseer", "noise_rock", (512, 512), "DXT1"),
    (T + "tile_noise_gaussian", "noise_gaussian", (512, 512), "DXT1"),
    (T + "tile_digital", "digital", (1024, 1024), "DXT1"),
    (T + "tile_electric_01", "electric", (1024, 1024), "DXT1"),
    (T + "tile_beam_hollow", "beam_hollow", None, "DXT1"),
    (T + "tile_beam_squigly", "beam_squigly", None, "DXT5"),
    ("materials/particle/flames/beam_flame", "beam_flame", (512, 1024), "DXT5"),
    ("materials/dev/film_grain_noise_tga_ee035d08", "film_grain", (512, 512), "DXT1"),
    ("materials/dev/replay_noise_color_psd_8d05cbbe", "replay_noise", None, "DXT1"),
    ("materials/dev/rain_ripples", "rain_ripples", (512, 512), "DXT5"),
    ("materials/dev/snow_sparkle", "snow_sparkle", (512, 512), "DXT5"),
    ("materials/dev/water_droplets", "water_droplets", (512, 512), "DXT5"),
    ("materials/dev/water_waves", "water_waves", (512, 512), "DXT5"),
    (PK + "set_graphic_design/ht_peaks_rainbow_overlay_texture_psd_5a1e4050", "holo_swirl", (512, 512), "BC7"),
    (PK + "set_realism_camo/aq_titanium_rainbow_albedo_texture_psd_e57f4f8e", "titanium", (512, 512), "BC7"),
    (PK + "set_realism_camo/aq_titanium_rainbow_color_ramp_psd_61f31dfd", "titanium_ramp", (512, 512), "BC7"),
    (PK + "set_realism_camo/aq_titanium_rainbow_color_ramp_psd_6bf6face", "titanium_ramp_2", (512, 512), "BC7"),
    (PK + "workshop/example_anodized_air_tga_9f54bfc1", "anodized_rings", (512, 512), "BC7"),
    (PK + "workshop/example_anodized_multi_tga_7c6dd643", "anodized_hex", None, "BC7"),
    ("materials/effects/squares_glitter_color_psd_8d090324", "glitter", None, "BC7"),
]

VTEX = """<!-- dmx encoding keyvalues2_noids 1 format vtex 1 -->
"CDmeVtex"
{{
\t"m_inputTextureArray" "element_array"
\t[
\t\t"CDmeInputTexture"
\t\t{{
\t\t\t"m_name" "string" "SheetTexture"
\t\t\t"m_fileName" "string" "materials/chams/hq/{name}.png"
\t\t\t"m_colorSpace" "string" "srgb"
\t\t\t"m_typeString" "string" "2D"
\t\t\t"m_imageProcessorArray" "element_array"
\t\t\t[
\t\t\t]
\t\t}}
\t]
\t"m_outputTypeString" "string" "2D"
\t"m_outputFormat" "string" "{fmt}"
\t"m_outputClearColor" "vector4" "0 0 0 0"
\t"m_nOutputMinDimension" "int" "0"
\t"m_nOutputMaxDimension" "int" "0"
\t"m_textureOutputChannelArray" "element_array"
\t[
\t\t"CDmeTextureOutputChannel"
\t\t{{
\t\t\t"m_inputTextureArray" "string_array"
\t\t\t[
\t\t\t\t"SheetTexture"
\t\t\t]
\t\t\t"m_srcChannels" "string" "rgba"
\t\t\t"m_dstChannels" "string" "rgba"
\t\t\t"m_mipAlgorithm" "CDmeImageProcessor"
\t\t\t{{
\t\t\t\t"m_algorithm" "string" "Box"
\t\t\t\t"m_stringArg" "string" ""
\t\t\t\t"m_vFloat4Arg" "vector4" "0 0 0 0"
\t\t\t}}
\t\t\t"m_outputColorSpace" "string" "srgb"
\t\t}}
\t]
\t"m_vClamp" "vector3" "0 0 0"
\t"m_bNoLod" "bool" "0"
}}
"""


def remaster(img, fmt_src, target):
    """img RGBA -> RGBA no tamanho alvo, emenda preservada."""
    w, h = img.size
    tw, th = target or (w, h)
    # BC1/BC3 (fmt 1/2/4): o bloco 4x4 aparece ao ampliar; blur so o bastante pra sumir
    radius = 0.75 if fmt_src in (1, 2, 4) and (tw > w or th > h) else 0.0
    tile = Image.new("RGBA", (w * 3, h * 3))
    for y in range(3):
        for x in range(3):
            tile.paste(img, (x * w, y * h))
    if radius:
        tile = tile.filter(ImageFilter.GaussianBlur(radius))
    big = tile.resize((tw * 3, th * 3), Image.LANCZOS)
    return big.crop((tw, th, tw * 2, th * 2))


def main():
    os.makedirs(CONTENT, exist_ok=True)
    os.makedirs(ASSETS, exist_ok=True)
    d = os.path.join(vpk.CS2, "pak01_dir.vpk")
    e = vpk.entries(d)
    for path, name, target, fmt in ITEMS:
        t, img = vtex.decode(vpk.extract(d, e[path + ".vtex_c"]))
        out = remaster(img.convert("RGBA"), t["fmt"], target)
        if fmt == "DXT1":
            out = out.convert("RGB")
        out.save(os.path.join(CONTENT, name + ".png"))
        with open(os.path.join(CONTENT, name + ".vtex"), "w", newline="\n") as f:
            f.write(VTEX.format(name=name, fmt=fmt))
        print(f"{name:24s} {img.size} fmt {t['fmt']} mips {t['mips']} -> {out.size} {fmt}")

    r = subprocess.run([RC, "-nop4", "-game", vpk.CS2,
                        "-i", os.path.join(CONTENT, "*.vtex")], cwd=os.path.dirname(RC),
                       capture_output=True, text=True, errors="ignore")
    print([l for l in r.stdout.splitlines() if "OK:" in l or "ERROR" in l][-3:])

    rows = []
    total = 0
    for path, name, _, _ in ITEMS:
        src = os.path.join(GAME_OUT, name + ".vtex_c")
        t, img = vtex.decode(open(src, "rb").read())
        assert t["mips"] > 1, (name, t["mips"])
        shutil.copyfile(src, os.path.join(ASSETS, name + ".vtex_c"))
        size = os.path.getsize(src)
        total += size
        rows.append((path, name, size))
    print(f"total {total / 1024 / 1024:.2f} MB")

    lines = ["#pragma once",
             "// GERADO por tools/hq_textures/make_hq.py — nao editar a mao.",
             "// Texturas do VPK sem mipmaps (pixelavam nos chams) remasterizadas com mips.",
             "// A DLL grava em csgo/materials/chams/hq/ (prepare_hq em materials.cpp) e",
             "// material_presets::hq_texture troca o caminho do VPK pelo HQ no emit.",
             "#pragma clang diagnostic push",
             '#pragma clang diagnostic ignored "-Wc23-extensions"',
             "namespace systems::detail::hq_blobs {"]
    for _, name, _ in rows:
        lines += [f"inline constexpr unsigned char {name}[] = {{",
                  f'#embed "../../../../assets/hq/{name}.vtex_c"', "};"]
    lines += ["struct entry { const char* vpk; const char* hq; const char* file; const unsigned char* data; unsigned long long size; };",
              "inline constexpr entry k_entries[]{"]
    for path, name, _ in rows:
        lines.append(f'\t{{ "{path}.vtex", "materials/chams/hq/{name}.vtex", "{name}.vtex_c", {name}, sizeof( {name} ) }},')
    lines += ["};", "} // namespace systems::detail::hq_blobs", "#pragma clang diagnostic pop", ""]
    with open(HEADER, "w", newline="\n") as f:
        f.write("\n".join(lines))
    print("wrote", HEADER)


if __name__ == "__main__":
    main()
