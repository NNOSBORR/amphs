"""Material blade glow (skin editor > material glow): per-knife UV-space data textures.

The knife is ONE material / draw call, but in every stock knife the blade is its own UV island,
so textures painted in UV space let a csgo_effects overlay pass light the blade only (and shape
the light: gradient to the tip, jagged rim, thin edge line...). skin_glow.cpp draws 1-3 extra
passes of the HUD knife with materials built from these textures.

csgo_effects (disassembled ps_5_0, 2026-10-05):
    rgb   = g_tColor.rgb * vertex_tint.rgb * g_flColorBoost
    alpha = g_tColor.a * g_flOpacityScale * vertex_tint.a * fresnel * fade
            * g_tMask1.r * g_tMask2.r * g_tMask3.r          (each mask: uv * scale + pan * time)
    fresnel = lerp(g_flFresnelMin, g_flFresnelMax, saturate(pow(N.V, exponent) * falloff))
    additive: dst += rgb * alpha   /  translucent: dst = lerp(dst, rgb, alpha)
So the masks only read .r and they MULTIPLY: one per-knife pattern + generic animated textures.

Per knife (512x512 I8, linear) - <knife> = file name of DEFS:
    amphs_glow_<knife>_cov     blade coverage (decided PER TEXEL by its 3D position: fixed knives =
                               where the whole mesh is thin in the blade plane; folding knives =
                               skinned to the 'blade' bone; shadow daggers = weapon_r/l, x > 0.3)
    amphs_glow_<knife>_grad    coverage * ramp base -> tip (geodesic along the blade, so the
                               karambit/talon hooks follow the curve)
    amphs_glow_<knife>_base    coverage * (1 - ramp)  (dual tone)
    amphs_glow_<knife>_edge    soft band along the blade outline (fades out at the guard)
    amphs_glow_<knife>_thin    thin bright line on the outline (white core)
    amphs_glow_<knife>_rim     jagged band (width driven by a procedural UV noise)
    amphs_glow_<knife>_scan    tileable stripe ALONG the blade direction in UV; the material pans
                               it (scan_pan of the pack) -> band moves base -> tip
Shared (256x256 tileable): amphs_glow_noise (fbm), amphs_glow_arcs (ridged lines),
amphs_glow_frost (voronoi cracks), amphs_glow_stripe (generic scan for guns).

The DLL does not embed those textures: it embeds compact fields (assets/skin_glow/glow_pack.bin,
~0.5 MB) and rebuilds them at runtime (project/core/features/changer/skin_glow_gen.hpp, verified
against finalize() here by tests/skin_glow_gen_test.cpp).

Usage: tools/skinfx/build_glow.ps1 -GlbDir <skinned glb export (see blade_points.py)>
    python blade_glow.py --templates <addon content dir>      random-noise template textures
    python blade_glow.py <glb dir> <compiled template dir>    pack + headers + review sheets
    python blade_glow.py <glb dir> - karambit,push            review sheets of some knives only
Writes assets/skin_glow/glow_pack.bin, project/core/features/changer/skin_glow_pack.hpp and
skin_glow_presets.hpp (PRESETS below), review images in content/materials/chams/glow/review.
"""
import json, math, sys
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw
from scipy import ndimage
from scipy.sparse import coo_matrix
from scipy.sparse.csgraph import dijkstra
from vmdl_rig import Rig, dump
from blade_points import DEFS
from blade_masks import mesh

# max front-back thickness of the blade (model units); default 0.36
THICK_GLOW = {'kukri': 0.75, 'tactical': 0.45}
# blade starts above this z (model units) where the handle is as thin as the blade (skeleton)
ZMIN_GLOW = {'skeleton': 2.25}
# UV islands lying >= ISLAND_BLADE in the thin region are blade islands: they join the blade WHOLE
# (the thickness test misses the thick base of the karambit hook and the default_ct ricasso);
# skeleton: its blade island also holds the finger ring (not blade)
ISLAND_BLADE = 0.6
ISLAND_SKIP = {'skeleton'}

ROOT = Path(__file__).resolve().parent
OUT = ROOT / 'content/materials/chams/glow'
REVIEW = OUT / 'review'
SIZE = 512          # final texture size
SS = 2              # supersampling of the UV raster
RES2D = 0.025       # blade-plane grid (model units)


# ---------------------------------------------------------------- rasterizer
def raster(tris2, attrs, w, h, depth=None):
    """Fill triangles (n,3,2 in pixel units) into a w x h grid, interpolating attrs (n,3,k).
    depth (n,3): keep the nearest (smallest) fragment. Returns (attr image h,w,k, mask, tri id)."""
    n, _, k = attrs.shape
    img = np.zeros((h, w, k), np.float32)
    zbuf = np.full((h, w), np.inf, np.float32)
    tid = np.full((h, w), -1, np.int32)
    for i in range(n):
        p = tris2[i]
        x0 = max(int(np.floor(p[:, 0].min())), 0); x1 = min(int(np.ceil(p[:, 0].max())), w - 1)
        y0 = max(int(np.floor(p[:, 1].min())), 0); y1 = min(int(np.ceil(p[:, 1].max())), h - 1)
        if x1 < x0 or y1 < y0:
            continue
        xs, ys = np.meshgrid(np.arange(x0, x1 + 1) + 0.5, np.arange(y0, y1 + 1) + 0.5)
        (ax, ay), (bx, by), (cx, cy) = p
        den = (by - cy) * (ax - cx) + (cx - bx) * (ay - cy)
        if abs(den) < 1e-12:
            continue
        l0 = ((by - cy) * (xs - cx) + (cx - bx) * (ys - cy)) / den
        l1 = ((cy - ay) * (xs - cx) + (ax - cx) * (ys - cy)) / den
        l2 = 1 - l0 - l1
        inside = (l0 >= -1e-4) & (l1 >= -1e-4) & (l2 >= -1e-4)
        if not inside.any():
            continue
        z = (l0 * depth[i, 0] + l1 * depth[i, 1] + l2 * depth[i, 2]) if depth is not None else np.zeros_like(l0)
        sub = zbuf[y0:y1 + 1, x0:x1 + 1]
        win = inside & (z < sub)
        sub[win] = z[win]
        val = l0[..., None] * attrs[i, 0] + l1[..., None] * attrs[i, 1] + l2[..., None] * attrs[i, 2]
        img[y0:y1 + 1, x0:x1 + 1][win] = val[win]
        tid[y0:y1 + 1, x0:x1 + 1][win] = i
    return img, tid >= 0, tid


# ---------------------------------------------------------------- noise (tileable value noise)
def value_noise(shape, cells, rng, tile=True):
    """bicubic-ish (smoothstep) value noise with `cells` lattice cells per axis, tileable."""
    h, w = shape
    g = rng.random((cells, cells))
    y = np.arange(h) / h * cells; x = np.arange(w) / w * cells
    yi = np.floor(y).astype(int); xi = np.floor(x).astype(int)
    fy = (y - yi)[:, None]; fx = (x - xi)[None, :]
    fy = fy * fy * (3 - 2 * fy); fx = fx * fx * (3 - 2 * fx)
    y0 = yi % cells; y1 = (yi + 1) % cells; x0 = xi % cells; x1 = (xi + 1) % cells
    a = g[y0][:, x0]; b = g[y0][:, x1]; c = g[y1][:, x0]; d = g[y1][:, x1]
    return (a * (1 - fx) + b * fx) * (1 - fy) + (c * (1 - fx) + d * fx) * fy


