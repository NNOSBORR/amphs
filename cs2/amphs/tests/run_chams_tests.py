"""Run in a VS developer shell; extract production lifecycle code, stub engine calls."""
import argparse
from pathlib import Path
import subprocess

parser = argparse.ArgumentParser()
parser.add_argument('--out', type=Path, required=True)
args = parser.parse_args()
out = args.out.resolve()
out.mkdir(parents=True, exist_ok=True)
root = Path(__file__).resolve().parent.parent

def declaration(source, name):
    start = source.index('class ' + name)
    brace = source.index('{', start)
    depth = 1
    end = brace + 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end + 1].replace('private:', 'public:')

combat = (root / 'project/core/features/combat/combat.hpp').read_text(encoding='utf-8')
esp = (root / 'project/core/features/esp/esp.hpp').read_text(encoding='utf-8')
shared = (root / 'project/core/features/combat/impl/shared.cpp').read_text(encoding='utf-8')
chams = (root / 'project/core/features/esp/player/player.chams.cpp').read_text(encoding='utf-8')
decls = ('namespace features::combat { class shared { public: ' + declaration(combat, 'lagcomp') +
         ' lagcomp history; lagcomp& lc() { return history; } }; inline shared g_shared; }\n' +
         'namespace features::esp::player { class chams { public: ' + declaration(esp, 'backtrack') +
         declaration(esp, 'onshot') + ' }; }\n')
body = ('namespace features::combat {\n' +
        shared[shared.index('\tstd::vector<shared::lagcomp::chams_record>'):shared.index('\tstd::vector<shared::lagcomp::record*> shared::lagcomp::get_valid_records')] +
        '}\nnamespace features::esp::player {\n' +
        chams[chams.index('\tvoid chams::backtrack::update'):chams.index('\tvoid chams::backtrack::object::create')] +
        chams[chams.index('\tvoid chams::onshot::push'):chams.index('\tvoid chams::apply_layer')] + '}\n')
(out / 'chams_declarations.inc').write_text(decls, encoding='utf-8')
(out / 'chams_lifecycle.inc').write_text(body, encoding='utf-8')
subprocess.run(['C:/Program Files/LLVM/bin/clang-cl.exe', '/nologo', '/std:c++20', '/EHsc',
                str(root / 'tests/chams_state_test.cpp'), '/I' + str(out),
                '/Fe:' + str(out / 'chams_state_test.exe'), '/Fo:' + str(out / 'chams_state_test.obj')],
               check=True, cwd=out)
subprocess.run([str(out / 'chams_state_test.exe')], check=True)
