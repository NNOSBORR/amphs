# -*- coding: utf-8 -*-
"""
nightlights/extract.py -- extrator OFFLINE das fontes de luz dos mapas oficiais do CS2.

Para cada maps/<mapa>.vpk:
  1) entidades (maps/<mapa>/entities/*.vents_c): light_omni2 / light_rect / light_barn / light_spot ...
     (light_environment = sol -> ignorado; enabled false -> ignorado)
  2) luminarias (lampioes, arandelas, postes...) que NAO sao entidades:
     - agregados do compilador em maps/<mapa>/worldnodes/*agg_merge_<material>*.vmdl_c
       (vertices ja em espaco de mundo, muitas instancias juntas -> cluster espacial = 1 luminaria)
     - agregados com m_fragmentTransforms (agg_prop_*) e scene objects com m_vTransform
       (geometria local + transform por instancia)
     - entidades prop_* cujo modelo tem nome de luminaria
  3) gera night_lights_table.hpp (namespace features::world::night_lights_data).

Ferramenta: Source2Viewer-CLI (ValveResourceFormat). Usa glb (--gltf_export_format glb) para os
vertices e o bloco MDAT (-b MDAT) para materiais/draw calls/m_drawBounds (validacao do transform).

Uso:
  python -I extract.py [--maps de_mirage,de_dust2] [--out <header>] [--cache <dir>] [--plot <png>]
"""
import argparse
import concurrent.futures as cf
import datetime
import json
import math
import os
import re
import struct
import subprocess
import sys
import tempfile
import time

import numpy as np

# ------------------------------------------------------------------------------------------------
# caminhos padrao
# ------------------------------------------------------------------------------------------------
HERE = os.path.dirname(os.path.abspath(__file__))
DEF_CLI = r"C:\Users\mahir\source\repos\tools\s2v\Source2Viewer-CLI.exe"
DEF_GAME = r"F:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive\game\csgo"
DEF_OUT = os.path.normpath(os.path.join(HERE, "..", "..", "project", "core", "features", "world",
                                        "night_lights_table.hpp"))

SKIP_VPK = re.compile(r"(_vanity|^graphics_settings|^lobby_mapveto|^workshop_preview_)", re.I)

# glTF do VRF: Y-up em metros; Source: Z-up em polegadas.  gltf(x,y,z) = 0.0254*(srcY, srcZ, srcX)
INCH = 0.0254

# selecao de luminarias por nome (modelo/material)
RX_LAMP = re.compile(r"lamp|lantern|light|bulb|sconce|chandelier|torch|candle|neon|fluorescent|"
                     r"flourescent|lampholder|porch_light|floodlight", re.I)
RX_LAMP_EXCL = re.compile(r"glowoff|blocklight|lightmap|light_probe|lightning|highlight|skylight|"
                          r"lightwell|daylight|lightshaft|lighter|clamp|trim|plaster|curtain|wnd_|window|"
                          r"crate|stone|switch|btr_|compactcar|_car_|truck|trailer|cable|outlet|"
                          r"policelight|alarm|_physics", re.I)
# postes: cluster alto permitido, luz no topo
RX_POLE = re.compile(r"pole|tower|street|post", re.I)
# material/nome que indica lampada acesa
RX_EMIT_NAME = re.compile(r"_on(_|$)|_lit(_|$)|glow|illum|bulb|emit|neon", re.I)
RX_UNLIT_NAME = re.compile(r"unlit|glowoff", re.I)

CLUSTER_GAP = 16.0       # uniao de componentes com AABB a <= 16u
MAX_EXTENT = 160.0       # cluster maior que isso = geometria mesclada, nao e' lampada
MAX_POLE_HEIGHT = 700.0  # postes: altura ate 700u (dust_light_pole do dust2 = 601u) (horizontal continua <= 160)
MIN_VERTS = 6
DEDUP_DIST = 12.0
COLOR_PICK_RADIUS = 64.0   # cor da luminaria = cor da luz-entidade mais proxima dentro desse raio
                           # (raio maior pega luz de preenchimento azul de janela/ceu)
DEFAULT_FIXTURE_K = 3000.0  # senao, branco quente 3000K


def log(*a):
    print(*a, flush=True)


# ------------------------------------------------------------------------------------------------
# CLI do Source2Viewer
# ------------------------------------------------------------------------------------------------
class S2V:
    def __init__(self, exe):
        self.exe = exe

    def run(self, args, out_file=None):
        cmd = [self.exe] + args
        if out_file:
            with open(out_file, "w", encoding="utf-8", errors="replace") as f:
                r = subprocess.run(cmd, stdout=f, stderr=subprocess.DEVNULL)
        else:
            r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
            return r.stdout.decode("utf-8", "replace")
        return None

    def vpk_list(self, vpk, cache_file):
        if not os.path.exists(cache_file) or os.path.getmtime(cache_file) < os.path.getmtime(vpk):
            self.run(["-i", vpk, "--vpk_list"], cache_file)
        names = []
        for line in open(cache_file, encoding="utf-8", errors="replace"):
            m = re.match(r"^(\S.*?) CRC:", line)
            if m:
                names.append(m.group(1))
        return names

    def chunked(self, paths, n=60):
        for i in range(0, len(paths), n):
            yield paths[i:i + n]

    def decompile(self, vpk, paths, outdir, extra=(), single_out=None):
        """single_out(path) -> arquivo de saida quando o filtro casa 1 arquivo so
        (nesse caso o CLI trata -o como ARQUIVO, nao pasta)"""
        for ch in self.chunked(paths):
            out = outdir
            if len(ch) == 1 and single_out is not None:
                out = os.path.join(outdir, single_out(ch[0]).replace("/", os.sep))
                os.makedirs(os.path.dirname(out), exist_ok=True)
            self.run(["-i", vpk, "-f", ",".join(ch), "-d", "-o", out] + list(extra))

    def block_dump(self, vpk, paths, block, out_file):
        """-b <block> em lote; devolve {path: texto_do_bloco}"""
        res = {}
        for k, ch in enumerate(self.chunked(paths)):
            tmp = "%s.%d.txt" % (out_file, k)
            if not os.path.exists(tmp):
                self.run(["-i", vpk, "-f", ",".join(ch), "-b", block], tmp)
            txt = open(tmp, encoding="utf-8", errors="replace").read()
            # secoes por arquivo: linha "[i/N] caminho"
            parts = re.split(r"^\[\d+/\d+\] (\S+)\s*$", txt, flags=re.M)
            for i in range(1, len(parts) - 1, 2):
                body = parts[i + 1]
                m = re.search(r'--- Data for block "%s" ---\s*\n' % block, body)
                res[parts[i]] = (body[m.end():] if m else "", body)
        return res


