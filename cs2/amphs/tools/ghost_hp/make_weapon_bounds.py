"""Tabela de limites das armas pro chams "ghost hp" (municao/recarga na arma).

Por arma de fogo: AABB dos vertices do modelo (weapons/models/<x>/weapon_*.vmdl_c)
no espaco do osso raiz "weapon" (osso 0, o mesmo que o sky_shader le do
C_CS2HudModelWeapon). O PS do ghost corta a arma ao longo de X (coronha -> cano)
nesse espaco.

Saida: project/core/features/world/ghost_weapon_bounds.hpp
Uso:   python -I make_weapon_bounds.py [--cache <pasta>]
Requer Source2Viewer-CLI (C:\\Users\\mahir\\source\\repos\\tools\\s2v).
"""
import json
import os
import pathlib
import re
import struct
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parents[1]                                       # cs2/amphs
OUT = ROOT / "project/core/features/world/ghost_weapon_bounds.hpp"
S2V = r"C:\Users\mahir\source\repos\tools\s2v\Source2Viewer-CLI.exe"
PAK = r"F:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive\game\csgo\pak01_dir.vpk"

# item definition index -> pasta do modelo
WEAPONS = {
    1: "deagle", 2: "elite", 3: "fiveseven", 4: "glock18", 7: "ak47", 8: "aug", 9: "awp",
    10: "famas", 11: "g3sg1", 13: "galilar", 14: "m249", 16: "m4a4", 17: "mac10", 19: "p90",
    23: "mp5sd", 24: "ump45", 25: "xm1014", 26: "bizon", 27: "mag7", 28: "negev",
    29: "sawedoff", 30: "tec9", 31: "taser", 32: "hkp2000", 33: "mp7", 34: "mp9", 35: "nova",
    36: "p250", 38: "scar20", 39: "sg556", 40: "ssg08", 60: "m4a1_silencer",
    61: "usp_silencer", 63: "cz75a", 64: "revolver",
}


def s2v(*args) -> str:
    r = subprocess.run([S2V, "-i", PAK, *args], capture_output=True, text=True, errors="ignore")
    return r.stdout


def model_path(listing: list, folder: str) -> str:
    rx = re.compile(rf"^weapons/models/{re.escape(folder)}/weapon_[a-z0-9_]+\.vmdl_c$")
    hits = [p for p in listing if rx.match(p) and not p.endswith("_mag.vmdl_c")]
    assert len(hits) == 1, (folder, hits)
    return hits[0]


def root_bone(data: str):
    m = re.search(r"m_bonePosParent\s*=\s*\[\s*\[\s*([-\d.e]+),\s*([-\d.e]+),\s*([-\d.e]+)\s*\]", data)
    names = re.search(r"m_boneName\s*=\s*\[\s*\"([^\"]+)\"", data)
    rot = re.search(r"m_boneRotParent\s*=\s*\[\s*\[\s*([-\d.e]+),\s*([-\d.e]+),\s*([-\d.e]+),\s*([-\d.e]+)\s*\]", data)
    if not (m and names and rot):
        return None, None  # VRF nao leu o DATA (KV type novo): usa o osso medio das outras
    q = [float(x) for x in rot.groups()]
    assert abs(q[3]) > 0.999, ("osso raiz com rotacao", q)
    return names.group(1), [float(x) for x in m.groups()]


