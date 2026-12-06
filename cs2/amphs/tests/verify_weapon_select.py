"""Check the production helper against CS2's native weaponselect call site.

Run with Python plus pefile. Uses the installed client.dll, without injection.
A unique signature is insufficient: it must resolve to the helper the engine
calls immediately before writing the weaponselect protobuf field.
"""
import importlib.util
from pathlib import Path
import re
import struct

import pefile


root = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location(
    "patcheck", root / "tools/patcheck/check_patterns.py")
patcheck = importlib.util.module_from_spec(spec)
spec.loader.exec_module(patcheck)
client = Path(patcheck.find_module("client.dll"))
pe = pefile.PE(str(client), fast_load=True)
image = pe.get_memory_mapped_image()
code = [(section.VirtualAddress,
         image[section.VirtualAddress:section.VirtualAddress + section.SizeOfRawData])
        for section in pe.sections if section.Characteristics & 0x20000000]


def unique_match(body):
    regex, _ = patcheck.to_regex(body)
    hits = [rva + match.start() for rva, data in code
            for match in re.finditer(regex, data, re.S)]
    assert len(hits) == 1, f"Expected one code match, got {len(hits)}: {body}"
    return hits[0]


def call_target(rva):
    assert image[rva] == 0xE8
    return rva + 5 + struct.unpack_from("<i", image, rva + 1)[0]


# Engine call followed by has-bit 0x400 and weaponselect at raw message +0x68.
native_call = unique_match("E8????????8B4C24??814E1000040000894E68")
expected = call_target(native_call)
production = dict(patcheck.parse_patterns())["weapon_get_entity_index"].split(":", 1)[1]
resolved = unique_match(production)
if production.startswith(">"):
    resolved = call_target(resolved)
assert resolved == expected, (
    f"Wrong helper: production RVA {resolved:#x}, native RVA {expected:#x}")

# Negative control: the previous signature still matches once, but is wrong.
old_regex, _ = patcheck.to_regex("E8????????448B4500")
old_hits = [rva + match.start() for rva, data in code
            for match in re.finditer(old_regex, data, re.S)]
if len(old_hits) == 1:
    assert call_target(old_hits[0]) != expected, "Reassess the old-signature regression"
    print(f"PASS: old unique signature rejected (RVA {call_target(old_hits[0]):#x})")
print(f"PASS: production weapon helper matches native weaponselect (RVA {expected:#x})")
