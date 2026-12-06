"""Pets modelados com SDF (formas organicas fundidas). Mesmo contrato do pets.py:
cada funcao devolve Pet(nome, pecas, materiais, hover)."""
import math

import numpy as np

import sdf
from meshlib import Mesh, cylinder, ellipsoid as mellipsoid, sph_dir
from pets import Part, Pet, fixed, lids, solid, surface_point, tinted
from texlib import Tex, rgb


def split_by(mesh, pred, mat2):
    """Separa os triangulos onde pred(centro, normal) -> True num segundo material."""
    c = mesh.P[mesh.F].mean(axis=1)
    n = mesh.N[mesh.F].mean(axis=1)
    sel = pred(c, n)
    a, b = Mesh(mesh.mat), Mesh(mat2)
    if (~sel).any():
        a.add(mesh.P, mesh.N, mesh.UV, mesh.F[~sel])
    if sel.any():
        b.add(mesh.P, mesh.N, mesh.UV, mesh.F[sel])
    return [m for m in (a, b) if len(m.F)]


def kitty():
    # ---- cabeca: cranio + bochechas + focinho + orelhas, tudo fundido
    head_f = sdf.smooth(
        sdf.ellipsoid((0, 0, 0), (4.5, 5.3, 4.4)),
        sdf.mirror_y(sdf.sphere((1.7, 2.5, -1.9), 2.5)),
        sdf.ellipsoid((3.5, 0, -1.6), (1.6, 2.3, 1.35)),
        k=1.6)
    ear_f = sdf.mirror_y(sdf.capsule((0.2, 2.5, 2.8), (-0.1, 3.7, 7.0), 2.1, 0.32))
    ear_cut = sdf.mirror_y(sdf.capsule((1.5, 2.5, 3.3), (0.9, 3.6, 6.6), 1.35, 0.12))
    head_f = sdf.smooth(head_f, sdf.sub(ear_f, ear_cut, 0.25), k=0.9)
    head = sdf.mesh('head', head_f, (-5.5, -7, -6.5), (6.5, 7, 8.5), 0.16, (0, 0, 0))
    head_parts = split_by(head, lambda c, n: (c[:, 2] > 3.4) & (n[:, 0] > 0.62) & (np.abs(c[:, 1]) > 1.8), 'pink')

    th = Tex()
    th.soft(0, -24, 34, 18, 1.5, blur=6)           # focinho/bochecha mais claros
    for az in (-8, 0, 8):
        th.shade(az, 56, 2.6, 13, 0.68)             # listras da testa
    for s in (-1, 1):
        th.eye(s * 25, 3, 9.6, 13.2, iris=0x3FA34D, pupil=0x0B1A0E)
        th.blush(s * 38, -12, 6.5, 3.0)
        th.line([(s * 10, -18), (s * 40, -13)], 0.7, rgb(0xFFFFFF, 230))
        th.line([(s * 10, -22), (s * 40, -26)], 0.7, rgb(0xFFFFFF, 230))
    th.poly([(-3.6, -10), (3.6, -10), (0, -14)], rgb(0xFF8FA6))
    th.arc(-2.8, -15.5, 2.8, 2.6, 200, 360, 0.9, rgb(0x5A2A10))
    th.arc(2.8, -15.5, 2.8, 2.6, 180, 340, 0.9, rgb(0x5A2A10))

    # ---- corpo: tronco + peito
    body_f = sdf.smooth(sdf.ellipsoid((-1.2, 0, 6.2), (5.0, 3.9, 4.0)), sdf.sphere((1.8, 0, 7.0), 3.1), k=1.8)
    body = sdf.mesh('fur', body_f, (-7, -5, 1.5), (5.5, 5, 11.5), 0.17, (-0.5, 0, 6.5))
    tb = Tex()
    tb.soft(0, -40, 50, 40, 1.35, blur=12)          # barriga clara
    for az in (150, 172, -168, -146):
        tb.shade(az, 45, 5, 24, 0.68)               # listras das costas

    tail_f = sdf.smooth(sdf.chain([(0, 0, 0), (-1.6, 0, 1.6), (-2.4, 0, 4.0), (-1.9, 0, 6.4), (-0.6, 0, 7.8)],
                                  [1.15, 1.05, 0.98, 0.92, 0.9], k=0.5), sdf.sphere((-0.3, 0, 8.1), 1.25), k=0.6)
    tail = sdf.mesh('plain', tail_f, (-4.5, -2, -1.5), (1.5, 2, 9.8), 0.14)

    leg_f = sdf.smooth(sdf.capsule((0, 0, 0), (0.25, 0, -3.4), 1.4, 1.25), sdf.ellipsoid((0.55, 0, -3.65), (1.75, 1.45, 0.95)), k=0.6)
    leg = sdf.mesh('plain', leg_f, (-2, -2, -5), (2.7, 2, 1.6), 0.13)
    leg_parts = split_by(leg, lambda c, n: c[:, 2] < -3.3, 'paw')

    mats = {'fur': tinted(tb, 0xF39A45, rough=0.75), 'head': tinted(th, 0xF39A45, rough=0.75),
            'plain': solid(0xF39A45, rough=0.75), 'paw': solid(0xFFE6CC, rough=0.75), 'pink': fixed(0xFFA9BC, rough=0.7)}
    hc, hr = (0, 0, 0), (4.5, 5.3, 4.4)
    parts = [
        Part('body', -1, (0, 0, 0), meshes=[body]),
        Part('head', 0, (3.9, 0, 12.4), meshes=head_parts),
        Part('tail', 0, (-5.6, 0, 7.6), meshes=[tail]),
    ]
    for n, x, y in (('leg_fl', 2.2, 2.1), ('leg_fr', 2.2, -2.1), ('leg_bl', -4.2, 2.1), ('leg_br', -4.2, -2.1)):
        parts.append(Part(n, 0, (x, y, 4.0), meshes=[Mesh(m.mat).add(m.P, m.N, m.UV, m.F) for m in leg_parts]))
    parts += lids(1, hc, hr, 25, 3, 'plain', (1.5, 1.8))
    return Pet('kitty', parts, mats)


