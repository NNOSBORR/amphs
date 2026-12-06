from pathlib import Path
import argparse
import re
root=Path(__file__).resolve().parent.parent
parser=argparse.ArgumentParser()
parser.add_argument('--source',type=Path,default=root/'project/core/features/esp/player/player.chams.cpp')
source=parser.parse_args().source.read_text(encoding='utf-8-sig')
sort=source[source.index('\tvoid chams::on_sort_primitives'):source.index('\tvoid chams::backtrack::update')]
layers=source[source.index('\tvoid chams::apply_layer'):source.index('\tbool chams::apply_clone')]
def block(start):
    brace=source.index('{',start)
    depth=1
    end=brace+1
    while depth:
        depth+=(source[end]=='{')-(source[end]=='}')
        end+=1
    return source[start:end]
config=block(source.index('const auto apply_config ='))+';'
clone=block(source.index('\tbool chams::apply_clone'))
trail=block(source.index('for ( std::size_t i = 0; i < poses->size( ); ++i )'))
player='''
void test_chams::player_order_test(std::uintptr_t primitive_buffer, generate_fn original_fn, bool trail) {
    const std::uintptr_t a1=0,scene_object=10,scene_view=0;
    bool drew_backtrack=false;
    const auto& chams_cfg=settings::g_esp.m_player.m_chams;
    struct pose { std::uintptr_t scene_object; bool active; };
    const std::vector<pose> records=trail?std::vector<pose>{{20,true},{21,true}}:std::vector<pose>{{20,true}};
    const auto* poses=&records;
'''+config+'\n'+trail+'''
    apply_config(chams_cfg.enemy,scene_object);
}
'''
player+='''
void test_chams::single_player_test(std::uintptr_t primitive_buffer, generate_fn original_fn) {
    const std::uintptr_t a1=0,scene_object=10,scene_view=0;
    const bool drew_backtrack=false;
'''+config+'''
    apply_config(settings::g_esp.m_player.m_chams.enemy,scene_object);
}
'''
out=root/'build-clangcl/tests/viewmodel_chams_under_test.inc'
out.parent.mkdir(parents=True,exist_ok=True)
out.write_text('namespace features::esp::player {\n'+(sort+layers+clone).replace('chams::','test_chams::')+player+'\n}',encoding='utf-8')
materials=(root/'project/core/systems/impl/materials.cpp').read_text(encoding='utf-8-sig')
templates=re.findall(r'static constexpr char (\w+)\[ \] = R"#\((.*?)\)#";',materials,re.S)
assert len(templates)>35
(out.parent/'history_material_templates.inc').write_text(
    'const std::vector<std::pair<std::string_view,std::string_view>> history_templates{\n'+
    ',\n'.join('{"'+name+'",R"hist('+body+')hist"}' for name,body in templates)+'\n};\n',encoding='utf-8')
