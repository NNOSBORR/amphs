"""Gera os "shader materials" (texturas de material animadas pelos ceus do
shader sky) -> project/core/features/world/shader_materials_table.hpp.

Por ceu embutido (ordem de sky_embedded::k_packs, ceu por ceu):
  * marcador: vtex_c minusculo 12 x (20+k) RGBA8888 sem mip, dimensao UNICA
    por slot. O preset do material aponta pra ele; na hora do draw o
    shader_textures.cpp reconhece o SRV pelo tamanho e entrega a textura do
    shader no lugar (iluminacao/UV/tipo de material continuam os do jogo);
  * miniatura JPEG 64x64 pro seletor do editor de materiais;
  * exposicao (1 - exp(-c * exp)) medida no render offline.

Uso: python make_shader_materials.py <pasta com tex_*.ppm> <saida do harness (linhas TEX)>
     (tests/run_sky_shader_tests.bat <pasta> hw tex > saida.txt)
Requer Pillow e o resourcecompiler do CS2 (Workshop Tools).
"""
import io
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys

from PIL import Image

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parents[1]                                       # cs2/amphs
sys.path.insert(0, str(ROOT / "tools/material_thumbs"))
import vpk   # noqa: E402
import vtex  # noqa: E402

CS2_ROOT = os.path.dirname(os.path.dirname(vpk.CS2))
CONTENT = os.path.join(CS2_ROOT, "content", "csgo_addons", "amphs_shader", "materials", "chams", "shader")
GAME_OUT = os.path.join(CS2_ROOT, "game", "csgo_addons", "amphs_shader", "materials", "chams", "shader")
RC = os.path.join(CS2_ROOT, "game", "bin", "win64", "resourcecompiler.exe")
PACKS = ROOT / "assets/sky_shaders"
ASSETS = ROOT / "assets/shader_markers"
HEADER = ROOT / "project/core/features/world/shader_materials_table.hpp"
ORDER = ASSETS / "order.txt"

MARKER_W = 12
MARKER_H0 = 20

VTEX = """<!-- dmx encoding keyvalues2_noids 1 format vtex 1 -->
"CDmeVtex"
{{
\t"m_inputTextureArray" "element_array"
\t[
\t\t"CDmeInputTexture"
\t\t{{
\t\t\t"m_name" "string" "SheetTexture"
\t\t\t"m_fileName" "string" "materials/chams/shader/{name}.png"
\t\t\t"m_colorSpace" "string" "srgb"
\t\t\t"m_typeString" "string" "2D"
\t\t\t"m_imageProcessorArray" "element_array"
\t\t\t[
\t\t\t]
\t\t}}
\t]
\t"m_outputTypeString" "string" "2D"
\t"m_outputFormat" "string" "RGBA8888"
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
\t\t\t"m_outputColorSpace" "string" "srgb"
\t\t}}
\t]
\t"m_vClamp" "vector3" "0 0 0"
\t"m_bNoLod" "bool" "1"
}}
"""


def sky_names(hlsl: str) -> list:
    names = {}
    for m in re.finditer(r"^// \[(\d+)\] (.+?)(?:\s+\(from .*)?$", hlsl, re.M):
        names[int(m.group(1))] = m.group(2).split("  (")[0].strip()
    return [names[i] for i in sorted(names)]


