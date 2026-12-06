"""Os pets 3D. ORDEM ACOPLADA com o C++ (custom_pet.hpp k_builtin_names e os
indices de peca em impl/pet_rig.cpp): pets so por APPEND (o indice fica salvo na
config). A ordem das PECAS de cada pet pode mudar junto com o anim_* do C++.

Cada pet = lista de pecas. Peca = malhas modeladas em volta do PIVO dela (0,0,0)
+ pai + posicao/angulo de repouso no espaco do pai. O pivo e onde a peca gira
(perna no quadril, asa no ombro, palpebra no centro do olho). O C++ anima so os
deltas em cima do repouso.

Materiais (dict nome -> spec):
  tinted(tex, base)  textura pintada com o corpo em cinza; cor = base (variantes = outra cor)
  solid(cor)         cor lisa recoloravel
  fixed(cor | Tex)   nao muda com a variante (olho, bico, brilho)
  extras: opacity, illum, rough, metal, backfaces

Lado: +Y = esquerda do pet. Roll positivo inclina o "cima" da peca pra -Y.
"""
import math

import numpy as np

from meshlib import (smooth_normals, bezier, cone, cylinder, ellipsoid, implicit_star, membrane, revolve, rot_matrix, sph_dir, star_prism, superellipsoid, torus, tube)
from texlib import Tex, rgb


def tinted(tex, base, **kw):
    return {'tex': tex, 'base': base, 'recolor': True, **kw}


def solid(color, **kw):
    return {'tex': color, 'base': color, 'recolor': True, **kw}


def fixed(color, **kw):
    return {'tex': color, **kw}


class Part:
    def __init__(self, name, parent=-1, pos=(0, 0, 0), ang=(0, 0, 0), meshes=()):
        self.name, self.parent, self.pos, self.ang, self.meshes = name, parent, tuple(float(x) for x in pos), tuple(ang), list(meshes)


class Pet:
    def __init__(self, name, parts, mats, hover=0.0):
        self.name, self.parts, self.mats, self.hover = name, parts, mats, hover


def surface_point(center, radii, az, el, push=0.0):
    d = sph_dir(az, el)
    r = [radii] * 3 if not isinstance(radii, (list, tuple)) else radii
    return [center[i] + d[i] * (r[i] + push) for i in range(3)]


def lids(parent, center, radii, az, el, mat, size):
    """Par de palpebras (casquinha lisa da cor do corpo) em cima dos olhos pintados em +-az."""
    out = []
    for s, n in ((1, 'lid_l'), (-1, 'lid_r')):
        out.append(Part(n, parent, surface_point(center, radii, s * az, el, -0.18), (-el, s * az, 0),
                        [ellipsoid(mat, (0, 0, 0), (0.6, size[0], size[1]), 18, 12)]))
    return out


# ================================================================ 0 blobby
def blobby():
    c, r = (0, 0, 9.2), (8.0, 8.0, 7.6)
    t = Tex()
    t.gradient(-14, -52, 0.68)
    t.soft(0, 46, 46, 30, 1.2, blur=14)
    t.ell(-6, 60, 15, 9, rgb(0xF3E8FC, 230))
    t.ell(10, 64, 5, 3, rgb(0xFFFFFF, 220))
    for s in (-1, 1):
        t.eye(s * 17, -4, 7.5, 10.5, iris=0x5B3590)
        t.blush(s * 31, -15, 7, 3.4)
    t.smile(0, -13, 4.5, 2.6)
    mats = {'body': tinted(t, 0x9A4FD0, rough=0.38), 'skin': solid(0x9A4FD0, rough=0.38), 'leg': solid(0x7A36B0, rough=0.5)}
    parts = [
        Part('body', -1, (0, 0, 0), meshes=[ellipsoid('body', c, r, 56, 34)]),
        Part('leg_l', 0, (0.4, 3.6, 3.9), meshes=[ellipsoid('leg', (0, 0, -1.8), (2.2, 2.0, 2.4), 24, 16)]),
        Part('leg_r', 0, (0.4, -3.6, 3.9), meshes=[ellipsoid('leg', (0, 0, -1.8), (2.2, 2.0, 2.4), 24, 16)]),
    ] + lids(0, c, r, 17, -4, 'skin', (1.15, 1.6))
    return Pet('blobby', parts, mats)


# ================================================================ 1 smiley
def smiley():
    c, r = (0, 0, 9.0), (9.0, 9.0, 9.0)
    t = Tex()
    t.gradient(-25, -65, 0.78)
    t.soft(-28, 42, 18, 12, 1.25, blur=8)
    t.ell(-30, 46, 9, 5, rgb(0xFFFBE0, 220))
    for s in (-1, 1):
        t.ell(s * 13, 14, 4.8, 9.8, rgb(0x231405))
        t.ell(s * 13 + 1.5, 19, 1.8, 3.0, rgb(0xFFFFFF))
        t.blush(s * 30, -6, 7, 3.5, 0xFF9E7A)
    t.half_down(0, -4, 30, 28, rgb(0x3A1404))
    t.ell(3, -24, 13, 6, rgb(0xFF5A6E))
    t.poly([(-29, -4), (29, -4), (27, -9), (-27, -9)], rgb(0xFFFFFF))
    mats = {'body': tinted(t, 0xFFD21A, rough=0.3), 'skin': solid(0xFFD21A, rough=0.3)}
    parts = [Part('body', -1, (0, 0, 0), meshes=[ellipsoid('body', c, r, 56, 34)])]
    for s, n in ((-1, 'lid_l'), (1, 'lid_r')):
        parts.append(Part(n, 0, surface_point(c, r, s * 13, 14, -0.15), (-14, s * 13, 0),
                          [ellipsoid('skin', (0, 0, 0), (0.6, 0.9, 1.7), 18, 12)]))
    return Pet('smiley', parts, mats)


