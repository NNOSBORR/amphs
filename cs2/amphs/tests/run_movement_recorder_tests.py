"""Build the real recorder/protobuf implementations with deterministic engine mocks."""
from pathlib import Path
import subprocess
import argparse
p=argparse.ArgumentParser()
p.add_argument('--out',type=Path,required=True)
a=p.parse_args()
root=Path(__file__).resolve().parent.parent
out=a.out.resolve();out.mkdir(parents=True,exist_ok=True)
source=(root/'project/core/features/movement/impl/recorder.cpp').read_text(encoding='utf-8')
hooks=(root/'project/core/hooks/impl/cheat.cpp').read_text(encoding='utf-8')
hook=hooks[hooks.index('void __fastcall cheat::create_move('):hooks.index('void __fastcall cheat::handle_view_angles(')]
for branch in ('if ( !movement_services )','if ( !last_cmd_processed )','if ( !current_cmd || !current_cmd->csgo_user_cmd.has_base( ) )'):
    start=hook.index(branch);end=hook.index('return;',start)
    assert 'recorder::unavailable(' in hook[start:end],f'uncleared recorder lifecycle in {branch}'
assert hook.index('recorder::command_capture(')>hook.index('systems::g_input.apply( )')
level=hooks[hooks.index('std::uintptr_t __fastcall cheat::level_initialization('):hooks.index('std::uintptr_t __fastcall cheat::level_shutdown(')]
assert 'memory::safe_string(new_map,' in level and 'std::strrchr( new_map' not in level
body=source[source.index('namespace features::movement::recorder {'):]
# Deterministic slow-disk fixture pauses after a real file was read/validated.
# Production logic is unchanged; cancellation/deletion race tests control only timing.
body=body.replace('return deserialize(bytes,r,error);','const bool parsed=deserialize(bytes,r,error); recorder_test_after_read(path); return parsed;')
(out/'recorder_body.inc').write_text(body,encoding='utf-8')
proto=(root/'project/utilities/proto/proto.cpp').read_text(encoding='utf-8')
(out/'recorder_proto.inc').write_text(proto[proto.index('namespace proto {'):],encoding='utf-8')
subprocess.run(['C:/Program Files/LLVM/bin/clang-cl.exe','/nologo','/std:c++20','/EHsc','/W4',
    '/I'+str(root/'project'),'/I'+str(out),str(root/'tests/movement_recorder_test.cpp'),
    '/Fe:'+str(out/'movement_recorder_test.exe'),'/Fo:'+str(out/'movement_recorder_test.obj')],cwd=out,check=True)
subprocess.run([str(out/'movement_recorder_test.exe'),str(out/'localappdata')],cwd=out,check=True)