# ------------------------------------------------------------------------------------------------
# parser KV3 texto (minimo, suficiente para vwnod/MDAT/vmat)
# ------------------------------------------------------------------------------------------------
_TOK = re.compile(r'\s*(?:(//[^\n]*)|(<!--.*?-->)|([{}\[\]=,])|((?:resource|resource_name|soundevent|panorama):"[^"]*")|'
                  r'("(?:[^"\\]|\\.)*")|(#\[)|([^\s=,\[\]{}]+))', re.S)


def kv3_parse(text):
    toks = []
    pos = 0
    n = len(text)
    while pos < n:
        m = _TOK.match(text, pos)
        if not m or m.end() == pos:
            break
        pos = m.end()
        if m.group(1) or m.group(2):
            continue
        if m.group(3):
            toks.append(m.group(3))
        elif m.group(4):
            s = m.group(4)
            toks.append(("S", s[s.index('"') + 1:-1]))
        elif m.group(5):
            toks.append(("S", m.group(5)[1:-1]))
        elif m.group(6):
            toks.append("#[")
        elif m.group(7):
            toks.append(("B", m.group(7)))
    it = [0]

    def val():
        t = toks[it[0]]
        it[0] += 1
        if t == "{":
            d = {}
            while toks[it[0]] != "}":
                k = toks[it[0]]
                it[0] += 1
                k = k[1]
                if toks[it[0]] == "=":
                    it[0] += 1
                d[k] = val()
                if toks[it[0]] == ",":
                    it[0] += 1
            it[0] += 1
            return d
        if t == "[" or t == "#[":
            lst = []
            while toks[it[0]] != "]":
                lst.append(val())
                if toks[it[0]] == ",":
                    it[0] += 1
            it[0] += 1
            return lst
        if isinstance(t, tuple):
            if t[0] == "S":
                return t[1]
            s = t[1]
            if s == "true":
                return True
            if s == "false":
                return False
            if s == "null":
                return None
            try:
                return int(s)
            except ValueError:
                try:
                    return float(s)
                except ValueError:
                    return s
        raise ValueError("kv3: token inesperado %r" % (t,))

    if not toks:
        return {}
    return val()


# ------------------------------------------------------------------------------------------------
# .vents (texto do -d): blocos ====N====, linhas "chave   valor"
# ------------------------------------------------------------------------------------------------
def parse_vents(path):
    ents = []
    cur = None
    for line in open(path, encoding="utf-8", errors="replace"):
        line = line.rstrip("\n")
        if re.match(r"^====\d+====$", line):
            cur = {}
            ents.append(cur)
            continue
        if cur is None or not line.strip():
            continue
        m = re.match(r"^(\S+)\s+(.*)$", line)
        if m:
            v = m.group(2).strip()
            if v.startswith('"') and v.endswith('"'):
                v = v[1:-1]
            cur[m.group(1)] = v
    return ents


def vnum(s, n=3, default=None):
    if s is None:
        return default
    xs = re.findall(r"[-+]?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?", str(s))
    if len(xs) < n:
        return default
    return [float(x) for x in xs[:n]]


def fnum(s, default=None):
    if s is None:
        return default
    try:
        return float(str(s).strip('"'))
    except ValueError:
        return default


def truthy(s):
    return str(s).strip('"').lower() in ("1", "true", "yes")


# ------------------------------------------------------------------------------------------------
# cor
# ------------------------------------------------------------------------------------------------
def srgb_to_linear(c):
    c = max(0.0, min(1.0, c))
    return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4


def kelvin_srgb(k):
    """aprox. Tanner Helland: temperatura (K) -> sRGB 0..1"""
    t = max(1000.0, min(40000.0, k)) / 100.0
    if t <= 66:
        r = 255.0
        g = 99.4708025861 * math.log(t) - 161.1195681661
        b = 0.0 if t <= 19 else 138.5177312231 * math.log(t - 10) - 305.0447927307
    else:
        r = 329.698727446 * ((t - 60) ** -0.1332047592)
        g = 288.1221695283 * ((t - 60) ** -0.0755148492)
        b = 255.0
    return [max(0.0, min(255.0, x)) / 255.0 for x in (r, g, b)]


def norm_max(rgb):
    m = max(rgb)
    if m <= 1e-6:
        return [1.0, 1.0, 1.0]
    return [x / m for x in rgb]


def entity_color(e):
    c = vnum(e.get("color"), 3, [255, 255, 255])
    lin = [srgb_to_linear(x / 255.0) for x in c]
    if str(e.get("colormode", "0")).strip('"') == "1":
        kt = kelvin_srgb(fnum(e.get("colortemperature"), 6600.0))
        lin = [a * srgb_to_linear(b) for a, b in zip(lin, kt)]
    return norm_max(lin)


# ------------------------------------------------------------------------------------------------
# geometria
# ------------------------------------------------------------------------------------------------
def forward_from_angles(p, y):
    p, y = math.radians(p), math.radians(y)
    return [math.cos(p) * math.cos(y), math.cos(p) * math.sin(y), -math.sin(p)]


def angle_matrix(p, y, r):
    """AngleMatrix do Source: colunas = forward, left, up"""
    sp, cp = math.sin(math.radians(p)), math.cos(math.radians(p))
    sy, cy = math.sin(math.radians(y)), math.cos(math.radians(y))
    sr, cr = math.sin(math.radians(r)), math.cos(math.radians(r))
    return np.array([
        [cp * cy, sr * sp * cy - cr * sy, cr * sp * cy + sr * sy],
        [cp * sy, sr * sp * sy + cr * cy, cr * sp * sy - sr * cy],
        [-sp, sr * cp, cr * cp],
    ])


