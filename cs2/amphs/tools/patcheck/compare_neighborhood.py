# Compara a vizinhanca de cada match de patterns.cpp entre o build antigo (snapshot) e o instalado.
# Ratio < 0.8 = pattern que "ainda bate" mas pode ter caido em outra funcao. Uso: python compare_neighborhood.py <pasta_dlls_antigas>
import sys, re, struct, os, difflib
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_patterns as cp
OLD=sys.argv[1] if len(sys.argv)>1 else r"D:\AMPHS BKUP\cs2-dlls-2026-10-03"  # pasta com as DLLs do build anterior
NEW=[r"F:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive\game\csgo\bin\win64", r"F:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive\game\bin\win64"]
def load(p):
    b=open(p,'rb').read(); pe=struct.unpack_from('<I',b,0x3c)[0]
    n=struct.unpack_from('<H',b,pe+6)[0]; osz=struct.unpack_from('<H',b,pe+20)[0]; t=pe+24+osz
    secs=[]
    for i in range(n):
        e=t+i*40; va,=struct.unpack_from('<I',b,e+12); rs,rp=struct.unpack_from('<II',b,e+16); fl,=struct.unpack_from('<I',b,e+36)
        secs.append((va,rp,rs,fl))
    return b,secs
def find(path,body):
    b,secs=load(path); rx,_=cp.to_regex(body)
    hits=[]
    for va,rp,rs,fl in secs:
        if fl&0x20000000:
            for m in re.finditer(rx,b[rp:rp+rs],re.S): hits.append(rp+m.start())
    return b,secs,hits
def follow(b,secs,off,body):
    # '>' position: count bytes before '>'
    clean=re.sub(r"(~|[+\-][0-9A-Fa-f]{1,8})+$","",body.strip()).replace(' ','')
    if '>' not in clean: return off
    pre=clean.split('>')[0].replace('*','').replace('^','')
    n=0;i=0
    while i<len(pre):
        if pre[i]=='?': i+=2 if pre[i:i+2]=='??' else 1
        else: i+=2
        n+=1
    c=off+n
    rel,=struct.unpack_from('<i',b,c+1)
    return c+5+rel  # file offset assumption: same section delta (text raw==va typical)
def norm(x):  # mask rel32 after E8/E9 and rip disp crudely
    x=bytearray(x)
    for i in range(len(x)-5):
        if x[i] in (0xE8,0xE9): x[i+1:i+5]=b'\0'*4
    return bytes(x)
mods={}
for name,raw in cp.parse_patterns():
    mod,_,body=raw.partition(':')
    op=os.path.join(OLD,mod); np_=next((os.path.join(d,mod) for d in NEW if os.path.exists(os.path.join(d,mod))),None)
    if not os.path.exists(op) or not np_: continue
    try:
        ob,os_,oh=find(op,body); nb,ns,nh=find(np_,body)
    except Exception as e: print(name,'ERR',e); continue
    if len(oh)!=1 or len(nh)!=1: continue
    oo=follow(ob,os_,oh[0],body); no=follow(nb,ns,nh[0],body)
    a=norm(ob[oo-16:oo+96]); c=norm(nb[no-16:no+96])
    r=difflib.SequenceMatcher(None,a,c).ratio()
    if r<0.8: print(f"{r:.2f} {name} {mod} old@{oo:#x} new@{no:#x}")
print("done")
