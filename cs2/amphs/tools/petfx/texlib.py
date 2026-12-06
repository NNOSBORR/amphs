"""Texturas pintadas dos pets (projecao equiretangular das esferas, ver meshlib).

Cada textura tem duas camadas pintadas juntas:
- cor: o que aparece. Areas "do corpo" sao pintadas em CINZA (luminancia) e a cor
  vem do g_vColorTint do material (variantes de cor = so outro .vmat, mesma textura).
- mascara de tint (F_TINT_MASK): branco onde a cor do material vale (corpo),
  preto nos detalhes que nao mudam de cor (olhos, boca, brilho, bochecha).
"""
import math

from PIL import Image, ImageDraw, ImageFilter

# cinza da cor "principal" do corpo; tint = cor_desejada / BODY_GRAY
BODY_GRAY = 0.80


def rgb(hexv, a=255):
    return ((hexv >> 16) & 255, (hexv >> 8) & 255, hexv & 255, a)


def gray(v, a=255):
    g = int(round(max(0.0, min(1.0, v)) * 255))
    return (g, g, g, a)


class Tex:
    """Pinta em graus: az 0 = frente (+ = direita de quem olha), el 0 = equador.

    shade(v) pinta corpo (tintavel) com luminancia relativa v (1 = BODY_GRAY).
    As outras primitivas recebem cor fixa e marcam a mascara como preta."""

    def __init__(self, base=1.0, w=1024, h=512, ss=2, tinted=True):
        self.w, self.h, self.ss = w, h, ss
        self.tinted = tinted
        self.img = Image.new('RGBA', (w * ss, h * ss), gray(BODY_GRAY * base) if tinted else rgb(base))
        self.mask = Image.new('L', (w * ss, h * ss), 255 if tinted else 0)
        self.d = ImageDraw.Draw(self.img, 'RGBA')
        self.md = ImageDraw.Draw(self.mask)

    # ------------------------------------------------------------ coords
    def px(self, az, el):
        W, H = self.w * self.ss, self.h * self.ss
        return ((0.5 + az / 360.0) * W, (0.5 - el / 180.0) * H)

    def _bbox(self, az, el, rx, ry, stretch=True):
        if stretch:
            rx = rx / max(math.cos(math.radians(el)), 0.2)
        x0, y0 = self.px(az - rx, el + ry)
        x1, y1 = self.px(az + rx, el - ry)
        return [x0, y0, x1, y1]

    # ------------------------------------------------------------ primitivas
    def ell(self, az, el, rx, ry, col, stretch=True, tint=False):
        bb = self._bbox(az, el, rx, ry, stretch)
        c = col if len(col) == 4 else col + (255,)
        self.d.ellipse(bb, fill=c)
        if c[3] >= 200 or tint:
            self.md.ellipse(bb, fill=255 if tint else 0)
        return self

    def shade(self, az, el, rx, ry, v, a=255, stretch=True):
        """Area do corpo mais clara/escura (continua tintavel)."""
        return self.ell(az, el, rx, ry, gray(BODY_GRAY * v, a), stretch, tint=True)

    def poly(self, pts, col, tint=False):
        p = [self.px(a, e) for a, e in pts]
        c = col if len(col) == 4 else col + (255,)
        self.d.polygon(p, fill=c)
        if c[3] >= 200 or tint:
            self.md.polygon(p, fill=255 if tint else 0)
        return self

    def line(self, pts, width, col, tint=False):
        p = [self.px(a, e) for a, e in pts]
        w = max(1, int(width / 180.0 * self.h * self.ss))
        c = col if len(col) == 4 else col + (255,)
        self.d.line(p, fill=c, width=w, joint='curve')
        if c[3] >= 200 or tint:
            self.md.line(p, fill=255 if tint else 0, width=w, joint='curve')
        # pontas redondas
        r = w / 2
        for (x, y) in (p[0], p[-1]):
            self.d.ellipse([x - r, y - r, x + r, y + r], fill=c)
            if c[3] >= 200 or tint:
                self.md.ellipse([x - r, y - r, x + r, y + r], fill=255 if tint else 0)
        return self

    def arc(self, az, el, rx, ry, a0, a1, width, col, steps=28):
        pts = []
        for k in range(steps + 1):
            t = math.radians(a0 + (a1 - a0) * k / steps)
            pts.append((az + math.cos(t) * rx, el + math.sin(t) * ry))
        return self.line(pts, width, col)

    def half_down(self, az, el, rx, ry, col, steps=32):
        """Metade de baixo de uma elipse (boca aberta)."""
        pts = []
        for k in range(steps + 1):
            t = math.pi + math.pi * k / steps
            pts.append((az + math.cos(t) * rx, el + math.sin(t) * ry))
        return self.poly(pts, col)

    def gradient(self, el_from, el_to, v_or_col, tint=True):
        """Faixa horizontal: de transparente (el_from) ate cheio (el_to).
        Com tint=True recebe luminancia relativa (float) e continua tintavel."""
        col = gray(BODY_GRAY * v_or_col) if tint else v_or_col
        W, H = self.w * self.ss, self.h * self.ss
        y0, y1 = self.px(0, el_from)[1], self.px(0, el_to)[1]
        lo, hi = int(min(y0, y1)), int(max(y0, y1))
        overlay = Image.new('RGBA', (W, H), (0, 0, 0, 0))
        od = ImageDraw.Draw(overlay)
        for y in range(H):
            if y0 < y1:
                t = 0.0 if y < lo else 1.0 if y >= hi else (y - lo) / max(hi - lo, 1)
            else:
                t = 0.0 if y > hi else 1.0 if y <= lo else (hi - y) / max(hi - lo, 1)
            if t <= 0:
                continue
            t = t * t * (3 - 2 * t)
            od.line([(0, y), (W, y)], fill=col[:3] + (int(col[3] * t),))
        self.img = Image.alpha_composite(self.img, overlay)
        self.d = ImageDraw.Draw(self.img, 'RGBA')
        return self

    def soft(self, az, el, rx, ry, v, blur=18):
        """Mancha suave do corpo (cupula, barriga): elipse borrada, tintavel."""
        W, H = self.w * self.ss, self.h * self.ss
        # borra so o alfa: borrar RGBA com fundo preto transparente deixava halo escuro
        alpha = Image.new('L', (W, H), 0)
        ImageDraw.Draw(alpha).ellipse(self._bbox(az, el, rx, ry), fill=255)
        alpha = alpha.filter(ImageFilter.GaussianBlur(blur * self.ss))
        layer = Image.new('RGBA', (W, H), gray(BODY_GRAY * v))
        layer.putalpha(alpha)
        self.img = Image.alpha_composite(self.img, layer)
        self.d = ImageDraw.Draw(self.img, 'RGBA')
        return self

    # ------------------------------------------------------------ rostinho
    def eye(self, az, el, rx, ry, iris=0x3A2A5A, pupil=0x0E0A16, glint=True):
        """Olho estilo anime: contorno escuro, iris com degrade, dois brilhos."""
        self.ell(az, el, rx, ry, rgb(pupil))
        self.ell(az, el - ry * 0.25, rx * 0.78, ry * 0.62, rgb(iris))
        self.ell(az, el - ry * 0.05, rx * 0.5, ry * 0.42, rgb(pupil))
        if glint:
            self.ell(az + rx * 0.3, el + ry * 0.38, rx * 0.36, ry * 0.3, rgb(0xFFFFFF))
            self.ell(az - rx * 0.32, el - ry * 0.45, rx * 0.16, ry * 0.13, rgb(0xFFFFFF))
        return self

    def dot_eye(self, az, el, rx, ry, col=0x14101C):
        self.ell(az, el, rx, ry, rgb(col))
        self.ell(az + rx * 0.3, el + ry * 0.35, rx * 0.34, ry * 0.3, rgb(0xFFFFFF))
        return self

    def blush(self, az, el, rx=7, ry=3.5, col=0xFF8FB0):
        return self.ell(az, el, rx, ry, rgb(col, 150))

    def smile(self, az, el, rx, ry, width=1.4, col=0x3A1E2A):
        return self.arc(az, el, rx, ry, 200, 340, width, rgb(col))

    # ------------------------------------------------------------ saida
    def save(self, path, mask_path=None):
        self.img.resize((self.w, self.h), Image.LANCZOS).convert('RGB').save(path)
        if mask_path:
            self.mask.resize((self.w // 2, self.h // 2), Image.LANCZOS).save(mask_path)


def solid(path, color, size=8):
    Image.new('RGB', (size, size), color[:3]).save(path)
