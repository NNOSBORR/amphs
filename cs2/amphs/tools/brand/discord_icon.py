# Icone 512px do servidor/bot no Discord: "Hex a" sobre fundo escuro com brilho.
# uso: python -I make_brand.py out512 512 && python -I discord_icon.py out512/mark.png saida.png
import sys
from PIL import Image, ImageDraw, ImageFilter
mark = Image.open(sys.argv[1]).convert("RGBA")
S = 512
bg = Image.new("RGBA", (S, S), (12, 10, 17, 255))
glow = Image.new("RGBA", (S, S), (0, 0, 0, 0))
ImageDraw.Draw(glow).ellipse([96, 96, 416, 416], fill=(150, 60, 150, 150))
bg = Image.alpha_composite(bg, glow.filter(ImageFilter.GaussianBlur(70)))
size = 400
m = mark.resize((size, size), Image.LANCZOS)
ox, oy = int(256 - 0.48 * size), int(256 - 0.515 * size)
halo = Image.new("RGBA", (S, S), (0, 0, 0, 0)); halo.paste(m, (ox, oy), m)
tint = Image.new("RGBA", (S, S), (240, 98, 146, 0)); tint.putalpha(halo.getchannel("A").point(lambda a: a * 0.55))
bg = Image.alpha_composite(bg, tint.filter(ImageFilter.GaussianBlur(18)))
bg = Image.alpha_composite(bg, halo)
bg.convert("RGB").save(sys.argv[2], optimize=True)
print("ok")
