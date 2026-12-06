"""Converte os ceus do skyrender (tools/skyrender/shaders, os do antigo
"animated skybox" em flipbook) num pack do shader sky:
assets/sky_shaders/amphs_skies.json + .hlsl.

Cada shader do skyrender e' um mainImage(fragColor, fragCoord) sobre o
panorama equiretangular, animado por iLoop (0..1). O adaptador transforma a
direcao do pixel no MESMO fragCoord do bake (skyDir/skyDirFrag identicos ao
skyrender.cpp), entao o ceu sai igual ao flipbook — so que avaliado ao vivo,
com iLoop = frac(tempo / duracao do ciclo).

Nomes globais de cada shader ganham prefixo (todos convivem num .hlsl so).
Rodar depois de editar um shader do skyrender; depois tools/skyshader/embed.py.
"""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]          # cs2/amphs
SRC = ROOT / "tools/skyrender/shaders"
OUT = ROOT / "assets/sky_shaders"

# (prefixo, arquivo, nome no menu, ciclo em segundos ao 1x, defines extras)
# Ciclos = quadros do set antigo / 30 fps (storm 240, aurora 180, resto 120).
SKIES = [
    ("STO", "storm.hlsl", "Storm", 8.0, {"STORM_STEPS": "28", "STORM_SHADOW_TAPS": "1"}),   # bake 56/3: 200 ms ao vivo
    ("BOR", "boreal.hlsl", "Aurora Borealis", 6.0, {}),
    ("GAR", "gargantua2.hlsl", "Gargantua", 4.0, {"GARGANTUA_AA": "1"}),   # bake usava 2x2 SSAA
    ("PVX", "purple_vortex.hlsl", "Purple Vortex", 4.0, {}),
    ("AVX", "abstract_vortex.hlsl", "Abstract Vortex", 4.0, {}),
    ("SHA", "sharingan.hlsl", "Sharingan", 4.0, {}),
    ("SIN", "singularity.hlsl", "Singularity", 4.0, {}),
    ("NEB", "nebula.hlsl", "Nebula", 4.0, {}),
    ("VTX", "vortex.hlsl", "Vortex", 4.0, {}),
    ("BHO", "blackhole.hlsl", "Black Hole", 4.0, {}),
    ("CYB", "cyberwave.hlsl", "Cyberwave", 4.0, {}),
    ("PRI", "prism_vortex.hlsl", "Prism Vortex", 4.0, {}),
    ("ROS", "rose_warp.hlsl", "Rose Warp", 4.0, {}),
]

# Vem do adaptador (prelude do skyrender), nunca renomear.
RESERVED = {"iTime", "iLoop", "iResolution", "iFrame", "iFrameCount", "iMouse", "TAU", "PI",
            "skyDir", "skyDirFrag", "vec2", "vec3", "vec4", "ivec2", "ivec3", "ivec4", "bvec2", "bvec3",
            "mat2", "mat3", "mat4", "fract", "mix", "mod", "inversesqrt"}
KEYWORDS = {"return", "if", "else", "for", "while", "do", "break", "continue", "discard", "switch", "case",
            "default", "true", "false", "in", "out", "inout", "static", "const", "uniform", "struct"}

TYPE = r"(?:void|bool|int|uint|half|float|double|vec[234]|ivec[234]|bvec[234]|mat[234]|(?:bool|int|uint|half|float|double)[1-4](?:x[1-4])?|[A-Z]\w*)"
DECL = re.compile(r"^\s*(?:(?:static|const|inline|precise)\s+)*" + TYPE + r"\s+([A-Za-z_]\w*)\s*(\(|=|;|\[|,)")
DEFINE = re.compile(r"^\s*#\s*(?:define|ifndef|ifdef|undef)\s+([A-Za-z_]\w*)")
STRUCT = re.compile(r"^\s*struct\s+([A-Za-z_]\w*)")


def strip_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", lambda m: re.sub(r"[^\n]", " ", m.group()), text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def top_level_names(text: str) -> set:
    names = set()
    depth = 0
    for line in strip_comments(text).splitlines():
        if depth == 0:
            for rx in (DEFINE, STRUCT, DECL):
                m = rx.match(line)
                if m:
                    names.add(m.group(1))
                    break
        depth += line.count("{") - line.count("}")
        depth = max(depth, 0)
    return {n for n in names if n not in RESERVED and n not in KEYWORDS}


def prefix_names(text: str, prefix: str, names: set) -> str:
    if not names:
        return text
    rx = re.compile(r"(?<![\w.])(" + "|".join(sorted(map(re.escape, names), key=len, reverse=True)) + r")\b")
    return rx.sub(lambda m: f"{prefix}_{m.group(1)}", text)


