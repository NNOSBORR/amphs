"""Run from a VS developer shell: python tests/run_movement_tests.py --out <scratch-dir>."""
import argparse
from pathlib import Path
import subprocess

parser=argparse.ArgumentParser()
parser.add_argument('--out',type=Path,required=True)
parser.add_argument('--only',nargs='+',help='Run only the named test executables')
args=parser.parse_args()
out=args.out.resolve()
out.mkdir(parents=True,exist_ok=True)
root=Path(__file__).resolve().parent.parent
# Self-contained pure-math tests (no generated .inc files): run first so they do
# not depend on the source-layout assertions below.
for test in ('blockbot_prediction_test','pixel_ledge_test','texture_seam_test','head_surf_test','mesh_spots_test','texture_bug_strafe_test'):
    if args.only and test not in args.only:
        continue
    subprocess.run(['C:/Program Files/LLVM/bin/clang-cl.exe','/nologo','/std:c++20','/EHsc','/W4',str(root/f'tests/{test}.cpp'),
                   '/Fe:'+str(out/f'{test}.exe'),'/Fo:'+str(out/f'{test}.obj')],check=True,cwd=out)
    subprocess.run([str(out/f'{test}.exe')],check=True)
subprocess.run(['python',str(root/'tests/verify_movement_trace_layout.py'),'--out',str(out)],check=True)
tracing=(root/'project/core/systems/impl/tracing.cpp').read_text(encoding='utf-8')
binding_start=tracing.index('\ttracing::result tracing::trace_player_bbox(')
binding_end=tracing.index('\n\tvoid tracing::setup_trace(',binding_start)
(out/'movement_trace_binding.inc').write_text(tracing[binding_start:binding_end],encoding='utf-8')
layout=(root/'project/core/systems/systems.hpp').read_text(encoding='utf-8')
layout_start=layout.index('\t\tstruct result\n')
layout_end=layout.index('\t\tstruct trace_array_element',layout_start)
(out/'trace_result_layout.inc').write_text(layout[layout_start:layout_end],encoding='utf-8')
source=(root/'project/core/hooks/impl/cheat.cpp').read_text(encoding='utf-8')
# The create_move order is load-bearing and a missing call fails silently: the
# feature simply never runs. Commented-out lines do not count as calls.
live={}
for number,line in enumerate(source.splitlines()):
    if line.lstrip().startswith('//'):
        continue
    for call in ('g_edgebug','g_jumpbug','g_pixel_surf','g_test_strafer','g_airstrafe','g_bhop','g_fastladder','g_slowwalk','g_fireman'):
        if f'{call}.on_create_move' in line:
            live.setdefault(call,number)
required=['g_edgebug','g_jumpbug','g_pixel_surf','g_test_strafer','g_airstrafe','g_bhop']
# Fireman was retired on 2026-09-27 (call commented out in cheat.cpp);
# when it comes back it must still run after every other movement producer.
required+=['g_slowwalk','g_fastladder']
for call in required:
    assert call in live, f'create_move no longer calls {call}.on_create_move'
# The restored surf controller must run after edge/jump priority and before
# the strafers and bhop that yield to its command ownership.
order=[c for c in ['g_edgebug','g_jumpbug','g_pixel_surf','g_test_strafer','g_airstrafe','g_bhop'] if c in live]
for earlier,later in zip(order,order[1:]):
    assert live[earlier]<live[later], f'{earlier} must run before {later} in create_move'
if 'g_fireman' in live:
    for call in ('g_fastladder','g_pixel_surf','g_test_strafer','g_airstrafe','g_bhop','g_slowwalk'):
        assert live[call]<live['g_fireman'], f'{call} would overwrite fireman input'
acquisition='on' if 'g_pixel_surf' in live else 'off'
print(f'PASS: create_move feature order (edge acquisition {acquisition})')
start=source.index('if ( final_base',source.index('const auto final_base ='))
end=source.index('\n\t\t\tif ( trace )',start)
(out/'movement_finalization.inc').write_text(source[start:end].replace('final_base && !recorder_replayed','final_base'),encoding='utf-8')
pixel=(root/'project/core/features/movement/impl/pixel_surf.cpp').read_text(encoding='utf-8')
(out/'pixel_surf_body.inc').write_text(pixel[pixel.index('namespace features::movement {'):],encoding='utf-8')
for feature in ('slowwalk','edgebug','fireman','bunnyhop'):
    body=(root/f'project/core/features/movement/impl/{feature}.cpp').read_text(encoding='utf-8')
    (out/f'{feature}_body.inc').write_text(body[body.index('namespace features::movement {'):],encoding='utf-8')
jump=(root/'project/core/features/movement/impl/jumpbug.cpp').read_text(encoding='utf-8')
a=jump.index('namespace features::movement {')
b=jump.index('\n\tfloat jumpbug::get_impulse_mul',a)
(out/'jumpbug_body.inc').write_text(jump[a:b]+'\n}',encoding='utf-8')
movement=(root/'project/core/features/movement/movement.hpp').read_text(encoding='utf-8')
a=movement.index('\tclass fireman\n')
b=movement.index('\n\t};',a)+5
(out/'fireman_class.inc').write_text(movement[a:b],encoding='utf-8')
compiler=Path('C:/Program Files/LLVM/bin/clang-cl.exe')
(out/'utilities').mkdir(exist_ok=True)
(out/'utilities/diag.hpp').write_text('''#pragma once
#include <cstdio>
#include <string>
#include <vector>
namespace diag {
enum class level {info};
inline std::vector<std::string> records;
template<class... T> void writef(level,const char* format,T... args) {
 char buffer[2048]{};std::snprintf(buffer,sizeof(buffer),format,args...);records.emplace_back(buffer);
}
}
''',encoding='utf-8')
widgets=(root/'project/core/rendering/impl/widgets.cpp').read_text(encoding='utf-8')
(out/'hud_drag_body.inc').write_text(widgets[widgets.index('namespace rendering {'):widgets.index('\n\tvoid draw_capsule_icon')]+ '\n}\n',encoding='utf-8')
feedback=(root/'project/core/features/misc/impl/impacts.cpp').read_text(encoding='utf-8')
a=feedback.index('void impacts::on_movement_command(')
b=feedback.index('void impacts::on_render_early',a)
(out/'movement_feedback_body.inc').write_text(feedback[a:b],encoding='utf-8')
for test in ('movement_regression_test','jumpbug_pixel_priority_test','edgebug_approach_test','edge_early_lateral_test','movement_trace_binding_test','movement_subtick_test','pixel_surf_test','pixel_surf_prediction_test','pixel_surf_geometry_test','native_air_order_test','world_edge_indicator_test','movement_events_test','movement_feedback_test','movement_controls_test','surf_diagnostics_test','bhop_wall_jump_test'):
    if args.only and test not in args.only:
        continue
    subprocess.run([str(compiler),'/nologo','/std:c++20','/EHsc','/W4',str(root/f'tests/{test}.cpp'),
                   '/I'+str(out),'/Fe:'+str(out/f'{test}.exe'),'/Fo:'+str(out/f'{test}.obj')],check=True,cwd=out)
    subprocess.run([str(out/f'{test}.exe')],check=True)
