# Imagens da marca pro Stripe (Configurações > Branding e foto do produto), a partir do "Hex a".
#  stripe_icon.png  512x512, tile escuro com brilho (o Stripe arredonda sozinho)
#  stripe_logo.png  Hex a + wordmark "amphs[pílula]club" em Unbounded, fundo transparente
# uso: python -I make_brand.py out512 512 && python -I make_stripe.py out512/mark.png <pasta de saída>
import os, sys
from PIL import Image, ImageDraw, ImageFilter, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
PINK = (240, 98, 146); LILAC = (165, 176, 240); WHITE = (244, 238, 246); BG = (14, 11, 20)
mark = Image.open(sys.argv[1]).convert("RGBA")
OUT = sys.argv[2]

def icon(size):
    bg = Image.new("RGBA", (size, size), BG + (255,))
    glow = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    ImageDraw.Draw(glow).ellipse([size * 0.18, size * 0.18, size * 0.82, size * 0.82], fill=(150, 60, 150, 140))
    bg = Image.alpha_composite(bg, glow.filter(ImageFilter.GaussianBlur(size * 0.14)))
    ms = int(size * 0.74 / 0.71)  # mesmo enquadramento do make_ico.py, com margem p/ o recorte redondo
    m = mark.resize((ms, ms), Image.LANCZOS)
    layer = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    layer.paste(m, (int(size / 2 - 0.48 * ms), int(size / 2 - 0.515 * ms)), m)
    return Image.alpha_composite(bg, layer)

def pill(h):
    # cápsula inclinada -35°: metade rosa, metade branca (mesma pílula do wordmark do site)
    S = 4; w, r = int(h * 2.2) * S, int(h / 2) * S
    img = Image.new("RGBA", (w + 2 * r, w + 2 * r), (0, 0, 0, 0)); d = ImageDraw.Draw(img)
    cx, cy = img.width // 2, img.height // 2
    l, rr = cx - w // 2, cx + w // 2
    d.ellipse([l, cy - r, l + 2 * r, cy + r], fill=PINK + (255,)); d.rectangle([l + r, cy - r, cx, cy + r], fill=PINK + (255,))
    d.ellipse([rr - 2 * r, cy - r, rr, cy + r], fill=WHITE + (255,)); d.rectangle([cx + S, cy - r, rr - r, cy + r], fill=WHITE + (255,))
    img = img.rotate(35, resample=Image.BICUBIC, expand=False)
    img = img.crop(img.getbbox())
    return img.resize((img.width // S, img.height // S), Image.LANCZOS)

def logo(H=256):
    m = mark.crop(mark.getbbox())
    m = m.resize((int(m.width * H / m.height), H), Image.LANCZOS)
    fs = int(H * 0.46)
    bold = ImageFont.truetype(os.path.join(HERE, "unbounded-800.ttf"), fs)
    reg = ImageFont.truetype(os.path.join(HERE, "unbounded-400.ttf"), fs)
    p = pill(int(fs * 0.34))
    gap = int(H * 0.16); sp = int(fs * 0.10)
    w1 = int(bold.getlength("amphs")); w2 = int(reg.getlength("club"))
    W = m.width + gap + w1 + sp + p.width + sp + w2 + 8
    img = Image.new("RGBA", (W, H), (0, 0, 0, 0)); d = ImageDraw.Draw(img)
    img.paste(m, (0, 0), m)
    base = int(H * 0.70)  # linha de base do texto alinhada com o pé do bojo
    x = m.width + gap
    d.text((x, base), "amphs", font=bold, fill=WHITE, anchor="ls"); x += w1 + sp
    img.paste(p, (x, base - int(fs * 0.36) - p.height // 2), p); x += p.width + sp
    d.text((x, base), "club", font=reg, fill=LILAC, anchor="ls")
    return img.crop(img.getbbox())

os.makedirs(OUT, exist_ok=True)
icon(512).convert("RGB").save(os.path.join(OUT, "stripe_icon.png"), optimize=True)
logo().save(os.path.join(OUT, "stripe_logo.png"), optimize=True)
# variante do logo em tile escuro (foto do produto: o Checkout mostra em fundo claro)
lg = logo(200); pad = 80
tile = Image.new("RGBA", (lg.width + 2 * pad, lg.width + 2 * pad), BG + (255,))
glow = Image.new("RGBA", tile.size, (0, 0, 0, 0))
ImageDraw.Draw(glow).ellipse([tile.width * 0.15, tile.height * 0.3, tile.width * 0.85, tile.height * 0.7], fill=(150, 60, 150, 120))
tile = Image.alpha_composite(tile, glow.filter(ImageFilter.GaussianBlur(tile.width * 0.08)))
tile.paste(lg, (pad, (tile.height - lg.height) // 2), lg)
tile.convert("RGB").resize((1024, 1024), Image.LANCZOS).save(os.path.join(OUT, "stripe_product.png"), optimize=True)
print("ok")
