"""Candidatos a pixel surf / airstuck pelo criterio do RE (tests/PIXEL_SURF_PHYSICS_RE.md, 2026-10-08).

Uso:
    python -I find_spots.py de_mirage [de_dust2 ...] [--data C:/Users/mahir/cs2_mapdata] [--top 30]
    python -I find_spots.py de_mirage --legacy        (modelo v1 antigo -> spots_v1.*; ver find_spots_v1.py)

Le   <data>/<mapa>/collision.npz   (extract.py novo: precisa de mesh_nodes / tri_mesh)
Gera <data>/<mapa>/spots.bin        PXM2, todos os candidatos (struct em PIXEL_MAP_DATA.md, secao v2)
     <data>/<mapa>/spots_embed.bin  PXC2, filtro recomendado + dedupe, 32 B/spot (para embutir)
     <data>/<mapa>/spots.csv        todos os candidatos, legivel, com setpos
     <data>/<mapa>/stats.json

Mecanismo (RE): o cast hull x RnMesh e SAT por triangulo. Com o fundo do hull 1/32 acima do TOPO de um
triangulo de parede B e a lateral a 0<g<1/32 da parede, o eixo z (do box ou o eixo de aresta x^e = z)
devolve n=(0,0,1) com fraction 0 -> "chao fantasma" que o ground check (trace vertical) nao ve.
  * Wings (BuildMeshWings 1, montadas no load por sub_180165750/1669B0): adjacencia por INDICE de vertice
    dentro do mesmo RnMesh (material nao entra). Aresta com 1 triangulo -> wing -1; com >2 -> -2.
    O cast so usa o SAT com wings (0x243770) se as 3 wings do triangulo forem >= 0; senao o triangulo
    inteiro vai pelo SAT sem correcao (0x244380).
  * Com wings, normal vinda de eixo de ARESTA e presa no cone [n_B, n_vizinho] -> costura coplanar soldada
    vira n_parede (morta). Eixo do BOX (z) nunca e corrigido -> topo em VERTICE funciona mesmo com wings.
  * E5: varios triangulos dao fraction 0 (B embaixo -> z; A = parede de cima -> n_parede). Ganha o PRIMEIRO
    visitado na BVH do mesh (comparacao '<' estrita + saida antecipada em fraction 0). A ordem da BVH
    (RnNode: filho esquerdo = no+1, direito = no+offset; visita primeiro o direito se
    max_esq[eixo] <= S[eixo], S = centro do hull) e reproduzida aqui com m_Nodes. Entre shapes diferentes
    (outro mesh / hull) a ordem do broadphase nao e conhecida -> e5 = 1 (misto).
"""
import argparse
import json
import math
import os
import struct
import sys
import time

import numpy as np
from scipy.spatial import cKDTree

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import geom  # noqa: E402
import nav as navmod  # noqa: E402

DATA = r'C:\Users\mahir\cs2_mapdata'

# ---- constantes do RE ----
SKIN = 1.0 / 32.0          # skin do SAT
GAP = 1.0 / 64.0           # gap lateral usado no teste (0 < g < 1/32; menor = mais ticks de hold)
HALF = 16.0                # hull 32x32
H_STAND, H_DUCK = 72.0, 54.0
JUMP_H = 57.0              # apice do pulo parado: sv_jump_impulse 301.993377^2 / (2*800) = 57.0
DUCK_LIFT = 9.0            # duck no ar: origin.z += 9 sem sweep (pes sobem 9)
CAT_DOWN = 2.0             # CategorizePosition traca ate origin-2: costura a <=2 u do chao = chao real
WALL_NZ = 0.1              # parede "quase vertical" (o RE nao fixa numero; 0.1 = 5.7 graus, herdado do v1)
EDGE_SLOPE = 0.1           # aresta superior "quase horizontal" (|dz|/L); acima disso o eixo de aresta
#                            inclina no plano da parede (n.z = cos(alfa)) e vira rampa
NZ_WALK = 0.7              # sv_walkable_normal / sv_standable_normal
D_IN, D_DOWN = 0.0333, 0.195   # deslocamento por tick no sweep do hold (2.13 u/s para dentro; vz ~ -12.47)
MIN_TOP_H = 0.25           # o 3o vertice tem que estar pelo menos isso abaixo do topo

REASONS = ['none', 'mesh_border', 'cross_mesh', 'material_change', 't_junction', 'vertex_top',
           'non_coplanar', 'tri_unwinged', 'nonmanifold']
R = {n: i for i, n in enumerate(REASONS)}
REASON_BASE = {'cross_mesh': 30, 't_junction': 30, 'material_change': 28, 'mesh_border': 26,
               'nonmanifold': 24, 'tri_unwinged': 24, 'vertex_top': 18, 'non_coplanar': 6}
KIND_FEET, KIND_HEAD_RETIRED, KIND_DUCK_LIFT = 1, 2, 3
KIND_NAME = {1: 'feet', 2: 'head', 3: 'duck_lift'}

