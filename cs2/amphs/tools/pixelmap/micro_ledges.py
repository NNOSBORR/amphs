"""Micro-degraus recuados na colisao dos mapas (candidatos a "texture bug" / pixel de parede).

Entrada: <cs2_mapdata>/<mapa>/collision.npz (gerado pelo extract.py).
Regra fisica (RE 2026-10-17, tests/MOVEMENT_FUNCTIONS_RE_20261017.md): numa parede, uma faixa
horizontal de largura w entre a face de baixo (mais pra fora) e a de cima (recuada):
    w >= 0.0005  -> pega de pixel (o casco encostado na face de cima fica a 1/32 - w da de baixo)
    w >  1/32    -> chao (da pra ficar em pe na faixa)
    w >= 0.035   -> escalavel
Parede lisa / costura soldada nao segura (tests/TEXTURE_BUG_RESEARCH.md, jogo 10-16/10-31).

O que o script acha: triangulo que bloqueia player, virado pra cima, fino (largura = altura sobre a
maior aresta), comprido, com uma parede subindo de uma aresta longa e outra descendo da outra
(adjacencia por vertice soldado a 1/512 u), e a de cima recuada em relacao a de baixo. E o caso
estrito; faixa em rampa ou sem solda nao entra.

Uso (python com numpy; nav precisa do scipy do find_spots):
    python micro_ledges.py C:\\Users\\mahir\\cs2_mapdata [mapa ...] [--max-w 0.25] [--all]

Resultado em 2026-11-13 (dados extraidos em 10-08): nos 10 mapas competitivos so a Mirage tem
faixa com w < 1/32 (0.0216 u, 264 u de comprimento, x=1024 y=-2688..-2424 z=-80) e ela fica 44 u
ABAIXO do piso jogavel mais proximo (nav a 67 u) - fora da area jogavel. Train tem 4 de 0.12-0.13 u.
"""
import os
import sys
from collections import defaultdict

import numpy as np

W_MIN, W_MAX, LEN_MIN = 5e-4, 2.0, 12.0


def scan(root, name):
    z = np.load(os.path.join(root, name, 'collision.npz'))
    V = z['verts'].astype(np.float64)
    T = z['tris']
    player = z['tri_player'].astype(bool)
    _, wid = np.unique(np.round(V * 512).astype(np.int64), axis=0, return_inverse=True)
    wid = wid.reshape(-1)
    P = V[T]
    n = np.cross(P[:, 1] - P[:, 0], P[:, 2] - P[:, 0])
    area2 = np.linalg.norm(n, axis=1)
    ok = area2 > 1e-9
    n = n / np.maximum(area2, 1e-30)[:, None]
    lmax = np.stack([np.linalg.norm(P[:, (i + 1) % 3] - P[:, i], axis=1) for i in range(3)], axis=1).max(axis=1)
    width = area2 / np.maximum(lmax, 1e-9)
    up = n[:, 2] > 0.7
    wall = np.abs(n[:, 2]) < 0.2
    cand = np.nonzero(ok & player & up & (width >= W_MIN) & (width <= W_MAX) & (lmax >= LEN_MIN))[0]
    WT = wid[T]
    edge_walls = defaultdict(list)
    for t in np.nonzero(ok & player & wall)[0]:
        a, b, c = WT[t]
        for u, v in ((a, b), (b, c), (c, a)):
            edge_walls[(min(u, v), max(u, v))].append(t)
    out = []
    for t in cand:
        ids, pts = WT[t], P[t]
        zs = pts[:, 2]
        zt = zs.mean()
        if zs.max() - zs.min() > 0.5:
            continue
        above = below = None
        for i in range(3):
            u, v = ids[i], ids[(i + 1) % 3]
            if np.linalg.norm(pts[(i + 1) % 3] - pts[i]) < LEN_MIN:
                continue
            for w in edge_walls.get((min(u, v), max(u, v)), ()):
                wz = P[w][:, 2]
                if wz.max() > zt + 4.0 and wz.min() > zt - 0.5:
                    above = w
                if wz.min() < zt - 4.0 and wz.max() < zt + 0.5:
                    below = w
        if above is None or below is None:
            continue
        nb = n[below][:2]
        if np.linalg.norm(nb) < 0.5:
            continue
        nb = nb / np.linalg.norm(nb)
        if float(np.dot(P[below].mean(axis=0)[:2] - P[above].mean(axis=0)[:2], nb)) <= 0:
            continue
        out.append((float(width[t]), float(lmax[t]), float(zt), pts.mean(axis=0), nb))
    return len(cand), out


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    max_w = float(sys.argv[sys.argv.index('--max-w') + 1]) if '--max-w' in sys.argv else 0.25
    if '--max-w' in sys.argv:
        args.remove(sys.argv[sys.argv.index('--max-w') + 1])
    show_all = '--all' in sys.argv
    root = args[0]
    maps = args[1:] or sorted(os.listdir(root))
    try:
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import nav as navmod
    except Exception:
        navmod = None
    for name in maps:
        if not os.path.exists(os.path.join(root, name, 'collision.npz')):
            continue
        ncand, out = scan(root, name)
        w = np.array([o[0] for o in out]) if out else np.zeros(0)
        print(f'{name}: faixas finas={ncand} degraus recuados={len(out)}  w<1/32 (so pixel)={int((w < 1 / 32).sum())}'
              f'  1/32..0.25 (micro chao)={int(((w >= 1 / 32) & (w < 0.25)).sum())}  0.25..2 (friso)={int((w >= 0.25).sum())}')
        nv = None
        if navmod is not None:
            try:
                nv = navmod.load(name, os.path.join(root, name))
            except Exception:
                nv = None
        for o in sorted(out, key=lambda o: o[0]):
            if not show_all and o[0] >= max_w:
                continue
            c, nb = o[3], o[4]
            sx, sy = c[0] + nb[0] * 16.03, c[1] + nb[1] * 16.03
            where = ''
            if nv is not None:
                where = '  nav<=96u' if nv.near(sx, sy, o[2], 96.0, 96.0) else '  SEM nav perto (fora da area jogavel?)'
            print(f'    w={o[0]:.4f} comp={o[1]:.1f} z={o[2]:.2f} em=({c[0]:.1f},{c[1]:.1f}) n=({nb[0]:+.2f},{nb[1]:+.2f})'
                  f'  setpos {sx:.2f} {sy:.2f} {o[2] + 1:.2f}{where}')


if __name__ == '__main__':
    main()
