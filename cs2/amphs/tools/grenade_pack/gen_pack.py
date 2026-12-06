"""Gera project/core/features/misc/impl/grenade_pack.inc a partir de arquivos de
anotacao do CS2 (formato KV3 do "map guide" do modo practice).

Fonte padrao: https://github.com/ReneRebsdorf/CS2-annotations (licenca MIT).

    git clone --depth 1 https://github.com/ReneRebsdorf/CS2-annotations.git
    python gen_pack.py CS2-annotations

Cada lineup = no "main" (onde ficar) + no "aim_target" (angulos exatos do
arremesso) + "destination" opcional (onde cai). As dicas de tecnica vem em texto
livre na descricao; aqui elas viram flags (pulo, agachado, forca, manual).
"""
import json
import os
import re
import subprocess
import sys

TOKEN = re.compile(r'"(?:[^"\\]|\\.)*"|[{}\[\]=,]|[^\s{}\[\]=,"]+')

TYPE_IDS = {"smoke": 0, "flash": 1, "he": 2, "molotov": 3, "incendiary": 3, "decoy": 4}

F_JUMP, F_LAND, F_CROUCH, F_MANUAL = 1, 2, 4, 8
STRENGTH_SHIFT = 4  # 0 = left click (1.0), 1 = middle (0.5), 2 = right click (0.0)


def parse_kv3(text):
    text = re.sub(r"<!--.*?-->", "", text, flags=re.S)
    toks = TOKEN.findall(text)
    pos = 0

    def value():
        nonlocal pos
        t = toks[pos]
        pos += 1
        if t == "{":
            obj = {}
            while toks[pos] != "}":
                key = toks[pos]
                assert toks[pos + 1] == "=", (key, toks[pos + 1])
                pos += 2
                obj[key] = value()
            pos += 1
            return obj
        if t == "[":
            arr = []
            while toks[pos] != "]":
                if toks[pos] == ",":
                    pos += 1
                    continue
                arr.append(value())
            pos += 1
            return arr
        if t.startswith('"'):
            return bytes(t[1:-1], "utf-8").decode("unicode_escape")
        if t in ("true", "false"):
            return t == "true"
        try:
            return float(t)
        except ValueError:
            return t

    return value()


def technique(desc):
    d = desc.lower()
    flags = 0
    if "crouch" in d and "stand up" not in d:
        flags |= F_CROUCH
    strength = 0
    if re.search(r"middle(?:[ -]click| powered| throw| jump throw)", d):
        strength = 1
    elif "right click" in d or "right-click" in d:
        strength = 2
    # corrida/caminhada/passo dependem de timing humano: o auto throw so posiciona e mira
    if re.search(r"\b(run|running|walk|walking|step|steps|strafe)\b", d) or re.search(r"\bw\s*[+-]", d) \
            or re.search(r"\b(hold|press) d\b", d):
        flags |= F_MANUAL
    return flags | (strength << STRENGTH_SHIFT)


