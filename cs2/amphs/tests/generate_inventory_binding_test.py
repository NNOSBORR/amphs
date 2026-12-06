"""Check production inventory gates against the installed PE without executing it."""
from pathlib import Path
import argparse
import hashlib
import pefile

root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser()
parser.add_argument('--client', type=Path, default=Path(r'F:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive\game\csgo\bin\win64\client.dll'))
args = parser.parse_args()
out = root / 'build-clangcl/equipment-tests'
out.mkdir(parents=True, exist_ok=True)
source = (root / 'project/core/features/changer/impl/equipment.cpp').read_text(encoding='utf-8')
native = source[source.index('namespace native {'):source.index('\nnamespace {')]
source = (root / 'project/core/features/changer/impl/inventory_skins.cpp').read_text(encoding='utf-8')
unlock = source[source.index('namespace features::changer::equipment {'):source.index('\nvoid reset_skin_registry()')]
# Only the return-address dependency is simulated; gate and hook dispatch are real source.
unlock = unlock.replace('_ReturnAddress()', 'fixture::return_address()')
(out / 'inventory_binding_under_test.inc').write_text(
    'namespace features::changer::equipment {\n' + native + '\n}\n' + unlock + '\n}\n', encoding='utf-8')
pe = pefile.PE(str(args.client), fast_load=True)
assert pe.OPTIONAL_HEADER.ImageBase == 0x180000000
(out / 'inventory_client_image.bin').write_bytes(pe.get_memory_mapped_image())
print('Read-only client SHA256:', hashlib.sha256(args.client.read_bytes()).hexdigest())