F_STAND_CLEAR, F_DUCK_CLEAR, F_REACH_JUMP, F_REACH_DUCK = 1, 2, 4, 8
F_WALLJUMP, F_AIRSTUCK, F_OPEN_TOP, F_MAT_CHANGE = 16, 32, 64, 128
F_WALL_CLIP, F_FLOOR_OK, F_B_HULL, F_SHAPES_MIXED = 256, 512, 1024, 2048
F_B_UNWINGED, F_SLOPED, F_NAV = 4096, 8192, 16384

SPOT_FMT = '<3f3f3f3fffI4BHH'      # pxm2_spot, 68 B
SPOT_SIZE = struct.calcsize(SPOT_FMT)
EMB_FMT = '<3f2ffH4BH'              # pxm2_embed, 32 B
EMB_SIZE = struct.calcsize(EMB_FMT)
EMBED_MAX_BYTES = 200 * 1024


def unit(v):
    return v / max(float(np.linalg.norm(v)), 1e-30)


class Map:
    def __init__(self, d):
        z = np.load(os.path.join(d, 'collision.npz'))
        if 'mesh_nodes' not in z.files:
            raise SystemExit('collision.npz sem mesh_nodes: rode o extract.py novo de novo (usa o cache do CLI)')
        with open(os.path.join(d, 'collision.json'), encoding='utf-8') as f:
            info = json.load(f)
        self.V = z['verts'].astype(np.float64)
        self.T = z['tris'].astype(np.int64)
        self.src = z['tri_src']
        self.part = z['tri_part']
        self.mat = z['tri_mat']
        self.attr = z['tri_attr']
        self.tmesh = z['tri_mesh']
        self.real = z['tri_edge_real']
        self.solid = z['tri_player'] == 1
        clip_attr = np.array([('playerclip' in [s.lower() for s in a['interact_as']]) for a in info['attributes']]
                             + [False] * 256)
        self.clip = clip_attr[self.attr]
        nmesh = len(z['mesh_tri_start'])
        self.shape = np.where(self.tmesh >= 0, self.tmesh, nmesh + self.part).astype(np.int64)
        self.tri_start = z['mesh_tri_start'].astype(np.int64)
        ns = z['mesh_node_start']
        nodes = z['mesh_nodes']
        nf = nodes.view(np.float32)
        self.bvh = []
        for m in range(nmesh):
            a, b = ns[m], ns[m + 1]
            self.bvh.append((nf[a:b, 0:3].astype(np.float64), nf[a:b, 4:7].astype(np.float64),
                             nodes[a:b, 3].astype(np.int64), nodes[a:b, 7].astype(np.int64)))
        self.N, self.A = geom.tri_normals(self.V, self.T)
        sid = np.where(self.solid & (self.A > 1e-9))[0]
        self.sid = sid
        self.grid = geom.Grid(self.V, self.T, sid, 64.0)
        walk = sid[self.N[sid, 2] >= NZ_WALK]
        self.fgrid = geom.Grid(self.V, self.T, walk, (64.0, 64.0, 1e6))
        self.zmax = self.V[self.T][:, :, 2].max(1)
        self._adjacency()

    # ---------- adjacencia por indice (igual ao sub_180165750) ----------
    def _adjacency(self):
        T = self.T
        nt = len(T)
        a = np.stack([T[:, 0], T[:, 1], T[:, 2]], 1)
        b = np.stack([T[:, 1], T[:, 2], T[:, 0]], 1)
        lo, hi = np.minimum(a, b), np.maximum(a, b)
        key = lo * (len(self.V) + 1) + hi
        key[lo == hi] = -1 - np.arange(nt * 3).reshape(nt, 3)[lo == hi]  # aresta degenerada: unica
        flat = key.ravel()
        _, inv, cnt = np.unique(flat, return_inverse=True, return_counts=True)
        inv = inv.ravel()
        self.ecnt = cnt[inv].reshape(nt, 3)
        self.ecnt[lo == hi] = 0
        # vizinho quando a aresta tem exatamente 2 triangulos
        other = np.full(nt * 3, -1, np.int64)
        two = np.where(cnt[inv] == 2)[0]
        o = two[np.argsort(inv[two], kind='stable')]
        pa, pb = o[0::2], o[1::2]
        other[pa] = pb // 3
        other[pb] = pa // 3
        self.other = other.reshape(nt, 3)
        self.winged = (self.tmesh >= 0) & (self.ecnt == 2).all(1)

    # ---------- consultas ----------
    def box_blocked(self, center, half):
        lo, hi = center - half, center + half
        c = self.grid.query(lo, hi)
        if not len(c):
            return False
        return bool(geom.tris_overlap_box(self.V[self.T[c]], center, half).any())

    def clearance(self, cxy, bot):
        """F_STAND_CLEAR|F_DUCK_CLEAR para o hull com o fundo em `bot` (uma consulta so; duck cabe no stand)."""
        hs = np.array([HALF - 1e-3, HALF - 1e-3, H_STAND / 2 - 1e-3])
        cs = np.array([cxy[0], cxy[1], bot + H_STAND / 2])
        c = self.grid.query(cs - hs, cs + hs)
        if not len(c):
            return F_STAND_CLEAR | F_DUCK_CLEAR
        P = self.V[self.T[c]]
        if not geom.tris_overlap_box(P, cs, hs).any():
            return F_STAND_CLEAR | F_DUCK_CLEAR
        hd = np.array([HALF - 1e-3, HALF - 1e-3, H_DUCK / 2 - 1e-3])
        cd = np.array([cxy[0], cxy[1], bot + H_DUCK / 2])
        return 0 if geom.tris_overlap_box(P, cd, hd).any() else F_DUCK_CLEAR

    def floor_below(self, x, y, ztop, half=HALF - 1.0):
        """(z, tri) do chao andavel mais alto (n.z>=0.7) sob o footprint, <= ztop."""
        c = self.fgrid.query((x - half, y - half, -1e5), (x + half, y + half, 1e5))
        if not len(c):
            return None, -1
        P = self.V[self.T[c]]
        n = self.N[c]
        best, bt = None, -1
        for sx, sy in ((0, 0), (-half, -half), (half, -half), (-half, half), (half, half)):
            px, py = x + sx, y + sy
            ins = geom.point_in_tri_xy(px, py, P)
            if not ins.any():
                continue
            k = np.where(ins)[0]
            zz = P[k, 0, 2] - ((px - P[k, 0, 0]) * n[k, 0] + (py - P[k, 0, 1]) * n[k, 1]) / n[k, 2]
            ok = zz <= ztop + 0.05
            if ok.any():
                j = np.argmax(np.where(ok, zz, -1e30))
                if best is None or zz[j] > best:
                    best, bt = float(zz[j]), int(c[k[j]])
        return best, bt

    def bvh_first(self, m, S, lo, hi, want):
        """primeiro triangulo (indice local) de `want` na ordem de travessia da BVH do mesh m (0x245a10)."""
        mn, mx, w0, w1 = self.bvh[m]
        if not len(mn):
            return None
        stack = [0]
        while stack:
            i = stack.pop()
            if (mn[i, 0] > hi[0] or mn[i, 1] > hi[1] or mn[i, 2] > hi[2] or
                    mx[i, 0] < lo[0] or mx[i, 1] < lo[1] or mx[i, 2] < lo[2]):
                continue
            w = int(w0[i])
            typ = w >> 30
            if typ == 3:
                off = int(w1[i])
                for t in range(off, off + (w & 0x3FFFFFFF)):
                    if t in want:
                        return t
                continue
            left, right = i + 1, i + (w & 0x3FFFFFFF)
            if mx[left, typ] - S[typ] <= 0.0:
                stack.append(left)
                stack.append(right)     # visita o direito primeiro
            else:
                stack.append(right)
                stack.append(left)
        return None


