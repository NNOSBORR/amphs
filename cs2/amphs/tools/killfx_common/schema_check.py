"""Check every _class / enum-looking string / m_ field in tools/killfx_*/content vpcf
against the CS2 schema dump (the resource compiler accepts unknown names silently).
usage: python schema_check.py [group ...]"""
import re, sys
from pathlib import Path
SDK = Path(r'C:\Users\mahir\source\repos\HELPS\dumps\latest\sdk')
schema = ''.join(p.read_text(errors='ignore') for p in SDK.glob('*.hpp'))
words = set(re.findall(r'\b\w+\b', schema))
# Not schema members: m_Curve (CPiecewiseCurve) keys as Valve's own vpcf write them,
# and collision group names (free strings).
words |= {'m_spline', 'm_tangents', 'm_vDomainMins', 'm_vDomainMaxs', 'm_flSlopeIncoming', 'm_flSlopeOutgoing',
          'm_nIncomingTangent', 'm_nOutgoingTangent', 'CURVE_TANGENT_FREE', 'CURVE_TANGENT_SPLINE',
          'CURVE_TANGENT_LINEAR', 'CURVE_TANGENT_CONSTANT', 'DEBRIS', 'NONE', 'INTERACTIVE'}
tools = Path(__file__).resolve().parents[1]
groups = sys.argv[1:] or [p.name[7:] for p in tools.glob('killfx_*') if p.name != 'killfx_common']
bad_total = 0
for g in groups:
    bad = {}
    for f in (tools / f'killfx_{g}' / 'content/particles/embedded').glob('*.vpcf'):
        t = f.read_text(errors='ignore')
        names = set(re.findall(r'_class = "(\w+)"', t))
        names |= set(re.findall(r'= "([A-Z][A-Z0-9_]{3,})"', t))
        names |= set(re.findall(r'\b(m_\w+)\s*=', t))
        for n in names:
            if n not in words:
                bad.setdefault(n, set()).add(f.stem)
    bad_total += len(bad)
    print(f'[{g}]', 'OK' if not bad else '')
    for n, fs in sorted(bad.items()):
        print(f'   unknown {n}  ({", ".join(sorted(fs))[:120]})')
sys.exit(1 if bad_total else 0)