def penguin():
    # corpinho de pelucia: cabecona redonda fundida numa barriga em pera
    body_f = sdf.smooth(sdf.ellipsoid((0, 0, 6.0), (6.2, 6.5, 6.0)), sdf.sphere((0.5, 0, 12.6), 5.7), k=2.6)
    tuft_f = sdf.smooth(sdf.chain([(0.2, 0, 17.6), (-0.4, 0, 19.0), (-1.4, 0, 19.6)], [0.75, 0.5, 0.3], k=0.3),
                        sdf.chain([(-0.3, 0.6, 17.5), (-1.0, 1.2, 18.4)], [0.55, 0.3], k=0.3), k=0.4)
    body_f = sdf.smooth(body_f, tuft_f, k=0.5)
    body = sdf.mesh('body', body_f, (-7, -7.5, -0.5), (7.2, 7.5, 20.5), 0.17, (0.5, 0, 11.0))
    beak_f = sdf.smooth(sdf.capsule((5.4, 0, 11.4), (7.4, 0, 11.0), 1.05, 0.35), sdf.capsule((5.4, 0, 10.6), (6.9, 0, 10.5), 0.7, 0.3), k=0.4)
    beak = sdf.mesh('beak', beak_f, (4, -1.6, 9.3), (8.2, 1.6, 12.8), 0.08)

    t = Tex()
    t.ell(0, -44, 54, 40, rgb(0xFBFBF8))               # barriga
    for s in (-1, 1):
        t.ell(s * 17, 3, 21, 26, rgb(0xFBFBF8))        # mascara branca do rosto (coracao) emendada na barriga
    t.ell(0, -18, 30, 26, rgb(0xFBFBF8))
    for s in (-1, 1):
        t.eye(s * 18, 4, 8.8, 12, iris=0x2B3D5C, pupil=0x070A12)
        t.blush(s * 31, -11, 8, 3.8)
    flip_f = sdf.ellipsoid((-0.2, 0, -2.8), (1.7, 0.7, 3.5))
    flip = sdf.mesh('plain', flip_f, (-2.2, -1, -6.6), (1.8, 1, 0.9), 0.1)
    foot_f = sdf.smooth(sdf.ellipsoid((0.6, 0, 0), (1.6, 1.1, 0.6)), sdf.mirror_y(sdf.sphere((1.9, 0.75, -0.05), 0.55)),
                        sdf.sphere((2.2, 0, -0.05), 0.55), k=0.4)
    foot = sdf.mesh('feet', foot_f, (-1.3, -1.6, -0.8), (3.0, 1.6, 0.8), 0.07)
    mats = {'body': tinted(t, 0x2B3550, rough=0.4), 'plain': solid(0x2B3550, rough=0.4),
            'beak': fixed(0xFF9A2A, rough=0.35), 'feet': fixed(0xFF8A1F, rough=0.45)}
    parts = [
        Part('body', -1, (0, 0, 0), meshes=[body, beak]),
        Part('flip_l', 0, (0.2, 6.3, 10.0), (0, 0, 14), meshes=[flip]),
        Part('flip_r', 0, (0.2, -6.3, 10.0), (0, 0, -14), meshes=[flip]),
        Part('foot_l', 0, (1.4, 2.4, 0.5), meshes=[foot]),
        Part('foot_r', 0, (1.4, -2.4, 0.5), meshes=[foot]),
    ]
    hc, hr = (0.5, 0, 11.0), (5.9, 5.9, 5.9)
    for s, n in ((1, 'lid_l'), (-1, 'lid_r')):
        p = surface_point(hc, hr, s * 18, 4, -0.15)
        parts.append(Part(n, 0, p, (-4, s * 18, 0), [mellipsoid('plain', (0, 0, 0), (0.55, 1.45, 1.85), 18, 12)]))
    return Pet('penguin', parts, mats)