def fbm(shape, base, octaves, rng):
    out = np.zeros(shape); amp = 1.0; tot = 0.0
    for o in range(octaves):
        out += amp * value_noise(shape, base * 2 ** o, rng); tot += amp; amp *= 0.5
    return out / tot


def voronoi_edges(size, cells, rng):
    """tileable distance to the nearest voronoi border (crack lines), 0 on the border."""
    pts = (np.stack(np.meshgrid(np.arange(cells), np.arange(cells)), -1).reshape(-1, 2) + rng.random((cells * cells, 2))) / cells
    pts = np.concatenate([pts + [dx, dy] for dx in (-1, 0, 1) for dy in (-1, 0, 1)])
    yy, xx = np.mgrid[0:size, 0:size] / size
    q = np.stack([xx.ravel(), yy.ravel()], 1)
    from scipy.spatial import cKDTree
    d, _ = cKDTree(pts).query(q, k=2)
    return ((d[:, 1] - d[:, 0]) * cells).reshape(size, size)


def shared_textures():
    rng = np.random.default_rng(7)
    n = 256
    noise = fbm((n, n), 4, 4, rng)
    noise = np.clip((noise - noise.min()) / np.ptp(noise), 0, 1)
    noise = np.clip((noise - 0.25) / 0.6, 0, 1) ** 1.3                      # contrasty clouds, some black
    ridge = 1 - np.abs(2 * fbm((n, n), 3, 4, rng) - 1)                       # 1 on the ridge lines
    arcs = np.clip((ridge - 0.78) / 0.22, 0, 1) ** 2.2
    arcs = np.maximum(arcs, 0.08)
    frost = voronoi_edges(n, 7, rng)
    frost = np.clip(1 - frost / 0.16, 0, 1) ** 1.6
    frost = np.maximum(frost, 0.12 + 0.25 * fbm((n, n), 8, 3, rng))
    return {'noise': noise, 'arcs': arcs, 'frost': frost}


# ---------------------------------------------------------------- blade selection
def uv_islands(uvs):
    """triangle -> UV island label (triangles sharing a UV vertex are connected)."""
    keys = np.round(uvs.reshape(-1, 2) * 8192).astype(np.int64)
    k = keys[:, 0] * 100000 + keys[:, 1]
    _, inv = np.unique(k, return_inverse=True)
    vert_of = inv.reshape(-1, 3)
    n = len(uvs); m = inv.max() + 1
    rows = np.repeat(np.arange(n), 3); cols = n + vert_of.ravel()
    g = coo_matrix((np.ones(len(rows)), (rows, cols)), shape=(n + m, n + m))
    from scipy.sparse.csgraph import connected_components
    _, lab = connected_components(g, directed=False)
    return lab[:n]


def tri_area(t):
    return np.linalg.norm(np.cross(t[:, 1] - t[:, 0], t[:, 2] - t[:, 0]), axis=1) / 2


def select_blade(name, tris, uvs, bones, rig):
    """per-triangle heuristic of blade_masks.py, then a vote per UV island: an island mostly
    blade becomes all blade (fills the holes of the thickness test), mostly not -> dropped."""
    sel = blade_triangles(name, tris, bones, rig)
    if name == 'push' or (bones == 'blade').any():
        return sel  # skinning is exact there
    lab = uv_islands(uvs)
    area = tri_area(tris)
    out = sel.copy()
    for isl in np.unique(lab):
        m = lab == isl
        frac = area[m & sel].sum() / max(area[m].sum(), 1e-9)
        if frac >= 0.6:
            out[m] = True
        elif frac <= 0.25:
            out[m] = False
    return out


# ---------------------------------------------------------------- blade frame / fields
def plane_grid(loc):
    """grid over the blade plane (local x/z) covering the given local points."""
    p2 = loc.reshape(-1, 3)[:, [0, 2]]
    lo = p2.min(0) - 0.3
    w, h = np.ceil((p2.max(0) + 0.3 - lo) / RES2D).astype(int)
    return lo, w, h


def silhouette(loc_tris, lo, w, h):
    pix = (loc_tris[:, :, [0, 2]] - lo) / RES2D
    _, m, _ = raster(pix, np.zeros((len(pix), 3, 1), np.float32), w, h)
    return m


def thin_region(name, loc_tris, uvs=None):
    """blade of a fixed knife in the blade plane: where the WHOLE mesh is thin (front-back depth
    < THICK), biggest such blob on the blade side. Per pixel, so huge blade triangles (bayonet,
    css, ursus) are no problem; the guard/handle are thick and fall out."""
    f = plane_fields(name, loc_tris, uvs)
    return f['lo'], f['region'], f['thick']


def plane_fields(name, loc_tris, uvs=None):
    """thin_region with everything it measured: lo (grid origin, x/z), region (blade), sil (whole
    mesh silhouette), thick and mid (front/back middle = blade height y) per pixel. blade_points.py
    traces the particle outline on this same region, so particles and glow cover the same blade.
    With uvs: region_thin = the thickness test alone; region also holds the silhouette of the blade
    UV islands (blade_islands: bool per island label of `island`)."""
    lo, w, h = plane_grid(loc_tris)
    pix = (loc_tris[:, :, [0, 2]] - lo) / RES2D
    y = loc_tris[:, :, 1:2].astype(np.float32)
    front, m, tid_front = raster(pix, y, w, h, depth=loc_tris[:, :, 1])
    back, _, tid_back = raster(pix, y, w, h, depth=-loc_tris[:, :, 1])
    thick = np.where(m, back[..., 0] - front[..., 0], 9)
    mid = np.where(m, 0.5 * (back[..., 0] + front[..., 0]), 0)
    yy0 = np.arange(h)[:, None]
    thin = m & (thick < THICK_GLOW.get(name, 0.36)) & ((lo[1] + (yy0 + 0.5) * RES2D) > ZMIN_GLOW.get(name, -99))
    thin = ndimage.binary_opening(thin, iterations=2)
    lab, cnt = ndimage.label(thin)
    yy, xx = np.mgrid[0:h, 0:w]
    cz = lo[1] + (yy + 0.5) * RES2D
    best, keep = 0, None
    for k in range(1, cnt + 1):
        comp = lab == k
        area = comp.sum()
        if cz[comp].mean() < 1.5:
            continue  # handle side (fixed knives: grip at the origin, blade along +z)
        if area > best:
            best, keep = area, comp
    region = ndimage.binary_fill_holes(ndimage.binary_closing(keep, iterations=2)) & m if keep is not None else thin
    out = dict(lo=lo, region=region, region_thin=region, sil=m, thick=thick, mid=mid)
    if uvs is not None:
        island = uv_islands(uvs)
        blade_isl = np.zeros(island.max() + 1, bool)
        if name not in ISLAND_SKIP:
            # area fraction of each island inside the thin region (area-weighted samples, fixed seed)
            rng = np.random.default_rng(7)
            area = tri_area(loc_tris)
            n = 200000
            k = rng.choice(len(loc_tris), n, p=area / area.sum()); r1 = np.sqrt(rng.random(n)); r2 = rng.random(n)
            p = (1 - r1)[:, None] * loc_tris[k, 0] + (r1 * (1 - r2))[:, None] * loc_tris[k, 1] + (r1 * r2)[:, None] * loc_tris[k, 2]
            q = np.floor((p[:, [0, 2]] - lo) / RES2D).astype(int)
            q[:, 0] = np.clip(q[:, 0], 0, w - 1); q[:, 1] = np.clip(q[:, 1], 0, h - 1)
            inr = region[q[:, 1], q[:, 0]]
            cnt_all = np.bincount(island[k], minlength=len(blade_isl))
            cnt_in = np.bincount(island[k], weights=inr, minlength=len(blade_isl))
            blade_isl = (cnt_all >= 300) & (cnt_in >= ISLAND_BLADE * np.maximum(cnt_all, 1))
        if blade_isl.any():
            # only where a blade island is the VISIBLE surface (front or back): the karambit tang
            # runs on inside the handle, hidden under the scales
            sel = np.append(blade_isl[island], False)  # tid -1 (no triangle) -> False
            isl_sil = sel[tid_front] | sel[tid_back]
            out['region'] = ndimage.binary_fill_holes(ndimage.binary_closing(region | isl_sil, iterations=2)) & m
        out['island'] = island; out['blade_islands'] = blade_isl
    return out


