"""Tintable copy of the C4 LED light (world > bomb & other > bomb light).

The client precaches particles/explosions_fx/c4_*light*.vpcf and creates them by resource
(one short system per blink on the planted bomb, a looping one on the dropped / holstered C4).
features/world/impl/grenade_colors.cpp swaps the DATA of each stock resource binding for the
data of our copy (particles/embedded/c4fx/<stem>.vpcf) while the option is on, same as the HE
explosion (tools/hefx), and writes colour * brightness straight into the colour scale literal of
every renderer of the copies.

Every texture of the tree is grey (flare_001, yellowflare, c4_bomb_led_cookie, lightcookie: max channel
spread < 10); the hue comes from m_ConstantColor of each system or, on the viewmodel light
(c4_holstered_light_fp), from the renderer colour literals. So per copy:
- m_ConstantColor rgb -> 255 (alpha untouched), the tint decides the hue;
- C_OP_RenderSprites: m_vecColorScale = PVEC_TYPE_LITERAL [1 1 1] + PARTICLE_COLOR_BLEND_MULTIPLY;
- C_OP_RenderOmni2Light (the light on the floor): m_vColorBlend = same literal + MULTIPLY.
The C++ checks the compiled literal (type 0, value 1) before the first write.

    python generate.py            # decompile stock (cached) + write content/
    python generate.py --build    # + resourcecompiler + build_check/ + c4fx.hpp
"""
from pathlib import Path
import argparse
import re
import shutil
import struct
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'killfx_common'))
import kv3  # noqa: E402
from pfx import CS2, COMPILER, DECOMPILER, RESOURCES  # noqa: E402

# order = C++ k_stock_roots (stock path -> copy)
ROOTS = (
    'particles/explosions_fx/c4_timer_light.vpcf',          # planted, each blink
    'particles/explosions_fx/c4_timer_light_trigger.vpcf',  # planted, flash on the beep
    'particles/explosions_fx/c4_timer_light_dropped.vpcf',  # on the ground
    'particles/explosions_fx/c4_holstered_light.vpcf',      # on the carrier's back
    'particles/explosions_fx/c4_holstered_light_fp.vpcf',   # in hand (viewmodel) + _fp_light child
    'particles/explosions_fx/c4_timer_light_held.vpcf',
    'particles/explosions_fx/c4_light_pulse_single_light.vpcf',
)
OUT_DIR = 'particles/embedded/c4fx'
# kind = C++ particle_swap::kind
KINDS = {'C_OP_RenderSprites': (0, 'm_vecColorScale'), 'C_OP_RenderOmni2Light': (2, 'm_vColorBlend')}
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


def transform(system):
    """Returns (stock children, tint slots [(renderer index, kind)])."""
    color = system.get('m_ConstantColor', [255, 255, 255, 255])
    system['m_ConstantColor'] = [255, 255, 255] + list(color[3:4] or [255])
    slots = []
    for i, r in enumerate(system.get('m_Renderers', [])):
        kind = KINDS.get(r.get('_class'))
        if not kind:
            continue
        r[kind[1]] = {'m_nType': 'PVEC_TYPE_LITERAL', 'm_vLiteralValue': [1.0, 1.0, 1.0]}
        r['m_nColorBlendType'] = 'PARTICLE_COLOR_BLEND_MULTIPLY'
        slots.append((i, kind[0]))
    children = [str(c.get('m_ChildRef', '')) for c in system.get('m_Children', [])]
    return [c for c in children if c.startswith('particles/')], slots


def strip_red2(src, dst):
    d = bytearray(Path(src).read_bytes())
    block_offset, count = struct.unpack_from('<II', d, 8)
    base = 8 + block_offset
    blocks = []
    for i in range(count):
        at = base + i * 12
        tag, rel, size = struct.unpack_from('<4sII', d, at)
        blocks.append((tag, at + 4 + rel, size))
    keep = [b for b in blocks if b[0] != b'RED2']
    struct.pack_into('<I', d, 12, len(keep))
    for i, (tag, absolute, size) in enumerate(keep):
        at = base + i * 12
        struct.pack_into('<4sII', d, at, tag, absolute - (at + 4), size)
    Path(dst).write_bytes(d)


