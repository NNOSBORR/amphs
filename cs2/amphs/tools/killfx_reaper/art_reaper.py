"""Reaper effect sprites: the hooded reaper swing sheet, the slash crescent, the soul being
dragged down, the shadow tendrils, the ground pool / cracks, smoke and motes.

Sprites rendered with TINT keep rgb as a brightness mask: the cloak is near-black (stays dark
under any colour), eyes / blade edge / smear are ~1 (they take the CP1 colour)."""
import math

import numpy as np
from PIL import Image

import pfx
from art import Canvas, seg, fill, blur, curve_field, tile_fbm

SS = pfx.SS
smoothstep = pfx.smoothstep

# Grip of the scythe (both hands) and the swing poses. phi = shaft angle in degrees, math
# convention (0 = right, 90 = up on screen); the blade sits at the far end of the shaft and
# sticks out on the clockwise side, so the clockwise swing leads with the cutting edge.
# name, phi, smear_from (None = no motion smear), cloak sway phase, display time (s at duration 1), grip
REAPER_POSES = [
    ('r0', 100.0, None, 0.0, 0.36, (0.47, 0.47)),    # raised: blade arcs over the hood
    ('r1', 103.0, None, 0.6, 0.30, (0.47, 0.47)),    # raised, cloak sway
    ('w0', 118.0, None, 1.0, 0.10, (0.47, 0.48)),    # wind-up
    ('s0', 70.0, 118.0, 1.3, 0.04, (0.49, 0.50)),    # swing (smeared)
    ('s1', 8.0, 70.0, 1.5, 0.04, (0.50, 0.51)),
    ('s2', -46.0, 8.0, 1.7, 0.05, (0.50, 0.51)),
    ('b0', -56.0, -24.0, 1.9, 0.30, (0.50, 0.50)),   # follow-through, blade down at the body
    ('b1', -53.0, None, 2.6, 0.70, (0.50, 0.50)),
    ('b2', -51.0, None, 3.3, 0.81, (0.50, 0.50)),
]
REAPER_LIFE = sum(p[4] for p in REAPER_POSES)                   # 2.70 s
SWING_AT = sum(p[4] for p in REAPER_POSES[:3]) + 0.04           # ~0.80 s: blade crosses the body
SHAFT_UP, SHAFT_DOWN = 0.40, 0.30
BLADE_LEN, BLADE_CURL = 0.27, 0.11


def _scythe_axes(phi):
    r = math.radians(phi)
    u = (math.cos(r), -math.sin(r))                                   # toward the blade end
    w = (math.cos(r - math.pi / 2), -math.sin(r - math.pi / 2))       # clockwise side
    return u, w


def _blade(phi, grip, steps=32):
    """Blade centerline, half widths and the cutting-edge line (inner, handle side)."""
    u, w = _scythe_axes(phi)
    tx, ty = grip[0] + u[0] * SHAFT_UP, grip[1] + u[1] * SHAFT_UP
    pts, widths = [], []
    for i in range(steps + 1):
        t = i / steps
        along, back = BLADE_LEN * t, BLADE_CURL * t ** 1.9
        pts.append((tx + w[0] * along - u[0] * (back - 0.012), ty + w[1] * along - u[1] * (back - 0.012)))
        widths.append(0.027 * (1 - t) ** 0.7 + 0.003)
    edge = []
    for i in range(steps + 1):
        a, b = pts[max(i - 1, 0)], pts[min(i + 1, steps)]
        dx, dy = b[0] - a[0], b[1] - a[1]
        ln = math.hypot(dx, dy) or 1.0
        nx, ny = -dy / ln, dx / ln
        if nx * -u[0] + ny * -u[1] < 0:          # the normal that points at the handle side
            nx, ny = -nx, -ny
        edge.append((pts[i][0] + nx * widths[i] * 0.8, pts[i][1] + ny * widths[i] * 0.8))
    return (tx, ty), pts, widths, edge


def _rim(mask, px, gain):
    return np.clip((mask - blur(mask, px * SS)) * gain, 0, 1)


def _toplit_rim(mask):
    """Rim light from above/behind: strong on top-facing edges, faint on the sides, none below."""
    soft = blur(mask, 2.5 * SS)
    gy = np.gradient(soft, axis=0)            # >0 where the shape continues downward = top edge
    gx = np.abs(np.gradient(soft, axis=1))
    edge = np.clip((mask - soft) * 2.4, 0, 1)
    k = np.clip(gy * mask.shape[0] * 0.25, 0, 1) + 0.35 * np.clip(gx * mask.shape[0] * 0.25, 0, 1)
    return np.clip(edge * (0.25 + 0.75 * np.clip(k, 0, 1)), 0, 1)


