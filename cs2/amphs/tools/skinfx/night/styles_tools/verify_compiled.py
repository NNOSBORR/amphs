"""Decompile compiled skinfx vpcf_c and compare every authored field with what survived.
usage: verify_compiled.py <name filter substring>...  (empty = all)"""
import os, sys, subprocess, json
sys.path.insert(0, os.path.dirname(__file__))
import vq

CS2 = r'F:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive'
SRC = r'C:\Users\mahir\source\repos\ImGuiMenu-s\amphs.club\cs2\amphs\tools\skinfx\content\particles\embedded'
OUT = os.path.join(CS2, r'game\csgo_addons\amphs_skinfx\particles\embedded')
DEC = os.path.join(os.environ.get('TEMP', '.'), 'skinfx_decompiled')
CLI = r'C:\Users\mahir\Tools\Source2Viewer\Source2Viewer-CLI.exe'
os.makedirs(DEC, exist_ok=True)

def norm(v):
    if isinstance(v, str) and v.startswith('resource:'):
        return v.split(':', 1)[1].strip('"')
    if isinstance(v, bool): return v
    if isinstance(v, (int, float)): return round(float(v), 4)
    return v

def compare(a, b, path, issues):
    """a = authored, b = decompiled"""
    if isinstance(a, dict):
        if not isinstance(b, dict):
            issues.append(f'{path}: authored dict, got {str(b)[:60]}'); return
        for k, v in a.items():
            if k not in b:
                issues.append(f'{path}.{k}: MISSING (authored {json.dumps(v)[:80]})')
            else:
                compare(v, b[k], f'{path}.{k}', issues)
    elif isinstance(a, list):
        if not isinstance(b, list) or len(a) != len(b):
            issues.append(f'{path}: list len {len(a)} vs {len(b) if isinstance(b, list) else b}'); return
        for i, (x, y) in enumerate(zip(a, b)):
            compare(x, y, f'{path}[{i}]', issues)
    else:
        if norm(a) != norm(b):
            issues.append(f'{path}: {a!r} -> {b!r}')

filters = sys.argv[1:]
total = 0
for f in sorted(os.listdir(SRC)):
    if not f.endswith('.vpcf') or (filters and not any(x in f for x in filters)):
        continue
    src = os.path.join(SRC, f)
    comp = os.path.join(OUT, f + '_c')
    if not os.path.exists(comp):
        print('NOT COMPILED', f); continue
    dec = os.path.join(DEC, f)
    subprocess.run([CLI, '-i', comp, '-d', '-o', dec], capture_output=True)
    a = vq.parse(open(src, encoding='utf-8').read())
    b = vq.parse(open(dec, encoding='utf-8').read())
    issues = []
    compare(a, b, f[:-5], issues)
    # MISSING keys whose authored value is a typical default are fine; flag the rest
    real = [i for i in issues if not any(d in i for d in (
        "m_nIncrement: MISSING (authored 1)", "m_flLiteralValue: MISSING (authored 0.0)",
        "m_flRandomMin: MISSING (authored 0.0)", "m_flRandomMax: MISSING (authored 1.0)",
        "m_flInput0: MISSING (authored 0.0)", "m_flInput1: MISSING (authored 1.0)",
        "m_flOutput0: MISSING (authored 0.0)", "m_flOutput1: MISSING (authored 1.0)",
        "m_flNoiseOutputMin: MISSING (authored 0.0)", "m_flNoiseOutputMax: MISSING (authored 1.0)",
        "m_nNoiseOctaves: MISSING (authored 1)", "m_flNotchedRangeMin: MISSING (authored 0.0)",
        "m_flNotchedRangeMax: MISSING (authored 1.0)", "m_flNotchedOutputOutside: MISSING (authored 0.0)",
        "m_flNotchedOutputInside: MISSING (authored 1.0)", "m_flInterpInput0: MISSING (authored 0.0)",
        "m_flInterpInput1: MISSING (authored 1.0)", "m_nVectorComponent: MISSING (authored 0)",
        "m_flAnimationRate: MISSING (authored 1.0)"))]
    total += len(real)
    print(('OK  ' if not real else 'BAD ') + f + (f'  ({len(issues) - len(real)} default-only)' if issues else ''))
    for i in real:
        print('     ', i)
print('real issues:', total)
