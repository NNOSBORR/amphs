"""Tileable fBm value noise for the dissolve chams.

alpha = rank-equalized noise (uniform histogram), so an alpha-test reference
of t burns away exactly ~t of the surface -> dissolve progress is linear.
rgb   = lifted copy of the same noise (0.45..1.0) so the body keeps the
        chams colour with a mottled "charred" texture instead of going black.
"""
import sys
import numpy as np
from PIL import Image

SIZE = 256
SEED = 20261001
rng = np.random.default_rng(SEED)


def smooth(t):
    return t * t * t * (t * (t * 6 - 15) + 10)


def periodic_value_noise(size, cells):
    grid = rng.random((cells, cells)).astype(np.float64)
    y, x = np.mgrid[0:size, 0:size].astype(np.float64)
    fx = x / size * cells
    fy = y / size * cells
    x0 = np.floor(fx).astype(int) % cells
    y0 = np.floor(fy).astype(int) % cells
    x1 = (x0 + 1) % cells
    y1 = (y0 + 1) % cells
    tx = smooth(fx - np.floor(fx))
    ty = smooth(fy - np.floor(fy))
    a = grid[y0, x0]
    b = grid[y0, x1]
    c = grid[y1, x0]
    d = grid[y1, x1]
    return (a * (1 - tx) + b * tx) * (1 - ty) + (c * (1 - tx) + d * tx) * ty


def fbm(size):
    total = np.zeros((size, size))
    amp = 1.0
    cells = 4
    norm = 0.0
    for _ in range(5):
        total += amp * periodic_value_noise(size, cells)
        norm += amp
        amp *= 0.5
        cells *= 2
    return total / norm


noise = fbm(SIZE)
# rank-equalize -> uniform [0,1]
flat = noise.ravel()
order = flat.argsort()
ranks = np.empty_like(order)
ranks[order] = np.arange(flat.size)
eq = (ranks / (flat.size - 1)).reshape(noise.shape)

alpha = np.round(eq * 255).astype(np.uint8)
gray = np.round((0.45 + 0.55 * eq) * 255).astype(np.uint8)
img = np.dstack([gray, gray, gray, alpha])
out = sys.argv[1]
Image.fromarray(img, "RGBA").save(out)
print("wrote", out, "alpha min/max", alpha.min(), alpha.max())