def gltf_to_source(g):
    return np.stack([g[:, 2], g[:, 0], g[:, 1]], axis=1) / INCH


def read_glb(path):
    """devolve lista de primitivas: (pos_mundo_gltf Nx3 float64, indices int64 ou None)"""
    b = open(path, "rb").read()
    magic, ver, ln = struct.unpack_from("<III", b, 0)
    if magic != 0x46546C67:
        raise ValueError("glb invalido")
    off = 12
    js = binc = None
    while off < ln:
        cl, ct = struct.unpack_from("<II", b, off)
        off += 8
        if ct == 0x4E4F534A:
            js = json.loads(b[off:off + cl])
        elif ct == 0x004E4942:
            binc = b[off:off + cl]
        off += cl
    ctypes = {5120: np.int8, 5121: np.uint8, 5122: np.int16, 5123: np.uint16, 5125: np.uint32, 5126: np.float32}
    ncomp = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}
    cache = {}

    def accessor(i):
        if i in cache:
            return cache[i]
        a = js["accessors"][i]
        bv = js["bufferViews"][a["bufferView"]]
        dt = np.dtype(ctypes[a["componentType"]])
        nc = ncomp[a["type"]]
        start = bv.get("byteOffset", 0) + a.get("byteOffset", 0)
        stride = bv.get("byteStride", 0) or dt.itemsize * nc
        cnt = a["count"]
        if stride == dt.itemsize * nc:
            arr = np.frombuffer(binc, dtype=dt, count=cnt * nc, offset=start).reshape(cnt, nc)
        else:
            # buffer intercalado: copia elemento a elemento pelo stride
            raw = np.frombuffer(binc, dtype=np.uint8, count=stride * (cnt - 1) + dt.itemsize * nc, offset=start)
            arr = np.lib.stride_tricks.as_strided(raw, shape=(cnt, dt.itemsize * nc), strides=(stride, 1))
            arr = np.ascontiguousarray(arr).view(dt).reshape(cnt, nc)
        cache[i] = arr
        return arr

    def node_mat(n):
        if "matrix" in n:
            return np.array(n["matrix"], dtype=np.float64).reshape(4, 4).T
        m = np.eye(4)
        if "scale" in n:
            m = np.diag(list(n["scale"]) + [1.0]) @ m
        if "rotation" in n:
            x, y, z, w = n["rotation"]
            r = np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                          [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                          [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])
            rr = np.eye(4)
            rr[:3, :3] = r
            m = rr @ m
        if "translation" in n:
            t = np.eye(4)
            t[:3, 3] = n["translation"]
            m = t @ m
        return m

    prims = []
    nodes = js.get("nodes", [])
    roots = js["scenes"][js.get("scene", 0)]["nodes"] if js.get("scenes") else list(range(len(nodes)))

    def walk(i, parent):
        n = nodes[i]
        m = parent @ node_mat(n)
        if "mesh" in n:
            for pr in js["meshes"][n["mesh"]]["primitives"]:
                if pr.get("mode", 4) != 4 or "POSITION" not in pr["attributes"]:
                    continue
                p = accessor(pr["attributes"]["POSITION"]).astype(np.float64)
                p = p @ m[:3, :3].T + m[:3, 3]
                idx = accessor(pr["indices"]).reshape(-1).astype(np.int64) if "indices" in pr else None
                prims.append((p, idx))
        for c in n.get("children", []):
            walk(c, m)

    for r in roots:
        walk(r, np.eye(4))
    return prims


# ------------------------------------------------------------------------------------------------
# cluster: componentes conexas por triangulo + uniao por proximidade de AABB
# ------------------------------------------------------------------------------------------------
def merge_boxes(mins, maxs, gap):
    """uniao de caixas que se aproximam a <= gap; devolve rotulo por caixa.
    varredura no eixo do maior espalhamento -> pares que se sobrepoem -> componentes conexas (scipy)"""
    from scipy.sparse import coo_matrix
    from scipy.sparse.csgraph import connected_components
    n = len(mins)
    if n <= 1:
        return np.zeros(n, dtype=np.int64)
    lo = mins - gap * 0.5
    hi = maxs + gap * 0.5
    ax = int(np.argmax(np.ptp((lo + hi) * 0.5, axis=0)))
    order = np.argsort(lo[:, ax], kind="stable")
    lo_s, hi_s = lo[order], hi[order]
    ends = np.searchsorted(lo_s[:, ax], hi_s[:, ax], side="right")
    ra, rb = [], []
    for a in np.flatnonzero(ends > np.arange(n) + 1):
        cand = np.arange(a + 1, ends[a])
        ov = np.all((lo_s[cand] <= hi_s[a]) & (hi_s[cand] >= lo_s[a]), axis=1)
        if ov.any():
            c = cand[ov]
            ra.append(np.full(len(c), a))
            rb.append(c)
    if not ra:
        lab_s = np.arange(n)
    else:
        ra, rb = np.concatenate(ra), np.concatenate(rb)
        g = coo_matrix((np.ones(len(ra), dtype=np.int8), (ra, rb)), shape=(n, n))
        _, lab_s = connected_components(g, directed=False)
    lab = np.empty(n, dtype=np.int64)
    lab[order] = lab_s
    return lab


def components(pts, idx):
    """componentes conexas dos vertices usados pelos triangulos -> lista de arrays de vertices"""
    from scipy.sparse import coo_matrix
    from scipy.sparse.csgraph import connected_components
    used = np.unique(idx)
    remap = -np.ones(len(pts), dtype=np.int64)
    remap[used] = np.arange(len(used))
    t = remap[idx.reshape(-1, 3)]
    rows = np.concatenate([t[:, 0], t[:, 1]])
    cols = np.concatenate([t[:, 1], t[:, 2]])
    g = coo_matrix((np.ones(len(rows), dtype=np.int8), (rows, cols)), shape=(len(used), len(used)))
    nc, lab = connected_components(g, directed=False)
    p = pts[used]
    order = np.argsort(lab, kind="stable")
    splits = np.flatnonzero(np.diff(lab[order])) + 1
    return [p[o] for o in np.split(order, splits)]


