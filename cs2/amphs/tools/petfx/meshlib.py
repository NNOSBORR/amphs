"""Geometria procedural dos pets 3D (tools/petfx).

Convencao da Source: +X frente, +Y esquerda, +Z cima, unidades do jogo.
Cada malha tem UM material. Triangulos sao orientados pra fora (CCW visto de
fora = frente, igual Blender/Source Tools); `orient()` acerta pelo normal.
UV: u = 0.5 + az/360 (az 0 = frente, + = esquerda do pet = direita de quem olha),
v_img = 0.5 - el/180 (0 = topo). No DMX vai (u, 1 - v_img).
"""
import math

import numpy as np


def rot_matrix(pitch=0.0, yaw=0.0, roll=0.0):
    """QAngle da Source (graus) -> matriz 3x3 (colunas = frente, esquerda, cima)."""
    p, y, r = (math.radians(a) for a in (pitch, yaw, roll))
    sp, cp = math.sin(p), math.cos(p)
    sy, cy = math.sin(y), math.cos(y)
    sr, cr = math.sin(r), math.cos(r)
    return np.array([
        [cp * cy, sp * sr * cy - cr * sy, sp * cr * cy + sr * sy],
        [cp * sy, sp * sr * sy + cr * cy, sp * cr * sy - sr * cy],
        [-sp, sr * cp, cr * cp],
    ])


def axis_to(direction):
    """Matriz que leva +Z pra `direction` (pra cones/tubos apontados)."""
    d = np.asarray(direction, float)
    d = d / np.linalg.norm(d)
    z = np.array([0.0, 0.0, 1.0])
    v = np.cross(z, d)
    c = float(np.dot(z, d))
    if np.linalg.norm(v) < 1e-9:
        return np.eye(3) if c > 0 else np.diag([1.0, -1.0, -1.0])
    k = np.array([[0, -v[2], v[1]], [v[2], 0, -v[0]], [-v[1], v[0], 0]])
    return np.eye(3) + k + k @ k * (1.0 / (1.0 + c))


def sph_dir(az, el):
    a, e = math.radians(az), math.radians(el)
    return np.array([math.cos(e) * math.cos(a), math.cos(e) * math.sin(a), math.sin(e)])


class Mesh:
    def __init__(self, mat):
        self.mat = mat
        self.P = np.zeros((0, 3))
        self.N = np.zeros((0, 3))
        self.UV = np.zeros((0, 2))
        self.F = np.zeros((0, 3), int)

    def add(self, P, N, UV, F):
        base = len(self.P)
        self.P = np.vstack([self.P, P])
        self.N = np.vstack([self.N, N])
        self.UV = np.vstack([self.UV, UV])
        self.F = np.vstack([self.F, np.asarray(F, int) + base])
        return self

    def transformed(self, R=None, t=(0, 0, 0)):
        m = Mesh(self.mat)
        R = np.eye(3) if R is None else np.asarray(R)
        m.P = self.P @ R.T + np.asarray(t, float)
        m.N = self.N @ R.T
        m.UV = self.UV.copy()
        m.F = self.F.copy()
        return m

    def orient(self, flip=False):
        """Gira cada triangulo pra cross(b-a, c-a) concordar com o normal medio."""
        a, b, c = self.P[self.F[:, 0]], self.P[self.F[:, 1]], self.P[self.F[:, 2]]
        cr = np.cross(b - a, c - a)
        n = self.N[self.F].sum(axis=1)
        bad = (np.einsum('ij,ij->i', cr, n) < 0) ^ flip
        self.F[bad] = self.F[bad][:, [0, 2, 1]]
        return self


def grid(mat, nu, nv, fn):
    """Superficie parametrica: fn(u, v) -> (pos, normal), u,v em [0,1] (v=0 topo)."""
    P, N, UV, F = [], [], [], []
    for j in range(nv + 1):
        v = j / nv
        for i in range(nu + 1):
            u = i / nu
            p, n = fn(u, v)
            P.append(p)
            ln = np.linalg.norm(n)
            N.append(n / ln if ln > 1e-9 else np.array([0.0, 0.0, 1.0 if v < 0.5 else -1.0]))
            UV.append((u, v))
    w = nu + 1
    for j in range(nv):
        for i in range(nu):
            a, b, c, d = j * w + i, j * w + i + 1, (j + 1) * w + i + 1, (j + 1) * w + i
            F += [(a, b, c), (a, c, d)]
    return Mesh(mat).add(np.array(P), np.array(N), np.array(UV), F).orient()


