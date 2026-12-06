"""Query decompiled Valve vpcf corpus.
usage: vq.py ops CLASS [n]        -> print n compact instances of operator CLASS
       vq.py input TYPE [n]       -> list where float/vec input of TYPE appears (class.field)
       vq.py file PATH            -> compact dump of a file
"""
import re, sys, json, os, glob
# decompiled Valve corpus: Source2Viewer-CLI -i <CS2>/game/csgo/pak01_dir.vpk -e vpcf_c -f particles/ -d -o <dir>
ROOT = os.environ.get('VALVE_VPCF', os.path.join(os.environ.get('TEMP', '.'), 'valve_vpcf'))
def parse(text):
    text = re.sub(r'<!--.*?-->', '', text, flags=re.S)
    toks = re.findall(r'"(?:[^"\\]|\\.)*"|[{}\[\]=,]|[^\s{}\[\]=,]+', text)
    i = 0
    def val():
        nonlocal i
        t = toks[i]; i += 1
        if t == '{':
            r = {}
            while toks[i] != '}':
                k = toks[i]; i += 1
                assert toks[i] == '=', (k, toks[i-3:i+3]); i += 1
                r[k] = val()
                if toks[i] == ',': i += 1
            i += 1; return r
        if t == '[':
            r = []
            while toks[i] != ']':
                r.append(val())
                if toks[i] == ',': i += 1
            i += 1; return r
        if ':' in t and not t.startswith('"'):
            pre, _, rest = t.partition(':')
            if rest == '':
                return pre + ':' + val()
            return t
        if t.startswith('"'): return json.loads(t)
        if t in ('true','false'): return t == 'true'
        try: return float(t) if any(c in t for c in '.eE') else int(t)
        except ValueError: return t
    return val()

DEF_KEYS = {'m_flLOD0','m_flLOD1','m_flLOD2','m_flLOD3','m_flNoiseOutputMin','m_flNoiseOutputMax','m_flNoiseScale','m_vecNoiseOffsetRate','m_flNoiseOffset','m_nNoiseOctaves','m_nNoiseTurbulence','m_nNoiseType','m_nNoiseModifier','m_flNoiseTurbulenceScale','m_flNoiseTurbulenceMix','m_flNoiseImgPreviewScale','m_bNoiseImgPreviewLive','m_nBiasType','m_flBiasParameter','m_nRandomMode','m_flRandomMin','m_flRandomMax','m_nScalarAttribute','m_nVectorAttribute','m_nVectorComponent','m_nControlPoint','m_flMultFactor','m_flInput0','m_flInput1','m_flOutput0','m_flOutput1','m_nInputMode','m_Curve','m_flLiteralValue'}
def compact_input(d):
    t = d.get('m_nType'); m = d.get('m_nMapType')
    keep = {'m_nType': t}
    if m and m != 'PF_MAP_TYPE_DIRECT': keep['m_nMapType'] = m
    if t == 'PF_TYPE_LITERAL': keep['v'] = d.get('m_flLiteralValue')
    if t and 'RANDOM' in t: keep['rnd'] = [d.get('m_flRandomMin'), d.get('m_flRandomMax'), d.get('m_nRandomMode')]
    if t in ('PF_TYPE_CONTROL_POINT_COMPONENT',): keep['cp'] = [d.get('m_nControlPoint'), d.get('m_nVectorComponent')]
    if t in ('PF_TYPE_PARTICLE_FLOAT',): keep['attr'] = d.get('m_nScalarAttribute')
    if t == 'PF_TYPE_PARTICLE_NOISE': keep['noise'] = {k: d.get(k) for k in ('m_flNoiseOutputMin','m_flNoiseOutputMax','m_flNoiseScale','m_vecNoiseOffsetRate','m_nNoiseType','m_nNoiseOctaves')}
    if m in ('PF_MAP_TYPE_REMAP','PF_MAP_TYPE_REMAP_BIASED','PF_MAP_TYPE_CURVE','PF_MAP_TYPE_NOTCHED'):
        keep['in'] = [d.get('m_flInput0'), d.get('m_flInput1')]; keep['out'] = [d.get('m_flOutput0'), d.get('m_flOutput1')]; keep['mode'] = d.get('m_nInputMode')
    if m == 'PF_MAP_TYPE_CURVE':
        keep['curve'] = [(p['x'], p['y']) for p in d.get('m_Curve', {}).get('m_spline', [])]
    if m == 'PF_MAP_TYPE_MULT': keep['mult'] = d.get('m_flMultFactor')
    if m == 'PF_MAP_TYPE_NOTCHED': keep['notch'] = {k: d.get(k) for k in d if 'Notch' in k}
    return keep
def compact(o):
    if isinstance(o, dict):
        if 'm_nType' in o and 'm_flLiteralValue' in o: return compact_input(o)
        return {k: compact(v) for k, v in o.items() if not (k.startswith('m_flLOD'))}
    if isinstance(o, list): return [compact(v) for v in o]
    return o
def walk_ops(doc):
    for sec in ('m_Emitters','m_Initializers','m_Operators','m_Renderers','m_ForceGenerators','m_Constraints','m_PreEmissionOperators'):
        for op in doc.get(sec, []) or []:
            if isinstance(op, dict): yield sec, op
def files():
    return glob.glob(os.path.join(ROOT, '**', '*.vpcf'), recursive=True)
def load(f):
    try: return parse(open(f, encoding='utf-8', errors='replace').read())
    except Exception as e: return None
DEFAULTS = None
def strip_defaults(op):
    # drop keys equal to the most common value for this class (computed lazily)
    return op
if __name__ == '__main__':
    cmd = sys.argv[1]
    if cmd == 'ops':
        cls = sys.argv[2]; n = int(sys.argv[3]) if len(sys.argv) > 3 else 3
        filt = sys.argv[4] if len(sys.argv) > 4 else None
        got = 0
        for f in files():
            txt = open(f, encoding='utf-8', errors='replace').read()
            if f'"{cls}"' not in txt: continue
            if filt and filt not in txt: continue
            d = load(f)
            if not d: continue
            for sec, op in walk_ops(d):
                if op.get('_class') == cls:
                    print('##', os.path.relpath(f, ROOT))
                    c = compact(op)
                    print(json.dumps(c, indent=1)[:6000])
                    got += 1; break
            if got >= n: break
    elif cmd == 'file':
        d = load(sys.argv[2]); print(json.dumps(compact(d), indent=1))
    elif cmd == 'input':
        typ = sys.argv[2]; n = int(sys.argv[3]) if len(sys.argv) > 3 else 40
        from collections import Counter
        c = Counter(); ex = {}
        for f in files():
            txt = open(f, encoding='utf-8', errors='replace').read()
            if typ not in txt: continue
            d = load(f)
            if not d: continue
            for sec, op in walk_ops(d):
                def rec(o, path):
                    if isinstance(o, dict):
                        if o.get('m_nType') == typ or o.get('m_nMapType') == typ or o.get('m_nInputMode') == typ:
                            key = op.get('_class') + '.' + path
                            c[key] += 1; ex.setdefault(key, (os.path.relpath(f, ROOT), compact_input(o) if 'm_flLiteralValue' in o else None))
                        for k, v in o.items(): rec(v, (path + '.' + k) if path else k)
                    elif isinstance(o, list):
                        for v in o: rec(v, path)
                rec(op, '')
        for k, v in c.most_common(n): print(v, k, '|', ex[k][0], '|', json.dumps(ex[k][1])[:400])
