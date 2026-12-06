"""Offline evidence check. Reads PE bytes; never loads or executes engine2.dll."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct

import capstone
from capstone.x86 import X86_OP_MEM, X86_REG_RIP
import pefile

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--engine', type=Path, default=Path(
        r'F:/SteamLibrary/steamapps/common/Counter-Strike Global Offensive/game/bin/win64/engine2.dll'))
    args = parser.parse_args()
    image = pefile.PE(str(args.engine))
    base = image.OPTIONAL_HEADER.ImageBase
    native = (ROOT / 'project/core/features/movement/impl/recorder_map.cpp').read_text()

    def u32(rva):
        return struct.unpack('<I', image.get_data(rva, 4))[0]

    def ptr(rva):
        return struct.unpack('<Q', image.get_data(rva, 8))[0] - base

    def relative(body, operand):
        return body + operand + 4 + struct.unpack('<i', image.get_data(body + operand, 4))[0]

    def text(rva):
        return image.get_data(rva, 200).split(b'\0')[0].decode()

    def rtti(vtable):
        locator = ptr(vtable - 8)
        assert u32(locator) == 1
        return text(u32(locator + 12) + 16)

    def pattern(name, rva, operands):
        contents = re.search(r'constexpr unsigned char ' + name + r'\[\]\{([^}]+)\}', native).group(1)
        expected = bytes(int(item.strip(), 0) for item in contents.split(','))
        actual = image.get_data(rva, len(expected))
        excluded = {position for begin, end in operands for position in range(begin, end)}
        assert all(actual[index] == byte for index, byte in enumerate(expected) if index not in excluded), name

    engine_vtable = 0x541b38
    assert rtti(engine_vtable) == '.?AVCEngineClient@@'
    game, connected, full, short = (ptr(engine_vtable + slot * 8) for slot in (39, 40, 64, 65))
    pattern('connected_body', connected, [(3, 7), (14, 18)])
    pattern('in_game_body', game, [(3, 7), (14, 18), (23, 27)])
    map_operands = [(5, 9), (16, 20), (28, 32), (39, 43), (49, 53), (56, 60), (75, 79)]
    pattern('map_body', full, map_operands)
    pattern('map_body', short, map_operands)
    global_slot = relative(connected, 3)
    assert relative(game, 3) == relative(full, 28) == relative(short, 28) == global_slot
    signon = u32(connected + 14)
    assert u32(game + 23) == u32(full + 39) == u32(short + 39) == signon
    full_offset, short_offset = u32(full + 49), u32(short + 49)
    assert short_offset == full_offset + 8
    assert text(relative(full, 16)) == 'Dedicated Server'
    assert text(relative(short, 16)) == 'dedicated'
    assert relative(full, 5) == relative(short, 5)
    assert text(relative(full, 56)) == ''
    assert relative(full, 56) == relative(full, 75) == relative(short, 56) == relative(short, 75)

    # Independent semantic evidence, beyond matching getters or guessing slot names.
    client_vtable = 0x547500
    assert rtti(client_vtable) == '.?AVCNetworkGameClientBase@@'
    writer = ptr(client_vtable + 108 * 8)
    assert writer == 0x85d20
    disassembler = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    disassembler.detail = True
    imports = {entry.address: entry.name.decode() for descriptor in image.DIRECTORY_ENTRY_IMPORT
               for entry in descriptor.imports if entry.name}
    instructions = list(disassembler.disasm(image.get_data(writer, 0xda), base + writer))
    imported_calls = []
    strings = []
    members = []
    for instruction in instructions:
        for operand in instruction.operands:
            if operand.type != X86_OP_MEM:
                continue
            if instruction.mnemonic == 'lea' and instruction.reg_name(operand.mem.base) == 'rbx':
                members.append(operand.mem.disp)
            if operand.mem.base == X86_REG_RIP:
                target = instruction.address + instruction.size + operand.mem.disp
                if target in imports:
                    imported_calls.append(imports[target])
                elif instruction.mnemonic == 'lea':
                    try:
                        strings.append(text(target - base))
                    except UnicodeDecodeError:
                        pass
    assert full_offset in members and short_offset in members
    assert 'maps/%s.vpk' in strings
    assert '?Format@CUtlString@@QEAAHPEBDZZ' in imported_calls
    assert '?Set@CUtlString@@QEAAXPEBD@Z' in imported_calls
    # The other tempting accessor is a broadcast-player subobject, not a string.
    assert rtti(0x559b70) == '.?AVCBroadcastPlayer@@'

    evidence = dict(engine_sha256=hashlib.sha256(args.engine.read_bytes()).hexdigest(),
        engine_timestamp=image.FILE_HEADER.TimeDateStamp,
        interface='CEngineClient', slots={str(slot): hex(address) for slot, address in
            zip((39, 40, 64, 65), (game, connected, full, short))},
        client_global_rva=hex(global_slot), signon_offset=hex(signon), background_offset=hex(u32(game + 14)),
        full_map_offset=hex(full_offset), short_map_offset=hex(short_offset),
        writer_rva=hex(writer), writer_class='CNetworkGameClientBase', writer_vtable_slot=108,
        writer_format='maps/%s.vpk', engine_code_executed=False)
    output = ROOT / 'build-clangcl/tests/recorder_map_native_proof.json'
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(json.dumps(evidence, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(evidence, indent=2))
    print('PASS: installed engine bytes match reader validation and independent map writer/RTTI evidence.')


if __name__ == '__main__':
    main()
