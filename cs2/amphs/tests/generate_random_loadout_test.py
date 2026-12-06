from pathlib import Path
root=Path(__file__).resolve().parents[1]
source=(root/'project/core/features/changer/impl/random_loadout.cpp').read_text(encoding='utf-8')
out=root/'build-clangcl/random-tests'
out.mkdir(parents=True,exist_ok=True)
(out/'random_loadout_body.inc').write_text(source[source.index('namespace features::changer::random_loadout {'):],encoding='utf-8')