def _streaks(n, seed, base=4, squash=6):
    noise = pfx.fbm(n, seed, base=base, octaves=5)
    st = np.asarray(Image.fromarray((noise * 255).astype(np.uint8)).resize((max(n // squash, 4), n))
                    .resize((n, n), Image.BICUBIC), np.float32) / 255.0
    return noise, st


def draw_reaper_frame(path, pose, size=256, seed=7):
    _, phi, smear_from, sway, _, GRIP = pose
    cv = Canvas(size)
    x, y, n = cv.x, cv.y, cv.n
    noise, streak = _streaks(n, seed)
    u, w = _scythe_axes(phi)

    # 1 ---- motion smear: thin crescent swept by the blade (behind the figure) ----
    if smear_from is not None:
        a0, a1 = sorted((phi, smear_from))
        ang = np.degrees(np.arctan2(-(y - GRIP[1]), x - GRIP[0]))
        ang = (ang - a0 + 180.0) % 360.0 - 180.0 + a0
        f = np.clip((ang - a0) / max(a1 - a0, 1e-3), 0, 1)
        lead = f if phi > smear_from else 1 - f
        inside = smoothstep(a0 - 2, a0 + 4, ang) * smoothstep(a1 + 2, a1 - 4, ang)
        r = np.hypot(x - GRIP[0], y - GRIP[1])
        band = smoothstep(0.33, 0.42, r) * smoothstep(0.54, 0.47, r)
        cv.over((0.85, 0.85, 0.85), inside * band * lead ** 2.2 * (0.7 + 0.3 * streak) * 0.7)
        cv.over((1.0, 1.0, 1.0), np.exp(-((r - 0.475) / 0.012) ** 2) * inside * lead ** 3.5)

    # 2 ---- robe + hood: near-black, folds, thin rim light ----
    lean = 0.03 * math.sin(sway)
    cx = 0.5 + lean * np.clip((y - 0.40) / 0.6, 0, 1) ** 1.5
    top = 0.37
    t = np.clip((y - top) / (0.96 - top), 0, 1)
    half = 0.125 + 0.125 * t ** 0.9 + 0.01 * np.sin(y * 29 + sway * 2) + 0.035 * (streak - 0.4) * t ** 2
    robe = np.maximum(np.abs(x - cx) - half, top - y)
    # ragged hem: pointed tatters of uneven length dissolving into smoke
    phase = (x - cx) * 15.0 + streak * 2.2 + sway * 0.4
    tri = np.abs((phase % 2.0) - 1.0)
    jag = 0.06 + 0.035 * np.sin(np.floor(phase / 2.0) * 2.7 + 1.3)
    hem_y = 0.975 - jag * tri - 0.03 * (noise - 0.5)
    robe = np.maximum(robe, y - hem_y)
    robe_a = fill(robe, 0.004) * (1 - smoothstep(0.80, 1.0, y) * (1 - smoothstep(0.30, 0.62, streak)) * 0.85)
    mantle = (np.hypot((x - 0.5) / 0.175, (y - 0.405) / 0.075) - 1.0) * 0.07
    hood = (np.hypot((x - 0.5) / 0.105, (y - 0.275) / 0.12) - 1.0) * 0.1
    tip = curve_field(x, y, [(0.5, 0.235), (0.503, 0.175), (0.512, 0.128)], [0.085, 0.045, 0.004])
    body_a = np.maximum(robe_a, fill(np.minimum(np.minimum(hood, tip), mantle), 0.004))
    folds = 0.5 + 0.5 * np.sin((x - cx) * 44 + streak * 5.0)
    shade = 0.018 + 0.022 * folds * smoothstep(0.42, 0.9, y)
    brim = np.abs(np.hypot((x - 0.5) / 0.078, (y - 0.292) / 0.092) - 1.0)
    shade = shade + 0.07 * np.exp(-(brim / 0.12) ** 2) * smoothstep(0.36, 0.22, y)
    shade = shade + 0.16 * _toplit_rim(body_a) * (0.55 + 0.45 * streak)
    cv.over(shade, body_a)

    # 3 ---- scythe: shaft and blade in front of the robe ----
    bx0, by0 = GRIP[0] - u[0] * SHAFT_DOWN, GRIP[1] - u[1] * SHAFT_DOWN
    top_pt, bpts, bw, edge = _blade(phi, GRIP)
    shaft_d, st = seg(x, y, bx0, by0, top_pt[0], top_pt[1])
    shaft_a = fill(shaft_d - 0.0075, 0.003)
    cv.over(0.06 + 0.10 * _rim(shaft_a, 0.8, 2.0) + 0.03 * np.sin(st * 60), shaft_a)
    blade_d = curve_field(x, y, bpts, bw)
    blade_a = fill(blade_d, 0.003)
    cv.over(0.07 + 0.10 * smoothstep(-0.012, 0.0, blade_d) + 0.05 * streak, blade_a)
    edge_d = curve_field(x, y, edge, [0.0035] * len(edge))
    edge_glow = np.exp(-np.clip(edge_d, 0, None) / 0.010)
    cv.over((1.0, 1.0, 1.0), np.maximum(fill(edge_d, 0.0025), edge_glow * 0.35 * (1 - blade_a)))
    collar, _ = seg(x, y, top_pt[0] - u[0] * 0.035, top_pt[1] - u[1] * 0.035,
                    top_pt[0] + u[0] * 0.008, top_pt[1] + u[1] * 0.008)
    cv.over(0.14, fill(collar - 0.012, 0.003))

    # 4 ---- sleeves reaching to the grip (over the shaft) ----
    h1 = (GRIP[0] - u[0] * 0.055, GRIP[1] - u[1] * 0.055)
    h2 = (GRIP[0] + u[0] * 0.065, GRIP[1] + u[1] * 0.065)
    left, right = sorted([h1, h2], key=lambda p: p[0])
    sl = curve_field(x, y, [(0.385, 0.405), (0.355, 0.49), (left[0] - 0.012, left[1] + 0.012)], [0.04, 0.046, 0.05])
    sr = curve_field(x, y, [(0.615, 0.405), (0.645, 0.49), (right[0] + 0.012, right[1] + 0.012)], [0.04, 0.046, 0.05])
    for sd in (sl, sr):
        sa = fill(sd, 0.004)
        cv.over(0.025 + 0.09 * _toplit_rim(sa), sa)

    # 5 ---- bony hands ----
    for hx, hy in (h1, h2):
        palm = (np.hypot((x - hx) / 0.019, (y - hy) / 0.015) - 1.0) * 0.017
        cv.over(0.06, fill(palm, 0.003))
        for k in (-1.5, -0.5, 0.5, 1.5):
            fx, fy = hx + u[0] * 0.0085 * k + w[0] * 0.006, hy + u[1] * 0.0085 * k + w[1] * 0.006
            cv.over(0.20, fill(np.hypot(x - fx, y - fy) - 0.0036, 0.0025) * 0.85)

    # 6 ---- face: black void with two burning slanted eyes ----
    face_a = fill((np.hypot((x - 0.5) / 0.062, (y - 0.298) / 0.078) - 1.0) * 0.06, 0.004)
    cv.over((0.0, 0.0, 0.0), face_a)
    eyes = np.zeros_like(x)
    for ex, s in ((0.474, 1.0), (0.526, -1.0)):
        dx, dy = x - ex, y - 0.288
        ca, sa_ = math.cos(math.radians(22 * s)), math.sin(math.radians(22 * s))
        e = np.hypot((dx * ca - dy * sa_) / 0.015, (dx * sa_ + dy * ca) / 0.0062)
        eyes = np.maximum(eyes, smoothstep(1.0, 0.55, e) + 0.45 * np.exp(-(e / 2.2) ** 2))
    cv.add_light(np.clip(eyes, 0, 1) * face_a)
    cv.save(path)


def reaper_frames(directory):
    names = []
    for pose in REAPER_POSES:
        name = f'reaper_body_{pose[0]}.png'
        draw_reaper_frame(directory / name, pose)
        names.append(name)
    return names


def draw_reaper_eyes(path, size=128):
    """Additive overlay at the reaper sheet framing (head never moves between frames): two eye
    flares with a thin horizontal anamorphic streak."""
    cv = Canvas(size)
    x, y = cv.x, cv.y
    a = np.zeros_like(x)
    for ex in (0.474, 0.526):
        r = np.hypot(x - ex, (y - 0.288) * 1.6)
        a = a + np.exp(-(r / 0.010) ** 2) + 0.45 * np.exp(-(r / 0.030) ** 2)
    streak = np.exp(-((y - 0.288) / 0.0045) ** 2) * np.exp(-np.abs(x - 0.5) / 0.09) * 0.7
    halo = np.exp(-(np.hypot(x - 0.5, (y - 0.29) * 1.4) / 0.07) ** 2) * 0.2
    cv.over((1.0, 1.0, 1.0), np.clip(a + streak + halo, 0, 1))
    cv.save(path)


# ------------------------------------------------------------------ soul (dragged down)
SOUL_FRAMES = 6


def draw_soul_frame(path, i, size=128, seed=21):
    """Pale little ghost screaming with both arms raised (reaching up while it is pulled down)."""
    cv = Canvas(size)
    x, y, n = cv.x, cv.y, cv.n
    ph = math.tau * i / SOUL_FRAMES
    _, streak = _streaks(n, seed, base=3, squash=4)
    # body: head + tapering wavy tail
    head = np.hypot(x - 0.5, (y - 0.33) * 1.08) - 0.105
    tt = np.clip((y - 0.40) / 0.55, 0, 1)
    cx = 0.5 + 0.05 * np.sin(tt * 6.5 + ph) * tt ** 1.2
    half = np.where(y < 0.5, 0.085 + 0.06 * smoothstep(0.38, 0.5, y), 0.145 * (1 - smoothstep(0.5, 0.97, y)) ** 1.2 + 0.006)
    body = np.maximum(np.maximum(np.abs(x - cx) - half, 0.40 - y), y - 0.97)
    d = np.minimum(head, body)
    # arms raised, flailing
    for side in (-1, 1):
        sw = math.sin(ph + (0 if side < 0 else math.pi * 0.7))
        sx, sy = 0.5 + side * 0.085, 0.45
        ex, ey = 0.5 + side * 0.17, 0.30 + 0.02 * sw
        hx, hy = 0.5 + side * (0.25 + 0.025 * sw), 0.13 + 0.035 * sw
        arm = curve_field(x, y, [(sx, sy), (ex, ey), (hx, hy)], [0.034, 0.022, 0.016])
        fingers = min((np.hypot(x - (hx + side * 0.03 * k), y - (hy - 0.035 + 0.012 * abs(k))) - 0.009) for k in (-1, 0, 1)) \
            if False else np.minimum.reduce([np.hypot(x - (hx + side * 0.018 * k), y - (hy - 0.03 + 0.008 * abs(k))) - 0.010
                                             for k in (-1, 0, 1)])
        d = np.minimum(d, np.minimum(arm, fingers))
    fill_a = smoothstep(0.02, -0.025, d)
    rim = np.exp(-((d + 0.006) / 0.016) ** 2)
    core = np.exp(-((x - 0.5) ** 2 + ((y - 0.42) * 0.8) ** 2) / (2 * 0.09 ** 2))
    a = 0.40 * fill_a + 0.55 * rim * smoothstep(0.03, -0.01, d) + 0.35 * core * fill_a
    tail = smoothstep(0.62, 0.98, y)
    a *= 1.0 - tail * (1.0 - smoothstep(0.30, 0.70, streak))
    # screaming face: two tall hollow eyes and an open mouth
    for ex in (0.462, 0.538):
        e = np.hypot((x - ex) / 0.020, (y - 0.315) / 0.030)
        a *= 1.0 - 0.85 * smoothstep(1.0, 0.6, e)
    m = np.hypot((x - 0.5) / (0.020 + 0.004 * math.sin(ph * 2)), (y - 0.385) / 0.032)
    a *= 1.0 - 0.85 * smoothstep(1.0, 0.6, m)
    cv.over((1.0, 1.0, 1.0), np.clip(a, 0, 1))
    cv.save(path)


def soul_frames(directory):
    names = []
    for i in range(SOUL_FRAMES):
        name = f'reaper_soul_f{i}.png'
        draw_soul_frame(directory / name, i)
        names.append(name)
    return names


# ------------------------------------------------------------------ shadow tendrils
# Base at the sprite centre (bottom half is empty): a particle sitting on the ground grows the
# tendril out of the floor; shrinking its radius pulls it back in.
# name, reach (0..1 height), sway, curl (radians the tip rolls in), display time
TENDRIL_POSES = [
    ('t0', 0.55, 0.0, 0.0, 0.22),
    ('t1', 0.80, 0.8, 0.3, 0.18),
    ('t2', 1.00, 1.6, 0.9, 0.16),
    ('t3', 0.98, 2.2, 2.4, 0.14),     # tip snaps around the soul
    ('t4', 0.94, 2.6, 3.6, 0.20),
    ('t5', 0.90, 2.9, 4.2, 0.50),     # holds while it drags down
]
TENDRIL_LIFE = sum(p[4] for p in TENDRIL_POSES)


def _tendril_path(reach, sway, curl, mirror, steps=48):
    pts, widths = [], []
    px, py = 0.5, 0.53
    heading = math.radians(90)          # up
    seg_len = 0.47 * reach / steps
    for i in range(steps + 1):
        s = i / steps
        pts.append((px if not mirror else 1.0 - px, py))
        widths.append(0.080 * (1 - s) ** 0.8 + 0.005)
        bend = 0.9 * math.sin(s * 4.0 + sway) * 0.06
        tipcurl = curl * max(0.0, s - 0.55) ** 1.5 * 3.2 / steps * 6
        heading += bend - tipcurl
        px += math.cos(heading) * seg_len
        py -= math.sin(heading) * seg_len
    return pts, widths


def draw_tendril_frame(path, pose, mirror, size=128, seed=33):
    _, reach, sway, curl, _ = pose
    cv = Canvas(size)
    x, y, n = cv.x, cv.y, cv.n
    noise, streak = _streaks(n, seed, base=6, squash=3)
    pts, widths = _tendril_path(reach, sway, curl, mirror)
    d = curve_field(x, y, pts, widths)
    # smoky, slightly frayed edge
    d = d + (noise - 0.5) * 0.018
    a = fill(d, 0.006)
    haze = np.exp(-np.clip(d, 0, None) / 0.03) * 0.35 * (0.5 + 0.5 * streak)
    shade = 0.02 + 0.30 * _toplit_rim(a) + 0.10 * np.exp(-((d + 0.012) / 0.006) ** 2) * a
    cv.over(0.0, haze * smoothstep(0.56, 0.48, y))
    cv.over(shade, a * smoothstep(0.56, 0.50, y))
    cv.save(path)


def tendril_frames(directory, mirror=False):
    names = []
    for pose in TENDRIL_POSES:
        name = f'reaper_tendril{"_m" if mirror else ""}_{pose[0]}.png'
        draw_tendril_frame(directory / name, pose, mirror)
        names.append(name)
    return names


def tendril_frames_m(directory):
    return tendril_frames(directory, True)


# ------------------------------------------------------------------ slash crescent
SLASH_FROM, SLASH_TO = 88.0, -104.0      # degrees (math, y up) swept clockwise around the grip
SLASH_R = 0.445                         # arc radius in reaper-frame units (blade middle)


def draw_slash(path, size=256):
    """Crescent drawn in the REAPER sheet framing: it follows the blade's arc around the grip
    (up-right, around, down into the body) so a particle at the reaper's position/radius lines
    up with the swing. Thick and hot near the strike, thin and faded at the start."""
    cv = Canvas(size)
    x, y, n = cv.x, cv.y, cv.n
    _, streak = _streaks(n, 41, base=5, squash=2)
    gx, gy = 0.5, 0.51
    ang = np.degrees(np.arctan2(-(y - gy), x - gx))
    ang = np.where(ang < SLASH_TO - 40, ang + 360, ang)
    f = np.clip((SLASH_FROM - ang) / (SLASH_FROM - SLASH_TO), 0, 1)     # 0 start .. 1 strike end
    inside = smoothstep(SLASH_FROM + 2, SLASH_FROM - 10, ang) * smoothstep(SLASH_TO - 2, SLASH_TO + 6, ang)
    prof = np.clip(f ** 1.3 * 1.25, 0, 1) * smoothstep(1.0, 0.86, f)       # grows toward the strike, sharp tip
    r = np.hypot(x - gx, y - gy)
    dr = r - SLASH_R
    core = np.exp(-(dr / (0.003 + 0.008 * prof)) ** 2) * prof
    body = np.exp(-(np.clip(dr, None, 0) / (0.010 + 0.045 * prof)) ** 2) * (dr < 0.006) * prof
    trail = smoothstep(-0.13 * prof - 0.01, 0.0, dr) * (dr < 0) * prof * (0.35 + 0.65 * streak) * 0.4
    glow = np.exp(-(np.abs(dr) / 0.04) ** 1.5) * prof * 0.35
    a = np.clip((core + 0.75 * body + trail + glow) * inside, 0, 1)
    cv.over((1.0, 1.0, 1.0), a)
    cv.save(path)


# ------------------------------------------------------------------ ground: pool, cracks
def draw_pool(path, size=128):
    cv = Canvas(size)
    x, y, n = cv.x, cv.y, cv.n
    noise = pfx.fbm(n, 51, base=4, octaves=5)
    r = np.hypot(x - 0.5, y - 0.5) * 2.0
    a = smoothstep(1.0, 0.35, r + (noise - 0.5) * 0.55) * 0.95
    cv.over(0.0, a)
    cv.save(path)


def draw_cracks(path, size=256, seed=61):
    """Glowing jagged fissures radiating from the centre (the ground splitting open)."""
    cv = Canvas(size)
    x, y, n = cv.x, cv.y, cv.n
    rng = np.random.default_rng(seed)
    d = np.full(x.shape, 9.0, np.float32)

    def crack(px, py, ang, length, width, depth):
        nonlocal d
        pts, ws = [(px, py)], [width]
        steps = int(6 + length * 30)
        for i in range(steps):
            ang += rng.normal(0, 0.22)
            px += math.cos(ang) * length / steps
            py += math.sin(ang) * length / steps
            pts.append((px, py))
            ws.append(width * (1 - (i + 1) / steps) ** 0.8 + 0.0008)
            if depth < 1 and i > 2 and rng.random() < 0.07:
                crack(px, py, ang + rng.choice([-1, 1]) * rng.uniform(0.5, 1.1), length * 0.45, ws[-1] * 0.8, depth + 1)
        d = np.minimum(d, curve_field(x, y, pts, ws))

    k = 7
    for i in range(k):
        ang = math.tau * i / k + rng.uniform(-0.2, 0.2)
        crack(0.5 + math.cos(ang) * 0.04, 0.5 + math.sin(ang) * 0.04, ang, rng.uniform(0.30, 0.42), 0.010, 0)
    r = np.hypot(x - 0.5, y - 0.5)
    fade = smoothstep(0.49, 0.36, r)
    line = smoothstep(0.002, -0.002, d)
    glow = np.exp(-np.clip(d, 0, None) / 0.010) * 0.45
    center = np.exp(-(r / 0.07) ** 2) * 0.7
    cv.over((1.0, 1.0, 1.0), np.clip((line + glow) * fade + center, 0, 1))
    cv.save(path)


# ------------------------------------------------------------------ smoke puff, mote
def draw_smoke(path, size=128, seed=71):
    cv = Canvas(size)
    x, y, n = cv.x, cv.y, cv.n
    nz = pfx.fbm(n, seed, base=3, octaves=5)
    r = np.hypot(x - 0.5, y - 0.5) * 2.0
    shape = smoothstep(1.0, 0.25, r + (nz - 0.5) * 0.85)
    dens = shape * (0.30 + 0.70 * smoothstep(0.25, 0.75, nz))
    light = 0.55 + 0.45 * smoothstep(0.7, 0.2, y)          # lit from above
    cv.over(light * (0.8 + 0.2 * nz), np.clip(dens, 0, 1) * 0.9)
    cv.save(path)


def draw_mote(path, size=64):
    cv = Canvas(size)
    x, y = cv.x, cv.y
    dx, dy = x - 0.5, y - 0.5
    r = np.hypot(dx, dy)
    core = np.exp(-(r / 0.05) ** 2)
    glow = np.exp(-(r / 0.16) ** 2) * 0.45
    cross = (np.exp(-(dx / 0.010) ** 2) * np.exp(-np.abs(dy) / 0.12) +
             np.exp(-(dy / 0.010) ** 2) * np.exp(-np.abs(dx) / 0.12)) * 0.6
    cv.over((1.0, 1.0, 1.0), np.clip(core + glow + cross, 0, 1) * smoothstep(0.5, 0.4, r))
    cv.save(path)


def all_singles(directory):
    draw_slash(directory / 'reaper_slash.png')
    draw_pool(directory / 'reaper_pool.png')
    draw_cracks(directory / 'reaper_cracks.png')
    draw_smoke(directory / 'reaper_smoke.png')
    draw_mote(directory / 'reaper_mote.png')
