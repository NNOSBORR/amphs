import struct, kv3s, zstandard, lz4.block
class S:
    def __init__(s, data, off, fmt, n):
        sz=struct.calcsize(fmt)
        s.v = list(struct.unpack_from("<%d%s" % (n, fmt), data, off)) if n else []
        s.i = 0
    def next(s):
        x = s.v[s.i]; s.i += 1; return x
def al(x, a): return (x + a - 1) // a * a
def bufs(b):
    h=struct.unpack_from("<I16sIHHIIIIHHIIIIIIIIIIIIIIIIII",b,0)
    comp=h[2]; u1,c1,u2,c2=h[17],h[18],h[19],h[20]; c=0x78
    if comp==1:
        b1=lz4.block.decompress(b[c:c+c1],uncompressed_size=u1)
        b2=lz4.block.decompress(b[c+c1:c+c1+c2],uncompressed_size=u2,dict=b1)
        rest=b[c+c1+c2:]
    elif comp==0:
        b1=b[c:c+u1]; b2=b[c+u1:c+u1+u2]; rest=b[c+u1+u2:]
    else:
        z=zstandard.ZstdDecompressor()
        b1=z.decompress(b[c:c+c1],max_output_size=u1); b2=z.decompress(b[c+c1:c+c1+c2],max_output_size=u2); rest=b[c+c1+c2:]
    return h,b1,b2,rest
def decode(b):
    h,b1,b2,rest=bufs(b)
    nbytes1,nints1,ndbl1=h[5],h[6],h[7]; ntypes=h[8]; nobj=h[9]
    nblocks,blocktotal=h[13],h[14]
    nbytes2,nshort2,nints2,ndbl2=h[21],h[22],h[23],h[24]
    # buffer1: strings in bytes, then ints, then doubles
    ints1=S(b1,al(nbytes1,4),"i",nints1)
    nstr=ints1.next()
    strings=[x.decode("utf8","replace") for x in b1[:nbytes1].split(b"\0")[:nstr]]
    dbl1=S(b1,al(al(nbytes1,4)+4*nints1,8),"d",ndbl1)
    o=0
    counts=S(b2,o,"i",nobj); o+=nobj*4
    bys=S(b2,o,"B",nbytes2); o+=nbytes2
    o=al(o,2); shorts=S(b2,o,"h",nshort2); o+=nshort2*2
    o=al(o,4); ints=S(b2,o,"i",nints2); o+=nints2*4
    o=al(o,8) if ndbl2 else o; dbl=S(b2,o,"d",ndbl2); o+=ndbl2*8
    types=b2[o:o+ntypes]; o+=ntypes
    bsizes=S(b2,o,"I",nblocks); o+=nblocks*4
    blobdata=b""
    if nblocks:
        try: blobdata=zstandard.ZstdDecompressor().decompress(rest,max_output_size=blocktotal)
        except Exception: blobdata=rest
    bpos=[0]
    ti=[0]
    def rtype():
        t=types[ti[0]]; ti[0]+=1
        if t&0x80: t&=0x7f; ti[0]+=1
        return t
    def val(t, aux=False):
        I = ints1 if aux else ints
        D = dbl1 if aux else dbl
        if t==1: return None
        if t==2: return bool(bys.next())
        if t in(3,4,5): 
            x=D.next()
            if t==3: return struct.unpack("<q",struct.pack("<d",x))[0]
            if t==4: return struct.unpack("<Q",struct.pack("<d",x))[0]
            return x
        if t==6:
            k=I.next(); return strings[k] if k>=0 else ""
        if t==7:
            n=bsizes.next(); p=bpos[0]; bpos[0]+=n; return ("blob",p,n)
        if t==8:
            n=ints.next(); return [val(rtype()) for _ in range(n)]
        if t==9:
            n=counts.next(); r={}
            for _ in range(n):
                k=strings[ints.next()]; r[k]=val(rtype())
            return r
        if t==10:
            n=ints.next(); st=rtype(); return [val(st) for _ in range(n)]
        if t==11: return I.next()
        if t==12: return I.next()&0xffffffff
        if t==13: return True
        if t==14: return False
        if t==15: return 0
        if t==16: return 1
        if t==17: return 0.0
        if t==18: return 1.0
        if t==19: return struct.unpack("<f",struct.pack("<i",I.next()))[0]
        if t in(20,21): return shorts.next()
        if t==23: return bys.next()
        if t==24:
            n=bys.next(); st=rtype(); return [val(st) for _ in range(n)]
        if t==25:
            n=bys.next(); st=rtype(); return [val(st,True) for _ in range(n)]
        raise Exception("type %d at %d"%(t,ti[0]))
    r=val(rtype())
    return r,blobdata,dict(types=(ti[0],len(types)),ints=(ints.i,len(ints.v)),ints1=(ints1.i,len(ints1.v)),dbl=(dbl.i,len(dbl.v)),dbl1=(dbl1.i,len(dbl1.v)),blocks=(bsizes.i,len(bsizes.v)),trail=b2[o:o+4].hex())

