"""Shared helpers for the custom kill effects (tools/killfx_<group>/generate.py).

Read CONTRACT.md first. A group generator does:

    import sys, pathlib; sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / 'killfx_common'))
    import pfx
    SYSTEMS = {'killfx_zeus_v1': zeus, 'killfx_zeus_sparks_v1': zeus_sparks, ...}   # name -> () -> dict
    TEXTURES = {'zeus_flare': (draw_flare, 64), ...}                                # name -> (draw(path), max size)
    if __name__ == '__main__':
        pfx.run('zeus', __file__, SYSTEMS, TEXTURES)

`python generate.py` only writes sources; `python generate.py --build` also compiles
(resourcecompiler, addon amphs_killfx_<group>), decompiles every vpcf_c back with
Source2Viewer-CLI into build_check/ (so you can verify no field was dropped), and
writes project/core/resources/particles/killfx_<group>.hpp (k_entries table).
"""
from pathlib import Path
import argparse
import shutil
import subprocess
import sys

import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent))
import kv3  # noqa: E402

CS2 = Path(r'F:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive')
COMPILER = CS2 / 'game/bin/win64/resourcecompiler.exe'
DECOMPILER = Path(r'C:\Users\mahir\Tools\Source2Viewer\Source2Viewer-CLI.exe')
RESOURCES = Path(__file__).resolve().parents[2] / 'project/core/resources/particles'

HEADER = '<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:vpcf63:version{a6e6a69e-52d3-4527-8b9c-ff3bb91aca3e} -->\n'
R = kv3.Resource

VTEX = '''<!-- dmx encoding keyvalues2_noids 1 format vtex 1 -->
"CDmeVtex"
{
	"m_inputTextureArray" "element_array"
	[
		"CDmeInputTexture"
		{
			"m_name" "string" "SheetTexture"
			"m_fileName" "string" "%(src)s"
			"m_colorSpace" "string" "%(space)s"
			"m_typeString" "string" "2D"
			"m_imageProcessorArray" "element_array"
			[
			]
		}
	]
	"m_outputTypeString" "string" "2D"
	"m_outputFormat" "string" "%(fmt)s"
	"m_outputClearColor" "vector4" "0 0 0 0"
	"m_nOutputMinDimension" "int" "0"
	"m_nOutputMaxDimension" "int" "%(max)d"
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
				"m_algorithm" "string" ""
				"m_stringArg" "string" ""
				"m_vFloat4Arg" "vector4" "0 0 0 0"
			}
			"m_outputColorSpace" "string" "%(space)s"
		}
	]
	"m_vClamp" "vector3" "0 0 0"
	"m_bNoLod" "bool" "1"
}
'''


# ------------------------------------------------------------------ float / vec inputs
def lit(v):
    return {'m_nType': 'PF_TYPE_LITERAL', 'm_flLiteralValue': float(v)}


def rand(lo, hi):
    return {'m_nType': 'PF_TYPE_RANDOM_UNIFORM', 'm_flRandomMin': float(lo), 'm_flRandomMax': float(hi)}


def cp_comp(cp, comp, mult=1.0):
    """Float input = CP<cp>[comp] * mult (works for emitter counts/rates/durations, init floats, renderer scales)."""
    return {'m_nType': 'PF_TYPE_CONTROL_POINT_COMPONENT', 'm_nControlPoint': cp, 'm_nVectorComponent': comp,
            'm_nMapType': 'PF_MAP_TYPE_MULT', 'm_flMultFactor': float(mult)}


def vec(v):
    return {'m_nType': 'PVEC_TYPE_LITERAL', 'm_vLiteralValue': [float(c) for c in v]}


def vrand(lo, hi):
    return {'m_nType': 'PVEC_TYPE_RANDOM_UNIFORM', 'm_vRandomMin': [float(x) for x in lo],
            'm_vRandomMax': [float(x) for x in hi]}


def vcomp(x, y, z):
    """Vector from three float inputs (each may be lit/rand/cp_comp)."""
    return {'m_nType': 'PVEC_TYPE_FLOAT_COMPONENTS', 'm_FloatComponentX': x, 'm_FloatComponentY': y,
            'm_FloatComponentZ': z}


def vcp(cp):
    """Vector = CP<cp> value (position for position CPs)."""
    return {'m_nType': 'PVEC_TYPE_CP_VALUE', 'm_nControlPoint': cp}


# ------------------------------------------------------------------ contract shortcuts
SIZE = cp_comp(2, 0)        # CP2.x size multiplier
DENSITY = 2, 1              # CP2.y density multiplier -> cp_comp(*DENSITY, base_count)
DURATION = 3, 0             # CP3.x duration multiplier
SPEED = 3, 1                # CP3.y speed multiplier


