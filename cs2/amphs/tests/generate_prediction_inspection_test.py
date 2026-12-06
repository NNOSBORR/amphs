"""Extract the real prediction guard and weapon snapshot (supports old-source control)."""
import argparse
import re
from pathlib import Path

root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser()
parser.add_argument('--source-root', type=Path, default=root)
args = parser.parse_args()
source = (args.source_root / 'project/core/systems/impl/prediction.cpp').read_text(encoding='utf-8')
guard = source[source.index('\t\tclass state_guard'):source.index('\t\tstruct sim_context')]
# The weapon snapshot lives in save_movement_state(g, c) since the chain
# rewrite: weapon_services m_flNextAttack .. the first movement-services save.
start = source.index('\t\t\tg.save<float>( c.weapon_services + SCHEMA( "CCSPlayer_WeaponServices", "m_flNextAttack"_hash ) );')
end = source.index('\t\t\tg.save<float>( c.movement_services', start)
snapshot = (source[start:end].replace('c.weapon_services', 'weapon_services').replace('c.weapon', 'weapon')
            .replace('\t\t\tg.save', '\t\tguard.save'))
names = list(dict.fromkeys(re.findall(r'"(m_\w+)"_hash', snapshot)))
known = {
    'm_iWeaponGameplayAnimState': 0x19a8,
    'm_flWeaponGameplayAnimStateTimestamp': 0x19ac,
    'm_flInspectCancelCompleteTime': 0x19b0,
    'm_bInspectPending': 0x19b4,
    'm_bInspectShouldLoop': 0x19b5,
    'm_bBlockInspectUntilNextGraphUpdate': 0x15d8,
}
offsets = {name: 0x2000 + i * 16 for i, name in enumerate(names)}
offsets.update(known)
out = root / 'build-clangcl/tests'
out.mkdir(parents=True, exist_ok=True)
code = 'namespace systems::detail {\n' + guard + '\n}\n'
code += 'int field_offset(std::uint32_t field) {\n'
for name, offset in offsets.items():
    code += f'if (field == "{name}"_hash) return missing_inspection && {str(name in known).lower()} ? 0 : {offset};\n'
code += 'throw std::runtime_error("unknown schema");\n}\n'
code += '#define SCHEMA(c, f) field_offset(f)\n'
code += 'void save_weapon(systems::detail::state_guard& guard, std::uintptr_t weapon, std::uintptr_t weapon_services) {\n' + snapshot + '\n}\n'
(out / 'prediction_inspection_under_test.inc').write_text(code, encoding='utf-8')
print('Extracted prediction snapshot from', args.source_root)