def cstr(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n") + '"'


def fmt(v):
    return f"{v:.3f}f".replace(".000f", ".0f")


def refresh_techniques(path):
    """Reclassify packed descriptions without changing their geometry/provenance."""
    from pathlib import Path
    p = Path(path)
    changed = 0
    lines = []
    for line in p.read_text(encoding="ascii").splitlines():
        if line.startswith("{ "):
            head = re.match(r'(\{ "[^"]+", \d+, )(\d+)(, .*)', line)
            assert head, line
            strings = re.findall(r'"(?:[^"\\]|\\.)*"', line)
            flags = (int(head[2]) & (F_JUMP | F_LAND)) | technique(json.loads(strings[-1]))
            changed += flags != int(head[2])
            line = head[1] + str(flags) + head[3]
        lines.append(line)
    p.write_text("\n".join(lines) + "\n", encoding="ascii")
    print(f"Updated technique flags for {changed} lineups; geometry preserved")


LUA_MAP = re.compile(r'^\["([a-z0-9_]+)"\]=\{')
LUA_ROW = re.compile(r'^\{p=\{([-\d.]+),([-\d.]+),([-\d.]+)\},a=\{([-\d.]+),([-\d.]+)\},(.*)\},?$')
LUA_FIELD = re.compile(r'(\w+)=("(?:[^"\\]|\\.)*"|true|false|[-\d.]+)')


def read_lua_db(path):
    """GRENADE_DB do cs2_grenade_helper.lua: por mapa, p = pe (origin), a = pitch/yaw,
    w = tipo, n1 = de onde, n2 = alvo, desc = tecnica livre, jump/duck/soft = flags."""
    rows, map_name = [], None
    for line in open(path, encoding="utf-8"):
        line = line.strip()
        if line.startswith("local cfg"):
            break
        m = LUA_MAP.match(line)
        if m:
            map_name = m[1]
            continue
        m = LUA_ROW.match(line)
        if not m or not map_name:
            continue
        f = {k: (v[1:-1] if v.startswith('"') else v == "true" if v in ("true", "false") else float(v))
             for k, v in LUA_FIELD.findall(m[6])}
        if f.get("w") not in TYPE_IDS:
            continue
        desc = f.get("desc", "")
        d = desc.lower()
        # duck/soft viram texto: a descricao fica autoexplicativa e technique() (= apply_technique
        # do C++) chega nas mesmas flags. soft = arremesso medio (os dois botoes).
        n1 = f.get("n1", "").strip()
        parts = [f"From {n1}"] if n1 else []
        if desc:
            parts.append(desc)
        if f.get("duck") and "crouch" not in d:
            parts.append("Crouch")
        if f.get("soft") and "right click" not in d and "right-click" not in d:
            parts.append("Middle click")
        full = ". ".join(parts)
        flags = technique(full) | (F_JUMP if f.get("jump") else 0)
        sp = [float(m[1]), float(m[2]), float(m[3])]
        rows.append((map_name, TYPE_IDS[f["w"]], flags, sp, float(m[4]), float(m[5]), [0.0, 0.0, 0.0],
                     f.get("n2", "").strip() or n1 or "lineup", full))
    # entradas repetidas no banco (mesmo pe, mira e tecnica)
    seen, out = set(), []
    for r in rows:
        key = (r[0], r[1], r[2], *(round(v * 2) for v in r[3]), round(r[4] * 20), round(r[5] * 20))
        if key not in seen:
            seen.add(key)
            out.append(r)
    return out


def write_pack(rows, out_path, header):
    rows.sort(key=lambda r: (r[0], r[1], r[7]))
    with open(out_path, "w", encoding="ascii", newline="\n") as o:
        o.write("// GERADO por tools/grenade_pack/gen_pack.py - nao editar a mao.\n")
        for h in header:
            o.write(f"// {h}\n")
        o.write(f"// {len(rows)} lineups\n")
        o.write("// { map, type, flags, stand x/y/z, pitch, yaw, land x/y/z, name, desc }\n")
        for m, t, fl, sp, p, y, ld, name, desc in rows:
            o.write("{ %s, %d, %d, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s },\n" % (
                cstr(m), t, fl, fmt(sp[0]), fmt(sp[1]), fmt(sp[2]), fmt(p), fmt(y),
                fmt(ld[0]), fmt(ld[1]), fmt(ld[2]), cstr(name), cstr(desc)))
    print(f"{len(rows)} lineups -> {os.path.abspath(out_path)}")
    by_map = {}
    for r in rows:
        by_map.setdefault(r[0], [0, 0])
        by_map[r[0]][0] += 1
        by_map[r[0]][1] += 0 if r[2] & F_MANUAL else 1
    for m, (n, auto) in sorted(by_map.items()):
        print(f"  {m}: {n} ({auto} auto-throwable)")


def default_out():
    return os.path.join(os.path.dirname(__file__), "..", "..", "project", "core", "features", "misc", "impl", "grenade_pack.inc")


def main():
    if len(sys.argv) == 3 and sys.argv[1] == "--refresh-techniques":
        refresh_techniques(sys.argv[2])
        return
    if len(sys.argv) >= 3 and sys.argv[1] == "--lua":
        # python gen_pack.py --lua grenade_db.lua
        write_pack(read_lua_db(sys.argv[2]), sys.argv[3] if len(sys.argv) > 3 else default_out(),
                   ["Fonte: GRENADE_DB do cs2_grenade_helper.lua (tools/grenade_pack/grenade_db.lua)"])
        return
    root = sys.argv[1] if len(sys.argv) > 1 else "CS2-annotations"
    out_path = sys.argv[2] if len(sys.argv) > 2 else os.path.join(
        os.path.dirname(__file__), "..", "..", "project", "core", "features", "misc", "impl", "grenade_pack.inc")
    try:
        commit = subprocess.check_output(["git", "-C", root, "rev-parse", "HEAD"], text=True).strip()
    except Exception:
        commit = "unknown"

    rows = []
    for dirpath, _, files in os.walk(root):
        for f in sorted(files):
            if not f.endswith(".txt") or not f.startswith("de_"):
                continue
            doc = parse_kv3(open(os.path.join(dirpath, f), encoding="utf-8").read())
            map_name = doc.get("MapName", f[:-4])
            nodes = [v for k, v in doc.items() if k.startswith("MapAnnotationNode") and isinstance(v, dict)]
            mains = {n["Id"]: n for n in nodes if n.get("Type") == "grenade" and n.get("SubType") == "main"}
            dests = {n["MasterNodeId"]: n for n in nodes if n.get("Type") == "grenade" and n.get("SubType") == "destination"}
            for aim in nodes:
                if aim.get("Type") != "grenade" or aim.get("SubType") != "aim_target":
                    continue
                main = mains.get(aim.get("MasterNodeId"))
                if not main or main.get("GrenadeType") not in TYPE_IDS or not main.get("Enabled", True):
                    continue
                title = (main.get("Title") or {}).get("Text", "") or (aim.get("Title") or {}).get("Text", "")
                desc = "\n".join(t for t in ((main.get("Desc") or {}).get("Text", ""), (aim.get("Desc") or {}).get("Text", "")) if t)
                flags = technique(desc)
                if main.get("JumpThrow"):
                    flags |= F_JUMP
                dest = dests.get(main["Id"])
                land = dest["Position"] if dest else [0.0, 0.0, 0.0]
                if dest:
                    flags |= F_LAND
                sp = main["Position"]
                pitch, yaw = aim["Angles"][0], aim["Angles"][1]
                rows.append((map_name, TYPE_IDS[main["GrenadeType"]], flags, sp, pitch, yaw, land, title.strip() or "lineup", desc.strip()))

    rows.sort(key=lambda r: (r[0], r[1], r[7]))
    with open(out_path, "w", encoding="ascii", newline="\n") as o:
        o.write("// GERADO por tools/grenade_pack/gen_pack.py - nao editar a mao.\n")
        o.write(f"// Fonte: github.com/ReneRebsdorf/CS2-annotations @ {commit}\n")
        o.write("// Copyright (c) 2025 Rene Rebsdorf - MIT License (permissao de uso, copia,\n")
        o.write("// modificacao e distribuicao, mantido este aviso).\n")
        o.write(f"// {len(rows)} lineups\n")
        o.write("// { map, type, flags, stand x/y/z, pitch, yaw, land x/y/z, name, desc }\n")
        for m, t, fl, sp, p, y, ld, name, desc in rows:
            o.write("{ %s, %d, %d, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s },\n" % (
                cstr(m), t, fl, fmt(sp[0]), fmt(sp[1]), fmt(sp[2]), fmt(p), fmt(y),
                fmt(ld[0]), fmt(ld[1]), fmt(ld[2]), cstr(name), cstr(desc)))
    print(f"{len(rows)} lineups -> {os.path.abspath(out_path)}")
    by_map = {}
    for r in rows:
        by_map.setdefault(r[0], [0, 0])
        by_map[r[0]][0] += 1
        by_map[r[0]][1] += 0 if r[2] & F_MANUAL else 1
    for m, (n, auto) in sorted(by_map.items()):
        print(f"  {m}: {n} ({auto} auto-throwable)")


if __name__ == "__main__":
    main()
