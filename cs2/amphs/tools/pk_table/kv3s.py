import lz4.block,struct,re,sys
def blocks(d):
    fsz,hv,ver,boff,bcnt=struct.unpack_from("<IHHII",d,0)
    out={}
    p=8+boff
    for i in range(bcnt):
        tag=d[p:p+4].decode(); off,sz=struct.unpack_from("<II",d,p+4)
        out[tag]=d[p+4+off:p+4+off+sz]; p+=12
    return out
def kv3_bufs(b):
    if b[:4]==b"\x043VK":
        h=struct.unpack_from("<I16sIHHIIIIHHIIIIII",b,0)
        comp=h[2]; u=h[11]; cs=h[12]
        c=0x48
        if comp==1: raw=lz4.block.decompress(b[c:c+cs],uncompressed_size=u)
        elif comp==0: raw=b[c:c+u]
        else:
            import zstandard; raw=zstandard.ZstdDecompressor().decompress(b[c:c+cs],max_output_size=u+100000)
        return h,raw,b""
    assert b[:4]==b"\x053VK",b[:4]
    h=struct.unpack_from("<I16sIHHIIIIHHIIIIIIIIIIIIIIIIII",b,0)
    comp=h[2]
    u1,c1,u2,c2=h[17],h[18],h[19],h[20]
    c=0x78
    if comp==1:
        b1=lz4.block.decompress(b[c:c+c1],uncompressed_size=u1)
        b2=lz4.block.decompress(b[c+c1:c+c1+c2],uncompressed_size=u2,dict=b1)
    elif comp==0:
        b1=b[c:c+u1]; b2=b[c+u1:c+u1+u2]
    else:
        import zstandard
        raw=zstandard.ZstdDecompressor().decompress(b[c:c+c1+c2] ,max_output_size=u1+u2+1000000)
        b1=raw[:u1]; b2=raw[u1:]
    return h,b1,b2
def strs(data):
    bl=blocks(data)
    h,b1,b2=kv3_bufs(bl["DATA"])
    return [s.decode() for s in re.findall(rb"[\x20-\x7e]{2,}",b1+b"\0"+b2)]
if __name__=="__main__":
    for f in sys.argv[1:]:
        print("==",f); print(strs(open(f,"rb").read()))