def ellipsoid(mat, c, r, nu=36, nv=22, R=None):
    c = np.asarray(c, float)
    r = np.asarray(r if np.ndim(r) else (r, r, r), float)
    R = np.eye(3) if R is None else np.asarray(R)

    def fn(u, v):
        az = (u - 0.5) * 2 * math.pi
        el = math.pi / 2 - v * math.pi
        d = np.array([math.cos(el) * math.cos(az), math.cos(el) * math.sin(az), math.sin(el)])
        return c + R @ (r * d), R @ (d / r)
    return grid(mat, nu, nv, fn)


def revolve(mat, profile, c=(0, 0, 0), nu=32, R=None, sx=1.0, sy=1.0):
    """Superficie de revolucao em Z. profile = [(raio, z), ...] de cima pra baixo."""
    prof = np.asarray(profile, float)
    c = np.asarray(c, float)
    R = np.eye(3) if R is None else np.asarray(R)
    # normais do perfil (derivada) e v = comprimento de arco normalizado
    seg = np.linalg.norm(np.diff(prof, axis=0), axis=1)
    arc = np.concatenate([[0], np.cumsum(seg)])
    arc = arc / max(arc[-1], 1e-9)
    tang = np.gradient(prof, axis=0)
    P, N, UV, F = [], [], [], []
    for j, (rr, z) in enumerate(prof):
        dr, dz = tang[j]
        for i in range(nu + 1):
            u = i / nu
            az = (u - 0.5) * 2 * math.pi
            ca, sa = math.cos(az), math.sin(az)
            p = np.array([rr * ca * sx, rr * sa * sy, z])
            n = np.array([-dz * ca / sx, -dz * sa / sy, dr])   # perfil de cima pra baixo -> normal pra fora
            P.append(c + R @ p)
            N.append(R @ n)
            UV.append((u, arc[j]))
    w = nu + 1
    for j in range(len(prof) - 1):
        for i in range(nu):
            a, b, cc, d = j * w + i, j * w + i + 1, (j + 1) * w + i + 1, (j + 1) * w + i
            F += [(a, b, cc), (a, cc, d)]
    N = np.array(N)
    N = N / (np.linalg.norm(N, axis=1, keepdims=True) + 1e-9)
    return Mesh(mat).add(np.array(P), N, np.array(UV), F).orient()


def cone(mat, base, direction, radius, height, nu=24, cap=True):
    R = axis_to(direction)
    prof = [(0.0001, height), (radius, 0.0)]
    if cap:
        prof.append((0.0001, 0.0))
    return revolve(mat, prof, base, nu, R)


def cylinder(mat, base, direction, radius, height, nu=20):
    R = axis_to(direction)
    prof = [(0.0001, height), (radius, height), (radius, 0.0), (0.0001, 0.0)]
    return revolve(mat, prof, base, nu, R)


def tube(mat, points, radii, nu=14):
    """Tubo ao longo de uma polilinha (rabo); pontas fechadas com meia esfera."""
    pts = np.asarray(points, float)
    rad = np.asarray(radii, float)
    P, N, UV, F = [], [], [], []
    up = np.array([0.0, 0.0, 1.0])
    for k, p in enumerate(pts):
        t = pts[min(k + 1, len(pts) - 1)] - pts[max(k - 1, 0)]
        t = t / np.linalg.norm(t)
        a = np.cross(t, up)
        if np.linalg.norm(a) < 1e-6:
            a = np.cross(t, [1.0, 0, 0])
        a /= np.linalg.norm(a)
        b = np.cross(t, a)
        for i in range(nu + 1):
            ang = 2 * math.pi * i / nu
            n = a * math.cos(ang) + b * math.sin(ang)
            P.append(p + n * rad[k])
            N.append(n)
            UV.append((i / nu, k / (len(pts) - 1)))
    w = nu + 1
    for k in range(len(pts) - 1):
        for i in range(nu):
            q, r_, s, t_ = k * w + i, k * w + i + 1, (k + 1) * w + i + 1, (k + 1) * w + i
            F += [(q, r_, s), (q, s, t_)]
    m = Mesh(mat).add(np.array(P), np.array(N), np.array(UV), F).orient()
    m.add_parts = [ellipsoid(mat, pts[0], rad[0], 12, 8), ellipsoid(mat, pts[-1], rad[-1], 12, 8)]
    return m


