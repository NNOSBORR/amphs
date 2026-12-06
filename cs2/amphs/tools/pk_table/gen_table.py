"""Generate paintkit_color_table.hpp: per paint kit, what the custom-colors UI
and injector need. Source: CS2 pak01 VPK (vcompmat/vmat KV3) + items_game styles."""
import vpk, kv3q, kv3s, json, sys, collections

p = vpk.open(r"F:/SteamLibrary/steamapps/common/Counter-Strike Global Offensive/game/csgo/pak01_dir.vpk")
files = set(p)
kits = json.load(open("kits.json"))

def load(n):
    return kv3q.decode(kv3s.blocks(p.get_file(n).read())["DATA"])[0]

def lvars(r):
    out = {}
    def walk(x):
        if isinstance(x, dict):
            if "m_vecLooseVariables" in x:
                for lv in x["m_vecLooseVariables"]:
                    out[(x.get("m_strAlias"), lv["m_strName"])] = lv
            for v in x.values(): walk(v)
        elif isinstance(x, list):
            for v in x: walk(v)
    walk(r); return out

def containers(r):
    out = []
    def walk(x):
        if isinstance(x, dict):
            if "m_vecCompositeInputContainers" in x:
                out.extend(x["m_vecCompositeInputContainers"])
            for v in x.values(): walk(v)
        elif isinstance(x, list):
            for v in x: walk(v)
    walk(r); return out

def includes(r):
    out = []
    def walk(x):
        if isinstance(x, dict):
            if "m_vecCompMatIncludes" in x: out.extend(x["m_vecCompMatIncludes"])
            for v in x.values(): walk(v)
        elif isinstance(x, list):
            for v in x: walk(v)
    walk(r); return out

def pack(rgb):
    r, g, b = [max(0, min(255, int(round(c)))) for c in rgb[:3]]
    return 0xFF000000 | (b << 16) | (g << 8) | r

def vec_to_rgb(v):
    return [c * 255.0 for c in v[:3]]

def vmat_params(path):
    r = load(path + "_c")
    ints = {q["m_name"]: q.get("m_nValue") for q in r.get("m_intParams", [])}
    vecs = {q["m_name"]: q.get("m_value") for q in r.get("m_vectorParams", [])}
    texs = {q["m_name"]: q.get("m_pValue") for q in r.get("m_textureParams", [])}
    return r.get("m_shaderName", ""), ints, vecs, texs

DEFAULT_PATTERNS = ("materials/default/", "workshop/paintkits/templates/")

