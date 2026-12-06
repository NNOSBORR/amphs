import sys, struct, pefile, bisect
pe = pefile.PE(sys.argv[1], fast_load=True)
data = pe.__data__
d = pe.OPTIONAL_HEADER.DATA_DIRECTORY[3]
secs = [(s.VirtualAddress, s.Misc_VirtualSize, s.PointerToRawData, s.SizeOfRawData) for s in pe.sections]
def rva2off(rva):
    for va,vs,ro,rs in secs:
        if va <= rva < va+max(vs,rs): return ro+(rva-va)
o = rva2off(d.VirtualAddress); n = d.Size//12
ents = [struct.unpack_from('<III', data, o+i*12) for i in range(n)]
starts = [e[0] for e in ents]
for a in sys.argv[2:]:
    a = int(a,16)
    i = bisect.bisect_right(starts, a)-1
    b,e,u = ents[i]
    # chained unwind info? print neighbours
    print(f'{a:#x}: pdata [{b:#x},{e:#x}) size {e-b:#x}  prev [{ents[i-1][0]:#x},{ents[i-1][1]:#x})  next [{ents[i+1][0]:#x},{ents[i+1][1]:#x})')
