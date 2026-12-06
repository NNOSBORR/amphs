"""Review: glow coverage (UV mask mapped back on the mesh) + particle points of skin_effects_blades.hpp.
usage: python review.py <glbdir> <outdir> knife1,knife2 [hpp]"""
import re, sys
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw
sys.path.insert(0, r'C:\Users\mahir\source\repos\ImGuiMenu-s\amphs.club\cs2\amphs\tools\skinfx')
import blade_glow as bg
from blade_points import DEFS
from vmdl_rig import Rig, dump

HPP = Path(r'C:\Users\mahir\source\repos\ImGuiMenu-s\amphs.club\cs2\amphs\project\core\features\changer\skin_effects_blades.hpp')


def load_hpp(path):
    out = {}
    for line in Path(path).read_text().splitlines():
        m = re.match(r'\s*\{ (\d+), (\d+), \{', line)
        if not m:
            continue
        tr = np.array([list(map(float, re.findall(r'-?[\d.]+', g))) for g in re.findall(r'\{ (-?[\d.]+f, -?[\d.]+f, -?[\d.]+f) \}', line)])
        out.setdefault(int(m.group(1)), []).append((int(m.group(2)), tr[:24], tr[24:48]))
    return out


def render(d, tex_cov, sets, rig, W=1100, H=520):
    tris = d['tris']; uvs = d['uvs']
    allp = tris.reshape(-1, 3)
    lo = allp[:, [0, 2]].min(0) - 0.3; hi = allp[:, [0, 2]].max(0) + 0.3
    scale = min(W / (hi[0] - lo[0]), H / (hi[1] - lo[1]))
    w = int((hi[0] - lo[0]) * scale); h = int((hi[1] - lo[1]) * scale)
    nrm = np.cross(tris[:, 1] - tris[:, 0], tris[:, 2] - tris[:, 0])
    nrm /= np.maximum(np.linalg.norm(nrm, axis=1, keepdims=True), 1e-9)
    attrs = np.concatenate([uvs, np.repeat(nrm[:, None, :], 3, 1)], -1).astype(np.float32)
    proj = lambda p: np.stack([(p[..., 0] - lo[0]) * scale, h - (p[..., 2] - lo[1]) * scale], -1)
    p2 = proj(tris)
    views = []
    for side in (1, -1):
        img, mk, _ = bg.raster(p2, attrs, w, h, depth=-side * tris[:, :, 1])
        cv = bg.bilinear(tex_cov, img[..., :2]) * mk
        shade = np.abs(img[..., 3 + 1]) * 0.5 + 0.25
        base = np.where(mk, shade, 0.05)
        rgb = np.stack([np.clip(base + cv * 0.6, 0, 1), base * (1 - cv * 0.5), base * (1 - cv * 0.5)], -1)
        im = Image.fromarray((rgb * 255).astype(np.uint8))
        dr = ImageDraw.Draw(im)
        for bone, o, f in sets:
            rb, tb = rig.world(bone)
            om = o @ rb.T + tb; fm = f @ rb.T + tb
            po = proj(om); pf = proj(fm)
            for i in range(len(po)):
                a, b = po[i], po[(i + 1) % len(po)]
                dr.line([tuple(a), tuple(b)], fill=(0, 255, 255) if i < len(po) - 1 else (255, 0, 255), width=2)
            for i, q in enumerate(po):
                dr.ellipse([q[0] - 4, q[1] - 4, q[0] + 4, q[1] + 4], fill=(0, 255, 0))
                dr.text((q[0] + 5, q[1] - 5), str(i), fill=(200, 255, 200))
            for q in pf:
                dr.ellipse([q[0] - 3, q[1] - 3, q[0] + 3, q[1] + 3], fill=(255, 255, 0))
        views.append(im if side > 0 else im)
    out = Image.new('RGB', (w, 2 * h + 4), (0, 0, 0))
    out.paste(views[0], (0, 0)); out.paste(views[1], (0, h + 4))
    return out


def main():
    glb = Path(sys.argv[1]) / 'weapons/models/knife'
    outdir = Path(sys.argv[2]); outdir.mkdir(parents=True, exist_ok=True)
    names = sys.argv[3].split(',')
    table = load_hpp(sys.argv[4] if len(sys.argv) > 4 else HPP)
    for name in names:
        d = bg.knife_fields(name, glb)
        c = bg.compact(d)
        n, _, _ = bg.scan_dir(d['fits'])
        tex = bg.finalize(c, n)
        cov = bg.q8(tex['cov']).astype(np.float32) / 255
        rig = Rig(dump(f'weapons/models/knife/knife_{name}/weapon_knife_{name}.vmdl_c'))
        im = render(d, cov, table.get(DEFS[name], []), rig)
        ImageDraw.Draw(im).text((6, 6), name, fill=(255, 255, 0))
        im.save(outdir / f'{name}.png')
        print(name, 'ok')


if __name__ == '__main__':
    main()