# ---------------------------------------------------------------------------------------------------------
def classify_below(M, t, bot, cxy, nh, ext):
    """triangulo t inteiramente abaixo do fundo do hull: devolve True se o bump 0 contra ele da n=(0,0,1)."""
    P = M.V[M.T[t]]
    z = P[:, 2]
    zt = z.max()
    tops = np.where(z >= zt - 1e-3)[0]
    # footprint do hull (expandido por gap+skin) em xy
    inside = (np.abs(P[:, 0] - cxy[0]) <= ext[0]) & (np.abs(P[:, 1] - cxy[1]) <= ext[1])
    if M.src[t] == 1:
        return True                                   # hull embaixo: topo/eixo z (cast de hull nao foi RE)
    if M.N[t, 2] >= NZ_WALK:
        return True                                   # chao embaixo (face z)
    if len(tops) == 1 and inside[tops[0]]:
        return True                                   # topo em vertice dentro do footprint: eixo z do box
    if len(tops) >= 2 and inside[tops].any():
        if not M.winged[t]:
            return True                               # aresta horizontal sem wing: eixo de aresta = z, sem correcao
        # com wing: corrigido para o cone [n_t, n_viz]; so sobra se o vizinho for chao
        for i in range(3):
            j = (i + 1) % 3
            if z[i] >= zt - 1e-3 and z[j] >= zt - 1e-3:
                g = M.other[t, i]
                return bool(g >= 0 and M.N[g, 2] >= NZ_WALK)
        return False
    # o footprint so pega um trecho inclinado: o eixo de aresta inclina no plano da parede (n.z = cos alfa).
    # Sem wing isso e uma "rampa" standable se alfa <= 45 graus; com wing vira n_parede.
    if M.winged[t]:
        return False
    tv = tops[0]
    sl = [abs(P[o, 2] - P[tv, 2]) / max(np.linalg.norm(P[o, :2] - P[tv, :2]), 1e-9) for o in range(3) if o != tv]
    return min(sl) <= 1.0