def sdf_lids(parent, f, c, az, el, mat, size, local_origin=(0, 0, 0)):
    """Palpebras grudadas na superficie real da SDF (c = centro do UV, no espaco da peca)."""
    out = []
    for s, n in ((1, 'lid_l'), (-1, 'lid_r')):
        d = sph_dir(s * az, el)
        p = sdf.surface_along(f, c, s * az, el) - np.asarray(local_origin, float) - d * 0.2
        out.append(Part(n, parent, p, (-el, s * az, 0), [mellipsoid(mat, (0, 0, 0), (0.6, size[0], size[1]), 18, 12)]))
    return out


def chibi_head(r=(4.6, 5.2, 4.5), cheek=2.4, muzzle=(1.5, 2.1, 1.25), cheek_y=2.5, k=1.6):
    return sdf.smooth(sdf.ellipsoid((0, 0, 0), r), sdf.mirror_y(sdf.sphere((1.7, cheek_y, -1.9), cheek)),
                      sdf.ellipsoid((r[0] - 1.0, 0, -1.6), muzzle), k=k)


def bunny():
    hf = chibi_head((4.6, 5.0, 4.4), 2.3, (1.4, 2.0, 1.2))
    head = sdf.mesh('head', hf, (-5.5, -6.5, -6), (6.0, 6.5, 6), 0.15)
    th = Tex()
    th.soft(0, -22, 30, 16, 1.25, blur=6)
    for s in (-1, 1):
        th.eye(s * 26, 4, 9.5, 13, iris=0x9A3A6A, pupil=0x1A0610)
        th.blush(s * 40, -12, 7, 3.2)
    th.ell(0, -11, 3.4, 2.4, rgb(0xFF8FB0))
    th.arc(-2.6, -15, 2.6, 2.4, 200, 360, 0.9, rgb(0x6A3A4A))
    th.arc(2.6, -15, 2.6, 2.4, 180, 340, 0.9, rgb(0x6A3A4A))
    ear_f = sdf.sub(sdf.ellipsoid((0, 0, 4.4), (1.25, 1.7, 5.2)), sdf.ellipsoid((0.9, 0, 4.7), (0.7, 1.1, 4.3)), 0.25)
    ear = split_by(sdf.mesh('plain', ear_f, (-1.6, -2.1, -1.0), (1.6, 2.1, 9.8), 0.1), lambda c, n: n[:, 0] > 0.55, 'pink')
    body_f = sdf.smooth(sdf.ellipsoid((-0.6, 0, 6.0), (5.4, 4.8, 5.2)), sdf.sphere((-5.6, 0, 6.0), 2.1), k=0.9)
    body = sdf.mesh('body', body_f, (-8.2, -5.5, 0.5), (5.5, 5.5, 11.5), 0.16, (-0.6, 0, 6))
    tb = Tex()
    tb.soft(0, -25, 40, 30, 1.18, blur=10)
    foot = sdf.mesh('plain', sdf.ellipsoid((0.9, 0, -0.6), (2.9, 1.5, 1.1)), (-2.2, -1.7, -1.9), (4.0, 1.7, 0.7), 0.1)
    paw = sdf.mesh('plain', sdf.capsule((0, 0, 0), (0.4, 0, -2.0), 1.0, 0.9), (-1.2, -1.2, -3.2), (1.6, 1.2, 1.2), 0.09)
    mats = {'body': tinted(tb, 0xF6F1EF, rough=0.85), 'head': tinted(th, 0xF6F1EF, rough=0.85), 'plain': solid(0xF6F1EF, rough=0.85),
            'pink': fixed(0xFFB3C8, rough=0.75)}
    parts = [Part('body', -1, (0, 0, 0), meshes=[body]), Part('head', 0, (2.6, 0, 13.6), meshes=[head])]
    for s, n in ((1, 'ear_l'), (-1, 'ear_r')):
        parts.append(Part(n, 1, (-0.4, s * 2.1, 3.4), (0, 0, -s * 10), list(ear)))
    for s, n in ((1, 'foot_l'), (-1, 'foot_r')):
        parts.append(Part(n, 0, (1.2, s * 2.6, 1.4), meshes=[foot]))
    for s, n in ((1, 'paw_l'), (-1, 'paw_r')):
        parts.append(Part(n, 0, (3.8, s * 2.1, 7.0), meshes=[paw]))
    parts += sdf_lids(1, hf, (0, 0, 0), 26, 4, 'plain', (1.5, 1.75))
    return Pet('bunny', parts, mats)


