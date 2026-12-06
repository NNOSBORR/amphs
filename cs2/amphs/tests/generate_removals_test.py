from pathlib import Path
import sys, zipfile

root = Path(__file__).resolve().parents[1]
out = root / 'build-clangcl/removals-tests'
out.mkdir(parents=True, exist_ok=True)
source = (root/'project/core/features/misc/impl/removals.cpp').read_text(encoding='utf-8-sig')
hook = (root/'project/core/hooks/impl/cheat.cpp').read_text(encoding='utf-8-sig')
if '--before' in sys.argv:
    with zipfile.ZipFile(sys.argv[sys.argv.index('--before')+1]) as z:
        hook = z.read('cheat.cpp').decode('utf-8-sig')

def method(text, name):
    start = text.rfind('\n', 0, text.index(name)) + 1
    opening = text.index('{', start)
    depth = 1
    end = opening+1
    while depth:
        depth += (text[end] == '{') - (text[end] == '}')
        end += 1
    return text[start:end]

methods = [method(source, 'removals::'+name) for name in
           ['apply_decals(', 'on_frame_stage_notify()', 'should_hide_viewmodel(']]
generated = 'namespace features::misc {\n'+'\n'.join(methods)+'\n}\n'
generated += 'namespace hooks {\n'+method(hook, 'cheat::generate_primitives( ')+'\n}\n'
(out/'removals_under_test.inc').write_text(generated, encoding='utf-8')