def e5_eval(M, cxy, bot, H, nh):
    """simula o bump 0 do hold: quem da fraction 0 e quem e visitado primeiro. -> (e5, nshapes, first_good_B)"""
    ext = np.array([HALF + GAP + SKIN + 0.01, HALF + GAP + SKIN + 0.01])
    center = np.array([cxy[0], cxy[1], bot + H / 2])
    half = np.array([HALF + SKIN + 1e-4, HALF + SKIN + 1e-4, H / 2 + SKIN + 1e-4])
    lo, hi = center - half, center + half
    c = M.grid.query(lo, hi)
    if not len(c):
        return 0, 0
    c = c[geom.tris_overlap_box(M.V[M.T[c]], center, half)]
    D = np.array([-nh[0] * D_IN, -nh[1] * D_IN, -D_DOWN])
    c = c[M.N[c] @ D < -1e-7]                         # afastando/paralelo = rejeitado pelo SAT
    if not len(c):
        return 0, 0
    good = {}
    for t in c:
        t = int(t)
        if M.zmax[t] <= bot - 1e-4:
            good[t] = classify_below(M, t, bot, cxy, nh, ext)
        else:
            good[t] = False                           # parede de cima (A) ou algo dentro da faixa do hull
    firsts = []
    for s in np.unique(M.shape[c]):
        ts = c[M.shape[c] == s]
        m = int(M.tmesh[ts[0]])
        if m >= 0:
            base = M.tri_start[m]
            want = {int(t - base) for t in ts}
            f = M.bvh_first(m, center, lo - 0.1, hi + 0.1, want)
            if f is None:                             # BVH nao achou (nao deveria): pior caso
                firsts.append(all(good[int(t)] for t in ts) and False)
            else:
                firsts.append(good[int(f + base)])
        else:
            firsts.append(all(good[int(t)] for t in ts))
    if all(firsts):
        return 2, len(firsts)
    if any(firsts):
        return 1, len(firsts)
    return 0, len(firsts)


def find_continuation(M, f, p0, p1, n, h):
    """(wall, ledge): triangulo que continua a parede ACIMA da aresta p0-p1 (qualquer shape, a < 0.06 do plano)
    e triangulo de chao logo atras da aresta na altura dela (ledge). Cada um pode ser None."""
    lo = np.minimum(p0, p1) - np.array([0.1, 0.1, 0.05])
    hi = np.maximum(p0, p1) + np.array([0.1, 0.1, 0.6])
    c = M.grid.query(lo, hi)
    c = c[c != f]
    if not len(c):
        return None, None
    P = M.V[M.T[c]]
    nc = M.N[c]
    nh = unit(np.array([n[0], n[1], 0.0]))
    best, ledge = None, None
    for s in (0.1, 0.3, 0.5, 0.7, 0.9):
        q = p0 + (p1 - p0) * s
        for kind, qq, sel in (('wall', q + np.array([0, 0, 0.5]), nc @ n > 0.7),
                              ('ledge', q - nh * 0.5 + np.array([0, 0, 0.02]), nc[:, 2] >= NZ_WALK)):
            k = np.where(sel)[0]
            if not len(k):
                continue
            d = np.einsum('ij,ij->i', qq - P[k, 0], nc[k])
            k = k[np.abs(d) < (0.06 if kind == 'wall' else 0.1)]
            for j in k:
                A = P[j]
                x = qq - nc[j] * ((qq - A[0]) @ nc[j])
                v0, v1, v2 = A[1] - A[0], A[2] - A[0], x - A[0]
                d00, d01, d11, d20, d21 = v0 @ v0, v0 @ v1, v1 @ v1, v2 @ v0, v2 @ v1
                den = d00 * d11 - d01 * d01
                if den <= 1e-20:
                    continue
                vv = (d11 * d20 - d01 * d21) / den
                ww = (d00 * d21 - d01 * d20) / den
                if vv >= -1e-3 and ww >= -1e-3 and vv + ww <= 1 + 1e-3:
                    if kind == 'ledge':
                        if ledge is None:
                            ledge = int(c[j])
                    elif best is None:
                        best = int(c[j])
        if best is not None:
            break
    return best, ledge


def tjunction_on(vtree, vpos, a, b):
    m = (a + b) / 2
    L = np.linalg.norm(b - a)
    near = vtree.query_ball_point(m, L / 2 + 1e-3)
    if not near:
        return False
    q = vpos[near]
    d = (b - a) / L
    t = (q - a) @ d
    perp = np.linalg.norm((q - a) - np.outer(t, d), axis=1)
    return bool(((t > 1e-2) & (t < L - 1e-2) & (perp < 1e-3)).any())


