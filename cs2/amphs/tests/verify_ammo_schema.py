"""Verify field ownership and the native magazine-capacity read, offline."""
from pathlib import Path
import re,struct,pefile
path=Path(r'F:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive\game\csgo\bin\win64\client.dll')
data=path.read_bytes();pe=pefile.PE(data=data,fast_load=True);base=pe.OPTIONAL_HEADER.ImageBase
image=pe.get_memory_mapped_image()
def q(at):return struct.unpack_from('<Q',image,at)[0]
def field(cls,name):
    string=image.index(cls.encode()+b'\0');needle=struct.pack('<Q',base+string);candidates=[]
    for match in re.finditer(re.escape(needle),image):
        at=match.start();count=struct.unpack_from('<H',image,at+28)[0];table=q(at+40)-base
        if not 0<count<4096 or not 0<table<len(image)-count*32:continue
        for index in range(count):
            entry=table+index*32;label=q(entry)-base
            if 0<label<len(image) and image[label:label+len(name)+1]==name.encode()+b'\0':
                candidates.append(struct.unpack_from('<I',image,entry+16)[0])
    assert len(candidates)==1,(cls,name,candidates)
    return candidates[0]
clip=field('C_BasePlayerWeapon','m_iClip1')
capacity=field('CBasePlayerWeaponVData','m_iMaxClip1')
subclass=field('C_BaseEntity','m_nSubclassID')
# Native getter selects weapon VData at subclass+8 then reads its max clip.
pattern=b'\x48\x8b\x87'+struct.pack('<I',subclass+8)+b'\x48\x85\xc0\x48\x0f\x45\xd8\x8b\x83'+struct.pack('<I',capacity)
assert image.find(pattern)>=0,'Native VData/capacity contract changed'
print(f'PASS: native schema owners: clip={clip:#x}, capacity={capacity:#x}; native VData={subclass+8:#x}')