def cluster_points(comps, gap):
    if not comps:
        return []
    mins = np.array([c.min(axis=0) for c in comps])
    maxs = np.array([c.max(axis=0) for c in comps])
    lab = merge_boxes(mins, maxs, gap)
    out = {}
    for i, l in enumerate(lab):
        out.setdefault(int(l), []).append(i)
    return [[comps[i] for i in ids] for ids in out.values()]


def fixture_from_points(pts, pole):
    """pts (Nx3 Source) -> dict ou None (filtros de tamanho)"""
    mn, mx = pts.min(axis=0), pts.max(axis=0)
    ext = mx - mn
    # suporte de lampada em cartao (lampholder2a do mirage = quad de 4 vertices, 14x7u):
    # pouco vertice so e' aceito se o cluster for pequeno
    if len(pts) < MIN_VERTS and not (len(pts) >= 4 and float(ext.max()) <= 32.0):
        return None
    horiz = max(ext[0], ext[1])
    size = float(ext.max())
    center = (mn + mx) * 0.5
    tall = ext[2] > 96.0 and ext[2] > 1.5 * horiz
    # lampada pendurada (corrente/fio vertical): fina e alta -> luz na ponta de baixo
    hanging = (not pole) and ext[2] > 96.0 and horiz <= 48.0 and ext[2] <= 400.0
    if hanging:
        band = pts[pts[:, 2] <= mn[2] + 0.25 * ext[2]]
        if len(band):
            bmn, bmx = band.min(axis=0), band.max(axis=0)
            return {"pos": (bmn + bmx) * 0.5, "min": bmn, "max": bmx, "size": float((bmx - bmn).max()), "nv": int(len(pts))}
    if size > MAX_EXTENT:
        if not (pole and tall and horiz <= MAX_EXTENT and ext[2] <= MAX_POLE_HEIGHT):
            return None
    if tall and (pole or size > MAX_EXTENT * 0.6):
        # poste: luz na cabeca = centro dos vertices na faixa superior (20% da altura)
        band = pts[pts[:, 2] >= mx[2] - 0.2 * ext[2]]
        if len(band):
            bmn, bmx = band.min(axis=0), band.max(axis=0)
            center = (bmn + bmx) * 0.5
    return {"pos": center, "min": mn, "max": mx, "size": size, "nv": int(len(pts))}


def fixtures_from_world_geometry(comps, pole):
    """agrupa componentes em luminarias; cluster grande demais -> tenta de novo com gap menor"""
    res = []
    for cl in cluster_points(comps, CLUSTER_GAP):
        pts = np.concatenate(cl)
        f = fixture_from_points(pts, pole)
        if f is not None:
            res.append(f)
            continue
        if len(cl) > 1:
            for sub in cluster_points(cl, 2.0):
                f = fixture_from_points(np.concatenate(sub), pole)
                if f is not None and f["size"] >= 4.0:  # caco < 4u da re-divisao = pedaco, nao lampada
                    res.append(f)
    return res


# ------------------------------------------------------------------------------------------------
# materiais: emissivo?
# ------------------------------------------------------------------------------------------------
def material_info(data_text):
    """devolve (emissivo, tint_linear ou None)"""
    try:
        d = kv3_parse(data_text)
    except Exception:
        d = {}
    emissive = False
    tint = None
    for p in d.get("m_intParams", []) or []:
        nm = str(p.get("m_name", ""))
        if re.match(r"F_(SELF_ILLUM|EMISSIVE|GLOW)", nm, re.I) and p.get("m_nValue", 0):
            emissive = True
    for p in d.get("m_textureParams", []) or []:
        nm = str(p.get("m_name", ""))
        if re.match(r"g_t(SelfIllum|Emissive|Glow)", nm, re.I) and "default" not in str(p.get("m_pValue", "")):
            emissive = True
    for p in d.get("m_vectorParams", []) or []:
        nm = str(p.get("m_name", ""))
        if re.match(r"g_v(SelfIllumTint|EmissiveColor|GlowColor)", nm, re.I):
            v = p.get("m_value")
            if isinstance(v, list) and len(v) >= 3:
                tint = [float(x) for x in v[:3]]
    if re.search(r"unlit|emissive|glow", str(d.get("m_shaderName", "")), re.I) and not emissive:
        # shader unlit costuma ser placa/neon acesa
        emissive = bool(re.search(r"emissive|glow", str(d.get("m_shaderName", "")), re.I))
    if tint is not None and max(tint) > 0 and (max(tint) - min(tint)) > 0.05:
        tint = norm_max(tint)  # tint ja e' linear no material
    else:
        tint = None
    return emissive, tint


# ------------------------------------------------------------------------------------------------
# selecao por nome
# ------------------------------------------------------------------------------------------------
def short_name(path):
    s = os.path.basename(path)
    s = re.sub(r"\.vmdl(_c)?$", "", s)
    s = re.sub(r"^n\d+_lr\d+_", "", s)
    s = re.sub(r"^node\d+_(world|prop\d*)_lr\d+_agg\d+_\d+_", "", s)
    s = re.sub(r"^c\d+_s_cb_(b_|bl_)?(no)?merge\d+_", "", s)
    s = re.sub(r"^agg_(merge|prop|nomerge)_", "", s)
    return s


def is_lamp_name(name):
    s = short_name(name).lower()
    return bool(RX_LAMP.search(s)) and not RX_LAMP_EXCL.search(s)


