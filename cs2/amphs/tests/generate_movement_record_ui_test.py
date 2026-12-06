from pathlib import Path
root=Path(__file__).resolve().parents[1]
source=(root/'project/core/rendering/impl/menu/menu.core.cpp').read_text(encoding='utf-8')
a=source.index('\tvoid menu::apply_theme_preset(')
b=source.index('\tvoid menu::draw_top_bar(',a)
out=root/'build-clangcl/movement-record-ui'
out.mkdir(parents=True,exist_ok=True)
(out/'record_theme.inc').write_text('namespace rendering {\n'+source[a:b]+'\n}',encoding='utf-8')