def glb_bounds(path: str):
    b = open(path, "rb").read()
    n = struct.unpack_from("<I", b, 12)[0]
    j = json.loads(b[20:20 + n])
    lo = [1e9] * 3
    hi = [-1e9] * 3
    for node in j["nodes"]:
        if "mesh" not in node:
            continue
        mat = node.get("matrix")
        if mat:
            # VRF exporta identidade (com ruido); se um dia vier transform de verdade, parar
            assert all(abs(mat[i] - (1.0 if i in (0, 5, 10, 15) else 0.0)) < 1e-3 for i in range(16)), node["name"]
        for prim in j["meshes"][node["mesh"]]["primitives"]:
            a = j["accessors"][prim["attributes"]["POSITION"]]
            if a["count"] < 64:
                continue  # cartoes soltos (mira, flare): nao definem o comprimento
            for k in range(3):
                lo[k] = min(lo[k], a["min"][k])
                hi[k] = max(hi[k], a["max"][k])
    # glTF do VRF: (x, y, z) = 0.0254 * (srcY, srcZ, srcX)
    src_lo = [lo[2] / 0.0254, lo[0] / 0.0254, lo[1] / 0.0254]
    src_hi = [hi[2] / 0.0254, hi[0] / 0.0254, hi[1] / 0.0254]
    return src_lo, src_hi


def main() -> int:
    cache = None
    if "--cache" in sys.argv:
        cache = pathlib.Path(sys.argv[sys.argv.index("--cache") + 1])
        cache.mkdir(parents=True, exist_ok=True)
    listing = [l.split()[0] for l in s2v("--vpk_list").splitlines() if l.startswith("weapons/models/")]
    rows = []
    work = cache or pathlib.Path(tempfile.mkdtemp(prefix="ghost_bounds_"))
    for idx, folder in sorted(WEAPONS.items()):
        vmdl = model_path(listing, folder)
        bone, pos = root_bone(s2v("--vpk_filepath", vmdl, "-b", "DATA"))
        glb = work / f"{folder}.glb"
        if not glb.exists():
            s2v("--vpk_filepath", vmdl, "-d", "--gltf_export_format", "glb", "-o", str(glb))
        if not glb.exists():
            print(f"{idx:3d} {folder:15s} SEM GLB (fica no fallback por tipo)")
            continue
        lo, hi = glb_bounds(str(glb))
        rows.append([idx, folder, bone, lo, hi, pos])
    known = [r[5] for r in rows if r[5]]
    avg = [sorted(p[k] for p in known)[len(known) // 2] for k in range(3)]
    for r in rows:
        idx, folder, bone, lo, hi, pos = r
        if not pos:
            pos, bone = avg, "~mediana"
        r[3] = [lo[k] - pos[k] for k in range(3)]
        r[4] = [hi[k] - pos[k] for k in range(3)]
        r[2] = bone
        print(f"{idx:3d} {folder:15s} {bone:8s} pos {pos[0]:5.2f},{pos[2]:5.2f}  x {r[3][0]:7.2f}..{r[4][0]:6.2f}  z {r[3][2]:6.2f}..{r[4][2]:6.2f}")

    lines = [
        "#pragma once",
        "// GERADO por tools/ghost_hp/make_weapon_bounds.py - nao editar a mao.",
        "// Chams ghost hp na arma: AABB do modelo no espaco do osso raiz (osso 0),",
        "// x = coronha -> cano. O PS corta a arma ao longo de x pela municao/recarga.",
        "#include <cstdint>",
        "namespace features::world::ghost_weapon_bounds {",
        "struct entry { std::uint16_t def; float x0, x1, z0, z1; };",
        "inline constexpr entry k_entries[]{",
    ]
    for idx, folder, bone, lo, hi, _ in rows:
        lines.append(f"    {{ {idx}, {lo[0]:.2f}f, {hi[0]:.2f}f, {lo[2]:.2f}f, {hi[2]:.2f}f }}, // {folder}")
    lines += [
        "};",
        "[[nodiscard]] inline const entry* find( std::uint16_t def )",
        "{",
        "    for ( const auto& e : k_entries ) if ( e.def == def ) return &e;",
        "    return nullptr;",
        "}",
        "} // namespace features::world::ghost_weapon_bounds",
        "",
    ]
    OUT.write_text("\n".join(lines), encoding="utf-8", newline="\n")
    print(f"[ghost bounds] {len(rows)} armas -> {OUT}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
