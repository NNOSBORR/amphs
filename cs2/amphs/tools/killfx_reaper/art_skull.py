"""Flaming skull sprites: the laughing skull sheet (jaw cackle), the burning-eyes overlay, the
animated flame crown wrapped around the skull, and the flat fire ring for the ground burst.

The skull sheet is rendered UNTINTED (real bone colour). The overlays share the skull's
framing so a child particle that copies the skull particle's position/radius/roll lines up
with it exactly: eyes at the same scale, crown at CROWN_SCALE x the skull radius."""
import math

import numpy as np

import pfx
from art import Canvas, seg, fill, blur, curve_field, tile_fbm

SS = pfx.SS
smoothstep = pfx.smoothstep

JAW = [0.0, 0.45, 0.95, 0.55, 1.0, 0.40, 0.85, 0.15]     # cackle: ha-HA-ha-HA-ha
EYES = ((0.392, 0.505), (0.608, 0.505))
CROWN_SCALE = 1.7


def skull_parts(x, y, jaw):
    """Signed distance fields (inside < 0) of the skull pieces for a jaw opening 0..1."""
    o = 0.10 * jaw
    cranium = (np.hypot((x - 0.5) / 0.255, (y - 0.40) / 0.25) - 1.0) * 0.25
    cheeks = (np.hypot((x - 0.5) / 0.232, (y - 0.555) / 0.125) - 1.0) * 0.12
    mx = np.maximum(np.abs(x - 0.5) - 0.14, np.abs(y - 0.665) - 0.065)
    maxilla = np.hypot(np.maximum(np.abs(x - 0.5) - 0.12, 0), np.maximum(np.abs(y - 0.665) - 0.045, 0)) - 0.025
    maxilla = np.minimum(maxilla, mx)
    upper = np.minimum(np.minimum(cranium, cheeks), maxilla)
    # mandible: chin bar + two rami up to the hinge under the cheekbones
    bar_y = 0.80 + o
    bar = np.hypot(np.maximum(np.abs(x - 0.5) - 0.105, 0), np.maximum(np.abs(y - bar_y) - 0.03, 0)) - 0.032
    chin = (np.hypot((x - 0.5) / 0.10, (y - bar_y - 0.02) / 0.06) - 1.0) * 0.05
    ramus_l, _ = seg(x, y, 0.295, 0.60, 0.355, bar_y - 0.01)
    ramus_r, _ = seg(x, y, 0.705, 0.60, 0.645, bar_y - 0.01)
    mandible = np.minimum(np.minimum(bar, chin), np.minimum(ramus_l, ramus_r) - 0.03)
    return upper, mandible, o


def draw_skull_frame(path, jaw, size=128, seed=81):
    cv = Canvas(size)
    x, y, n = cv.x, cv.y, cv.n
    noise = pfx.fbm(n, seed, base=6, octaves=4)
    upper, mandible, o = skull_parts(x, y, jaw)
    up_a = fill(upper, 0.003)
    md_a = fill(mandible, 0.003)

    # mouth cavity between the teeth rows (dark), only when the jaw drops
    mouth = np.maximum(np.abs(x - 0.5) - 0.115, np.maximum(0.725 - y, y - (0.765 + o)))
    mouth_a = fill(mouth, 0.003) * smoothstep(0.05, 0.25, jaw)

    bone = np.array([0.95, 0.91, 0.82], np.float32)
    # ambient occlusion from the silhouette + a top-down key light
    sil = np.maximum(up_a, md_a)
    ao = blur(sil, 3.0 * SS)
    lightv = 0.80 + 0.30 * smoothstep(0.62, 0.22, y) - 0.10 * smoothstep(0.55, 0.9, y)
    shade = np.clip(lightv * (0.55 + 0.45 * ao) * (0.90 + 0.10 * noise), 0, 1.1)
    # temple hollows
    for tx in (0.27, 0.73):
        shade = shade * (1 - 0.25 * np.exp(-(((x - tx) / 0.05) ** 2 + ((y - 0.52) / 0.07) ** 2)))
    col = bone[None, None, :] * shade[..., None]
    outline = np.clip((sil - blur(sil, 0.7 * SS)) * 3.0, 0, 1)
    col = col * (1 - 0.55 * outline[..., None])

    cv.over((0.0, 0.0, 0.0), mouth_a)
    cv.over(col, md_a)
    cv.over(col, up_a)

    # teeth: upper row on the maxilla, lower row on the mandible, dark gaps between
    for row_top, row_bot in ((0.690, 0.745), (0.745 + o, 0.792 + o)):
        in_row = (y > row_top) & (y < row_bot) & (np.abs(x - 0.5) < 0.118)
        gaps = np.abs(((x - 0.5) / 0.034 + 0.5) % 1.0 - 0.5) * 0.034
        gap = smoothstep(0.0035, 0.0015, gaps) * in_row
        rows = in_row.astype(np.float32)
        cv.over((0.98, 0.95, 0.86), rows * 0.85)
        cv.over((0.10, 0.07, 0.05), gap)
        # dark line where the rows meet / tooth tips
        line = np.exp(-((y - row_bot) / 0.004) ** 2) * (np.abs(x - 0.5) < 0.12)
        cv.over((0.12, 0.08, 0.06), line * 0.8)

    # eye sockets: deep black, slightly tilted, flat brow on top
    for (ex, ey), s in zip(EYES, (1, -1)):
        dx, dy = x - ex, y - ey
        ca, sa = math.cos(math.radians(10 * s)), math.sin(math.radians(10 * s))
        rx, ry = dx * ca - dy * sa, dx * sa + dy * ca
        sock = np.hypot(rx / 0.082, ry / np.where(ry < 0, 0.060, 0.075)) - 1.0
        cv.over((0.0, 0.0, 0.0), fill(sock * 0.07, 0.003))
        cv.over((0.25, 0.20, 0.16), np.exp(-((sock * 0.07 - 0.006) / 0.006) ** 2) * 0.5 * up_a)
    # nasal cavity: inverted heart
    nd = np.maximum(np.abs(x - 0.5) * 1.35 - (y - 0.565) * 0.62, y - 0.648)
    notch = np.hypot(x - 0.5, y - 0.655) - 0.012
    cv.over((0.0, 0.0, 0.0), fill(np.maximum(nd, -notch), 0.003))
    # a crack running down the cranium
    crack = curve_field(x, y, [(0.58, 0.16), (0.61, 0.23), (0.595, 0.28), (0.63, 0.33)], [0.004, 0.003, 0.0025, 0.001])
    cv.over((0.25, 0.18, 0.12), fill(crack, 0.002) * 0.9)
    cv.save(path)


