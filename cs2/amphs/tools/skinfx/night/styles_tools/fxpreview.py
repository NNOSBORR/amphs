"""Rough offline preview of the blade styles over the real knife mesh (bone space, side view).
Approximates ropes/sprites of generate.py at screen-like scale (~55 px per unit, the size of a knife
blade in first person at 1080p). NOT the engine: no bloom pass, no exact blending; it is meant to
check sizes/proportions/density against the blade.
usage: fxpreview.py <out.png> <knife name> <color r,g,b> <style> [style...]
"""
import os, sys, math, json
import numpy as np
from PIL import Image, ImageFilter, ImageDraw
TOOLS = r'C:\Users\mahir\source\repos\ImGuiMenu-s\amphs.club\cs2\amphs\tools'
sys.path.insert(0, os.path.join(TOOLS, 'skinfx'))
sys.path.insert(0, os.path.join(TOOLS, 'material_thumbs'))
os.chdir(os.path.join(TOOLS, 'skinfx'))
import generate as G
import blade_points as BP
from vmdl_rig import Rig, dump
import vpk, vtex

# knife glbs WITH skin (export command in blade_points.py docstring); override with KNIFE_GLB
GLB = os.environ.get('KNIFE_GLB') or r'C:\Users\mahir\AppData\Local\Temp\claude\C--Users-mahir\4a8094e4-eb04-4420-a7a5-3a6de78e3f1d\scratchpad\glbskin\weapons\models\knife'
SCR = os.environ.get('TEMP', os.path.dirname(os.path.abspath(__file__)))
PX = 55.0
_tex = {}
_pak = None


def texture(path):
    global _pak
    if path in _tex:
        return _tex[path]
    d = os.path.join(vpk.CS2, 'pak01_dir.vpk')
    if _pak is None:
        _pak = vpk.entries(d)
    key = path.replace('.vtex', '.vtex_c')
    data = vpk.extract(d, _pak[key])
    p = os.path.join(SCR, '_tex.png')
    vtex.decode(data, p, 256)
    im = np.asarray(Image.open(p).convert('RGBA')).astype(np.float32) / 255.0
    rgb, a = im[..., :3], im[..., 3:4]
    # additive particles: rgb * alpha (grayscale beams carry the shape in alpha or in rgb)
    t = rgb * a if a.min() < 0.98 else rgb
    _tex[path] = t.mean(axis=2)  # luminance mask (tinted by the particle color)
    return _tex[path]


def blade_data(name):
    table = open(os.path.join(TOOLS, r'..\project\core\features\changer\skin_effects_blades.hpp')).read()
    did = BP.DEFS[name]
    import re
    rows = [l for l in table.splitlines() if l.strip().startswith(f'{{ {did},')]
    row = rows[0]
    bone = int(row.split(',')[1])
    nums = list(map(float, re.findall(r'(-?\d+\.\d+)f', row)))
    pts = np.array(nums).reshape(-1, 3)
    return bone, pts[:24], pts[24:48]


def mesh(name, bone):
    tris = BP.triangles(__import__('pathlib').Path(GLB) / f'knife_{name}/weapon_knife_{name}.glb')
    rig = Rig(dump(f'weapons/models/knife/knife_{name}/weapon_knife_{name}.vmdl_c'))
    rb, tb = rig.world(bone)
    return (tris - tb) @ rb