def panda():
    hf = sdf.smooth(chibi_head((5.0, 5.6, 4.8), 2.6, (1.5, 2.2, 1.25), 2.7), sdf.mirror_y(sdf.sphere((-0.4, 3.9, 4.0), 1.9)), k=0.7)
    head = split_by(sdf.mesh('head', hf, (-6, -7, -6.5), (6.5, 7, 7), 0.15), lambda c, n: (c[:, 2] > 3.2) & (np.abs(c[:, 1]) > 2.9), 'black')
    th = Tex()
    th.soft(0, -22, 30, 16, 1.15, blur=6)
    for s in (-1, 1):
        th.ell(s * 23, 1, 12, 15, rgb(0x1E1E22))
        th.eye(s * 23, 2, 7.5, 10, iris=0x5A4430, pupil=0x050505)
        th.blush(s * 40, -14, 7, 3.2)
    th.ell(0, -11, 4.4, 2.8, rgb(0x1E1E22))
    th.arc(-2.8, -16, 2.8, 2.4, 200, 360, 0.9, rgb(0x1E1E22))
    th.arc(2.8, -16, 2.8, 2.4, 180, 340, 0.9, rgb(0x1E1E22))
    body_f = sdf.ellipsoid((-0.4, 0, 6.6), (5.8, 5.6, 5.9))
    body = split_by(sdf.mesh('body', body_f, (-6.5, -6.2, 0.5), (5.8, 6.2, 12.8), 0.16, (-0.4, 0, 6.6)),
                    lambda c, n: (c[:, 2] > 9.0) & (c[:, 2] < 11.6), 'black')
    tb = Tex()
    arm = sdf.mesh('black', sdf.capsule((0, 0, 0), (0.9, 0, -3.6), 1.75, 1.55), (-2, -2, -5.4), (2.8, 2, 2), 0.1)
    leg = sdf.mesh('black', sdf.smooth(sdf.capsule((0, 0, 0), (0.4, 0, -1.6), 1.9, 1.8), sdf.ellipsoid((0.9, 0, -2.0), (2.3, 1.9, 1.2)), k=0.5),
                   (-2.2, -2.2, -3.4), (3.4, 2.2, 2.1), 0.1)
    mats = {'body': tinted(tb, 0xF4F4F2, rough=0.8), 'head': tinted(th, 0xF4F4F2, rough=0.8), 'plain': solid(0xF4F4F2, rough=0.8),
            'black': fixed(0x1E1E22, rough=0.85)}
    parts = [Part('body', -1, (0, 0, 0), meshes=body), Part('head', 0, (1.8, 0, 15.2), meshes=head)]
    for s, n in ((1, 'arm_l'), (-1, 'arm_r')):
        parts.append(Part(n, 0, (1.4, s * 4.8, 9.6), (0, 0, s * 12), [arm]))
    for s, n in ((1, 'leg_l'), (-1, 'leg_r')):
        parts.append(Part(n, 0, (0.8, s * 3.2, 3.0), meshes=[leg]))
    parts += sdf_lids(1, hf, (0, 0, 0), 23, 2, 'black', (1.25, 1.5))
    return Pet('panda', parts, mats)