class Blade:
    """one blade: a frame (model -> blade plane), 2D fields t (geodesic ramp), e (distance to
    outline, units), fade (0 near the guard) and jag (blade-space noise)."""

    def __init__(self, mask, lo, to_local, pivot_local, cov_mask=None, blade_islands=None):
        self.to_local = to_local
        # per texel coverage test (inside()) uses the thin region only: the blade UV islands
        # (blade_islands, per island label) are added by island in knife_fields, so a handle texel
        # that projects onto the thick hook base never lights up
        self.cov_mask = cov_mask
        self.blade_islands = blade_islands
        self.lo = lo
        h, w = mask.shape
        m = mask
        lab, cnt = ndimage.label(m)
        if cnt > 1:
            sizes = ndimage.sum(m, lab, range(1, cnt + 1))
            m = np.isin(lab, 1 + np.flatnonzero(sizes > 0.05 * sizes.max()))
        self.mask = m
        self.e = ndimage.distance_transform_edt(np.pad(m, 1))[1:-1, 1:-1] * RES2D
        yy, xx = np.mgrid[0:h, 0:w]
        cx = self.lo[0] + (xx + 0.5) * RES2D; cy = self.lo[1] + (yy + 0.5) * RES2D
        dpiv = np.hypot(cx - pivot_local[0], cy - pivot_local[2])
        dmin = dpiv[m].min()
        seeds = m & (dpiv <= dmin + 0.35)
        self.geo = geodesic(m, seeds) * RES2D
        self.length = self.geo[m].max()
        self.t = np.where(m, self.geo / max(self.length, 1e-6), 0)
        # outline glow fades out on the guard side (that outline is the blade/guard junction)
        self.fade = np.clip((self.geo - 0.15) / 0.55, 0, 1)
        rng = np.random.default_rng(3)
        # blade-space noise at ~2.5 features per unit, continuous across both blade faces
        cells = max(int(max(w, h) * RES2D * 2.5), 4)
        jag = fbm((max(w, h), max(w, h)), cells, 3, rng)[:h, :w]
        self.jag = (jag - jag.min()) / max(np.ptp(jag), 1e-6)

    def inside(self, pts_model, grow=1):
        loc = self.to_local(pts_model)
        q = np.floor((loc[:, [0, 2]] - self.lo) / RES2D).astype(int)
        base = self.mask if self.cov_mask is None else self.cov_mask
        m = ndimage.binary_dilation(base, iterations=grow) if grow else base
        h, w = m.shape
        ok = (q[:, 0] >= 0) & (q[:, 0] < w) & (q[:, 1] >= 0) & (q[:, 1] < h)
        out = np.zeros(len(q), bool)
        out[ok] = m[q[ok, 1], q[ok, 0]]
        return out

    def sample(self, pts_model):
        loc = self.to_local(pts_model)
        q = (loc[:, [0, 2]] - self.lo) / RES2D - 0.5
        coords = [q[:, 1], q[:, 0]]
        f = lambda a: ndimage.map_coordinates(a.astype(np.float32), coords, order=1, mode='nearest')
        return f(self.t), f(self.e), f(self.fade), f(self.jag)


def geodesic(mask, seeds):
    """shortest path length (pixels, 8-connected) inside mask from the seed pixels."""
    h, w = mask.shape
    idx = -np.ones((h, w), np.int64); idx[mask] = np.arange(mask.sum())
    ys, xs = np.nonzero(mask)
    rows, cols, wts = [], [], []
    for dy, dx, c in ((0, 1, 1.0), (1, 0, 1.0), (1, 1, math.sqrt(2)), (1, -1, math.sqrt(2))):
        y2 = ys + dy; x2 = xs + dx
        ok = (y2 >= 0) & (y2 < h) & (x2 >= 0) & (x2 < w)
        ok[ok] &= mask[y2[ok], x2[ok]]
        rows.append(idx[ys[ok], xs[ok]]); cols.append(idx[y2[ok], x2[ok]]); wts.append(np.full(ok.sum(), c))
    n = int(mask.sum())
    g = coo_matrix((np.concatenate(wts), (np.concatenate(rows), np.concatenate(cols))), shape=(n, n)).tocsr()
    d = dijkstra(g, directed=False, indices=idx[seeds], min_only=True)
    out = np.zeros((h, w)); out[mask] = np.where(np.isfinite(d), d, 0)
    return out


def blades_of(name, tris, bones, rig, uvs=None):
    """list of (Blade, triangle mask, per_texel) - push has one per dagger bone. per_texel: the
    blade is decided per UV texel by its 3D position (fixed knives); otherwise by the triangles."""
    ident = lambda p: p
    if name == 'push':
        out = []
        for me in ('weapon_r', 'weapon_l'):
            r, t = rig.world(rig.names.index(me))
            f = (lambda r, t: lambda p: (p - t) @ r)(r, t)
            m = bones == me
            loc = f(tris[m].reshape(-1, 3)).reshape(-1, 3, 3)
            keep = loc[:, :, 0].mean(1) > 0.3                      # dagger along +x, guard at x~0
            m[np.flatnonzero(m)[~keep]] = False
            loc = loc[keep]
            lo, w, h = plane_grid(loc)
            out.append((Blade(ndimage.binary_closing(silhouette(loc, lo, w, h), iterations=2), lo, f, np.zeros(3)), m, False))
        return out
    if 'blade' in rig.names and (bones == 'blade').any():
        m = bones == 'blade'
        _, pivot = rig.world(rig.names.index('blade'))
        loc = tris[m]
        lo, w, h = plane_grid(loc)
        sil = ndimage.binary_fill_holes(ndimage.binary_closing(silhouette(loc, lo, w, h), iterations=2))
        return [(Blade(sil, lo, ident, pivot), m, False)]
    f = plane_fields(name, tris, uvs)
    bl = Blade(f['region'], f['lo'], ident, np.zeros(3), cov_mask=f['region_thin'], blade_islands=f.get('blade_islands'))
    return [(bl, np.ones(len(tris), bool), True)]


