import sys, struct, pefile, array
path = sys.argv[1]; lo = int(sys.argv[2],16); hi = int(sys.argv[3],16)
pe = pefile.PE(path, fast_load=True)
data = pe.__data__
t = [s for s in pe.sections if s.Name.startswith(b'.text')][0]
tva, tro, trs = t.VirtualAddress, t.PointerToRawData, t.SizeOfRawData
td = bytes(data[tro:tro+trs])
try:
    import numpy as np
    res = []
    for sh in range(4):
        n = (len(td)-sh)//4
        a = np.frombuffer(td, dtype='<i4', count=n, offset=sh).astype(np.int64)
        idx = np.arange(n, dtype=np.int64)*4 + sh + tva
        # next ip could be +4 (no imm), +5 (imm8), +8 (imm32)
        for extra in (4,5,8):
            tg = idx + extra + a
            m = np.nonzero((tg >= lo) & (tg < hi))[0]
            for k in m: res.append((int(idx[k]), int(tg[k]), extra))
except ImportError:
    res = []
    for sh in range(4):
        n = (len(td)-sh)//4
        a = array.array('i'); a.frombytes(td[sh:sh+n*4])
        base = tva + sh
        for k, d in enumerate(a):
            p = base + k*4
            tg = p + 4 + d
            if lo <= tg < hi: res.append((p, tg, 4))
            elif lo <= tg+1 < hi: res.append((p, tg+1, 5))
            elif lo <= tg+4 < hi: res.append((p, tg+4, 8))
res.sort()
for p, tg, ex in res:
    print(f'disp@{p:#x} -> {tg:#x} (ip+{ex})')
