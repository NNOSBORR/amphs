import sys, struct, pefile, capstone
path = sys.argv[1]
pe = pefile.PE(path, fast_load=True)
data = pe.__data__
base = pe.OPTIONAL_HEADER.ImageBase
secs = [(s.Name.rstrip(b'\0').decode(), s.VirtualAddress, s.Misc_VirtualSize, s.PointerToRawData, s.SizeOfRawData) for s in pe.sections]
def rva2off(rva):
    for n,va,vs,ro,rs in secs:
        if va <= rva < va+max(vs,rs): return ro+(rva-va)
def off2rva(off):
    for n,va,vs,ro,rs in secs:
        if ro <= off < ro+rs: return va+(off-ro)
text = [s for s in secs if s[0]=='.text'][0]
tva, tvs, tro, trs = text[1], text[2], text[3], text[4]
tdata = bytes(data[tro:tro+trs])
names = [a.encode() for a in sys.argv[2:]]
targets = {}
for nm in names:
    i = 0
    while True:
        i = data.find(nm+b'\0', i)
        if i < 0: break
        # must be start of string
        if data[i-1:i] == b'\0':
            targets[off2rva(i)] = nm.decode()
        i += 1
print('strings:', {hex(k):v for k,v in targets.items()})
# scan lea/mov rip-relative: 48/4C 8D xx disp32 with modrm&0xC7==5
import re
hits = {}
for m in re.finditer(rb'[\x48\x4c]\x8d[\x05\x0d\x15\x1d\x25\x2d\x35\x3d]', tdata):
    o = m.start()
    disp = struct.unpack_from('<i', tdata, o+3)[0]
    rva = tva + o + 7 + disp
    if rva in targets:
        hits.setdefault(targets[rva], []).append(tva+o)
for k,v in hits.items():
    print(k, [hex(x) for x in v])