def torus(mat, c, R_major, r_minor, nu=40, nv=12):
    c = np.asarray(c, float)

    def fn(u, v):
        a = u * 2 * math.pi
        b = v * 2 * math.pi
        ring = np.array([math.cos(a), math.sin(a), 0.0])
        n = ring * math.cos(b) + np.array([0, 0, 1.0]) * math.sin(b)
        return c + ring * R_major + n * r_minor, n
    return grid(mat, nu, nv, fn)


def triangulate(poly):
    """Ear clipping (poligono simples 2D, qualquer sentido)."""
    pts = [tuple(p) for p in poly]
    idx = list(range(len(pts)))
    area = sum(pts[i][0] * pts[(i + 1) % len(pts)][1] - pts[(i + 1) % len(pts)][0] * pts[i][1] for i in range(len(pts)))
    if area < 0:
        idx.reverse()

    def inside(p, a, b, c):
        def s(p1, p2, p3):
            return (p1[0] - p3[0]) * (p2[1] - p3[1]) - (p2[0] - p3[0]) * (p1[1] - p3[1])
        d1, d2, d3 = s(p, a, b), s(p, b, c), s(p, c, a)
        return not ((d1 < 0 or d2 < 0 or d3 < 0) and (d1 > 0 or d2 > 0 or d3 > 0))
    tris = []
    guard = 0
    while len(idx) > 3 and guard < 10000:
        guard += 1
        clipped = False
        for k in range(len(idx)):
            i0, i1, i2 = idx[k - 1], idx[k], idx[(k + 1) % len(idx)]
            a, b, c = pts[i0], pts[i1], pts[i2]
            if (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]) <= 0:
                continue
            if any(inside(pts[j], a, b, c) for j in idx if j not in (i0, i1, i2)):
                continue
            tris.append((i0, i1, i2))
            idx.pop(k)
            clipped = True
            break
        if not clipped:
            # sem orelha valida: tira o vertice mais colinear (ponto repetido/reto) e segue
            def area(k):
                a, b, c = pts[idx[k - 1]], pts[idx[k]], pts[idx[(k + 1) % len(idx)]]
                return abs((b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]))
            idx.pop(min(range(len(idx)), key=area))
    if len(idx) == 3:
        tris.append(tuple(idx))
    return tris


def membrane(mat, poly_yz, x=0.0):
    """Placa fina no plano YZ (asa), duas faces (o material tambem renderiza o verso)."""
    pts = np.asarray(poly_yz, float)
    P = np.c_[np.full(len(pts), x), pts]
    lo, hi = pts.min(axis=0), pts.max(axis=0)
    UV = (pts - lo) / np.maximum(hi - lo, 1e-6)
    tris = triangulate(pts)
    front = Mesh(mat).add(P, np.tile([1.0, 0, 0], (len(P), 1)), UV, tris).orient()
    back = Mesh(mat).add(P + [-0.05, 0, 0], np.tile([-1.0, 0, 0], (len(P), 1)), UV, tris).orient()
    return [front, back]


def star_prism(mat, c, outer, inner, thickness, bulge=0.0, points=5):
    """Estrela de N pontas no plano YZ, virada pra +X, com o miolo estufado."""
    c = np.asarray(c, float)
    ring = []
    for k in range(points * 2):
        ang = math.pi / 2 + k * math.pi / points
        rr = outer if k % 2 == 0 else inner
        ring.append((math.cos(ang) * rr, math.sin(ang) * rr))
    meshes = []
    for side in (1, -1):
        P = [c + [side * (thickness / 2 + bulge), 0, 0]]
        for (y, z) in ring:
            P.append(c + [side * thickness / 2, y, z])
        P = np.array(P)
        N = np.tile([side * 1.0, 0, 0], (len(P), 1))
        UV = [(0.5, 0.5)] + [(0.5 + y / (2 * outer), 0.5 - z / (2 * outer)) for (y, z) in ring]
        F = [(0, 1 + k, 1 + (k + 1) % len(ring)) for k in range(len(ring))]
        m = Mesh(mat).add(P, N, np.array(UV), F)
        # normal suave: aponta pra fora + um pouco pro lado do miolo estufado
        for i in range(1, len(P)):
            d = P[i] - c
            d[0] = 0
            m.N[i] = np.array([side * 1.0, 0, 0]) + 0.35 * d / (np.linalg.norm(d) + 1e-9)
        m.N[0] = [side * 1.0, 0, 0]
        meshes.append(m.orient())
    # lateral
    P, N, UV, F = [], [], [], []
    for k, (y, z) in enumerate(ring):
        y2, z2 = ring[(k + 1) % len(ring)]
        e = np.array([0, z2 - z, -(y2 - y)])
        e = e / (np.linalg.norm(e) + 1e-9)
        if np.dot(e, [0, y + y2, z + z2]) < 0:
            e = -e
        base = len(P)
        for (yy, zz) in ((y, z), (y2, z2)):
            for xx in (thickness / 2, -thickness / 2):
                P.append(c + [xx, yy, zz])
                N.append(e)
                UV.append((k / len(ring), 0.5 + xx / thickness))
        F += [(base, base + 2, base + 3), (base, base + 3, base + 1)]
    meshes.append(Mesh(mat).add(np.array(P), np.array(N), np.array(UV), F).orient())
    return meshes


