# Gera project/core/resources/fonts/jakarta.hpp (fonte do MENU) a partir do Plus
# Jakarta Sans variavel do Google Fonts (OFL 1.1, sem Reserved Font Name):
#   https://github.com/google/fonts/tree/main/ofl/plusjakartasans
#
# O xdraw nao aplica eixo de peso, entao saem duas instancias estaticas (wght 500
# e 700). Unica alteracao no desenho: o ESPACO passa de 0.173 em pra 0.26 em. O
# xdraw arredonda o avanco pro pixel (autohint) e, nos 12-16 px do menu, o espaco
# original dava 2 px: "Hit Logs" lia "HitLogs". 0.26 em devolve os 3 px da Inter.
#
# Uso (na pasta tools):
#   python -I make_jakarta_font.py
import os

from fontTools.ttLib import TTFont
from fontTools.varLib import instancer

HERE = os.path.dirname(os.path.abspath(__file__))
FONTS = os.path.normpath(os.path.join(HERE, "..", "project", "core", "resources", "fonts"))
SOURCE = os.path.join(FONTS, "src", "PlusJakartaSans[wght].ttf")
HEADER = os.path.join(FONTS, "jakarta.hpp")
SPACE_EM = 0.26


def emit(name, data):
    out = [f"\tinline unsigned char {name}[ {len(data)} ]\n", "\t{\n"]
    for i in range(0, len(data), 12):
        line = ", ".join(f"0x{b:02X}" for b in data[i:i + 12])
        out.append(f"\t\t{line}{',' if i + 12 < len(data) else ''}\n")
    out.append("\t};\n")
    return "".join(out)


def main():
    blobs = []
    for name, wght, style in (("medium", 500, "Medium"), ("bold", 700, "Bold")):
        font = instancer.instantiateVariableFont(TTFont(SOURCE), {"wght": wght})
        cmap, hmtx = font.getBestCmap(), font["hmtx"]
        advance = round(SPACE_EM * font["head"].unitsPerEm)
        for cp in (0x20, 0xA0):
            if cp in cmap:
                old, lsb = hmtx[cmap[cp]]
                hmtx[cmap[cp]] = (advance, lsb)
        path = os.path.join(FONTS, "src", f"PlusJakartaSans-{style}-amphs.ttf")
        font.save(path)
        with open(path, "rb") as fh:
            data = fh.read()
        blobs.append((name, data))
        print(f"{os.path.basename(path)}: {len(data)} bytes, espaco {old} -> {advance}")

    text = "#pragma once\n\n"
    text += "// Plus Jakarta Sans (OFL 1.1, github.com/google/fonts ofl/plusjakartasans): fonte\n"
    text += "// do MENU. Instancias estaticas wght 500/700 da variavel, com o espaco alargado\n"
    text += "// pra 0.26 em. Gerado por tools/make_jakarta_font.py; fonte original + OFL.txt em src/.\n"
    text += "namespace resources::fonts::jakarta {\n\n"
    text += "\n".join(emit(n, d) for n, d in blobs)
    text += "\n} // namespace resources::fonts::jakarta\n"
    with open(HEADER, "w", encoding="ascii", newline="\n") as fh:
        fh.write(text)
    print(f"{HEADER}: {os.path.getsize(HEADER)} bytes")


main()
