"""Procedural sprites for the reaper kill effects (imported by generate.py).

Every texture is painted here with numpy at pfx.SS x the output size and box-filtered down by
pfx.save. Coordinates are x, y in [0, 1] with y growing DOWN (image space).

Colour convention for the sprites rendered with TINT (see generate.py): rgb is a brightness
mask (the colour comes from CP1), so dark cloak = low rgb, glowing edge/eyes = rgb near 1.
The skull is rendered untinted, so its rgb is the real bone colour.
"""
import math

import numpy as np
from PIL import Image, ImageFilter

import pfx

SS = pfx.SS
smoothstep = pfx.smoothstep


# ------------------------------------------------------------------ painting helpers
class Canvas:
    """Straight-alpha RGBA canvas at SS resolution with a porter-duff 'over' painter."""

    def __init__(self, size):
        self.size = size
        self.n = size * SS
        self.x, self.y = pfx.grid(size)
        self.rgb = np.zeros((self.n, self.n, 3), np.float32)
        self.a = np.zeros((self.n, self.n), np.float32)

    def over(self, color, cov):
        cov = np.clip(cov, 0.0, 1.0)
        if isinstance(color, (tuple, list)):
            color = np.array(color, np.float32)
        col = np.broadcast_to(color, self.rgb.shape) if np.ndim(color) == 1 else (
            color[..., None] * np.ones(3, np.float32) if np.ndim(color) == 2 else color)
        out_a = cov + self.a * (1.0 - cov)
        w_src = cov / np.maximum(out_a, 1e-6)
        self.rgb = col * w_src[..., None] + self.rgb * (1.0 - w_src[..., None])
        self.a = out_a

    def add_light(self, amount, cov=None):
        """Brighten rgb where the canvas is already opaque (glow painted inside a dark area)."""
        amount = np.clip(amount, 0, None)
        self.rgb = np.clip(self.rgb + amount[..., None] * np.ones(3, np.float32), 0, 1)
        if cov is not None:
            self.a = np.maximum(self.a, np.clip(cov, 0, 1))

    def save(self, path):
        pfx.save(path, self.rgb, self.a, self.size)


def seg(x, y, ax, ay, bx, by):
    """Distance to segment AB and the projection parameter t in [0, 1]."""
    dx, dy = bx - ax, by - ay
    t = np.clip(((x - ax) * dx + (y - ay) * dy) / max(dx * dx + dy * dy, 1e-9), 0.0, 1.0)
    return np.hypot(x - ax - t * dx, y - ay - t * dy), t


def fill(d, aa):
    """Coverage of a signed distance field (inside < 0) with antialias width aa."""
    return smoothstep(aa, -aa, d)


def blur(arr, radius_px):
    img = Image.fromarray(np.clip(arr * 255, 0, 255).astype(np.uint8), 'L')
    return np.asarray(img.filter(ImageFilter.GaussianBlur(radius_px)), np.float32) / 255.0


def curve_field(x, y, pts, widths):
    """Union of capsules along a polyline with per-vertex half widths -> signed distance."""
    d = np.full(x.shape, 9.0, np.float32)
    for i in range(len(pts) - 1):
        (ax, ay), (bx, by) = pts[i], pts[i + 1]
        dist, t = seg(x, y, ax, ay, bx, by)
        w = widths[i] + (widths[i + 1] - widths[i]) * t
        d = np.minimum(d, dist - w)
    return d


def tile_noise(n, cells, seed, scroll=0.0, ystretch=1):
    """Tileable value noise (bicubic-ish via repeated smooth interpolation). scroll in tiles (y)."""
    rng = np.random.default_rng(seed)
    g = rng.random((cells, cells)).astype(np.float32)
    c = (np.arange(n) + 0.5) / n * cells
    yy = (c[:, None] / ystretch + scroll * cells) % cells
    xx = np.broadcast_to(c[None, :], (n, n))
    yy = np.broadcast_to(yy, (n, n))
    x0, y0 = np.floor(xx).astype(int), np.floor(yy).astype(int)
    fx, fy = xx - x0, yy - y0
    fx, fy = fx * fx * (3 - 2 * fx), fy * fy * (3 - 2 * fy)
    x1, y1 = (x0 + 1) % cells, (y0 + 1) % cells
    x0, y0 = x0 % cells, y0 % cells
    top = g[y0, x0] * (1 - fx) + g[y0, x1] * fx
    bot = g[y1, x0] * (1 - fx) + g[y1, x1] * fx
    return top * (1 - fy) + bot * fy


def tile_fbm(n, seed, base=4, octaves=4, scroll=0.0, ystretch=1):
    out = np.zeros((n, n), np.float32)
    amp, total = 1.0, 0.0
    for o in range(octaves):
        out += amp * tile_noise(n, base << o, seed + 31 * o, scroll, ystretch)
        total += amp
        amp *= 0.5
    return out / total
