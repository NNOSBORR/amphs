"""Gun outline + muzzle of every stock gun -> project/core/features/changer/skin_effects_gun_outlines.hpp.

Skin editor > particle fx on GUNS, area 0 = muzzle, 1 = outline (contour), 2 = both.
Like the knife blades, everything is bound by the ENGINE (PATTACH_POINT_FOLLOW on an attachment of the
HUD weapon + local 3x4 offset matrix, see skin_effects.cpp), so nothing lags behind the gun:
  outline  CP6..29  = 24 points in order around the gun's SIDE silhouette (x/z plane), pushed out
  fill     CP30..53 = the middle of every outline segment (glow styles draw a 48-point contour)
  muzzle   CP1      = the muzzle attachment itself (identity offset)
The blade-mode vpcfs of tools/skinfx/generate.py are reused as-is (same CP layout).

Body = triangles skinned to the gun bone (and its static children). Magazines, ammo belts, straps,
shells and speed loaders are dropped (they leave the gun on reload); the silencer of the USP-S /
M4A1-S makes two variants (silencer on / off, picked at runtime by C_CSWeaponBase::m_bSilencerOn,
together with the muzzle: muzzle_flash2 = silencer tip, muzzle_flash = bare barrel).
Dual berettas = two parts (weapon_r, weapon_l), like the shadow daggers.

Usage (export the gun meshes WITH skins first; nothing is written inside the game folder):
  for each gun folder: Source2Viewer-CLI.exe -i "<CS2>/game/csgo/pak01_dir.vpk" -f weapons/models/<gun>/
      -e vmdl_c -d --gltf_export_format glb --gltf_export_animations --gltf_animation_list none -o <dir>
  python gun_outlines.py <dir> [--png <dir for validation images>]
"""
import argparse, json, re, struct
from pathlib import Path
import numpy as np
from scipy.spatial import cKDTree
from vmdl_rig import Rig, dump, vpk, CS2
from scipy import ndimage
from blade_points import moore_trace
from blade_attachments import attachments

POINTS = 24
PUSH = 0.15  # outline pushed this far out of the silhouette (knives: 0.12)
# parts that leave the gun (reload / drops) or dangle: never in the outline
DROP = re.compile(r'^(clip|mag|magazine\d*|magazine_[lr]|ammobox|bullet\d+|bullet_scaffold\d+|strap\d*(_hd)?|'
                  r'shell\d*|loader(_handle|_holder)?|cylbullet\d+|ejector|ag1_hand_[lr])$')
# carrier attachment preference (single influence on the part bone, generic left-hand frame first)
CARRIERS = ('weapon_holster_center', 'stattrak', 'nametag', 'keychain', 'muzzle_flash', 'muzzle_flash2')
TAB, NL = '\t', '\n'


def triangles(path):
    """body_hd triangles in model space + dominant skinning bone per triangle"""
    d = path.read_bytes(); n = struct.unpack('<I', d[12:16])[0]; js = json.loads(d[20:20 + n])
    off = 20 + n; size = struct.unpack('<I', d[off:off + 4])[0]; b = d[off + 8:off + 8 + size]

    def acc(i, dt, comp):
        a = js['accessors'][i]; v = js['bufferViews'][a['bufferView']]
        o = v.get('byteOffset', 0) + a.get('byteOffset', 0); st = v.get('byteStride', 0)
        if st and st != np.dtype(dt).itemsize * comp:
            return np.array([np.frombuffer(b, dtype=dt, count=comp, offset=o + k * st) for k in range(a['count'])])
        return np.frombuffer(b, dtype=dt, count=a['count'] * comp, offset=o).reshape(-1, comp)

    tris, bones = [], []
    for node in js['nodes']:
        if 'mesh' not in node or 'skin' not in node:
            continue
        mesh = js['meshes'][node['mesh']]
        if not mesh.get('name', '').endswith('body_hd'):
            continue
        joints = js['skins'][node['skin']]['joints']
        names = np.array([js['nodes'][joints[k]]['name'] for k in range(len(joints))], dtype=object)
        for pr in mesh['primitives']:
            p = acc(pr['attributes']['POSITION'], np.float32, 3).astype(float)
            ia = js['accessors'][pr['indices']]
            idx = acc(pr['indices'], {5123: np.uint16, 5125: np.uint32}[ia['componentType']], 1).reshape(-1, 3)
            ja = js['accessors'][pr['attributes']['JOINTS_0']]
            j = acc(pr['attributes']['JOINTS_0'], {5121: np.uint8, 5123: np.uint16}[ja['componentType']], 4)
            w = acc(pr['attributes']['WEIGHTS_0'], np.float32, 4)
            dom = j[np.arange(len(j)), np.argmax(w, axis=1)]
            tris.append(p[idx]); bones.append(names[dom[idx[:, 0]]])
    return np.concatenate(tris), np.concatenate(bones)


