"""Pets 3D do misc > pets > custom pet.

    python generate.py              # fontes em content/ + preview.png (render de conferencia)
    python generate.py --build      # + resourcecompiler (addon amphs_pets) + petfx.hpp

Cada peca vira models/amphs/pets/<pet>/<peca>.vmdl (malha DMX kv2 Z-up, sem
esqueleto). O C++ cria um prop_dynamic client-only por peca e anima os
transforms (impl/pet_rig.cpp). Os *_c compilados vao EMBUTIDOS na DLL
(core/resources/particles/petfx.hpp, servidos pelo hook service_read), entao
ninguem precisa ter os arquivos no disco.
"""
from pathlib import Path
import argparse
import math
import shutil
import subprocess
import sys
import uuid

import numpy as np

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(ROOT.parents[0] / 'killfx_common'))
from meshlib import flatten, rot_matrix  # noqa: E402
import colorsys  # noqa: E402

from catalog import PALETTES, PETS  # noqa: E402
from texlib import BODY_GRAY, Tex, solid  # noqa: E402
from pfx import CS2, COMPILER, RESOURCES  # noqa: E402

ADDON = 'amphs_pets'
REL = 'models/amphs/pets'
CONTENT = CS2 / 'content/csgo_addons' / ADDON
GAME = CS2 / 'game/csgo_addons' / ADDON


def slug(name):
    return name.replace(' ', '_')


def uid():
    return str(uuid.uuid4())


# ------------------------------------------------------------------ materiais
HUES = {'pink': 330, 'blue': 212, 'mint': 155, 'yellow': 48, 'red': 356, 'purple': 275, 'orange': 26}


def palette_color(base, idx):
    """Cor do material na variante idx (PALETTES): troca o matiz e mantem o brilho relativo."""
    r, g, b = (((base >> 16) & 255) / 255.0, ((base >> 8) & 255) / 255.0, (base & 255) / 255.0)
    h, sat, v = colorsys.rgb_to_hsv(r, g, b)
    name = PALETTES[idx]
    if name in HUES:
        h = HUES[name] / 360.0
        sat = max(sat, 0.55) if sat > 0.12 else 0.38   # corpo branco vira pastel
        v = max(v, 0.55)
    elif name == 'black':
        sat, v = sat * 0.35, v * 0.3
    elif name == 'white':
        sat, v = sat * 0.08, max(v, 0.93)
    return colorsys.hsv_to_rgb(h, sat, v)


def tint_for(spec, idx):
    c = palette_color(spec['base'], idx)
    k = BODY_GRAY if isinstance(spec['tex'], Tex) else 1.0
    t = [x / k for x in c]
    m = max(t)
    if m > 1.0:
        t = [x / m for x in t]
    return t


def vmat_text(spec, color_rel, mask_rel, shared_rel, tint):
    rough = int(round(spec.get('rough', 0.5) * 255))
    lines = ['// gerado por tools/petfx/generate.py', 'Layer0', '{', '	shader "csgo_complex.vfx"',
             f'	TextureColor "{color_rel}"',
             f'	TextureNormal "{shared_rel}/flat_normal.png"',
             f'	TextureAmbientOcclusion "{shared_rel}/white.png"',
             f'	TextureRoughness "{shared_rel}/rough_{rough}.png"']
    if tint is not None:
        if mask_rel:
            lines += ['	F_TINT_MASK 1', f'	TextureTintMask "{mask_rel}"']
        lines.append(f'	g_vColorTint "[{tint[0]:.6f} {tint[1]:.6f} {tint[2]:.6f} 0.000000]"')
    if spec.get('metal'):
        m = int(round(spec['metal'] * 255))
        lines += ['	F_METALNESS_TEXTURE 1', f'	TextureMetalness "{shared_rel}/metal_{m}.png"']
    if spec.get('opacity', 1.0) < 1.0:
        lines += ['	F_TRANSLUCENT 1', f'	g_flOpacityScale "{spec["opacity"]:.3f}"']
    if spec.get('illum'):
        lines += ['	F_SELF_ILLUM 1', f'	TextureSelfIllumMask "{shared_rel}/white.png"',
                  f'	g_flSelfIllumBrightness "{spec["illum"]:.3f}"', '	g_flSelfIllumAlbedoFactor "1.000"']
    if spec.get('backfaces'):
        lines += ['	F_RENDER_BACKFACES 1']
    lines.append('}')
    return '\n'.join(lines) + '\n'