# ------------------------------------------------------------------------------------------------
# extracao de um mapa
# ------------------------------------------------------------------------------------------------
class MapExtractor:
    def __init__(self, s2v, game, cache, vpk, pak_index):
        self.s2v = s2v
        self.game = game
        self.vpk = vpk
        self.name = os.path.splitext(os.path.basename(vpk))[0]
        self.cache = os.path.join(cache, self.name)
        os.makedirs(self.cache, exist_ok=True)
        self.pak = os.path.join(game, "pak01_dir.vpk")
        self.pak_index = pak_index
        self.stats = {"validated_drawcalls": 0, "max_bound_err": 0.0, "bad_drawcalls": 0, "loose_drawcalls": 0,
                      "models_checked": 0, "bad_models": 0, "max_model_err": 0.0}
        self.notes = []

    # -- entidades --------------------------------------------------------------------------------
    def entity_lights(self, ents):
        out = []
        for e in ents:
            cls = e.get("classname", "")
            if not cls.startswith("light_") or cls in ("light_environment", "light_sky"):
                continue
            if "sky" in cls:
                continue
            if "enabled" in e and not truthy(e["enabled"]):
                continue
            o = vnum(e.get("origin"))
            if o is None:
                continue
            ang = vnum(e.get("angles"), 3, [0.0, 0.0, 0.0])
            rng = fnum(e.get("range"), 512.0) or 512.0
            rng = min(rng, 1200.0)
            cd = fnum(e.get("brightness_candelas"))
            if cd is not None and cd > 0:
                inten = cd / 100.0
            else:
                inten = 2.0 ** (fnum(e.get("brightness"), 0.0) or 0.0)
            inten = max(0.02, min(8.0, inten))
            col = entity_color(e)
            kind, d, cone = 0, [0.0, 0.0, 0.0], -1.0
            if cls in ("light_rect", "light_barn"):
                kind, d, cone = 1, forward_from_angles(ang[0], ang[1]), 0.0
            elif cls in ("light_spot", "light_ortho"):
                oa = fnum(e.get("outer_angle"), fnum(e.get("_cone"), 45.0))
                kind, d = 1, forward_from_angles(ang[0], ang[1])
                cone = math.cos(math.radians(min(oa, 89.9))) if cls == "light_spot" else 0.0
            elif cls in ("light_omni2", "light_omni", "light_capsule"):
                oa = fnum(e.get("outer_angle"), 180.0)
                if oa is not None and oa < 179.0:
                    kind, d = 1, forward_from_angles(ang[0], ang[1])
                    cone = math.cos(math.radians(oa))
            else:
                continue
            out.append({"pos": np.array(o), "rgb": col, "range": rng, "int": inten, "dir": d,
                        "cone": cone, "size": 0.0, "kind": kind, "emissive": 0, "src": cls})
        return out

    # -- recursos externos (models/...) ------------------------------------------------------------
    def which_vpk(self, path_c, map_files):
        if path_c in map_files:
            return self.vpk
        if path_c in self.pak_index:
            return self.pak
        return None

    def export_glbs(self, vpk, paths, tag):
        outdir = os.path.join(self.cache, "glb_" + tag)
        todo = [p for p in paths if not os.path.exists(self.glb_path(outdir, p))]
        if todo:
            self.s2v.decompile(vpk, todo, outdir, ["--gltf_export_format", "glb"],
                               single_out=lambda p: os.path.splitext(p)[0] + ".glb")
        return outdir

    @staticmethod
    def glb_path(outdir, p):
        return os.path.join(outdir, os.path.splitext(p)[0].replace("/", os.sep) + ".glb")

    # -- principal --------------------------------------------------------------------------------
    def run(self):
        t0 = time.time()
        files = self.s2v.vpk_list(self.vpk, os.path.join(self.cache, "list.txt"))
        fileset = set(files)
        ent_files = [f for f in files if re.match(r"maps/[^/]+/entities/.*\.vents_c$", f)]
        node_files = [f for f in files if re.match(r"maps/[^/]+/worldnodes/[^/]+\.vwnod_c$", f)]
        dec = os.path.join(self.cache, "dec")
        need = [f for f in ent_files + node_files if not os.path.exists(os.path.join(dec, f[:-2]))]
        if need:
            self.s2v.decompile(self.vpk, need, dec, single_out=lambda p: p[:-2])

        # entidades
        ents = []
        for f in ent_files:
            p = os.path.join(dec, f[:-2])
            if os.path.exists(p):
                ents += parse_vents(p)
            else:
                self.notes.append("entidades nao decompiladas: " + f)
        lights = self.entity_lights(ents)

        # world nodes -> fontes de luminaria
        world_models = {}   # modelo em espaco de mundo (sem transform) -> set(drawcall idx) ou None=todas
        inst_models = {}    # modelo -> lista de (matriz 3x4, drawcalls set|None)
        for f in node_files:
            p = os.path.join(dec, f[:-2])
            if not os.path.exists(p):
                continue
            node = kv3_parse(open(p, encoding="utf-8", errors="replace").read())
            for so in node.get("m_sceneObjects", []) or []:
                mdl = so.get("m_renderableModel") or ""
                if not mdl or not is_lamp_name(mdl):
                    continue
                tr = so.get("m_vTransform")
                m = np.array(tr, dtype=np.float64) if tr else np.hstack([np.eye(3), np.zeros((3, 1))])
                is_world = mdl.startswith("maps/") and np.allclose(m, np.hstack([np.eye(3), np.zeros((3, 1))]))
                if is_world:
                    world_models[mdl] = None
                else:
                    inst_models.setdefault(mdl, []).append((m, None))
            for ag in node.get("m_aggregateSceneObjects", []) or []:
                mdl = ag.get("m_renderableModel") or ""
                if not mdl or not is_lamp_name(mdl):
                    continue
                frags = ag.get("m_fragmentTransforms") or []
                fi = 0
                groups = {}
                for am in ag.get("m_aggregateMeshes", []) or []:
                    dc = am.get("m_nDrawCallIndex", 0)
                    if am.get("m_bHasTransform") and fi < len(frags):
                        key = tuple(np.round(np.array(frags[fi], dtype=np.float64).reshape(-1), 3))
                        groups.setdefault(key, set()).add(dc)
                        fi += 1
                    else:
                        cur = world_models.get(mdl, set())
                        if cur is not None:
                            cur.add(dc)
                        world_models[mdl] = cur
                for key, dcs in groups.items():
                    inst_models.setdefault(mdl, []).append((np.array(key).reshape(3, 4), dcs))

        # props-entidade com modelo de luminaria
        for e in ents:
            if not e.get("classname", "").startswith("prop_"):
                continue
            mdl = re.sub(r'^\w+:"?|"$', "", e.get("model", ""))
            if not mdl or not is_lamp_name(mdl):
                continue
            o = vnum(e.get("origin"))
            a = vnum(e.get("angles"), 3, [0.0, 0.0, 0.0])
            sc = vnum(e.get("scales"), 3, [1.0, 1.0, 1.0])
            if o is None:
                continue
            r = angle_matrix(*a) @ np.diag(sc)
            inst_models.setdefault(mdl, []).append((np.hstack([r, np.array(o).reshape(3, 1)]), None))

        # --- exporta geometria + MDAT -----------------------------------------------------------
        all_models = sorted(set(world_models) | set(inst_models))
        by_vpk = {}
        for mdl in all_models:
            pc = mdl + "_c" if not mdl.endswith("_c") else mdl
            v = self.which_vpk(pc, fileset)
            if v is None:
                self.notes.append("modelo nao achado: " + mdl)
                continue
            by_vpk.setdefault(v, []).append(pc)
        glb_dirs, mdat = {}, {}
        for v, paths in by_vpk.items():
            tag = "map" if v == self.vpk else "pak"
            glb_dirs[v] = self.export_glbs(v, paths, tag)
            mdat.update(self.s2v.block_dump(v, paths, "MDAT", os.path.join(self.cache, "mdat_" + tag)))

        # materiais
        mats = {}
        for pc, (txt, body) in mdat.items():
            # m_meshlets e' enorme e inutil aqui: corta antes do parse (o parse KV3 em python e' lento)
            txt = re.sub(r"\n(\t+)m_meshlets = \s*\n\1\[.*?\n\1\]", "", txt, flags=re.S)
            try:
                d = kv3_parse(txt) if txt else {}
            except Exception:
                d = {}
            dcs = []
            for so in d.get("m_sceneObjects", []) or []:
                for dc in so.get("m_drawCalls", []) or []:
                    dcs.append(dc.get("m_material", ""))
            bounds = []
            sbounds = None
            for so in d.get("m_sceneObjects", []) or []:
                for b in so.get("m_drawBounds", []) or []:
                    bounds.append((np.array(b["m_vMinBounds"]), np.array(b["m_vMaxBounds"])))
                if "m_vMinBounds" in so and sbounds is None:
                    sbounds = (np.array(so["m_vMinBounds"]), np.array(so["m_vMaxBounds"]))
            mats[pc] = (dcs, bounds, sbounds)
        mat_paths = sorted({m + "_c" for dcs, _, _ in mats.values() for m in dcs if m})
        mat_info = {}
        mv = {}
        for m in mat_paths:
            v = self.which_vpk(m, fileset)
            if v:
                mv.setdefault(v, []).append(m)
        for v, paths in mv.items():
            tag = "map" if v == self.vpk else "pak"
            dump = self.s2v.block_dump(v, paths, "DATA", os.path.join(self.cache, "vmat_" + tag))
            for pth, (txt, _) in dump.items():
                mat_info[pth[:-2]] = material_info(txt)

        fixtures = []
        for v, paths in by_vpk.items():
            for pc in paths:
                mdl = pc[:-2]
                gp = self.glb_path(glb_dirs[v], pc)
                if not os.path.exists(gp):
                    self.notes.append("glb faltando: " + pc)
                    continue
                try:
                    prims = read_glb(gp)
                except Exception as ex:
                    self.notes.append("glb ruim %s: %s" % (pc, ex))
                    continue
                dc_mats, dc_bounds, sc_bounds = mats.get(pc, ([], [], None))
                pole = bool(RX_POLE.search(short_name(mdl)))
                name_emit = bool(RX_EMIT_NAME.search(short_name(mdl))) and not RX_UNLIT_NAME.search(short_name(mdl))

                def prim_emissive(i):
                    if i < len(dc_mats) and dc_mats[i]:
                        mi = mat_info.get(dc_mats[i])
                        mname = os.path.basename(dc_mats[i])
                        if mi and mi[0]:
                            return True
                        if RX_EMIT_NAME.search(mname) and not RX_UNLIT_NAME.search(mname):
                            return True
                    return name_emit

                def prim_tint(i):
                    if i < len(dc_mats) and dc_mats[i]:
                        mi = mat_info.get(dc_mats[i])
                        if mi and mi[1]:
                            return mi[1]
                    return None

                src_prims = []
                for i, (pg, idx) in enumerate(prims):
                    ps = gltf_to_source(pg)
                    if idx is None:
                        idx = np.arange(len(ps) - len(ps) % 3)
                    src_prims.append((ps, idx))

                # validacao do transform (so modelos de worldnodes, cuja geometria ja esta em mundo):
                #  1) AABB de TODOS os vertices == m_vMinBounds/m_vMaxBounds do scene object do MDAT
                #  2) AABB por draw call vs m_drawBounds (alguns agregados tem drawBounds frouxos -> so conta)
                if mdl.startswith("maps/") and src_prims:
                    allp = np.concatenate([ps[np.unique(idx)] for ps, idx in src_prims if len(idx)])
                    if sc_bounds is not None and len(allp):
                        err = max(np.abs(allp.min(axis=0) - sc_bounds[0]).max(),
                                  np.abs(allp.max(axis=0) - sc_bounds[1]).max())
                        self.stats["models_checked"] += 1
                        self.stats["max_model_err"] = max(self.stats["max_model_err"], float(err))
                        if err > 1.0:
                            self.stats["bad_models"] += 1
                            self.notes.append("AABB diverge (%.0fu): %s" % (err, short_name(mdl)))
                    if len(dc_bounds) == len(src_prims):
                        for (ps, idx), (bmn, bmx) in zip(src_prims, dc_bounds):
                            if len(idx) == 0:
                                continue
                            u = ps[np.unique(idx)]
                            err = max(np.abs(u.min(axis=0) - bmn).max(), np.abs(u.max(axis=0) - bmx).max())
                            self.stats["validated_drawcalls"] += 1
                            if err <= 1.0:
                                self.stats["max_bound_err"] = max(self.stats["max_bound_err"], float(err))
                            else:
                                inside = np.all(u.min(axis=0) >= bmn - 1) and np.all(u.max(axis=0) <= bmx + 1)
                                self.stats["loose_drawcalls" if inside else "bad_drawcalls"] += 1

                # geometria em espaco de mundo (agregados mesclados)
                if mdl in world_models:
                    sel = world_models[mdl]
                    comps_e, comps_n = [], []
                    tints = []
                    for i, (ps, idx) in enumerate(src_prims):
                        if sel is not None and len(sel) and i not in sel:
                            continue
                        if len(idx) < 3:
                            continue
                        cs = components(ps, idx)
                        (comps_e if prim_emissive(i) else comps_n).extend(cs)
                        t = prim_tint(i)
                        if t:
                            tints.append(t)
                    new = fixtures_from_world_geometry(comps_e + comps_n, pole)
                    # emissivo: a luminaria contem algum componente de draw call emissivo
                    cen = np.array([c.mean(axis=0) for c in comps_e]) if comps_e else None
                    for fx in new:
                        em = 0
                        if cen is not None:
                            inside = np.all((cen >= fx["min"] - 0.5) & (cen <= fx["max"] + 0.5), axis=1)
                            em = 1 if inside.any() else 0
                        fx["emissive"] = em
                        fx["_mdl"] = mdl
                        fx["_tint"] = tints[0] if tints else None
                    fixtures += new

                # instancias (scene object com transform, fragmento, prop-entidade)
                for (m, dcs) in inst_models.get(mdl, []):
                    pts = []
                    em = False
                    tint = None
                    for i, (ps, idx) in enumerate(src_prims):
                        if dcs is not None and i not in dcs:
                            continue
                        u = ps[np.unique(idx)] if len(idx) else ps
                        pts.append(u)
                        em = em or prim_emissive(i)
                        tint = tint or prim_tint(i)
                    if not pts:
                        continue
                    pts = np.concatenate(pts) @ m[:, :3].T + m[:, 3]
                    fx = fixture_from_points(pts, pole)
                    if fx is None:
                        continue
                    fx["emissive"] = 1 if em else 0
                    fx["_mdl"] = mdl
                    fx["_tint"] = tint
                    fixtures.append(fx)

        fixtures = dedup_fixtures(fixtures)

        # cor das luminarias: luz-entidade mais proxima; senao tint do material; senao 3000K
        epos = np.array([l["pos"] for l in lights]) if lights else np.zeros((0, 3))
        warm = norm_max([srgb_to_linear(c) for c in kelvin_srgb(DEFAULT_FIXTURE_K)])
        out_fx = []
        for fx in fixtures:
            rgb = None
            if len(epos):
                d = np.linalg.norm(epos - fx["pos"], axis=1)
                j = int(np.argmin(d))
                if d[j] <= COLOR_PICK_RADIUS:
                    rgb = lights[j]["rgb"]
            if rgb is None:
                rgb = fx.get("_tint") or warm
            out_fx.append({"pos": fx["pos"], "rgb": rgb, "range": 0.0, "int": 1.0, "dir": [0.0, 0.0, 0.0],
                           "cone": -1.0, "size": fx["size"], "kind": 2, "emissive": fx["emissive"],
                           "src": fx["_mdl"], "min": fx["min"], "max": fx["max"]})
        self.lights = lights + out_fx
        self.lights.sort(key=lambda l: (l["kind"], float(l["pos"][0])))
        self.elapsed = time.time() - t0
        return self


