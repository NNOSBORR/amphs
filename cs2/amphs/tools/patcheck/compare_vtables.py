# Compara contagem de slots de vtable (via RTTI) entre duas versoes da mesma DLL. Ignore protobuf (Msg/Message): o contador transborda pra vtable vizinha.
# Uso: python compare_vtables.py <dll_antiga> <dll_nova>
import pefile,struct,re,difflib,sys
def L(p):
    pe=pefile.PE(p,fast_load=True); img=pe.get_memory_mapped_image(); base=pe.OPTIONAL_HEADER.ImageBase
    secs={s.Name.rstrip(b'\0').decode():(s.VirtualAddress,s.VirtualAddress+s.Misc_VirtualSize) for s in pe.sections}
    return img,base,secs
def vtables(img,base,secs):
    rd=secs['.rdata']; out={}
    # all COLs: sig1 ... self_rva
    for m in re.finditer(rb'\.\?AV([A-Za-z0-9_@]+)@@\0',img):
        name=m.group(1).decode(); t=m.start()-16
        for mm in re.finditer(re.escape(struct.pack('<I',t)),img[rd[0]:rd[1]]):
            col=rd[0]+mm.start()-12
            if col%4: continue
            s,off,cd,td,cdr,self_=struct.unpack_from('<6I',img,col)
            if s==1 and self_==col:
                ref=img.find(struct.pack('<Q',base+col),rd[0],rd[1])
                while ref>=0 and ref%8: ref=img.find(struct.pack('<Q',base+col),ref+1,rd[1])
                if ref>=0: out[(name,off)]=ref+8
    return out
def count(img,base,secs,vt):
    tx=secs['.text']; n=0; fns=[]
    while True:
        q=struct.unpack_from('<Q',img,vt+n*8)[0]-base
        if not(tx[0]<=q<tx[1]): break
        fns.append(q); n+=1
    return fns
o=L(sys.argv[1]); n=L(sys.argv[2])
vo=vtables(*o); vn=vtables(*n)
print(len(vo),len(vn))
want=sys.argv[3:] if len(sys.argv)>3 else None
for k in sorted(set(vo)&set(vn)):
    fo=count(*o,vo[k]); fn=count(*n,vn[k])
    if len(fo)!=len(fn): print("SLOTS",k,len(fo),'->',len(fn))