def count(base):
    """Emitter particle count / rate scaled by the density slider."""
    return cp_comp(2, 1, base)


def init_float(field, value, method=None):
    d = {'_class': 'C_INIT_InitFloat', 'm_nOutputField': field, 'm_InputValue': value}
    if method:
        d['m_nSetMethod'] = method
    return d


def life(value):
    """Lifetime init (field 1) followed by the CP3.x duration scale. Use for EVERY system."""
    return [init_float(1, value), init_float(1, cp_comp(3, 0), 'PARTICLE_SET_SCALE_INITIAL_VALUE')]


def speed_scale():
    """Scale the initial velocity by CP3.y (place after the velocity initializers)."""
    return {'_class': 'C_INIT_ScaleVelocity', 'm_vecScale': vcomp(cp_comp(3, 1), cp_comp(3, 1), cp_comp(3, 1))}


# Field 6 = color. Remaps CP1 0..255 to 0..1 every frame (multiply further with
# C_OP_ColorInterpolate etc. BEFORE this op if you want gradients - this sets).
TINT = {'_class': 'C_OP_RemapCPtoVector', 'm_nCPInput': 1, 'm_nFieldOutput': 6,
        'm_vInputMax': [255.0, 255.0, 255.0], 'm_vOutputMax': [1.0, 1.0, 1.0]}


def sprites(texture, blend='PARTICLE_OUTPUT_BLEND_MODE_ADD', radius=None, alpha=1.0, overbright=1.0, **extra):
    """Self-illuminated sprite renderer. radius defaults to the CP2.x size slider."""
    r = {'_class': 'C_OP_RenderSprites',
         'm_vecTexturesInput': [{'m_hTexture': R(texture)}],
         'm_nOutputBlendMode': blend,
         'm_flSelfIllumAmount': lit(1.0), 'm_flDiffuseAmount': lit(0.0),
         'm_flOverbrightFactor': lit(overbright),
         'm_flRadiusScale': radius if radius is not None else SIZE}
    if alpha != 1.0:
        r['m_flAlphaScale'] = lit(alpha)
    r.update(extra)
    return r


def system(max_particles, emitters, initializers, operators, renderers, children=(), box=200.0, **extra):
    d = {'_class': 'CParticleSystemDefinition', 'm_nBehaviorVersion': 12,
         'm_nMaxParticles': int(max_particles),
         'm_BoundingBoxMin': [-box, -box, -64.0], 'm_BoundingBoxMax': [box, box, box * 2.5],
         'm_Emitters': emitters, 'm_Initializers': initializers,
         'm_Operators': operators, 'm_Renderers': renderers}
    if children:
        d['m_Children'] = [{'m_ChildRef': R(f'particles/embedded/{c}.vpcf')} if isinstance(c, str) else c
                           for c in children]
    d.update(extra)
    return d


def child(name, delay=0.0):
    c = {'m_ChildRef': R(f'particles/embedded/{name}.vpcf')}
    if delay:
        c['m_flDelay'] = float(delay)
    return c


# ------------------------------------------------------------------ procedural art
SS = 4


def grid(size):
    n = size * SS
    c = (np.arange(n) + 0.5) / n
    return np.meshgrid(c, c)


