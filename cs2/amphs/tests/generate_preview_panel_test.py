"""Compile the actual C++ panel builder against a RunScript capture stub."""
from pathlib import Path
root = Path(__file__).resolve().parent.parent
source = (root / 'project/core/features/preview/impl/preview_panorama.cpp').read_text(encoding='utf-8')
body = source[source.index('\tbool create_panel('):source.index('\n\tbool apply_rotation(')]
out = root / 'build-clangcl/tests'
out.mkdir(parents=True, exist_ok=True)
(out / 'preview_panel_builder_test.cpp').write_text(r'''
#include <array>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <string>
namespace features::preview { enum class presentation { weapon, player }; }
namespace preview = features::preview;
struct panorama_ui_panel {};
std::atomic<void*> g_player_panel{};
std::atomic_bool g_player_panel_armed{};
std::atomic<float> g_rotation_x{}, g_rotation_y{};
std::atomic_uint32_t g_active_generation{7};
void reset_preview_player_capture() {}
bool run_script(panorama_ui_panel*, const char* script) {
    static int index=0;
    std::ofstream out("preview_panel_"+std::to_string(index++)+".js");
    out << script;
    return out.good();
}
''' + '#include "' + (root / 'project/core/features/preview/custom_model.hpp').as_posix() + '"\n' + body + r'''
int main() {
    panorama_ui_panel context;
    for (bool comparison : {true,false})
        assert(create_panel(&context,"test_panel","test_texture",123,preview::presentation::player,
            "characters/test.vmdl",false,true,false,-1,320,640,comparison,0));
    // Custom agent must preserve a quoted pack filename and cannot be replaced
    // by the base official inventory agent, even if loadout_player is set.
    for (bool loadout : {false,true})
        assert(create_panel(&context,"test_panel","test_texture",123,preview::presentation::player,
            "characters/o'brien.vmdl",true,true,loadout,-1,320,640,false,0));
    for (bool custom : {false,true})
        assert(create_panel(&context,"test_panel","test_texture",123,preview::presentation::weapon,
            custom ? "weapons/custom/model.vmdl" : "",custom,true,false,-1,640,320,false,0));
    assert(create_panel(&context,"test_panel","test_texture",123,preview::presentation::player,
        "characters/test.vmdl",false,true,true,-1,320,640,false,0));
    assert(create_panel(&context,"test_panel","test_texture",0x7fff7fff7fff7fffull,preview::presentation::weapon,
        "weapons/custom/model.vmdl",true,true,false,-1,640,320,false,0));
}
''', encoding='utf-8')
