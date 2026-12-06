# Uso: python -I compare_schema.py <client_antigo> <client_novo>  (cobertura parcial: so campos com lea "m_x" + mov dword imm)
# Schema do CS2 e registrado por codigo: lea reg,"m_campo" seguido de mov dword [..],offset. Diff velho x novo por (classe aproximada, campo).
import sys,re,struct,pefile,collections
from capstone import Cs,CS_ARCH_X86,CS_MODE_64
from capstone.x86 import X86_OP_IMM,X86_OP_MEM
md=Cs(CS_ARCH_X86,CS_MODE_64); md.detail=True
def scan(p):
    pe=pefile.PE(p,fast_load=True); m=pe.get_memory_mapped_image()
    out=[]
    for s in pe.sections:
        if not s.Characteristics&0x20000000: continue
        va=s.VirtualAddress; t=bytes(m[va:va+s.Misc_VirtualSize])
        for h in re.finditer(rb'[\x48\x4c]\x8d[\x05\x0d\x15\x1d\x25\x2d\x35\x3d]',t,re.S):
            a=va+h.start(); d=struct.unpack_from('<i',m,a+3)[0]; tgt=a+7+d
            if not(0<tgt<len(m)-2) or m[tgt:tgt+2]!=b'm_': continue
            e=m.find(b'\0',tgt,tgt+80); name=bytes(m[tgt:e]).decode('latin1')
            off=None
            for i,ins in enumerate(md.disasm(bytes(m[a+7:a+7+60]),a+7)):
                if i>6: break
                if ins.mnemonic=='mov' and len(ins.operands)==2 and ins.operands[0].type==X86_OP_MEM and ins.operands[1].type==X86_OP_IMM and ins.operands[0].size==4:
                    v=ins.operands[1].imm
                    if 0<=v<0x40000: off=v; break
                if ins.mnemonic=='lea' and 'rip' in ins.op_str: break
            if off is not None: out.append((a,name,off))
    out.sort()
    return out
O,N=scan(sys.argv[1]),scan(sys.argv[2])
print(len(O),len(N))
# alinhar sequencias de nomes
import difflib
on=[x[1] for x in O]; nn=[x[1] for x in N]
sm=difflib.SequenceMatcher(None,on,nn,autojunk=False)
moved=[]
for tag,i1,i2,j1,j2 in sm.get_opcodes():
    if tag=='equal':
        for k in range(i2-i1):
            a,b=O[i1+k],N[j1+k]
            if a[2]!=b[2]: moved.append((a[1],a[2],b[2],i1+k))
    else:
        print(tag,on[i1:i2][:8],nn[j1:j2][:8])
print('moved',len(moved))
for name,x,y,idx in moved:
    ctx=','.join(on[max(0,idx-2):idx])
    print(f"  {name} {x:#x}->{y:#x}   (apos {ctx})")
