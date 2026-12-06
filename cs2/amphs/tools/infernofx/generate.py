"""Tintable copy of the stock molotov / incendiary ground fire (world > molotov color).

The game picks the fire effect through a C_Inferno virtual that returns
"particles/inferno_fx/{molotov|incendiary}_groundfire.vpcf". features/world/impl/grenade_colors.cpp
swaps that slot to return our copy (particles/embedded/inferno_tint_<name>_v1.vpcf) and writes
the color into CP16 every frame. Same CP contract the game already drives (CP0 transform,
CP1 fire snapshot, CP3 timing), plus:

| CP16 | RGB tint, 0..1 per channel (x brightness) | children inherit it |

Every system of the tree is decompiled from pak01 (stock/), then:
- child refs point at our copies;
- color literals that feed field 6 (RandomColor min/max, ColorInterpolate fade, SetVec/InitVec on
  the color field, LITERAL_COLOR scales) become their luminance, so the hue comes only from CP16;
- the orange flame sheets are swapped for grey ones: fire_small_sim_b -> Valve's own
  fire_small_sim_b_desat; the rest (fire_small_sim_a / a_v02, fire_gas_batch_a_v2, fire_onsurface)
  -> grey copies made here from the stock vtex_c (BC3 endpoints -> luminance, same sprite sheet,
  only the 1/4 mip is kept so the DLL stays small), served as inferno_tint_*.vtex;
- every sprite/trail renderer gets m_flDesaturation 0 and m_vecColorScale = CP16
  (PARTICLE_COLOR_BLEND_MULTIPLY, the default). NOT m_flDesaturation 1: the shader desaturates
  AFTER the color multiply, so the fire came out white whatever the color (2026-10-06 in game).
Projected scorch decal and the water silt glow keep their stock look.

    python generate.py            # decompile stock (cached) + write content/
    python generate.py --build    # + resourcecompiler + build_check/ + infernofx.hpp
"""
from pathlib import Path
import argparse
import re
import struct

import lz4.block
import numpy as np
import shutil
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'killfx_common'))
import kv3  # noqa: E402
from pfx import CS2, COMPILER, DECOMPILER, RESOURCES  # noqa: E402

ROOTS = ('particles/inferno_fx/molotov_groundfire.vpcf', 'particles/inferno_fx/incendiary_groundfire.vpcf')
TINT_CP = 16
PREFIX = 'inferno_tint_'
SUFFIX = '_v1'
COLOR_FIELD = 6
COLOR_KEYS = ('m_ColorMin', 'm_ColorMax', 'm_ColorFade', 'm_LiteralColor', 'm_ConstantColor')
SKIP_RENDERERS = ('C_OP_RenderProjected',)
SKIP_TEXTURES = ('water_simple_glow',)
HEADER_RE = re.compile(r'^<!--.*?-->\s*', re.S)
TEX_DIR = 'materials/particles/amphs_infernofx'
GREY_MAX_SIDE = 1024
STOCK_TEX = 'materials/particle/fire_small_sim/'
# stock texture -> replacement (resource path); None = grey copy generated from that stock file
TEXTURE_SWAP = {
    'materials/particle/fire_small_sim/fire_small_sim_b.vtex': 'materials/particle/fire_small_sim/fire_small_sim_b_desat.vtex',
    'materials/particle/fire_small_sim/fire_small_sim_a.vtex': None,
    'materials/particle/fire_small_sim/fire_small_sim_a_v02.vtex': 'materials/particle/fire_small_sim/fire_small_sim_a.vtex',
    'materials/particle/fire_small_sim/fire_small_sim_a_v02_mv.vtex': 'materials/particle/fire_small_sim/fire_small_sim_a_mv.vtex',
    'materials/particle/fire_gas/fire_gas_batch_a_v2.vtex': None,
    'materials/particle/fire_onsurface/fire_onsurface.vtex': None,
}

root = Path(__file__).resolve().parent
stock_dir = root / 'stock'
content = root / 'content'
out_dir = content / 'particles/embedded'


def embedded_name(stock_path):
    return f'{PREFIX}{Path(stock_path).stem}{SUFFIX}'


def embedded_path(stock_path):
    return f'particles/embedded/{embedded_name(stock_path)}.vpcf'


