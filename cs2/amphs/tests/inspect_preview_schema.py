"""Read-only extraction of preview entity schema from the installed client."""
from pathlib import Path
import re, struct, pefile
path=Path(r'F:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive\game\csgo\bin\win64\client.dll')
data=path.read_bytes(); pe=pefile.PE(data=data,fast_load=True); base=pe.OPTIONAL_HEADER.ImageBase
image=pe.get_memory_mapped_image()
def q(at): return struct.unpack_from('<Q',image,at)[0]
def label(at):
    if not 0 < at < len(image): return ''
    end=image.find(b'\0',at,min(at+256,len(image)))
    return image[at:end].decode('ascii',errors='replace') if end>=0 else ''
schema={}
for cls in ['C_CSGO_PreviewModel','C_EconEntity','C_CSGO_PreviewPlayer','C_EconItemView','C_AttributeContainer']:
    print('\nCLASS',cls)
    matches=list(re.finditer(re.escape(cls.encode()+b'\0'), image))
    seen=set()
    for string in matches:
        needle=struct.pack('<Q',base+string.start())
        for match in re.finditer(re.escape(needle),image):
            at=match.start(); count=struct.unpack_from('<H',image,at+28)[0]; table=q(at+40)-base
            if not 0<count<4096 or not 0<table<len(image)-count*32 or table in seen: continue
            names=[label(q(table+index*32)-base) for index in range(count)]
            if not all(name.startswith('m_') and name.isascii() for name in names): continue
            seen.add(table)
            if cls in schema: raise RuntimeError(f'Ambiguous schema descriptor for {cls}')
            schema[cls]={}
            print(f'descriptor={at:#x} field_table={table:#x} fields={count}')
            for index in range(count):
                entry=table+index*32; name=label(q(entry)-base)
                offset=struct.unpack_from('<I',image,entry+16)[0]
                schema[cls][name]=offset
                print(f'  {name}: {offset:#x}')
    if cls not in schema: raise RuntimeError(f'No validated schema descriptor for {cls}')
assert 'm_sInitialWeaponState' in schema['C_CSGO_PreviewModel']
assert 'm_AttributeManager' not in schema['C_CSGO_PreviewModel']
wrong_read=(schema['C_EconEntity']['m_AttributeManager']+
            schema['C_AttributeContainer']['m_Item']+schema['C_EconItemView']['m_iItemID'])
print(f'\nPASS: preview-model declared fields differ from EconEntity; former econ item-ID read used entity+{wrong_read:#x}')
print('This verifies declared schema fields; inheritance is independently checked through client RTTI.')
