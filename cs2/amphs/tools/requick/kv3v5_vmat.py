# Decodificador minimo de .vmat_c KV3 v5 (o S2V 20.0.6980 falha com "Unknown KVType 26").
# Uso: python -I kv3v5_vmat.py <arquivo.vmat_c>  (extrair antes com Source2Viewer-CLI --vpk_filepath ... -o dir, sem -d)
# Feito 2026-11-17 pra ler os *_snow_blend do de_cbble.
import sys,struct,lz4.block,re
def decode(path):
    d=open(path,'rb').read()
    for m in re.finditer(rb'\x053VK',d):
        s=m.start(); v=struct.unpack_from('<IHH'+'I'*4+'HH'+'I'*14,d,s+20)
        u1,c1,u2,c2=v[15],v[16],v[17],v[18]; nobj=v[7]; b2c=(v[19],v[20],v[21],v[22]); b1c=(v[3],v[13],v[4],v[5]); ntypes=v[6]
        for off in range(s+60,s+220):
            try: b1=lz4.block.decompress(d[off:off+c1],uncompressed_size=u1)
            except Exception: continue
            if len(b1)==u1: break
        b2=lz4.block.decompress(d[off+c1:off+c1+c2],uncompressed_size=u2)
        if b'm_materialName' not in b1: continue
        # buffer1: strings (bytes1 region), bytes4 (string count), bytes8 doubles
        nstr_off=(b1c[0]+3)&~3
        nstr=struct.unpack_from('<I',b1,nstr_off)[0]
        strs=b1[:b1c[0]].split(b'\0')[:nstr]; strs=[x.decode('latin1') for x in strs]
        d1off=(nstr_off+4*b1c[2]+7)&~7
        dbl1=[struct.unpack_from('<d',b1,d1off+8*i)[0] for i in range(b1c[3])]
        # buffer2
        o=0; objc=list(struct.unpack_from('<%dI'%nobj,b2,0)); o=4*nobj
        by1=b2[o:o+b2c[0]]; o+=b2c[0]; o=(o+3)&~3
        u4=list(struct.unpack_from('<%di'%b2c[2],b2,o)); o+=4*b2c[2]; o=(o+7)&~7
        dbl2=[struct.unpack_from('<d',b2,o+8*i)[0] for i in range(b2c[3])]; o+=8*b2c[3]
        types=b2[o:o+ntypes]
        st={'t':0,'u4':0,'d1':0,'d2':0,'b1':0,'obj':0}
        def T():
            t=types[st['t']]; st['t']+=1
            if t&0x80: st['t']+=1; t&=0x7f
            return t
        def U4(): x=u4[st['u4']]; st['u4']+=1; return x
        def val(t,arr_ctx=None):
            if t==9:
                n=objc[st['obj']]; st['obj']+=1; r={}
                for _ in range(n):
                    k=strs[U4()]; r[k]=val(T())
                return r
            if t==6: i=U4(); return None if i<0 else strs[i]
            if t in (15,): return 0
            if t==16: return 1
            if t==17: return 0.0
            if t==18: return 1.0
            if t==13: return True
            if t==14: return False
            if t==11: return U4()
            if t==5: x=dbl2[st['d2']]; st['d2']+=1; return x
            if t==24:
                n=by1[st['b1']]; st['b1']+=1; et=T(); return [val(et) for _ in range(n)]
            if t==25:
                n=by1[st['b1']]; st['b1']+=1; et=T()
                if et==5:
                    r=dbl1[st['d1']:st['d1']+n]; st['d1']+=n; return r
                return [val(et) for _ in range(n)]
            if t==8:
                n=U4(); return [val(T()) for _ in range(n)]
            return '<t%d>'%t
        return val(T())
r=decode(sys.argv[1])
print(r.get('m_materialName'), r.get('m_shaderName'))
for sec in ('m_intParams','m_floatParams','m_vectorParams','m_textureParams'):
    for p in r.get(sec,[]):
        vals=[x for k,x in p.items() if k!='m_name']
        print(' ',p.get('m_name'),'=',vals[0] if vals else None)
