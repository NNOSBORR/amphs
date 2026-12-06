"""Compile the real knife implementation against an in-memory engine fixture.

--source-root can point at an extracted pre-change backup for a negative control.
"""
import argparse
from pathlib import Path

root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser()
parser.add_argument('--source-root', type=Path, default=root)
args = parser.parse_args()
header = (args.source_root / 'project/core/features/changer/changer.hpp').read_text(encoding='utf-8')
knife = header[header.index('\tclass knives'):header.rindex('} // namespace features::changer')]
source = (args.source_root / 'project/core/features/changer/impl/knives.cpp').read_text(encoding='utf-8')
source = '\n'.join(line for line in source.splitlines() if not line.startswith('#include'))
# Deterministic time dependency; the production state machine is unmodified.
source = source.replace('std::chrono::steady_clock::now( )', 'fixture::now()')
out = root / 'build-clangcl/tests'
out.mkdir(parents=True, exist_ok=True)
(out / 'knife_animation_under_test.inc').write_text(
    'namespace features::changer {\n' + knife + '\n}\n' + source, encoding='utf-8')
print('Generated fixture include from:', args.source_root)