def chick():
    # corpo e cabeca numa gota so (pintinho de pelucia)
    f = sdf.smooth(sdf.sphere((0, 0, 6.6), 6.2), sdf.sphere((2.0, 0, 12.6), 4.9), k=2.6)
    tuft = sdf.smooth(sdf.chain([(2.0, 0, 17.0), (1.6, 0, 18.6), (0.6, 0, 19.2)], [0.7, 0.45, 0.25], k=0.3),
                      sdf.chain([(2.4, 0.4, 16.9), (3.0, 0.9, 18.0)], [0.5, 0.25], k=0.3), k=0.4)
    f = sdf.smooth(f, tuft, k=0.5)
    c = (2.0, 0, 12.6)
    body = sdf.mesh('body', f, (-6.8, -6.8, 0.2), (7.4, 6.8, 19.8), 0.16, c)
    beak = sdf.mesh('beak', sdf.smooth(sdf.capsule((6.4, 0, 12.4), (8.4, 0, 12.0), 1.1, 0.3), sdf.capsule((6.4, 0, 11.6), (7.9, 0, 11.4), 0.75, 0.25), k=0.4),
                    (5.0, -1.6, 10.2), (9.0, 1.6, 13.8), 0.07)
    t = Tex()
    t.gradient(-30, -80, 1.18)
    for s in (-1, 1):
        t.eye(s * 22, 6, 8, 11, iris=0x3A2410)
        t.blush(s * 36, -8, 7, 3.4, 0xFF9090)
    wing = sdf.mesh('wing', sdf.smooth(sdf.ellipsoid((-1.2, 0, -0.6), (3.2, 1.0, 2.3)), sdf.ellipsoid((-3.6, 0, -1.6), (1.4, 0.7, 1.0)), k=0.6),
                    (-5.6, -1.4, -3.4), (2.4, 1.4, 2.2), 0.09)
    foot = sdf.mesh('beak', sdf.smooth(sdf.capsule((0, 0, 0), (0, 0, -1.4), 0.35, 0.3), sdf.ellipsoid((0.9, 0, -1.5), (1.4, 0.35, 0.28)),
                                       sdf.mirror_y(sdf.ellipsoid((0.8, 0.6, -1.5), (1.2, 0.3, 0.26))), k=0.25), (-0.8, -1.4, -2.0), (2.6, 1.4, 0.5), 0.06)
    mats = {'body': tinted(t, 0xFFE04A, rough=0.85), 'plain': solid(0xFFE04A, rough=0.85), 'wing': solid(0xF5C531, rough=0.85),
            'beak': fixed(0xFF9A1F, rough=0.45)}
    parts = [Part('body', -1, (0, 0, 0), meshes=[body, beak])]
    for s, n in ((1, 'wing_l'), (-1, 'wing_r')):
        parts.append(Part(n, 0, (-0.4, s * 5.8, 8.0), (0, 0, -s * 8), [wing]))
    for s, n in ((1, 'foot_l'), (-1, 'foot_r')):
        parts.append(Part(n, 0, (0.8, s * 2.2, 1.7), meshes=[foot]))
    parts += sdf_lids(0, f, c, 22, 6, 'plain', (1.3, 1.5))
    return Pet('chick', parts, mats)


