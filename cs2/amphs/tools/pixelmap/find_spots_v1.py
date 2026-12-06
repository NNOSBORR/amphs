"""LEGADO (v1, PXM1) -- modelo de "normal arredondada" de aresta que o RE de 2026-10-08 mostrou ser ERRADO.
Mantido so para comparacao: `python -I find_spots.py de_mirage --legacy`.

Le   <data>/<mapa>/collision.npz
Gera <data>/<mapa>/spots_v1.bin / spots_v1.csv / stats_v1.json  (formato PXM1 em PIXEL_MAP_DATA.md, secao v1)

Modelo (detalhes e limites no .md):
  * hull = AABB 32x32x72 (54 agachado), origin nos pes; repousa a SKIN = 1/32 u da superficie.
  * contato aresta x caixa com "pele" esferica de raio SKIN: uma aresta que fica eps a frente do
    plano onde a caixa encosta da normal de contato inclinada  n.z = sqrt(1 - (1 - eps/SKIN)^2).
    eps = 0 (costura coplanar soldada) -> n.z = 0 pela geometria do arquivo; so segura se o motor
    gerar a micro-rampa em runtime (zer0k) -> tipo "seam", score baixo.
  * hold por um plano so (wish magico): w = 6.25*sqrt(1-nz^2)/nz <= 30  ->  nz >= 0.204.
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

DATA = r'C:\Users\mahir\cs2_mapdata'

SKIN = 1.0 / 32.0
HALF = 16.0
H_STAND, H_DUCK = 72.0, 54.0
JUMP_APEX = 57.0          # pulo parado (64 tick) ~57 u
DUCK_LIFT = 9.0           # duck no ar sobe os pes 9 u
G_HALF = 6.25             # 800 * (1/64) / 2
W_MAX = 30.0              # teto do air accelerate
NZ_HOLD = G_HALF / math.hypot(W_MAX, G_HALF)  # 0.2039: menor n.z que o wish segura sozinho
NZ_WALK = 0.7
WALL_NZ = 0.1
NZ_ASSUMED = 0.219        # micro-rampa de runtime: inclinacao implicita no magic 27.87 do amphs

KIND_FEET, KIND_HEAD, KIND_RAMP = 1, 2, 3
TYPES = ['seam', 'lip', 'flush', 'tjunc', 'kink', 'chamfer', 'overhang', 'ceiling', 'open', 'ramp_face', 'land']
T = {n: i for i, n in enumerate(TYPES)}
BASE = {'lip': 40, 'flush': 25, 'tjunc': 28, 'kink': 15, 'chamfer': 12, 'overhang': 15, 'ceiling': 8,
        'seam': 10, 'open': 4, 'ramp_face': 12, 'land': 12}
F_STAND_CLEAR, F_DUCK_CLEAR, F_REACH_JUMP, F_REACH_DUCK, F_CROSS_SHAPE, F_ASSUMED_N, F_HOLD_N, F_MICRO = 1, 2, 4, 8, 16, 32, 64, 128
RAMP_NZ_MAX = 0.45       # (b) so faces 'quase verticais': inclinacao <= ~27 graus da vertical
FEET_MIN_H = 8.0         # costura de pe a menos disso do chao = praticamente no chao

SPOT_FMT = '<3f3f3f3f4f2BH'   # p0 p1 wall_n contact_n floor_z origin_z eps score kind type flags
SPOT_SIZE = struct.calcsize(SPOT_FMT)


def unit(v):
    return v / max(np.linalg.norm(v), 1e-30)


class Map:
    def __init__(self, path):
        z = np.load(path)
        self.V = z['verts'].astype(np.float64)
        self.T = z['tris']
        self.src = z['tri_src']
        self.part = z['tri_part']
        self.real = z['tri_edge_real']
        self.solid = z['tri_player'] == 1
        self.N, self.A = geom.tri_normals(self.V, self.T)
        self.C = self.V[self.T].mean(1)
        sid = np.where(self.solid & (self.A > 1e-9))[0]
        self.sid = sid
        self.grid = geom.Grid(self.V, self.T, sid, 64.0)
        walk = sid[self.N[sid, 2] >= NZ_WALK]
        self.walk = walk
        self.fgrid = geom.Grid(self.V, self.T, walk, (64.0, 64.0, 1e6))
        self.W = geom.weld(self.V, 1e-3)

    # ---------- consultas ----------
    def box_blocked(self, center, half):
        lo, hi = center - half, center + half
        c = self.grid.query(lo, hi)
        if not len(c):
            return False
        return bool(geom.tris_overlap_box(self.V[self.T[c]], center, half).any())

    def floor_below(self, x, y, ztop, half=HALF - 1.0):
        """maior z de chao andavel (n.z>=0.7) sob o footprint, <= ztop."""
        c = self.fgrid.query((x - half, y - half, -1e5), (x + half, y + half, 1e5))
        if not len(c):
            return None
        P = self.V[self.T[c]]
        n = self.N[c]
        best = None
        for sx, sy in ((0, 0), (-half, -half), (half, -half), (-half, half), (half, half)):
            px, py = x + sx, y + sy
            ins = geom.point_in_tri_xy(px, py, P)
            if not ins.any():
                continue
            k = np.where(ins)[0]
            zz = P[k, 0, 2] - ((px - P[k, 0, 0]) * n[k, 0] + (py - P[k, 0, 1]) * n[k, 1]) / n[k, 2]
            zz = zz[zz <= ztop + 0.05]
            if len(zz):
                m = zz.max()
                best = m if best is None else max(best, m)
        return best


def build_edges(M):
    ids = M.sid
    occ_tri, occ_i, ka, kb = [], [], [], []
    for i in range(3):
        real = ((M.real[ids] >> i) & 1).astype(bool)
        t = ids[real]
        a = M.W[M.T[t, i]]
        b = M.W[M.T[t, (i + 1) % 3]]
        occ_tri.append(t)
        occ_i.append(np.full(len(t), i))
        ka.append(np.minimum(a, b))
        kb.append(np.maximum(a, b))
    occ_tri = np.concatenate(occ_tri)
    occ_i = np.concatenate(occ_i)
    key = np.stack([np.concatenate(ka), np.concatenate(kb)], 1)
    ok = key[:, 0] != key[:, 1]
    occ_tri, occ_i, key = occ_tri[ok], occ_i[ok], key[ok]
    _, grp, cnt = np.unique(key, axis=0, return_inverse=True, return_counts=True)
    grp = grp.ravel()
    order = np.argsort(grp, kind='stable')
    starts = np.searchsorted(grp[order], np.arange(len(cnt)))
    return occ_tri, occ_i, grp, cnt, order, starts


def mesh_stats(M, occ_tri, occ_i, grp, cnt):
    st = {}
    s = M.sid
    st['tris_solid'] = int(len(s))
    st['tris_solid_mesh'] = int((M.src[s] == 0).sum())
    st['tris_solid_hull'] = int((M.src[s] == 1).sum())
    nz = M.N[s, 2]
    st['tris_wall'] = int((np.abs(nz) < WALL_NZ).sum())
    st['tris_walkable'] = int((nz >= NZ_WALK).sum())
    st['tris_steep_up_0_0.7'] = int(((nz > 0.02) & (nz < NZ_WALK)).sum())
    st['tris_steep_up_holdable_0.204_0.7'] = int(((nz >= NZ_HOLD) & (nz < NZ_WALK)).sum())
    st['tris_wall_tilted_up_0.001_0.1'] = int(((nz > 0.001) & (nz < WALL_NZ)).sum())
    P = M.V[M.T[s]]
    L = np.stack([np.linalg.norm(P[:, 1] - P[:, 0], axis=1), np.linalg.norm(P[:, 2] - P[:, 1], axis=1),
                  np.linalg.norm(P[:, 0] - P[:, 2], axis=1)], 1)
    alt = 2 * M.A[s] / L.max(1)
    bins = [0, 1e-3, 0.01, 1 / 32, 0.0625, 0.25, 1, 1e9]
    st['min_altitude_hist'] = dict(zip(['<0.001', '0.001-0.01', '0.01-1/32', '1/32-0.0625', '0.0625-0.25', '0.25-1', '>1'],
                                       np.histogram(alt, bins)[0].tolist()))
    st['sliver_tris_alt_lt_0.0625'] = int((alt < 0.0625).sum())
    st['sliver_wall_tris_alt_lt_0.0625'] = int(((alt < 0.0625) & (np.abs(nz) < WALL_NZ)).sum())
    st['degenerate_area_zero'] = int((M.A[M.solid] <= 1e-9).sum())
    c = cnt[grp]
    st['edges_unique'] = int(len(cnt))
    st['edges_by_count'] = {str(k): int(v) for k, v in enumerate(np.bincount(cnt)) if v}
    wall_occ = np.abs(M.N[occ_tri, 2]) < WALL_NZ
    st['wall_edge_occ_boundary'] = int((wall_occ & (c == 1)).sum())
    st['wall_edge_occ_shared'] = int((wall_occ & (c == 2)).sum())
    st['wall_edge_occ_nonmanifold'] = int((wall_occ & (c > 2)).sum())
    # vertices quase coincidentes (nao soldados a 1e-3, mas < 0.1)
    U = M.V[np.unique(M.T[s])]
    U = np.unique(U, axis=0)
    pr = cKDTree(U).query_pairs(0.1, output_type='ndarray')
    d = np.linalg.norm(U[pr[:, 0]] - U[pr[:, 1]], axis=1) if len(pr) else np.zeros(0)
    st['near_vertex_pairs_hist'] = dict(zip(['<1e-4', '1e-4..1e-3', '1e-3..0.01', '0.01..1/32', '1/32..0.0625', '0.0625..0.1'],
                                            np.histogram(d, [0, 1e-4, 1e-3, 0.01, 1 / 32, 0.0625, 0.1])[0].tolist()))
    return st


def tjunction_on(M, vtree, vpos, a, b):
    """algum vertice (outro) no interior do segmento a-b (dist < 1e-3)?"""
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


def analyse(mapname, data=DATA, top=40, quiet=False):
    t0 = time.time()
    d = os.path.join(data, mapname)
    M = Map(os.path.join(d, 'collision.npz'))
    occ_tri, occ_i, grp, cnt, order, starts = build_edges(M)
    stats = {'map': mapname}
    stats['mesh'] = mesh_stats(M, occ_tri, occ_i, grp, cnt)
    vpos = np.unique(M.V[np.unique(M.T[M.sid])], axis=0)
    vtree = cKDTree(vpos)

    # ---------- arestas de parede quase horizontais ----------
    F = occ_tri
    nF = M.N[F]
    a = M.V[M.T[F, occ_i]]
    b = M.V[M.T[F, (occ_i + 1) % 3]]
    dv = b - a
    L = np.linalg.norm(dv, axis=1)
    du = dv / np.maximum(L, 1e-30)[:, None]
    cand = (np.abs(nF[:, 2]) < WALL_NZ) & (np.abs(du[:, 2]) < 0.3) & (L >= 1.0)
    idx = np.where(cand)[0]
    spots = []
    counts = {}
    lip_eps = []
    for j in idx:
        f = F[j]
        n = nF[j]
        p0, p1, dd = a[j], b[j], du[j]
        mid = (p0 + p1) / 2
        o = unit(np.cross(dd, n))
        if o @ (mid - M.C[f]) < 0:
            o = -o
        side = KIND_FEET if o[2] > 0 else KIND_HEAD
        g = grp[j]
        mates = order[starts[g]:starts[g] + cnt[g]]
        mates = mates[mates != j]
        typ, eps, cn, flags = None, 0.0, None, 0
        nh = unit(np.array([n[0], n[1], 0.0]))
        if len(mates) == 1:
            G = F[mates[0]]
            nG = M.N[G]
            if M.src[G] != M.src[f] or M.part[G] != M.part[f]:
                flags |= F_CROSS_SHAPE
            if nF[j] @ nG > math.cos(math.radians(0.5)):
                typ = 'seam'
            else:
                gz = nG[2]
                if side == KIND_FEET:
                    if gz >= NZ_WALK:
                        typ = 'ledge'
                    elif gz >= WALL_NZ:
                        typ = None  # rampa acima: entra como ramp_face
                    elif gz > -WALL_NZ:
                        typ = 'kink' if nF[j] @ nG > 0 else 'fold'
                    else:
                        typ = 'overhang'
                else:
                    if gz <= -NZ_WALK:
                        typ = 'ceiling'
                    elif gz <= -WALL_NZ:
                        typ = 'chamfer'
                    elif gz < WALL_NZ:
                        typ = 'kink' if nF[j] @ nG > 0 else 'fold'
                    else:
                        typ = 'base'
                if typ in ('kink', 'overhang', 'chamfer', 'ceiling'):
                    cn = unit(n + nG)
        else:
            # aresta sem par (borda / fresta / T-junction) ou nao-manifold: procura face paralela alem dela
            probe = mid + o * 0.25
            c = M.grid.query(probe - 0.3, probe + 0.3)
            c = c[(c != f)]
            best = None
            if len(c):
                nc = M.N[c]
                par = (nc @ n) > 0.98
                c, nc = c[par], nc[par]
                if len(c):
                    g0 = M.V[M.T[c, 0]]
                    dist = np.einsum('ij,ij->i', probe - g0, nc)
                    close = np.abs(dist) < 0.25
                    c, nc, dist = c[close], nc[close], dist[close]
                    for k in range(len(c)):
                        P = M.V[M.T[c[k]]]
                        q = probe - nc[k] * dist[k]
                        # baricentrico 3D com tolerancia
                        v0, v1, v2 = P[1] - P[0], P[2] - P[0], q - P[0]
                        d00, d01, d11 = v0 @ v0, v0 @ v1, v1 @ v1
                        d20, d21 = v2 @ v0, v2 @ v1
                        den = d00 * d11 - d01 * d01
                        if den <= 1e-20:
                            continue
                        vv = (d11 * d20 - d01 * d21) / den
                        ww = (d00 * d21 - d01 * d20) / den
                        if vv >= -0.01 and ww >= -0.01 and vv + ww <= 1.01:
                            e = float((mid - P[0]) @ nc[k])
                            if best is None or abs(e) < abs(best[1]):
                                best = (c[k], e)
            tj = tjunction_on(M, vtree, vpos, p0, p1)
            if best is not None:
                G, eps = best
                if M.src[G] != M.src[f] or M.part[G] != M.part[f]:
                    flags |= F_CROSS_SHAPE
                if abs(eps) < 1e-4:
                    typ = 'tjunc' if tj else 'flush'
                    eps = 0.0
                elif eps > 0:
                    typ = 'lip'
                    lip_eps.append(eps)
                else:
                    typ = 'recess'
            else:
                typ = 'tjunc' if tj else 'open'
        counts[typ] = counts.get(typ, 0) + 1
        if typ in (None, 'ledge', 'base', 'fold', 'recess'):
            continue
        sgn = 1.0 if side == KIND_FEET else -1.0
        if typ == 'lip':
            if eps >= SKIN:
                typ = 'land' if side == KIND_FEET else 'ceiling'
                cn = np.array([0, 0, sgn])
            else:
                nzv = math.sqrt(max(0.0, 1 - (1 - eps / SKIN) ** 2))
                cn = unit(nh * (1 - eps / SKIN) + np.array([0, 0, sgn * nzv]))
        if cn is None:  # seam / flush / tjunc / open: n.z da micro-rampa de runtime (suposicao)
            cn = unit(nh * math.sqrt(1 - NZ_ASSUMED ** 2) + np.array([0, 0, sgn * NZ_ASSUMED]))
            flags |= F_ASSUMED_N
        if abs(cn[2]) >= NZ_HOLD:
            flags |= F_HOLD_N
        spots.append(dict(kind=side, type=typ, p0=p0, p1=p1, n=n, cn=cn, eps=eps, tri=int(f), flags=flags,
                          slope=float(abs(dd[2])), length=float(L[j])))

    # ---------- (b) faces ingremes com n.z>0 (rampas nao andaveis) ----------
    s = M.sid
    ramp = s[(M.N[s, 2] > 0.02) & (M.N[s, 2] <= RAMP_NZ_MAX)]
    for f in ramp:
        n = M.N[f]
        P = M.V[M.T[f]]
        # corda horizontal no z do centroide
        zc = P[:, 2].mean()
        pts = []
        for i in range(3):
            u, v = P[i], P[(i + 1) % 3]
            if (u[2] - zc) * (v[2] - zc) <= 0 and abs(u[2] - v[2]) > 1e-9:
                t = (zc - u[2]) / (v[2] - u[2])
                pts.append(u + (v - u) * t)
        if len(pts) < 2:
            continue
        p0, p1 = pts[0], pts[1]
        if np.linalg.norm(p1 - p0) < 1.0:
            continue
        flags = F_HOLD_N if n[2] >= NZ_HOLD else 0
        if np.ptp(P[:, 2]) < 4.0:  # micro-rampa: face ingreme com menos de 4 u de altura (chanfro/rebarba)
            flags |= F_MICRO
        spots.append(dict(kind=KIND_RAMP, type='ramp_face', p0=p0, p1=p1, n=n, cn=n.copy(), eps=0.0, tri=int(f),
                          flags=flags, slope=0.0, length=float(np.linalg.norm(p1 - p0))))
    counts['ramp_face'] = int(len(ramp))

    # ---------- posicao do hull, chao, alcance, folga ----------
    out = []
    for sp in spots:
        n = sp['n']
        nh = unit(np.array([n[0], n[1], 0.0]))
        support = HALF * (abs(nh[0]) + abs(nh[1]))
        mid = (sp['p0'] + sp['p1']) / 2
        # ponto da aresta onde o hull (32 de largura) cabe melhor: o meio
        oxy = mid[:2] + nh[:2] * (support + SKIN)
        if sp['kind'] == KIND_RAMP:
            # a quina de baixo do hull encosta na rampa: origin.z = z da rampa no ponto da quina
            oz = mid[2]
            oxy = mid[:2] + nh[:2] * (support + SKIN)
            seam_z = mid[2]
        else:
            seam_z = mid[2]
            oz = seam_z if sp['kind'] == KIND_FEET else seam_z - H_STAND
        flags = sp['flags']
        # folga do hull (em pe e agachado), encolhido 0.05 p/ tolerar o contato
        if sp['kind'] in (KIND_FEET, KIND_RAMP):
            for h, fl in ((H_STAND, F_STAND_CLEAR), (H_DUCK, F_DUCK_CLEAR)):
                c = np.array([oxy[0], oxy[1], oz + h / 2])
                if not M.box_blocked(c, np.array([HALF - 0.05, HALF - 0.05, h / 2 - 0.05])):
                    flags |= fl
        else:
            for h, fl in ((H_STAND, F_STAND_CLEAR), (H_DUCK, F_DUCK_CLEAR)):
                c = np.array([oxy[0], oxy[1], seam_z - h / 2])
                if not M.box_blocked(c, np.array([HALF - 0.05, HALF - 0.05, h / 2 - 0.05])):
                    flags |= fl
        if not flags & (F_STAND_CLEAR | F_DUCK_CLEAR):
            continue
        # chao: embaixo do hull e ate 48 u para fora da parede (wall jump)
        best = None
        for k in (0.0, 16.0, 32.0, 48.0):
            x, y = oxy + nh[:2] * k
            zmax = seam_z - 1.0 if sp['kind'] != KIND_HEAD else seam_z - H_DUCK - 0.5
            fz = M.floor_below(x, y, zmax)
            if fz is None:
                continue
            hgt = seam_z - fz
            if sp['kind'] in (KIND_FEET, KIND_RAMP):
                ok_j = FEET_MIN_H <= hgt <= JUMP_APEX + DUCK_LIFT
                ok_d = False
            else:
                ok_j = H_STAND <= hgt <= H_STAND + JUMP_APEX
                ok_d = H_STAND - DUCK_LIFT <= hgt <= H_STAND - DUCK_LIFT + JUMP_APEX
            rank = (ok_j or ok_d, -k, fz)
            if best is None or rank > best[0]:
                best = (rank, fz, k, ok_j, ok_d)
        if best is None:
            continue  # sem chao embaixo: fora do mapa / void
        _, fz, kdist, ok_j, ok_d = best
        if ok_j:
            flags |= F_REACH_JUMP
        if ok_d:
            flags |= F_REACH_DUCK
        if seam_z - fz > 1024:
            continue
        typ = sp['type']
        sc = BASE[typ]
        sl = sp['slope']
        sc += 15 if sl < 0.002 else 10 if sl < 0.02 else 3 if sl < 0.1 else 0
        sc += 20 if flags & (F_REACH_JUMP | F_REACH_DUCK) else 0
        sc += 10 * min(sp['length'], 32.0) / 32.0
        sc += 10 if flags & F_HOLD_N and not flags & F_ASSUMED_N else 0
        sc += 3 if flags & F_STAND_CLEAR else 0
        sc += 2 if flags & F_CROSS_SHAPE else 0
        if typ == 'ramp_face':
            sc += (10 if flags & F_MICRO else -10) - (0 if flags & F_HOLD_N else 15)
        out.append(dict(kind=sp['kind'], type=typ, p0=sp['p0'], p1=sp['p1'], n=sp['n'], cn=sp['cn'], eps=sp['eps'],
                        floor_z=fz, origin=np.array([oxy[0], oxy[1], oz]), seam_z=seam_z, wj_dist=kdist,
                        flags=flags, score=sc, slope=sl, length=sp['length'], tri=sp['tri']))

    out.sort(key=lambda r: -r['score'])
    stats['edge_types_all'] = counts
    stats['lip_eps_hist'] = dict(zip(['<0.001', '0.001-0.0089(hold)', '0.0089-1/32(walk n)', '1/32-0.1', '>0.1'],
                                     np.histogram(lip_eps, [0, 0.00066, 0.0089, SKIN, 0.1, 1e9])[0].tolist()))
    kept = {}
    for r in out:
        k = '%s/%s' % ({1: 'feet', 2: 'head', 3: 'ramp'}[r['kind']], r['type'])
        kept[k] = kept.get(k, 0) + 1
    stats['kept_candidates'] = dict(sorted(kept.items()))
    stats['kept_total'] = len(out)
    stats['kept_reachable_jump'] = sum(1 for r in out if r['flags'] & (F_REACH_JUMP | F_REACH_DUCK))
    stats['seconds'] = round(time.time() - t0, 1)

    # ---------- saida ----------
    with open(os.path.join(d, 'spots_v1.bin'), 'wb') as f:
        f.write(struct.pack('<4sIII32s', b'PXM1', 1, len(out), SPOT_SIZE, mapname.encode()[:31]))
        for r in out:
            f.write(struct.pack(SPOT_FMT, *r['p0'], *r['p1'], *r['n'], *r['cn'], r['floor_z'], r['origin'][2],
                                r['eps'], r['score'], r['kind'], T[r['type']], r['flags']))
    with open(os.path.join(d, 'spots_v1.csv'), 'w', encoding='utf-8') as f:
        f.write('score,kind,type,origin_x,origin_y,origin_z,seam_z,floor_z,h_above_floor,wj_dist,eps,len,slope,'
                'wall_nx,wall_ny,wall_nz,cn_x,cn_y,cn_z,flags,p0x,p0y,p0z,p1x,p1y,p1z,tri,setpos\n')
        for r in out:
            f.write(','.join(str(x) for x in [
                round(r['score'], 1), {1: 'feet', 2: 'head', 3: 'ramp'}[r['kind']], r['type'],
                *np.round(r['origin'], 3), round(r['seam_z'], 3), round(r['floor_z'], 3),
                round(r['seam_z'] - r['floor_z'], 2), r['wj_dist'], '%.5f' % r['eps'], round(r['length'], 1),
                round(r['slope'], 4), *np.round(r['n'], 4), *np.round(r['cn'], 4), r['flags'],
                *np.round(r['p0'], 3), *np.round(r['p1'], 3), r['tri'], setpos(r)]) + '\n')
    with open(os.path.join(d, 'stats_v1.json'), 'w', encoding='utf-8') as f:
        json.dump(stats, f, indent=1)
    if not quiet:
        print(json.dumps(stats, indent=1))
        for r in out[:top]:
            print('%5.1f %-4s %-9s z=%8.2f h=%6.1f eps=%.4f len=%5.1f fl=%3d  %s' % (
                r['score'], {1: 'feet', 2: 'head', 3: 'ramp'}[r['kind']], r['type'], r['seam_z'],
                r['seam_z'] - r['floor_z'], r['eps'], r['length'], r['flags'], setpos(r)))
    return stats, out


def setpos(r):
    """comando de teste: pes -> 1 u acima da costura; cabeca/rampa -> no chao em frente, olhando a parede."""
    n = r['n']
    yaw = math.degrees(math.atan2(-n[1], -n[0]))
    o = r['origin']
    if r['kind'] == KIND_FEET:
        z = o[2] + 1.0
        x, y = o[0], o[1]
    else:
        nh = unit(np.array([n[0], n[1], 0.0]))
        x, y = o[0] + nh[0] * r['wj_dist'], o[1] + nh[1] * r['wj_dist']
        z = r['floor_z'] + 0.1
    return 'setpos %.2f %.2f %.2f;setang 0 %.1f 0' % (x, y, z, yaw)


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('maps', nargs='+')
    ap.add_argument('--data', default=DATA)
    ap.add_argument('--top', type=int, default=40)
    a = ap.parse_args()
    for m in a.maps:
        analyse(m, a.data, a.top)
