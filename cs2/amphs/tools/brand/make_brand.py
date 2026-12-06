# Rasteriza a marca amphs "Hex a" (2026-10-13) + a pilula do wordmark em PNG 128px.
#  mark.png      = "a" com bojo hexagonal (gradiente rosa->lilas), haste branca e pilula
#                  no centro — cores fixas da marca, sem tint.
#  pill_tint.png = metade esquerda da pilula (branca, tintada pelo accent no draw)
#  pill_base.png = metade direita (branca, sem tint)
import math, sys
from PIL import Image, ImageDraw
OUT = sys.argv[1]
S = int(sys.argv[2]) if len(sys.argv) > 2 else 128  # 2o arg = tamanho (ex.: 512 p/ icone do Discord)
SS = max(2, 1024 // S); N = S * SS; k = N / 100.0
PINK = (240, 98, 146); LILAC = (165, 176, 240); WHITE = (244, 238, 246)

def thick_polyline(d, pts, w, fill, closed=False):
    pts = [(x * k, y * k) for x, y in pts]
    if closed: pts = pts + [pts[0]]
    r = w * k / 2
    for a, b in zip(pts, pts[1:]): d.line([a, b], fill=fill, width=int(w * k))
    for x, y in pts: d.ellipse([x - r, y - r, x + r, y + r], fill=fill)

def bezier(p0, p1, p2, p3, n=32):
    out = []
    for i in range(n + 1):
        u = i / n; v = 1 - u
        out.append((v**3*p0[0] + 3*v*v*u*p1[0] + 3*v*u*u*p2[0] + u**3*p3[0],
                    v**3*p0[1] + 3*v*v*u*p1[1] + 3*v*u*u*p2[1] + u**3*p3[1]))
    return out

def save(img, name):
    img.resize((S, S), Image.LANCZOS).save(f"{OUT}/{name}.png", optimize=True)

def capsule_halves(d, cx_l, cx_r, cy, r, left_fill, right_fill, split_l, split_r):
    # metade esquerda: semicirculo em cx_l + retangulo ate split_l; direita idem
    d.ellipse([(cx_l - r) * k, (cy - r) * k, (cx_l + r) * k, (cy + r) * k], fill=left_fill)
    d.rectangle([cx_l * k, (cy - r) * k, split_l * k, (cy + r) * k], fill=left_fill)
    d.ellipse([(cx_r - r) * k, (cy - r) * k, (cx_r + r) * k, (cy + r) * k], fill=right_fill)
    d.rectangle([split_r * k, (cy - r) * k, cx_r * k, (cy + r) * k], fill=right_fill)

def mark():
    img = Image.new("RGBA", (N, N), (0, 0, 0, 0))
    # bojo hexagonal: traco 10 com juntas redondas, gradiente diagonal do bbox (25..63, 38..82)
    m = Image.new("L", (N, N), 0)
    thick_polyline(ImageDraw.Draw(m), [(44, 38), (63, 49), (63, 71), (44, 82), (25, 71), (25, 49)], 10, 255, closed=True)
    grad = Image.new("RGBA", (N, N))
    gp = grad.load()
    for y in range(N):
        v = (y / k - 38) / 44
        for x in range(N):
            t = min(max(((x / k - 25) / 38 + v) / 2, 0.0), 1.0)
            gp[x, y] = tuple(int(PINK[i] + (LILAC[i] - PINK[i]) * t) for i in range(3)) + (255,)
    img.paste(grad, (0, 0), m)
    d = ImageDraw.Draw(img)
    # haste: gancho de cima + descida reta
    stem = bezier((26, 26), (34, 17), (52, 15), (63, 23)) + bezier((63, 23), (69, 27.5), (71, 34), (71, 42))[1:] + [(71, 84)]
    thick_polyline(d, stem, 10, WHITE + (255,))
    # pilula no centro do bojo, girada -35 em torno de (44,60)
    p = Image.new("RGBA", (N, N), (0, 0, 0, 0))
    capsule_halves(ImageDraw.Draw(p), 38, 50, 60, 4, PINK + (255,), WHITE + (255,), 44, 45)
    p = p.rotate(35, center=(44 * k, 60 * k), resample=Image.BICUBIC)
    return Image.alpha_composite(img, p)

def pill(left):
    img = Image.new("RGBA", (N, N), (0, 0, 0, 0)); d = ImageDraw.Draw(img)
    if left:
        capsule_halves(d, 30, 1000, 50, 16, (255, 255, 255, 255), (0, 0, 0, 0), 49.2, 1000)
    else:
        capsule_halves(d, -1000, 70, 50, 16, (0, 0, 0, 0), WHITE + (255,), -1000, 50.8)
    return img.rotate(35, center=(50 * k, 50 * k), resample=Image.BICUBIC)

save(mark(), "mark")
save(pill(True), "pill_tint"); save(pill(False), "pill_base")
print("ok")