def duck():
    # patinho de borracha: corpo, cabeca e rabinho fundidos
    f = sdf.smooth(sdf.ellipsoid((-0.5, 0, 5.8), (7.4, 5.7, 5.0)), sdf.sphere((3.6, 0, 12.6), 4.5),
                   sdf.capsule((-6.0, 0, 7.0), (-8.0, 0, 9.8), 2.2, 0.5), k=2.4)
    c = (3.6, 0, 12.6)
    body = sdf.mesh('body', f, (-9.4, -6.4, 0.4), (8.6, 6.4, 17.4), 0.16, c)
    bill = sdf.mesh('bill', sdf.smooth(sdf.ellipsoid((8.2, 0, 11.8), (2.5, 2.1, 0.7)), sdf.ellipsoid((7.8, 0, 11.1), (2.0, 1.7, 0.5)), k=0.4),
                    (5.6, -2.4, 10.2), (10.9, 2.4, 12.8), 0.07)
    t = Tex()
    t.gradient(-30, -80, 1.12)
    for s in (-1, 1):
        t.eye(s * 34, 12, 7.5, 10.5, iris=0x2A1A0A)
        t.blush(s * 48, -4, 7, 3.2, 0xFF9A7A)
    wing = sdf.mesh('plain', sdf.smooth(sdf.ellipsoid((-1.6, 0, -0.8), (3.6, 1.0, 2.4)), sdf.ellipsoid((-4.4, 0, 0.0), (1.4, 0.7, 1.0)), k=0.6),
                    (-6.6, -1.4, -3.6), (2.4, 1.4, 1.8), 0.09)
    foot = sdf.mesh('bill', sdf.smooth(sdf.ellipsoid((1.0, 0, -1.0), (2.0, 1.4, 0.32)), sdf.capsule((0, 0, 0), (0.2, 0, -0.9), 0.3, 0.28), k=0.25),
                    (-1.3, -1.7, -1.6), (3.3, 1.7, 0.5), 0.06)
    mats = {'body': tinted(t, 0xFFD43B, rough=0.22), 'plain': solid(0xFFD43B, rough=0.22), 'bill': fixed(0xFF8C1A, rough=0.3)}
    parts = [Part('body', -1, (0, 0, 0), meshes=[body, bill])]
    for s, n in ((1, 'wing_l'), (-1, 'wing_r')):
        parts.append(Part(n, 0, (-0.8, s * 5.4, 8.0), meshes=[wing]))
    for s, n in ((1, 'foot_l'), (-1, 'foot_r')):
        parts.append(Part(n, 0, (0.6, s * 2.2, 1.3), meshes=[foot]))
    parts += sdf_lids(0, f, c, 34, 12, 'plain', (1.25, 1.4))
    return Pet('duck', parts, mats)


