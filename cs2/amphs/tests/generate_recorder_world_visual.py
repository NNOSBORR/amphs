"""Reuse recorder engine mocks, but render the unmodified draw_world with real xdraw."""
from pathlib import Path

root = Path(__file__).resolve().parent.parent
out = root / 'build-clangcl' / 'recorder-world-visual'
out.mkdir(parents=True, exist_ok=True)
fixture = (root / 'tests/movement_recorder_test.cpp').read_text(encoding='utf-8')
fixture = fixture[:fixture.index('int main(')]
start = fixture.index('namespace xdraw {')
end = fixture.index('namespace rendering {', start)
fixture = fixture[:start] + '#include <external/xdraw/xdraw.hpp>\n#include <core/resources/fonts/inter.hpp>\n' + fixture[end:]
start = fixture.index('struct view {')
end = fixture.index('} g_view;', start) + len('} g_view;')
fixture = fixture[:start] + '''struct view {
    struct point {float x,y;};
    float offset_y{};bool on_screen{true};
    point project(mock::vec3 v)const{return {70.f+v.x,offset_y+100.f+v.y-v.z};}
    struct projection {point screen;float w{1.f};bool on_screen{true};};
    projection project_full(mock::vec3 v)const{return {project(v),1.f,on_screen};}
    mock::vec3 origin()const{return {};}
    bool projection_valid(point)const{return true;}bool has_camera()const{return true;}
} g_view;''' + fixture[end:]
(out / 'world_fixture.inc').write_text(fixture, encoding='utf-8')
source = (root / 'project/core/features/movement/impl/recorder.cpp').read_text(encoding='utf-8')
(out / 'recorder_body.inc').write_text(source[source.index('namespace features::movement::recorder {'):], encoding='utf-8')
proto = (root / 'project/utilities/proto/proto.cpp').read_text(encoding='utf-8')
(out / 'recorder_proto.inc').write_text(proto[proto.index('namespace proto {'):], encoding='utf-8')