def skull_frames(directory):
    names = []
    for i, j in enumerate(JAW):
        name = f'skull_laugh_f{i}.png'
        draw_skull_frame(directory / name, j)
        names.append(name)
    return names


def draw_skull_eyes(path, size=128):
    """Additive overlay at the skull framing: two burning pupils with a flame tongue each."""
    cv = Canvas(size)
    x, y = cv.x, cv.y
    a = np.zeros_like(x)
    for ex, ey in EYES:
        r = np.hypot(x - ex, (y - ey) * 1.2)
        core = np.exp(-(r / 0.020) ** 2)
        glow = np.exp(-(r / 0.06) ** 2) * 0.55
        # flame licking up out of the socket
        fy = np.clip((ey - y) / 0.14, 0, 1)
        tongue = np.exp(-((x - ex - 0.012 * np.sin(fy * 6)) / (0.024 * (1 - fy) + 0.002)) ** 2) * (y < ey) * (1 - fy) ** 1.3
        a = np.maximum(a, np.clip(core + glow + 0.65 * tongue, 0, 1))
    cv.over((1.0, 1.0, 1.0), a)
    cv.save(path)


CROWN_FRAMES = 12


def _crown_frame(i, size, seed=91):
    n = size * SS
    cv = Canvas(size)
    x, y = cv.x, cv.y
    # skull silhouette in crown space
    sx, sy = 0.5 + (x - 0.5) * CROWN_SCALE, 0.5 + (y - 0.5) * CROWN_SCALE
    upper, mandible, _ = skull_parts(sx, sy, 0.3)
    d = np.minimum(upper, mandible) / CROWN_SCALE
    sil = fill(d, 0.004)
    # flame source = a band along the outline, strongest on the cranium, smeared upward
    band = np.exp(-(np.clip(d, -1, None) / 0.018) ** 2) * (d > -0.01)
    band = band * (0.35 + 0.65 * smoothstep(0.75, 0.35, sy))
    col = np.zeros_like(band)
    run = np.zeros(n, np.float32)
    for row in range(n - 1, -1, -1):
        run = np.maximum(band[row], run * 0.9945)
        col[row] = run
    t = i / CROWN_FRAMES
    # tall tongues: noise stretched vertically, scrolled up exactly one tile per loop
    nz1 = tile_fbm(n, seed, base=8, octaves=3, scroll=t, ystretch=2)
    nz2 = tile_fbm(n, seed + 7, base=16, octaves=2, scroll=2 * t, ystretch=2)
    nz = 0.65 * nz1 + 0.35 * nz2
    above = np.clip((0.5 - y) * 2.0, 0, 1)
    nzc = smoothstep(0.30, 0.78, nz)
    inten = col * (0.15 + 1.35 * nzc) - 0.28 - 0.55 * above * (1 - nzc)
    flame = smoothstep(0.0, 0.22, inten)
    # keep the face readable: no flame over the bone except a thin lick on the cranium top
    inner = fill(d + 0.012, 0.006)
    flame = flame * (1 - inner * (1 - 0.35 * smoothstep(0.30, 0.20, sy)))
    a = np.clip(flame * smoothstep(0.0, 0.16, y), 0, 1)
    cv.over(0.45 + 0.55 * smoothstep(0.15, 0.6, inten), a)
    return cv


def crown_frames(directory, size=128):
    names = []
    for i in range(CROWN_FRAMES):
        name = f'skull_crown_f{i:02}.png'
        _crown_frame(i, size).save(directory / name)
        names.append(name)
    return names


def draw_fire_ring(path, size=128, seed=95):
    """Flat ring of flame-lick noise (lies on the ground, additive)."""
    cv = Canvas(size)
    x, y, n = cv.x, cv.y, cv.n
    nz = pfx.fbm(n, seed, base=6, octaves=4)
    r = np.hypot(x - 0.5, y - 0.5) * 2.0
    ang = np.arctan2(y - 0.5, x - 0.5)
    lick = 0.5 + 0.5 * np.sin(ang * 13 + nz * 6)
    ring = np.exp(-((r - 0.78) / (0.07 + 0.08 * lick)) ** 2) * (0.6 + 0.4 * nz)
    inner = np.exp(-((r - 0.70) / 0.2) ** 2) * 0.25 * nz
    cv.over((1.0, 1.0, 1.0), np.clip(ring + inner, 0, 1) * smoothstep(1.0, 0.9, r))
    cv.save(path)


def all_singles(directory):
    draw_skull_eyes(directory / 'skull_eyes.png')
    draw_fire_ring(directory / 'skull_ring.png')
