"""Gera assets/sky_shaders/amphs_materials.hlsl (+ .json):
  tools/skyshader/materials_base.hlsl (materiais 0..16, escritos a mao)
  + materiais Starline do lony (tools/skyshader/starline_materials/*.hlsl|json,
    vindos do shaders.zip) convertidos: nomes globais com prefixo, Param(i)
    vira o default do json (cru), Palette/Primary/Secondary viram a paleta
    MP_* da base, Evaluate(uv, t) vira <PFX>_Evaluate.
  + dispatcher EvaluateMaterial(uv, t) pelo slider "Material".

Depois: tests/run_sky_shader_tests.bat <dir> hw tex > saida.txt,
tools/skyshader/embed.py e tools/skyshader/make_shader_materials.py.
"""
import json
import pathlib
import re
import sys

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(HERE))
from convert_skyrender import top_level_names, prefix_names  # noqa: E402

BASE = HERE / "materials_base.hlsl"
SRC = HERE / "starline_materials"
OUT = ROOT / "assets/sky_shaders"

# Base: (nome da secao, funcao), na ordem dos "// [N]" da materials_base.hlsl.
BASE_ENTRIES = [
    ("Hex Pulse", "M_HexPulse"), ("Lava", "M_Lava"), ("Circuit", "M_Circuit"), ("Marble", "M_Marble"),
    ("Plasma", "M_Plasma"), ("Holo Foil", "M_HoloFoil"), ("Electric", "M_Electric"),
    ("Galaxy Swirl", "M_GalaxySwirl"), ("Damascus", "M_Damascus"), ("Liquid Chrome", "M_LiquidChrome"),
    ("Digital Rain", "M_DigitalRain"), ("Fire", "M_Fire"), ("Caustics", "M_Caustics"),
    ("Neon Grid", "M_NeonGrid"), ("Fractal Pyramid", "FP_Evaluate"), ("Opal", "M_Opal"), ("Pulse", "M_Pulse"),
]

# Starline (lony): (prefixo, arquivo sem extensao, nome no menu)
STARLINE = [
    ("SCB", "cinematic_blackhole", "Cinematic Black Hole"),
    ("SCG", "cosmic_glow_marcher", "Cosmic Glow"),
    ("SFV", "fire_vortex", "Fire Vortex"),
    ("SGA", "gargantua", "Gargantua Disk"),
    ("SKB", "kerr_blackhole", "Kerr Black Hole"),
    ("SSB", "schwarzschild_blackhole", "Schwarzschild"),
    ("SSN", "star_nest", "Star Nest"),
    ("SSW", "synthwave_sunset", "Synthwave Sunset"),
    ("SUW", "universe_within", "Universe Within"),
    ("SVN", "volumetric_nebula", "Volumetric Nebula"),
    ("SFS", "gemini-code-1789346989566", "Fractal Sky"),
]

# O "gemini-code" do zip chama EvaluateSky sem defini-lo (nem o Starline
# compilava): o ceu dele e' o Fractal Pyramid visto de dentro da orbita.
GEMINI_FIX = """
// amphs: EvaluateSky que faltava no original (camera em orbita do fractal).
float3 EvaluateSky(float3 direction, float time)
{
    float3 ro = float3(0.0, 0.0, -50.0);
    ro.xz = Rotate2D(ro.xz, time * 0.3);
    float3 cf = normalize(-ro);
    float3 cs = normalize(cross(cf, float3(0.0, 1.0, 0.0)));
    float3 cu = normalize(cross(cf, cs));
    float3 rd = normalize(cf + (direction.y * cs + direction.z * cu) * 0.35);   // ~40 graus: fractal enche a textura
    return RaymarchFractal(ro, rd, time, 1.5, 1.0).rgb;
}
"""


def convert(pfx: str, stem: str) -> str:
    text = (SRC / f"{stem}.hlsl").read_text(encoding="utf-8").replace("\r\n", "\n")
    if text.startswith("﻿"):
        text = text[1:]
    meta = json.loads((SRC / f"{stem}.json").read_text(encoding="utf-8"))
    if stem.startswith("gemini-code"):
        at = text.index("// Einstiegspunkt")
        text = text[:at] + GEMINI_FIX + "\n" + text[at:]
    names = top_level_names(text) | {"Evaluate"}
    # PI/TAU sao reservados pro prelude do skyrender, mas aqui cada shader declara os seus.
    names |= {n for n in ("PI", "TAU") if re.search(rf"(static\s+const\s+float\s+{n}|#\s*define\s+{n})", text)}
    body = prefix_names(text, pfx, names)
    body = re.sub(r"(?<![\w.])Param\s*\(", f"{pfx}_Param(", body)
    body = re.sub(r"(?<![\w.])Palette\s*\(", "MP_Palette(", body)
    body = re.sub(r"(?<![\w.])Primary\b", "MP_Primary", body)
    body = re.sub(r"(?<![\w.])Secondary\b", "MP_Secondary", body)
    defaults = [float(p.get("default", 0.0)) for p in meta.get("parameters", [])]
    lines = [f"float {pfx}_Param(int i)", "{"]
    for i, v in enumerate(defaults[:8]):
        lines.append(f"    if (i == {i}) return {v:.6f};")
    lines += ["    return 0.0;", "}", ""]
    return "\n".join(lines) + body.rstrip() + "\n"


def main() -> int:
    base = BASE.read_text(encoding="utf-8").replace("\r\n", "\n")
    for i, (name, _) in enumerate(BASE_ENTRIES):
        assert f"// [{i}] {name}" in base, f"secao [{i}] {name} faltando na base"
    parts = [base.rstrip() + "\n"]
    entries = list(BASE_ENTRIES)
    for pfx, stem, name in STARLINE:
        i = len(entries)
        parts.append("\n// =============================================================================\n")
        parts.append(f"// [{i}] {name}  (Starline material do lony: {stem}.hlsl)\n")
        parts.append("// =============================================================================\n")
        parts.append(convert(pfx, stem))
        entries.append((name, f"{pfx}_Evaluate"))
    parts.append("\n// =============================================================================\n// Dispatcher\n"
                 "// =============================================================================\n")
    parts.append("float4 EvaluateMaterial(float2 uv, float time)\n{\n    int m = (int)round(Param(0));\n")
    for i, (_, fn) in enumerate(entries):
        parts.append(f"    [branch] if (m == {i}) return {fn}(uv, time);\n")
    parts.append("    return float4(0.0, 0.0, 0.0, 1.0);\n}\n")
    (OUT / "amphs_materials.hlsl").write_text("".join(parts), encoding="utf-8", newline="\n")

    meta = {
        "version": 1, "type": "material", "id": "amphs_materials", "name": "amphs materials",
        "resolution": 1024, "animated": True,
        "parameters": [{"id": "sky", "label": f"Material (0-{len(entries) - 1})", "min": 0, "max": len(entries) - 1, "default": 0}],
    }
    (OUT / "amphs_materials.json").write_text(json.dumps(meta, indent=2) + "\n", encoding="utf-8", newline="\n")
    print(f"[materials] {len(entries)} materiais ({len(BASE_ENTRIES)} base + {len(STARLINE)} Starline)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
