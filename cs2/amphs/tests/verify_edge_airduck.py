"""Offline audit of the installed client air-duck branch (no game calls).

These RVAs deliberately fail on a changed client; re-audit instead of treating
old instruction offsets as a compatible version. Production uses no new RVA.
"""
from pathlib import Path
import hashlib, struct, pefile
from capstone import Cs, CS_ARCH_X86, CS_MODE_64
path=Path(r"F:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive\game\csgo\bin\win64\client.dll")
raw=path.read_bytes();pe=pefile.PE(data=raw,fast_load=True)
image=pe.get_memory_mapped_image();base=pe.OPTIONAL_HEADER.ImageBase
cs=Cs(CS_ARCH_X86,CS_MODE_64)
def dis(a,b): return {i.address-base:(i.mnemonic,i.op_str) for i in cs.disasm(image[a:b],base+a)}
branch=dis(0x8c878a,0x8c87a0)
assert branch[0x8c8790]==('test','r15, r15')
assert branch[0x8c8793]==('jne',hex(base+0x8c87a0))
assert branch[0x8c879b]==('call',hex(base+0x8ca400))
origin=dis(0x8ca400,0x8ca6cc)
assert origin[0x8ca429]==('call','qword ptr [rax + 0x5c8]')
assert origin[0x8ca4d6][0]=='movss'
# The native centre-preserving displacement multiplies hull-size difference by .5.
i=next(cs.disasm(image[0x8ca4d6:0x8ca4de],base+0x8ca4d6))
constant=0x8ca4de+struct.unpack_from('<i',image,0x8ca4da)[0]
assert struct.unpack_from('<f',image,constant)[0]==.5
assert origin[0x8ca53c]==('subss','xmm9, xmm2')
assert origin[0x8ca556]==('mulss','xmm9, xmm4')
assert origin[0x8ca64c]==('addss','xmm2, dword ptr [rbp + 0xd0]')
assert origin[0x8ca65f]==('movss','dword ptr [rbp + 0xd0], xmm2')
assert origin[0x8ca6bc]==('mov','dword ptr [rsi + 0x40c], 0x3f800000')
factor=0x8c87f0+struct.unpack_from('<i',image,0x8c87ec)[0]
assert abs(struct.unpack_from('<f',image,factor)[0]-.34)<1e-7
scaling=dis(0x8c87e5,0x8c8838)
assert scaling[0x8c87ff]==('mulss','xmm0, dword ptr [r14 + 0x2c]')
assert scaling[0x8c881a]==('mulss','xmm2, dword ptr [r14 + 0x120]')
save=dis(0x8ca708,0x8ca727)
assert save[0x8ca708]==('movss','xmm1, dword ptr [rdi + 0x124]')
assert save[0x8ca71f]==('movss','dword ptr [rbx + 0x1ac], xmm1')
print('PASS: native duck speed factor .34; service max speed sourced from unscaled client-speed slot')
print('PASS: installed air branch finishes duck; origin receives half hull-height difference; DuckAmount becomes 1')
print('Client SHA256:',hashlib.sha256(raw).hexdigest())
