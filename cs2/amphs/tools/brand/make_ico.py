# Icone .ico do amphs.exe / AmphsPreview.exe: "Hex a" num tile escuro arredondado
# (aparece em tema claro e escuro do Explorer). Tamanhos 16..256.
# uso: python -I make_brand.py out512 512 && python -I make_ico.py out512/mark.png amphs.ico
import sys
from PIL import Image, ImageDraw, ImageFilter

mark = Image.open(sys.argv[1]).convert("RGBA")
S = 256

def tile(size):
    t = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    mask = Image.new("L", (size, size), 0)
    ImageDraw.Draw(mask).rounded_rectangle([0, 0, size - 1, size - 1], radius=int(size * 0.22), fill=255)
    bg = Image.new("RGBA", (size, size), (14, 11, 20, 255))
    glow = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    ImageDraw.Draw(glow).ellipse([size * 0.18, size * 0.18, size * 0.82, size * 0.82], fill=(150, 60, 150, 140))
    bg = Image.alpha_composite(bg, glow.filter(ImageFilter.GaussianBlur(size * 0.14)))
    # o desenho ocupa ~71% da altura da textura; 0.80 do tile -> textura = 0.80/0.71 do tile
    ms = int(size * 0.80 / 0.71)
    m = mark.resize((ms, ms), Image.LANCZOS)
    ox, oy = int(size / 2 - 0.48 * ms), int(size / 2 - 0.515 * ms)
    layer = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    layer.paste(m, (ox, oy), m)
    bg = Image.alpha_composite(bg, layer)
    t.paste(bg, (0, 0), mask)
    return t

big = tile(S)
big.save(sys.argv[2], format="ICO", sizes=[(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)])
big.save(sys.argv[2].replace(".ico", "_256.png"))
print("ok")