# ================================================================ 2 ghost
def ghost():
    t = Tex()
    t.gradient(-40, -90, 0.88)
    for s in (-1, 1):
        t.dot_eye(s * 13, -2, 5.0, 8.5, 0x22202E)
        t.blush(s * 26, -16, 6.5, 3.2)
    t.ell(0, -22, 3.6, 4.6, rgb(0x3A3550))
    t.ell(0, -23.5, 2.2, 2.2, rgb(0xFF7A9A))
    prof = []
    for k in range(17):
        a = math.radians(90 - k * (90 / 16))
        prof.append((6.5 * math.cos(a) + 1e-4, 13 + 6.5 * math.sin(a)))
    for k in range(1, 11):
        prof.append((6.5 + 0.1 * k, 13 - k * 0.75))
    nu = 56
    body = revolve('ghost', prof, nu=nu)
    last = body.P[-(nu + 1):]
    for i in range(nu + 1):
        last[i][2] += 0.9 * math.sin(6 * 2 * math.pi * i / nu)
    body.P[-(nu + 1):] = last
    mats = {'ghost': tinted(t, 0xF4F7FF, opacity=0.9, backfaces=True, rough=0.55), 'plain': solid(0xF4F7FF, opacity=0.9, rough=0.55)}
    parts = [
        Part('body', -1, (0, 0, 0), meshes=[body]),
        Part('arm_l', 0, (0.5, 6.4, 9.5), meshes=[ellipsoid('plain', (0, 1.3, -0.6), (1.3, 1.9, 1.2), 18, 12)]),
        Part('arm_r', 0, (0.5, -6.4, 9.5), meshes=[ellipsoid('plain', (0, -1.3, -0.6), (1.3, 1.9, 1.2), 18, 12)]),
    ]
    return Pet('ghost', parts, mats, hover=3.0)


# ================================================================ 3 slime
def slime():
    c, r = (0, 0, 6.4), (9.0, 9.0, 6.6)
    t = Tex()
    t.gradient(-8, -60, 0.72)
    t.ell(-30, 42, 15, 9, rgb(0xF0FFF0, 230))
    t.ell(-14, 52, 5, 3, rgb(0xFFFFFF, 230))
    for s in (-1, 1):
        t.eye(s * 14, 14, 5.5, 8, iris=0x1E5A2A)
        t.blush(s * 27, 2, 6, 3)
    t.smile(0, 4, 7, 4.5, 2.0, 0x14401A)
    mats = {'slime': tinted(t, 0x6EE36E, opacity=0.84, rough=0.12), 'skin': solid(0x6EE36E, opacity=0.9, rough=0.12),
            'core': solid(0x2E9E3E, rough=0.4), 'bubble': fixed(0xFFFFFF, opacity=0.55, rough=0.1)}
    parts = [
        Part('body', -1, (0, 0, 0), meshes=[ellipsoid('slime', c, r, 56, 34)]),
        Part('core', 0, (-1.0, 0, 3.6), meshes=[ellipsoid('core', (0, 0, 0), (2.4, 2.4, 2.0), 20, 12)]),
        Part('bubble_0', 0, (-2.5, 2.0, 3.0), meshes=[ellipsoid('bubble', (0, 0, 0), 0.9, 12, 8)]),
        Part('bubble_1', 0, (1.5, -3.0, 3.0), meshes=[ellipsoid('bubble', (0, 0, 0), 0.7, 12, 8)]),
        Part('bubble_2', 0, (-1.0, -1.0, 3.0), meshes=[ellipsoid('bubble', (0, 0, 0), 0.6, 12, 8)]),
    ] + lids(0, c, r, 14, 14, 'skin', (1.05, 1.3))
    return Pet('slime', parts, mats)


# ================================================================ 4 kitty
def kitty():
    tb = Tex()
    tb.gradient(-12, -50, 1.25)
    for az in (150, 172, -164, -142):
        tb.shade(az, 40, 4.5, 26, 0.7)
    th = Tex()
    th.soft(0, -20, 32, 14, 1.3, blur=6)
    for az in (-9, 0, 9):
        th.shade(az, 60, 2.4, 11, 0.7)
    for s in (-1, 1):
        th.eye(s * 22, 6, 7, 10, iris=0x3C9A4A)
        th.blush(s * 34, -9, 6, 3)
        th.line([(s * 8, -15), (s * 36, -11)], 0.8, rgb(0xFFFFFF, 220))
        th.line([(s * 8, -19), (s * 36, -23)], 0.8, rgb(0xFFFFFF, 220))
    th.poly([(-4.5, -7), (4.5, -7), (0, -12)], rgb(0xFF8FA6))
    th.arc(-3.5, -13, 3.5, 3, 200, 360, 1.0, rgb(0x5A2A10))
    th.arc(3.5, -13, 3.5, 3, 180, 340, 1.0, rgb(0x5A2A10))
    mats = {'fur': tinted(tb, 0xF0953A, rough=0.7), 'head': tinted(th, 0xF0953A, rough=0.7),
            'plain': solid(0xF0953A, rough=0.7), 'paw': solid(0xFFE0BF, rough=0.7), 'pink': fixed(0xFF9EB0, rough=0.6)}
    hc, hr = (0, 0, 0), (4.7, 4.7, 4.4)
    parts = [
        Part('body', -1, (0, 0, 0), meshes=[ellipsoid('fur', (-1.5, 0, 7.2), (6.6, 4.2, 4.3), 48, 30)]),
        Part('head', 0, (4.6, 0, 12.2), meshes=[ellipsoid('head', hc, hr, 48, 30)]),
    ]
    for s, n in ((1, 'ear_l'), (-1, 'ear_r')):
        base = surface_point(hc, hr, s * 36, 48, -0.7)
        parts.append(Part(n, 1, base, (0, 0, -s * 16), [cone('plain', (0, 0, 0), (0, 0, 1), 1.9, 3.8, 28),
                                                         cone('pink', (0.5, 0, 0.25), (0.25, 0, 1), 1.1, 2.6, 20, cap=False)]))
    tail_pts = [(0, 0, 0), (-1.6, 0, 1.8), (-2.2, 0, 4.2), (-1.6, 0, 6.6), (-0.2, 0, 8.0), (1.0, 0, 8.4)]
    parts.append(Part('tail', 0, (-7.6, 0, 8.6), meshes=[tube('plain', tail_pts, [1.05, 1.0, 0.95, 0.9, 0.85, 0.8], 18)]))
    for n, x, y in (('leg_fl', 2.4, 2.3), ('leg_fr', 2.4, -2.3), ('leg_bl', -5.0, 2.3), ('leg_br', -5.0, -2.3)):
        parts.append(Part(n, 0, (x, y, 4.3), meshes=[ellipsoid('plain', (0, 0, -1.8), (1.35, 1.3, 2.3), 20, 14),
                                                     ellipsoid('paw', (0.35, 0, -3.8), (1.5, 1.35, 0.75), 18, 10)]))
    parts += lids(1, hc, hr, 22, 6, 'plain', (1.05, 1.25))
    return Pet('kitty', parts, mats)


