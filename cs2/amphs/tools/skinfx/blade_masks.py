"""Blade UV masks of every stock knife (white = blade) for the material blade glow.

The knife is a single draw call / material, but in every knife the blade is a separate UV island,
so a per-knife mask in UV space lets an additive overlay (csgo_effects g_tMask1) light the blade only.

Usage (same skinned glb export as blade_points.py):
  python blade_masks.py <glb export dir> [size]
Writes content/materials/chams/amphs_blade_<knife>.png + .vtex (compiled by build_masks.ps1)
and a review sheet content/materials/chams/blade_masks_sheet.png.

Blade triangles: folding knives -> skinned to the 'blade' bone; shadow daggers -> skinned to
weapon_r/weapon_l and x > 0.3 in that bone space; others -> centroid on the blade side (z > 2,
outside 2.2 of the grip) and in a thin part of the mesh (local thickness < 0.32).
"""
import json, struct, sys
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw, ImageFilter
from scipy.spatial import cKDTree
from vmdl_rig import Rig, dump
from blade_points import DEFS, THICK

ROOT = Path(__file__).resolve().parent
OUT = ROOT / 'content/materials/chams'


def mesh(path):
    """triangles (n,3,3), uv (n,3,2), dominant skin bone name per triangle"""
    d = path.read_bytes(); n = struct.unpack('<I', d[12:16])[0]; js = json.loads(d[20:20 + n])
    off = 20 + n; size = struct.unpack('<I', d[off:off + 4])[0]; b = d[off + 8:off + 8 + size]

    def acc(i, dt, comp):
        a = js['accessors'][i]; v = js['bufferViews'][a['bufferView']]
        o = v.get('byteOffset', 0) + a.get('byteOffset', 0); st = v.get('byteStride', 0)
        if st and st != np.dtype(dt).itemsize * comp:
            return np.array([np.frombuffer(b, dtype=dt, count=comp, offset=o + k * st) for k in range(a['count'])])
        return np.frombuffer(b, dtype=dt, count=a['count'] * comp, offset=o).reshape(-1, comp)

    joints = js['skins'][0]['joints'] if js.get('skins') else None
    tris, uvs, bones = [], [], []
    for m in js['meshes']:
        for pr in m['primitives']:
            p = acc(pr['attributes']['POSITION'], np.float32, 3).astype(float)
            uv = acc(pr['attributes']['TEXCOORD_0'], np.float32, 2).astype(float)
            ia = js['accessors'][pr['indices']]
            idx = acc(pr['indices'], {5123: np.uint16, 5125: np.uint32}[ia['componentType']], 1).reshape(-1, 3)
            tris.append(p[idx]); uvs.append(uv[idx])
            if joints and 'JOINTS_0' in pr['attributes']:
                ja = js['accessors'][pr['attributes']['JOINTS_0']]
                j = acc(pr['attributes']['JOINTS_0'], {5121: np.uint8, 5123: np.uint16}[ja['componentType']], 4)
                w = acc(pr['attributes']['WEIGHTS_0'], np.float32, 4)
                dom = j[np.arange(len(j)), np.argmax(w, axis=1)]
                names = np.array([js['nodes'][joints[k]]['name'] for k in range(len(joints))], dtype=object)
                bones.append(names[dom[idx[:, 0]]])
            else:
                bones.append(np.array([None] * len(idx), dtype=object))
    return np.concatenate(tris), np.concatenate(uvs), np.concatenate(bones)


def blade_triangles(name, tris, bones, rig):
    c = tris.mean(axis=1)
    if name == 'push':
        sel = np.zeros(len(tris), bool)
        for me in ('weapon_r', 'weapon_l'):
            r, t = rig.world(rig.names.index(me))
            local = (c - t) @ r
            sel |= (bones == me) & (local[:, 0] > 0.3)
        return sel
    if (bones == 'blade').any():
        return bones == 'blade'
    # thickness of the mesh around each triangle centroid (vertices within 0.45 in x/z)
    v = tris.reshape(-1, 3)
    tree = cKDTree(v[:, [0, 2]])
    thick = np.array([np.ptp(v[nb, 1]) if nb else 1.0 for nb in tree.query_ball_point(c[:, [0, 2]], 0.45)])
    return (thick < THICK.get(name, 0.32)) & (c[:, 2] > 2.0) & (np.linalg.norm(c[:, [0, 2]], axis=1) > 2.2)