def best_square(img: Image.Image) -> Image.Image:
    # Quadrado mais "cheio" (brilho + contraste) entre 3 janelas do 2:1.
    w, h = img.size
    best, best_score = None, -1.0
    for x in (0, (w - h) // 2, w - h):
        crop = img.crop((x, 0, x + h, h))
        g = crop.convert("L").resize((32, 32))
        px = list(g.get_flattened_data()) if hasattr(g, "get_flattened_data") else list(g.getdata())
        mean = sum(px) / len(px)
        var = sum((p - mean) ** 2 for p in px) / len(px)
        score = mean + var ** 0.5
        if score > best_score:
            best, best_score = crop, score
    return best


def c_bytes(data: bytes) -> str:
    return ", ".join(str(b) for b in data)


def main() -> int:
    if len(sys.argv) < 3:
        print(__doc__)
        return 1
    img_dir = pathlib.Path(sys.argv[1])
    exposures = {}
    for line in open(sys.argv[2], encoding="utf-8", errors="ignore"):
        m = re.match(r"\s*TEX (\S+) (\d+) ([\d.]+)", line)
        if m:
            exposures[(m.group(1), int(m.group(2)))] = float(m.group(3))

    # pack index = ordem do embed.py (glob ordenado) = ordem de sky_embedded::k_packs.
    # Ordem dos SLOTS = assets/shader_markers/order.txt (estavel): o que ja existe mantem o
    # numero; ceu/material novo entra no FIM (antes, ceu novo empurrava todos os materiais e
    # quebrava config salva: id do chams 256+N, ajuste do shader, skin, preset sky_NN).
    available = {}
    for pack_index, js in enumerate(sorted(PACKS.glob("*.json"))):
        meta = json.loads(js.read_text(encoding="utf-8"))
        names = sky_names(js.with_suffix(".hlsl").read_text(encoding="utf-8"))
        for sky, name in enumerate(names):
            available[(meta["id"], sky)] = dict(pack=pack_index, pack_id=meta["id"], sky=sky, name=name,
                                                square=meta.get("type") == "material")
    order = []
    if ORDER.exists():
        for line in ORDER.read_text(encoding="utf-8").splitlines():
            line = line.strip()
            if line and not line.startswith("#"):
                pack_id, sky = line.rsplit(" ", 1)
                order.append((pack_id, int(sky)))
    missing = [k for k in order if k not in available]
    if missing:
        print(f"[materials] order.txt cita shader que sumiu: {missing} (nao reordenar; restaure o pack)", file=sys.stderr)
        return 1
    # novos: ceus antes de materiais, na ordem dos packs
    fresh = sorted((k for k in available if k not in order), key=lambda k: (available[k]["square"], available[k]["pack"], k[1]))
    order += fresh
    if fresh:
        print(f"[materials] {len(fresh)} slot(s) novo(s) no fim: {fresh}")
    slots = []
    for key in order:
        if key not in exposures:
            print(f"[materials] sem render/exposicao para {key}", file=sys.stderr)
            return 1
        slots.append(dict(available[key], exposure=exposures[key]))
    head = [l for l in (ORDER.read_text(encoding="utf-8").splitlines() if ORDER.exists() else []) if l.startswith("#")]
    ORDER.write_text("\n".join(head + [f"{p} {k}" for p, k in order]) + "\n", encoding="utf-8", newline="\n")

    os.makedirs(CONTENT, exist_ok=True)
    ASSETS.mkdir(parents=True, exist_ok=True)
    for k, s in enumerate(slots):
        name = f"sky_{k:02d}"
        s["file"] = name
        Image.new("RGBA", (MARKER_W, MARKER_H0 + k), (28, 28, 32, 255)).save(os.path.join(CONTENT, name + ".png"))
        with open(os.path.join(CONTENT, name + ".vtex"), "w", newline="\n") as f:
            f.write(VTEX.format(name=name))
    r = subprocess.run([RC, "-nop4", "-game", vpk.CS2, "-i", os.path.join(CONTENT, "*.vtex")],
                       cwd=os.path.dirname(RC), capture_output=True, text=True, errors="ignore")
    if r.returncode != 0:
        print(r.stdout[-2000:], r.stderr[-2000:], file=sys.stderr)
        return 1
    for k, s in enumerate(slots):
        src = os.path.join(GAME_OUT, s["file"] + ".vtex_c")
        t = vtex.info(open(src, "rb").read())
        assert (t["w"], t["h"], t["mips"]) == (MARKER_W, MARKER_H0 + k, 1), (s["file"], t)
        shutil.copyfile(src, ASSETS / (s["file"] + ".vtex_c"))

        img = Image.open(img_dir / f"tex_{s['pack_id']}_{s['sky']}.ppm").convert("RGB")
        thumb = best_square(img).resize((64, 64), Image.LANCZOS)
        buf = io.BytesIO()
        thumb.save(buf, "JPEG", quality=88)
        s["thumb"] = buf.getvalue()
    print(f"[materials] {len(slots)} slots, fmt {t['fmt']}")

    lines = [
        "#pragma once",
        "// GERADO por tools/skyshader/make_shader_materials.py - nao editar a mao.",
        "// Shader materials: ceus do shader sky como textura de material animada.",
        "// Marcador 12 x (20+k) RGBA8888 sem mip por slot (assets/shader_markers);",
        "// shader_textures.cpp troca o SRV dele pela textura renderizada ao vivo.",
        "#include <cstdint>",
        "#include <cstddef>",
        "#include <span>",
        "#pragma clang diagnostic push",
        '#pragma clang diagnostic ignored "-Wc23-extensions"',
        "namespace features::world::shader_materials {",
        f"inline constexpr int k_marker_w{{ {MARKER_W} }};",
        f"inline constexpr int k_marker_h0{{ {MARKER_H0} }};",
    ]
    for s in slots:
        lines.append(f"inline constexpr unsigned char {s['file']}_vtex[] = {{")
        lines.append(f'#embed "../../../../assets/shader_markers/{s["file"]}.vtex_c"')
        lines.append("};")
        lines.append(f"inline constexpr std::uint8_t {s['file']}_thumb[] = {{ {c_bytes(s['thumb'])} }};")
    lines += [
        "struct slot",
        "{",
        "    const char* label;      // nome no seletor",
        "    const char* path;       // caminho do recurso no material (g_tColor)",
        "    const char* file;       // nome do vtex_c gravado em csgo/materials/chams/shader",
        "    const unsigned char* vtex;",
        "    std::size_t vtex_size;",
        "    int pack;               // indice em sky_embedded::k_packs",
        "    int sky;                // valor do slider \"sky\" (Param(0))",
        "    float exposure;         // ceu: 1 - exp(-c * exposure); material: ganho linear",
        "    bool square;            // material (512x512, UV direta) x ceu (512x256 equiretangular)",
        "    std::span<const std::uint8_t> thumb;",
        "};",
        "inline constexpr slot k_slots[]{",
    ]
    for s in slots:
        label = s["name"].replace('"', "'").lower()
        lines.append(f'    {{ "{label}", "materials/chams/shader/{s["file"]}.vtex", "{s["file"]}.vtex_c", {s["file"]}_vtex, sizeof( {s["file"]}_vtex ), '
                     f'{s["pack"]}, {s["sky"]}, {s["exposure"]:.4f}f, {"true" if s["square"] else "false"}, {s["file"]}_thumb }},')
    lines += ["};", "inline constexpr int k_slot_count{ static_cast< int >( std::size( k_slots ) ) };",
              "} // namespace features::world::shader_materials", "#pragma clang diagnostic pop", ""]
    HEADER.write_text("\n".join(lines), encoding="utf-8", newline="\n")
    print("wrote", HEADER)
    return 0


if __name__ == "__main__":
    sys.exit(main())
