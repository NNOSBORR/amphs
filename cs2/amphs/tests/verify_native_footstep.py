"""Extract the installed client's guarded footstep path for the C++ ABI test.

This is an offline binary compatibility check, not proof of runtime delivery.
"""
import argparse
from pathlib import Path
import re
import pefile
from capstone import Cs, CS_ARCH_X86, CS_MODE_64

root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser()
parser.add_argument('--client', type=Path, default=Path(r'F:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive\game\csgo\bin\win64\client.dll'))
args = parser.parse_args()
header = (root / 'project/core/features/esp/footstep_native.hpp').read_text()
pattern = bytes.fromhex(re.search(r'client.dll:([0-9A-F]+)', header)[1])
pe = pefile.PE(str(args.client))
code = pe.get_memory_mapped_image()
matches = [m.start() for m in re.finditer(re.escape(pattern), code)]
assert len(matches) == 1, f'Expected one footstep function, got {len(matches)}'
entry = matches[0]
data = code[entry:entry + 0x650]
instructions = {i.address-entry: i for i in Cs(CS_ARCH_X86, CS_MODE_64).disasm(data, entry)}
assert instructions[0x27].mnemonic == 'mov' and instructions[0x27].op_str == 'rbx, rcx'
assert instructions[0xa9].op_str == 'qword ptr [rsp + 0x70], xmm0'
assert instructions[0x59d].mnemonic == 'comiss', 'Audibility gate changed'
assert instructions[0x5a0].mnemonic == 'ja', 'Audibility rejection changed'
assert instructions[0x636].mnemonic == 'call', 'Audio submission changed'
assert instructions[0x63b].mnemonic == 'cmp', 'Hook must follow the audio call'
out = root / 'build-clangcl/sound-tests/native_footstep.bin'
out.parent.mkdir(parents=True, exist_ok=True)
out.write_bytes(data)
print(f'PASS: unique native footstep at RVA {entry:#x}; emitter, contact point, volume gate and post-submit site checked offline')