def grey_name(stock_tex):
    return f'{TEX_DIR}/{PREFIX}{Path(stock_tex).stem}.vtex'


def texture_target(path):
    """Final texture for a tinted renderer (chained: a_v02 -> a -> grey a)."""
    seen = set()
    while path in TEXTURE_SWAP and path not in seen:
        seen.add(path)
        swap = TEXTURE_SWAP[path]
        if swap is None:
            GREY_NEEDED.add(path)
            return grey_name(path)
        path = swap
    return path


GREY_NEEDED = set()


def read_stock(path):
    sys.path.insert(0, str(root.parent / 'material_thumbs'))
    import vpk  # noqa: E402
    d = str(CS2 / 'game/csgo/pak01_dir.vpk')
    global _VPK
    try:
        _VPK
    except NameError:
        _VPK = vpk.entries(d)
    return vpk.extract(d, _VPK[path])


def grey_bc3(raw):
    """BC3 blocks: color endpoints (RGB565) -> luminance. Interpolated texels follow the endpoints,
    BC3 color is always 4-color mode, alpha half untouched."""
    blocks = np.frombuffer(raw, dtype=np.uint8).reshape(-1, 16).copy()
    for off in (8, 10):
        c = blocks[:, off].astype(np.uint16) | (blocks[:, off + 1].astype(np.uint16) << 8)
        r = ((c >> 11) & 31) * 255.0 / 31
        g = ((c >> 5) & 63) * 255.0 / 63
        b = (c & 31) * 255.0 / 31
        y = np.clip(np.rint(0.2126 * r + 0.7152 * g + 0.0722 * b), 0, 255).astype(np.uint16)
        out = ((y * 31 + 127) // 255 << 11) | ((y * 63 + 127) // 255 << 5) | ((y * 31 + 127) // 255)
        blocks[:, off] = out & 0xFF
        blocks[:, off + 1] = out >> 8
    return blocks.tobytes()


def grey_vtex(data):
    """Stock vtex_c (DXT5) -> same header/sheet, single grey mip <= GREY_MAX_SIDE."""
    bo = struct.unpack_from('<I', data, 8)[0] + 8
    blocks = {}
    for i in range(struct.unpack_from('<I', data, 12)[0]):
        p = bo + i * 12
        off, size = struct.unpack_from('<II', data, p + 4)
        blocks[data[p:p + 4]] = (p + 4 + off, size)
    ds, dsz = blocks[b'DATA']
    data_start = ds + dsz
    if struct.unpack_from('<I', data, 0)[0] != data_start:
        raise SystemExit('unexpected vtex header size')
    dims = ds + 4 + 16
    w, h, depth = struct.unpack_from('<HHH', data, dims)
    fmt, mips = struct.unpack_from('<BB', data, dims + 6)
    if fmt != 2 or depth != 1:
        raise SystemExit(f'grey copy only handles 2D DXT5 (fmt {fmt})')
    ex_pos = dims + 6 + 2 + 4
    ex_off, ex_cnt = struct.unpack_from('<II', data, ex_pos)
    comp_pos = None
    for i in range(ex_cnt):
        p = ex_pos + ex_off + i * 12
        t, o, _ = struct.unpack_from('<III', data, p)
        if t == 4:
            comp_pos = p + 4 + o
    if comp_pos is None:
        raise SystemExit('vtex without compressed mip table')
    n = struct.unpack_from('<i', data, comp_pos + 8)[0]
    comp = list(struct.unpack_from(f'<{n}i', data, comp_pos + 12))
    keep = next(m for m in range(mips) if max(w >> m, h >> m) <= GREY_MAX_SIDE)
    pos = data_start
    for m in range(mips - 1, keep, -1):
        pos += comp[m]
    kw, kh = max(1, w >> keep), max(1, h >> keep)
    raw_size = max(1, (kw + 3) // 4) * max(1, (kh + 3) // 4) * 16
    chunk = data[pos:pos + comp[keep]]
    raw = chunk if comp[keep] >= raw_size else lz4.block.decompress(chunk, uncompressed_size=raw_size)
    pixels = lz4.block.compress(grey_bc3(raw), store_size=False)
    if len(pixels) >= raw_size:
        pixels = grey_bc3(raw)
    head = bytearray(data[:data_start])
    struct.pack_into('<HH', head, dims, kw, kh)
    struct.pack_into('<B', head, dims + 7, 1)
    struct.pack_into('<ii', head, comp_pos + 8, 1, len(pixels))
    return bytes(head) + pixels


def decompile(stock_path):
    dst = stock_dir / stock_path
    if not dst.exists():
        vpk = CS2 / 'game/csgo/pak01_dir.vpk'
        subprocess.run([str(DECOMPILER), '-i', str(vpk), '--vpk_filepath', stock_path + '_c', '-d', '-o', str(stock_dir)],
                       capture_output=True)
    if not dst.exists():
        raise SystemExit(f'decompile failed: {stock_path}')
    return dst.read_text(encoding='utf-8')


def luminance(color):
    y = 0.2126 * color[0] + 0.7152 * color[1] + 0.0722 * color[2]
    y = round(y) if isinstance(color[0], int) else round(y, 4)
    return [y] * 3 + list(color[3:])


def grey_colors(node):
    """Every color literal under node -> luminance (alpha untouched)."""
    if isinstance(node, dict):
        for k, v in node.items():
            if k in COLOR_KEYS and isinstance(v, list) and len(v) >= 3 and any(v[:3]):
                node[k] = luminance(v)
            else:
                grey_colors(v)
    elif isinstance(node, list):
        for v in node:
            grey_colors(v)


def writes_color(fn):
    return fn.get('m_nOutputField', fn.get('m_nFieldOutput')) == COLOR_FIELD


def grey_vec_literals(node):
    if isinstance(node, dict):
        if node.get('m_nType') == 'PVEC_TYPE_LITERAL' and isinstance(node.get('m_vLiteralValue'), list):
            node['m_vLiteralValue'] = luminance(node['m_vLiteralValue'])
        for v in node.values():
            grey_vec_literals(v)
    elif isinstance(node, list):
        for v in node:
            grey_vec_literals(v)


def tint_renderer(renderer):
    textures = ' '.join(str(t.get('m_hTexture', '')) for t in renderer.get('m_vecTexturesInput', []))
    if renderer['_class'] in SKIP_RENDERERS or any(s in textures for s in SKIP_TEXTURES):
        return False
    for t in renderer.get('m_vecTexturesInput', []):
        if 'm_hTexture' in t:
            t['m_hTexture'] = kv3.Resource(texture_target(str(t['m_hTexture'])))
    renderer['m_flDesaturation'] = {'m_nType': 'PF_TYPE_LITERAL', 'm_flLiteralValue': 0.0}
    renderer['m_vecColorScale'] = {'m_nType': 'PVEC_TYPE_CP_VALUE', 'm_nControlPoint': TINT_CP}
    renderer['m_nColorBlendType'] = 'PARTICLE_COLOR_BLEND_MULTIPLY'
    return True


def transform(system):
    tinted = [tint_renderer(r) for r in system.get('m_Renderers', [])]
    if any(tinted):
        for key in ('m_Initializers', 'm_Operators'):
            for fn in system.get(key, []):
                grey_colors(fn)
                if writes_color(fn):
                    grey_vec_literals(fn)
        for r in system.get('m_Renderers', []):
            if r['_class'] not in SKIP_RENDERERS:
                grey_colors(r)
    children = []
    for c in system.get('m_Children', []):
        ref = str(c.get('m_ChildRef', ''))
        if ref.startswith('particles/inferno_fx/'):
            c['m_ChildRef'] = kv3.Resource(embedded_path(ref))
            children.append(ref)
    return children, sum(tinted)


def generate():
    out_dir.mkdir(parents=True, exist_ok=True)
    queue, seen, systems = list(ROOTS), set(), []
    while queue:
        path = queue.pop(0)
        if path in seen:
            continue
        seen.add(path)
        text = decompile(path)
        header = HEADER_RE.match(text).group(0).strip() + '\n'
        system = kv3.loads(text)
        children, tinted = transform(system)
        queue.extend(children)
        name = embedded_name(path)
        (out_dir / f'{name}.vpcf').write_text(header + kv3.dumps(system) + '\n', encoding='utf-8')
        systems.append((name, tinted))
    print(f'[infernofx] wrote {len(systems)} systems, '
          f'{sum(t for _, t in systems)} tinted renderers')
    return [n for n, _ in systems]


def build(names):
    addon = 'amphs_infernofx'
    content_dst = CS2 / 'content/csgo_addons' / addon
    game_dst = CS2 / 'game/csgo_addons' / addon
    content_dst.mkdir(parents=True, exist_ok=True)
    shutil.copytree(content, content_dst, dirs_exist_ok=True)

    # grey sheets first: the vpcf compile resolves the texture refs
    textures = []
    for stock in sorted(GREY_NEEDED):
        data = grey_vtex(read_stock(stock + '_c'))
        dst = game_dst / (grey_name(stock) + '_c')
        dst.parent.mkdir(parents=True, exist_ok=True)
        dst.write_bytes(data)
        textures.append((grey_name(stock), dst))
        print(f'   grey {Path(stock).name} -> {len(data)} bytes')

    for n in names:
        f = content_dst / 'particles/embedded' / f'{n}.vpcf'
        r = subprocess.run([str(COMPILER), '-nop4', '-game', str(CS2 / 'game/csgo'), '-i', str(f)],
                           capture_output=True, text=True, errors='replace')
        if r.returncode or ' 0 failed' not in r.stdout:
            tail = '\n'.join(l for l in r.stdout.splitlines() if l.strip())[-1500:]
            raise SystemExit(f'compile failed: {f}\n{tail}')
        for l in r.stdout.splitlines():
            if 'warning' in l.lower() or 'error' in l.lower():
                print('  ', n, l.strip())

    check = root / 'build_check'
    check.mkdir(exist_ok=True)
    for n in names:
        subprocess.run([str(DECOMPILER), '-i', str(game_dst / f'particles/embedded/{n}.vpcf_c'), '-d',
                        '-o', str(check / f'{n}.vpcf')], capture_output=True)
        text = (check / f'{n}.vpcf').read_text(encoding='utf-8', errors='replace')
        # MULTIPLY / desaturation 0 are engine defaults (the decompiler omits them); the CP input
        # and the texture swaps must survive.
        source = (out_dir / f'{n}.vpcf').read_text(encoding='utf-8')
        if source.count('PVEC_TYPE_CP_VALUE') > text.count('PVEC_TYPE_CP_VALUE'):
            raise SystemExit(f'resourcecompiler dropped the tint fields of {n}')
        if re.search(r'm_flDesaturation = \s*\{[^}]*m_flLiteralValue = 1\.0', text):
            raise SystemExit(f'full desaturation still on in {n}')
        for stock in TEXTURE_SWAP:
            if f'"{stock}"' in text and 'PVEC_TYPE_CP_VALUE' in text:
                raise SystemExit(f'{n} still samples the orange {stock}')

    parts = ['#pragma once\n', '// Generated by tools/infernofx/generate.py --build. Do not edit.\n',
             '// Tintable molotov / incendiary ground fire (features/world/impl/grenade_colors.cpp).\n',
             '#include <cstddef>\n', 'namespace resources::particles::infernofx {\n']
    table, total = [], 0
    entries = [(f'particles/embedded/{n}.vpcf', game_dst / f'particles/embedded/{n}.vpcf_c') for n in names]
    entries += textures
    for i, (path, file) in enumerate(entries):
        data = file.read_bytes()
        if len(data) < 32:
            raise SystemExit(f'invalid compiled resource {path}')
        parts.append(f'inline constexpr unsigned char r{i}[] = {{\n')
        parts.extend('    ' + ','.join(f'0x{x:02x}' for x in data[j:j + 32]) + ',\n' for j in range(0, len(data), 32))
        parts.append('};\n')
        table.append(f'    {{ "{path}", r{i}, sizeof( r{i} ) }},\n')
        total += len(data)
    parts.append('struct entry { const char* path; const unsigned char* data; std::size_t size; };\n')
    parts.append('inline constexpr entry k_entries[] = {\n' + ''.join(table) + '};\n}\n')
    (RESOURCES / 'infernofx.hpp').write_text(''.join(parts), encoding='utf-8')
    print(f'[infernofx] embedded {len(names)} systems + {len(textures)} textures, {total} bytes -> infernofx.hpp')


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('--build', action='store_true')
    args = ap.parse_args()
    systems = generate()
    if args.build:
        build(systems)