def write_materials(pet, out_dir, rel_dir, shared_rel):
    """-> {mat: [path c0, path c1, ...]} (fixos: so c0)."""
    paths = {}
    for name, spec in pet.mats.items():
        tex = spec['tex']
        fn = f'{name}_color.png'
        mask_rel = None
        if isinstance(tex, Tex):
            mask_fn = f'{name}_mask.png' if spec.get('recolor') else None
            tex.save(out_dir / fn, out_dir / mask_fn if mask_fn else None)
            mask_rel = f'{rel_dir}/{mask_fn}' if mask_fn else None
        elif spec.get('recolor'):
            solid(out_dir / fn, (255, 255, 255))
        else:
            solid(out_dir / fn, ((tex >> 16) & 255, (tex >> 8) & 255, tex & 255))
        color_rel = f'{rel_dir}/{fn}'
        if spec.get('recolor'):
            out = []
            for i in range(len(PALETTES)):
                vname = name if i == 0 else f'{name}_c{i}'
                (out_dir / f'{vname}.vmat').write_text(vmat_text(spec, color_rel, mask_rel, shared_rel, tint_for(spec, i)), encoding='utf-8')
                out.append(f'{rel_dir}/{vname}.vmat')
            paths[name] = out
        else:
            (out_dir / f'{name}.vmat').write_text(vmat_text(spec, color_rel, None, shared_rel, None), encoding='utf-8')
            paths[name] = [f'{rel_dir}/{name}.vmat']
    return paths


def write_shared(shared_dir, pets):
    shared_dir.mkdir(parents=True, exist_ok=True)
    solid(shared_dir / 'flat_normal.png', (128, 128, 255))
    solid(shared_dir / 'white.png', (255, 255, 255))
    for pet in pets:
        for spec in pet.mats.values():
            r = int(round(spec.get('rough', 0.5) * 255))
            solid(shared_dir / f'rough_{r}.png', (r, r, r))
            if spec.get('metal'):
                m = int(round(spec['metal'] * 255))
                solid(shared_dir / f'metal_{m}.png', (m, m, m))


# ------------------------------------------------------------------ DMX kv2
def vec(v):
    return ' '.join(f'{float(x):.6f}' for x in v)