def samples(tris, rng, count=60000):
    area = np.linalg.norm(np.cross(tris[:, 1] - tris[:, 0], tris[:, 2] - tris[:, 0]), axis=1) / 2
    k = rng.choice(len(tris), count, p=area / area.sum()); r1 = np.sqrt(rng.random(count)); r2 = rng.random(count)
    return (1 - r1)[:, None] * tris[k, 0] + (r1 * (1 - r2))[:, None] * tris[k, 1] + (r1 * r2)[:, None] * tris[k, 2]


def descendants(rig, bone):
    out = {bone}
    changed = True
    while changed:
        changed = False
        for i, p in enumerate(rig.parent):
            if p in out and i not in out:
                out.add(i); changed = True
    return out


def dense_contour(b2, res):
    """Closed ordered silhouette (x/z) of a point cloud: rasterize, close small gaps, fill holes (trigger
    guard, stock holes), keep the biggest blob, Moore-trace the border, smooth the pixel steps."""
    lo = b2.min(0) - 1.0; idx = np.floor((b2 - lo) / res).astype(int); shape = idx.max(0) + int(2.0 / res) + 4
    m = np.zeros(shape, bool); m[idx[:, 0], idx[:, 1]] = True
    m = ndimage.binary_fill_holes(ndimage.binary_closing(m, iterations=3))
    lab, count = ndimage.label(m)
    if count > 1:
        m = lab == (1 + int(np.argmax(ndimage.sum(m, lab, range(1, count + 1)))))
    c = moore_trace(m) * res + lo + res / 2
    k = 5  # circular moving average: no staircase in the normals
    c = np.stack([np.convolve(np.r_[c[-k:, i], c[:, i], c[:k, i]], np.ones(2 * k + 1) / (2 * k + 1), 'valid') for i in range(2)], 1)
    area = 0.5 * np.sum(c[:, 0] * np.roll(c[:, 1], -1) - np.roll(c[:, 0], -1) * c[:, 1])
    return c if area > 0 else c[::-1]  # counter-clockwise