# ================================================================ 5 bat
def bat():
    # cabeca/corpo numa bola so (chibi), orelhonas, tufo no peito, olhos grandes
    t = Tex()
    t.soft(0, -34, 26, 24, 1.55, blur=10)
    t.soft(0, 40, 40, 30, 1.15, blur=14)
    for s in (-1, 1):
        t.eye(s * 20, 6, 8.5, 11.5, iris=0xD6336C, pupil=0x2A0812)
        t.blush(s * 34, -9, 7, 3.4)
    t.smile(0, -10, 6, 3.5, 1.3, 0x1A1024)
    for s in (-1, 1):
        t.poly([(s * 2.6, -12.5), (s * 5.6, -12.5), (s * 4.1, -17.5)], rgb(0xFFFFFF))
    mats = {'body': tinted(t, 0x6A4C93, rough=0.6), 'fur': solid(0x6A4C93, rough=0.6),
            'wing': solid(0x4A3468, rough=0.55, backfaces=True), 'bone': solid(0x3A2752, rough=0.5),
            'inner': fixed(0xFFA6C9, rough=0.6), 'feet': fixed(0x2A1E3A, rough=0.6)}
    c, r = (0, 0, 0), (4.6, 4.9, 4.7)
    body = [ellipsoid('body', c, r, 56, 34)]
    for s in (-1, 1):
        d = sph_dir(s * 30, 52)
        base = [c[i] + d[i] * 3.6 for i in range(3)]
        tip_dir = (0.15, s * 0.45, 1.0)
        body.append(cone('fur', base, tip_dir, 2.0, 4.6, 28))
        body.append(cone('inner', [base[0] + 0.55, base[1], base[2] + 0.3], tip_dir, 1.25, 3.5, 20, cap=False))
    # tufinho de pelo no peito
    for k, (yy, zz) in enumerate(((0, -2.6), (-0.9, -2.2), (0.9, -2.2))):
        body.append(cone('fur', (3.6, yy, zz), (1, 0, -0.6), 0.7, 1.6, 12))
    parts = [Part('body', -1, (0, 0, 0), meshes=body)]

    # asa de morcego: 3 dedos saindo do "pulso", membrana com recortes curvos entre
    # eles, leve curvatura (arqueada pra tras) e ossinhos por cima
    def wing(side):
        wrist = (4.2, 3.2)
        tips = [(10.6, 5.2), (11.8, 1.0), (9.0, -2.6)]
        outline = bezier((0.0, 1.8), (2.4, 4.6), wrist)
        outline += bezier(wrist, (7.6, 5.4), tips[0])
        prev = tips[0]
        for tp in tips[1:]:
            mid = ((prev[0] + tp[0]) / 2 - 1.6, (prev[1] + tp[1]) / 2 - 0.4)
            outline += bezier(prev, mid, tp)
            prev = tp
        outline += bezier(prev, (5.6, -1.6), (0.0, -1.6))
        poly = [(y * side, z) for (y, z) in outline]
        meshes = membrane('wing', poly)
        for m in meshes:
            yy = np.abs(m.P[:, 1])
            m.P[:, 0] += -0.045 * yy * yy * 0.5   # arqueia pra tras na ponta
        bones = []
        w3 = (0.0, wrist[0] * side, wrist[1])
        bones.append(tube('bone', [(0.1, 0.0, 0.0), (-0.3, wrist[0] * side * 0.5, wrist[1] * 0.6), (-0.4, wrist[0] * side, wrist[1])], [0.32, 0.28, 0.26], 8))
        for tp in tips:
            ty = tp[0] * side
            tx = -0.045 * tp[0] * tp[0] * 0.5
            bones.append(tube('bone', [(-0.4, w3[1], w3[2]), (tx * 0.6 - 0.2, (w3[1] + ty) / 2, (w3[2] + tp[1]) / 2 + 0.3), (tx, ty, tp[1])], [0.22, 0.17, 0.1], 8))
        bones.append(ellipsoid('bone', (-0.4, w3[1], w3[2] + 0.4), (0.35, 0.35, 0.8), 10, 6))
        return meshes + bones

    parts.append(Part('wing_l', 0, (-0.8, 3.9, 0.8), meshes=wing(1)))
    parts.append(Part('wing_r', 0, (-0.8, -3.9, 0.8), meshes=wing(-1)))
    parts.append(Part('foot_l', 0, (0, 1.5, -4.3), meshes=[ellipsoid('feet', (0, 0, -0.4), (0.6, 0.5, 0.9), 12, 8)]))
    parts.append(Part('foot_r', 0, (0, -1.5, -4.3), meshes=[ellipsoid('feet', (0, 0, -0.4), (0.6, 0.5, 0.9), 12, 8)]))
    parts += lids(0, c, r, 20, 6, 'fur', (1.3, 1.65))
    return Pet('bat', parts, mats, hover=22.0)


# ================================================================ 6 fire wisp
def drop_profile(R, H, steps=28):
    prof = [(0.0001, H)]
    for k in range(1, steps):
        th = math.pi / 2 - k * math.pi / steps
        z = R + R * math.sin(th) if th < 0 else R + (H - R) * math.sin(th)
        rr = R * math.cos(th) * (1.0 if th < 0 else (1 - math.sin(th)) ** 0.55)
        prof.append((max(rr, 0.0001), z))
    prof.append((0.0001, 0.0))
    return prof


