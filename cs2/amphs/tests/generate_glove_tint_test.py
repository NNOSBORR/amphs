from pathlib import Path
import os
root=Path(__file__).resolve().parent.parent
source=Path(os.environ.get('AMPHS_GLOVE_TEST_SOURCE',root/'project/core/features/changer/impl/paintkit_colors.cpp')).read_text(encoding='utf-8-sig')
body=source[source.index('        void publish_glove_palette('):source.index('\t\t// Os sites entregam')]
materials=(root/'project/core/systems/impl/materials.cpp').read_text(encoding='utf-8-sig')
helpers=materials[materials.index('\tconstexpr int k_max_material_kvs = 4096;'):materials.index('\tstd::string materials::get_texture_path')]
body='namespace systems {\n'+helpers+'\n}\n'+body
body=body.replace('logging::','fixture_logging::').replace('memory::safe_string','fixture_string')
(root/'build-clangcl/tests/glove_tint_under_test.inc').write_text(body,encoding='utf-8')