def flatten(items):
    out = []
    for it in items:
        if isinstance(it, (list, tuple)):
            out += flatten(it)
        elif isinstance(it, Mesh):
            out.append(it)
            out += getattr(it, 'add_parts', [])
    return out


def smooth_normals(mesh):
    """Normais por vertice a partir das faces (formas sem normal analitica)."""
    P, F = mesh.P, mesh.F
    fn = np.cross(P[F[:, 1]] - P[F[:, 0]], P[F[:, 2]] - P[F[:, 0]])
    N = np.zeros_like(P)
    for k in range(3):
        np.add.at(N, F[:, k], fn)
    # costura do grid (u=0 e u=1 no mesmo ponto): junta as normais de vertices coincidentes
    key = np.round(P, 4)
    _, inv = np.unique(key, axis=0, return_inverse=True)
    acc = np.zeros((inv.max() + 1, 3))
    np.add.at(acc, inv.ravel(), N)
    N = acc[inv.ravel()]
    mesh.N = N / (np.linalg.norm(N, axis=1, keepdims=True) + 1e-9)
    return mesh


def superellipsoid(mat, c, r, e=0.35, nu=40, nv=26, R=None):
    """Caixa arredondada (e pequeno = mais quadrado). Mesmo UV da esfera."""
    c = np.asarray(c, float)
    r = np.asarray(r, float)
    R = np.eye(3) if R is None else np.asarray(R)

    def sp(x, p):
        return math.copysign(abs(x) ** p, x)

    def fn(u, v):
        az = (u - 0.5) * 2 * math.pi
        el = math.pi / 2 - v * math.pi
        d = np.array([sp(math.cos(el), e) * sp(math.cos(az), e), sp(math.cos(el), e) * sp(math.sin(az), e), sp(math.sin(el), e)])
        return c + R @ (r * d), R @ d
    m = grid(mat, nu, nv, fn)
    return smooth_normals(m).orient()


def implicit_star(mat, f, c, scale, nu=64, nv=40, r_max=2.0):
    """Superficie f(p) = 0 (f < 0 dentro), estrelada a partir da origem, amostrada
    por raios: pra cada direcao da esfera acha a raiz mais de fora (anda de r_max
    pra dentro e refina por bisseccao). UV = mesma projecao da esfera."""
    c = np.asarray(c, float)
    s = np.asarray(scale if np.ndim(scale) else (scale, scale, scale), float)

    def radius(d):
        steps = 160
        prev = r_max
        for k in range(1, steps + 1):
            r = r_max * (1 - k / steps)
            if f(d * r) < 0:
                lo, hi = r, prev
                for _ in range(30):
                    mid = 0.5 * (lo + hi)
                    if f(d * mid) < 0:
                        lo = mid
                    else:
                        hi = mid
                return 0.5 * (lo + hi)
            prev = r
        return 1e-3

    def fn(u, v):
        az = (u - 0.5) * 2 * math.pi
        el = math.pi / 2 - v * math.pi
        d = np.array([math.cos(el) * math.cos(az), math.cos(el) * math.sin(az), math.sin(el)])
        p = d * radius(d)
        e = 1e-4
        g = np.array([f(p + [e, 0, 0]) - f(p - [e, 0, 0]), f(p + [0, e, 0]) - f(p - [0, e, 0]), f(p + [0, 0, e]) - f(p - [0, 0, e])])
        return c + p * s, g / s
    return grid(mat, nu, nv, fn)


def bezier(p0, p1, p2, n=8):
    """Pontos de uma curva quadratica (sem o ultimo)."""
    out = []
    for k in range(n):
        t = k / n
        out.append(tuple((1 - t) ** 2 * np.asarray(p0) + 2 * (1 - t) * t * np.asarray(p1) + t * t * np.asarray(p2)))
    return out