def smoothstep(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def value_noise(n, cells, seed):
    rng = np.random.default_rng(seed)
    small = (rng.random((cells, cells)) * 255).astype(np.uint8)
    return np.asarray(Image.fromarray(small, 'L').resize((n, n), Image.BICUBIC), dtype=np.float32) / 255.0


def fbm(n, seed, base=4, octaves=4):
    out = np.zeros((n, n), np.float32)
    amp, total = 1.0, 0.0
    for o in range(octaves):
        out += amp * value_noise(n, base << o, seed + o * 17)
        total += amp
        amp *= 0.5
    return out / total


def save(path, rgb, alpha, size):
    """rgb (n,n,3) array or (r,g,b) tuple in 0..1, alpha (n,n), both at SS x size -> RGBA png."""
    n = size * SS
    if isinstance(rgb, tuple):
        rgb = np.broadcast_to(np.array(rgb, np.float32), (n, n, 3))
    a = np.clip(alpha, 0, 1)[..., None]
    pre = np.concatenate([rgb * a, a], axis=-1).reshape(size, SS, size, SS, 4).mean(axis=(1, 3))
    out_a = pre[..., 3:4]
    out_rgb = np.where(out_a > 1e-4, pre[..., :3] / np.maximum(out_a, 1e-4), 1.0)
    img = np.concatenate([np.clip(out_rgb, 0, 1), out_a], axis=-1)
    Image.fromarray((img * 255 + 0.5).astype(np.uint8), 'RGBA').save(path)


# ------------------------------------------------------------------ pipeline
def run(group, generator_file, systems, textures, sheets=None):
    """systems: name -> () -> dict. textures: name -> (draw(png_path), max_dim).
    sheets: name -> (draw_frames(dir) -> [png names], max_dim, seconds_per_frame) for animated .mks sheets."""
    sheets = sheets or {}
    ap = argparse.ArgumentParser()
    ap.add_argument('--build', action='store_true')
    args = ap.parse_args()

    root = Path(generator_file).resolve().parent
    content = root / 'content'
    texdir = f'materials/particles/amphs_killfx_{group}'
    tex, out = content / texdir, content / 'particles/embedded'
    tex.mkdir(parents=True, exist_ok=True)
    out.mkdir(parents=True, exist_ok=True)

    for name, (draw, size) in textures.items():
        draw(tex / f'{name}.png')
        (tex / f'{name}.vtex').write_text(VTEX % {'src': f'{texdir}/{name}.png', 'fmt': 'DXT5', 'max': size, 'space': 'srgb'}, encoding='utf-8')
    for name, (draw_frames, size, spf) in sheets.items():
        frames = draw_frames(tex)
        (tex / f'{name}.mks').write_text('sequence 0\nloop\n' + ''.join(f'frame {f} {spf}\n' for f in frames), encoding='utf-8')
        (tex / f'{name}.vtex').write_text(VTEX % {'src': f'{texdir}/{name}.mks', 'fmt': 'DXT5', 'max': size, 'space': 'srgb'}, encoding='utf-8')
    for name, build in systems.items():
        (out / f'{name}.vpcf').write_text(HEADER + kv3.dumps(build()) + '\n', encoding='utf-8')
    print(f'[{group}] wrote {len(systems)} systems, {len(textures) + len(sheets)} textures')
    if not args.build:
        return

    addon = f'amphs_killfx_{group}'
    content_dst = CS2 / 'content/csgo_addons' / addon
    game_dst = CS2 / 'game/csgo_addons' / addon
    content_dst.mkdir(parents=True, exist_ok=True)
    shutil.copytree(content, content_dst, dirs_exist_ok=True)
    tex_names = list(textures) + list(sheets)
    inputs = [content_dst / texdir / f'{n}.vtex' for n in tex_names] + \
             [content_dst / 'particles/embedded' / f'{n}.vpcf' for n in systems]
    for f in inputs:
        r = subprocess.run([str(COMPILER), '-nop4', '-game', str(CS2 / 'game/csgo'), '-i', str(f)],
                           capture_output=True, text=True, errors='replace')
        tail = '\n'.join(l for l in r.stdout.splitlines() if l.strip())[-1500:]
        if r.returncode or ' 0 failed' not in r.stdout:
            raise SystemExit(f'compile failed: {f}\n{tail}')
        for l in r.stdout.splitlines():
            if 'warning' in l.lower() or 'error' in l.lower():
                print('  ', l.strip())

    check = root / 'build_check'
    check.mkdir(exist_ok=True)
    entries = [(f'particles/embedded/{n}.vpcf', game_dst / f'particles/embedded/{n}.vpcf_c') for n in systems]
    entries += [(f'{texdir}/{n}.vtex', game_dst / texdir / f'{n}.vtex_c') for n in tex_names]
    for n in systems:
        subprocess.run([str(DECOMPILER), '-i', str(game_dst / f'particles/embedded/{n}.vpcf_c'), '-d',
                        '-o', str(check / f'{n}.vpcf')], capture_output=True)

    parts = ['#pragma once\n', f'// Generated by tools/killfx_{group}/generate.py --build. Do not edit.\n',
             '#include <cstddef>\n', f'namespace resources::particles::killfx_{group} {{\n']
    table, total = [], 0
    for i, (path, file) in enumerate(entries):
        data = file.read_bytes()
        if len(data) < 32:
            raise SystemExit(f'invalid compiled resource {file}')
        parts.append(f'inline constexpr unsigned char r{i}[] = {{\n')
        parts.extend('    ' + ', '.join(f'0x{x:02x}' for x in data[j:j + 24]) + ',\n' for j in range(0, len(data), 24))
        parts.append('};\n')
        table.append(f'    {{ "{path}", r{i}, sizeof( r{i} ) }},\n')
        total += len(data)
    parts.append('struct entry { const char* path; const unsigned char* data; std::size_t size; };\n')
    parts.append('inline constexpr entry k_entries[] = {\n' + ''.join(table) + '};\n}\n')
    dst = RESOURCES / f'killfx_{group}.hpp'
    dst.write_text(''.join(parts), encoding='utf-8')
    print(f'[{group}] embedded {len(entries)} resources, {total} bytes -> {dst.name}; decompiled copies in {check}')
