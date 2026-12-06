"""Tabela markdown dos melhores candidatos (com dedupe espacial) a partir do CSV do find_spots.

Uso: python -I report.py de_mirage [--data C:/Users/mahir/cs2_mapdata] [--n 15] [--reach] [--nav] [--e5 2]
     [--reasons cross_mesh,t_junction] [--kind feet|duck_lift] [--v1]   (--v1 le spots_v1.csv, formato antigo)

v2: --visible-first = paredes visiveis antes das de playerclip; --reach = alcancavel (pulo ou duck no ar) de um chao a <=48 u; --nav = chao perto do nav mesh (area jogavel);
    --e5 N = so e5 >= N (2 = a BVH poe o triangulo de baixo primeiro em todos os shapes; 1 = depende da ordem
    entre shapes).
"""
import argparse
import csv
import math
import os
import sys

DATA = r'C:\Users\mahir\cs2_mapdata'
F_STAND, F_DUCK, F_JUMP, F_DUCKREACH, F_WJ, F_AIR, F_OPEN, F_MAT = 1, 2, 4, 8, 16, 32, 64, 128
F_CLIP, F_FLOOR, F_HULL, F_MIX, F_UNW, F_SLOPED, F_NAV = 256, 512, 1024, 2048, 4096, 8192, 16384


def load(mapname, data, v1=False):
    with open(os.path.join(data, mapname, 'spots_v1.csv' if v1 else 'spots.csv'), encoding='utf-8') as f:
        return list(csv.DictReader(f))


def pick(rows, n, kind=None, reasons=None, reach=False, nav=False, e5=0, sep_xy=96.0, sep_z=24.0, v1=False):
    out = []
    for r in rows:
        if kind and r['kind'] != kind:
            continue
        fl = int(r['flags'])
        if v1:
            if reasons and r['type'] not in reasons:
                continue
            if reach and not fl & (4 | 8):
                continue
            z = float(r['seam_z'])
        else:
            if reasons and r['reason'] not in reasons:
                continue
            if reach and not fl & (F_JUMP | F_DUCKREACH):
                continue
            if nav and not fl & F_NAV:
                continue
            if int(r['e5']) < e5:
                continue
            z = float(r['seam_z'])
        x, y = float(r['origin_x']), float(r['origin_y'])
        if any(math.hypot(x - a, y - b) < sep_xy and abs(z - c) < sep_z for a, b, c in
               ((float(o['origin_x']), float(o['origin_y']), float(o['seam_z'])) for o in out)):
            continue
        out.append(r)
        if len(out) >= n:
            break
    return out


def flags_short(fl):
    s = []
    s.append('S' if fl & F_STAND else 'D' if fl & F_DUCK else '-')
    if fl & F_WJ:
        s.append('wj')
    if fl & F_NAV:
        s.append('nav')
    if fl & F_HULL:
        s.append('hull')
    if fl & F_UNW:
        s.append('unw')
    if fl & F_MAT:
        s.append('mat')
    if fl & F_CLIP:
        s.append('clip')
    if fl & F_MIX:
        s.append('mix')
    if fl & F_OPEN:
        s.append('open')
    return ' '.join(s)


def table(rows):
    s = ['| # | score | tipo / motivo | e5 | costura z | h chão | len | flags | pés na costura (1 u acima) | pular encostado / do chão |',
         '|---|---|---|---|---|---|---|---|---|---|']
    for i, r in enumerate(rows, 1):
        fl = int(r['flags'])
        j = r['setpos_jump']
        if j and float(r['wj_dist']) > 0:
            j += ' (chão a %d u da parede)' % int(float(r['wj_dist']))
        s.append('| %d | %s | %s / %s | %s | %.2f | %s | %s | %s | `%s` | %s |' % (
            i, r['score'], r['kind'], r['reason'], r['e5'], float(r['seam_z']), r['h_above_floor'] or '—', r['len'],
            flags_short(fl), r['setpos'], ('`%s`' % j) if j else '—'))
    return '\n'.join(s)


def table_v1(rows):
    s = ['| # | score | tipo | costura z | h chão | eps | n.z contato | len | flags | comando de teste |',
         '|---|---|---|---|---|---|---|---|---|---|']
    for i, r in enumerate(rows, 1):
        s.append('| %d | %s | %s/%s | %s | %s | %s | %s | %s | %s | `%s` |' % (
            i, r['score'], r['kind'], r['type'], r['seam_z'], r['h_above_floor'], r['eps'], r['cn_z'], r['len'],
            r['flags'], r['setpos']))
    return '\n'.join(s)


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('map')
    ap.add_argument('--data', default=DATA)
    ap.add_argument('--n', type=int, default=15)
    ap.add_argument('--kind')
    ap.add_argument('--reasons')
    ap.add_argument('--types', help='(v1) tipos')
    ap.add_argument('--reach', action='store_true')
    ap.add_argument('--nav', action='store_true')
    ap.add_argument('--e5', type=int, default=0)
    ap.add_argument('--v1', action='store_true')
    ap.add_argument('--visible-first', action='store_true', help='paredes visiveis antes de playerclip (flag clip)')
    a = ap.parse_args()
    try:
        sys.stdout.reconfigure(encoding='utf-8')
    except Exception:
        pass
    rs = a.reasons or a.types
    allr = load(a.map, a.data, a.v1)
    if a.visible_first and not a.v1:
        allr = [r for r in allr if not int(r['flags']) & F_CLIP] + [r for r in allr if int(r['flags']) & F_CLIP]
    rows = pick(allr, a.n, a.kind, rs.split(',') if rs else None, a.reach, a.nav, a.e5, v1=a.v1)
    print(table_v1(rows) if a.v1 else table(rows))
