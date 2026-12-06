"""Measure blade points of every stock knife -> project/core/features/changer/skin_effects_blades.hpp.

Usage (export the knife meshes WITH skins first, nothing is written inside the game folder):
  Source2Viewer-CLI.exe -i "<CS2>/game/csgo/pak01_dir.vpk" -f weapons/models/knife/ -e vmdl_c -d
      --gltf_export_format glb --gltf_export_animations --gltf_animation_list none -o <dir>
  python blade_points.py <dir>

glTF vertices come out in native model space (blade along +Z, grip at the origin).
Blade = thin part of the mesh (local Y thickness < 0.32 within a 0.45 radius) on the blade
side (z > 2, push dagger z > 1.5). 16 points by farthest point sampling over the blade
surface (area sampled, so sparse meshes still cover the whole blade), flattened to y = 0,
then moved to the space of the bone the blade rides on (the HUD weapon entity sits at the
eye; skin_effects places the points with that bone of the HUD weapon every frame).
"""
import json, struct, sys
from pathlib import Path
import numpy as np
from scipy.spatial import cKDTree
from scipy import ndimage
from vmdl_rig import Rig, dump

# file name -> item definition index
DEFS = {'bayonet': 500, 'css': 503, 'flip': 505, 'gut': 506, 'karambit': 507, 'm9': 508, 'tactical': 509,
        'falchion': 512, 'bowie': 514, 'butterfly': 515, 'push': 516, 'cord': 517, 'canis': 518, 'ursus': 519,
        'navaja': 520, 'outdoor': 521, 'stiletto': 522, 'talon': 523, 'skeleton': 525, 'kukri': 526,
        'default_ct': 42, 'default_t': 59}
# thin-part limit per knife (blade gets thicker near the guard on these): default 0.32
THICK = {'kukri': 0.7, 'tactical': 0.5}
POINTS = 24  # ordered along the blade outline (the rope style draws through them in order)


def triangles(path, with_bones=False):
    """Mesh triangles in native model space; with_bones=True also returns the name of the bone
    that dominates each triangle's skinning (None when the glb has no skin)."""
    d = path.read_bytes(); n = struct.unpack('<I', d[12:16])[0]; js = json.loads(d[20:20 + n])
    off = 20 + n; size = struct.unpack('<I', d[off:off + 4])[0]; b = d[off + 8:off + 8 + size]

    def acc(i, dt, comp):
        a = js['accessors'][i]; v = js['bufferViews'][a['bufferView']]
        o = v.get('byteOffset', 0) + a.get('byteOffset', 0); st = v.get('byteStride', 0)
        if st and st != np.dtype(dt).itemsize * comp:
            return np.array([np.frombuffer(b, dtype=dt, count=comp, offset=o + k * st) for k in range(a['count'])])
        return np.frombuffer(b, dtype=dt, count=a['count'] * comp, offset=o).reshape(-1, comp)

    joints = js['skins'][0]['joints'] if js.get('skins') else None
    out, bones = [], []
    for mesh in js['meshes']:
        for pr in mesh['primitives']:
            p = acc(pr['attributes']['POSITION'], np.float32, 3).astype(float)
            ia = js['accessors'][pr['indices']]
            idx = acc(pr['indices'], {5123: np.uint16, 5125: np.uint32}[ia['componentType']], 1).reshape(-1, 3)
            out.append(p[idx])
            if joints and 'JOINTS_0' in pr['attributes']:
                ja = js['accessors'][pr['attributes']['JOINTS_0']]
                j = acc(pr['attributes']['JOINTS_0'], {5121: np.uint8, 5123: np.uint16}[ja['componentType']], 4)
                w = acc(pr['attributes']['WEIGHTS_0'], np.float32, 4)
                dom = j[np.arange(len(j)), np.argmax(w, axis=1)]
                names = np.array([js['nodes'][joints[k]]['name'] for k in range(len(joints))], dtype=object)
                bones.append(names[dom[idx[:, 0]]])
            else:
                bones.append(np.array([None] * len(idx), dtype=object))
    tris = np.concatenate(out)
    return (tris, np.concatenate(bones)) if with_bones else tris


def blade_samples(name, tris, rng, count=40000):
    if len(tris) == 0:
        raise ValueError(f'{name}: no triangles')
    area = np.linalg.norm(np.cross(tris[:, 1] - tris[:, 0], tris[:, 2] - tris[:, 0]), axis=1) / 2
    k = rng.choice(len(tris), count, p=area / area.sum()); r1 = np.sqrt(rng.random(count)); r2 = rng.random(count)
    return (1 - r1)[:, None] * tris[k, 0] + (r1 * (1 - r2))[:, None] * tris[k, 1] + (r1 * r2)[:, None] * tris[k, 2]


