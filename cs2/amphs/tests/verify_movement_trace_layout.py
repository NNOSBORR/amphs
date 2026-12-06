"""Verify the movement trace caller against the installed CS2 binary."""
import argparse
import importlib.util
from pathlib import Path
import re
import struct
import pefile

parser=argparse.ArgumentParser()
parser.add_argument('--out',type=Path,required=True)
args=parser.parse_args()
root=Path(__file__).resolve().parent.parent
spec=importlib.util.spec_from_file_location('patcheck',root/'tools/patcheck/check_patterns.py')
patcheck=importlib.util.module_from_spec(spec)
spec.loader.exec_module(patcheck)
source=(root/'project/protection/patterns.cpp').read_text(encoding='utf-8')
body=re.search(r'trace_hull_context = ADDRESS_IMPL\(.*?"client.dll:([^"]+)"',source,re.S)[1]
pe=pefile.PE(patcheck.find_module('client.dll'),fast_load=True)
matches=[]
trace_matches=[]
for section in pe.sections:
    if not section.Characteristics&0x20000000: continue
    for match in re.finditer(patcheck.to_regex(body)[0],section.get_data(),re.S):
        matches.append(section.VirtualAddress+match.start())
    for match in re.finditer(rb'\xe8....\x44\x0f\x2f\x6d\x4c',section.get_data(),re.S):
        trace_matches.append(section.VirtualAddress+match.start())
assert len(matches)==len(trace_matches)==1,(matches,trace_matches)
site=matches[0]
code=pe.get_data(site,56)
offset=struct.unpack_from('<i',code,3)[0]
target=site+52+struct.unpack_from('<i',code,48)[0]
assert site+47==trace_matches[0]
assert 0x100<=offset<=0x4000 and offset%8==0
args.out.mkdir(parents=True,exist_ok=True)
(args.out/'native_movement_trace.inc').write_text(
    'constexpr std::array<std::uint8_t,56> native_code{'+','.join(str(x) for x in code)+'};\n'
    f'constexpr std::uintptr_t native_site={site},native_target={target};\n'
    f'constexpr std::uint32_t native_offset={offset};\n')
print(f'PASS: unique native movement trace callsite, context offset 0x{offset:x}, matching trace target')
