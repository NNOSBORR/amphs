"""Validate world/sky fields against the installed scenesystem.dll (no injection)."""
from pathlib import Path
import importlib.util
import re
import struct
import capstone
import pefile

root = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('patcheck', root / 'tools/patcheck/check_patterns.py')
patterns = importlib.util.module_from_spec(spec)
spec.loader.exec_module(patterns)
pe = pefile.PE(patterns.find_module('scenesystem.dll'), fast_load=True)
image = pe.get_memory_mapped_image()
base = pe.OPTIONAL_HEADER.ImageBase
entries = dict(patterns.parse_patterns())
disassembler = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
disassembler.detail = True


def resolve(name):
    body = entries[name].split(':', 1)[1]
    regex, _ = patterns.to_regex(body)
    hits = [section.VirtualAddress + match.start() for section in pe.sections
            if section.Characteristics & 0x20000000
            for match in re.finditer(regex, section.get_data(), re.S)]
    assert len(hits) == 1, (name, len(hits))
    rva = hits[0]
    if '*' in body:
        operand = rva + len(body.split('*')[0]) // 2
        rva = operand + 4 + struct.unpack_from('<i', image, operand)[0]
        offset = re.search(r'\+([0-9a-fA-F]+)', body)
        if offset:
            rva += int(offset[1], 16)
        if body.endswith('~'):
            rva = struct.unpack_from('<Q', image, rva)[0] - base
    return rva


def function(rva):
    # These two routines return through a common epilogue. Unwind entries are
    # split into prologue fragments and cannot define the full instruction span.
    instructions = []
    for instruction in disassembler.disasm(image[rva:rva + 0x4000], base + rva):
        instructions.append(instruction)
        if instruction.mnemonic == 'ret':
            return instructions
    raise AssertionError('No bounded native epilogue found')


sky = resolve('draw_skybox_array')
header = (root / 'project/core/features/world/sky_camera.hpp').read_text()
offset = int(re.search(r'descriptor_frame_load\s*=\s*(0x[0-9A-Fa-f]+)', header)[1], 16)
assert image[sky + offset:sky + offset + 4] == bytes.fromhex('48 8d 4f 30')
sky_ops = {(i.mnemonic, i.op_str) for i in function(sky)}
assert ('imul', 'rcx, rax, 0x70') in sky_ops
assert ('mov', 'rdi, qword ptr [rcx + r8 - 0x58]') in sky_ops
assert ('mov', 'rbx, qword ptr [rdi + 0xd0]') in sky_ops
assert ('movsd', 'xmm1, qword ptr [rdi + 0xe8]') in sky_ops

aggregate = function(resolve('draw_scene_object_array'))
ops = {(i.mnemonic, i.op_str) for i in aggregate}
assert ('mov', 'r15, qword ptr [r15 + 8]') in ops
assert ('mov', 'rax, qword ptr [r15 + 0x30]') in ops  # index-list pointer
assert ('mov', 'dword ptr [r15 + 0x38], ebx') in ops  # actual output range
assert ('movsxd', 'rdx, dword ptr [r15 + 4]') in ops
assert ('shl', 'rsi, 5') in ops
assert ('add', 'rsi, qword ptr [r14 + 0x18]') in ops
assert ('cmp', 'rdx, qword ptr [r14 + 8]') in ops  # committed end
queue = base + resolve('light_data_queue')
assert any(i.mnemonic == 'mov' and i.op_str.startswith('r14, qword ptr [rip')
           and i.address + i.size + i.operands[1].mem.disp == queue for i in aggregate)
print(f'PASS: native sky transform at +{offset:#x}, descriptor/material/tint layout')
print('PASS: aggregate count +4, range +0x38 (not pointer +0x30), stride 0x20 and queue bounds')
