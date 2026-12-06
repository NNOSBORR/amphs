# Uso: python -I compare_field_profiles.py <client_antigo> <client_novo> <Classe RTTI> <n_slots>
# Perfil de deslocamentos [reg+disp] por vfunc do vtable RTTI, velho x novo. Uso: vtprof.py old new ClassName nslots
import sys,re,struct,pefile,collections
from capstone import Cs,CS_ARCH_X86,CS_MODE_64
from capstone.x86 import X86_OP_MEM,X86_REG_RIP,X86_REG_RSP,X86_REG_RBP
md=Cs(CS_ARCH_X86,CS_MODE_64); md.detail=True
def load(p):
    pe=pefile.PE(p,fast_load=True); return pe.get_memory_mapped_image(),pe.OPTIONAL_HEADER.ImageBase
def vtable(m,base,cls):
    name=('.?AV'+cls+'@@').encode()
    i=m.find(name); td=i-16
    for col in range(0,len(m)-24,4):
        pass
    # COL: sig(4)=1, off, cdoff, td rva
    pat=struct.pack('<I',td)
    res=[]
    for h in re.finditer(re.escape(pat),m):
        c=h.start()-12
        if c<0: continue
        sig,off=struct.unpack_from('<II',m,c)
        if sig==1 and off==0:
            colva=c+base
            for v in re.finditer(re.escape(struct.pack('<Q',colva)),m): res.append(v.start()+8)
    return res
def prof(m,base,fn,size):
    d=collections.Counter()
    for ins in md.disasm(bytes(m[fn:fn+size]),fn):
        for op in ins.operands:
            if op.type==X86_OP_MEM and op.mem.base not in (0,X86_REG_RIP,X86_REG_RSP,X86_REG_RBP) and op.mem.disp>=0x100:
                d[op.mem.disp]+=1
        if ins.mnemonic in('ret','int3'): break
    return d
O,N,cls,ns=sys.argv[1],sys.argv[2],sys.argv[3],int(sys.argv[4])
(mo,bo),(mn,bn)=load(O),load(N)
vo=vtable(mo,bo,cls); vn=vtable(mn,bn,cls); print('vt',[hex(x) for x in vo],[hex(x) for x in vn])
vo,vn=vo[0],vn[0]
for s in range(ns):
    fo=struct.unpack_from('<Q',mo,vo+8*s)[0]-bo; fn=struct.unpack_from('<Q',mn,vn+8*s)[0]-bn
    if not(0<fo<len(mo)) or not(0<fn<len(mn)): break
    a=prof(mo,bo,fo,0x3000); b=prof(mn,bn,fn,0x3000)
    if sorted(a)!=sorted(b):
        print(f"slot {s} {fo:#x}->{fn:#x}: old-only {sorted(hex(x) for x in set(a)-set(b))[:12]} new-only {sorted(hex(x) for x in set(b)-set(a))[:12]}")