def write_dmx(path, part_name, meshes, vmats):
    P = np.vstack([m.P for m in meshes])
    N = np.vstack([m.N for m in meshes])
    N = N / (np.linalg.norm(N, axis=1, keepdims=True) + 1e-9)
    UV = np.vstack([m.UV for m in meshes]).copy()
    # V direto: com 1-v a cara do fantasma saiu de ponta-cabeca no jogo (10-18)
    sets, base = {}, 0
    for m in meshes:
        sets.setdefault(m.mat, []).extend((m.F + base).tolist())
        base += len(m.P)

    root, model, dag, mesh, vd, axis = uid(), uid(), uid(), uid(), uid(), uid()
    o = ['<!-- dmx encoding keyvalues2 1 format model 22 -->',
         '"DmElement"', '{', f'\t"id" "elementid" "{root}"', '\t"name" "string" "root"',
         f'\t"skeleton" "element" "{model}"', f'\t"model" "element" "{model}"', '}', '',
         '"DmeModel"', '{', f'\t"id" "elementid" "{model}"', f'\t"name" "string" "{part_name}"',
         '\t"transform" "DmeTransform"', '\t{', f'\t\t"id" "elementid" "{uid()}"',
         '\t\t"position" "vector3" "0 0 0"', '\t\t"orientation" "quaternion" "0 0 0 1"', '\t}',
         '\t"shape" "element" ""', '\t"visible" "bool" "1"',
         '\t"children" "element_array"', '\t[', f'\t\t"element" "{dag}"', '\t]',
         '\t"jointList" "element_array"', '\t[', f'\t\t"element" "{dag}"', '\t]',
         '\t"baseStates" "element_array"', '\t[', '\t\t"DmeTransformsList"', '\t\t{',
         f'\t\t\t"id" "elementid" "{uid()}"', '\t\t\t"transforms" "element_array"', '\t\t\t[',
         '\t\t\t\t"DmeTransform"', '\t\t\t\t{', f'\t\t\t\t\t"id" "elementid" "{uid()}"',
         '\t\t\t\t\t"position" "vector3" "0 0 0"', '\t\t\t\t\t"orientation" "quaternion" "0 0 0 1"',
         '\t\t\t\t}', '\t\t\t]', '\t\t}', '\t]',
         '\t"axisSystem" "DmeAxisSystem"', '\t{', f'\t\t"id" "elementid" "{axis}"',
         '\t\t"upAxis" "int" "3"', '\t\t"forwardParity" "int" "1"', '\t\t"coordSys" "int" "0"', '\t}', '}', '',
         '"DmeDag"', '{', f'\t"id" "elementid" "{dag}"', f'\t"name" "string" "{part_name}"',
         '\t"transform" "DmeTransform"', '\t{', f'\t\t"id" "elementid" "{uid()}"',
         '\t\t"position" "vector3" "0 0 0"', '\t\t"orientation" "quaternion" "0 0 0 1"', '\t}',
         f'\t"shape" "element" "{mesh}"', '\t"visible" "bool" "1"', '\t"children" "element_array"', '\t[', '\t]', '}', '',
         '"DmeMesh"', '{', f'\t"id" "elementid" "{mesh}"', f'\t"name" "string" "{part_name}"',
         '\t"bindState" "element" ""', f'\t"currentState" "element" "{vd}"',
         '\t"baseStates" "element_array"', '\t[', f'\t\t"element" "{vd}"', '\t]',
         '\t"deltaStates" "element_array"', '\t[', '\t]', '\t"faceSets" "element_array"', '\t[']
    fs_items = []
    for k, (mat, tris) in enumerate(sets.items()):
        faces = []
        for t in tris:
            faces += [str(t[0]), str(t[1]), str(t[2]), '-1']
        fs = ['\t\t"DmeFaceSet"', '\t\t{', f'\t\t\t"id" "elementid" "{uid()}"', f'\t\t\t"name" "string" "{mat}"',
              '\t\t\t"faces" "int_array"', '\t\t\t[', ',\n'.join(f'\t\t\t\t"{f}"' for f in faces), '\t\t\t]',
              '\t\t\t"material" "DmeMaterial"', '\t\t\t{', f'\t\t\t\t"id" "elementid" "{uid()}"',
              '\t\t\t\t"name" "string" "material"', f'\t\t\t\t"mtlName" "string" "{vmats[mat][0]}"', '\t\t\t}', '\t\t}']
        fs_items.append('\n'.join(fs))
    o.append(',\n'.join(fs_items))
    o += ['\t]', '\t"visible" "bool" "1"', '}', '',
          '"DmeVertexData"', '{', f'\t"id" "elementid" "{vd}"', '\t"name" "string" "bind"',
          '\t"vertexFormat" "string_array"', '\t[', '\t\t"position$0",', '\t\t"normal$0",', '\t\t"texcoord$0"', '\t]',
          '\t"jointCount" "int" "0"', '\t"flipVCoordinates" "bool" "0"']
    idx = ',\n'.join(f'\t\t"{i}"' for i in range(len(P)))
    for key, arr, kind in (('position$0', P, 'vector3_array'), ('normal$0', N, 'vector3_array'), ('texcoord$0', UV, 'vector2_array')):
        o += [f'\t"{key}" "{kind}"', '\t[', ',\n'.join(f'\t\t"{vec(v)}"' for v in arr), '\t]',
              f'\t"{key}Indices" "int_array"', '\t[', idx, '\t]']
    o += ['}', '']
    path.write_text('\n'.join(o), encoding='utf-8')


