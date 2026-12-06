"""Gera project/core/features/changer/sticker_markup_table.hpp.

Le o bloco StickerMarkup de cada weapon_*.vmdl_c do pak01 e grava, por modelo,
quais Index existem na malha nova (body_hd) e na antiga (LegacyModel = true), e
quais estao Deprecated.

Quem le o modelo e o resourceinfo.exe do PROPRIO CS2 (game/bin/win64, vem com as
Workshop Tools): o Source2Viewer-CLI nao abre o KV3 novo de alguns modelos
(AUG e R8 em 2026-11).

Rodar depois de update do CS2 que mexa em modelo de arma:
    python -I tools/sticker_markup/gen_table.py

Precisa de: pip install vpk.
CS2 em outro lugar: set CS2_DIR=<pasta Counter-Strike Global Offensive>
"""
import os
import re
import subprocess
import sys
import tempfile

import vpk

CS2 = os.environ.get("CS2_DIR", "F:/SteamLibrary/steamapps/common/Counter-Strike Global Offensive")
RESOURCEINFO = os.path.join(CS2, "game", "bin", "win64", "resourceinfo.exe")
GAME = os.path.join(CS2, "game", "csgo")
HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.normpath(os.path.join(HERE, "..", "..", "project", "core", "features", "changer", "sticker_markup_table.hpp"))

SKIP = re.compile(r"_(mag|clip|bullet|casing|shell|ag2|stattrak|nametag|scope_lens)$")
KEYVALUES = re.compile(r'm_keyValueText = "(.*)"\s*$', re.M)


def model_keyvalues(local):
    """Texto KV3 do m_keyValueText do modelo (onde mora o StickerMarkup)."""
    out = subprocess.run([RESOURCEINFO, "-game", GAME, "-i", local, "-b", "DATA"],
                         capture_output=True, text=True, errors="replace", timeout=180).stdout
    m = KEYVALUES.search(out)
    if not m:
        return ""
    return m.group(1).replace("\\n", "\n").replace("\\t", "\t").replace('\\"', '"')


def markup_block(text):
    at = text.find("StickerMarkup = \n")
    if at < 0:
        return ""
    # entradas do bloco: ate fechar o colchete de nivel 1
    end = re.search(r"\n\t\]", text[at:])
    return text[at: at + (end.end() if end else len(text) - at)]


def parse(block):
    """-> lista de (index, legacy, deprecated)"""
    rows = []
    # cada entrada e um "{" de nivel 2; os campos seguintes pertencem a ela
    parts = re.split(r"\n\t\t\{\n", block)
    for part in parts[1:]:
        m = re.search(r"\bIndex = (\d+)", part)
        if not m:
            continue
        rows.append((int(m.group(1)),
                     re.search(r"\bLegacyModel = true", part) is not None,
                     re.search(r"\bDeprecated = true", part) is not None))
    return rows


def fmt(mask, dep):
    return "[" + ",".join("%d%s" % (i, "d" if dep >> i & 1 else "") for i in range(8) if mask >> i & 1) + "]"


def main():
    if not os.path.isfile(RESOURCEINFO):
        print("resourceinfo.exe nao encontrado:", RESOURCEINFO, file=sys.stderr)
        return 1
    pak = vpk.open(os.path.join(GAME, "pak01_dir.vpk"))
    names = []
    for path in pak:
        low = path.lower()
        if not low.startswith("weapons/models/") or not low.endswith(".vmdl_c"):
            continue
        base = low.rsplit("/", 1)[-1][:-len(".vmdl_c")]
        if not base.startswith("weapon_") or SKIP.search(base):
            continue
        names.append((base, path))

    table = {}
    with tempfile.TemporaryDirectory() as tmp:
        for base, path in sorted(names):
            local = os.path.join(tmp, base + ".vmdl_c")
            with open(local, "wb") as f:
                f.write(pak[path].read())
            try:
                text = model_keyvalues(local)
            except Exception as e:  # noqa: BLE001
                print("resourceinfo falhou em", base, e, file=sys.stderr)
                continue
            finally:
                os.remove(local)
            rows = parse(markup_block(text))
            if not rows:
                continue
            masks = [0, 0, 0, 0]  # hd, hd_dep, legacy, legacy_dep
            for index, legacy, deprecated in rows:
                if index > 7:
                    print("Index > 7 em", base, index, file=sys.stderr)
                    continue
                masks[2 if legacy else 0] |= 1 << index
                if deprecated:
                    masks[3 if legacy else 1] |= 1 << index
            table[base] = masks
            print("%-28s hd=%s legacy=%s" % (base, fmt(masks[0], masks[1]), fmt(masks[2], masks[3])))
            sys.stdout.flush()

    if len(table) < 20:
        print("so %d modelos com StickerMarkup: nao gravei (pak/resourceinfo errado?)" % len(table), file=sys.stderr)
        return 1

    lines = [
        "#pragma once",
        "",
        "// GERADO por tools/sticker_markup/gen_table.py - nao editar a mao.",
        "// Fonte: bloco StickerMarkup de cada weapon_*.vmdl_c do pak01. Bit i = existe",
        "// uma marcacao com Index i naquela malha (hd = malha nova; legacy = LegacyModel).",
        "",
        "#include <cstdint>",
        "#include <string_view>",
        "",
        "namespace features::changer::sticker_markup::detail {",
        "",
        "\tstruct row",
        "\t{",
        "\t\tstd::string_view model{};",
        "\t\tstd::uint8_t hd{}, hd_deprecated{}, legacy{}, legacy_deprecated{};",
        "\t};",
        "",
        "\tinline constexpr row k_rows[]{",
    ]
    for base in sorted(table):
        m = table[base]
        lines.append("\t\t{ \"%s\", 0x%02X, 0x%02X, 0x%02X, 0x%02X }," % (base, m[0], m[1], m[2], m[3]))
    lines += ["\t};", "", "} // namespace features::changer::sticker_markup::detail", ""]
    with open(OUT, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines))
    print("gravado:", OUT, "(%d modelos)" % len(table))
    return 0


if __name__ == "__main__":
    sys.exit(main())