# ---------------------------------------------------------------------------------------------------------
def collect(M, st):
    """triangulos de parede B com topo em aresta horizontal ou em vertice -> lista de candidatos crus."""
    B = M.sid[np.abs(M.N[M.sid, 2]) < WALL_NZ]
    P = M.V[M.T[B]]
    z = P[:, :, 2]
    st['wall_tris'] = int(len(B))
    out = []
    used = np.zeros(len(B), bool)
    for i in range(3):
        j, k = (i + 1) % 3, (i + 2) % 3
        dv = P[:, j] - P[:, i]
        L = np.linalg.norm(dv, axis=1)
        slope = np.abs(dv[:, 2]) / np.maximum(L, 1e-9)
        ok = (np.minimum(z[:, i], z[:, j]) > z[:, k] + MIN_TOP_H) & (slope < EDGE_SLOPE) & (L >= 1.0) & ~used
        hull = M.src[B] == 1
        ok &= ~hull | (((M.real[B] >> i) & 1) == 1)
        used |= ok
        for q in np.where(ok)[0]:
            out.append(('edge', int(B[q]), i))
    # topo em vertice (so mesh; hull nao tem eixo de aresta de triangulo)
    zs = np.sort(z, 1)
    vt = (~used) & (M.src[B] == 0) & (zs[:, 2] - zs[:, 1] >= MIN_TOP_H)
    top = np.argmax(z, 1)
    for q in np.where(vt)[0]:
        p = P[q]
        t = top[q]
        okv = True
        for o in range(3):
            if o == t:
                continue
            dv = p[o] - p[t]
            if abs(dv[2]) / max(np.linalg.norm(dv), 1e-9) < EDGE_SLOPE:
                okv = False
        if okv:
            out.append(('vertex', int(B[q]), int(t)))
    st['top_edges'] = sum(1 for o in out if o[0] == 'edge')
    st['vertex_tops'] = sum(1 for o in out if o[0] == 'vertex')
    return out


def motive(M, kind, f, i, vtree, vpos, st):
    """(reason, flags, p0, p1) ou None se a costura e morta (wing) / ledge."""
    n = M.N[f]
    P = M.V[M.T[f]]
    flags = 0
    if M.clip[f]:
        flags |= F_WALL_CLIP
    if M.src[f] == 0 and not M.winged[f]:
        flags |= F_B_UNWINGED
    if kind == 'vertex':
        return 'vertex_top', flags, P[i], P[i]
    p0, p1 = P[i], P[(i + 1) % 3]
    h = max(p0[2], p1[2])
    ec = int(M.ecnt[f, i])
    if M.src[f] == 1:
        flags |= F_B_HULL
        g, _ = find_continuation(M, f, p0, p1, n, h)
        if g is not None and M.shape[g] != M.shape[f]:
            if M.mat[g] != M.mat[f]:
                flags |= F_MAT_CHANGE
            return 'cross_mesh', flags, p0, p1
        st['skip_hull_no_cross'] = st.get('skip_hull_no_cross', 0) + 1
        return None
    if ec == 2:
        g = int(M.other[f, i])
        if M.N[g, 2] >= NZ_WALK:
            # quina com chao: ledge aberto = edgebug (fora do escopo). So vale se outra parede cobre o chao
            # logo acima da aresta (peca empilhada / prateleira < 1/32): o vizinho chao deixa z no cone da wing.
            w, _ = find_continuation(M, f, p0, p1, n, h)
            if w is None:
                st['skip_ledge'] = st.get('skip_ledge', 0) + 1
                return None
            if M.mat[w] != M.mat[f]:
                flags |= F_MAT_CHANGE
            return ('cross_mesh' if M.shape[w] != M.shape[f] else 'non_coplanar'), flags, p0, p1
        if M.mat[g] != M.mat[f]:
            flags |= F_MAT_CHANGE
        cop = float(n @ M.N[g]) > math.cos(math.radians(0.5))
        if M.winged[f]:
            if cop:
                st['skip_winged_seam'] = st.get('skip_winged_seam', 0) + 1
                return None
            return 'non_coplanar', flags, p0, p1
        return 'tri_unwinged', flags, p0, p1
    if ec > 2:
        return 'nonmanifold', flags, p0, p1
    g, ledge = find_continuation(M, f, p0, p1, n, h)
    if g is None and ledge is not None:
        st['skip_ledge'] = st.get('skip_ledge', 0) + 1
        return None
    if g is None:
        return 'mesh_border', flags | F_OPEN_TOP, p0, p1
    if M.mat[g] != M.mat[f]:
        flags |= F_MAT_CHANGE
    if M.shape[g] != M.shape[f]:
        return 'cross_mesh', flags, p0, p1
    if tjunction_on(vtree, vpos, p0, p1):
        return 't_junction', flags, p0, p1
    if M.mat[g] != M.mat[f]:
        return 'material_change', flags, p0, p1
    return 'mesh_border', flags, p0, p1


def samples_for(kind, p0, p1, nh):
    if kind == 'vertex':
        t = np.array([-nh[1], nh[0], 0.0])
        return [p0, p0 + t * 10.0, p0 - t * 10.0]
    L = float(np.linalg.norm(p1 - p0))
    u = (p1 - p0) / L
    w = HALF * (abs(u[0]) + abs(u[1]))
    if L <= 2 * w:
        ts = [L / 2]
    else:
        n = int(min(9, math.ceil((L - 2 * w) / 32.0) + 1))
        ts = [L / 2] + list(np.linspace(w, L - w, n))
    return [p0 + u * t for t in ts]