def write_vmdl(path, dmx_rel, groups):
    """groups: [(nome, [(de, para), ...]), ...] — c0..c9, um por variante de cor."""
    glist = ''
    if groups:
        T = '\t'
        NL = '\n'
        items = []
        for name, remaps in groups:
            rm = ''.join(f'{NL}{T*7}{{{NL}{T*8}from = "{a}"{NL}{T*8}to = "{b}"{NL}{T*7}}},' for a, b in remaps)
            items.append(f'{T*5}{{{NL}{T*6}_class = "MaterialGroup"{NL}{T*6}name = "{name}"{NL}{T*6}remaps = {NL}{T*6}[{rm}{NL}{T*6}]{NL}{T*5}}},')
        default = (f'{T*5}{{{NL}{T*6}_class = "DefaultMaterialGroup"{NL}{T*6}remaps = [  ]{NL}'
                   f'{T*6}use_global_default = false{NL}{T*6}global_default_material = ""{NL}{T*5}}},')
        glist = (f'{T*3}{{{NL}{T*4}_class = "MaterialGroupList"{NL}{T*4}children = {NL}{T*4}[{NL}'
                 + default + NL + NL.join(items) + f'{NL}{T*4}]{NL}{T*3}}},{NL}')
    path.write_text('''<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:modeldoc28:version{fb63b6ca-f435-4aa0-a2c7-c66ddc651dca} -->
{
	rootNode = 
	{
		_class = "RootNode"
		children = 
		[
%s			{
				_class = "RenderMeshList"
				children = 
				[
					{
						_class = "RenderMeshFile"
						name = "body"
						filename = "%s"
						import_scale = 1.0
					},
				]
			},
		]
		model_archetype = ""
		primary_associated_entity = ""
		anim_graph_name = ""
		base_model_name = ""
	}
}
''' % (glist, dmx_rel), encoding='utf-8')


def part_groups(meshes, vmats):
    used = sorted({m.mat for m in meshes if len(vmats[m.mat]) > 1})
    if not used:
        return []
    return [(f'c{i}', [(vmats[u][0], vmats[u][i]) for u in used]) for i in range(len(PALETTES))]


# ------------------------------------------------------------------ pose de repouso (preview)
def world_pose(pet):
    out = []
    for part in pet.parts:
        R = rot_matrix(*part.ang)
        t = np.asarray(part.pos, float)
        if part.parent >= 0:
            pR, pt = out[part.parent]
            R, t = pR @ R, pR @ t + pt
        out.append((R, t))
    return out


INCLUDE_MONSTERS = False
AZIM = 30
PREVIEW_COLOR = 0