def moore_trace(m):
    """Ordered border pixels of the single blob in mask m (Moore-neighbour tracing, clockwise)."""
    m = np.pad(m, 1)
    start = tuple(np.argwhere(m)[0])  # first row-major pixel: its west neighbour is background
    dirs = [(-1, 0), (-1, 1), (0, 1), (1, 1), (1, 0), (1, -1), (0, -1), (-1, -1)]  # N NE E SE S SW W NW
    path = [start]; cur = start; back = 6  # came from the west
    for _ in range(m.size):
        for k in range(8):
            d = (back + 1 + k) % 8
            nxt = (cur[0] + dirs[d][0], cur[1] + dirs[d][1])
            if m[nxt]:
                back = (d + 4) % 8
                cur = nxt
                break
        else:
            break  # isolated pixel
        if cur == start:
            break
        path.append(cur)
    return np.array(path, dtype=float) - 1


def outline(pts2, n=POINTS, res=0.06):
    """Ordered closed outline of a 2D point cloud: rasterize, close gaps, fill holes, keep the
    biggest blob, Moore-trace its border and resample n points at equal arc length."""
    lo = pts2.min(0) - 0.8; idx = np.floor((pts2 - lo) / res).astype(int); shape = idx.max(0) + 15
    m = np.zeros(shape, bool); m[idx[:, 0], idx[:, 1]] = True
    m = ndimage.binary_fill_holes(ndimage.binary_closing(m, iterations=4))
    lab, count = ndimage.label(m)
    if count > 1:
        m = lab == (1 + int(np.argmax(ndimage.sum(m, lab, range(1, count + 1)))))
    c = moore_trace(m)
    c = np.vstack([c, c[:1]]) * res + lo + res / 2
    arc = np.concatenate([[0], np.cumsum(np.linalg.norm(np.diff(c, axis=0), axis=1))])
    t = np.linspace(0, arc[-1], n, endpoint=False)
    return np.stack([np.interp(t, arc, c[:, 0]), np.interp(t, arc, c[:, 1])], 1)


def push_out(o, amount=0.12):
    """Move the outline outwards in the blade plane: the points sit on the blade's mid plane, so a
    line drawn through them was hidden inside the blade (only visible when it lagged behind)."""
    area = 0.5 * np.sum(o[:, 0] * np.roll(o[:, 1], -1) - np.roll(o[:, 0], -1) * o[:, 1])
    t = np.roll(o, -1, axis=0) - np.roll(o, 1, axis=0)
    n = np.stack([t[:, 1], -t[:, 0]], 1) * (1 if area > 0 else -1)
    return o + n / np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-6) * amount


def fps(samples, start, count=POINTS):
    pts = [start]; dist = np.linalg.norm(samples - start, axis=1)
    while len(pts) < count:
        j = np.argmax(dist); pts.append(samples[j]); dist = np.minimum(dist, np.linalg.norm(samples - samples[j], axis=1))
    return np.array(pts)


def blade_sets(b3):
    """3D blade samples -> (outline 24 in order, pushed out; fill 24 spread over the blade).
    Traced in the blade plane (x, z); each point keeps the blade's real height (y) there:
    karambit/talon blades sit 0.3-0.6 off the y = 0 mid plane, and flattening them to
    y = 0 put the effect beside the curved blade in game."""
    b2 = b3[:, [0, 2]]
    o = push_out(outline(b2))
    f = fps(b2, b2[np.argmin(np.linalg.norm(b2 - b2.mean(0), axis=1))])
    tree = cKDTree(b2)
    height = lambda q: np.array([np.median(b3[idx, 1]) for idx in tree.query(q, k=16)[1]])
    to3 = lambda q: np.stack([q[:, 0], height(q), q[:, 1]], axis=1)
    return to3(o), to3(f)