def evaluate(M, kind, f, reason, flags, p0, p1, nav=None):
    n = M.N[f]
    nh = unit(np.array([n[0], n[1], 0.0]))
    sup = HALF * (abs(nh[0]) + abs(nh[1]))
    L = float(np.linalg.norm(p1 - p0))
    best = None
    nok = 0
    for p in samples_for(kind, p0, p1, nh):
        if kind == 'vertex':
            h = p0[2]
        else:
            u = (p1 - p0) / max(L, 1e-9)
            w = HALF * (abs(u[0]) + abs(u[1]))
            t = float((p - p0) @ u)
            zs = [p0[2] + (p1[2] - p0[2]) * min(max(tt, 0.0), L) / max(L, 1e-9) for tt in (t - w, t + w)]
            h = max(zs)
        cxy = p[:2] + nh[:2] * (sup + GAP)
        bot = h + SKIN
        fl = M.clearance(cxy, bot)
        if not fl:
            continue
        nok += 1
        H = H_STAND if fl & F_STAND_CLEAR else H_DUCK
        e5, nsh = e5_eval(M, cxy, bot, H, nh)
        key = (e5, fl & F_STAND_CLEAR)
        if best is None or key > best[0]:
            best = (key, cxy, h, fl, e5, nsh)
        if e5 == 2 and fl & F_STAND_CLEAR:
            break
    if best is None:
        return None
    _, cxy, h, fl, e5, nsh = best
    flags |= fl
    if nsh > 1:
        flags |= F_SHAPES_MIXED
    bot = h + SKIN
    # chao / alcance
    fbest = None
    for k in (0.0, 16.0, 32.0, 48.0):
        x, y = cxy + nh[:2] * k
        fz, ft = M.floor_below(x, y, h - CAT_DOWN)
        if fz is None:
            continue
        hg = h - fz
        reach = hg <= JUMP_H + DUCK_LIFT
        rank = (reach, -k, fz)
        if fbest is None or rank > fbest[0]:
            fbest = (rank, fz, ft, k)
    fz, ft, kd = (fbest[1], fbest[2], fbest[3]) if fbest else (None, -1, -1.0)
    kindv = KIND_FEET
    if fz is not None:
        hg = h - fz
        if hg <= JUMP_H:
            flags |= F_REACH_JUMP
        elif hg <= JUMP_H + DUCK_LIFT:
            flags |= F_REACH_DUCK
            kindv = KIND_DUCK_LIFT
        fx, fy = cxy + nh[:2] * kd
        # chao "de pe": hull (1/2 u mais estreito, 2 u acima do chao p/ tolerar chao irregular) livre e chao nao-clip
        if not M.clip[ft] and not M.box_blocked(np.array([fx, fy, fz + 37.0]), np.array([HALF - 0.5, HALF - 0.5, 35.0])):
            flags |= F_FLOOR_OK
        if nav is not None and nav.near(fx, fy, fz, 24.0, 24.0):
            flags |= F_NAV
        if kd == 0.0 and flags & (F_REACH_JUMP | F_REACH_DUCK):
            Hc = H_STAND if flags & F_STAND_CLEAR else H_DUCK
            top = bot + Hc
            c = np.array([cxy[0], cxy[1], (fz + 0.1 + top) / 2])
            if not M.box_blocked(c, np.array([HALF - 1e-3, HALF - 1e-3, (top - fz - 0.1) / 2 - 1e-3])):
                flags |= F_WALLJUMP
    if e5 >= 1:
        flags |= F_AIRSTUCK
    slope = abs(p1[2] - p0[2]) / max(L, 1e-9) if kind == 'edge' else 0.0
    if slope >= 0.02:
        flags |= F_SLOPED
    # score
    sc = REASON_BASE[reason]
    sc += {2: 30, 1: 12, 0: -20}[e5]
    sc += 15 if flags & F_REACH_JUMP else 10 if flags & F_REACH_DUCK else 0
    sc += 5 if flags & F_WALLJUMP else 0
    sc += 5 if flags & F_FLOOR_OK else 0
    sc += 8 if flags & F_NAV else 0
    sc += 5 if flags & F_STAND_CLEAR else 2
    sc += 5 if slope < 0.002 else 3 if slope < 0.02 else 0
    sc += 5 * min(L, 32.0) / 32.0 if kind == 'edge' else 0
    sc -= 4 if flags & F_OPEN_TOP else 0
    if fz is not None and h - fz < 8.0:
        sc -= 10                                      # costura rente ao chao: pouco util (e < 2 u nem conta)
    return dict(kind=kindv, reason=reason, e5=e5, nshapes=nsh, p0=p0, p1=p1, n=n, tri=int(f),
                origin=np.array([cxy[0], cxy[1], bot]), seam_z=h, floor_z=fz, wj_dist=kd, flags=flags,
                score=float(sc), len=L, slope=slope, nok=nok)


