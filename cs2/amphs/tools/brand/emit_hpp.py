import sys
out = sys.argv[1]; items = sys.argv[2:]
lines = ["#pragma once", "",
 "// Marca amphs \"Hex a\" (2026-10-13): mark.png em cores fixas, pilula do wordmark",
 "// (pill_tint = metade tintada pelo accent) e Unbounded (OFL, subset ASCII).",
 "// Gerado por amphs/tools/brand/make_brand.py + emit_hpp.py (ver README) - nao editar a mao.", "",
 "namespace resources::brand {", ""]
for it in items:
    name, path = it.split("=")
    data = open(path, "rb").read()
    lines.append(f"\tinline const unsigned char {name}[{len(data)}]{{")
    for i in range(0, len(data), 16):
        lines.append("\t\t" + ", ".join(f"0x{b:02x}" for b in data[i:i+16]) + ",")
    lines.append("\t};"); lines.append("")
lines.append("} // namespace resources::brand"); lines.append("")
open(out, "w", newline="\n").write("\n".join(lines))