entries = []
stats = collections.Counter()
for kid, d in kits.items():
    name = d.get("name")
    if not name or name in ("default", "workshop_default"): continue
    style = int(d.get("style", 0) or 0)
    comp = d.get("composite_material_path")
    if not comp:
        for cand in ("weapons/paints/legacy/%s.vcompmat" % name, "gloves/paints/%s.vcompmat" % name):
            if cand + "_c" in files: comp = cand; break
    if not comp or comp + "_c" not in files:
        stats["no_composite"] += 1; continue
    try:
        r = load(comp + "_c")
    except Exception as e:
        stats["parse_fail"] += 1; continue
    inc = includes(r)
    standalone = not inc
    lv = lvars(r)
    conts = containers(r)
    paint_mat = None
    for c in conts:
        if c.get("m_strAlias") == "paint" and c.get("m_strSpecificContainerMaterial"):
            paint_mat = c["m_strSpecificContainerMaterial"]
    glove = comp.startswith("gloves/")
    e = dict(name=name, style=style, standalone=int(standalone), glove=0, slots=[], pattern="", channels=[])
    try:
        if glove:
            if ("paint", "m_strResourceMaterial") in lv:
                vm = lv[("paint", "m_strResourceMaterial")]["m_strResourceMaterial"]
                sh, ints, vecs, texs = vmat_params(vm)
                e["glove"] = 2
                for i in range(1, 9):
                    v = vecs.get("g_vId%dColor" % i)
                    if v is None: continue
                    e["channels"].append((i - 1, pack(vec_to_rgb(v))))
            elif paint_mat:
                sh, ints, vecs, texs = vmat_params(paint_mat)
                e["glove"] = 1
                for i in range(1, 9):
                    v = vecs.get("g_vColorTint%d" % i)
                    if v is None: continue
                    e["channels"].append((i - 1, pack(vec_to_rgb(v))))
            # keep only channels the glove really paints with: non-white,
            # deduplicated; at least one so the picker row is never empty.
            seen = set(); ch = []
            for c, col in e["channels"]:
                if (col & 0xFFFFFF) == 0xFFFFFF or col in seen: continue
                seen.add(col); ch.append((c, col))
            if not ch and e["channels"]: ch = [e["channels"][0]]
            e["channels"] = ch[:8]
            stats["glove%d" % e["glove"]] += 1
        else:
            sh, ints, vecs, texs = vmat_params(paint_mat) if paint_mat else ("", {}, {}, {})
            fstyle = ints.get("F_PAINT_STYLE", 0)
            # slot colours: exposed params (standalone) override the template vmat
            slot_vals = []
            for i in range(4):
                v = lv.get(("exposed_params", "g_vColor%d" % i))
                if v and "m_cValueColor4" in v:
                    slot_vals.append(pack(v["m_cValueColor4"]))
                elif "g_vColor%d" % i in vecs:
                    slot_vals.append(pack(vec_to_rgb(vecs["g_vColor%d" % i])))
                else:
                    slot_vals.append(None)
            # how many slots the generation shader really reads for this style
            # (csgo_customweapon_pc_50_ps.vcs constants per S_PAINT_STYLE)
            if fstyle == 6: nslots = 0
            elif fstyle == 3: nslots = 1
            else: nslots = 4
            e["slots"] = [(s if s is not None else 0xFF808080) for s in slot_vals[:nslots]]
            pat = None
            v = lv.get(("exposed_params", "g_tPattern"))
            if v: pat = v.get("m_strTextureRuntimeResourcePath")
            if not pat: pat = texs.get("g_tPattern")
            # pattern is the albedo only in Custom Texture / Patina / Gunsmith
            if pat and fstyle in (6, 7, 8) and not pat.startswith(DEFAULT_PATTERNS) and (pat + "_c") in files:
                e["pattern"] = pat
            e["fstyle"] = fstyle
            stats["weapon_fstyle%d_%s" % (fstyle, "pat" if e["pattern"] else "nopat")] += 1
    except Exception as ex:
        stats["err"] += 1
        print("ERR", name, ex, file=sys.stderr)
        continue
    entries.append(e)

print(stats, file=sys.stderr)
entries.sort(key=lambda e: e["name"])

def cstr(s): return '"' + s.replace("\\", "/") + '"'
lines = []
lines.append("#pragma once")
lines.append("// GERADO por gen_table.py (scratchpad da sessao 2026-10-01) a partir do pak01")
lines.append("// do CS2 + items_game.txt. Nao editar a mao: regenerar apos update de skins.")
lines.append("#include <cstdint>")
lines.append("namespace features::changer::pk_table {")
lines.append("    struct entry {")
lines.append("        const char* name;        // paint kit name (items_game)")
lines.append("        std::uint8_t style;      // items_game style (0 = none)")
lines.append("        std::uint8_t standalone; // 1 = exposed_params override econ_instance")
lines.append("        std::uint8_t glove;      // 0 weapon, 1 legacy (g_vColorTint), 2 volatile (g_vIdNColor)")
lines.append("        std::uint8_t slot_count; // g_vColor slots read by the shader for this style")
lines.append("        std::uint32_t slots[4];  // default slot colours, R in the low byte")
lines.append("        const char* pattern;     // albedo pattern texture (.vtex) or nullptr")
lines.append("        std::uint8_t channel_count;")
lines.append("        std::uint8_t channels[8];          // glove shader channel per picker")
lines.append("        std::uint32_t channel_defaults[8]; // glove default colours")
lines.append("    };")
lines.append("    inline constexpr entry entries[] = {")
for e in entries:
    sl = e["slots"] + [0] * (4 - len(e["slots"]))
    ch = e["channels"] + [(0, 0)] * (8 - len(e["channels"]))
    lines.append("        {%s,%d,%d,%d,%d,{%s},%s,%d,{%s},{%s}}," % (
        cstr(e["name"]), e["style"], e["standalone"], e["glove"], len(e["slots"]),
        ",".join("0x%08Xu" % s for s in sl),
        cstr(e["pattern"]) if e["pattern"] else "nullptr",
        len(e["channels"]),
        ",".join(str(c) for c, _ in ch),
        ",".join("0x%08Xu" % col for _, col in ch)))
lines.append("    };")
lines.append("}")
open(sys.argv[1], "w", newline="\n").write("\n".join(lines) + "\n")
print(len(entries), "entries", file=sys.stderr)
