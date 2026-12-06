"""Rasterizador por software das miniaturas do menu (tools/petfx).

Mesma geometria/texturas dos modelos do jogo, pose de repouso, camera ortografica.
Z-buffer, UV e normal interpolados por pixel, luz principal + preenchimento + borda,
especular pela rugosidade, auto-iluminacao e translucidos por cima (de tras pra frente).
"""
import math

import numpy as np
from PIL import Image

from meshlib import flatten


def _color_source(spec, tint_fn, palette_fn, Tex):
    tx = spec['tex']
    if isinstance(tx, Tex):
        img = np.asarray(tx.img.resize((tx.w, tx.h)).convert('RGB'), np.float32) / 255.0
        if spec.get('recolor'):
            msk = np.asarray(tx.mask.resize((tx.w, tx.h)), np.float32)[..., None] / 255.0
            img = img * (1 - msk) + img * np.asarray(tint_fn(spec, 0), np.float32) * msk
        return img
    if spec.get('recolor'):
        return np.asarray(palette_fn(spec['base'], 0), np.float32)
    return np.asarray([((tx >> 16) & 255) / 255.0, ((tx >> 8) & 255) / 255.0, (tx & 255) / 255.0], np.float32)


def render(pet, pose, tint_fn, palette_fn, Tex, size=192, ss=2, azim=28.0, elev=12.0, skip=('beam', 'tongue')):
    S = size * ss
    a, e = math.radians(azim), math.radians(elev)
    d = np.array([math.cos(e) * math.cos(a), math.cos(e) * math.sin(a), math.sin(e)])   # alvo -> camera
    right = np.cross([0.0, 0.0, 1.0], -d)
    right = -right / np.linalg.norm(right)
    up = np.cross(d, right)
    up = -up / np.linalg.norm(up) if up[2] < 0 else up / np.linalg.norm(up)
    light = np.array([0.45, -0.35, 0.82])
    light = light / np.linalg.norm(light)
    fill = np.array([-0.3, 0.6, 0.2])
    fill = fill / np.linalg.norm(fill)

    tris = []   # (P[3,3] mundo, N[3,3], UV[3,2], spec, src)
    cache = {}
    for part, (R, t) in zip(pet.parts, pose):
        if part.name.startswith('lid') or part.name in skip:
            continue
        for m in flatten(part.meshes):
            spec = pet.mats[m.mat]
            if m.mat not in cache:
                cache[m.mat] = _color_source(spec, tint_fn, palette_fn, Tex)
            P = m.P @ R.T + t + (0, 0, pet.hover)
            N = m.N @ R.T
            for f in m.F:
                tris.append((P[f], N[f], m.UV[f], spec, cache[m.mat]))
    allp = np.concatenate([tr[0] for tr in tris])
    sx = allp @ right
    sy = allp @ up
    cx, cy = (sx.min() + sx.max()) / 2, (sy.min() + sy.max()) / 2
    span = max(sx.max() - sx.min(), sy.max() - sy.min()) * 1.12
    scale = S / span

    def project(P):
        x = (P @ right - cx) * scale + S / 2
        y = S / 2 - (P @ up - cy) * scale
        z = P @ d
        return x, y, z

    rgb = np.zeros((S, S, 3), np.float32)
    alpha = np.zeros((S, S), np.float32)
    zbuf = np.full((S, S), -1e9, np.float32)

    def shade(n, col, spec, view_n):
        n = n / (np.linalg.norm(n, axis=-1, keepdims=True) + 1e-9)
        lam = np.clip(n @ light, 0, 1)
        fil = np.clip(n @ fill, 0, 1)
        rim = np.clip(1.0 - np.abs(n @ d), 0, 1) ** 3
        h = light + d
        h = h / np.linalg.norm(h)
        rough = spec.get('rough', 0.5)
        shin = 4 + (1 - rough) * 90
        sp = np.clip(n @ h, 0, 1) ** shin * (1 - rough) * 0.9
        out = col * (0.38 + 0.72 * lam[..., None] + 0.18 * fil[..., None]) + sp[..., None] + rim[..., None] * 0.12
        if spec.get('illum'):
            out = col * (1.0 + 0.25 * spec['illum'])
        return np.clip(out, 0, 1)

    def draw(tri, blend):
        P, N, UV, spec, src = tri
        x, y, z = project(P)
        x0, x1 = int(max(0, math.floor(x.min()))), int(min(S - 1, math.ceil(x.max())))
        y0, y1 = int(max(0, math.floor(y.min()))), int(min(S - 1, math.ceil(y.max())))
        if x1 < x0 or y1 < y0:
            return
        den = (y[1] - y[2]) * (x[0] - x[2]) + (x[2] - x[1]) * (y[0] - y[2])
        if abs(den) < 1e-9:
            return
        gx, gy = np.meshgrid(np.arange(x0, x1 + 1) + 0.5, np.arange(y0, y1 + 1) + 0.5)
        w0 = ((y[1] - y[2]) * (gx - x[2]) + (x[2] - x[1]) * (gy - y[2])) / den
        w1 = ((y[2] - y[0]) * (gx - x[2]) + (x[0] - x[2]) * (gy - y[2])) / den
        w2 = 1 - w0 - w1
        inside = (w0 >= -1e-4) & (w1 >= -1e-4) & (w2 >= -1e-4)
        if not inside.any():
            return
        zz = w0 * z[0] + w1 * z[1] + w2 * z[2]
        zsub = zbuf[y0:y1 + 1, x0:x1 + 1]
        vis = inside & (zz > zsub)
        if not vis.any():
            return
        n = w0[..., None] * N[0] + w1[..., None] * N[1] + w2[..., None] * N[2]
        # face de tras (membrana/backfaces): vira a normal pra camera
        flip = (n @ d) < 0
        n[flip] = -n[flip]
        if src.ndim == 1:
            col = np.broadcast_to(src, n.shape)
        else:
            u = w0 * UV[0, 0] + w1 * UV[1, 0] + w2 * UV[2, 0]
            v = w0 * UV[0, 1] + w1 * UV[1, 1] + w2 * UV[2, 1]
            th, tw = src.shape[:2]
            col = src[np.clip((v * th).astype(int), 0, th - 1), np.clip((u * tw).astype(int), 0, tw - 1)]
        c = shade(n, col, spec, d)
        if not blend:
            zsub[vis] = zz[vis]
            rgb[y0:y1 + 1, x0:x1 + 1][vis] = c[vis]
            alpha[y0:y1 + 1, x0:x1 + 1][vis] = 1.0
        else:
            op = spec.get('opacity', 1.0)
            dst = rgb[y0:y1 + 1, x0:x1 + 1]
            da = alpha[y0:y1 + 1, x0:x1 + 1]
            dst[vis] = dst[vis] * (1 - op) + c[vis] * op
            da[vis] = da[vis] + (1 - da[vis]) * op

    opaque = [t for t in tris if t[3].get('opacity', 1.0) >= 1.0]
    trans = [t for t in tris if t[3].get('opacity', 1.0) < 1.0]
    for tri in opaque:
        draw(tri, False)
    trans.sort(key=lambda tr: float((tr[0] @ d).mean()))
    for tri in trans:
        draw(tri, True)

    img = np.dstack([rgb, alpha])
    im = Image.fromarray((np.clip(img, 0, 1) * 255).astype(np.uint8), 'RGBA')
    return im.resize((size, size), Image.LANCZOS)
