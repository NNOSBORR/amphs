from pathlib import Path
root=Path(__file__).resolve().parents[1]
s=(root/'project/core/rendering/impl/menu/menu.skins.cpp').read_text(encoding='utf-8')
a=s.index('class random_loadout_overlay')
b=s.index('// Every explicit apply control',a)
out=root/'build-clangcl/random-ui'
out.mkdir(parents=True,exist_ok=True)
(out/'overlay.inc').write_text(s[a:b],encoding='utf-8')
