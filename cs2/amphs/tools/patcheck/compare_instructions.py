# Uso: python -I compare_instructions.py <pasta_dlls_antigas> <pasta_dlls_novas> [nomes...]
# Diff de instrucoes (capstone) old x new em cada match de patterns.cpp; mascara enderecos rip/call.
import sys,os,re,struct
sys.path.insert(0,r"C:\Users\mahir\source\repos\ImGuiMenu-s\amphs.club\cs2\amphs\tools\patcheck")
import check_patterns as cp, pefile
from capstone import Cs,CS_ARCH_X86,CS_MODE_64
OLD,NEW=(sys.argv[1],sys.argv[2]) if len(sys.argv)>2 else ('',''); only=sys.argv[3:]
md=Cs(CS_ARCH_X86,CS_MODE_64)
cache={}
def img(p):
    if p not in cache:
        pe=pefile.PE(p,fast_load=True); cache[p]=(pe.get_memory_mapped_image(),[(s.VirtualAddress,s.Misc_VirtualSize) for s in pe.sections if s.Characteristics&0x20000000])
    return cache[p]
def resolve(p,body):
    m,secs=img(p); rx,_=cp.to_regex(body); hits=[]
    for va,sz in secs:
        for h in re.finditer(rx,m[va:va+sz],re.S): hits.append(va+h.start())
    if len(hits)!=1: return None,len(hits)
    a=hits[0]; b=body.strip()
    suf=0
    while True:
        mm=re.search(r"(~|[+\-][0-9A-Fa-f]{1,8})$",b)
        if not mm: break
        t=mm.group(1)
        if t!='~': suf+= int(t,16) if t[0]=='+' else -int(t[1:],16)
        b=b[:mm.start()]
    clean=b.replace(' ','')
    if '>' in clean:
        pre=clean.split('>')[0].replace('*','').replace('^','')
        n=0;i=0
        while i<len(pre):
            i+= 2 if (pre[i]!='?' or pre[i:i+2]=='??') else 1; n+=1
        c=a+n; rel=struct.unpack_from('<i',m,c+1)[0]; a=c+5+rel
    return a+suf,1
def norm(ins):
    s=f"{ins.mnemonic} {ins.op_str}"
    s=re.sub(r"rip \+ 0x[0-9a-f]+","rip+X",s)
    if ins.mnemonic in('call','jmp') or ins.mnemonic.startswith('j'): s=ins.mnemonic+' T'
    s=re.sub(r"0x[0-9a-f]{5,}","ADDR",s)
    return s
def dis(p,a,n=24):
    m,_=img(p); return [norm(i) for i in md.disasm(bytes(m[a:a+200]),a)][:n]
if __name__=="__main__":
    for name,raw in cp.parse_patterns():
        if only and name not in only: continue
        mod,_,body=raw.partition(':')
        op=os.path.join(OLD,mod); np_=os.path.join(NEW,mod)
        if not(os.path.exists(op) and os.path.exists(np_)): continue
        ao,_=resolve(op,body); an,_=resolve(np_,body)
        if ao is None or an is None: continue
        o=dis(op,ao); n=dis(np_,an)
        diffs=[(i,x,y) for i,(x,y) in enumerate(zip(o,n)) if x!=y]
        if diffs:
            print(f"## {name} {mod} old {ao:#x} new {an:#x}  ({len(diffs)} diffs)")
            for i,x,y in diffs[:6]: print(f"   [{i}] {x:45s} | {y}")