def wisp():
    mats = {'outer': solid(0xFF5A1F, opacity=0.8, illum=1.6, rough=0.5),
            'mid': solid(0xFFA61F, opacity=0.9, illum=2.0, rough=0.5),
            'inner': fixed(0xFFF07A, illum=2.6, rough=0.5),
            'eye': fixed(0x2A0A00, rough=0.3), 'glint': fixed(0xFFFFFF, illum=1.0), 'ember': solid(0xFFB347, illum=3.0)}
    face = []
    for s in (-1, 1):
        face.append(ellipsoid('eye', (5.35, s * 1.8, 5.8), (0.5, 0.75, 1.15), 16, 12))
        face.append(ellipsoid('glint', (5.75, s * 1.8 - 0.25, 6.3), 0.3, 8, 6))
    face.append(ellipsoid('eye', (5.4, 0, 4.0), (0.4, 0.8, 0.35), 12, 8))
    parts = [
        Part('outer', -1, (0, 0, 0), meshes=[revolve('outer', drop_profile(5.5, 17), nu=40)]),
        Part('mid', 0, (0.3, 0, 0.6), meshes=[revolve('mid', drop_profile(4.0, 12.5), nu=32)]),
        Part('inner', 0, (0.6, 0, 1.0), meshes=[revolve('inner', drop_profile(2.4, 8.0), nu=28)]),
        Part('face', 0, (0, 0, 0), meshes=face),
    ]
    for k in range(4):
        parts.append(Part(f'ember_{k}', 0, (0, 0, 8), meshes=[ellipsoid('ember', (0, 0, 0), 0.55, 10, 6)]))
    return Pet('fire wisp', parts, mats, hover=3.0)


# ================================================================ 7 heart
def heart_field(p):
    """Coracao 3D classico: (w2 + 9/4 d2 + z2 - 1)^3 - w2 z3 - 9/80 d2 z3 (w largura=Y, d profundidade=X)."""
    w, d, z = p[1], p[0], p[2]
    a = w * w + 2.25 * d * d + z * z - 1
    return a * a * a - w * w * z ** 3 - 0.1125 * d * d * z ** 3


def heart():
    # superficie lisa de coracao (sem emendas), cara pintada na textura
    t = Tex()
    t.gradient(-20, -70, 0.78)
    t.soft(-30, 40, 16, 12, 1.3, blur=8)
    t.ell(-32, 44, 8, 5, rgb(0xFFE8F0, 230))
    t.ell(-22, 50, 3, 2, rgb(0xFFFFFF, 230))
    for s in (-1, 1):
        t.eye(s * 17, 8, 7, 10.5, iris=0x6A1838, pupil=0x1A0610)
        t.blush(s * 32, -6, 8, 3.8, 0xFFB8CE)
    t.smile(0, -4, 5.5, 3.2, 1.4, 0x5A0F2A)
    mats = {'heart': tinted(t, 0xFF4F86, rough=0.22)}
    body = smooth_normals(implicit_star('heart', heart_field, (0, 0, 8.0), (5.2, 7.2, 7.0), 72, 48)).orient()
    parts = [Part('body', -1, (0, 0, 0), meshes=[body])]
    return Pet('heart', parts, mats, hover=6.0)


# ================================================================ 8 star
def star():
    mats = {'star': solid(0xFFD02A, illum=0.45, rough=0.3), 'eye': fixed(0x2A1A00, rough=0.2),
            'white': fixed(0xFFFFFF, rough=0.2), 'blush': fixed(0xFF9E7A, rough=0.5), 'spark': fixed(0xFFFFFF, illum=3.0)}
    face = []
    for s in (-1, 1):
        face.append(ellipsoid('eye', (2.75, s * 1.6, 10.9), (0.4, 0.6, 1.0), 14, 10))
        face.append(ellipsoid('white', (3.1, s * 1.6 - 0.2, 11.3), 0.25, 8, 6))
        face.append(ellipsoid('blush', (2.55, s * 3.0, 9.6), (0.3, 0.8, 0.45), 12, 8))
    face.append(ellipsoid('eye', (2.8, 0, 8.9), (0.35, 1.0, 0.35), 12, 8))
    parts = [Part('body', -1, (0, 0, 0), meshes=star_prism('star', (0, 0, 10), 9.0, 4.0, 3.6, 1.8)),
             Part('face', 0, (0, 0, 0), meshes=face)]
    for k in range(4):
        parts.append(Part(f'spark_{k}', 0, (0, 0, 10), meshes=star_prism('spark', (0, 0, 0), 1.4, 0.35, 0.4, 0.0, 4)))
    return Pet('star', parts, mats, hover=6.0)


# ================================================================ 9 ufo
def ufo():
    ta = Tex(base=0x7BDB4B, tinted=False)
    for s in (-1, 1):
        ta.ell(s * 20, 12, 8, 14, rgb(0x101010))
        ta.ell(s * 20 + 3, 18, 2.5, 4, rgb(0xFFFFFF))
    ta.arc(0, -8, 8, 4, 200, 340, 1.4, rgb(0x1E4A14))
    mats = {'metal': solid(0x8A93A6, rough=0.28, metal=0.7), 'rim': fixed(0x5C6477, rough=0.35, metal=0.7),
            'glass': fixed(0x9FE8FF, opacity=0.38, rough=0.05), 'alien': fixed(ta, rough=0.5),
            'glow': fixed(0x7FFFE8, illum=2.5), 'light': fixed(0xFFF35C, illum=3.0),
            'beam': fixed(0xA6FFEA, opacity=0.16, illum=1.2, backfaces=True)}
    parts = [
        Part('saucer', -1, (0, 0, 0), meshes=[ellipsoid('metal', (0, 0, 0), (10, 10, 2.4), 64, 20), torus('rim', (0, 0, 0), 9.6, 0.8, 56, 14),
                                              ellipsoid('glow', (0, 0, -1.7), (4, 4, 1.0), 28, 12)]),
        Part('dome', 0, (0, 0, 1.4), meshes=[ellipsoid('glass', (0, 0, 0), 4.8, 40, 22)]),
        Part('alien', 0, (0, 0, 2.6), meshes=[ellipsoid('alien', (0, 0, 0), 2.4, 32, 20),
                                              cylinder('alien', (0, 0, 2.2), (0.2, 0, 1), 0.15, 1.6, 8),
                                              ellipsoid('light', (0.3, 0, 4.0), 0.45, 10, 6)]),
        Part('beam', 0, (0, 0, -1.8), meshes=[revolve('beam', [(0.0001, 0.0), (2.5, 0.0), (8.0, -22.0)], nu=40)]),
    ]
    for k in range(6):
        a = math.radians(k * 60)
        parts.append(Part(f'light_{k}', 0, (math.cos(a) * 9.7, math.sin(a) * 9.7, 0.4), meshes=[ellipsoid('light', (0, 0, 0), 0.75, 12, 8)]))
    return Pet('ufo', parts, mats, hover=22.0)


