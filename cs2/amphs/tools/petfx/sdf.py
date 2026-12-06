"""Modelagem organica dos pets (tools/petfx): SDF + fusao suave + marching cubes.

Uma forma = funcao f(P[n,3]) -> distancia (negativo dentro). Primitivas:
sphere, ellipsoid, capsule (cone arredondado, raio diferente nas pontas), torus,
rbox. Operacoes: union/smooth (smin polinomial), sub (diferenca suave).
`mesh()` gera a malha (skimage marching cubes), normal pelo gradiente da SDF e
UV esferico em volta de `uv_center` (mesma convencao da pintura: az 0 = frente +X,
el 0 = equador), com a costura de tras (u 0/1) separada.

Precisa do scikit-image no site do usuario: rodar o gerador SEM `python -I`.
"""
import math

import numpy as np

from meshlib import Mesh

# triangulos por ~2000 u^3 de caixa (corpo de pet ~ 3-5k tris)
TRI_BUDGET = 1800


def _v(x):
    return np.asarray(x, float)


# ------------------------------------------------------------ primitivas
def sphere(c, r):
    c = _v(c)
    return lambda P: np.linalg.norm(P - c, axis=-1) - r


def ellipsoid(c, r, R=None):
    """SDF aproximada (Inigo Quilez). R = rotacao do mundo pra local (transposta da do objeto)."""
    c, r = _v(c), _v(r)
    Rt = None if R is None else np.asarray(R).T

    def f(P):
        q = P - c
        if Rt is not None:
            q = q @ Rt.T
        k0 = np.linalg.norm(q / r, axis=-1)
        k1 = np.linalg.norm(q / (r * r), axis=-1)
        return k0 * (k0 - 1.0) / np.maximum(k1, 1e-9)
    return f


def capsule(a, b, ra, rb=None):
    """Cone arredondado de a (raio ra) ate b (raio rb)."""
    a, b = _v(a), _v(b)
    rb = ra if rb is None else rb

    def f(P):
        ba = b - a
        L = np.linalg.norm(ba)
        pa = P - a
        h = np.clip((pa @ ba) / (L * L), 0.0, 1.0)
        return np.linalg.norm(pa - h[..., None] * ba, axis=-1) - (ra + (rb - ra) * h)
    return f


def chain(points, radii, k=0.4):
    """Tubo suave por uma polilinha (rabo, tentaculo)."""
    segs = [capsule(points[i], points[i + 1], radii[i], radii[i + 1]) for i in range(len(points) - 1)]
    return smooth(*segs, k=k)


def torus(c, R_major, r_minor):
    c = _v(c)

    def f(P):
        q = P - c
        xy = np.linalg.norm(q[..., :2], axis=-1) - R_major
        return np.sqrt(xy * xy + q[..., 2] ** 2) - r_minor
    return f


def rbox(c, half, r):
    c, half = _v(c), _v(half)

    def f(P):
        q = np.abs(P - c) - half + r
        return np.linalg.norm(np.maximum(q, 0.0), axis=-1) + np.minimum(q.max(axis=-1), 0.0) - r
    return f


# ------------------------------------------------------------ operacoes
def union(*fs):
    return lambda P: np.min(np.stack([f(P) for f in fs]), axis=0)


def smooth(*fs, k=1.0):
    """Uniao suave (smin polinomial): k = raio da fusao."""
    def f(P):
        d = fs[0](P)
        for g in fs[1:]:
            e = g(P)
            h = np.clip(0.5 + 0.5 * (e - d) / k, 0.0, 1.0)
            d = e * (1 - h) + d * h - k * h * (1 - h)
        return d
    return f


def sub(fa, fb, k=0.0):
    """fa - fb (k > 0 = borda suave)."""
    if k <= 0:
        return lambda P: np.maximum(fa(P), -fb(P))

    def f(P):
        d1, d2 = fa(P), -fb(P)
        h = np.clip(0.5 - 0.5 * (d2 - d1) / k, 0.0, 1.0)
        return d2 * (1 - h) + d1 * h + k * h * (1 - h)
    return f


