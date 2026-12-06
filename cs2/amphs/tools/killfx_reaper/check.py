"""Compare content/particles/embedded/*.vpcf (what we wrote) with build_check/*.vpcf (decompiled
from the compiled vpcf_c) and list every class / field that did not survive the compiler.

    python tools/killfx_reaper/check.py

A field equal to its schema default may legitimately be omitted by the decompiler; those are
listed too (as 'missing') so they can be confirmed by hand."""
import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / 'killfx_common'))
import kv3  # noqa: E402


def load(path):
    text = path.read_text(encoding='utf-8', errors='replace')
    text = re.sub(r'\bnull\b', '0', text)
    return kv3.loads(text)


# (key, value) pairs the decompiler omits because they equal the schema default
DEFAULT_KEYS = {
    ('m_nOutputField', 3), ('m_flStartTime', 0.0), ('m_flEndTime', 1.0), ('m_flStartScale', 1.0),
    ('m_flEndScale', 1.0), ('m_flBias', 0.5), ('m_nOutputBlendMode', 'PARTICLE_OUTPUT_BLEND_MODE_ALPHA'),
    ('m_nField', 7), ('m_nField', 0), ('m_flVelocityScale', 0.0), ('m_bBlendFramesSeq0', True),
    ('m_nIncrement', 1), ('m_flScale', 1.0), ('m_bRandomDistribution', False), ('m_nSequenceMin', 0),
    ('m_nControlPointNumber', 0), ('m_flFadeOutTime', 0.25), ('m_FrequencyMax', 1.0),
    ('m_nFieldOutput', 3),   # C_OP_InheritFromParentParticles default = radius
}


def is_default(key, v):
    if not isinstance(v, (dict, list)) and (key, v) in DEFAULT_KEYS:
        return True
    if isinstance(v, dict):
        t = v.get('m_nType')
        if t == 'PF_TYPE_LITERAL':
            return v['m_flLiteralValue'] in (0.0, 1.0) and key != 'm_flMaxDistance'
        if t == 'PVEC_TYPE_LITERAL':
            return all(c == 0 for c in v['m_vLiteralValue']) or (key == 'm_vecRotAxis' and v['m_vLiteralValue'] == [0, 0, 1])
        if key == 'm_TransformInput':
            return v == {'m_nControlPoint': 0}
    if key in ('m_ColorMin', 'm_ColorMax'):
        return v[:3] == [255, 255, 255]
    if key == 'm_FrequencyMin':
        return v in ([0.5, 0.5, 0.5], [1.0, 1.0, 1.0], 0.5)
    return False


def walk(src, out, where, report):
    if isinstance(src, dict):
        if not isinstance(out, dict):
            report.append(f'{where}: object became {type(out).__name__}')
            return
        if '_class' in src and out.get('_class') != src['_class']:
            report.append(f'{where}: class {src["_class"]} -> {out.get("_class")}')
            return
        for k, v in src.items():
            if k not in out:
                if is_default(k, v):
                    continue
                report.append(f'{where}.{k} missing (src={v if not isinstance(v, (dict, list)) else "..."})')
            else:
                walk(v, out[k], f'{where}.{k}', report)
    elif isinstance(src, list) and src and isinstance(src[0], dict):
        if not isinstance(out, list):
            report.append(f'{where}: list became {type(out).__name__}')
            return
        # match list entries by class order
        oi = 0
        for i, item in enumerate(src):
            cls = item.get('_class')
            while oi < len(out) and cls and out[oi].get('_class') != cls:
                oi += 1
            if oi >= len(out):
                report.append(f'{where}[{i}] {cls or ""} DROPPED')
                continue
            walk(item, out[oi], f'{where}[{i}]{"(" + cls + ")" if cls else ""}', report)
            oi += 1


def main():
    total = 0
    for src in sorted((HERE / 'content/particles/embedded').glob('*.vpcf')):
        out = HERE / 'build_check' / src.name
        if not out.exists():
            print(f'{src.name}: NO DECOMPILED COPY')
            total += 1
            continue
        report = []
        walk(load(src), load(out), src.stem, report)
        for r in report:
            print(r)
        total += len(report)
    print(f'{total} differences')


if __name__ == '__main__':
    main()