# ================================================================ 10 chick
def chick():
    th = Tex()
    for s in (-1, 1):
        th.eye(s * 44, 10, 7, 10, iris=0x3A2410)
        th.blush(s * 58, -8, 8, 3.5, 0xFF9090)
    tb = Tex()
    tb.gradient(-10, -60, 1.18)
    mats = {'body': tinted(tb, 0xFFE04A, rough=0.8), 'head': tinted(th, 0xFFE04A, rough=0.8), 'plain': solid(0xFFE04A, rough=0.8),
            'wing': solid(0xF5C531, rough=0.8), 'beak': fixed(0xFF9A1F, rough=0.45)}
    hc, hr = (0, 0, 0), 4.5
    head = [ellipsoid('head', hc, hr, 48, 30),
            cone('beak', (4.0, 0, -0.5), (1, 0, -0.15), 1.3, 2.7, 24),
            cone('plain', (0.2, 0.5, 4.1), (0.15, 0.3, 1), 0.8, 2.1, 16),
            cone('plain', (-0.4, -0.4, 4.1), (-0.2, -0.3, 1), 0.7, 1.9, 16)]
    parts = [
        Part('body', -1, (0, 0, 0), meshes=[ellipsoid('body', (0, 0, 6.6), 6.2, 48, 30)]),
        Part('head', 0, (2.4, 0, 13.0), meshes=head),
        Part('wing_l', 0, (-0.6, 5.9, 7.8), meshes=[ellipsoid('wing', (-1.0, 0.3, -0.7), (3.2, 1.0, 2.3), 20, 12)]),
        Part('wing_r', 0, (-0.6, -5.9, 7.8), meshes=[ellipsoid('wing', (-1.0, -0.3, -0.7), (3.2, 1.0, 2.3), 20, 12)]),
    ]
    for n, y in (('foot_l', 2.2), ('foot_r', -2.2)):
        foot = [cylinder('beak', (0, 0, -1.4), (0, 0, 1), 0.35, 1.6, 10)]
        for k in (-1, 0, 1):
            foot.append(ellipsoid('beak', (1.1, k * 0.7, -1.4), (1.2, 0.3, 0.25), 10, 6, R=rot_matrix(0, k * 22, 0)))
        parts.append(Part(n, 0, (0.8, y, 1.6), meshes=foot))
    parts += lids(1, hc, (hr, hr, hr), 44, 10, 'plain', (1.15, 1.25))
    return Pet('chick', parts, mats)


# ================================================================ 11 frog
def frog():
    t = Tex()
    t.gradient(-6, -20, 1.45)
    t.arc(0, 2, 38, 9, 190, 350, 1.6, rgb(0x1F5E1F))
    for s in (-1, 1):
        t.ell(s * 5, 16, 1.4, 1.2, rgb(0x1F5E1F))
        t.blush(s * 34, -2, 7, 3.4, 0xFF9AA8)
    for az, el in ((160, 40), (-150, 30), (175, 10), (140, 15), (-170, 50)):
        t.shade(az, el, 7, 6, 0.72)
    mats = {'skin': tinted(t, 0x4CBF4C, rough=0.3), 'green': solid(0x4CBF4C, rough=0.3), 'leg': solid(0x3A9E3A, rough=0.4),
            'white': fixed(0xFFFFFF, rough=0.15), 'pupil': fixed(0x101010, rough=0.1), 'tongue': fixed(0xFF6B8B, rough=0.3)}
    body = [ellipsoid('skin', (0, 0, 5.2), (8.0, 7.0, 5.0), 56, 34)]
    for s in (-1, 1):
        body.append(ellipsoid('green', (2.6, s * 3.4, 9.0), 2.6, 24, 16))
    parts = [Part('body', -1, (0, 0, 0), meshes=body)]
    for s, n in ((1, 'eye_l'), (-1, 'eye_r')):
        parts.append(Part(n, 0, (3.4, s * 3.5, 9.9), meshes=[ellipsoid('white', (0, 0, 0), 1.9, 20, 14),
                                                              ellipsoid('pupil', (1.25, 0, 0.1), (0.7, 0.95, 1.05), 14, 10),
                                                              ellipsoid('white', (1.8, s * -0.3, 0.6), 0.32, 8, 6)]))
    for s, n in ((1, 'lid_l'), (-1, 'lid_r')):
        parts.append(Part(n, 0, (3.4, s * 3.5, 9.9), meshes=[ellipsoid('green', (0, 0, 0), 2.35, 18, 12)]))
    for s, n in ((1, 'back_l'), (-1, 'back_r')):
        parts.append(Part(n, 0, (-4.4, s * 5.4, 3.0), meshes=[ellipsoid('leg', (-1.2, 0, 0), (3.6, 1.8, 1.7), 18, 12),
                                                              ellipsoid('leg', (-0.4, s * 0.6, -2.3), (2.6, 1.4, 0.6), 16, 8)]))
    for s, n in ((1, 'front_l'), (-1, 'front_r')):
        parts.append(Part(n, 0, (4.2, s * 4.0, 2.6), meshes=[ellipsoid('leg', (0.3, 0, -1.3), (0.9, 0.9, 1.6), 14, 8),
                                                             ellipsoid('leg', (0.9, 0, -2.5), (1.2, 0.9, 0.35), 14, 6)]))
    parts.append(Part('tongue', 0, (1.0, 0, 4.4), meshes=[cylinder('tongue', (0, 0, 0), (1, 0, 0), 0.5, 6.0, 12),
                                                          ellipsoid('tongue', (6.0, 0, 0), 0.95, 12, 8)]))
    return Pet('frog', parts, mats)