def mirror_y(f):
    """Simetria esquerda/direita (modela um lado so)."""
    def g(P):
        Q = np.array(P, float, copy=True)
        Q[..., 1] = np.abs(Q[..., 1])
        return f(Q)
    return g


# ------------------------------------------------------------ malha
def mesh(mat, f, lo, hi, step=0.18, uv_center=(0, 0, 0)):
    from skimage import measure

    lo, hi = _v(lo), _v(hi)
    n = np.maximum(np.ceil((hi - lo) / step).astype(int) + 1, 4)
    xs = [np.linspace(lo[i], hi[i], n[i]) for i in range(3)]
    G = np.stack(np.meshgrid(*xs, indexing='ij'), axis=-1)
    vol = f(G.reshape(-1, 3)).reshape(G.shape[:3])
    spacing = tuple((hi[i] - lo[i]) / (n[i] - 1) for i in range(3))
    V, F, _, _ = measure.marching_cubes(vol, 0.0, spacing=spacing)
    V = V + lo
    # decimacao quadrica (o marching cubes sai com 10x mais triangulo que precisa);
    # UV e normal sao calculados DEPOIS, pela posicao, entao nao estragam
    import fast_simplification
    budget = max(400, int(TRI_BUDGET * (np.prod(hi - lo) / 2000.0) ** (2 / 3)))
    if len(F) > budget:
        V, F = fast_simplification.simplify(V.astype(np.float32), F.astype(np.int32), target_reduction=1.0 - budget / len(F))
        V = V.astype(float)
        F = F.astype(np.int64)
    # normal pelo gradiente da SDF (mais liso que o da malha)
    e = min(spacing) * 0.5
    N = np.stack([f(V + [e, 0, 0]) - f(V - [e, 0, 0]), f(V + [0, e, 0]) - f(V - [0, e, 0]), f(V + [0, 0, e]) - f(V - [0, 0, e])], axis=-1)
    N = N / (np.linalg.norm(N, axis=-1, keepdims=True) + 1e-12)
    # UV esferico em volta de uv_center
    q = V - _v(uv_center)
    az = np.arctan2(q[:, 1], q[:, 0])
    el = np.arctan2(q[:, 2], np.linalg.norm(q[:, :2], axis=-1))
    UV = np.stack([0.5 + az / (2 * math.pi), 0.5 - el / math.pi], axis=-1)
    # costura de tras: triangulo com u atravessando 0/1 ganha vertices proprios com u+1
    F = F.copy()
    tri_u = UV[F, 0]
    wrap = (tri_u.max(axis=1) - tri_u.min(axis=1)) > 0.5
    if wrap.any():
        extraP, extraN, extraUV = [], [], []
        base = len(V)
        for t in np.nonzero(wrap)[0]:
            for k in range(3):
                vi = F[t, k]
                uv = UV[vi].copy()
                if uv[0] < 0.5:
                    uv[0] += 1.0
                extraP.append(V[vi])
                extraN.append(N[vi])
                extraUV.append(uv)
                F[t, k] = base
                base += 1
        V = np.vstack([V, extraP])
        N = np.vstack([N, extraN])
        UV = np.vstack([UV, extraUV])
    m = Mesh(mat).add(V, N, UV, F)
    return m.orient()


def surface_along(f, c, az, el, r_max=20.0):
    """Ponto da superficie f=0 no raio que sai de c na direcao (az, el) em graus."""
    c = _v(c)
    a, e = math.radians(az), math.radians(el)
    d = np.array([math.cos(e) * math.cos(a), math.cos(e) * math.sin(a), math.sin(e)])
    lo, hi = 0.0, r_max
    for _ in range(60):
        mid = 0.5 * (lo + hi)
        if f((c + d * mid)[None, :])[0] < 0:
            lo = mid
        else:
            hi = mid
    return c + d * lo