PRELUDE = r"""// =============================================================================
// amphs skies: os ceus do antigo "animated skybox" (tools/skyrender) como pack
// do shader sky. GERADO por tools/skyshader/convert_skyrender.py - nao editar;
// editar o shader em tools/skyrender/shaders e rodar o conversor + embed.py.
// Creditos/licencas de cada ceu: tools/skyrender/shaders/*.LICENSE.md.
// =============================================================================

#define vec2 float2
#define vec3 float3
#define vec4 float4
#define ivec2 int2
#define ivec3 int3
#define ivec4 int4
#define bvec2 bool2
#define bvec3 bool3
#define mat2 float2x2
#define mat3 float3x3
#define mat4 float4x4
#define fract frac
#define mix lerp
#define mod(x,y) ((x)-(y)*floor((x)/(y)))
#define inversesqrt rsqrt
#define TAU 6.28318530718
#define PI  3.14159265359

// "Uniforms" do skyrender, preenchidos por SR_Begin a cada pixel.
static float  iTime       = 0.0;
static float  iLoop       = 0.0;
static float3 iResolution = float3(4096.0, 2048.0, 1.0);
static float  iFrameCount = 120.0;
static float  iFrame      = 0.0;
static float4 iMouse      = float4(0.0, 0.0, 0.0, 0.0);

// Mesma projecao do skyrender.cpp (u -> longitude, v -> latitude, Z-up).
float3 skyDir(float2 uv)
{
    float lon = (uv.x * 2.0 - 1.0) * PI;
    float lat = (0.5 - uv.y) * PI;
    float cl = cos(lat);
    return float3(cl * cos(lon), cl * sin(lon), sin(lat));
}

float3 skyDirFrag(float2 fragCoord)
{
    return skyDir(float2(fragCoord.x / iResolution.x, 1.0 - fragCoord.y / iResolution.y));
}

// Direcao -> fragCoord do bake (inversa exata do skyDirFrag).
float2 SR_Begin(float3 d, float time, float cycle)
{
    float c = max(cycle, 0.05);
    iTime = time;
    iLoop = frac(time / c);
    iFrame = floor(iLoop * iFrameCount);
    float res = clamp(Frame.y * 2.0, 1024.0, 4096.0);
    iResolution = float3(res * 2.0, res, 1.0);
    float u = atan2(d.y, d.x) / TAU + 0.5;
    float v = 0.5 - asin(clamp(d.z, -1.0, 1.0)) / PI;
    return float2(u * iResolution.x, (1.0 - v) * iResolution.y);
}

// Slider 0..1 com 0.5 = valor original.
float SR_Slider(int slot, float mn, float df, float mx)
{
    float s = saturate(Param(slot));
    return (s < 0.5) ? lerp(mn, df, s * 2.0) : lerp(df, mx, (s - 0.5) * 2.0);
}
"""


def main() -> int:
    parts = [PRELUDE]
    for i, (pfx, fname, name, cycle, defines) in enumerate(SKIES):
        text = (SRC / fname).read_text(encoding="utf-8").replace("\r\n", "\n")
        if text.startswith("﻿"):
            text = text[1:]
        names = top_level_names(text) | {"mainImage"}
        body = prefix_names(text, pfx, names)
        parts.append("\n// =============================================================================\n")
        parts.append(f"// [{i}] {name}  (from {fname})\n")
        parts.append("// =============================================================================\n")
        for k, v in defines.items():
            parts.append(f"#define {pfx}_{k} {v}\n")
        parts.append(body.rstrip() + "\n")
        parts.append(f"""
float3 {pfx}_EvaluateSky(float3 direction, float time)
{{
    float2 fc = SR_Begin(direction, time, {cycle:.4f} * SR_Slider(2, 0.25, 1.0, 4.0));
    float4 color = float4(0.0, 0.0, 0.0, 1.0);
    {pfx}_mainImage(color, fc);
    return max(color.rgb, 0.0);
}}
""")
    parts.append("\n// =============================================================================\n")
    parts.append("// Dispatcher: slider \"Sky\" escolhe o ceu; 1 = brilho, 2 = duracao do ciclo.\n")
    parts.append("// =============================================================================\n")
    parts.append("float3 EvaluateSky(float3 direction, float time)\n{\n    int sky = (int)round(Param(0));\n"
                 "    float gain = SR_Slider(1, 0.0, 1.0, 4.0);\n")
    for i, (pfx, *_rest) in enumerate(SKIES):
        parts.append(f"    [branch] if (sky == {i}) return {pfx}_EvaluateSky(direction, time) * gain;\n")
    parts.append("    return 0.0;\n}\n")
    (OUT / "amphs_skies.hlsl").write_text("".join(parts), encoding="utf-8", newline="\n")

    import json
    meta = {
        "version": 1,
        "type": "sky",
        "id": "amphs_skies",
        "name": "amphs skies",
        "resolution": 1024,
        "animated": True,
        "parameters": [
            {"id": "sky", "label": f"Sky (0-{len(SKIES) - 1})", "min": 0, "max": len(SKIES) - 1, "default": 0},
            {"id": "brightness", "label": "brightness", "min": 0.0, "max": 1.0, "default": 0.5},
            {"id": "cycle", "label": "loop length", "min": 0.0, "max": 1.0, "default": 0.5},
        ],
    }
    (OUT / "amphs_skies.json").write_text(json.dumps(meta, indent=2) + "\n", encoding="utf-8", newline="\n")
    print(f"[convert] amphs_skies: {len(SKIES)} ceus")
    return 0


if __name__ == "__main__":
    sys.exit(main())