# ---------------------------------------------------------------- per knife textures
def dilate_values(val, mask, iters):
    """extend values outside the mask by nearest neighbour (bilinear/mips never pull zeros in)."""
    if not mask.any():
        return val
    _, (iy, ix) = ndimage.distance_transform_edt(~mask, return_indices=True)
    out = val[iy, ix]
    grown = ndimage.binary_dilation(mask, iterations=iters)
    return np.where(grown, out, 0)


def knife_fields(name, root):
    tris, uvs, bones = mesh(root / f'knife_{name}/weapon_knife_{name}.glb')
    rig = Rig(dump(f'weapons/models/knife/knife_{name}/weapon_knife_{name}.vmdl_c'))
    S = SIZE * SS
    T = np.zeros((S, S)); E = np.full((S, S), 9.0); F = np.zeros((S, S)); J = np.zeros((S, S)); C = np.zeros((S, S), bool)
    blades = blades_of(name, tris, bones, rig, uvs)
    island = uv_islands(uvs)
    I = np.full((S, S), -1, np.int64)
    sel = np.zeros(len(tris), bool)
    for bl, m, per_texel in blades:
        idx = np.flatnonzero(m)
        img, cov, tid = raster(uvs[m] * S, tris[m].astype(np.float32), S, S)
        pts = img[cov].astype(float)
        if per_texel:
            ok = bl.inside(pts)
            if bl.blade_islands is not None:
                ok |= bl.blade_islands[island[idx[tid[cov]]]]
            cov[cov] = ok
            pts = pts[ok]
        t, e, f, j = bl.sample(pts)
        T[cov] = t; E[cov] = e; F[cov] = f; J[cov] = j; C |= cov
        I[cov] = island[idx[tid[cov]]]
        sel[idx[np.unique(tid[cov])]] = True
    # linear fit t ~ a*u + b*v + c per UV island (texture coordinates, v down) for the scan
    # stripe: the two faces of a blade are often separate islands, sometimes mirrored
    fits = []
    for isl in np.unique(I[I >= 0]):
        yy, xx = np.nonzero(I == isl)
        if len(xx) < 200:
            continue
        t = T[yy, xx]
        A = np.stack([(xx + 0.5) / S, (yy + 0.5) / S, np.ones(len(xx))], 1)
        coef, *_ = np.linalg.lstsq(A, t, rcond=None)
        pred = A @ coef
        r2 = 1 - np.sum((t - pred) ** 2) / max(np.sum((t - t.mean()) ** 2), 1e-9)
        fits.append((coef, r2, len(xx)))
    return dict(tris=tris, uvs=uvs, sel=sel, T=T, E=E, F=F, J=J, C=C, fits=fits, blades=blades)




# ---------------------------------------------------------------- compact data (embedded)
# The DLL does NOT embed the final textures (7 x 22 x ~50 KB): it embeds these compact fields and
# rebuilds the 512x512 textures at runtime (skin_glow_gen.hpp mirrors finalize() below exactly).
#   cov  512x512 u8  coverage (anti-aliased, grown ~1.5 texel)
#   t    128x128 u8  ramp base -> tip (0..1)           smooth fields, dilated past the blade so
#   e    256x256 u8  distance to the outline / 0.6 u   bilinear upsampling never pulls zeros in
# The rim jag is a procedural UV-space noise (hash_noise), so it costs no data.
LOW = 256      # e
LOW_T = 128    # t (a smooth ramp)
E_RANGE = 0.6


def down_to(a, n):
    f = a.shape[0] // n
    return a.reshape(n, f, n, f).mean(axis=(1, 3))


def q8(a):
    return np.clip(np.floor(a * 255 + 0.5), 0, 255).astype(np.uint8)


def compact(d):
    C = d['C']
    T = dilate_values(d['T'], C, 16); E = dilate_values(d['E'], C, 16)
    cov = down_to(C.astype(float), SIZE)
    cov = np.clip(ndimage.grey_dilation(cov, size=3) * 0.65 + cov * 0.35, 0, 1)
    cov = np.maximum(cov, down_to(ndimage.binary_dilation(C, iterations=2).astype(float), SIZE))
    length = float(np.mean([b[0].length for b in d['blades']]))
    return dict(cov=q8(cov), t=q8(down_to(T, LOW_T)), e=q8(np.clip(down_to(E, LOW) / E_RANGE, 0, 1)), length=length)


def upsample(a8, factor):
    """n -> n*factor bilinear, texel centres, clamped edges (same as skin_glow_gen.hpp)."""
    f32 = np.float32
    a = a8.astype(f32) / f32(255.0)
    n = a.shape[0]
    src = (np.arange(factor * n, dtype=f32) + f32(0.5)) / f32(factor) - f32(0.5)
    fl = np.floor(src)
    i0 = np.clip(fl.astype(int), 0, n - 1); i1 = np.clip(fl.astype(int) + 1, 0, n - 1)
    w = (src - fl).astype(f32)
    rows = a[i0] * (1 - w)[:, None] + a[i1] * w[:, None]
    return rows[:, i0] * (1 - w)[None, :] + rows[:, i1] * w[None, :]


def hash_noise(size, cells, seed):
    """tileable value noise from an integer hash (same recipe in skin_glow_gen.hpp)."""
    f32 = np.float32
    x = (np.arange(size, dtype=f32) + f32(0.5)) * f32(cells) / f32(size)
    xi = np.floor(x).astype(np.int64); fx = (x - np.floor(x)).astype(f32)
    fx = fx * fx * (f32(3) - f32(2) * fx)

    def h(ix, iy):
        ix = (ix % cells).astype(np.uint32); iy = (iy % cells).astype(np.uint32)
        v = (ix * np.uint32(0x8DA6B343)) ^ (iy * np.uint32(0xD8163841)) ^ np.uint32((seed * 0xCB1AB31F) & 0xFFFFFFFF)
        v = v ^ (v >> np.uint32(13)); v = v * np.uint32(0x85EBCA6B); v = v ^ (v >> np.uint32(16))
        return (v & np.uint32(0xFFFF)).astype(f32) / f32(65535)

    X0, Y0 = np.meshgrid(xi, xi)
    a = h(X0, Y0); b = h(X0 + 1, Y0); c = h(X0, Y0 + 1); d = h(X0 + 1, Y0 + 1)
    FX, FY = np.meshgrid(fx, fx)
    return (a * (1 - FX) + b * FX) * (1 - FY) + (c * (1 - FX) + d * FX) * FY


def jag_noise(size):
    f32 = np.float32
    n = hash_noise(size, 24, 1) * f32(0.5) + hash_noise(size, 48, 2) * f32(0.3) + hash_noise(size, 96, 3) * f32(0.2)
    return np.clip((n - f32(0.25)) / f32(0.5), 0, 1)