def render_preview(pets, path):
    import matplotlib
    matplotlib.use('Agg')
    import matplotlib.pyplot as plt
    from mpl_toolkits.mplot3d.art3d import Poly3DCollection
    from PIL import Image

    cols = 5
    rows = math.ceil(len(pets) / cols)
    fig = plt.figure(figsize=(cols * 3.2, rows * 3.4), dpi=110)
    light = np.array([0.5, 0.35, 0.8])
    light /= np.linalg.norm(light)
    for k, pet in enumerate(pets):
        ax = fig.add_subplot(rows, cols, k + 1, projection='3d')
        tex_cache = {}
        polys, colors, depth = [], [], []
        cam = np.array([math.cos(math.radians(30)), math.sin(math.radians(30)), 0.35])
        for part, (R, t) in zip(pet.parts, world_pose(pet)):
            if part.name.startswith('lid') or part.name == 'beam':
                continue  # repouso = escondido (C++ escala ~0)
            if part.name == 'tongue':
                continue
            for m in flatten(part.meshes):
                spec = pet.mats[m.mat]
                if m.mat not in tex_cache:
                    tx = spec['tex']
                    if isinstance(tx, Tex):
                        img = np.asarray(tx.img.resize((tx.w, tx.h)).convert('RGB'), float) / 255.0
                        if spec.get('recolor'):
                            msk = np.asarray(tx.mask.resize((tx.w, tx.h)), float)[..., None] / 255.0
                            img = img * (1 - msk) + img * np.array(tint_for(spec, PREVIEW_COLOR)) * msk
                        tex_cache[m.mat] = img
                    elif spec.get('recolor'):
                        tex_cache[m.mat] = np.array(palette_color(spec['base'], PREVIEW_COLOR))
                    else:
                        tex_cache[m.mat] = tx
                tx = tex_cache[m.mat]
                P = m.P @ R.T + t + (0, 0, pet.hover)
                N = m.N @ R.T
                for f in m.F:
                    tri = P[f]
                    n = N[f].mean(axis=0)
                    n /= np.linalg.norm(n) + 1e-9
                    if np.dot(n, cam) < -0.05 and not spec.get('backfaces'):
                        continue
                    if isinstance(tx, np.ndarray) and tx.ndim == 1:
                        c = tx
                    elif isinstance(tx, int):
                        c = np.array([(tx >> 16) & 255, (tx >> 8) & 255, tx & 255]) / 255.0
                    else:
                        uv = m.UV[f].mean(axis=0)
                        c = tx[min(int(uv[1] * tx.shape[0]), tx.shape[0] - 1), min(int(uv[0] * tx.shape[1]), tx.shape[1] - 1)]
                    shade = 0.45 + 0.55 * max(0.0, float(np.dot(n, light)))
                    if spec.get('illum'):
                        shade = 1.0
                    a = spec.get('opacity', 1.0)
                    polys.append(tri)
                    colors.append((*np.clip(c * shade, 0, 1), a))
                    depth.append(float(np.dot(tri.mean(axis=0), cam)))
        order = np.argsort(depth)
        pc = Poly3DCollection([polys[i] for i in order], facecolors=[colors[i] for i in order], linewidths=0)
        ax.add_collection3d(pc)
        ax.set_xlim(-12, 12)
        ax.set_ylim(-12, 12)
        ax.set_zlim(0, 34)
        ax.set_box_aspect((1, 1, 34 / 24))
        ax.view_init(elev=12, azim=AZIM)
        ax.set_axis_off()
        ax.set_title(f'{k} {pet.name}', fontsize=10)
    fig.tight_layout()
    fig.savefig(path)
    plt.close(fig)


# ------------------------------------------------------------------ build
def generate():
    pets = [f() for f in PETS]
    shutil.rmtree(CONTENT / REL, ignore_errors=True)
    shared_rel = f'{REL}/_shared'
    write_shared(CONTENT / shared_rel, pets)
    rig = []
    for pet in pets:
        rel_dir = f'{REL}/{slug(pet.name)}'
        out = CONTENT / rel_dir
        out.mkdir(parents=True, exist_ok=True)
        vmats = write_materials(pet, out, rel_dir, shared_rel)
        parts = []
        seen = {}   # peca identica (perna E/D, tentaculos) = o mesmo .vmdl
        for part in pet.parts:
            meshes = flatten(part.meshes)
            import hashlib
            h = hashlib.sha1()
            for m in meshes:
                h.update(m.mat.encode())
                h.update(np.round(m.P, 4).tobytes())
                h.update(m.F.tobytes())
            key = h.hexdigest()
            if key in seen:
                parts.append((part, seen[key]))
                continue
            write_dmx(out / f'{part.name}.dmx', part.name, meshes, vmats)
            write_vmdl(out / f'{part.name}.vmdl', f'{rel_dir}/{part.name}.dmx', part_groups(meshes, vmats))
            seen[key] = f'{rel_dir}/{part.name}.vmdl'
            parts.append((part, seen[key]))
        rig.append((pet, parts))
    # monstrinhos animados (Quaternius CC0): esqueleto + sequencias, 1 modelo cada.
    # DESLIGADOS a pedido (10-18: "deixe somente os nossos por hora"). Religar = INCLUDE_MONSTERS.
    monsters = []
    if INCLUDE_MONSTERS:
        import build_monsters
        monsters = build_monsters.build(CONTENT, REL, shared_rel, vmat_text, palette_color, PALETTES)
    return pets, rig, monsters