# ================================================================ 12 bunny
def bunny():
    hc, hr = (0, 0, 0), (4.8, 5.0, 4.6)
    th = Tex()
    th.soft(0, -14, 20, 9, 1.18, blur=5)
    for s in (-1, 1):
        th.eye(s * 26, 6, 7, 10, iris=0x8A3A5A)
        th.blush(s * 38, -10, 7, 3.4)
    th.poly([(-3.5, -6), (3.5, -6), (0, -10)], rgb(0xFF8FB0))
    th.arc(-3, -11, 3, 2.6, 200, 360, 0.9, rgb(0x6A3A4A))
    th.arc(3, -11, 3, 2.6, 180, 340, 0.9, rgb(0x6A3A4A))
    tb = Tex()
    tb.soft(0, -20, 40, 30, 1.15, blur=10)
    mats = {'body': tinted(tb, 0xF5F0EE, rough=0.8), 'head': tinted(th, 0xF5F0EE, rough=0.8), 'plain': solid(0xF5F0EE, rough=0.8),
            'pink': fixed(0xFFB3C8, rough=0.7)}
    parts = [
        Part('body', -1, (0, 0, 0), meshes=[ellipsoid('body', (-0.6, 0, 6.0), (5.8, 5.2, 5.4), 48, 30),
                                            ellipsoid('plain', (-6.0, 0, 6.2), 2.0, 18, 12)]),
        Part('head', 0, (2.6, 0, 13.4), meshes=[ellipsoid('head', hc, hr, 48, 30)]),
    ]
    for s, n in ((1, 'ear_l'), (-1, 'ear_r')):
        parts.append(Part(n, 1, surface_point(hc, hr, s * 24, 66, -0.8), (0, 0, -s * 10),
                          [ellipsoid('plain', (0, 0, 4.4), (1.15, 1.6, 5.0), 24, 16),
                           ellipsoid('pink', (0.55, 0, 4.4), (0.7, 1.0, 4.0), 18, 12)]))
    for s, n in ((1, 'foot_l'), (-1, 'foot_r')):
        parts.append(Part(n, 0, (1.2, s * 2.6, 1.6), meshes=[ellipsoid('plain', (0.8, 0, -0.6), (2.8, 1.4, 1.1), 20, 12)]))
    for s, n in ((1, 'paw_l'), (-1, 'paw_r')):
        parts.append(Part(n, 0, (4.0, s * 2.0, 6.5), meshes=[ellipsoid('plain', (0.3, 0, -1.2), (1.0, 0.9, 1.6), 14, 10)]))
    parts += lids(1, hc, hr, 26, 6, 'plain', (1.25, 1.35))
    return Pet('bunny', parts, mats)


# ================================================================ 13 penguin
def penguin():
    t = Tex()
    t.ell(0, -12, 46, 68, rgb(0xFBFBF8))
    t.ell(0, 30, 40, 22, rgb(0xFBFBF8))
    for s in (-1, 1):
        t.eye(s * 14, 34, 5.5, 8, iris=0x23324A)
        t.blush(s * 26, 24, 6, 3)
    zmid = 9.0
    prof = []
    for k in range(31):
        th = math.pi / 2 - k * math.pi / 30
        z = zmid + (8.5 if th > 0 else 8.6) * math.sin(th)
        rr = (6.0 if th > 0 else 7.2) * math.cos(th)
        prof.append((max(rr, 0.0001), z))
    body = revolve('body', prof, nu=56)
    # UV com a mesma convencao da esfera (latitude pelo z) pra pintura casar
    body.UV[:, 1] = 0.5 - np.degrees(np.arcsin(np.clip((body.P[:, 2] - zmid) / 8.6, -1, 1))) / 180.0
    mats = {'body': tinted(t, 0x2A3348, rough=0.35), 'plain': solid(0x2A3348, rough=0.35),
            'beak': fixed(0xFF9A1F, rough=0.4), 'feet': fixed(0xFF8A1F, rough=0.5)}
    parts = [
        Part('body', -1, (0, 0, 0), meshes=[body, cone('beak', (6.3, 0, 12.8), (1, 0, -0.1), 1.1, 2.4, 20)]),
        Part('flip_l', 0, (0, 6.6, 11.5), (0, 0, 12), meshes=[ellipsoid('plain', (0, 0.3, -3.2), (1.6, 0.7, 4.0), 18, 12)]),
        Part('flip_r', 0, (0, -6.6, 11.5), (0, 0, -12), meshes=[ellipsoid('plain', (0, -0.3, -3.2), (1.6, 0.7, 4.0), 18, 12)]),
        Part('foot_l', 0, (2.0, 2.4, 0.6), meshes=[ellipsoid('feet', (1.0, 0, -0.2), (2.2, 1.3, 0.6), 16, 8)]),
        Part('foot_r', 0, (2.0, -2.4, 0.6), meshes=[ellipsoid('feet', (1.0, 0, -0.2), (2.2, 1.3, 0.6), 16, 8)]),
    ]
    for s, n in ((1, 'lid_l'), (-1, 'lid_r')):
        p = surface_point((0, 0, zmid), (6.0, 6.0, 8.5), s * 14, 34, -0.15)
        parts.append(Part(n, 0, p, (-34, s * 14, 0), [ellipsoid('plain', (0, 0, 0), (0.55, 0.95, 1.2), 16, 10)]))
    return Pet('penguin', parts, mats)


# ================================================================ 14 panda
def panda():
    hc, hr = (0, 0, 0), (5.4, 5.6, 5.0)
    th = Tex()
    th.soft(0, -16, 18, 9, 1.15, blur=5)
    for s in (-1, 1):
        th.ell(s * 22, 4, 10, 13, rgb(0x1E1E22))
        th.eye(s * 22, 5, 5.5, 7.5, iris=0x4A3A2A, pupil=0x050505)
        th.blush(s * 38, -12, 7, 3.4)
    th.ell(0, -9, 4, 2.6, rgb(0x1E1E22))
    th.arc(-3, -14, 3, 2.4, 200, 360, 0.9, rgb(0x1E1E22))
    th.arc(3, -14, 3, 2.4, 180, 340, 0.9, rgb(0x1E1E22))
    tb = Tex()
    tb.poly([(-180, 40), (180, 40), (180, 10), (-180, 10)], rgb(0x1E1E22))
    mats = {'body': tinted(tb, 0xF4F4F2, rough=0.75), 'head': tinted(th, 0xF4F4F2, rough=0.75), 'plain': solid(0xF4F4F2, rough=0.75),
            'black': fixed(0x1E1E22, rough=0.8)}
    parts = [
        Part('body', -1, (0, 0, 0), meshes=[ellipsoid('body', (-0.5, 0, 6.6), (6.4, 6.2, 6.2), 48, 30)]),
        Part('head', 0, (2.0, 0, 15.0), meshes=[ellipsoid('head', hc, hr, 48, 30)]
             + [ellipsoid('black', surface_point(hc, hr, s * 42, 52, -0.8), (1.0, 1.8, 1.8), 18, 12) for s in (-1, 1)]),
    ]
    for s, n in ((1, 'arm_l'), (-1, 'arm_r')):
        parts.append(Part(n, 0, (1.6, s * 5.0, 9.8), (0, 0, s * 10), [ellipsoid('black', (0.6, 0, -2.2), (1.7, 1.6, 3.0), 18, 12)]))
    for s, n in ((1, 'leg_l'), (-1, 'leg_r')):
        parts.append(Part(n, 0, (0.8, s * 3.2, 3.2), meshes=[ellipsoid('black', (0.6, 0, -1.8), (2.4, 1.9, 1.9), 18, 12)]))
    parts += lids(1, hc, hr, 22, 5, 'black', (1.0, 1.15))
    return Pet('panda', parts, mats)


