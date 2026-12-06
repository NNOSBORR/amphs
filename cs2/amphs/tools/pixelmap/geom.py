"""Utilidades geometricas do pixelmap: grade espacial, solda de vertices, SAT triangulo x AABB."""
import numpy as np
from scipy.spatial import cKDTree


def tri_normals(V, T):
    p = V[T]
    n = np.cross(p[:, 1] - p[:, 0], p[:, 2] - p[:, 0])
    a = np.linalg.norm(n, axis=1)
    return n / np.maximum(a, 1e-30)[:, None], a * 0.5


def weld(V, tol=1e-3):
    """id soldado por vertice: vertices a < tol viram o mesmo (union-find sobre pares do KD-tree)."""
    parent = np.arange(len(V))
    pairs = cKDTree(V).query_pairs(tol, output_type='ndarray')

    def find(i):
        r = i
        while parent[r] != r:
            r = parent[r]
        while parent[i] != r:
            parent[i], i = r, parent[i]
        return r

    for a, b in pairs:
        ra, rb = find(a), find(b)
        if ra != rb:
            parent[max(ra, rb)] = min(ra, rb)
    return np.array([find(i) for i in range(len(V))]) if len(pairs) else parent


class Grid:
    """Grade uniforma (xyz) de AABBs de triangulos. query(lo, hi) -> indices de triangulos candidatos."""

    def __init__(self, V, T, ids, cell=64.0):
        self.cell = np.broadcast_to(np.asarray(cell, np.float64), (3,)).copy()
        cell = self.cell
        ids = np.asarray(ids, np.int64)
        p = V[T[ids]]
        lo = np.floor(p.min(1) / cell).astype(np.int64)
        hi = np.floor(p.max(1) / cell).astype(np.int64)
        span = hi - lo + 1
        tot = span.prod(1)
        # expansao vetorizada: cada triangulo vira prod(span) celulas
        rep = np.repeat(np.arange(len(ids)), tot)
        k = np.arange(tot.sum()) - np.repeat(np.cumsum(tot) - tot, tot)
        sy, sz = span[rep, 1], span[rep, 2]
        g = np.stack([lo[rep, 0] + k // (sy * sz), lo[rep, 1] + (k // sz) % sy, lo[rep, 2] + k % sz], 1)
        keys = self._key(g)
        owners = ids[rep]
        o = np.argsort(keys, kind='stable')
        self.keys = keys[o]
        self.owners = owners[o]

    @staticmethod
    def _key(g):
        g = g + (1 << 20)
        return (g[:, 0] << 42) | (g[:, 1] << 21) | g[:, 2]

    def query(self, lo, hi):
        a = np.floor(np.asarray(lo) / self.cell).astype(np.int64)
        b = np.floor(np.asarray(hi) / self.cell).astype(np.int64)
        xs, ys, zs = (np.arange(a[k], b[k] + 1) for k in range(3))
        g = np.stack(np.meshgrid(xs, ys, zs, indexing='ij'), -1).reshape(-1, 3)
        ks = self._key(g)
        l = np.searchsorted(self.keys, ks, 'left')
        r = np.searchsorted(self.keys, ks, 'right')
        out = [self.owners[x:y] for x, y in zip(l, r) if y > x]
        if not out:
            return np.zeros(0, np.int64)
        return np.unique(np.concatenate(out))


def tris_overlap_box(P, center, half):
    """SAT vetorizado: P[k,3,3] triangulos x AABB(center, half). Retorna bool[k] (sobreposicao estrita)."""
    v = P - np.asarray(center)[None, None, :]
    h = np.asarray(half, np.float64)
    hit = np.ones(len(P), bool)
    for k in range(3):  # eixos da caixa
        hit &= (v[:, :, k].min(1) < h[k]) & (v[:, :, k].max(1) > -h[k])
    idx = np.where(hit)[0]
    if not len(idx):
        return hit
    v = v[idx]
    ok = np.ones(len(idx), bool)
    e0, e1 = v[:, 1] - v[:, 0], v[:, 2] - v[:, 1]
    e2 = v[:, 0] - v[:, 2]
    n = np.stack([e0[:, 1] * e1[:, 2] - e0[:, 2] * e1[:, 1], e0[:, 2] * e1[:, 0] - e0[:, 0] * e1[:, 2],
                  e0[:, 0] * e1[:, 1] - e0[:, 1] * e1[:, 0]], 1)
    ok &= np.abs((n * v[:, 0]).sum(1)) < np.abs(n) @ h
    X, Y, Z = v[:, :, 0], v[:, :, 1], v[:, :, 2]
    for e in (e0, e1, e2):
        ex, ey, ez = e[:, 0:1], e[:, 1:2], e[:, 2:3]
        # x×e = (0,-ez,ey); y×e = (ez,0,-ex); z×e = (-ey,ex,0)
        for pr, rr in ((-ez * Y + ey * Z, np.abs(ez[:, 0]) * h[1] + np.abs(ey[:, 0]) * h[2]),
                       (ez * X - ex * Z, np.abs(ez[:, 0]) * h[0] + np.abs(ex[:, 0]) * h[2]),
                       (-ey * X + ex * Y, np.abs(ey[:, 0]) * h[0] + np.abs(ex[:, 0]) * h[1])):
            ok &= ((pr.min(1) < rr) & (pr.max(1) > -rr)) | (rr < 1e-12)
    hit[idx] = ok
    return hit


def point_in_tri_xy(px, py, P):
    """P[k,3,3]; True se (px,py) esta dentro do triangulo projetado em xy (com borda)."""
    a, b, c = P[:, 0, :2], P[:, 1, :2], P[:, 2, :2]

    def s(p1, p2):
        return (px - p2[:, 0]) * (p1[:, 1] - p2[:, 1]) - (p1[:, 0] - p2[:, 0]) * (py - p2[:, 1])

    d1, d2, d3 = s(a, b), s(b, c), s(c, a)
    neg = (d1 < 0) | (d2 < 0) | (d3 < 0)
    pos = (d1 > 0) | (d2 > 0) | (d3 > 0)
    return ~(neg & pos)