def frog():
    f = sdf.smooth(sdf.ellipsoid((0, 0, 5.0), (7.6, 7.0, 4.8)), sdf.mirror_y(sdf.sphere((2.6, 3.3, 9.0), 2.8)),
                   sdf.ellipsoid((3.0, 0, 4.0), (4.6, 5.6, 3.0)), k=1.8)
    c = (1.0, 0, 6.0)
    body = sdf.mesh('skin', f, (-8.4, -8, 0.0), (8.6, 8, 12.4), 0.16, c)
    t = Tex()
    t.gradient(-12, -40, 1.42)
    t.arc(0, -8, 40, 8, 192, 348, 1.5, rgb(0x1F5E1F))
    for s in (-1, 1):
        t.ell(s * 5, 6, 1.4, 1.1, rgb(0x1F5E1F))
        t.blush(s * 36, -10, 7, 3.2, 0xFF9AA8)
    for az, el in ((160, 40), (-150, 30), (175, 10), (140, 15), (-170, 50), (120, 45)):
        t.shade(az, el, 7, 6, 0.72)
    eye = [mellipsoid('white', (0, 0, 0), 1.9, 22, 14), mellipsoid('pupil', (1.25, 0, 0.1), (0.75, 1.0, 1.1), 16, 10),
           mellipsoid('white', (1.85, 0, 0.6), 0.32, 8, 6)]
    back = sdf.mesh('leg', sdf.smooth(sdf.capsule((0, 0, 0), (-2.8, 0, -0.2), 1.8, 1.4), sdf.ellipsoid((-0.6, 0.4, -2.3), (2.6, 1.4, 0.55)), k=0.6),
                    (-5, -2.2, -3.2), (2.2, 2.4, 2.0), 0.1)
    front = sdf.mesh('leg', sdf.smooth(sdf.capsule((0, 0, 0), (0.4, 0, -2.2), 0.9, 0.8), sdf.ellipsoid((0.9, 0, -2.5), (1.2, 0.9, 0.35)), k=0.4),
                     (-1.2, -1.2, -3.2), (2.4, 1.2, 1.2), 0.08)
    tongue = [cylinder('tongue', (0, 0, 0), (1, 0, 0), 0.5, 6.0, 12), mellipsoid('tongue', (6.0, 0, 0), 0.95, 12, 8)]
    mats = {'skin': tinted(t, 0x4CBF4C, rough=0.28), 'green': solid(0x4CBF4C, rough=0.28), 'leg': solid(0x3A9E3A, rough=0.35),
            'white': fixed(0xFFFFFF, rough=0.15), 'pupil': fixed(0x101010, rough=0.1), 'tongue': fixed(0xFF6B8B, rough=0.3)}
    parts = [Part('body', -1, (0, 0, 0), meshes=[body])]
    for s, n in ((1, 'eye_l'), (-1, 'eye_r')):
        parts.append(Part(n, 0, (3.5, s * 3.4, 10.0), meshes=eye))
    for s, n in ((1, 'lid_l'), (-1, 'lid_r')):
        parts.append(Part(n, 0, (3.5, s * 3.4, 10.0), meshes=[mellipsoid('green', (0, 0, 0), 2.35, 18, 12)]))
    for s, n in ((1, 'back_l'), (-1, 'back_r')):
        parts.append(Part(n, 0, (-4.2, s * 5.2, 3.0), meshes=[back]))
    for s, n in ((1, 'front_l'), (-1, 'front_r')):
        parts.append(Part(n, 0, (4.2, s * 4.0, 2.6), meshes=[front]))
    parts.append(Part('tongue', 0, (1.0, 0, 4.4), meshes=tongue))
    return Pet('frog', parts, mats)