# ================================================================ 15 duck
def duck():
    th = Tex()
    for s in (-1, 1):
        th.eye(s * 48, 14, 6.5, 9, iris=0x2A1A0A)
        th.blush(s * 60, -6, 7, 3.2, 0xFF9A7A)
    tb = Tex()
    tb.gradient(-14, -60, 1.15)
    mats = {'body': tinted(tb, 0xFFD43B, rough=0.25), 'head': tinted(th, 0xFFD43B, rough=0.25), 'plain': solid(0xFFD43B, rough=0.25),
            'bill': fixed(0xFF8C1A, rough=0.35)}
    body = [ellipsoid('body', (-0.5, 0, 6.2), (7.6, 5.8, 5.2), 56, 32),
            cone('plain', (-6.4, 0, 8.0), (-0.8, 0, 0.6), 2.4, 3.4, 24)]
    hc, hr = (0, 0, 0), 4.4
    head = [ellipsoid('head', hc, hr, 48, 30),
            ellipsoid('bill', (4.6, 0, -0.9), (2.6, 2.0, 0.75), 24, 12)]
    parts = [
        Part('body', -1, (0, 0, 0), meshes=body),
        Part('head', 0, (4.2, 0, 13.2), meshes=head),
        Part('wing_l', 0, (-0.8, 5.4, 8.0), meshes=[ellipsoid('plain', (-1.6, 0.4, -0.8), (3.6, 1.0, 2.4), 20, 12)]),
        Part('wing_r', 0, (-0.8, -5.4, 8.0), meshes=[ellipsoid('plain', (-1.6, -0.4, -0.8), (3.6, 1.0, 2.4), 20, 12)]),
        Part('foot_l', 0, (0.6, 2.2, 1.3), meshes=[ellipsoid('bill', (1.0, 0, -1.0), (2.0, 1.4, 0.35), 16, 8)]),
        Part('foot_r', 0, (0.6, -2.2, 1.3), meshes=[ellipsoid('bill', (1.0, 0, -1.0), (2.0, 1.4, 0.35), 16, 8)]),
    ] + lids(1, hc, (hr, hr, hr), 48, 14, 'plain', (1.1, 1.2))
    return Pet('duck', parts, mats)


# ================================================================ 16 octopus
def octopus():
    c, r = (0, 0, 0), (6.4, 6.4, 6.8)
    t = Tex()
    t.soft(0, 50, 40, 26, 1.2, blur=12)
    for az, el in ((150, 30), (-160, 45), (120, 50), (-120, 20), (180, 60)):
        t.shade(az, el, 5, 4, 0.75)
    for s in (-1, 1):
        t.eye(s * 18, -8, 7, 10, iris=0x7A1E5A)
        t.blush(s * 33, -20, 7, 3.4)
    t.ell(0, -24, 3.2, 3.2, rgb(0x5A1E3A))
    mats = {'head': tinted(t, 0xC95BD9, rough=0.3), 'plain': solid(0xC95BD9, rough=0.3), 'sucker': fixed(0xFFC6E8, rough=0.4)}
    parts = [Part('head', -1, (0, 0, 0), meshes=[ellipsoid('head', c, r, 56, 34)])]
    for k in range(6):
        a = math.radians(30 + k * 60)
        base = (math.cos(a) * 3.8, math.sin(a) * 3.8, -4.4)
        pts = [(0, 0, 0), (1.6, 0, -1.6), (3.6, 0, -2.6), (5.6, 0, -2.4), (6.8, 0, -1.2)]
        tent = [tube('plain', pts, [1.35, 1.15, 0.95, 0.7, 0.45], 16)]
        for j, p in enumerate(pts[1:4]):
            tent.append(ellipsoid('sucker', (p[0], 0, p[2] - 0.9 + j * 0.15), (0.45, 0.45, 0.2), 10, 6))
        parts.append(Part(f'arm_{k}', 0, base, (0, math.degrees(a), 0), tent))
    parts += lids(0, c, r, 18, -8, 'plain', (1.2, 1.6))
    return Pet('octopus', parts, mats, hover=9.0)


# ================================================================ 17 bee
def bee():
    tb = Tex()
    for el0 in (-35, 5, 45):
        tb.poly([(-180, el0 + 13), (180, el0 + 13), (180, el0 - 6), (-180, el0 - 6)], rgb(0x231A10))
    th = Tex()
    for s in (-1, 1):
        th.eye(s * 26, 4, 8, 11, iris=0x4A2A10)
        th.blush(s * 40, -12, 7, 3.4, 0xFF8A6A)
    th.smile(0, -14, 5, 3)
    mats = {'body': tinted(tb, 0xFFC93C, rough=0.35), 'head': tinted(th, 0xFFC93C, rough=0.35), 'plain': solid(0xFFC93C, rough=0.35),
            'dark': fixed(0x231A10, rough=0.4), 'wing': fixed(0xE8F6FF, opacity=0.45, rough=0.05, backfaces=True)}
    # corpo deitado: o eixo dos polos vira o X (as listras viram aneis em volta do corpo)
    body = [ellipsoid('body', (-1.5, 0, 0), (4.4, 4.4, 5.2), 48, 30, R=rot_matrix(90, 0, 0)),
            cone('dark', (-6.3, 0, 0), (-1, 0, 0), 0.9, 2.2, 16)]
    hc, hr = (0, 0, 0), 3.8
    head = [ellipsoid('head', hc, hr, 40, 26)]
    for s in (-1, 1):
        head.append(tube('dark', [(0, s * 1.2, 3.2), (0.6, s * 1.8, 5.0), (1.6, s * 2.6, 6.0)], [0.22, 0.2, 0.18], 8))
        head.append(ellipsoid('dark', (1.7, s * 2.7, 6.2), 0.6, 10, 6))
    parts = [
        Part('body', -1, (0, 0, 0), meshes=body),
        Part('head', 0, (4.6, 0, 1.2), meshes=head),
        Part('wing_l', 0, (-0.8, 2.6, 3.6), meshes=[ellipsoid('wing', (-1.0, 2.8, 0.8), (2.8, 4.2, 0.2), 20, 10)]),
        Part('wing_r', 0, (-0.8, -2.6, 3.6), meshes=[ellipsoid('wing', (-1.0, -2.8, 0.8), (2.8, 4.2, 0.2), 20, 10)]),
    ] + lids(1, hc, (hr, hr, hr), 26, 4, 'plain', (1.2, 1.4))
    return Pet('bee', parts, mats, hover=18.0)


