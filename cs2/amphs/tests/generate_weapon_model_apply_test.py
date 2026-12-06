"""Extract the actual custom selection predicate and explicit apply transaction."""
from pathlib import Path
root=Path(__file__).resolve().parent.parent
source=(root/'project/core/rendering/impl/menu/menu.skins.cpp').read_text(encoding='utf-8-sig')
start=source.index('\t\tstatic inline bool inspecting_weapon_model(')
predicate=source[start:source.index('\t\tstatic inline bool inspecting_custom_model(',start)]
start=source.index('        bool apply_inspected_weapon_model(')
body=source[start:source.index('        void draw_add_both(',start)]
out=root/'build-clangcl/tests';out.mkdir(parents=True,exist_ok=True)
(out/'weapon_model_apply_under_test.inc').write_text(predicate+'\n'+body,encoding='utf-8')
