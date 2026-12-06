from pathlib import Path
import argparse
root = Path(__file__).resolve().parent.parent
parser = argparse.ArgumentParser()
parser.add_argument('--source', type=Path, default=root / 'project/core/systems/impl/materials.cpp')
source = parser.parse_args().source.read_text(encoding='utf-8-sig')

def block(marker):
    start = source.index(marker)
    indent = '\t\t' if marker.startswith('[[nodiscard]]') else '\t'
    end = source.index('\n' + indent + '}\n', start) + len(indent) + 2
    return source[start:end]

state = source[source.index('\t\tstruct wire_color_slot'):source.index('        // Published atomically')]
parts = [block('[[nodiscard]] std::string emit_clone_kv'),
         block('std::string materials::emit_translucent_kv'),
         block('std::string materials::emit_ignorez_kv'),
         block('std::uintptr_t materials::get_or_create_clone'),
         block('std::uintptr_t materials::find_colored'),
         block('void materials::clear_clones')]
out = root / 'build-clangcl/tests/material_review_under_test.inc'
out.write_text('namespace systems { namespace detail {\n' + state + '\n}\n' + '\n'.join(parts) + '\n}', encoding='utf-8')