def generate():
    shutil.rmtree(out_dir, ignore_errors=True)
    out_dir.mkdir(parents=True, exist_ok=True)

    nodes, queue = {}, list(ROOTS)
    while queue:
        path = queue.pop(0)
        if path in nodes:
            continue
        text = decompile(path)
        # the decompiler writes a default colour alpha as null (kv3.py has no null)
        system = kv3.loads(re.sub(r'(m_ConstantColor = \[[^\]]*?), null \]', r'\1, 255 ]', text))
        children, slots = transform(system)
        nodes[path] = {'header': HEADER_RE.match(text).group(0).strip() + '\n', 'system': system,
                       'children': children, 'slots': slots}
        queue.extend(children)

    # every system of the tree is copied (all of them carry the LED colour)
    order = list(ROOTS) + sorted(p for p in nodes if p not in ROOTS)
    for p in order:
        n = nodes[p]
        for c in n['system'].get('m_Children', []):
            ref = str(c.get('m_ChildRef', ''))
            if ref in nodes:
                c['m_ChildRef'] = kv3.Resource(copy_path(ref))
        dst = content / copy_path(p)
        dst.write_text(n['header'] + kv3.dumps(n['system']) + '\n', encoding='utf-8')
        print(f'   tint {Path(p).stem}: ' + ', '.join(f'r{i} kind{k}' for i, k in n['slots']))
    print(f'[c4fx] {len(order)} copies, {sum(len(nodes[p]["slots"]) for p in order)} tinted renderers')
    return order, nodes


def build(order, nodes):
    addon = 'amphs_c4fx'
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
        # Source2Viewer-CLI (2026-10) dies on the RED2 block of the current resourcecompiler
        # (KV3 type 0x1A): decompile a copy without it, DATA is all we check
        stripped = check / f'{stem}.vpcf_c'
        strip_red2(game_dst / (copy_path(p) + '_c'), stripped)
        r = subprocess.run([str(DECOMPILER), '-i', str(stripped), '-b', 'DATA'],
                           capture_output=True, text=True, encoding='utf-8', errors='replace')
        text = r.stdout
        (check / f'{stem}.vpcf').write_text(text, encoding='utf-8')
        if text.count('_class = "C_OP_Render') != len(nodes[p]['system'].get('m_Renderers', [])):
            raise SystemExit(f'renderer count changed in {stem}')
        # MULTIPLY and a white m_ConstantColor are defaults: the decompile omits them
        if text.count('m_vLiteralValue = [ 1.0, 1.0, 1.0 ]') < len(nodes[p]['slots']):
            raise SystemExit(f'{stem} lost a colour literal')
        if 'PARTICLE_COLOR_BLEND_' in text or re.search(r'm_ConstantColor = \[ (?!255, 255, 255)', text):
            raise SystemExit(f'{stem} colour blend / constant colour not neutral')
        for c in nodes[p]['children']:
            if f'"{copy_path(c)}"' not in text:
                raise SystemExit(f'{stem} lost child ref {copy_path(c)}')

    parts = ['#pragma once\n', '// Generated by tools/c4fx/generate.py --build. Do not edit.\n',
             '// Tintable C4 LED light (features/world/impl/grenade_colors.cpp, bomb light).\n',
             '#include <cstddef>\n', '#include <cstdint>\n', 'namespace resources::particles::c4fx {\n']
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
    parts.append('// renderer of k_entries[system] whose colour literal carries the tint;\n'
                 '// kind 0 = sprite m_vecColorScale, 2 = omni2 light m_vColorBlend; base = literal compiled in\n')
    parts.append('struct tint_slot { std::uint16_t system; std::uint16_t renderer; std::uint8_t kind; float base; };\n')
    parts.append('inline constexpr tint_slot k_tint_slots[] = {\n')
    for i, p in enumerate(order):
        for r, kind in nodes[p]['slots']:
            parts.append(f'    {{ {i}, {r}, {kind}, 1.0f }},\n')
    parts.append('};\n}\n')
    (RESOURCES / 'c4fx.hpp').write_text(''.join(parts), encoding='utf-8')
    print(f'[c4fx] embedded {len(order)} systems, {total} bytes -> c4fx.hpp')


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('--build', action='store_true')
    args = ap.parse_args()
    order, nodes = generate()
    if args.build:
        build(order, nodes)