# ---------------------------------------------------------------------------------------------------------
def embed_filter(rows, has_nav):
    """filtro recomendado p/ a DLL: e5>=1, hull livre, alcancavel (pulo ou duck), chao de pe livre e nao-clip,
    chao perto do nav mesh (se o mapa tiver nav), nao non_coplanar; dedupe 24 u xy / 4 u z por reason;
    corta no limite de bytes (ordem de score)."""
    need = F_FLOOR_OK | (F_NAV if has_nav else 0)
    sel = [r for r in rows if r['e5'] >= 1 and r['flags'] & (F_STAND_CLEAR | F_DUCK_CLEAR)
           and r['flags'] & (F_REACH_JUMP | F_REACH_DUCK) and (r['flags'] & need) == need
           and r['reason'] != 'non_coplanar']
    sel.sort(key=lambda r: -r['score'])
    keep = []
    cells = {}
    for r in sel:
        o = r['origin']
        key = (int(o[0] // 24), int(o[1] // 24), int(o[2] // 4))
        hit = False
        for dx in (-1, 0, 1):
            for dy in (-1, 0, 1):
                for dz in (-1, 0, 1):
                    for q in cells.get((key[0] + dx, key[1] + dy, key[2] + dz), ()):
                        if q['reason'] == r['reason'] and math.hypot(*(q['origin'][:2] - o[:2])) < 24 \
                                and abs(q['origin'][2] - o[2]) < 4:
                            hit = True
        if hit:
            continue
        cells.setdefault(key, []).append(r)
        keep.append(r)
        if 48 + EMB_SIZE * (len(keep) + 1) > EMBED_MAX_BYTES:
            break
    return keep


def setpos(r):
    n = r['n']
    yaw = math.degrees(math.atan2(-n[1], -n[0]))
    o = r['origin']
    return 'setpos %.4f %.4f %.3f;setang 0 %.1f 0' % (o[0], o[1], r['seam_z'] + 1.0, yaw)


def setpos_jump(r):
    if r['floor_z'] is None or not r['flags'] & (F_REACH_JUMP | F_REACH_DUCK):
        return ''
    n = r['n']
    nh = unit(np.array([n[0], n[1], 0.0]))
    yaw = math.degrees(math.atan2(-n[1], -n[0]))
    x, y = r['origin'][:2] + nh[:2] * r['wj_dist']
    return 'setpos %.4f %.4f %.3f;setang 0 %.1f 0' % (x, y, r['floor_z'] + 0.1, yaw)


_W = {}


def _winit(d):
    M = Map(d)
    vpos = np.unique(M.V[np.unique(M.T[M.sid])], axis=0)
    _W.update(M=M, vpos=vpos, vtree=cKDTree(vpos), nav=navmod.load(os.path.basename(d), d))


def _work(chunk):
    M, vtree, vpos = _W['M'], _W['vtree'], _W['vpos']
    st, rc, rows = {}, {}, []
    for kind, f, i in chunk:
        m = motive(M, kind, f, i, vtree, vpos, st)
        if m is None:
            continue
        reason, flags, p0, p1 = m
        rc[reason] = rc.get(reason, 0) + 1
        r = evaluate(M, kind, f, reason, flags, p0, p1, _W.get('nav'))
        if r is None:
            st['skip_hull_blocked'] = st.get('skip_hull_blocked', 0) + 1
            continue
        rows.append(r)
    return st, rc, rows


def analyse(mapname, data=DATA, top=30, quiet=False, jobs=6):
    t0 = time.time()
    d = os.path.join(data, mapname)
    M = Map(d)
    st = {'map': mapname, 'model': 'v2-RE-2026-10-08'}
    st['tris_solid'] = int(len(M.sid))
    ms = M.sid[M.tmesh[M.sid] >= 0]
    st['mesh_tris_solid'] = int(len(ms))
    st['mesh_tris_winged'] = int(M.winged[ms].sum())
    st['mesh_tris_unwinged'] = int(len(ms) - M.winged[ms].sum())
    st['mesh_edge_count_hist'] = {str(k): int(v) for k, v in enumerate(np.bincount(M.ecnt[ms].ravel())) if v}
    raw = collect(M, st)
    navmod.ensure_nav_file(mapname, d)                 # extrai o .nav antes dos workers (evita corrida no CLI)
    st['seconds_load'] = round(time.time() - t0, 1)
    t1 = time.time()
    rows = []
    rc = {}
    if jobs <= 1:
        _W.update(M=M)
        vpos = np.unique(M.V[np.unique(M.T[M.sid])], axis=0)
        _W.update(vpos=vpos, vtree=cKDTree(vpos), nav=navmod.load(mapname, d))
        parts = [_work(raw)]
    else:
        import multiprocessing as mp
        del M
        n = max(1, len(raw) // (jobs * 8))
        chunks = [raw[k:k + n] for k in range(0, len(raw), n)]
        with mp.get_context('spawn').Pool(jobs, initializer=_winit, initargs=(d,)) as pool:
            parts = pool.map(_work, chunks, chunksize=1)
    for s2, rc2, rows2 in parts:
        for k, v in s2.items():
            st[k] = st.get(k, 0) + v
        for k, v in rc2.items():
            rc[k] = rc.get(k, 0) + v
        rows.extend(rows2)
    rows.sort(key=lambda r: (-r['score'], r['tri']))
    st['candidates_by_reason'] = rc
    kept = {}
    for r in rows:
        kept[r['reason']] = kept.get(r['reason'], 0) + 1
    st['kept_by_reason'] = kept
    st['kept_total'] = len(rows)
    st['kept_e5'] = {str(k): sum(1 for r in rows if r['e5'] == k) for k in (0, 1, 2)}
    st['kept_reach_jump'] = sum(1 for r in rows if r['flags'] & F_REACH_JUMP)
    st['kept_reach_duck_only'] = sum(1 for r in rows if r['flags'] & F_REACH_DUCK)
    st['kept_walljump'] = sum(1 for r in rows if r['flags'] & F_WALLJUMP)
    st['kept_floor_ok'] = sum(1 for r in rows if r['flags'] & F_FLOOR_OK)
    has_nav = navmod.load(mapname, d) is not None
    st['nav'] = has_nav
    st['kept_nav'] = sum(1 for r in rows if r['flags'] & F_NAV)
    emb = embed_filter(rows, has_nav)
    st['embed_count'] = len(emb)
    st['embed_bytes'] = 48 + EMB_SIZE * len(emb)
    st['embed_by_reason'] = {}
    for r in emb:
        st['embed_by_reason'][r['reason']] = st['embed_by_reason'].get(r['reason'], 0) + 1
    st['embed_e5_2'] = sum(1 for r in emb if r['e5'] == 2)
    st['seconds_classify'] = round(time.time() - t1, 1)
    st['seconds'] = round(time.time() - t0, 1)

    # ---------- saida ----------
    with open(os.path.join(d, 'spots.bin'), 'wb') as f:
        f.write(struct.pack('<4sIII32s', b'PXM2', 2, len(rows), SPOT_SIZE, mapname.encode()[:31]))
        for r in rows:
            f.write(struct.pack(SPOT_FMT, *r['p0'], *r['p1'], *r['origin'], *r['n'],
                                r['floor_z'] if r['floor_z'] is not None else float('nan'), r['score'], r['tri'],
                                r['kind'], R[r['reason']], r['e5'], min(r['nshapes'], 255), r['flags'] & 0xFFFF,
                                min(r['nok'], 0xFFFF)))
    with open(os.path.join(d, 'spots_embed.bin'), 'wb') as f:
        f.write(struct.pack('<4sIII32s', b'PXC2', 2, len(emb), EMB_SIZE, mapname.encode()[:31]))
        for r in emb:
            nh = unit(np.array([r['n'][0], r['n'][1], 0.0]))
            fdz = (r['seam_z'] - r['floor_z']) if r['floor_z'] is not None else -1.0
            f.write(struct.pack(EMB_FMT, *r['origin'], nh[0], nh[1], fdz, int(min(round(r['len']), 65535)),
                                R[r['reason']], r['kind'], r['e5'], int(max(0, min(255, round(r['score'])))),
                                r['flags'] & 0xFFFF))
    with open(os.path.join(d, 'spots.csv'), 'w', encoding='utf-8') as f:
        f.write('score,kind,reason,e5,nshapes,origin_x,origin_y,origin_z,seam_z,floor_z,h_above_floor,wj_dist,len,'
                'slope,wall_nx,wall_ny,wall_nz,flags,p0x,p0y,p0z,p1x,p1y,p1z,tri,setpos,setpos_jump\n')
        for r in rows:
            fz = r['floor_z']
            f.write(','.join(str(x) for x in [
                round(r['score'], 1), KIND_NAME[r['kind']], r['reason'], r['e5'], r['nshapes'],
                *np.round(r['origin'], 5), round(r['seam_z'], 4), '' if fz is None else round(fz, 3),
                '' if fz is None else round(r['seam_z'] - fz, 2), r['wj_dist'], round(r['len'], 1),
                round(r['slope'], 4), *np.round(r['n'], 4), r['flags'], *np.round(r['p0'], 3),
                *np.round(r['p1'], 3), r['tri'], setpos(r), setpos_jump(r)]) + '\n')
    with open(os.path.join(d, 'stats.json'), 'w', encoding='utf-8') as f:
        json.dump(st, f, indent=1)
    if not quiet:
        print(json.dumps(st, indent=1))
        for r in rows[:top]:
            hg = r['seam_z'] - r['floor_z'] if r['floor_z'] is not None else float('nan')
            print('%5.1f %-9s %-15s e5=%d z=%8.2f h=%6.1f len=%5.1f fl=%5d  %s' % (
                r['score'], KIND_NAME[r['kind']], r['reason'], r['e5'], r['seam_z'], hg, r['len'], r['flags'],
                setpos(r)))
    return st, rows


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('maps', nargs='+')
    ap.add_argument('--data', default=DATA)
    ap.add_argument('--top', type=int, default=30)
    ap.add_argument('--jobs', type=int, default=6, help='processos (cada um carrega o mapa; ~1 GB no Inferno)')
    ap.add_argument('--legacy', action='store_true', help='modelo v1 (normal arredondada; ERRADO segundo o RE)')
    a = ap.parse_args()
    for mp in a.maps:
        if a.legacy:
            import find_spots_v1
            find_spots_v1.analyse(mp, a.data, a.top)
        else:
            analyse(mp, a.data, a.top, jobs=a.jobs)