def finalize(c, scan_n):
    """compact fields -> the 7 per-knife textures (float32 0..1). Keep in sync with skin_glow_gen.hpp."""
    f32 = np.float32
    cov = c['cov'].astype(f32) / f32(255)
    t = upsample(c['t'], SIZE // LOW_T); e = upsample(c['e'], SIZE // LOW) * f32(E_RANGE); j = jag_noise(SIZE)
    L = f32(c['length'])
    f = np.clip((t * L - f32(0.15)) / f32(0.55), 0, 1)
    out = {'cov': cov}
    out['grad'] = cov * (f32(0.06) + f32(0.94) * np.power(np.clip(t, 0, 1), f32(1.6)))
    out['base'] = cov * np.power(np.clip(1 - t, 0, 1), f32(1.3))
    out['edge'] = cov * np.exp(-e / f32(0.10)) * (f32(0.25) + f32(0.75) * f)
    out['thin'] = cov * np.exp(-np.power(e / f32(0.035), f32(1.5))) * f
    w = f32(0.05) + f32(0.20) * np.power(j, f32(1.5))
    rim = np.maximum(np.power(np.clip(1 - e / w, 0, 1), f32(0.6)), np.exp(-e / f32(0.03)))
    out['rim'] = cov * rim * (f32(0.2) + f32(0.8) * f)
    out['scan'] = stripe(scan_n, SIZE)
    return out


def stripe(n, size):
    f32 = np.float32
    yy, xx = (np.mgrid[0:size, 0:size].astype(f32) + f32(0.5)) / f32(size)
    ph = f32(n[0]) * xx + f32(n[1]) * yy
    ph = ph - np.floor(ph)
    band = np.power(np.clip(1 - np.abs(ph - f32(0.5)) / f32(0.09), 0, 1), f32(1.5))
    tail = np.where(ph < 0.5, np.clip((ph - f32(0.18)) / f32(0.32), 0, 1) * f32(0.35), 0).astype(f32)
    return np.maximum(band, tail)


def scan_dir(fits):
    """integer wave vector n of the scan stripe along the blade (UV), angle error, UV direction
    base -> tip. Islands mirrored against each other cancel out (shadow daggers) -> then the
    biggest island decides (the other face sweeps backwards)."""
    g = sum(np.array(c[:2]) * cnt * max(r2, 0) for c, r2, cnt in fits)
    big = max(fits, key=lambda f: f[2] * max(f[1], 0))
    if np.linalg.norm(g) < 0.5 * np.linalg.norm(big[0][:2]) * big[2] * max(big[1], 0):
        g = np.array(big[0][:2])
    else:
        g = g / sum(cnt * max(r2, 0) for _, r2, cnt in fits)
    length = 1.0 / max(np.linalg.norm(g), 1e-6)       # blade length in uv along that direction
    dirn = g / max(np.linalg.norm(g), 1e-6)
    want = 1.0 / (1.35 * length)                      # one band per ~1.35 blade lengths
    best = None
    for nu in range(-4, 5):
        for nv in range(-4, 5):
            if nu == 0 and nv == 0:
                continue
            n = np.array([nu, nv], float)
            ang = math.degrees(math.acos(np.clip(n @ dirn / np.linalg.norm(n), -1, 1)))
            if ang > 60:
                continue
            score = ang / 10 + abs(math.log(np.linalg.norm(n) / max(want, 0.3)))
            if best is None or score < best[0]:
                best = (score, n, ang)
    return best[1].astype(int), best[2], dirn


def scan_pan(n):
    """phase grows along +n; a band at phase 0.5 sits where n.uv = 0.5 - n.pan*time, so to move it
    along +dir (base -> tip, n.dir > 0) the pan points against n: one period per 1.6 s."""
    n = np.asarray(n, float)
    return -n / (n @ n) / 1.6


# ---------------------------------------------------------------- presets (generated into C++)
# Order = index saved in the config ("ms"): append only.
# pass: blend 'add' (dst += rgb*a) or 'mix' (dst = lerp(dst, rgb, a)); masks m = (texture, uv scale,
# pan) with pan None | (u, v) | 'scan' | 'flow' (along the blade, base -> tip, per knife);
# boost = g_flColorBoost at full alpha (brightness 2.3); fres = (min, max, exponent, falloff);
# color c1 | c2 | core (c1 -> white) | white | black | pale; alpha -1 = brightness, else fixed;
# anim none | pulse | rainbow.
def P(blend, m1, boost, color='c1', m2=None, m3=None, opacity=1.0, fres=None, alpha=-1.0):
    return dict(blend=blend, m=[m1, m2 or ('white', 1.0, None), m3 or ('white', 1.0, None)],
                boost=boost, color=color, opacity=opacity, fres=fres, alpha=alpha)


def M(t, s=1.0, pan=None):
    return (t, s, pan)


RIM_FRES = (1.0, 0.0, 1.5, 2.0)          # 1 at grazing angles, 0 facing the camera
ENERGY = [P('add', M('cov'), 4.0), P('add', M('edge'), 4.0), P('add', M('thin'), 7.0, 'white')]
PRESETS = [
    ('gradient', 'none', [P('add', M('grad'), 6.5), P('add', M('edge'), 5.0, 'core', m2=M('grad'))]),
    ('energy', 'none', ENERGY),
    ('rim', 'none', [P('add', M('cov'), 1.4), P('add', M('rim'), 2.5), P('add', M('rim'), 12.0, m2=M('arcs', 1.5, (0.3, 0.1))),
                     P('add', M('thin'), 4.0, 'core')]),
    ('edge', 'none', [P('mix', M('cov'), 1.0, 'black', opacity=0.82, alpha=1.0), P('add', M('rim'), 10.0, m2=M('arcs', 1.3, (0.2, 0.4))),
                      P('add', M('cov'), 6.0, fres=RIM_FRES), P('add', M('thin'), 5.0, 'core')]),
    ('solid', 'none', [P('mix', M('cov'), 1.0, opacity=0.92, alpha=1.0), P('add', M('cov'), 3.0), P('add', M('edge'), 3.0, 'core')]),
    ('pulse', 'pulse', ENERGY),
    ('scan', 'none', [P('add', M('cov'), 1.6), P('add', M('cov'), 10.0, m2=M('scan', 1.0, 'scan')),
                      P('add', M('thin'), 7.0, 'white', m2=M('scan', 1.0, 'scan'))]),
    ('rainbow', 'rainbow', ENERGY),
    ('plasma', 'none', [P('add', M('cov'), 1.4), P('add', M('cov'), 14.0, m2=M('noise', 1.0, (0.05, 0.11)), m3=M('noise', 1.7, (-0.09, 0.04)))]),
    ('dual tone', 'none', [P('add', M('base'), 6.0), P('add', M('grad'), 6.0, 'c2'), P('add', M('thin'), 4.0, 'white')]),
    ('frost', 'none', [P('mix', M('cov'), 1.0, 'pale', opacity=0.35, alpha=1.0), P('add', M('cov'), 7.0, m2=M('frost', 2.0)),
                       P('add', M('thin'), 5.0, 'white')]),
    ('flow', 'none', [P('add', M('grad'), 10.0, m2=M('noise', 1.0, 'flow')), P('add', M('edge'), 3.0)]),
    ('electric', 'none', [P('add', M('cov'), 1.2), P('add', M('cov'), 16.0, m2=M('arcs', 1.0, (0.4, 0.2)), m3=M('arcs', 1.6, (-0.3, 0.5)))]),
    ('neon', 'none', [P('add', M('thin'), 11.0), P('add', M('edge'), 3.0)]),
]
FLOW_SPEED = 0.35   # uv/s of the 'flow' pan (noise drifting base -> tip)
SHARED = ['noise', 'arcs', 'frost', 'stripe']
KNIFE_TEX = ['cov', 'grad', 'base', 'edge', 'thin', 'rim', 'scan']


# ---------------------------------------------------------------- CPU preview of the passes
def bilinear(tex, uv):
    h, w = tex.shape
    x = uv[..., 0] * w - 0.5; y = uv[..., 1] * h - 0.5
    return ndimage.map_coordinates(tex, [y.ravel(), x.ravel()], order=1, mode='wrap').reshape(uv.shape[:-1])


def render_side(d, size=(360, 200)):
    """orthographic views of both faces (blade plane x/z, longest axis horizontal): uv + normal."""
    tris = d['tris']; uvs = d['uvs']
    allp = tris.reshape(-1, 3)
    ext = np.ptp(allp, 0)
    hx, vx = (2, 0) if ext[2] > ext[0] else (0, 2)
    W, H = size[0], size[1] // 2
    lo = allp[:, [hx, vx]].min(0); hi = allp[:, [hx, vx]].max(0)
    scale = min((W - 8) / (hi[0] - lo[0]), (H - 6) / (hi[1] - lo[1]))
    nrm = np.cross(tris[:, 1] - tris[:, 0], tris[:, 2] - tris[:, 0])
    nrm /= np.maximum(np.linalg.norm(nrm, axis=1, keepdims=True), 1e-9)
    attrs = np.concatenate([uvs, np.repeat(nrm[:, None, :], 3, 1)], -1).astype(np.float32)
    out, masks = [], []
    for side in (1, -1):
        hcoord = (tris[:, :, hx] - lo[0]) * scale + 4
        if side < 0:
            hcoord = W - hcoord
        p2 = np.stack([hcoord, H - ((tris[:, :, vx] - lo[1]) * scale + 3)], -1)
        img, mask, _ = raster(p2, attrs, W, H, depth=side * tris[:, :, 1])
        out.append(img); masks.append(mask)
    return np.concatenate(out, 0), np.concatenate(masks, 0)


def hue(h):
    k = (np.array([5, 3, 1]) + h * 6) % 6
    return np.clip(1 - np.clip(np.minimum(k, 4 - k), 0, 1), 0, 1)


def composite(d, tex, shared, preset, c1, c2, bright=1.0, t=0.0):
    """CPU stand-in of the in-game passes over a grey knife (same pass table as the C++)."""
    img, mask = d['render']
    uv = img[..., :2]; ndv = np.abs(img[..., 2:5] @ np.array([0, -1.0, 0]))
    out = np.where(mask, 0.16 + 0.22 * ndv, 0.05)[..., None] * np.ones(3)
    name, anim, passes = preset
    c1 = np.array(c1, float); c2 = np.array(c2, float)
    if anim == 'rainbow':
        c1 = hue(t * 0.25)
    amp = 0.35 + 0.65 * (0.5 + 0.5 * math.sin(t * 2 * math.pi * 0.7)) if anim == 'pulse' else 1.0
    cols = {'c1': c1, 'c2': c2, 'core': c1 + (1 - c1) * 0.7, 'white': np.ones(3), 'black': np.zeros(3), 'pale': c1 + (1 - c1) * 0.85}
    allt = dict(tex); allt.update(shared); allt['white'] = np.ones((4, 4), np.float32)
    for p in passes:
        a = np.ones(mask.shape)
        for texn, sc, pan in p['m']:
            if texn == 'white':
                continue
            if pan == 'scan':
                pv = d['pan']
            elif pan == 'flow':
                pv = d['flow'] * FLOW_SPEED
            else:
                pv = np.array(pan or (0, 0), float)
            a = a * bilinear(allt[texn], uv * sc + pv * t)
        a = a * p['opacity']
        if p['fres']:
            fmin, fmax, fexp, ffall = p['fres']
            a = a * (fmin + (fmax - fmin) * np.clip(np.power(ndv, fexp) * ffall, 0, 1))
        alpha = min(bright / 2.3, 1.0) * amp if p['alpha'] < 0 else p['alpha'] * min(bright, 1.0)
        a = a * alpha * mask
        rgb = cols[p['color']] * p['boost']
        if p['blend'] == 'add':
            out = out + a[..., None] * rgb
        else:
            out = out * (1 - a[..., None]) + a[..., None] * np.clip(rgb, 0, 1)
    out = out / (1 + out * 0.3)
    return np.clip(out, 0, 1)


PREVIEW_C1 = [(0.25, 1.0, 0.2), (0.2, 1.0, 0.55), (1.0, 0.1, 0.35), (0.7, 0.2, 1.0), (1.0, 0.8, 0.05), (0.2, 0.6, 1.0),
              (0.1, 0.7, 1.0), (1, 1, 1), (1.0, 0.3, 0.9), (1.0, 0.2, 0.1), (0.5, 0.85, 1.0), (1.0, 0.45, 0.05),
              (0.4, 0.6, 1.0), (0.2, 1.0, 0.9)]
PREVIEW_C2 = (0.1, 0.4, 1.0)


# ---------------------------------------------------------------- pack + headers
def delta(a):
    a = a.astype(np.int16)
    d = a.copy(); d[:, 1:] = a[:, 1:] - a[:, :-1]
    return (d & 255).astype(np.uint8)


def template_headers(tpl_dir):
    """resourcecompiler output of a random-noise I8 texture (incompressible -> stored raw):
    everything before the mip chain is the header the DLL reuses for its own pixels."""
    out = {}
    for n in (512, 256):
        data = (Path(tpl_dir) / f'amphs_glow_tpl{n}.vtex_c').read_bytes()
        mips = sum((n >> i) ** 2 for i in range(16) if (n >> i) > 0)
        out[n] = data[:len(data) - mips]
        assert len(out[n]) < 4096, 'template vtex_c is LZ4-compressed? expected raw mips'
    return out


def write_pack(knives, shared8, headers):
    import lz4.block
    blob = bytearray(); TAB, NL = chr(9), chr(10)

    def chunk(raw, filt):
        payload = delta(raw).tobytes() if filt else bytes(raw)
        packed = lz4.block.compress(payload, mode='high_compression', compression=12, store_size=False)
        off = len(blob); blob.extend(packed)
        return f'{{ {off}u, {len(packed)}u, {len(payload)}u }}'

    hdr = {n: chunk(np.frombuffer(h, np.uint8), False) for n, h in headers.items()}
    sh = [chunk(shared8[k], True) for k in SHARED]
    rows = []
    for k in knives:
        c = k['compact']
        rows.append(f'{TAB}{TAB}{{ {k["def"]}, "{k["name"]}", {c["length"]:.4f}f, {{ {k["n"][0]}, {k["n"][1]} }}, '
                    f'{{ {k["pan"][0]:.4f}f, {k["pan"][1]:.4f}f }}, {{ {k["flow"][0]:.4f}f, {k["flow"][1]:.4f}f }}, '
                    f'{chunk(c["cov"], True)}, {chunk(c["t"], True)}, {chunk(c["e"], True)} }},')
    PACK.parent.mkdir(parents=True, exist_ok=True)
    PACK.write_bytes(bytes(blob))
    lines = ['#pragma once',
             '// Generated by tools/skinfx/blade_glow.py. Do not edit.',
             '// Material blade glow data: LZ4 (block) chunks of assets/skin_glow/glow_pack.bin. Field chunks are',
             '// row-delta filtered (byte - left byte, mod 256). skin_glow_gen.hpp turns them into textures.',
             '#include <cstdint>', '',
             '#pragma clang diagnostic push', '#pragma clang diagnostic ignored "-Wc23-extensions"',
             'namespace features::changer::skin_glow_pack {', '',
             f'{TAB}struct chunk {{ std::uint32_t offset; std::uint32_t packed; std::uint32_t size; }};',
             f'{TAB}// def, model file name (weapon_knife_<name>), blade length (units), scan wave vector, scan pan',
             f'{TAB}// (uv/s), uv direction base -> tip, then cov 512^2, t 128^2, e 256^2 (u8)',
             f'{TAB}struct knife {{ std::int16_t def; const char* name; float length; std::int8_t scan_n[ 2 ]; float scan_pan[ 2 ];',
             f'{TAB}{TAB}float flow_dir[ 2 ]; chunk cov; chunk t; chunk e; }};', '',
             f'{TAB}inline constexpr int k_size{{ {SIZE} }};', f'{TAB}inline constexpr int k_low_e{{ {LOW} }};', f'{TAB}inline constexpr int k_low_t{{ {LOW_T} }};',
             f'{TAB}inline constexpr float k_e_range{{ {E_RANGE}f }};', '',
             f'{TAB}// vtex_c header (everything before the raw I8 mip chain) of a {SIZE}^2 / 256^2 texture',
             f'{TAB}inline constexpr chunk k_header_512{hdr[512]};', f'{TAB}inline constexpr chunk k_header_256{hdr[256]};', '',
             f'{TAB}// shared 256^2 tileable textures, in this order: {", ".join(SHARED)}',
             f'{TAB}inline constexpr chunk k_shared[ {len(SHARED)} ]{{ {", ".join(sh)} }};', '',
             f'{TAB}inline constexpr knife k_knives[ ]{{', *rows, f'{TAB}}};', '',
             f'{TAB}inline const knife* find( std::int16_t def )', f'{TAB}{{',
             f'{TAB}{TAB}for ( const auto& k : k_knives ) if ( k.def == def ) return &k;',
             f'{TAB}{TAB}return nullptr;', f'{TAB}}}', '',
             f'{TAB}inline constexpr unsigned char k_blob[ ] = {{',
             '#embed "../../../../assets/skin_glow/glow_pack.bin"',
             f'{TAB}}};', '', '}', '#pragma clang diagnostic pop', '']
    PACK_HPP.resolve().write_text(NL.join(lines), encoding='utf-8')
    print(f'pack: {len(blob) / 1024:.0f} KB -> {PACK.resolve()}')


def write_presets():
    TAB, NL = chr(9), chr(10)
    texid = ['white'] + KNIFE_TEX + SHARED
    colid = ['c1', 'c2', 'core', 'white', 'black', 'pale']
    rows = []
    for name, anim, passes in PRESETS:
        ps = []
        for p in passes:
            ms = []
            for texn, sc, pan in p['m']:
                kind, pu, pv = 'none', 0.0, 0.0
                if pan == 'scan':
                    kind = 'scan'
                elif pan == 'flow':
                    kind = 'flow'
                elif pan is not None:
                    kind, pu, pv = 'fixed', pan[0], pan[1]
                ms.append(f'{{ tex::{texn}, {sc:.2f}f, pan::{kind}, {pu:.3f}f, {pv:.3f}f }}')
            fr = p['fres'] or (1.0, 1.0, 1.0, 1.0)
            ps.append(f'{{ {"true" if p["blend"] == "add" else "false"}, {{ {", ".join(ms)} }}, {p["boost"]:.2f}f, {p["opacity"]:.2f}f, '
                      f'{"true" if p["fres"] else "false"}, {fr[0]:.2f}f, {fr[1]:.2f}f, {fr[2]:.2f}f, {fr[3]:.2f}f, color::{p["color"]}, {p["alpha"]:.2f}f }}')
        body = (',' + NL + TAB * 3).join(ps)
        rows.append(f'{TAB}{TAB}{{ "{name}", anim::{anim}, {len(passes)}, {{' + NL + TAB * 3 + body + ' } },')
    lines = ['#pragma once',
             '// Generated by tools/skinfx/blade_glow.py (PRESETS). Do not edit.',
             '// Material glow presets: extra csgo_effects passes drawn over the first-person weapon.',
             '// Index = config value "ms" of settings::changer::skin_effect: append only.',
             '#include <cstdint>', '',
             'namespace features::changer::skin_glow_presets {', '',
             f'{TAB}enum class tex : std::uint8_t {{ {", ".join(texid)} }};',
             f'{TAB}enum class pan : std::uint8_t {{ none, fixed, scan, flow }};',
             f'{TAB}enum class color : std::uint8_t {{ {", ".join(colid)} }};',
             f'{TAB}enum class anim : std::uint8_t {{ none, pulse, rainbow }};', '',
             f'{TAB}struct mask {{ tex texture; float scale; pan kind; float pu; float pv; }};',
             f'{TAB}// additive: dst += rgb * a, else dst = lerp(dst, rgb, a). boost = g_flColorBoost; alpha < 0 = user brightness',
             f'{TAB}struct pass {{ bool additive; mask masks[ 3 ]; float boost; float opacity; bool fresnel; float fresnel_min; float fresnel_max;',
             f'{TAB}{TAB}float fresnel_exp; float fresnel_falloff; color tint; float alpha; }};',
             f'{TAB}struct preset {{ const char* name; anim animation; int count; pass passes[ 4 ]; }};', '',
             f'{TAB}inline constexpr float k_flow_speed{{ {FLOW_SPEED}f }};', '',
             f'{TAB}inline constexpr preset k_presets[ ]{{', *rows, f'{TAB}}};',
             f'{TAB}inline constexpr int k_count{{ static_cast< int >( sizeof( k_presets ) / sizeof( k_presets[ 0 ] ) ) }};', '',
             '}', '']
    PRESETS_HPP.resolve().write_text(NL.join(lines), encoding='utf-8')


TPL_VTEX = """<!-- dmx encoding keyvalues2_noids 1 format vtex 1 -->
"CDmeVtex"
{
	"m_inputTextureArray" "element_array"
	[
		"CDmeInputTexture"
		{
			"m_name" "string" "SheetTexture"
			"m_fileName" "string" "materials/chams/glowtpl/amphs_glow_tplNNN.png"
			"m_colorSpace" "string" "linear"
			"m_typeString" "string" "2D"
			"m_imageProcessorArray" "element_array"
			[
			]
		}
	]
	"m_outputTypeString" "string" "2D"
	"m_outputFormat" "string" "I8"
	"m_outputClearColor" "vector4" "0 0 0 0"
	"m_nOutputMinDimension" "int" "0"
	"m_nOutputMaxDimension" "int" "NNN"
	"m_textureOutputChannelArray" "element_array"
	[
		"CDmeTextureOutputChannel"
		{
			"m_inputTextureArray" "string_array"
			[
				"SheetTexture"
			]
			"m_srcChannels" "string" "rgba"
			"m_dstChannels" "string" "rgba"
			"m_mipAlgorithm" "CDmeImageProcessor"
			{
				"m_algorithm" "string" "Box"
				"m_stringArg" "string" ""
				"m_vFloat4Arg" "vector4" "0 0 0 0"
			}
			"m_outputColorSpace" "string" "linear"
		}
	]
}
"""


def write_templates(content_dir):
    """random-noise I8 textures (incompressible: the compiler stores the mips raw) whose compiled
    vtex_c header the DLL reuses for every glow texture of that size (skin_glow_gen.hpp)."""
    d = Path(content_dir); d.mkdir(parents=True, exist_ok=True)
    for n in (512, 256):
        Image.fromarray(np.random.default_rng(n).integers(0, 256, (n, n)).astype(np.uint8), 'L').save(d / f'amphs_glow_tpl{n}.png')
        (d / f'amphs_glow_tpl{n}.vtex').write_text(TPL_VTEX.replace('NNN', str(n)), encoding='utf-8')


PACK = ROOT / '../../assets/skin_glow/glow_pack.bin'
PACK_HPP = ROOT / '../../project/core/features/changer/skin_glow_pack.hpp'
PRESETS_HPP = ROOT / '../../project/core/features/changer/skin_glow_presets.hpp'


def main():
    if sys.argv[1] == '--templates':
        write_templates(sys.argv[2])
        return
    root = Path(sys.argv[1]) / 'weapons/models/knife'
    tpl = sys.argv[2] if len(sys.argv) > 2 and sys.argv[2] != '-' else None
    only = sys.argv[3].split(',') if len(sys.argv) > 3 else None
    REVIEW.mkdir(parents=True, exist_ok=True)
    shared = shared_textures()
    shared['stripe'] = stripe(np.array([0, 1]), 256)
    shared8 = {k: q8(v) for k, v in shared.items()}
    sharedf = {k: v.astype(np.float32) / 255 for k, v in shared8.items()}
    knives = []
    sheet_tex, sheet_mask = [], []
    for name, def_index in DEFS.items():
        if only and name not in only:
            continue
        d = knife_fields(name, root)
        c = compact(d)
        n, ang, dirn = scan_dir(d['fits'])
        pan = scan_pan(n)
        tex = finalize(c, n)
        tex = {k: q8(v).astype(np.float32) / 255 for k, v in tex.items()}   # what the DLL writes
        d['pan'] = pan; d['flow'] = dirn
        knives.append({'name': name, 'def': def_index, 'compact': c, 'n': n, 'pan': pan, 'flow': dirn})
        print(f'{name:10s} blade tris {int(d["sel"].sum()):5d}/{len(d["sel"])} length {c["length"]:.2f}  scan n={n.tolist()} '
              f'err={ang:.0f}deg pan=[{pan[0]:+.3f},{pan[1]:+.3f}] flow=[{dirn[0]:+.2f},{dirn[1]:+.2f}]')
        # review 1: UV textures (grad green, rim red, thin white) over the UV wireframe
        rv = Image.new('RGB', (256, 256), (20, 20, 24)); dr = ImageDraw.Draw(rv)
        for tri in d['uvs']:
            dr.polygon([(float(u * 256), float(v * 256)) for u, v in tri], outline=(60, 60, 70))
        arr = np.asarray(rv).astype(float) / 255
        small = lambda a: np.asarray(Image.fromarray((np.clip(a, 0, 1) * 255).astype(np.uint8)).resize((256, 256), Image.BILINEAR)) / 255.0
        g, r, w8 = small(tex['grad']), small(tex['rim']), small(tex['thin'])
        arr = np.clip(arr * (1 - small(tex['cov'])[..., None] * 0.6) + np.stack([r, g, 0.3 * g], -1) + w8[..., None] * 0.8, 0, 1)
        rv = Image.fromarray((arr * 255).astype(np.uint8)); ImageDraw.Draw(rv).text((4, 4), name, fill=(255, 220, 0))
        sheet_tex.append(rv)
        # review 2: coverage mapped back on the model; review 3: every preset
        d['render'] = render_side(d)
        img, mk = d['render']
        cv = bilinear(tex['cov'], img[..., :2]) * mk
        base = np.where(mk, 0.35, 0.04)
        chk = np.stack([np.clip(base + cv * 0.65, 0, 1), base * (1 - cv * 0.6), base * (1 - cv * 0.6)], -1)
        chk_img = Image.fromarray((chk * 255).astype(np.uint8)); ImageDraw.Draw(chk_img).text((4, 4), name, fill=(255, 255, 0))
        sheet_mask.append(chk_img)
        tiles = []
        for i, p in enumerate(PRESETS):
            im = composite(d, tex, sharedf, p, PREVIEW_C1[i % len(PREVIEW_C1)], PREVIEW_C2, 1.0, t=0.45)
            tile = Image.fromarray((im * 255).astype(np.uint8)); ImageDraw.Draw(tile).text((4, 4), f'{name} {p[0]}', fill=(255, 255, 255))
            tiles.append(tile)
        cols = 4
        look = Image.new('RGB', (360 * cols, 200 * ((len(tiles) + cols - 1) // cols)))
        for i, tl in enumerate(tiles):
            look.paste(tl, ((i % cols) * 360, (i // cols) * 200))
        look.save(REVIEW / f'look_{name}.png')
    if sheet_tex:
        cols = 6
        sh = Image.new('RGB', (256 * cols, 256 * ((len(sheet_tex) + cols - 1) // cols)))
        for i, im in enumerate(sheet_tex):
            sh.paste(im, ((i % cols) * 256, (i // cols) * 256))
        sh.save(REVIEW / 'uv_sheet.png')
        sh = Image.new('RGB', (360 * 3, 200 * ((len(sheet_mask) + 2) // 3)))
        for i, im in enumerate(sheet_mask):
            sh.paste(im, ((i % 3) * 360, (i // 3) * 200))
        sh.save(REVIEW / 'mask_sheet.png')
    write_presets()
    if not only and tpl:
        write_pack(knives, shared8, template_headers(tpl))
        # reference dump for the C++ generator test (tests/skin_glow_gen_test.cpp)
        ref = REVIEW / 'ref'; ref.mkdir(exist_ok=True)
        k0 = knives[0]
        for k, v in finalize(k0['compact'], k0['n']).items():
            (ref / f'{k0["name"]}_{k}.u8').write_bytes(q8(v).tobytes())
        for k in SHARED:
            (ref / f'shared_{k}.u8').write_bytes(shared8[k].tobytes())


if __name__ == '__main__':
    main()