def dedup_fixtures(fx):
    """junta luminarias a < 12u, ou centro dentro do AABB da outra (lampada dentro da carcaca)"""
    fx = sorted(fx, key=lambda f: (-f["emissive"], -f["size"]))
    keep = []
    for f in fx:
        dup = None
        for k in keep:
            if np.linalg.norm(k["pos"] - f["pos"]) < DEDUP_DIST:
                dup = k
                break
            if np.all(f["pos"] >= k["min"] - 2) and np.all(f["pos"] <= k["max"] + 2) and f["size"] <= k["size"] * 1.25 \
                    and np.linalg.norm(k["pos"] - f["pos"]) < max(DEDUP_DIST, 0.5 * k["size"]):
                dup = k
                break
        if dup is None:
            keep.append(f)
        else:
            dup["emissive"] = max(dup["emissive"], f["emissive"])
            if dup.get("_tint") is None:
                dup["_tint"] = f.get("_tint")
    return keep


# ------------------------------------------------------------------------------------------------
# saida C++
# ------------------------------------------------------------------------------------------------
def fmt(v, d):
    s = ("%." + str(d) + "f") % v
    if "." in s:
        s = s.rstrip("0").rstrip(".")
    if s in ("-0", ""):
        s = "0"
    return s + "f" if "." in s else s


