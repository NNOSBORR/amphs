# Valida TODOS os patterns de protection/patterns.cpp contra as DLLs do CS2
# instaladas. Roda depois de cada update do jogo: em 2 s diz quais quebraram,
# em vez de descobrir por crash ou por feature morrendo calada.
#
#   0 hits  -> QUEBRADO, a assinatura sumiu (update mexeu na funcao)
#   1 hit   -> ok
#   N hits  -> AMBIGUO, resolve_pattern pega o primeiro e pode ser o errado
#
# Escaneia so as secoes executaveis do PE em disco. Bytes de codigo em disco e
# em memoria batem; o que difere sao enderecos absolutos, e esses os patterns ja
# cobrem com '??'.

import os
import re
import struct
import sys

CS2 = os.environ.get(
    "CS2_DIR",
    r"F:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive")

# Onde cada modulo mora dentro da instalacao.
SEARCH_DIRS = [
    os.path.join(CS2, "game", "csgo", "bin", "win64"),
    os.path.join(CS2, "game", "bin", "win64"),
]

HERE = os.path.dirname(os.path.abspath(__file__))
PATTERNS_CPP = os.path.normpath(
    os.path.join(HERE, "..", "..", "project", "protection", "patterns.cpp"))


def find_module(name):
    for directory in SEARCH_DIRS:
        candidate = os.path.join(directory, name)
        if os.path.isfile(candidate):
            return candidate
    return None


def executable_sections(path):
    """Devolve [(dados, nome)] das secoes com o bit de execucao."""
    with open(path, "rb") as handle:
        blob = handle.read()

    pe = struct.unpack_from("<I", blob, 0x3C)[0]
    if blob[pe:pe + 4] != b"PE\0\0":
        raise ValueError("nao e um PE: " + path)

    sections = struct.unpack_from("<H", blob, pe + 6)[0]
    opt_size = struct.unpack_from("<H", blob, pe + 20)[0]
    table = pe + 24 + opt_size

    out = []
    for i in range(sections):
        entry = table + i * 40
        name = blob[entry:entry + 8].rstrip(b"\0").decode("latin1")
        raw_size = struct.unpack_from("<I", blob, entry + 16)[0]
        raw_ptr = struct.unpack_from("<I", blob, entry + 20)[0]
        flags = struct.unpack_from("<I", blob, entry + 36)[0]

        if flags & 0x20000000 and raw_size:          # IMAGE_SCN_MEM_EXECUTE
            out.append((blob[raw_ptr:raw_ptr + raw_size], name))

    return out


def to_regex(body):
    """Converte o corpo do pattern amphs em regex de bytes.

    Os operadores nao sao bytes e precisam sair antes de parear os nibbles:
      >  onde estiver -> rel_call a partir dali
      *  onde estiver -> marca o operando rip-relative
      ^  onde estiver -> ponteiro absoluto
      ~  no fim       -> deref (pode repetir)
      +HEX / -HEX     -> deslocamento final, em HEXA (ja apareceu +B8)
    """
    body = body.strip()

    # Sufixos, em qualquer ordem e quantidade, ate sobrar so a assinatura.
    while True:
        stripped = re.sub(r"(~|[+\-][0-9A-Fa-f]{1,8})$", "", body)
        if stripped == body:
            break
        body = stripped

    # >, * e ^ tambem aparecem NO MEIO (marcam qual call seguir / qual operando
    # e rip-relative), entao nao da pra tratar como prefixo.
    for marker in (">", "*", "^"):
        body = body.replace(marker, "")

    if " " in body:
        tokens = [t for t in body.split() if t]
    else:
        # Scanner em vez de parear de 2 em 2: existe pattern com '?' SOLTO
        # valendo um byte inteiro (set_local_player_ready), e parear fixo
        # desalinha tudo dali pra frente.
        tokens, i = [], 0
        while i < len(body):
            if body[i] == "?":
                i += 2 if body[i:i + 2] == "??" else 1
                tokens.append("??")
            else:
                tokens.append(body[i:i + 2])
                i += 2

    parts = []
    for token in tokens:
        if token in ("??", "?"):
            parts.append(b".")
        else:
            parts.append(re.escape(bytes([int(token, 16)])))

    return b"".join(parts), len(parts)


# lea/mov rip-relative: 48 8D 05, 48 8B 0D, 48 8D 0D, 4C 8D 05...
RIP_LOAD = re.compile(r"(?:48|4C)(?:8D|8B)(?:05|0D|15|1D|25|2D|35|3D)"
                      r"([0-9A-Fa-f]{8})")


def is_fragile(body):
    """Pattern que crava os 4 bytes do deslocamento rip-relative.

    Esse deslocamento e a distancia ate um dado — muda a cada recompilacao do
    jogo, mesmo sem ninguem tocar na funcao. Deveria ser '????????'.
    """
    clean = re.sub(r"\s+", "", body)
    for marker in (">", "*", "^"):
        clean = clean.replace(marker, "")

    return bool(RIP_LOAD.search(clean))


def parse_patterns():
    """Extrai (nome, string_do_pattern) de cada ADDRESS_IMPL."""
    with open(PATTERNS_CPP, encoding="utf-8") as handle:
        text = handle.read()

    found = []
    for match in re.finditer(
            r"address_t&\s*(\w+)\s*=\s*ADDRESS_IMPL\((.*?)\);", text, re.S):
        name, args = match.group(1), match.group(2)

        if "address_type::pattern" not in args:
            continue     # offset/interface/convar: nada pra escanear

        strings = re.findall(r'"([^"]*\.dll:[^"]*)"', args)
        if strings:
            found.append((name, strings[-1]))

    return found


def main():
    entries = parse_patterns()
    if not entries:
        print("nenhum pattern encontrado em", PATTERNS_CPP)
        return 2

    cache = {}
    broken, ambiguous, missing_module, fragile = [], [], [], []

    for name, raw in entries:
        module, _, body = raw.partition(":")

        if module not in cache:
            path = find_module(module)
            cache[module] = executable_sections(path) if path else None

        sections = cache[module]
        if sections is None:
            missing_module.append((name, module))
            continue

        regex, length = to_regex(body)
        if length < 4:
            continue     # curto demais pra afirmar qualquer coisa

        if is_fragile(body):
            fragile.append((name, module))

        hits = sum(len(re.findall(regex, data, re.S)) for data, _ in sections)

        if hits == 0:
            broken.append((name, module, length))
        elif hits > 1:
            ambiguous.append((name, module, hits))

    total = len(entries)
    ok = total - len(broken) - len(ambiguous) - len(missing_module)

    print("patterns: {} | ok: {} | QUEBRADOS: {} | ambiguos: {} | sem modulo: {}"
          .format(total, ok, len(broken), len(ambiguous), len(missing_module)))

    if broken:
        print("\n=== QUEBRADOS (0 hits) — arrumar antes de injetar ===")
        for name, module, length in broken:
            print("  {:<44} {} ({} bytes)".format(name, module, length))

    if ambiguous:
        print("\n=== AMBIGUOS (varios hits) — resolve_pattern pega o 1o ===")
        for name, module, hits in ambiguous:
            print("  {:<44} {} ({} hits)".format(name, module, hits))

    if fragile:
        print("\n=== FRAGEIS — deslocamento rip-relative cravado, quebra no proximo update ===")
        for name, module in fragile:
            print("  {:<44} {}".format(name, module))

    if missing_module:
        print("\n=== modulo nao encontrado (CS2_DIR errado?) ===")
        for name, module in missing_module:
            print("  {:<44} {}".format(name, module))

    return 1 if broken else 0


if __name__ == "__main__":
    sys.exit(main())
