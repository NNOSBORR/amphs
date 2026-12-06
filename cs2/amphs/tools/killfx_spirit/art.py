"""Procedural textures for the `spirit` kill effects (soul harvest, swarm).

Everything is drawn near-white so the TINT op (CP1) colors it; brightness structure lives in alpha
(additive blending: rgb * alpha is what reaches the screen).
"""
import math

import numpy as np
from PIL import Image

import pfx
from pfx import SS, grid, smoothstep, fbm, save


def smin(a, b, k):
    h = np.clip(0.5 + 0.5 * (b - a) / k, 0.0, 1.0)
    return b * (1 - h) + a * h - k * h * (1 - h)


def stretched_noise(n, seed, squash=3):
    """fbm stretched along y (vertical streaks), tileable enough for scrolling with np.roll."""
    noise = fbm(n, seed, base=3, octaves=5)
    img = Image.fromarray((noise * 255).astype(np.uint8))
    img = img.resize((n // squash, n)).resize((n, n), Image.BICUBIC)
    return np.asarray(img, np.float32) / 255.0


# ----------------------------------------------------------------------------- soul (harvest)
SOUL_FRAMES = 8


def soul_alpha(x, y, phase, streak):
    """Small wisp-ghost: round glowing head, wavy flame tail that sways with `phase` (radians)."""
    hx, hy, hr = 0.5, 0.33, 0.135
    head = np.hypot(x - hx, (y - hy) * 1.04) - hr
    t = np.clip((y - 0.36) / 0.60, 0.0, 1.0)
    center = 0.5 + 0.075 * np.sin(t * 6.0 - phase) * t ** 1.15
    half = 0.118 * (1.0 - smoothstep(0.0, 1.0, t)) ** 1.05 + 0.004
    tail = np.abs(x - center) - half
    tail = np.maximum(tail, 0.34 - y)
    tail = np.maximum(tail, y - 0.965)
    d = smin(head, tail, 0.06)

    fill = smoothstep(0.02, -0.035, d)
    rim = np.exp(-((d + 0.008) / 0.022) ** 2) * smoothstep(0.035, -0.01, d)
    core = np.exp(-((x - hx) ** 2 + ((y - hy - 0.02) * 0.85) ** 2) / (2 * 0.06 ** 2))
    aura = np.exp(-np.maximum(d, 0.0) / 0.05) * 0.22
    a = 0.40 * fill + 0.42 * rim + 0.85 * core + aura * (1 - fill)
    # tail dissolves into streaks towards the tip
    k = smoothstep(0.45, 0.98, y)
    a *= 1.0 - k * (1.0 - smoothstep(0.30, 0.70, streak))
    a *= 0.84 + 0.16 * streak
    # faint hollow eyes (read only up close, when the soul is flying at the killer)
    for ex in (0.452, 0.548):
        e = np.hypot(x - ex, (y - 0.325) * 0.78)
        a *= 1.0 - 0.42 * smoothstep(0.03, 0.012, e)
    return np.clip(a, 0, 1)


def draw_soul_frames(directory, size=128):
    x, y = grid(size)
    n = size * SS
    streak = stretched_noise(n, 31)
    names = []
    for i in range(SOUL_FRAMES):
        ph = math.tau * i / SOUL_FRAMES
        s = np.roll(streak, int(-i * n / SOUL_FRAMES), axis=0)  # streaks crawl down the tail, loops
        name = f'spirit_soul_f{i:02}.png'
        save(directory / name, (1.0, 1.0, 1.0), soul_alpha(x, y, ph, s), size)
        names.append(name)
    return names


# ----------------------------------------------------------------------------- shared bits
def draw_mote(path, size=64):
    x, y = grid(size)
    dx, dy = x - 0.5, y - 0.5
    r = np.hypot(dx, dy)
    core = np.exp(-(r / 0.055) ** 2)
    glow = np.exp(-(r / 0.2) ** 2) * 0.32
    rays = (np.exp(-(dx / 0.011) ** 2) * np.exp(-np.abs(dy) / 0.17) +
            np.exp(-(dy / 0.011) ** 2) * np.exp(-np.abs(dx) / 0.17)) * 0.7
    a = np.clip(core + glow + rays, 0, 1) * smoothstep(0.5, 0.4, r)
    save(path, (1.0, 1.0, 1.0), a, size)


def draw_wisp(path, size=64):
    x, y = grid(size)
    n = fbm(size * SS, 47, base=3, octaves=4)
    r = np.hypot(x - 0.5, y - 0.5) * 2.0
    shape = smoothstep(1.0, 0.12, r + (n - 0.5) * 0.95)
    a = shape * (0.3 + 0.7 * smoothstep(0.25, 0.8, n)) * 0.85
    save(path, (1.0, 1.0, 1.0), a, size)


def draw_streak(path, size=64):
    """Trail texture: U across the width, V along the length. Symmetric along V on purpose (the
    renderer's radius taper decides which end is the head)."""
    x, y = grid(size)
    n = size * SS
    streak = stretched_noise(n, 59, squash=6)
    dx = x - 0.5
    across = np.exp(-(dx / 0.08) ** 2) + 0.38 * np.exp(-(dx / 0.2) ** 2)
    along = smoothstep(0.0, 0.18, y) * smoothstep(1.0, 0.7, y)
    a = across * along * (0.7 + 0.3 * streak)
    save(path, (1.0, 1.0, 1.0), np.clip(a, 0, 1), size)


def draw_flash(path, size=128):
    x, y = grid(size)
    dx, dy = x - 0.5, y - 0.5
    r = np.hypot(dx, dy)
    ang = np.arctan2(dy, dx)
    core = np.exp(-(r / 0.07) ** 2)
    glow = np.exp(-(r / 0.22) ** 2) * 0.45
    ring = np.exp(-((r - 0.34) / 0.028) ** 2) * 0.75 + np.exp(-((r - 0.34) / 0.09) ** 2) * 0.2
    rays = (0.5 + 0.5 * np.cos(ang * 6)) ** 12 * np.exp(-r / 0.16) * 0.55
    a = np.clip(core + glow + ring + rays, 0, 1) * smoothstep(0.5, 0.44, r)
    save(path, (1.0, 1.0, 1.0), a, size)


# ----------------------------------------------------------------------------- butterfly (swarm)
FLY_FRAMES = 8


def ellipse_d(x, y, cx, cy, rx, ry, deg):
    c, s = math.cos(math.radians(deg)), math.sin(math.radians(deg))
    px, py = x - cx, y - cy
    u = (px * c + py * s) / rx
    v = (-px * s + py * c) / ry
    return (np.hypot(u, v) - 1.0) * min(rx, ry)


def butterfly(x, y, f):
    """Top view, body vertical. f = apparent wing span factor (1 open flat .. ~0.1 wings up)."""
    side = np.abs(x - 0.5)
    u = side / f                                # foreshortened wing coordinate
    yy = y
    fore = ellipse_d(u, yy, 0.205, 0.375, 0.215, 0.128, -32)
    fore = smin(fore, ellipse_d(u, yy, 0.07, 0.45, 0.075, 0.06, 0), 0.04)
    hind = ellipse_d(u, yy, 0.15, 0.585, 0.145, 0.125, 28)
    hind = smin(hind, ellipse_d(u, yy, 0.1, 0.70, 0.05, 0.07, 10), 0.05)   # little tail lobe
    wing = np.minimum(fore, hind) * max(f, 0.3)   # back to (roughly) texture units
    wing = np.where(side < 0.012, 1.0, wing)     # gap at the body
    fill = smoothstep(0.012, -0.012, wing)
    rim = np.exp(-((wing + 0.01) / 0.012) ** 2) * smoothstep(0.02, -0.005, wing)
    # veins radiating from the wing root
    ang = np.arctan2(yy - 0.47, u + 0.02)
    veins = (0.5 + 0.5 * np.cos(ang * 15.0)) ** 18 * smoothstep(0.03, 0.12, u)
    # iridescent body-side glow, cooler/dimmer to the edge, white spots near the fore tip
    radial = np.hypot(u * 0.9, (yy - 0.47) * 1.1)
    inner = 0.55 + 0.45 * smoothstep(0.42, 0.05, radial)
    spots = np.zeros_like(x)
    for sx, sy, sr in ((0.30, 0.25, 0.022), (0.35, 0.31, 0.018), (0.25, 0.62, 0.02)):
        spots = np.maximum(spots, smoothstep(sr, sr * 0.4, np.hypot(u - sx, yy - sy)))
    shade = 0.62 + 0.38 * f                      # wings seen edge-on look darker -> shimmer
    a_wing = fill * (0.62 * inner * (1 - 0.45 * veins) + 0.3 * spots) * shade + 0.9 * rim * shade
    aura = np.exp(-np.maximum(wing, 0) / 0.035) * 0.22 * (1 - fill)
    # body + head + antennae
    bx = x - 0.5
    body = smoothstep(0.004, -0.006, ellipse_d(x, y, 0.5, 0.5, 0.02, 0.15, 0))
    head = smoothstep(0.004, -0.004, np.hypot(bx, y - 0.335) - 0.025)
    ant = np.zeros_like(x)
    for sgn in (-1, 1):
        t = np.clip((0.33 - y) / 0.14, 0, 1)
        cx = 0.5 + sgn * (0.012 + 0.06 * t ** 1.4)
        line = np.exp(-((x - cx) / 0.006) ** 2) * (y < 0.335) * (y > 0.19)
        knob = smoothstep(0.012, 0.004, np.hypot(x - (0.5 + sgn * 0.072), y - 0.192))
        ant = np.maximum(ant, np.maximum(line * 0.8, knob))
    a = np.clip(np.maximum(a_wing + aura, np.maximum(body * 0.95, np.maximum(head, ant))), 0, 1)
    return a


def draw_butterfly_frames(directory, size=128):
    x, y = grid(size)
    names = []
    for i in range(FLY_FRAMES):
        f = 0.11 + 0.89 * (0.5 + 0.5 * math.cos(math.tau * i / FLY_FRAMES))
        name = f'swarm_fly_f{i:02}.png'
        save(directory / name, (1.0, 1.0, 1.0), butterfly(x, y, f), size)
        names.append(name)
    return names