def inp(v, t, pos=None, rng=None):
    """evaluate a generate.py float input (subset)"""
    if not isinstance(v, dict):
        return float(v)
    ty = v.get('m_nType')
    if ty == 'PF_TYPE_LITERAL':
        return v['m_flLiteralValue']
    if ty == 'PF_TYPE_CONTROL_POINT_COMPONENT':
        cpv = {3: 1.0, 4: 1.0}.get(v['m_nControlPoint'], 0.0)
        return cpv * v.get('m_flMultFactor', 1.0)
    if ty == 'PF_TYPE_RANDOM_UNIFORM':
        x = rng.uniform(v.get('m_flRandomMin', 0), v.get('m_flRandomMax', 1))
        if v.get('m_nMapType') == 'PF_MAP_TYPE_NOTCHED':
            return v['m_flNotchedOutputInside'] if v['m_flNotchedRangeMin'] <= x <= v['m_flNotchedRangeMax'] else v['m_flNotchedOutputOutside']
        return x
    if ty == 'PF_TYPE_PARTICLE_NOISE':
        s = v['m_flNoiseScale']; r = v['m_vecNoiseOffsetRate']
        q = pos * s + np.array(r) * t * s
        n = (math.sin(q[0] * 2.1 + q[1] * 1.3) * math.sin(q[2] * 1.7 - q[0] * .9) + 1) / 2
        return v['m_flNoiseOutputMin'] + (v['m_flNoiseOutputMax'] - v['m_flNoiseOutputMin']) * n
    if ty in ('PF_TYPE_COLLECTION_AGE', 'PF_TYPE_PARTICLE_FLOAT'):
        x = t if ty == 'PF_TYPE_COLLECTION_AGE' else pos  # pos = scratch value here
        if v.get('m_nMapType') == 'PF_MAP_TYPE_CURVE':
            sp = v['m_Curve']['m_spline']; xs = [p['x'] for p in sp]; ys = [p['y'] for p in sp]
            x = xs[0] + (x - xs[0]) % (xs[-1] - xs[0])
            return float(np.interp(x, xs, ys))
        if v.get('m_nMapType') == 'PF_MAP_TYPE_REMAP':
            i0, i1, o0, o1 = v['m_flInput0'], v['m_flInput1'], v['m_flOutput0'], v['m_flOutput1']
            f = ((x - i0) / (i1 - i0)) % 1.0 if v.get('m_nInputMode') == 'PF_INPUT_MODE_LOOPED' else min(max((x - i0) / (i1 - i0), 0), 1)
            return o0 + (o1 - o0) * f
    return 1.0


def gradient(stops, f):
    f = f % 1.0
    ps = [s['m_flPosition'] for s in stops]; cs = np.array([s['m_Color'][:3] for s in stops], float) / 255
    return np.array([np.interp(f, ps, cs[:, k]) for k in range(3)])