def write_thumbs(pets, monsters, size=160):
    """Miniaturas do card do menu (PNG embutido): nossos pelo rasterizador, monstros pelo render do Blender."""
    import io
    import raster
    from PIL import Image
    pngs = []
    for pet in pets:
        im = raster.render(pet, world_pose(pet), tint_for, palette_color, Tex, size=size)
        buf = io.BytesIO()
        im.save(buf, 'PNG', optimize=True)
        pngs.append(buf.getvalue())
    for name, *_ in monsters:
        src = Path(r'D:\PetAssets\preview') / f'{name}.png'
        im = Image.open(src).convert('RGBA').resize((size, size), Image.LANCZOS)
        buf = io.BytesIO()
        im.save(buf, 'PNG', optimize=True)
        pngs.append(buf.getvalue())
    out = ['#pragma once\n', '// Gerado por tools/petfx/generate.py --build. Nao editar.\n',
           '// Miniatura (PNG) de cada pet pro card do menu, na ordem de k_builtin_names.\n',
           '#include <cstddef>\n', 'namespace resources::particles::petfx_thumbs {\n']
    for i, data in enumerate(pngs):
        out.append(f'inline constexpr unsigned char t{i}[] = {{\n')
        out.extend('    ' + ','.join(f'0x{x:02x}' for x in data[j:j + 32]) + ',\n' for j in range(0, len(data), 32))
        out.append('};\n')
    out.append('struct thumb { const unsigned char* data; std::size_t size; };\n')
    out.append('inline constexpr thumb k_thumbs[] = {\n' + ''.join(f'    {{ t{i}, sizeof( t{i} ) }},\n' for i in range(len(pngs))) + '};\n}\n')
    (RESOURCES / 'petfx_thumbs.hpp').write_text(''.join(out), encoding='utf-8')
    print(f'[petfx] {len(pngs)} miniaturas, {sum(len(p) for p in pngs)} bytes -> petfx_thumbs.hpp')


def compile_all():
    r = subprocess.run([str(COMPILER), '-nop4', '-f', '-game', str(CS2 / 'game/csgo'), '-r', '-i',
                        str(CONTENT / REL / '*.vmdl')], capture_output=True, text=True, errors='replace')
    out = r.stdout
    bad = [l.strip() for l in out.splitlines() if 'error' in l.lower() or 'failed to' in l.lower()]
    summary = [l for l in out.splitlines() if 'compiled' in l and 'failed' in l]
    print('  ', summary[-1].strip() if summary else out[-2000:])
    if not summary or ' 0 failed' not in summary[-1]:
        print('\n'.join(bad[-40:]))
        raise SystemExit('compile falhou')
    warns = [l.strip() for l in out.splitlines() if 'warning' in l.lower()]
    for w in sorted(set(warns))[:20]:
        print('   warn:', w)


