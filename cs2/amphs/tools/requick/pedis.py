import sys, struct, pefile, capstone
path = sys.argv[1]
pe = pefile.PE(path, fast_load=True)
data = pe.__data__
secs = [(s.Name.rstrip(b'\0').decode(), s.VirtualAddress, s.Misc_VirtualSize, s.PointerToRawData, s.SizeOfRawData) for s in pe.sections]
def rva2off(rva):
    for n,va,vs,ro,rs in secs:
        if va <= rva < va+max(vs,rs): return ro+(rva-va)
def cstr(rva, mx=140):
    o = rva2off(rva)
    if o is None: return None
    e = data.find(b'\0', o, o+mx)
    if e < 0 or e == o: return None
    s = bytes(data[o:e])
    if all(32 <= c < 127 for c in s) and len(s) >= 3: return s.decode()
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64); md.detail = True
def dis(start, size):
    o = rva2off(start)
    for ins in md.disasm(bytes(data[o:o+size]), start):
        note = ''
        for op in ins.operands:
            if op.type == capstone.x86.X86_OP_MEM and op.mem.base == capstone.x86.X86_REG_RIP:
                t = ins.address + ins.size + op.mem.disp
                s = cstr(t)
                note = f'  ; -> {t:#x}' + (f' "{s}"' if s else '')
                o2 = rva2off(t)
                if not s and o2 is not None and o2+8 <= len(data):
                    q = struct.unpack_from('<Q', data, o2)[0]; f = struct.unpack_from('<f', data, o2)[0]
                    note += f' [q={q:#x} f={f:.4g}]'
        print(f'{ins.address:#9x}  {ins.mnemonic} {ins.op_str}{note}')
for a in sys.argv[2:]:
    s, n = a.split(':')
    print(f'---- {s} +{n}')
    dis(int(s,16), int(n,16))