def region_sets(name, path):
    """Fixed knives: outline + fill traced on the SAME blade region as the material glow mask
    (blade_glow.plane_fields: where the whole mesh is thin in the blade plane, plus the blade UV
    islands whole). The old sample test (thickness spread within 0.45 + z > 2 + 2.2 from the grip)
    cut the blade short on the curved/tilted ones (karambit: the hook base left out, and the loop's
    closing line then ran across the middle of the blade; gut/default_ct/talon the same at the guard).
    The outline is the border of the blade GROWN by EDGE_PUSH into the air and JUNCTION_PUSH where
    the mesh goes on (guard, handle scales): the closing line of the loop runs hidden inside the
    guard, and a blob border never crosses itself.
    Returns (outline 24, fill 24) in model space, y = middle of the mesh at that spot."""
    import blade_glow as bg  # lazy: blade_glow / blade_masks import this module
    from blade_masks import mesh
    tris, uvs, _ = mesh(path)
    f = bg.plane_fields(name, tris, uvs)
    lo, region, sil, mid, res = f['lo'], f['region'], f['sil'], f['mid'], bg.RES2D
    # smooth the region a little (serrations / thin notches) before tracing its outer border
    m = ndimage.binary_fill_holes(ndimage.binary_closing(np.pad(region, 6), iterations=3))[6:-6, 6:-6] | region
    # drop thin strips hanging off the blade (gut: the exposed tang along the handle; talon: a tail
    # down the handle): opening by a 0.3 u wide disk, then give back what lies within 0.3 u of the
    # body (the tip, the edge bevel) so only the strip itself is lost
    disk = np.hypot(*np.mgrid[-6:7, -6:7]) <= 6
    body = ndimage.binary_opening(np.pad(m, 8), structure=disk)[8:-8, 8:-8]
    if body.sum() > 0.5 * m.sum():
        m = m & ndimage.binary_dilation(body, structure=disk, iterations=2)
    lab, cnt = ndimage.label(m)
    if cnt > 1:
        m = lab == (1 + int(np.argmax(ndimage.sum(m, lab, range(1, cnt + 1)))))
    h, w = region.shape
    # offset outline = border of the GROWN blade (a blob border never crosses itself, unlike points
    # pushed along their normals, which zig-zagged in the karambit's concave guard corner):
    # EDGE_PUSH out into the air, JUNCTION_PUSH where the mesh goes on (guard / handle scales)
    pad = 16
    mp = np.pad(m, pad); sp = np.pad(sil, pad)
    d = ndimage.distance_transform_edt(~mp) * res
    grown = (d <= EDGE_PUSH) | ((d <= JUNCTION_PUSH) & ndimage.binary_dilation(sp, iterations=2))
    grown = ndimage.binary_fill_holes(ndimage.binary_closing(grown, iterations=3))
    lab, cnt = ndimage.label(grown)
    if cnt > 1:
        grown = lab == (1 + int(np.argmax(ndimage.sum(grown, lab, range(1, cnt + 1)))))
    c = moore_trace(grown.T) - pad  # moore_trace rows = first axis -> transpose so rows = x, cols = z
    # circular moving average (~0.15 u) kills the pixel staircase before resampling
    k = 7
    c = np.stack([np.convolve(np.concatenate([c[-k:, i], c[:, i], c[:k, i]]), np.ones(k) / k, 'same')[k:-k]
                  for i in range(2)], 1)
    c = (c + 0.5) * res + lo  # pixel -> model x/z
    cc = np.vstack([c, c[:1]])
    arc = np.concatenate([[0], np.cumsum(np.linalg.norm(np.diff(cc, axis=0), axis=1))])
    t = np.linspace(0, arc[-1], POINTS, endpoint=False)
    o = np.stack([np.interp(t, arc, cc[:, 0]), np.interp(t, arc, cc[:, 1])], 1)
    # same orientation as outline() (rope texture scroll direction)
    area = 0.5 * np.sum(o[:, 0] * np.roll(o[:, 1], -1) - np.roll(o[:, 0], -1) * o[:, 1])
    if area > 0:
        o = np.roll(o[::-1], 1, axis=0)

    def at(mask, p):
        q = np.floor((p - lo) / res).astype(int)
        ok = (q[:, 0] >= 0) & (q[:, 0] < w) & (q[:, 1] >= 0) & (q[:, 1] < h)
        out = np.zeros(len(p), bool)
        out[ok] = mask[q[ok, 1], q[ok, 0]]
        return out

    junction = at(sil & ~region, o)  # only for the log: points hidden inside the guard
    pushed = o
    # fill: farthest point sampling over the blade pixels (eroded a bit: the edge has the outline)
    inner = ndimage.binary_erosion(m, iterations=3)
    yy, xx = np.nonzero(inner if inner.sum() > 50 else m)
    pix = np.stack([lo[0] + (xx + 0.5) * res, lo[1] + (yy + 0.5) * res], 1)
    fill = fps(pix, pix[np.argmin(np.linalg.norm(pix - pix.mean(0), axis=1))])
    # height: middle of the mesh at the nearest blade pixel
    _, (iy, ix) = ndimage.distance_transform_edt(~region, return_indices=True)

    def to3(q):
        g = np.clip(np.floor((q - lo) / res).astype(int), 0, [w - 1, h - 1])
        y = mid[iy[g[:, 1], g[:, 0]], ix[g[:, 1], g[:, 0]]]
        return np.stack([q[:, 0], y, q[:, 1]], 1)

    print(f'  {name}: junction points {np.flatnonzero(junction).tolist()}')
    return to3(pushed), to3(fill)


EDGE_PUSH = 0.12      # outline points: out of the blade edge (a line on the mid plane hides inside)
JUNCTION_PUSH = 0.2   # outline points on the blade/guard junction: into the guard (line hidden there)


