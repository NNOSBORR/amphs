"""Tintable copy of the stock HE grenade explosion (world > grenades > explosion color).

The HE explosion is NOT created by client code: the server sends a particle manager message
with the resource id of particles/explosions_fx/explosion_hegrenade_{brief|dirt|snow}.vpcf
(explosion_basic.vpcf in the air), and the client resolves it through the resource system.
So features/world/impl/grenade_colors.cpp swaps the DATA of the stock resource binding for the
data of our copy (particles/embedded/hefx/<stem>.vpcf) while the option is on, and writes the
colour straight into the m_vecColorScale literal of every tinted renderer of the copies (no CP:
nobody on the client knows the effect index of a server-created explosion).

Per system, decompiled from pak01 (stock/):
- a renderer is tinted when its own live colours (literal colour, colour-lookup gradient) or the
  colour initializers/operators of its system are saturated (fire, flash, embers, light);
  grey smoke renderers stay stock; dirt, debris, decals, distortion and water too (EXCLUDE);
- every colour of a tinted renderer / saturated system becomes its brightness (max channel, so
  the fire keeps its energy and the tint decides the hue);
- the tinted renderer gets m_vecColorScale = PVEC_TYPE_LITERAL [base] (base = brightness of the
  stock colour scale, 1 when it had none) and PARTICLE_COLOR_BLEND_MULTIPLY. The C++ writes
  base * tint * brightness there; base is the sentinel it checks before the first write;
- child refs point at the copies; a system is copied only when it (or a descendant) is tinted.
Every texture of the tree is already grey (flame/heat/smoke sheets); the hue came from the
gradients, so no texture is copied.

    python generate.py            # decompile stock (cached) + write content/
    python generate.py --build    # + resourcecompiler + build_check/ + hefx.hpp
"""
from pathlib import Path
import argparse
import re
import shutil
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'killfx_common'))
import kv3  # noqa: E402
from pfx import CS2, COMPILER, DECOMPILER, RESOURCES  # noqa: E402

# order = C++ k_roots (stock path -> copy); the server picks one per surface
ROOTS = (
    'particles/explosions_fx/explosion_hegrenade_brief.vpcf',
    'particles/explosions_fx/explosion_hegrenade_dirt.vpcf',
    'particles/explosions_fx/explosion_hegrenade_snow.vpcf',
    'particles/explosions_fx/explosion_basic.vpcf',
)
OUT_DIR = 'particles/embedded/hefx'
COLOR_FIELD = 6
COLOR_KEYS = ('m_ColorMin', 'm_ColorMax', 'm_ColorFade', 'm_LiteralColor', 'm_ConstantColor', 'm_TintMin', 'm_TintMax')
TINTABLE = ('C_OP_RenderSprites', 'C_OP_RenderTrails', 'C_OP_RenderRopes', 'C_OP_RenderStandardLight')
LIGHT = 'C_OP_RenderStandardLight'
# systems that keep the stock look (ground material, decals, refraction, water); grey smoke
# renderers are never saturated, so they stay stock inside tinted systems too
EXCLUDE = ('debris', 'particulate', 'decal', 'distort', 'collision_check', 'water', 'flakes')
SATURATION = 40  # max - min channel, 0..255
HEADER_RE = re.compile(r'^<!--.*?-->\s*', re.S)

root = Path(__file__).resolve().parent
stock_dir = root / 'stock'
content = root / 'content'
out_dir = content / OUT_DIR


def copy_path(stock_path):
    return f'{OUT_DIR}/{Path(stock_path).stem}.vpcf'


def decompile(stock_path):
    dst = stock_dir / stock_path
    if not dst.exists():
        vpk = CS2 / 'game/csgo/pak01_dir.vpk'
        subprocess.run([str(DECOMPILER), '-i', str(vpk), '--vpk_filepath', stock_path + '_c', '-d', '-o', str(stock_dir)],
                       capture_output=True)
    if not dst.exists():
        raise SystemExit(f'decompile failed: {stock_path}')
    return dst.read_text(encoding='utf-8')


def scale(color):
    return 255.0 if isinstance(color[0], int) or max(color[:3]) > 1.0 else 1.0


def saturated(color):
    s = 255.0 / scale(color)
    return isinstance(color, list) and len(color) >= 3 and (max(color[:3]) - min(color[:3])) * s >= SATURATION


def brightness(color):
    v = max(color[:3])
    v = round(v) if isinstance(color[0], int) else round(v, 4)
    return [v] * 3 + list(color[3:])


def is_vec_input(node):
    return isinstance(node.get('m_nType'), str) and node['m_nType'].startswith('PVEC_TYPE')


