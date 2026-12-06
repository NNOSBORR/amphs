"""Gera project/core/features/world/impl/postfx/sky_embedded.inc.

Embute no DLL (e no preview) o que o shader sky usa:
  * sky_common.hlsli / sky_prelude.hlsli / sky_entry.hlsli (API dos packs, pra
    compilar pack de usuario em runtime);
  * os packs de assets/sky_shaders/*.json + .hlsl (mesmo nome);
  * o bytecode JA COMPILADO de cada pack embutido (amphs_ps_live / amphs_ps_face,
    ps_5_0 /O3, fonte montada igual ao runtime), comprimido com LZ4 HC: os packs
    levam 10-50 s por entrada no D3DCompile (loops desenrolados), entao os
    embutidos nao compilam no jogo.

Rodar depois de editar qualquer um deles (o build_shaders.bat chama isto).
Bytes crus em vez de string literal: o MSVC corta literal > 16 KB.
Requer: fxc.exe (Windows SDK) e o modulo python lz4 (sem ele embute sem comprimir).
"""
import concurrent.futures
import glob
import os
import pathlib
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]          # cs2/amphs
POSTFX = ROOT / "project/core/features/world/impl/postfx"
PACKS = ROOT / "assets/sky_shaders"
OUT = POSTFX / "sky_embedded.inc"
ENTRIES = ("amphs_ps_live", "amphs_ps_face", "amphs_ps_tex")

try:
    import lz4.block as lz4block
except ImportError:  # pragma: no cover
    lz4block = None


def find_fxc() -> str:
    hits = sorted(glob.glob(os.path.join(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"),
                                         r"Windows Kits\10\bin\10.*\x64\fxc.exe")))
    if not hits:
        raise SystemExit("[embed] fxc.exe nao encontrado no WinSDK")
    return hits[-1]


def strip_includes(text: str) -> str:
    # O runtime concatena common + prelude + pack + entry na ordem certa e
    # compila sem include handler (formato do pack nao permite #include).
    return "\n".join(l for l in text.splitlines() if not l.lstrip().startswith("#include")) + "\n"


def c_bytes(name: str, data: bytes) -> str:
    rows = []
    for i in range(0, len(data), 24):
        rows.append("    " + ",".join(f"0x{b:02x}" for b in data[i:i + 24]) + ",")
    return f"inline constexpr unsigned char {name}[] = {{\n" + "\n".join(rows) + "\n    0x00\n};\n"


def full_source(common: str, prelude: str, entry: str, pack_id: str, hlsl: str) -> str:
    # IGUAL a update_program( ) em sky_shader.cpp (o cache/embutido depende disso).
    return common + prelude + f'\n#line 1 "{pack_id}.hlsl"\n' + hlsl + '\n#line 1 "sky_entry.hlsli"\n' + entry


def compile_one(fxc: str, source: str, name: str, entry: str) -> bytes:
    with tempfile.TemporaryDirectory() as tmp:
        src = pathlib.Path(tmp) / name
        out = pathlib.Path(tmp) / "out.cso"
        src.write_bytes(source.encode("utf-8"))
        r = subprocess.run([fxc, "/nologo", "/T", "ps_5_0", "/O3", "/E", entry, "/Fo", str(out), str(src)],
                           capture_output=True, text=True)
        if r.returncode != 0 or not out.exists():
            raise SystemExit(f"[embed] fxc {name} {entry} falhou:\n{r.stdout}\n{r.stderr}")
        return out.read_bytes()