def decode4(b):
    h=struct.unpack_from("<I16sIHHIIIIHHIIIIII",b,0)
    comp=h[2]; nbytes,nints,ndbl=h[5],h[6],h[7]; u=h[11]; cs=h[12]; nblocks=h[13]; nshort=h[15]
    c=0x48
    if comp==1: raw=lz4.block.decompress(b[c:c+cs],uncompressed_size=u)
    elif comp==0: raw=b[c:c+u]
    else: raw=zstandard.ZstdDecompressor().decompress(b[c:c+cs],max_output_size=u)
    o=0
    bys=S(raw,o,"B",nbytes); o+=nbytes
    o=al(o,2); shorts=S(raw,o,"h",nshort); o+=nshort*2
    o=al(o,4); ints=S(raw,o,"i",nints); o+=nints*4
    o=al(o,8) if ndbl else o; dbl=S(raw,o,"d",ndbl); o+=ndbl*8
    nstr=ints.next()
    strings=[]
    for _ in range(nstr):
        e=raw.index(b"\0",o); strings.append(raw[o:e].decode("utf8","replace")); o=e+1
    types=raw[o:]
    ti=[0]
    def rtype():
        t=types[ti[0]]; ti[0]+=1
        if t&0x80: t&=0x7f; ti[0]+=1
        return t
    def val(t):
        if t==1: return None
        if t==2: return bool(bys.next())
        if t in(3,4,5):
            x=dbl.next()
            if t==3: return struct.unpack("<q",struct.pack("<d",x))[0]
            if t==4: return struct.unpack("<Q",struct.pack("<d",x))[0]
            return x
        if t==6:
            k=ints.next(); return strings[k] if k>=0 else ""
        if t==8:
            n=ints.next(); return [val(rtype()) for _ in range(n)]
        if t==9:
            n=ints.next(); r={}
            for _ in range(n):
                k=strings[ints.next()]; r[k]=val(rtype())
            return r
        if t==10:
            n=ints.next(); st=rtype(); return [val(st) for _ in range(n)]
        if t==11: return ints.next()
        if t==12: return ints.next()&0xffffffff
        if t==13: return True
        if t==14: return False
        if t==15: return 0
        if t==16: return 1
        if t==17: return 0.0
        if t==18: return 1.0
        if t==19: return struct.unpack("<f",struct.pack("<i",ints.next()))[0]
        if t in(20,21): return shorts.next()
        if t==23: return bys.next()
        if t==24:
            n=bys.next(); st=rtype(); return [val(st) for _ in range(n)]
        raise Exception("type %d at %d"%(t,ti[0]))
    r=val(rtype())
    return r,b"",dict(types=(ti[0],len(types)),ints=(ints.i,len(ints.v)))
_decode5=decode
def decode(b):
    if b[:4]==b"\x043VK": return decode4(b)
    return _decode5(b)