def live_colors(node):
    """Colours the engine actually uses under node (vec inputs: only the active kind)."""
    out = []
    if isinstance(node, dict):
        vec = is_vec_input(node)
        kind = node.get('m_nType', '') if vec else ''
        for k, v in node.items():
            if k == 'm_Gradient' and isinstance(v, dict):
                if not vec or 'GRADIENT' in kind:
                    out += [s.get('m_Color') for s in v.get('m_Stops', []) if isinstance(s.get('m_Color'), list)]
            elif k == 'm_LiteralColor' and isinstance(v, list):
                if vec and kind == 'PVEC_TYPE_LITERAL_COLOR':
                    out.append(v)
            elif k in COLOR_KEYS and isinstance(v, list):
                if not vec:
                    out.append(v)
            else:
                out += live_colors(v)
    elif isinstance(node, list):
        for v in node:
            out += live_colors(v)
    return out


def grey(node):
    """Every colour under node -> its brightness (alpha untouched)."""
    if isinstance(node, dict):
        for k, v in node.items():
            if k in COLOR_KEYS + ('m_Color',) and isinstance(v, list) and len(v) >= 3:
                node[k] = brightness(v)
            else:
                grey(v)
    elif isinstance(node, list):
        for v in node:
            grey(v)


def grey_vec_literals(node):
    if isinstance(node, dict):
        if node.get('m_nType') == 'PVEC_TYPE_LITERAL' and isinstance(node.get('m_vLiteralValue'), list):
            node['m_vLiteralValue'] = brightness(node['m_vLiteralValue'])
        for v in node.values():
            grey_vec_literals(v)
    elif isinstance(node, list):
        for v in node:
            grey_vec_literals(v)


def writes_color(fn):
    return fn.get('m_nOutputField', fn.get('m_nFieldOutput')) == COLOR_FIELD


def color_fns(system):
    return [fn for key in ('m_Initializers', 'm_Operators') for fn in system.get(key, [])
            if writes_color(fn) or 'Color' in fn.get('_class', '')]


def stock_scale_base(renderer):
    """Brightness of the stock colour scale; None when it is not a literal we can carry."""
    cs = renderer.get('m_vecColorScale')
    if cs is None:
        return 1.0
    kind = cs.get('m_nType', 'PVEC_TYPE_LITERAL')
    if kind == 'PVEC_TYPE_LITERAL_COLOR':
        c = cs.get('m_LiteralColor', [255, 255, 255])
        return round(max(c[:3]) / 255.0, 4)
    if kind == 'PVEC_TYPE_LITERAL':
        return round(max(cs.get('m_vLiteralValue', [1.0, 1.0, 1.0])[:3]), 4)
    return None


def transform(path, system):
    """Returns (stock children, tint slots [(renderer index, light, base)])."""
    slots = []
    excluded = any(e in Path(path).stem for e in EXCLUDE)
    sys_sat = not excluded and any(saturated(c) for fn in color_fns(system) for c in live_colors(fn))
    for i, r in enumerate(system.get('m_Renderers', [])):
        if excluded or r.get('_class') not in TINTABLE:
            continue
        if not (sys_sat or any(saturated(c) for c in live_colors(r))):
            continue
        base = stock_scale_base(r)
        if base is None or base <= 0.0:
            print(f'   [skip] {Path(path).stem} renderer {i} colour scale {r["m_vecColorScale"].get("m_nType")}')
            continue
        grey(r)
        r['m_vecColorScale'] = {'m_nType': 'PVEC_TYPE_LITERAL', 'm_vLiteralValue': [base, base, base]}
        r['m_nColorBlendType'] = 'PARTICLE_COLOR_BLEND_MULTIPLY'
        if 'm_flDesaturation' in r:
            r['m_flDesaturation'] = {'m_nType': 'PF_TYPE_LITERAL', 'm_flLiteralValue': 0.0}
        slots.append((i, r['_class'] == LIGHT, base))
    if sys_sat:
        for fn in color_fns(system):
            grey(fn)
            if writes_color(fn):
                grey_vec_literals(fn)
    children = [str(c.get('m_ChildRef', '')) for c in system.get('m_Children', [])]
    return [c for c in children if c.startswith('particles/')], slots


def generate():
    shutil.rmtree(out_dir, ignore_errors=True)
    out_dir.mkdir(parents=True, exist_ok=True)

    # 1) parse + transform the whole tree
    nodes, queue = {}, list(ROOTS)
    while queue:
        path = queue.pop(0)
        if path in nodes:
            continue
        text = decompile(path)
        system = kv3.loads(text)
        children, slots = transform(path, system)
        nodes[path] = {'header': HEADER_RE.match(text).group(0).strip() + '\n', 'system': system,
                       'children': children, 'slots': slots}
        queue.extend(children)

    # 2) copy = root, tinted, or ancestor of a copy
    copied = set(ROOTS) | {p for p, n in nodes.items() if n['slots']}
    changed = True
    while changed:
        changed = False
        for p, n in nodes.items():
            if p not in copied and any(c in copied for c in n['children']):
                copied.add(p)
                changed = True

    # 3) write, roots first (stable order = C++ indices)
    order = list(ROOTS) + sorted(p for p in copied if p not in ROOTS)
    for p in order:
        n = nodes[p]
        for c in n['system'].get('m_Children', []):
            ref = str(c.get('m_ChildRef', ''))
            if ref in copied:
                c['m_ChildRef'] = kv3.Resource(copy_path(ref))
        dst = content / copy_path(p)
        dst.write_text(n['header'] + kv3.dumps(n['system']) + '\n', encoding='utf-8')
        if n['slots']:
            print(f'   tint {Path(p).stem}: ' + ', '.join(f'r{i}{" light" if l else ""} x{b}' for i, l, b in n['slots']))
    print(f'[hefx] {len(nodes)} stock systems, {len(order)} copies, '
          f'{sum(len(nodes[p]["slots"]) for p in order)} tinted renderers')
    return order, nodes