def write_header(path, maps, total_secs):
    lines = []
    tot = {0: 0, 1: 0, 2: 0}
    for m in maps:
        for l in m.lights:
            tot[l["kind"]] += 1
    lines.append("// GERADO por tools/nightlights/extract.py — nao editar a mao.")
    lines.append("// %s | %d mapas | %d luzes (omni %d, spot %d, luminarias %d)" % (
        datetime.date.today().isoformat(), len(maps), sum(tot.values()), tot[0], tot[1], tot[2]))
    lines.append("#pragma once")
    lines.append("#include <cstdint>")
    lines.append("")
    lines.append("namespace features::world::night_lights_data {")
    lines.append("")
    lines.append("    enum kind : std::uint8_t { k_omni = 0, k_spot = 1, k_fixture = 2 };")
    lines.append("")
    lines.append("    struct light")
    lines.append("    {")
    lines.append("        float x, y, z;          // mundo (unidades Source)")
    lines.append("        float r, g, b;          // cor LINEAR 0..1 (sRGB->linear, normalizada pelo maior canal)")
    lines.append("        float range;            // alcance (u). Entidade: `range` do mapa (cap 1200). Fixture: 0 (runtime decide).")
    lines.append("        float intensity;        // relativa. Entidade: brightness_candelas/100 (se ausente: 2^brightness), clamp [0.02, 8]. Fixture: 1.")
    lines.append("        float dx, dy, dz;       // direcao (unit) p/ k_spot; 0,0,0 p/ omni/fixture")
    lines.append("        float cone_cos;         // k_spot: cos do meio-angulo do cone (rect/barn = 0 => hemisferio); omni/fixture: -1")
    lines.append("        float size;             // fixture: maior extensao do cluster (u); entidade: 0")
    lines.append("        std::uint8_t kind;")
    lines.append("        std::uint8_t emissive;  // 1 se o material da luminaria e' emissivo/lampada acesa, senao 0")
    lines.append("    };")
    lines.append("")
    lines.append("    struct map_entry")
    lines.append("    {")
    lines.append("        const char* name;       // \"de_mirage\"")
    lines.append("        const light* lights;")
    lines.append("        std::uint16_t count;")
    lines.append("    };")
    lines.append("")
    for m in maps:
        if not m.lights:
            continue
        lines.append("    inline constexpr light k_%s[] = {" % m.name)
        for l in m.lights:
            p, c, d = l["pos"], l["rgb"], l["dir"]
            lines.append("        {%s,%s,%s, %s,%s,%s, %s,%s, %s,%s,%s, %s,%s,%d,%d}," % (
                fmt(p[0], 1), fmt(p[1], 1), fmt(p[2], 1),
                fmt(c[0], 3), fmt(c[1], 3), fmt(c[2], 3),
                fmt(l["range"], 0), fmt(l["int"], 3),
                fmt(d[0], 3), fmt(d[1], 3), fmt(d[2], 3),
                fmt(l["cone"], 3), fmt(l["size"], 1), l["kind"], l["emissive"]))
        lines.append("    };")
        lines.append("")
    lines.append("    inline constexpr map_entry k_maps[] = {")
    for m in maps:
        if m.lights:
            lines.append("        { \"%s\", k_%s, %d }," % (m.name, m.name, len(m.lights)))
    lines.append("    };")
    lines.append("")
    lines.append("} // namespace features::world::night_lights_data")
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    return os.path.getsize(path)