def octopus():
    f = sdf.smooth(sdf.ellipsoid((0, 0, 0.6), (6.2, 6.2, 6.6)), sdf.ellipsoid((0, 0, -3.8), (5.4, 5.4, 2.0)), k=1.6)
    head = sdf.mesh('head', f, (-7, -7, -6.4), (7, 7, 7.8), 0.15, (0, 0, 0))
    t = Tex()
    t.soft(0, 52, 40, 24, 1.22, blur=12)
    for az, el in ((150, 30), (-160, 45), (120, 50), (-120, 20), (180, 60), (100, 20)):
        t.shade(az, el, 5, 4, 0.75)
    for s in (-1, 1):
        t.eye(s * 19, -6, 8.5, 11.5, iris=0x7A1E5A)
        t.blush(s * 34, -20, 7, 3.4)
    t.ell(0, -24, 3.2, 3.6, rgb(0x5A1E3A))
    pts = [(0, 0, 0), (1.6, 0, -1.6), (3.6, 0, -2.6), (5.6, 0, -2.4), (6.9, 0, -1.0)]
    tent = sdf.mesh('plain', sdf.chain(pts, [1.45, 1.2, 0.95, 0.7, 0.42], k=0.5), (-1.6, -1.6, -4.2), (7.6, 1.6, 1.6), 0.09)
    suck = [mellipsoid('sucker', (p[0], 0, p[2] - 0.95 + j * 0.18), (0.45, 0.45, 0.2), 10, 6) for j, p in enumerate(pts[1:4])]
    mats = {'head': tinted(t, 0xC95BD9, rough=0.28), 'plain': solid(0xC95BD9, rough=0.28), 'sucker': fixed(0xFFC6E8, rough=0.4)}
    parts = [Part('head', -1, (0, 0, 0), meshes=[head])]
    for k in range(6):
        a = math.radians(30 + k * 60)
        parts.append(Part(f'arm_{k}', 0, (math.cos(a) * 3.6, math.sin(a) * 3.6, -4.4), (0, math.degrees(a), 0), [tent] + suck))
    parts += sdf_lids(0, f, (0, 0, 0), 19, -6, 'plain', (1.4, 1.7))
    return Pet('octopus', parts, mats, hover=9.0)


def bee():
    # corpo deitado + cabeca fundidos; listras por geometria (posicao no X), cara na textura
    f = sdf.smooth(sdf.ellipsoid((-2.0, 0, 0), (5.6, 4.4, 4.4)), sdf.sphere((3.4, 0, 1.4), 4.1), k=1.8)
    f = sdf.smooth(f, sdf.capsule((-7.4, 0, -0.4), (-8.8, 0, -0.8), 0.7, 0.15), k=0.4)
    for s in (-1, 1):
        f = sdf.smooth(f, sdf.chain([(3.6, s * 1.4, 4.8), (4.2, s * 2.0, 6.6), (5.0, s * 2.8, 7.6)], [0.24, 0.2, 0.18], k=0.2),
                       sdf.sphere((5.1, s * 2.9, 7.8), 0.6), k=0.3)
    c = (3.4, 0, 1.4)
    m = sdf.mesh('body', f, (-9.4, -5, -5), (8.2, 5, 9), 0.15, c)
    band = lambda cc, n: ((cc[:, 0] < 0.6) & (np.floor((cc[:, 0] + 8.6) / 2.2) % 2 == 0)) | (cc[:, 2] > 4.6) | (cc[:, 0] < -7.2)  # noqa: E731
    body = split_by(m, band, 'dark')
    t = Tex()
    for s in (-1, 1):
        t.eye(s * 26, 4, 9, 12, iris=0x4A2A10)
        t.blush(s * 40, -12, 7, 3.4, 0xFF8A6A)
    t.smile(0, -14, 5, 3)
    mats = {'body': tinted(t, 0xFFC93C, rough=0.32), 'plain': solid(0xFFC93C, rough=0.32), 'dark': fixed(0x231A10, rough=0.4),
            'wing': fixed(0xE8F6FF, opacity=0.45, rough=0.05, backfaces=True)}
    parts = [Part('body', -1, (0, 0, 0), meshes=body),
             Part('wing_l', 0, (-1.4, 2.4, 3.8), meshes=[mellipsoid('wing', (-1.0, 2.8, 0.8), (2.8, 4.2, 0.2), 22, 12)]),
             Part('wing_r', 0, (-1.4, -2.4, 3.8), meshes=[mellipsoid('wing', (-1.0, -2.8, 0.8), (2.8, 4.2, 0.2), 22, 12)])]
    parts += sdf_lids(0, f, c, 26, 4, 'plain', (1.4, 1.6))
    return Pet('bee', parts, mats, hover=18.0)