def pick(c, count, weight, corners=16):
    """count indices along the closed contour c: the corners first (Douglas-Peucker order: the point
    farthest from the current polygon), then the arc-length middle of the longest gap until count.
    A rope through them keeps the gun's shape (uniform spacing cut the silencer/stock corners)."""
    arc = np.r_[0, np.cumsum(np.linalg.norm(np.diff(np.vstack([c, c[:1]]), axis=0), axis=1))]
    total = arc[-1]
    chosen = [int(np.argmin(c[:, 0])), int(np.argmax(c[:, 0]))]

    def segs():
        s = sorted(chosen)
        return [(s[i], s[(i + 1) % len(s)]) for i in range(len(s))]

    def span(a, b):
        return list(range(a + 1, b)) if b > a else list(range(a + 1, len(c))) + list(range(0, b))

    def span_len(s):
        return (s[1] - s[0]) % len(c)

    while len(chosen) < corners:
        best, best_d = None, 0.0
        for a, b in segs():
            ids = span(a, b)
            if not ids:
                continue
            pa, pb = c[a], c[b]; d = pb - pa; L = np.linalg.norm(d) + 1e-9
            dev = np.abs(np.cross(d, c[ids] - pa)) / L * weight[ids]
            j = int(np.argmax(dev))
            if dev[j] > best_d:
                best, best_d = ids[j], dev[j]
        if best is None or best_d < 0.05:
            break
        chosen.append(best)
    while len(chosen) < count:
        a, b = max(segs(), key=lambda s: ((arc[s[1]] - arc[s[0]]) % total) * weight[(s[0] + span_len(s) // 2) % len(c)])
        target = (arc[a] + ((arc[b] - arc[a]) % total) / 2) % total
        chosen.append(int(np.argmin(np.abs(arc[:-1] - target))))
    return sorted(set(chosen)), arc


def body_sets(local, rng, rear_x):
    """bone-space samples -> (outline = 24 points in order around the x/z silhouette (corners kept),
    pushed out, at the gun's local mid height; fill = the arc-length middle of every outline segment,
    pushed out the same way: the gun is 3-8x a knife blade, so the styles that spawn on the fill CPs
    (glow) draw a contour twice as dense, and the rope styles keep the 24-point loop)"""
    b2 = local[:, [0, 2]]
    span = np.ptp(b2, axis=0).max()
    c = dense_contour(b2, max(0.04, span / 900.0))
    t = np.roll(c, -3, axis=0) - np.roll(c, 3, axis=0)
    nrm = np.stack([t[:, 1], -t[:, 0]], 1); nrm /= np.maximum(np.linalg.norm(nrm, axis=1, keepdims=True), 1e-9)
    c = c + nrm * PUSH  # ccw contour: (ty, -tx) points outwards
    # first person shows the gun from the grip forward: the stock (x < rear_x) gets half the points
    weight = np.where(c[:, 0] < rear_x, 0.5, 1.0)
    ids, arc = pick(c, POINTS, weight)
    extra = 0
    while len(ids) < POINTS:  # duplicates collapsed: top up with the longest gaps
        extra += 1
        ids, arc = pick(c, POINTS + extra, weight)
    ids = ids[:POINTS]
    total = arc[-1]
    mids = []
    for i in range(POINTS):
        a, b = ids[i], ids[(i + 1) % POINTS]
        target = (arc[a] + ((arc[b] - arc[a]) % total) / 2) % total
        mids.append(int(np.argmin(np.abs(arc[:-1] - target))))
    tree = cKDTree(b2)
    height = lambda q: np.array([np.median(local[i, 1]) for i in tree.query(q, k=24)[1]])
    to3 = lambda q: np.stack([q[:, 0], height(q), q[:, 1]], 1)
    return to3(c[ids]), to3(c[mids])


def fmt(pts):
    return ', '.join(f'{{ {x:.2f}f, {y:.2f}f, {z:.2f}f }}' for x, y, z in pts)


def f6(v):
    return ', '.join(f'{x:.6f}f' for x in v)


def render(png_dir, base, entries, tris, bones, rig):
    import matplotlib; matplotlib.use('Agg')
    import matplotlib.pyplot as plt
    from matplotlib.collections import PolyCollection
    fig, axes = plt.subplots(len(entries), 1, figsize=(14, 5.5 * len(entries)), squeeze=False)
    for ax, e in zip(axes[:, 0], entries):
        r, t = rig.world(e['bone'])
        loc = (tris - t) @ r  # every triangle in the part bone's space
        keep = e['keep']
        order = np.argsort(-loc[:, :, 1].mean(1))
        col = np.where(keep[order], 'tab:blue', 'lightgray')
        ax.add_collection(PolyCollection(loc[order][:, :, [0, 2]], facecolors=col, edgecolors='none', alpha=.55))
        o, f = e['outline'], e['fill']
        loop = np.vstack([o, o[:1]])
        ax.plot(loop[:, 0], loop[:, 2], '-', color='orange', lw=2)
        ax.scatter(o[:, 0], o[:, 2], c=np.arange(len(o)), cmap='autumn', s=50, zorder=5, edgecolors='k')
        ax.annotate('0', (o[0, 0], o[0, 2]), fontsize=12, color='red')
        ax.scatter(f[:, 0], f[:, 2], c='lime', marker='^', s=45, zorder=5, edgecolors='k')
        ax.plot(*e['muzzle_point'][[0, 2]], 'o', color='red', ms=16, mfc='none', mew=3)
        ax.plot(*e['carrier_offset'][[0, 2]], 'P', color='purple', ms=14)
        ax.set_title(f"{base} part={e['part']} silencer={e['silencer']} bone={rig.names[e['bone']]} "
                     f"carrier={e['carrier']} muzzle={e['muzzle']}  (red ring = muzzle, purple + = carrier, "
                     f"orange = outline CP6.., triangles = fill CP30..)", fontsize=9)
        ax.set_aspect('equal'); ax.autoscale(); ax.grid(alpha=.3)
    plt.tight_layout(); plt.savefig(Path(png_dir) / f'{base}.png', dpi=60); plt.close(fig)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('glb_root', type=Path)
    ap.add_argument('--png', type=Path)
    args = ap.parse_args()
    if args.png:
        args.png.mkdir(parents=True, exist_ok=True)
    pak = str(CS2 / 'pak01_dir.vpk')
    names = sorted(k for k in vpk.entries(pak) if k.startswith('weapons/models/') and k.endswith('.vmdl_c')
                   and '/weapon_' in k and k.split('/')[-1].split('_')[1] in ('rif', 'snip', 'smg', 'pist', 'mach', 'shot')
                   and not k.endswith('_mag.vmdl_c') and '_ag2' not in k and 'dropped' not in k)
    rows = []
    for rel in names:
        base = rel.split('/')[-1][:-len('.vmdl_c')]
        text = dump(rel)
        rig, atts = Rig(text), attachments(text)
        tris, bones = triangles(args.glb_root / rel.replace('.vmdl_c', '.glb'))
        if 'weapon_r' in rig.names and 'weapon_l' in rig.names:  # dual berettas
            parts = [(rig.names.index('weapon_r'), 'muzzle_flash'), (rig.names.index('weapon_l'), 'muzzle_flash2')]
        else:
            parts = [(rig.names.index('weapon_offset') if 'weapon_offset' in rig.names else 0, None)]
        silenced = 'silencer' in rig.names and 'muzzle_flash2' in atts
        entries = []
        rng = np.random.default_rng(7)
        for part, (bone, muzzle) in enumerate(parts):
            bone_name = rig.names[bone]
            own = descendants(rig, bone)
            allowed = {rig.names[i] for i in own if not DROP.match(rig.names[i])}
            if bone_name == 'weapon_offset':
                allowed.add(rig.names[0])  # a few triangles ride the root (g3sg1)
            carrier = next((a for a in CARRIERS if a in atts and atts[a][0] == bone_name), None)
            if carrier is None:
                print(base, part, 'NO carrier on', bone_name); continue
            r, t = rig.world(bone)
            variants = [(1, 'muzzle_flash2', True), (0, 'muzzle_flash', False)] if silenced else [(-1, muzzle or 'muzzle_flash', True)]
            for flag, mz, with_silencer in variants:
                ok = allowed if with_silencer else allowed - {'silencer'}
                keep = np.array([bn in ok for bn in bones])
                loc = (samples(tris[keep], rng) - t) @ r
                _, c_off0, _ = atts[carrier]
                o, f = body_sets(loc, rng, c_off0[0] - 4.0 if carrier == 'weapon_holster_center' else -1e9)
                mz_bone, mz_off, _ = atts[mz]
                mr, mt = rig.world(rig.names.index(mz_bone))
                mpt = ((mr @ np.array(mz_off) + mt) - t) @ r
                _, c_off, c_rot = atts[carrier]
                e = dict(part=part, silencer=flag, bone=bone, carrier=carrier, carrier_offset=np.array(c_off),
                         carrier_rot=c_rot, muzzle=mz, muzzle_point=mpt, outline=o, fill=f, keep=keep)
                entries.append(e)
                print(base, part, flag, bone_name, carrier, mz, np.round(mpt, 2), 'span', np.round(np.ptp(o, 0), 1))
                rows.append(f'{TAB}{TAB}{{ "{base}", {part}, {flag}, "{mz}", {{ {mpt[0]:.3f}f, {mpt[1]:.3f}f, {mpt[2]:.3f}f }},{NL}'
                            f'{TAB}{TAB}{TAB}{{ 0, {bone}, {{ {fmt(o)} }},{NL}{TAB}{TAB}{TAB}{TAB}{{ {fmt(f)} }} }},{NL}'
                            f'{TAB}{TAB}{TAB}{{ 0, {bone}, "{carrier}", {{ {f6(c_off)} }}, {{ {f6(c_rot)} }} }} }}, // {bone_name}')
        if args.png and entries:
            render(args.png, base, entries, tris, bones, rig)
    lines = [
        '#pragma once',
        '// Generated by tools/skinfx/gun_outlines.py. Do not edit.',
        '// Per gun part (model file name without _ag2; dual berettas = 2 parts), in the space of the bone the',
        '// gun is skinned to (weapon_offset; weapon_r / weapon_l on the elites):',
        '//   body.outline = 24 points in order around the side silhouette, pushed 0.15 out (CP6..29)',
        '//   body.fill    = middle of every outline segment, same push (CP30..53)',
        '//   carrier      = attachment on that bone the CPs are bound to (engine bound, no lag)',
        '//   muzzle       = muzzle attachment (bound with identity offset) + its point in bone space',
        '// silencer: -1 = any, 1 = silencer on (muzzle_flash2 = silencer tip), 0 = silencer off.',
        '#include <string_view>',
        '#include <core/features/changer/skin_effects_blades.hpp>',
        '#include <core/features/changer/skin_effects_blade_attachments.hpp>', '',
        'namespace features::changer::skin_effect_gun_outlines {', '',
        f'{TAB}struct gun',
        f'{TAB}{{',
        f'{TAB}{TAB}std::string_view model;',
        f'{TAB}{TAB}int part;',
        f'{TAB}{TAB}int silencer;',
        f'{TAB}{TAB}const char* muzzle;',
        f'{TAB}{TAB}float muzzle_point[ 3 ];',
        f'{TAB}{TAB}skin_effect_blades::blade body;',
        f'{TAB}{TAB}skin_effect_blade_attachments::attachment carrier;',
        f'{TAB}}};', '',
        f'{TAB}inline constexpr gun k_guns[ ]{{', *rows, f'{TAB}}};', '',
        f'{TAB}// up to 2 parts per gun (dual berettas) for this silencer state; returns how many were written',
        f'{TAB}inline int find( std::string_view model, bool silencer_on, const gun* ( &out )[ 2 ] )',
        f'{TAB}{{',
        f'{TAB}{TAB}auto count{{ 0 }};',
        f'{TAB}{TAB}for ( const auto& g : k_guns )',
        f'{TAB}{TAB}{TAB}if ( g.model == model && ( g.silencer < 0 || ( g.silencer == 1 ) == silencer_on ) && count < 2 ) out[ count++ ] = &g;',
        f'{TAB}{TAB}return count;',
        f'{TAB}}}', '',
        f'{TAB}[[nodiscard]] inline bool has_silencer( std::string_view model )',
        f'{TAB}{{',
        f'{TAB}{TAB}for ( const auto& g : k_guns ) if ( g.model == model && g.silencer >= 0 ) return true;',
        f'{TAB}{TAB}return false;',
        f'{TAB}}}', '',
        '} // namespace features::changer::skin_effect_gun_outlines', '']
    out = Path(__file__).resolve().parent / '../../project/core/features/changer/skin_effects_gun_outlines.hpp'
    out.resolve().write_text(NL.join(lines), encoding='utf-8')
    print('wrote', out.resolve(), len(rows), 'entries')


if __name__ == '__main__':
    main()
