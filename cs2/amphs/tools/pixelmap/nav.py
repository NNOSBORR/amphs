"""Nav mesh do CS2 (maps/<mapa>.nav, versao 35/36) -> poligonos das areas, so para saber o que e "area jogavel".

Formato (achado olhando o arquivo do Mirage v36; so a parte que interessa):
    u32 magic 0xFEEDFACE, u32 versao, ... cabecalho de tamanho variavel ...
    u32 n_corners, n_corners * float3           (cantos compartilhados)
    u32 n_polys, n_polys * { u8 n; u32 idx[n]; u32 extra }   (extra = 0xFFFFFFFF no Mirage)
O inicio da lista de cantos e achado por varredura (primeiro u32 N seguido de N float3 plausiveis), entao o
parser nao depende do resto do cabecalho. Se algo nao fechar, devolve None e o find_spots segue sem nav.
"""
import os
import struct
import subprocess

import numpy as np

CLI = r'C:\Users\mahir\Tools\Source2Viewer\Source2Viewer-CLI.exe'
GAME = r'F:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive\game\csgo'


def ensure_nav_file(mapname, out_dir, game=GAME):
    dst = os.path.join(out_dir, 'raw', 'nav')
    path = os.path.join(dst, 'maps', mapname + '.nav')
    if not os.path.isfile(path):
        os.makedirs(dst, exist_ok=True)
        vpk = os.path.join(game, 'maps', mapname + '.vpk')
        subprocess.run([CLI, '-i', vpk, '-f', 'maps/%s.nav' % mapname, '-o', dst], capture_output=True)
    return path if os.path.isfile(path) else None


def parse(path):
    b = open(path, 'rb').read()
    if len(b) < 16 or struct.unpack_from('<I', b, 0)[0] != 0xFEEDFACE:
        return None
    for o in range(8, min(len(b) - 8, 4096)):
        n = struct.unpack_from('<I', b, o)[0]
        if not (16 < n < 1_000_000) or o + 4 + 12 * n + 4 > len(b):
            continue
        c = np.frombuffer(b, '<f4', 3 * n, o + 4).reshape(-1, 3)
        if not (np.isfinite(c).all() and (np.abs(c) < 65536).all() and np.ptp(c[:, 0]) > 256):
            continue
        p = o + 4 + 12 * n
        npoly = struct.unpack_from('<I', b, p)[0]
        p += 4
        if not (0 < npoly < 1_000_000):
            continue
        start, idx = [0], []
        ok = True
        for _ in range(npoly):
            if p >= len(b):
                ok = False
                break
            k = b[p]
            p += 1
            if not (3 <= k <= 64) or p + 4 * k + 4 > len(b):
                ok = False
                break
            ii = struct.unpack_from('<%dI' % k, b, p)
            if max(ii) >= n:
                ok = False
                break
            idx.extend(ii)
            start.append(len(idx))
            p += 4 * k + 4
        if ok:
            return c.astype(np.float64), np.asarray(start, np.int64), np.asarray(idx, np.int64)
    return None


class Nav:
    """consulta: perto(x, y, z, margem_xy, margem_z) -> algum poligono de nav a <= margem."""

    def __init__(self, corners, start, idx, cell=128.0):
        self.c, self.s, self.i = corners, start, idx
        self.cell = cell
        self.polys = []
        self.grid = {}
        for k in range(len(start) - 1):
            P = corners[idx[start[k]:start[k + 1]]]
            A = np.c_[P[:, 0], P[:, 1], np.ones(len(P))]
            plane = np.linalg.lstsq(A, P[:, 2], rcond=None)[0]
            self.polys.append((P[:, :2], plane, P[:, 2].min(), P[:, 2].max()))
            lo = np.floor(P[:, :2].min(0) / cell).astype(int)
            hi = np.floor(P[:, :2].max(0) / cell).astype(int)
            for gx in range(lo[0], hi[0] + 1):
                for gy in range(lo[1], hi[1] + 1):
                    self.grid.setdefault((gx, gy), []).append(k)

    @staticmethod
    def _dist(q, P):
        n = len(P)
        inside = False
        best = 1e30
        for a in range(n):
            u, v = P[a], P[(a + 1) % n]
            if (u[1] > q[1]) != (v[1] > q[1]):
                x = u[0] + (q[1] - u[1]) * (v[0] - u[0]) / (v[1] - u[1])
                if x > q[0]:
                    inside = not inside
            e = v - u
            t = min(max(((q - u) @ e) / max(e @ e, 1e-12), 0.0), 1.0)
            best = min(best, float(np.linalg.norm(q - (u + e * t))))
        return 0.0 if inside else best

    def near(self, x, y, z, mxy=24.0, mz=24.0):
        q = np.array([x, y])
        ks = set()
        for gx in (int(np.floor((x - mxy) / self.cell)), int(np.floor((x + mxy) / self.cell))):
            for gy in (int(np.floor((y - mxy) / self.cell)), int(np.floor((y + mxy) / self.cell))):
                ks.update(self.grid.get((gx, gy), ()))
        for k in ks:
            P, pl, zmin, zmax = self.polys[k]
            if z < zmin - mz - 64 or z > zmax + mz + 64:
                continue
            if self._dist(q, P) <= mxy and abs(pl[0] * x + pl[1] * y + pl[2] - z) <= mz:
                return True
        return False


def load(mapname, out_dir, game=GAME):
    path = ensure_nav_file(mapname, out_dir, game)
    if not path:
        return None
    r = parse(path)
    return Nav(*r) if r else None
