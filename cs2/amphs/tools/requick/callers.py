import sys, struct, pefile, bisect
pe = pefile.PE(sys.argv[1], fast_load=True)
data = pe.__data__
t = [s for s in pe.sections if s.Name.startswith(b'.text')][0]
tva, tro, trs = t.VirtualAddress, t.PointerToRawData, t.SizeOfRawData
td = bytes(data[tro:tro+trs])
secs = [(s.VirtualAddress, s.Misc_VirtualSize, s.PointerToRawData, s.SizeOfRawData) for s in pe.sections]
def rva2off(rva):
    for va,vs,ro,rs in secs:
        if va <= rva < va+max(vs,rs): return ro+(rva-va)
d = pe.OPTIONAL_HEADER.DATA_DIRECTORY[3]
o = rva2off(d.VirtualAddress); n = d.Size//12
ents = [struct.unpack_from('<III', data, o+i*12) for i in range(n)]
starts = [e[0] for e in ents]
def fn(a):
    i = bisect.bisect_right(starts, a)-1
    return ents[i][0]
for a in sys.argv[2:]:
    tgt = int(a,16)
    res = []
    for op in (b'\xe8', b'\xe9'):
        i = 0
        while True:
            i = td.find(op, i)
            if i < 0 or i+5 > len(td): break
            disp = struct.unpack_from('<i', td, i+1)[0]
            if tva + i + 5 + disp == tgt: res.append((tva+i, op[0]))
            i += 1
    print(f'{tgt:#x}:', ', '.join(f'{p:#x}({"call" if o==0xe8 else "jmp"}) in fn {fn(p):#x}' for p,o in sorted(res)))
    # also data refs (vtable / pointer): search absolute VA
    va = pe.OPTIONAL_HEADER.ImageBase + tgt
    pat = struct.pack('<Q', va); i = 0; dr = []
    while True:
        i = data.find(pat, i)
        if i < 0: break
        dr.append(i); i += 1
    if dr: print('   abs refs at file offs', [hex(x) for x in dr[:8]])
