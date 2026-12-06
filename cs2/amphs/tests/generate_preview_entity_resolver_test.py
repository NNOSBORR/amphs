"""Compile the real panel-to-entity resolvers against synthetic engine memory."""
from pathlib import Path
import argparse, re
root=Path(__file__).resolve().parent.parent
parser=argparse.ArgumentParser()
parser.add_argument('--source',type=Path,default=root/'project/core/features/preview/impl/preview_panorama.cpp')
source=parser.parse_args().source.read_text(encoding='utf-8-sig')
constant=re.search(r'constexpr std::ptrdiff_t k_panel_render_handle_offset\{[^}]+\};',source)
assert constant,'production handle constant not found'
start=source.index('\t\t[[nodiscard]] std::uintptr_t resolve_preview_entity_from_panel(')
end=source.index('        std::string entity_model_path(',start)
out=root/'build-clangcl/tests';out.mkdir(parents=True,exist_ok=True)
(out/'preview_entity_resolver_under_test.inc').write_text(constant.group(0)+'\n'+source[start:end],encoding='utf-8')
