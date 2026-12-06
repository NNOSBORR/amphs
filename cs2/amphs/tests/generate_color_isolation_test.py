from pathlib import Path
root=Path(__file__).resolve().parent.parent
source=(root/'project/core/features/changer/impl/paintkit_colors.cpp').read_text(encoding='utf-8')
body=source[source.index('\tvoid paintkit_colors::inject_at('):source.rindex('} // namespace features::changer')]
body=body.replace('memory::','fixture_memory::').replace('logging::','fixture_logging::')
out=root/'build-clangcl/tests/color_isolation_under_test.inc'
out.parent.mkdir(exist_ok=True,parents=True)
out.write_text('namespace features::changer {\n'+body+'\n}',encoding='utf-8')