def rasterize(uvs, size):
    img = Image.new('L', (size, size), 0); d = ImageDraw.Draw(img)
    for tri in uvs:
        d.polygon([(float(u * size), float(v * size)) for u, v in tri], fill=255)
    # grow a little past the island border (texture filtering / mips), then soften
    img = img.filter(ImageFilter.MaxFilter(5)).filter(ImageFilter.GaussianBlur(1.2))
    return img


VTEX = '''<!-- dmx encoding keyvalues2_noids 1 format vtex 1 -->
"CDmeVtex"
{{
	"m_inputTextureArray" "element_array"
	[
		"CDmeInputTexture"
		{{
			"m_name" "string" "SheetTexture"
			"m_fileName" "string" "materials/chams/{name}.png"
			"m_colorSpace" "string" "linear"
			"m_typeString" "string" "2D"
			"m_imageProcessorArray" "element_array"
			[
			]
		}}
	]
	"m_outputTypeString" "string" "2D"
	"m_outputFormat" "string" "RGBA8888"
	"m_outputClearColor" "vector4" "0 0 0 0"
	"m_nOutputMinDimension" "int" "0"
	"m_nOutputMaxDimension" "int" "{size}"
	"m_textureOutputChannelArray" "element_array"
	[
		"CDmeTextureOutputChannel"
		{{
			"m_inputTextureArray" "string_array"
			[
				"SheetTexture"
			]
			"m_srcChannels" "string" "rgba"
			"m_dstChannels" "string" "rgba"
			"m_mipAlgorithm" "CDmeImageProcessor"
			{{
				"m_algorithm" "string" "Box"
				"m_stringArg" "string" ""
				"m_vFloat4Arg" "vector4" "0 0 0 0"
			}}
			"m_outputColorSpace" "string" "linear"
		}}
	]
}}
'''


def main():
    src = Path(sys.argv[1]) / 'weapons/models/knife'
    size = int(sys.argv[2]) if len(sys.argv) > 2 else 512
    OUT.mkdir(parents=True, exist_ok=True)
    sheet = []
    for name in DEFS:
        tris, uvs, bones = mesh(src / f'knife_{name}/weapon_knife_{name}.glb')
        rig = Rig(dump(f'weapons/models/knife/knife_{name}/weapon_knife_{name}.vmdl_c'))
        sel = blade_triangles(name, tris, bones, rig)
        mask = rasterize(uvs[sel], size)
        base = f'amphs_blade_{name}'
        mask.convert('RGBA').save(OUT / f'{base}.png')
        (OUT / f'{base}.vtex').write_text(VTEX.format(name=base, size=size), encoding='utf-8')
        # review: blade islands white over the full UV layout in gray
        review = Image.new('RGB', (256, 256), (25, 25, 30)); rd = ImageDraw.Draw(review)
        for tri in uvs:
            rd.polygon([(float(u * 256), float(v * 256)) for u, v in tri], outline=(90, 90, 100))
        review.paste((255, 255, 255), mask=mask.resize((256, 256)))
        ImageDraw.Draw(review).text((4, 4), f'{name} {sel.sum()}/{len(sel)}', fill=(255, 200, 0))
        sheet.append(review)
        print(name, 'blade tris', int(sel.sum()), 'of', len(sel))
    cols = 6
    out = Image.new('RGB', (256 * cols, 256 * ((len(sheet) + cols - 1) // cols)))
    for i, im in enumerate(sheet):
        out.paste(im, ((i % cols) * 256, (i // cols) * 256))
    out.save(OUT / 'blade_masks_sheet.png')


if __name__ == '__main__':
    main()
