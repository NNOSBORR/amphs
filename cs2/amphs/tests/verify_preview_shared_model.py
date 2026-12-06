"""Read-only verification of the installed native primitive's model ownership."""
from pathlib import Path
import hashlib
import importlib.util
import re
import struct
import capstone
import pefile

root=Path(__file__).resolve().parents[1]
spec=importlib.util.spec_from_file_location('patcheck',root/'tools/patcheck/check_patterns.py')
patterns=importlib.util.module_from_spec(spec)
spec.loader.exec_module(patterns)
module=Path(patterns.find_module('scenesystem.dll'))
pe=pefile.PE(str(module),fast_load=True)
image=pe.get_memory_mapped_image()
base=pe.OPTIONAL_HEADER.ImageBase
body=dict(patterns.parse_patterns())['generate_primitives'].split(':',1)[1]
regex,_=patterns.to_regex(body)
hits=[section.VirtualAddress+m.start() for section in pe.sections if section.Characteristics&0x20000000
      for m in re.finditer(regex,section.get_data(),re.S)]
assert len(hits)==1,hits
operand=hits[0]+len(body.split('*')[0])//2
table=operand+4+struct.unpack_from('<i',image,operand)[0]
offset=int(re.search(r'\+([0-9a-fA-F]+)',body)[1],16)
function=struct.unpack_from('<Q',image,table+offset)[0]-base
decoder=capstone.Cs(capstone.CS_ARCH_X86,capstone.CS_MODE_64)
instructions=[]
for instruction in decoder.disasm(image[function:function+0x4000],base+function):
    instructions.append(instruction)
    if instruction.mnemonic=='ret': break
assert instructions[-1].mnemonic=='ret'
ops={(i.mnemonic,i.op_str) for i in instructions}
# Entry RAX is RSP. RDX (scene object) is saved at entry RSP+0x10.
assert ('mov','rax, rsp') in ops
assert ('mov','qword ptr [rax + 0x10], rdx') in ops
assert ('lea','rbp, [rax - 0x128]') in ops
assert ('mov','r9, qword ptr [rbp + 0x138]') in ops
# Emitted primitives retain that very object and its transform, not the
# unrelated entity whose view supplied the composition render target.
assert ('lea','rcx, [r9 + 0x30]') in ops
assert ('mov','qword ptr [rbx + 0x40], rcx') in ops
assert ('mov','qword ptr [rbx + 0x18], r9') in ops
assert ('mov','qword ptr [rax + 0x18], r9') in ops
print(f'PASS: native GeneratePrimitives RVA {function:#x} retains input scene object (+0x18) and its transform (+0x40)')
print('scenesystem SHA256',hashlib.sha256(module.read_bytes()).hexdigest())