def particles(sysdef, outline, fill, t, color, rng):
    """approximate live particle set of a blade system at time t: list of dicts pos/radius/alpha/color"""
    inits = sysdef['m_Initializers']; em = sysdef['m_Emitters'][0]
    rate = inp(em['m_flEmitRate'], t)
    cps = None; life = (.1, .1); rad = (.5, .5); alpha = (1, 1); jit = 0.0
    for op in inits:
        c = op['_class']
        if c == 'C_INIT_CreateFromCPs':
            n = op['m_nMaxCP'] - op['m_nMinCP'] + 1
            allp = np.vstack([outline, fill])
            cps = allp[op['m_nMinCP'] - 6: op['m_nMinCP'] - 6 + n]
        elif c == 'C_INIT_PositionOffset':
            jit = op['m_OffsetMax']['m_vLiteralValue'][0]
    for op in inits:
        if op['_class'] == 'C_INIT_InitFloat' and op['m_InputValue'].get('m_nType') == 'PF_TYPE_RANDOM_UNIFORM' and 'm_nMapType' not in op['m_InputValue']:
            lo, hi = op['m_InputValue']['m_flRandomMin'], op['m_InputValue']['m_flRandomMax']
            f = op.get('m_nOutputField', 3)
            if f == 1: life = (lo, hi)
            elif f == 3: rad = (lo, hi)
            elif f == 7: alpha = (lo, hi)
    mean_life = sum(life) / 2
    count = int(min(rate * mean_life, sysdef['m_nMaxParticles']))
    out = []
    has_vel = [op for op in inits if op['_class'] == 'C_INIT_VelocityRandom']
    grav = [op for op in sysdef['m_Operators'] if op['_class'] == 'C_OP_BasicMovement']
    for k in range(count):
        age = rng.uniform(0, mean_life)
        born = t - age
        i = k % len(cps)
        p = cps[i] + rng.uniform(-jit, jit, 3)
        if has_vel:
            lo = np.array(has_vel[0]['m_LocalCoordinateSystemSpeedMin']['m_vLiteralValue'])
            hi = np.array(has_vel[0]['m_LocalCoordinateSystemSpeedMax']['m_vLiteralValue'])
            v = rng.uniform(lo, hi)
            g = np.array(grav[0]['m_Gravity']['m_vLiteralValue']) if grav else 0
            # bone space: world up ~ +Z of the blade in this side view (approximation)
            p = p + (v * age + .5 * g * age * age)[[0, 1, 2]] * np.array([1, 1, 1])
        d = {'pos': p, 'r': rng.uniform(*rad), 'a': rng.uniform(*alpha), 'col': np.array(color, float) / 255, 'i': i, 'loop': k // len(cps), 'agef': age / mean_life}
        for op in inits:
            c = op['_class']
            if c == 'C_INIT_InitFloat' and (op['m_InputValue'].get('m_nType') != 'PF_TYPE_RANDOM_UNIFORM' or 'm_nMapType' in op['m_InputValue']):
                val = inp(op['m_InputValue'], born, p, rng)
                if op.get('m_nOutputField') == 7: d['a'] = val
            elif c == 'C_INIT_DistanceToCPInit':
                dist = float(np.linalg.norm(p))
                i0, i1 = inp(op['m_flInputMin'], born), inp(op['m_flInputMax'], born)
                o0, o1 = inp(op['m_flOutputMin'], born), inp(op['m_flOutputMax'], born)
                f = min(max((dist - i0) / (i1 - i0), 0), 1)
                val = o0 + (o1 - o0) * f
                fld = op['m_nFieldOutput']
                if fld == 7:
                    d['a'] = d['a'] * val if op.get('m_nSetMethod') == 'PARTICLE_SET_SCALE_CURRENT_VALUE' else val
                else:
                    d['scratch'] = val
            elif c == 'C_INIT_InitVec':
                fi = op['m_InputValue']['m_FloatInterp']
                x = inp(fi, born, d.get('scratch', 0.0), rng)
                d['col'] = gradient(op['m_InputValue']['m_Gradient']['m_Stops'], x)
        for op in sysdef['m_Operators']:
            if op['_class'] == 'C_OP_SetFloat' and op['m_nOutputField'] == 3:
                d['r'] *= inp(op['m_InputValue'], t)
            if op['_class'] == 'C_OP_InterpolateRadius':
                d['r'] *= op['m_flStartScale'] + (op['m_flEndScale'] - op['m_flStartScale']) * d['agef']
            if op['_class'] == 'C_OP_FadeOutSimple':
                fo = op['m_flFadeOutTime']
                if d['agef'] > 1 - fo: d['a'] *= (1 - d['agef']) / fo
        out.append(d)
    return out


def to_px(p, origin):
    return np.array([origin[0] + p[0] * PX, origin[1] - p[2] * PX])


def draw_rope(acc, parts, rnd, t, origin, nloop_pts):
    tex = texture(rnd['m_vecTexturesInput'][0]['m_hTexture'])
    th, tw = tex.shape
    width = inp(rnd['m_flRadiusScale'], t)
    vworld = inp(rnd.get('m_flTextureVWorldSize', 1), t); vs = inp(rnd.get('m_flTextureVScrollRate', 0), t)
    ob = inp(rnd.get('m_flOverbrightFactor', 1), t); al = inp(rnd.get('m_flAlphaScale', 1), t)
    cs = np.array(rnd['m_vecColorScale']['m_vLiteralValue']) if 'm_vecColorScale' in rnd else np.ones(3)
    blend_alpha = rnd.get('m_nOutputBlendMode') == 'PARTICLE_OUTPUT_BLEND_MODE_ALPHA'
    H, W, _ = acc.shape
    yy, xx = np.mgrid[0:H, 0:W].astype(np.float32)
    # rope = consecutive particles; order = creation order (loop-major)
    seq = sorted(parts, key=lambda d: (d['loop'], d['i']))
    arc = 0.0
    for a, b in zip(seq[:-1], seq[1:]):
        pa, pb = to_px(a['pos'], origin), to_px(b['pos'], origin)
        seg = pb - pa; L = np.linalg.norm(seg)
        if L < 1e-3 or L > 6 * PX:
            continue
        ra, rb_ = a['r'] * width * PX, b['r'] * width * PX
        rmax = max(ra, rb_) + 1
        x0, x1 = int(max(min(pa[0], pb[0]) - rmax, 0)), int(min(max(pa[0], pb[0]) + rmax, W - 1))
        y0, y1 = int(max(min(pa[1], pb[1]) - rmax, 0)), int(min(max(pa[1], pb[1]) + rmax, H - 1))
        if x1 <= x0 or y1 <= y0:
            continue
        X, Y = xx[y0:y1, x0:x1], yy[y0:y1, x0:x1]
        dirv = seg / L; nrm = np.array([-dirv[1], dirv[0]])
        s = np.clip(((X - pa[0]) * dirv[0] + (Y - pa[1]) * dirv[1]) / L, 0, 1)
        side = (X - pa[0]) * nrm[0] + (Y - pa[1]) * nrm[1]
        r = ra + (rb_ - ra) * s
        u = 0.5 + side / (2 * np.maximum(r, 1e-3))
        inside = (u >= 0) & (u <= 1) & ((X - pa[0]) * dirv[0] + (Y - pa[1]) * dirv[1] >= -0.5) & ((X - pa[0]) * dirv[0] + (Y - pa[1]) * dirv[1] <= L + 0.5)
        v = ((arc + s * L / PX) / vworld + vs * t / vworld) % 1.0
        ti = np.clip((v * (th - 1)).astype(int), 0, th - 1); tj = np.clip((u * (tw - 1)).astype(int), 0, tw - 1)
        m = tex[ti, tj] * inside
        alpha = (a['a'] + (b['a'] - a['a']) * s) * al
        col = (a['col'] + (b['col'] - a['col']) * s[..., None]) * cs
        if blend_alpha:
            k = np.clip(m * alpha, 0, 1)[..., None] * 0.5  # overlapping loops
            acc[y0:y1, x0:x1] = acc[y0:y1, x0:x1] * (1 - k) + col * k
        else:
            acc[y0:y1, x0:x1] += col * (m * alpha * ob)[..., None] * 0.35
        arc += L / PX


def draw_sprites(acc, parts, rnd, t, origin):
    tex = texture(rnd['m_vecTexturesInput'][0]['m_hTexture'])
    scale = inp(rnd['m_flRadiusScale'], t)
    ob = inp(rnd.get('m_flOverbrightFactor', 1), t); al = inp(rnd.get('m_flAlphaScale', 1), t)
    cs = np.array(rnd['m_vecColorScale']['m_vLiteralValue']) if 'm_vecColorScale' in rnd else np.ones(3)
    blend_alpha = rnd.get('m_nOutputBlendMode') == 'PARTICLE_OUTPUT_BLEND_MODE_ALPHA'
    H, W, _ = acc.shape
    timg = Image.fromarray((np.clip(tex, 0, 1) * 255).astype(np.uint8))
    for d in parts:
        r = d['r'] * scale * PX
        if r < 0.7:
            continue
        size = max(int(2 * r), 2)
        st = np.asarray(timg.resize((size, size))).astype(np.float32) / 255
        c = to_px(d['pos'], origin).astype(int) - size // 2
        x0, y0 = max(c[0], 0), max(c[1], 0); x1, y1 = min(c[0] + size, W), min(c[1] + size, H)
        if x1 <= x0 or y1 <= y0:
            continue
        sub = st[y0 - c[1]:y1 - c[1], x0 - c[0]:x1 - c[0]]
        if blend_alpha:
            k = np.clip(sub * d['a'] * al, 0, 1)[..., None]
            acc[y0:y1, x0:x1] = acc[y0:y1, x0:x1] * (1 - k) + d['col'] * cs * k
        else:
            acc[y0:y1, x0:x1] += (d['col'] * cs) * (sub * d['a'] * al * ob)[..., None] * 0.35


def render(knife, color, style, t=0.4, seed=1, size=(720, 520)):
    bone, outline, fill = blade_data(knife)
    tris = mesh(knife, bone)
    W, H = size
    ext = np.vstack([outline, fill])
    cx, cz = (ext[:, 0].min() + ext[:, 0].max()) / 2, (ext[:, 2].min() + ext[:, 2].max()) / 2
    origin = (W / 2 - cx * PX, H / 2 + cz * PX)
    # background (dark street-ish gray) + knife mesh
    bg = Image.new('RGB', (W, H), (52, 56, 62)); dr = ImageDraw.Draw(bg)
    order = np.argsort(tris[:, :, 1].mean(1))
    for tri in tris[order]:
        n = np.cross(tri[1] - tri[0], tri[2] - tri[0]); n = n / (np.linalg.norm(n) + 1e-9)
        shade = int(40 + 60 * abs(n[1]))
        dr.polygon([tuple(to_px(p, origin)) for p in tri], fill=(shade, shade, shade + 4))
    acc = np.asarray(bg).astype(np.float32) / 255
    rng = np.random.default_rng(seed)
    effs = dict(G.EFFECTS)
    main = effs[f'{style}_blade']
    systems = [main] + [effs[f'{style}_blade_c{i}'] for i in range(len(main.get('m_Children', [])))]
    if style in ('aura', 'plasma'):
        systems = [effs['glow_blade']] + systems
    bloom = np.zeros_like(acc)
    for sd in systems:
        parts = particles(sd, outline, fill, t, color, rng)
        for rnd in sd['m_Renderers']:
            target = bloom if rnd.get('m_bOnlyRenderInEffectsBloomPass') else acc
            if rnd['_class'] == 'C_OP_RenderRopes':
                draw_rope(target, parts, rnd, t, origin, 24)
            elif rnd['_class'] in ('C_OP_RenderSprites', 'C_OP_RenderTrails'):
                draw_sprites(target, parts, rnd, t, origin)
    # bloom: blur the bloom-only layer + a bit of the bright part
    bl = np.clip(bloom + np.clip(acc - 0.9, 0, None) * .5, 0, 4)
    bimg = Image.fromarray((np.clip(bl / 4, 0, 1) * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(9))
    acc = acc + np.asarray(bimg).astype(np.float32) / 255 * 2.0
    out = 1 - np.exp(-acc * 1.25)
    return Image.fromarray((np.clip(out, 0, 1) * 255).astype(np.uint8))


if __name__ == '__main__':
    out, knife, color = sys.argv[1], sys.argv[2], tuple(map(int, sys.argv[3].split(',')))
    styles = sys.argv[4:]
    ts = [0.15, 0.55, 0.95]
    tiles = []
    for s in styles:
        row = [render(knife, color, s, t=t, seed=i + 3) for i, t in enumerate(ts)]
        tiles.append(row)
    w, h = tiles[0][0].size
    sheet = Image.new('RGB', (w * len(ts), (h + 18) * len(styles)), (0, 0, 0))
    dd = ImageDraw.Draw(sheet)
    for r, row in enumerate(tiles):
        for c, im in enumerate(row):
            sheet.paste(im, (c * w, r * (h + 18) + 18))
        dd.text((4, r * (h + 18) + 3), f'{styles[r]}  ({knife})  t={ts}', fill=(255, 255, 255))
    sheet.save(out)
    print('saved', out)
