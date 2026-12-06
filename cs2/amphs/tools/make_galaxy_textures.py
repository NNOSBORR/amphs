"""Texturas do preset "anim galaxy" (visuals > materials), 1024x1024 tileaveis.

Por que existem: o galaxy usava materials/particle/tile/tile_clouds_02 +
tile_starfield do VPK — 512px BC1 com flag NO_LOD (1 mip so). Num boneco longe
isso serrilha/pixela. Aqui sai a mesma ideia em 1024 com cadeia de mips inteira
(mesmo formato do weed, DXT1 9 mips, que ja e comprovado em jogo).

  galaxy_nebula.png : nebulosa colorida (g_tColor), domain-warp de fBm periodico
  galaxy_stars.png  : estrelas brancas sobre preto (g_tSelfIllumMask), gaussianas
                      com sigma >= 0.7 px (some sem serrilhar nos mips) e brilho
                      em cruz so nas maiores.

uso: python make_galaxy_textures.py <pasta_de_saida>
Depois: make_galaxy_textures.ps1 compila (resourcecompiler) e copia pra assets/.
"""
import os
import sys
import numpy as np
from PIL import Image

SIZE = 1024
rng = np.random.default_rng(20261007)


def smooth(t):
    return t * t * t * (t * (t * 6 - 15) + 10)


def value_noise(cells, ox=0.0, oy=0.0, warp=None):
    """Value noise periodico em SIZE (cells divide o tile). warp = (dx, dy) em celulas."""
    grid = rng.random((cells, cells))
    y, x = np.mgrid[0:SIZE, 0:SIZE].astype(np.float64)
    fx = (x + 0.5) / SIZE * cells + ox
    fy = (y + 0.5) / SIZE * cells + oy
    if warp is not None:
        fx = fx + warp[0]
        fy = fy + warp[1]
    x0 = np.floor(fx).astype(np.int64)
    y0 = np.floor(fy).astype(np.int64)
    tx = smooth(fx - x0)
    ty = smooth(fy - y0)
    x0 %= cells
    y0 %= cells
    x1 = (x0 + 1) % cells
    y1 = (y0 + 1) % cells
    a = grid[y0, x0]
    b = grid[y0, x1]
    c = grid[y1, x0]
    d = grid[y1, x1]
    return (a * (1 - tx) + b * tx) * (1 - ty) + (c * (1 - tx) + d * tx) * ty


def fbm(base_cells, octaves, warp=None, gain=0.5):
    total = np.zeros((SIZE, SIZE))
    amp, norm, cells = 1.0, 0.0, base_cells
    for _ in range(octaves):
        w = None if warp is None else (warp[0] * cells / base_cells, warp[1] * cells / base_cells)
        total += amp * value_noise(cells, warp=w)
        norm += amp
        amp *= gain
        cells *= 2
    return total / norm


def nebula():
    # domain warp em duas passadas: filamentos em vez de "algodao"
    q = (fbm(4, 5) - 0.5) * 2.2, (fbm(4, 5) - 0.5) * 2.2
    r = (fbm(4, 5, warp=q) - 0.5) * 2.0, (fbm(4, 5, warp=q) - 0.5) * 2.0
    gas = fbm(4, 7, warp=r)
    hue = fbm(2, 4, warp=q)                       # troca lenta de cor pelo tile
    dust = fbm(8, 6, warp=r)                       # faixas escuras de poeira

    gas = np.clip((gas - 0.32) / 0.5, 0, 1) ** 1.6
    lanes = np.clip((dust - 0.42) / 0.25, 0, 1)
    gas *= 1.0 - 0.75 * lanes

    # paleta: espaco azul-noite -> violeta -> magenta, ciano nos picos
    deep = np.array([0.012, 0.010, 0.045])
    violet = np.array([0.32, 0.10, 0.62])
    magenta = np.array([0.85, 0.20, 0.62])
    cyan = np.array([0.35, 0.85, 1.0])
    h = np.clip((hue - 0.3) / 0.4, 0, 1)[..., None]
    mid = violet * (1 - h) + magenta * h
    g = gas[..., None]
    col = deep + mid * np.clip(g * 1.6, 0, 1)
    hot = np.clip((g - 0.55) / 0.45, 0, 1) ** 2
    col = col * (1 - hot) + (col + cyan * 0.55) * hot
    # brilho difuso fraquinho (estrelas de fundo nao resolvidas)
    col += deep * 2.0 * fbm(32, 3)[..., None]
    return np.clip(col, 0, 1)


def stars():
    img = np.zeros((SIZE, SIZE))
    pad = 24
    yy, xx = np.mgrid[-pad:pad + 1, -pad:pad + 1].astype(np.float64)

    def splat(cx, cy, sigma, amp, spikes):
        ix, iy = int(np.floor(cx)), int(np.floor(cy))
        dx = xx - (cx - ix)
        dy = yy - (cy - iy)
        d2 = dx * dx + dy * dy
        s = amp * np.exp(-d2 / (2 * sigma * sigma))
        s += amp * 0.18 * np.exp(-np.sqrt(d2) / (sigma * 3.5))          # halo
        if spikes:
            s += amp * 0.35 * (np.exp(-np.abs(dy) / 0.6) * np.exp(-np.abs(dx) / (sigma * 7))
                               + np.exp(-np.abs(dx) / 0.6) * np.exp(-np.abs(dy) / (sigma * 7)))
        rows = (np.arange(iy - pad, iy + pad + 1)) % SIZE
        cols = (np.arange(ix - pad, ix + pad + 1)) % SIZE
        img[np.ix_(rows, cols)] += s                                      # wrap = tileavel

    # distribuicao de brilho tipo lei de potencia: muitas fracas, poucas fortes
    for _ in range(2600):
        splat(rng.random() * SIZE, rng.random() * SIZE, 0.7 + rng.random() * 0.25, 0.25 + 0.5 * rng.random() ** 3, False)
    for _ in range(320):
        splat(rng.random() * SIZE, rng.random() * SIZE, 0.95 + rng.random() * 0.5, 0.7 + 0.3 * rng.random(), False)
    for _ in range(26):
        splat(rng.random() * SIZE, rng.random() * SIZE, 1.4 + rng.random() * 0.8, 1.0, True)
    # aglomerados: estrelas fracas extra onde a nebulosa tem gas (via ruido)
    cluster = fbm(4, 4)
    for _ in range(1800):
        x, y = rng.random() * SIZE, rng.random() * SIZE
        if cluster[int(y), int(x)] > 0.55:
            splat(x, y, 0.7, 0.2 + 0.3 * rng.random(), False)
    return np.clip(img, 0, 1)


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else "."
    os.makedirs(out, exist_ok=True)
    neb = nebula()
    Image.fromarray(np.round(neb * 255).astype(np.uint8), "RGB").save(os.path.join(out, "galaxy_nebula.png"))
    st = stars()
    g = np.round(st * 255).astype(np.uint8)
    Image.fromarray(np.dstack([g, g, g]), "RGB").save(os.path.join(out, "galaxy_stars.png"))
    print("wrote", out)


if __name__ == "__main__":
    main()