# ================================================================ 18 mushroom
def mushroom():
    tc = Tex()
    tc.gradient(-5, -30, 0.7)
    for az, el, rr in ((0, 60, 9), (40, 30, 7), (-45, 28, 8), (100, 40, 7), (-110, 45, 8), (160, 30, 8), (-160, 55, 7), (20, 85, 8)):
        tc.ell(az, el, rr, rr * 0.85, rgb(0xFFFDF5))
    ts = Tex(base=0xFFF2DC, tinted=False)
    for s in (-1, 1):
        ts.eye(s * 22, 10, 7, 10, iris=0x5A3A1A)
        ts.blush(s * 36, -2, 7, 3.4)
    ts.smile(0, -2, 5, 3)
    mats = {'cap': tinted(tc, 0xE8423C, rough=0.35), 'stem': fixed(ts, rough=0.7), 'stemplain': fixed(0xFFF2DC, rough=0.7),
            'gill': fixed(0xE9D7B8, rough=0.8, backfaces=True)}
    stem_c, stem_r = (0, 0, 4.6), (4.2, 4.2, 4.6)
    # chapeu = meia cupula com a borda dobrando pra dentro (elipsoide inteiro tapava o rosto)
    prof = [(8.2 * math.cos(math.radians(a)) + 1e-4, 5.6 * math.sin(math.radians(a))) for a in range(90, -1, -5)]
    prof += [(8.0, -0.7), (7.2, -1.0)]
    cap = revolve('cap', prof, nu=56)
    cap.UV[:, 1] = 0.5 - np.degrees(np.arcsin(np.clip(cap.P[:, 2] / 5.6, -1, 1))) / 180.0
    gill = revolve('gill', [(7.3, -0.95), (4.0, -0.7), (0.0001, -0.4)], nu=48)
    parts = [
        Part('stem', -1, (0, 0, 0), meshes=[ellipsoid('stem', stem_c, stem_r, 48, 30)]),
        Part('cap', 0, (0, 0, 8.6), meshes=[cap, gill]),
        Part('foot_l', 0, (0.6, 2.0, 0.6), meshes=[ellipsoid('stemplain', (0.6, 0, -0.2), (1.6, 1.1, 0.7), 14, 8)]),
        Part('foot_r', 0, (0.6, -2.0, 0.6), meshes=[ellipsoid('stemplain', (0.6, 0, -0.2), (1.6, 1.1, 0.7), 14, 8)]),
    ] + lids(0, stem_c, stem_r, 22, 10, 'stemplain', (1.15, 1.3))
    return Pet('mushroom', parts, mats)


# ================================================================ 19 robot
def robot():
    mats = {'metal': solid(0x9AA6B8, rough=0.3, metal=0.75), 'dark': fixed(0x2A2F38, rough=0.25, metal=0.4),
            'screen': fixed(0x0C1018, rough=0.08), 'eye': fixed(0x5CF2FF, illum=3.0), 'red': fixed(0xFF4A5A, illum=3.0),
            'joint': fixed(0x55606E, rough=0.35, metal=0.6)}
    head = [superellipsoid('metal', (0, 0, 0), (4.6, 5.4, 4.2), 0.35),
            superellipsoid('screen', (2.6, 0, 0.1), (2.2, 4.4, 3.1), 0.3),
            cylinder('joint', (0, 0, 4.0), (0, 0, 1), 0.25, 2.2, 8),
            ellipsoid('red', (0, 0, 6.5), 0.75, 12, 8)]
    for s in (-1, 1):
        head.append(cylinder('joint', (0, s * 5.2, 0), (0, s, 0), 1.2, 0.8, 16))
    parts = [
        Part('body', -1, (0, 0, 0), meshes=[superellipsoid('metal', (0, 0, 6.2), (4.4, 5.0, 3.8), 0.4),
                                            cylinder('joint', (0, 0, 9.8), (0, 0, 1), 1.4, 1.4, 16),
                                            ellipsoid('dark', (4.0, 0, 6.6), (0.6, 2.4, 1.6), 16, 10),
                                            ellipsoid('red', (4.35, 1.2, 7.4), 0.35, 8, 6),
                                            ellipsoid('eye', (4.35, -1.2, 7.4), 0.35, 8, 6)]),
        Part('head', 0, (0, 0, 15.0), meshes=head),
        Part('eyes', 1, (4.85, 0, 0.4), meshes=[ellipsoid('eye', (0, s * 1.9, 0), (0.25, 0.9, 1.2), 14, 10) for s in (-1, 1)]),
        Part('arm_l', 0, (0, 5.4, 8.6), meshes=[cylinder('joint', (0, 0, -3.8), (0, 0, 1), 0.6, 3.8, 10), ellipsoid('metal', (0, 0, -4.4), 1.2, 14, 10)]),
        Part('arm_r', 0, (0, -5.4, 8.6), meshes=[cylinder('joint', (0, 0, -3.8), (0, 0, 1), 0.6, 3.8, 10), ellipsoid('metal', (0, 0, -4.4), 1.2, 14, 10)]),
        Part('wheel', 0, (0, 0, 2.4), meshes=[cylinder('dark', (0, -2.2, 0), (0, 1, 0), 2.4, 4.4, 28),
                                             cylinder('joint', (0, -2.4, 0), (0, 1, 0), 1.0, 4.8, 12)]),
    ]
    return Pet('robot', parts, mats)


PETS = [blobby, smiley, ghost, slime, kitty, bat, wisp, heart, star, ufo, chick, frog,
        bunny, penguin, panda, duck, octopus, bee, mushroom, robot]

# variantes de cor (material groups c0..c9). ORDEM ACOPLADA com k_color_names do C++.
PALETTES = ['original', 'pink', 'blue', 'mint', 'yellow', 'red', 'purple', 'orange', 'black', 'white']