def blade_2d_skinned(name, tris, rng):
    """Folding knives: the blade is exactly the triangles skinned to the 'blade' bone."""
    return blade_samples(name, tris, rng)


def blade_2d(name, tris, rng):
    s = blade_samples(name, tris, rng)
    thick = np.array([np.ptp(s[nb, 1]) for nb in cKDTree(s[:, [0, 2]]).query_ball_point(s[:, [0, 2]], 0.45)])
    return s[(thick < THICK.get(name, 0.32)) & (s[:, 2] > 2.0) & (np.linalg.norm(s[:, [0, 2]], axis=1) > 2.2)]


def push_daggers(tris, bones, rig, rng):
    """Shadow daggers: two identical daggers skinned to weapon_r / weapon_l (the root bone never
    moves). Split by the skinning bone; in its bone space each dagger points to +X with the
    guard at x~0, so blade = x > 0.3."""
    out = []
    for me in ('weapon_r', 'weapon_l'):
        bone = rig.names.index(me)
        r, t = rig.world(bone)
        local = (blade_samples('push', tris[bones == me], rng) - t) @ r
        blade = local[local[:, 0] > 0.3]
        out.append((bone, *blade_sets(blade)))
    return out


NL, TAB = chr(10), chr(9)


def fmt(pts):
    return ', '.join(f'{{ {x:.2f}f, {y:.2f}f, {z:.2f}f }}' for x, y, z in pts)


def main():
    root = Path(sys.argv[1]) / 'weapons/models/knife'
    rng = np.random.default_rng(1)
    rows = []
    for name, def_index in DEFS.items():
        tris, bones = triangles(root / f'knife_{name}/weapon_knife_{name}.glb', with_bones=True)
        rig = Rig(dump(f'weapons/models/knife/knife_{name}/weapon_knife_{name}.vmdl_c'))
        if name == 'push':
            sets = push_daggers(tris, bones, rig, rng)
        else:
            # folding knives: the blade has its own bone (opens/flips); the rest ride weapon_offset
            # (the karambit spins on it while inspecting; the root 'weapon' bone stays still)
            # (navaja: its bind pose has the blade FOLDED into the handle, so its points must ride
            # the 'blade' bone; with no attachment on that bone the C++ carries them on the
            # handle attachment, re-binding when the blade moves - see skin_effects.cpp)
            bone = next((rig.names.index(n) for n in ('blade', 'weapon_offset') if n in rig.names), 0)
            rb, tb = rig.world(bone)
            if (bones == 'blade').any():
                o, f = blade_sets(blade_2d_skinned(name, tris[bones == 'blade'], rng))
            else:
                blade_samples(name, tris, rng)  # keeps the rng stream of the skinned knives unchanged
                o, f = region_sets(name, root / f'knife_{name}/weapon_knife_{name}.glb')
            # model space -> bone space (y stays on the blade plane)
            sets = [(bone, (o - tb) @ rb, (f - tb) @ rb)]
        for bone, o, f in sets:
            print(name, def_index, 'bone', bone, rig.names[bone])
            rows.append(f'{TAB}{TAB}{{ {def_index}, {bone}, {{ {fmt(o)} }}, {{ {fmt(f)} }} }}, // {name} ({rig.names[bone]})')
    lines = [
        '#pragma once',
        '// Generated by tools/skinfx/blade_points.py. Do not edit.',
        '// Per blade, in the space of the bone it is skinned to ("weapon_offset", "blade" on folding',
        '// knives, "weapon_r"/"weapon_l" on the shadow daggers - two entries for that def):',
        '//   outline = 24 points in order around the blade, pushed 0.12 out of the edge',
        '//   fill    = 24 points spread over the blade surface',
        '#include <cstdint>', '',
        'namespace features::changer::skin_effect_blades {', '',
        f'{TAB}struct blade {{ std::int16_t def; int bone; float outline[ 24 ][ 3 ]; float fill[ 24 ][ 3 ]; }};', '',
        f'{TAB}inline constexpr blade k_blades[ ]{{', *rows, f'{TAB}}};', '',
        f'{TAB}// up to 2 blades per knife (shadow daggers); returns how many were written',
        f'{TAB}inline int find( std::int16_t def, const blade* ( &out )[ 2 ] )', f'{TAB}{{',
        f'{TAB}{TAB}auto count{{ 0 }};',
        f'{TAB}{TAB}for ( const auto& b : k_blades ) if ( b.def == def && count < 2 ) out[ count++ ] = &b;',
        f'{TAB}{TAB}return count;', f'{TAB}}}', '', '}', '']
    out = Path(__file__).resolve().parent / '../../project/core/features/changer/skin_effects_blades.hpp'
    out.resolve().write_text(NL.join(lines), encoding='utf-8')


if __name__ == '__main__':
    main()