def write_header(rig, monsters):
    files = sorted(p for p in (GAME / REL).rglob('*') if p.is_file() and p.name.endswith('_c'))
    parts_out = ['#pragma once\n', '// Gerado por tools/petfx/generate.py --build. Nao editar.\n',
                 '// Pets 3D (misc > pets > custom pet): modelos por peca + recursos compilados.\n',
                 '#include <cstddef>\n', 'namespace resources::particles::petfx {\n']
    table, total = [], 0
    for i, f in enumerate(files):
        data = f.read_bytes()
        rel = f.relative_to(GAME).as_posix()[:-2]
        parts_out.append(f'inline constexpr unsigned char r{i}[] = {{\n')
        parts_out.extend('    ' + ','.join(f'0x{x:02x}' for x in data[j:j + 32]) + ',\n' for j in range(0, len(data), 32))
        parts_out.append('};\n')
        table.append(f'    {{ "{rel}", r{i}, sizeof( r{i} ) }},\n')
        total += len(data)
    parts_out.append('struct entry { const char* path; const unsigned char* data; std::size_t size; };\n')
    parts_out.append('inline constexpr entry k_entries[] = {\n' + ''.join(table) + '};\n}\n')
    (RESOURCES / 'petfx.hpp').write_text(''.join(parts_out), encoding='utf-8')
    print(f'[petfx] embedded {len(files)} files, {total} bytes -> petfx.hpp')

    parts_out = ['#pragma once\n', '// Gerado por tools/petfx/generate.py --build. Nao editar.\n',
                 '// Rig dos pets 3D: ORDEM das pecas = tools/petfx/pets.py (indices usados em impl/pet_rig.cpp).\n',
                 'namespace resources::particles::petfx {\n']
    parts_out.append('// peca: modelo, pai (-1 = raiz do pet), repouso no espaco do pai (pos + QAngle)\n')
    parts_out.append('struct part_def { const char* name; const char* model; int parent; float pos[ 3 ]; float ang[ 3 ]; };\n')
    parts_out.append('struct pet_def { const char* name; const part_def* parts; int count; float hover; };\n')
    for pet, parts in rig:
        parts_out.append(f'inline constexpr part_def k_{slug(pet.name)}_parts[] = {{\n')
        for part, path in parts:
            parts_out.append(f'    {{ "{part.name}", "{path}", {part.parent}, {{ {part.pos[0]:.3f}f, {part.pos[1]:.3f}f, {part.pos[2]:.3f}f }}, '
                             f'{{ {part.ang[0]:.3f}f, {part.ang[1]:.3f}f, {part.ang[2]:.3f}f }} }},\n')
        parts_out.append('};\n')
    parts_out.append('inline constexpr pet_def k_pets[] = {\n')
    for pet, parts in rig:
        parts_out.append(f'    {{ "{pet.name}", k_{slug(pet.name)}_parts, {len(parts)}, {pet.hover:.3f}f }},\n')
    parts_out.append('};\n\n')
    parts_out.append('// monstrinhos (Quaternius CC0): modelo com esqueleto; anims = sequencias que existem, separadas por virgula\n')
    parts_out.append(f'#define PETFX_HAS_MONSTERS {1 if monsters else 0}\n')
    parts_out.append('struct monster_def { const char* name; const char* model; bool flying; const char* anims; };\n')
    if not monsters:
        parts_out.append('}\n')
        (RESOURCES / 'petfx_rig.hpp').write_text(''.join(parts_out), encoding='utf-8')
        return
    parts_out.append('inline constexpr monster_def k_monsters[] = {\n')
    import json
    for name, model, anims, flying in monsters:
        info = json.loads((Path(r'D:\PetAssets\export') / name / 'info.json').read_text())
        seq = []
        for a in anims:
            f0, f1 = info['actions'][a]['frames']
            seq.append(f'{a}:{max(f1 - f0, 1) / max(info["actions"][a]["fps"], 1):.2f}')
        parts_out.append(f'    {{ "{name.lower()}", "{model}", {"true" if flying else "false"}, "{",".join(seq)}" }},\n')
    parts_out.append('};\n}\n')
    (RESOURCES / 'petfx_rig.hpp').write_text(''.join(parts_out), encoding='utf-8')


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('--build', action='store_true')
    ap.add_argument('--preview', action='store_true')
    args = ap.parse_args()
    pets, rig, monsters = generate()
    print(f'[petfx] {len(pets)} pets, {sum(len(p.parts) for p in pets)} pecas + {len(monsters)} monstros -> {CONTENT / REL}')
    if args.preview:
        render_preview(pets, ROOT / 'preview.png')
        print('[petfx] preview.png')
    if args.build:
        shutil.rmtree(GAME / REL, ignore_errors=True)
        compile_all()
        write_header(rig, monsters)
        write_thumbs(pets, monsters)
