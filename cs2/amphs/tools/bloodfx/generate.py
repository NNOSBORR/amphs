"""Blood color (world > effects > blood color): recolorable copies of the stock CS2 blood impacts.

The game's world blood comes from the "csblood" effect dispatch (client fx_cs_blood.cpp,
FX_CSBloodSpray): it picks particles/blood_impact/blood_impact_{high,med,low}.vpcf by damage
(friendly.vpcf = teammate hit, gray dust, not blood) and creates it through the same
particle_create_effect the cheat uses. The amphs midhook there swaps the path for one of the
copies below and writes the colour into CP16 (0..255).

Every copy is the stock definition, decompiled from pak01, with:
  * every hard-coded red turned into its gray brightness (C_INIT_RandomColor min/max, the
    1D colour-lookup gradients of the sprite/trail renderers),
  * C_OP_RemapCPtoVector CP16 -> colour, PARTICLE_SET_SCALE_INITIAL_VALUE (colour = stock
    brightness x CP16; an operator so a CP change recolours live particles too),
  * child references pointed at the copies,
  * the ground/wall decal children rendering our materials/amphs_bloodfx/*.vmat: the stock
    decal colour textures are red-only (R channel), so they are rebuilt as gray (R -> RGB).
Two sets: "t" (tint, normal blend) and "n" (neon: additive, self-lit, overbright). The decal
children are shared by both sets (a projected decal cannot glow the same way).

Outputs go straight to the addon content folder (nothing big is kept in the repo); the
decompiled stock files are cached in %TEMP%/amphs_bloodfx_cache.
"""
from pathlib import Path
import copy
import os
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT.parent / 'soulfx'))
sys.path.insert(0, str(ROOT.parent / 'material_thumbs'))
import kv3  # noqa: E402
import vpk  # noqa: E402

CS2_ROOT = Path(os.environ.get('CS2_DIR', r'F:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive'))
S2V = Path(os.environ.get('S2V', r'C:\Users\mahir\Tools\Source2Viewer\Source2Viewer-CLI.exe'))
CONTENT = CS2_ROOT / 'content' / 'csgo_addons' / 'amphs_bloodfx'
CACHE = Path(os.environ.get('TEMP', str(ROOT))) / 'amphs_bloodfx_cache'
PAK = str(CS2_ROOT / 'game' / 'csgo' / 'pak01_dir.vpk')

HEADER = ('<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} '
          'format:vpcf63:version{a6e6a69e-52d3-4527-8b9c-ff3bb91aca3e} -->\n')
OUT_DIR = 'particles/embedded/bloodfx'
MAT_DIR = 'materials/amphs_bloodfx'
COLOR_CP = 16
COLOR_FIELD = 6
# csblood roots (order = settings / C++ table: high, med, low)
ROOTS = ['high', 'med', 'low']
SETS = ['t', 'n']
DECAL_TEXTURE_SIZE = 256
DECAL_DETAIL_SIZE = 128  # normal / AO
NEON_OVERBRIGHT = 3.0

VTEX = '''<!-- dmx encoding keyvalues2_noids 1 format vtex 1 -->
"CDmeVtex"
{
	"m_inputTextureArray" "element_array"
	[
		"CDmeInputTexture"
		{
			"m_name" "string" "SheetTexture"
			"m_fileName" "string" "%(src)s"
			"m_colorSpace" "string" "srgb"
			"m_typeString" "string" "2D"
			"m_imageProcessorArray" "element_array"
			[
			]
		}
	]
	"m_outputTypeString" "string" "2D"
	"m_outputFormat" "string" "DXT5"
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
			"m_outputColorSpace" "string" "srgb"
		}
	]
}
'''


def stock_name(path):
    """particles/blood_impact/blood_impact_high_vis_spray.vpcf -> high_vis_spray"""
    name = Path(path).stem
    return name[len('blood_impact_'):] if name.startswith('blood_impact_') else name