def plot_map(m, png):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    fig, ax = plt.subplots(figsize=(12, 12), dpi=110)
    sty = {0: ("o", "omni (entidade)"), 1: ("^", "spot/rect/barn (entidade)"), 2: ("s", "luminaria")}
    for k, (mk, lab) in sty.items():
        ls = [l for l in m.lights if l["kind"] == k]
        if not ls:
            continue
        xs = [l["pos"][0] for l in ls]
        ys = [l["pos"][1] for l in ls]
        cs = [np.clip(np.array(l["rgb"]) ** (1 / 2.2), 0, 1) for l in ls]
        ec = ["k" if (k != 2 or not l["emissive"]) else "r" for l in ls]
        ax.scatter(xs, ys, c=cs, marker=mk, s=40 if k == 2 else 22, edgecolors=ec, linewidths=0.6, label=lab)
    ax.set_facecolor("#20242c")
    ax.set_aspect("equal")
    ax.grid(alpha=0.2)
    ax.legend(loc="upper right")
    ax.set_title("%s: %d luzes (borda vermelha = luminaria emissiva)" % (m.name, len(m.lights)))
    fig.tight_layout()
    fig.savefig(png)
    plt.close(fig)


# ------------------------------------------------------------------------------------------------
def main():
    ap = argparse.ArgumentParser(description="extrai luzes dos mapas do CS2 -> night_lights_table.hpp")
    ap.add_argument("--maps", default="", help="lista separada por virgula (padrao: todos)")
    ap.add_argument("--out", default=DEF_OUT)
    ap.add_argument("--cli", default=DEF_CLI)
    ap.add_argument("--game", default=DEF_GAME, help="pasta game\\csgo")
    ap.add_argument("--cache", default=os.path.join(tempfile.gettempdir(), "amphs_nightlights"))
    ap.add_argument("--jobs", type=int, default=6)
    ap.add_argument("--plot", default="", help="png top-down de um mapa: <mapa>=<arquivo.png>")
    ap.add_argument("--dump", default="", help="json com todas as luzes (debug)")
    a = ap.parse_args()

    t0 = time.time()
    os.makedirs(a.cache, exist_ok=True)
    s2v = S2V(a.cli)
    mapdir = os.path.join(a.game, "maps")
    vpks = sorted(os.path.join(mapdir, f) for f in os.listdir(mapdir)
                  if f.endswith(".vpk") and not SKIP_VPK.search(os.path.splitext(f)[0]))
    if a.maps:
        want = {m.strip() for m in a.maps.split(",") if m.strip()}
        vpks = [v for v in vpks if os.path.splitext(os.path.basename(v))[0] in want]
    pak = os.path.join(a.game, "pak01_dir.vpk")
    pak_index = set(s2v.vpk_list(pak, os.path.join(a.cache, "pak01_list.txt")))
    log("pak01: %d arquivos; %d mapas" % (len(pak_index), len(vpks)))

    results = []
    with cf.ThreadPoolExecutor(max_workers=a.jobs) as ex:
        futs = {ex.submit(MapExtractor(s2v, a.game, a.cache, v, pak_index).run): v for v in vpks}
        for f in cf.as_completed(futs):
            try:
                r = f.result()
            except Exception as e:
                log("ERRO em %s: %r" % (futs[f], e))
                raise
            results.append(r)
            c = [sum(1 for l in r.lights if l["kind"] == k) for k in (0, 1, 2)]
            st = r.stats
            log("%-18s omni %4d  spot %4d  fixture %4d | AABB modelo ok %d/%d (err max %.3fu) | drawBounds ok %d,"
                " frouxos %d, ruins %d | %.1fs %s" % (
                    r.name, c[0], c[1], c[2], st["models_checked"] - st["bad_models"], st["models_checked"],
                    st["max_model_err"], st["validated_drawcalls"] - st["bad_drawcalls"] - st["loose_drawcalls"],
                    st["loose_drawcalls"], st["bad_drawcalls"], r.elapsed,
                    ("| " + "; ".join(r.notes[:3])) if r.notes else ""))
    results.sort(key=lambda r: r.name)
    size = write_header(a.out, results, time.time() - t0)
    log("header: %s (%.1f KB)" % (a.out, size / 1024.0))
    if a.plot:
        mname, png = a.plot.split("=", 1)
        for r in results:
            if r.name == mname:
                plot_map(r, png)
                log("plot: " + png)
    if a.dump:
        js = {r.name: [{k: (v.tolist() if isinstance(v, np.ndarray) else v) for k, v in l.items()}
                       for l in r.lights] for r in results}
        json.dump(js, open(a.dump, "w"), indent=0)
    log("tempo total: %.1fs" % (time.time() - t0))


if __name__ == "__main__":
    main()
