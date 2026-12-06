# Uso: python -I compare_function_bodies.py <pasta_dlls_antigas> <pasta_dlls_novas> [nomes...]
# Corpo INTEIRO (ate 600 instrucoes / 1o ret depois de 8) de cada funcao resolvida por patterns.cpp,
# old x new, enderecos mascarados. Pega struct do jogo que mudou de layout DENTRO de uma funcao cujo
# comeco nao mudou (o compare_instructions so olha 24 instrucoes no match). Lista deslocamentos
# [reg+disp] que sumiram/apareceram = campo que andou.
import sys, os, re, difflib
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import compare_instructions as ci  # noqa: E402  (reaproveita resolve/img/md; o modulo roda o diff dele no import)
OLD, NEW = sys.argv[1], sys.argv[2]
only = sys.argv[3:]


def body(path, addr, limit=600):
    m, _ = ci.img(path)
    out = []
    for ins in ci.md.disasm(bytes(m[addr:addr + limit * 8]), addr):
        out.append(ins)
        if ins.mnemonic == 'int3' and len(out) > 8:
            break
        if len(out) >= limit:
            break
    return out


def disps(instrs):
    return {int(d, 16) for i in instrs for d in re.findall(r"\[r(?!ip)[a-z0-9]+ \+ (0x[0-9a-f]+)\]", i.op_str) if 0x40 <= int(d, 16) < 0x10000}


for name, raw in ci.cp.parse_patterns():
    if only and name not in only:
        continue
    mod, _, b = raw.partition(':')
    op, np_ = os.path.join(OLD, mod), os.path.join(NEW, mod)
    if not (os.path.exists(op) and os.path.exists(np_)):
        continue
    ao, _ = ci.resolve(op, b)
    an, _ = ci.resolve(np_, b)
    if ao is None or an is None:
        continue
    o, n = body(op, ao), body(np_, an)
    no, nn = [ci.norm(i) for i in o], [ci.norm(i) for i in n]
    if no == nn:
        continue
    ratio = difflib.SequenceMatcher(None, no, nn, autojunk=False).ratio()
    do, dn = disps(o), disps(n)
    gone, new = sorted(do - dn), sorted(dn - do)
    if ratio > 0.97 and not gone and not new:
        continue
    print(f"## {name} {mod} old {ao:#x} new {an:#x} ratio {ratio:.2f} instrs {len(o)}/{len(n)}")
    if gone or new:
        print(f"   disp so no velho: {[hex(x) for x in gone][:12]}  so no novo: {[hex(x) for x in new][:12]}")
