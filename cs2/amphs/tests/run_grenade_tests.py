"""Compile real grenade parser/recorder/controller bodies with a bounded fake engine.
Run in a VS developer shell. No game process, injection or network required.
"""
import argparse
import importlib.util
import json
from pathlib import Path
import re
import subprocess

p=argparse.ArgumentParser()
p.add_argument('--out',required=True,type=Path)
p.add_argument('--includes',required=True,type=Path,help='Production project directory (JSON header)')
p.add_argument('--reference',type=Path,help='Use pre-edit implementation bodies to demonstrate regressions')
a=p.parse_args()
root=Path(__file__).resolve().parent.parent
out=a.out.resolve();out.mkdir(parents=True,exist_ok=True)
source_root=a.reference or root
buttons=(a.includes/'utilities/cstypes.hpp').read_text(encoding='utf-8')
start=buttons.index('namespace command_buttons {')
end=buttons.index('} // namespace command_buttons',start)+1
(out/'native_buttons.inc').write_text(buttons[start:end],encoding='utf-8')

src=(source_root/'project/core/features/misc/impl/grenade_helper.cpp').read_text(encoding='utf-8')
cloud=(source_root/'project/utilities/grenade_cloud/grenade_cloud.cpp').read_text(encoding='utf-8')
def function(text,name):
    # Next top-level function header; balanced braces ignoring strings/comments.
    start=text.index(name)
    start=text.rfind('\n',0,start)+1
    brace=text.index('{',start);level=0
    token=re.compile(r'"(?:[^"\\]|\\.)*"|\'(?:[^\'\\]|\\.)*\'|//[^\n]*|/\*.*?\*/|[{}]',re.S)
    for m in token.finditer(text,brace):
        if m[0]=='{':level+=1
        elif m[0]=='}':
            level-=1
            if level==0:return text[start:m.end()]+'\n'
    raise AssertionError(name)

header=(root/'project/core/features/misc/grenade_helper.hpp').read_text(encoding='utf-8')
header=header.replace('#include <core/systems/systems.hpp>','').replace('private:','public:')
(out/'helper_class.inc').write_text(header,encoding='utf-8')
(out/'cloud_class.inc').write_text((root/'project/utilities/grenade_cloud/grenade_cloud.hpp').read_text(),encoding='utf-8')
body=src[src.index('\t\tstruct kv_value'):src.index('\t\t// ---------------------------------------------------------------- helpers')]
for name in ('std::string lower(', 'bool has_word(', 'void apply_technique(', 'nade_from_annotation(', 'nade_to_annotation(', 'float normalize_yaw(', 'float strength_value(', 'angle_forward(', 'technique_label(', 'void collect_lineups(', 'kv_escape(', 'fmt_float('):
    body+=function(src,name)
body+='\nconstexpr float k_stand_eye=64, k_crouch_eye=46, k_arrive_dist=1.5f, k_arrive_speed=3;\n'
body+='std::wstring user_dir() { return L"library"; }\nstd::wstring widen(std::string_view s) {return {s.begin(),s.end()};}\nstd::string make_id(){static int n{};return "record-"+std::to_string(++n);}\nstd::optional<nade> nade_from_weapon(std::uintptr_t) {return nade::smoke;}\n'
for name in ('void grenade_helper::set_status(', 'bool grenade_helper::save_custom_locked(', 'void grenade_helper::process_requests(', 'void grenade_helper::record_tick(', 'void grenade_helper::finish_recent_locked(', 'void grenade_helper::apply_angles(', 'void grenade_helper::hold_still(', 'void grenade_helper::drive_movement(', 'void grenade_helper::abort_execution(', 'void grenade_helper::on_create_move('):
    body+=function(src,name)
body+='void grenade_helper::ensure_map(){}\nvoid grenade_helper::track_landing(const systems::local::snapshot&){}\nvoid grenade_helper::rebuild_spots_locked(){}\nint grenade_helper::pick_target(const math::vector3&,const math::vector3&,nade,bool)const{return m_lineups.empty()?-1:0;}\n'
(out/'helper_body.inc').write_text(body,encoding='utf-8')
cb='using json=nlohmann::json;\n'
for name in ('std::string str(', 'double num(', 'bool flag(', 'bool finite3(', 'bool parse_item(', 'json to_data('):cb+=function(cloud,name)
(out/'cloud_body.inc').write_text(cb,encoding='utf-8')

# Every packed row is checked against the runtime classifier; Mirage gets named cases.
packed=(root/'project/core/features/misc/impl/grenade_pack.inc').read_text()
(out/'grenade_pack.inc').write_text(packed,encoding='utf-8')
spec=importlib.util.spec_from_file_location('gen',root/'tools/grenade_pack/gen_pack.py')
gen=importlib.util.module_from_spec(spec);spec.loader.exec_module(gen)
for line in packed.splitlines():
    if not line.startswith('{ '):continue
    texts=re.findall(r'"(?:[^"\\]|\\.)*"',line)
    flags=int(re.match(r'\{ "[^"]+", \d+, (\d+)',line)[1])
    assert (flags&~3)==gen.technique(json.loads(texts[-1]))
print('PASS: generated technique flags match Python classifier')
if not a.reference:
    hook=(root/'project/core/hooks/impl/cheat.cpp').read_text()
    gh=hook.index('g_grenade_helper.on_create_move')
    assert gh>hook.index('g_slowwalk.on_create_move') and gh>hook.index('recorder::command_replay')
    assert gh<hook.index('const auto final_base =')
    assert hook.index('g_projectile_trajectory.on_create_move')>gh
    print('PASS: grenade execution follows movement producers and precedes finalization')
cmd=['C:/Program Files/LLVM/bin/clang-cl.exe','/nologo','/std:c++20','/EHsc','/W4',
     str(root/'tests/grenade_helper_test.cpp'),'/I'+str(out),'/I'+str(a.includes.resolve()),
     '/Fe:'+str(out/'grenade_helper_test.exe'),'/Fo:'+str(out/'grenade_helper_test.obj')]
subprocess.run(cmd,check=True,cwd=out)
subprocess.run([str(out/'grenade_helper_test.exe')],check=True,cwd=out)