def main() -> int:
    texts = {}
    for var, fname in (("k_common", "sky_common.hlsli"), ("k_prelude", "sky_prelude.hlsli"), ("k_entry", "sky_entry.hlsli")):
        text = (POSTFX / fname).read_text(encoding="utf-8").replace("\r\n", "\n")
        texts[var] = text if var == "k_common" else strip_includes(text)

    packs = []
    for js in sorted(PACKS.glob("*.json")):
        hl = js.with_suffix(".hlsl")
        if not hl.exists():
            print(f"[embed] sem .hlsl para {js.name}", file=sys.stderr)
            return 1
        import json
        meta = json.loads(js.read_text(encoding="utf-8"))
        packs.append((js.stem, meta["id"], js.read_bytes().replace(b"\r\n", b"\n"), hl.read_bytes().replace(b"\r\n", b"\n")))

    fxc = find_fxc()
    jobs = {}
    with concurrent.futures.ThreadPoolExecutor(max_workers=6) as pool:
        for stem, pack_id, _, hlsl in packs:
            src = full_source(texts["k_common"], texts["k_prelude"], texts["k_entry"], pack_id, hlsl.decode("utf-8"))
            for e in ENTRIES:
                jobs[(stem, e)] = pool.submit(compile_one, fxc, src, f"{pack_id}.hlsl", e)
        code = {k: f.result() for k, f in jobs.items()}

    parts = [
        "// GERADO por tools/skyshader/embed.py - nao editar a mao.\n",
        "// Fontes: impl/postfx/sky_*.hlsli e assets/sky_shaders/*.json|.hlsl.\n",
        "#pragma once\n\nnamespace sky_embedded {\n\n",
    ]
    for var in ("k_common", "k_prelude", "k_entry"):
        parts.append(c_bytes(var, texts[var].encode("utf-8")))
        parts.append("\n")

    rows = []
    for stem, pack_id, js, hl in packs:
        parts.append(c_bytes(f"k_{stem}_json", js))
        parts.append(c_bytes(f"k_{stem}_hlsl", hl))
        sizes = []
        for e in ENTRIES:
            raw = code[(stem, e)]
            comp = lz4block.compress(raw, mode="high_compression", compression=12, store_size=False) if lz4block else raw
            short = e.replace("amphs_ps_", "")
            parts.append(c_bytes(f"k_{stem}_{short}", comp))
            sizes.append((short, len(raw), len(comp)))
            print(f"[embed] {stem} {e}: {len(raw)} -> {len(comp)} bytes")
        parts.append("\n")
        rows.append((stem, sizes))

    parts.append("// Bytecode: LZ4 bloco (sem tamanho embutido) se compressed, senao cru.\n")
    parts.append("struct pack\n{\n    const char* file;\n    const unsigned char* json;\n    std::size_t json_size;\n"
                 "    const unsigned char* hlsl;\n    std::size_t hlsl_size;\n"
                 "    const unsigned char* live;\n    std::size_t live_size;\n    std::size_t live_raw;\n"
                 "    const unsigned char* face;\n    std::size_t face_size;\n    std::size_t face_raw;\n"
                 "    const unsigned char* tex;\n    std::size_t tex_size;\n    std::size_t tex_raw;\n};\n\n")
    parts.append(f"inline constexpr bool k_compressed{{ {'true' if lz4block else 'false'} }};\n\n")
    parts.append("inline constexpr pack k_packs[] = {\n")
    for stem, sizes in rows:
        (_, live_raw, _), (_, face_raw, _), (_, tex_raw, _) = sizes
        # sizeof - 1: o 0x00 final e' so terminador.
        parts.append(f'    {{ "{stem}", k_{stem}_json, sizeof( k_{stem}_json ) - 1, k_{stem}_hlsl, sizeof( k_{stem}_hlsl ) - 1,\n'
                     f'      k_{stem}_live, sizeof( k_{stem}_live ) - 1, {live_raw}, k_{stem}_face, sizeof( k_{stem}_face ) - 1, {face_raw},\n'
                     f'      k_{stem}_tex, sizeof( k_{stem}_tex ) - 1, {tex_raw} }},\n')
    parts.append("};\n\n} // namespace sky_embedded\n")

    OUT.write_text("".join(parts), encoding="utf-8", newline="\n")
    print(f"[embed] {OUT.name}: {len(packs)} packs")
    return 0


if __name__ == "__main__":
    sys.exit(main())