def decompile(engine_path):
    """Stock resource (pak01) -> decompiled text, cached."""
    out = CACHE / engine_path
    if out.exists():
        return out
    entries = decompile.entries
    data = vpk.extract(PAK, entries[engine_path + '_c'])
    raw = CACHE / 'raw' / (engine_path + '_c')
    raw.parent.mkdir(parents=True, exist_ok=True)
    raw.write_bytes(data)
    out.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run([str(S2V), '-i', str(raw), '-d', '-o', str(out)], check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if not out.exists():
        raise RuntimeError(f'decompile failed: {engine_path}')
    return out


def load_stock(engine_path):
    text = decompile(engine_path).read_text(encoding='utf-8')
    # Source2Viewer writes a missing colour alpha as null
    return kv3.loads(re.sub(r'\bnull\b', '255', text))


def walk(value, fn):
    if isinstance(value, dict):
        fn(value)
        for v in value.values():
            walk(v, fn)
    elif isinstance(value, list):
        for v in value:
            walk(v, fn)


def gray(color, scale=1.0):
    peak = min(255, round(max(color[:3]) * scale))
    return [peak, peak, peak] + list(color[3:])


def literal(value):
    return {'m_nType': 'PF_TYPE_LITERAL', 'm_flLiteralValue': float(value)}


def set_float_input(renderer, key, value):
    current = renderer.get(key)
    renderer[key] = float(value) if isinstance(current, (int, float)) else literal(value)


def children_of(definition):
    return [str(c['m_ChildRef']) for c in definition.get('m_Children', []) if 'm_ChildRef' in c]


def is_decal(definition):
    return any(r.get('_class') == 'C_OP_RenderProjected' for r in definition.get('m_Renderers', []))


def copy_name(engine_path, set_id, decal):
    return f'{OUT_DIR}/{stock_name(engine_path)}_{"d" if decal else set_id}.vpcf'


def transform(definition, set_id, decal, materials):
    d = copy.deepcopy(definition)
    neon = set_id == 'n' and not decal

    def recolor(node):
        cls = node.get('_class')
        if cls == 'C_INIT_RandomColor':
            for key in ('m_ColorMin', 'm_ColorMax'):
                if key in node:
                    node[key] = gray(node[key])
        if 'm_Stops' in node and isinstance(node['m_Stops'], list):
            stops = [s for s in node['m_Stops'] if isinstance(s, dict) and 'm_Color' in s]
            peak = max([max(s['m_Color'][:3]) for s in stops] or [255]) or 255
            for s in stops:
                # neon: lift the gradient so its brightest stop is full white (additive needs it)
                s['m_Color'] = gray(s['m_Color'], 255.0 / peak if neon else 1.0)
    walk(d, recolor)

    if 'm_ConstantColor' in d and not decal:
        d['m_ConstantColor'] = gray(d['m_ConstantColor'])

    for child in d.get('m_Children', []):
        if 'm_ChildRef' in child:
            ref = str(child['m_ChildRef'])
            child['m_ChildRef'] = kv3.Resource(copy_name(ref, set_id, materials['decal_children'][ref]))

    renderers = d.get('m_Renderers', [])
    for r in renderers:
        if r.get('_class') == 'C_OP_RenderProjected':
            for m in r.get('m_vecProjectedMaterials', []):
                if 'm_hMaterial' in m:
                    m['m_hMaterial'] = kv3.Resource(materials['vmat'][str(m['m_hMaterial'])])
            continue
        if neon:
            r['m_nOutputBlendMode'] = 'PARTICLE_OUTPUT_BLEND_MODE_ADD'
            set_float_input(r, 'm_flOverbrightFactor', NEON_OVERBRIGHT)
            set_float_input(r, 'm_flDiffuseAmount', 0.0)
            set_float_input(r, 'm_flSelfIllumAmount', 1.0)

    if renderers:
        d.setdefault('m_Operators', []).append({
            '_class': 'C_OP_RemapCPtoVector', 'm_nCPInput': COLOR_CP, 'm_nFieldOutput': COLOR_FIELD,
            'm_vInputMin': [0.0, 0.0, 0.0], 'm_vInputMax': [255.0, 255.0, 255.0],
            'm_vOutputMin': [0.0, 0.0, 0.0], 'm_vOutputMax': [1.0, 1.0, 1.0],
            'm_nSetMethod': 'PARTICLE_SET_SCALE_INITIAL_VALUE'})
    return d


def stock_png(stock_vtex):
    """Stock compiled texture (pak01) -> PNG via Source2Viewer (cached)."""
    from PIL import Image
    dump = CACHE / 'png'
    src = dump / (Path(stock_vtex).stem + '.png')
    if not src.exists():
        raw = CACHE / 'raw' / (stock_vtex + '_c')
        raw.parent.mkdir(parents=True, exist_ok=True)
        raw.write_bytes(vpk.extract(PAK, decompile.entries[stock_vtex + '_c']))
        dump.mkdir(parents=True, exist_ok=True)
        subprocess.run([str(S2V), '-i', str(raw), '-d', '-o', str(dump / 'out.png')], check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return Image.open(src).convert('RGBA')


def save_png(image, relative, size=DECAL_TEXTURE_SIZE):
    from PIL import Image
    if max(image.size) > size:
        image = image.resize((size, size), Image.LANCZOS)
    out = CONTENT / relative
    out.parent.mkdir(parents=True, exist_ok=True)
    image.save(out)


def build_vmat(stock_vmat, materials):
    """Stock decal vmat -> ours: gray colour texture (own .vtex, DXT5), normal/AO re-exported
    as PNG (the material compile builds them; a stock compiled .vtex can not be referenced),
    no blood aging (it could tint the decal back towards red/brown)."""
    from PIL import Image
    text = decompile(stock_vmat).read_text(encoding='utf-8')
    compiled = dict(re.findall(r'"(g_t\w+)"\s+"([^"]+\.vtex)"', text))
    color = compiled['g_tColor']
    tex_name = re.sub(r'[^a-z0-9]+', '_', Path(color).stem.split('_tga_')[0].lower())
    if tex_name not in materials['textures']:
        r, _, _, a = stock_png(color).split()
        save_png(Image.merge('RGBA', (r, r, r, a)), f'{MAT_DIR}/{tex_name}.png')
        (CONTENT / MAT_DIR / f'{tex_name}.vtex').write_text(
            VTEX % {'src': f'{MAT_DIR}/{tex_name}.png', 'max': DECAL_TEXTURE_SIZE}, encoding='utf-8')
        materials['textures'].append(tex_name)
    extra = {}
    for key, param, suffix in (('g_tNormal', 'TextureNormal', 'normal'),
                               ('g_tAmbientOcclusion', 'TextureAmbientOcclusion', 'ao')):
        if key not in compiled:
            continue
        stem = re.sub(r'[^a-z0-9]+', '_', Path(compiled[key]).stem.split('_tga_')[0].lower())
        relative = f'{MAT_DIR}/{stem}.png'
        if relative not in materials['detail']:
            materials['detail'].append(relative)
            image = stock_png(compiled[key])
            if suffix == 'ao':  # single channel (R)
                r = image.split()[0]
                image = Image.merge('RGB', (r, r, r))
            else:
                image = image.convert('RGB')
            save_png(image, relative, DECAL_DETAIL_SIZE)
        extra[param] = relative
    lines = []
    # the compiler rebuilds this block from the Texture* inputs
    text = re.sub(r'"Compiled Textures"\s*\{[^}]*\}', '', text)
    for line in text.splitlines():
        stripped = line.strip()
        if stripped.startswith('"F_BLOOD_AGING"'):
            line = line.replace('"1"', '"0"')
        elif stripped.startswith('"TextureColor"'):
            line = re.sub(r'"TextureColor"\s+"[^"]*"', f'"TextureColor"	"{MAT_DIR}/{tex_name}.vtex"', line)
        else:
            for param, relative in extra.items():
                if stripped.startswith(f'"{param}"'):
                    line = re.sub(rf'"{param}"\s+"[^"]*"', f'"{param}"	"{relative}"', line)
        lines.append(line)
    name = f'{MAT_DIR}/{Path(stock_vmat).stem}.vmat'
    out = CONTENT / name
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text('\n'.join(lines) + '\n', encoding='utf-8')
    return name


def collect(roots):
    """Stock tree under the csblood roots: engine path -> definition, plus decal flags."""
    tree = {}
    pending = [f'particles/blood_impact/blood_impact_{r}.vpcf' for r in roots]
    while pending:
        path = pending.pop()
        if path in tree:
            continue
        tree[path] = load_stock(path)
        pending.extend(children_of(tree[path]))
    return tree


def main():
    decompile.entries = vpk.entries(PAK)
    tree = collect(ROOTS)
    materials = {'vmat': {}, 'textures': [], 'detail': [], 'decal_children': {}}
    for path, definition in tree.items():
        materials['decal_children'][path] = is_decal(definition)
        for r in definition.get('m_Renderers', []):
            for m in r.get('m_vecProjectedMaterials', []):
                stock = str(m.get('m_hMaterial', ''))
                if stock and stock not in materials['vmat']:
                    materials['vmat'][stock] = build_vmat(stock, materials)

    outputs = {}
    for set_id in SETS:
        for path, definition in tree.items():
            decal = materials['decal_children'][path]
            name = copy_name(path, set_id, decal)
            if name in outputs:
                continue
            outputs[name] = transform(definition, set_id, decal, materials)

    for name, definition in outputs.items():
        out = CONTENT / name
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_text(HEADER + kv3.dumps(definition) + '\n', encoding='utf-8')

    # compile order for build.ps1: textures, materials, leaf systems first
    order = [f'{MAT_DIR}/{t}.vtex' for t in materials['textures']]
    order += sorted(set(materials['vmat'].values()))
    depth = {}

    def level(path):
        if path not in depth:
            depth[path] = 1 + max([level(c) for c in children_of(tree[path])] or [0])
        return depth[path]
    for set_id in SETS:
        for path in sorted(tree, key=level):
            name = copy_name(path, set_id, materials['decal_children'][path])
            if name not in order:
                order.append(name)
    (CONTENT / 'compile_order.txt').write_text('\n'.join(order) + '\n', encoding='utf-8')
    print(f'{len(outputs)} systems, {len(materials["vmat"])} materials, {len(materials["textures"])} textures')


if __name__ == '__main__':
    main()
