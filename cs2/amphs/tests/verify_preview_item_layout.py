"""Read-only proof of item-panel layout in the inspected installed client build."""
from pathlib import Path
import hashlib,struct,pefile
path=Path(r'F:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive\game\csgo\bin\win64\client.dll')
data=path.read_bytes();pe=pefile.PE(data=data);image=pe.get_memory_mapped_image();base=pe.OPTIONAL_HEADER.ImageBase
def exact(rva,hex_bytes,label):
    wanted=bytes.fromhex(hex_bytes)
    assert image[rva:rva+len(wanted)]==wanted,f'{label} changed; re-inspect native layout before using these offsets'
exact(0xe4f333,'8b91f8080000','Item native handler direct handle read')
exact(0xe4f383,'395010','Item native handler full-serial check')
exact(0xe35018,'488d8ed0080000','Item path string field')
exact(0xe3501f,'ff15','Native string setter call')
iat=base+0xe35025+struct.unpack_from('<i',image,0xe35021)[0]
imports={entry.address:(module.dll,entry.name) for module in pe.DIRECTORY_ENTRY_IMPORT for entry in module.imports}
module,name=imports[iat]
assert module.lower()==b'tier0.dll' and name.startswith(b'?Set@CUtlString@@'),(module,name)
print(f'PASS: client SHA256 {hashlib.sha256(data).hexdigest()}, timestamp {pe.FILE_HEADER.TimeDateStamp:#x}')
print('CUI_Item3dPanel direct EHANDLE +0x8F8, native serial validation; +0x8D0 passed to tier0 CUtlString::Set')