def build(order, nodes):
    addon = 'amphs_hefx'
    content_dst = CS2 / 'content/csgo_addons' / addon
    game_dst = CS2 / 'game/csgo_addons' / addon
    shutil.rmtree(content_dst / OUT_DIR, ignore_errors=True)
    content_dst.mkdir(parents=True, exist_ok=True)
    shutil.copytree(content, content_dst, dirs_exist_ok=True)

    for p in order:
        f = content_dst / copy_path(p)
        r = subprocess.run([str(COMPILER), '-nop4', '-game', str(CS2 / 'game/csgo'), '-i', str(f)],
                           capture_output=True, text=True, errors='replace')
        if r.returncode or ' 0 failed' not in r.stdout:
            tail = '\n'.join(l for l in r.stdout.splitlines() if l.strip())[-1500:]
            raise SystemExit(f'compile failed: {f}\n{tail}')
        for l in r.stdout.splitlines():
            if 'warning' in l.lower() or 'error' in l.lower():
                print('  ', Path(p).stem, l.strip())

    check = root / 'build_check'
    shutil.rmtree(check, ignore_errors=True)
    check.mkdir()
    for p in order:
        stem = Path(p).stem
        subprocess.run([str(DECOMPILER), '-i', str(game_dst / (copy_path(p) + '_c')), '-d',
                        '-o', str(check / f'{stem}.vpcf')], capture_output=True)
        text = (check / f'{stem}.vpcf').read_text(encoding='utf-8', errors='replace')
        # renderer order and the child refs must survive the compile
        if text.count('_class = "C_OP_Render') != len(nodes[p]['system'].get('m_Renderers', [])):
            raise SystemExit(f'renderer count changed in {stem}')
        for c in nodes[p]['children']:
            want = copy_path(c) if c in order else c
            if f'"{want}"' not in text:
                raise SystemExit(f'{stem} lost child ref {want}')

    parts = ['#pragma once\n', '// Generated by tools/hefx/generate.py --build. Do not edit.\n',
             '// Tintable HE grenade explosion (features/world/impl/grenade_colors.cpp).\n',
             '#include <cstddef>\n', '#include <cstdint>\n', 'namespace resources::particles::hefx {\n']
    table, total = [], 0
    for i, p in enumerate(order):
        data = (game_dst / (copy_path(p) + '_c')).read_bytes()
        if len(data) < 32:
            raise SystemExit(f'invalid compiled resource {p}')
        parts.append(f'inline constexpr unsigned char r{i}[] = {{\n')
        parts.extend('    ' + ','.join(f'0x{x:02x}' for x in data[j:j + 32]) + ',\n' for j in range(0, len(data), 32))
        parts.append('};\n')
        table.append(f'    {{ "{copy_path(p)}", r{i}, sizeof( r{i} ) }},\n')
        total += len(data)
    parts.append('struct entry { const char* path; const unsigned char* data; std::size_t size; };\n')
    parts.append('inline constexpr entry k_entries[] = {\n' + ''.join(table) + '};\n')
    parts.append(f'// k_entries[0..{len(ROOTS) - 1}] = copies of k_stock_roots (same order)\n')
    parts.append('inline constexpr const char* k_stock_roots[] = {\n' + ''.join(f'    "{r}",\n' for r in ROOTS) + '};\n')
    parts.append('// renderer of k_entries[system] whose m_vecColorScale literal carries the tint;\n'
                 '// base = literal compiled in (sentinel checked before the first write)\n')
    parts.append('struct tint_slot { std::uint16_t system; std::uint16_t renderer; bool light; float base; };\n')
    parts.append('inline constexpr tint_slot k_tint_slots[] = {\n')
    for i, p in enumerate(order):
        for r, light, base in nodes[p]['slots']:
            parts.append(f'    {{ {i}, {r}, {"true" if light else "false"}, {base}f }},\n')
    parts.append('};\n}\n')
    (RESOURCES / 'hefx.hpp').write_text(''.join(parts), encoding='utf-8')
    print(f'[hefx] embedded {len(order)} systems, {total} bytes -> hefx.hpp')


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('--build', action='store_true')
    args = ap.parse_args()
    order, nodes = generate()
    if args.build:
        build(order, nodes)
