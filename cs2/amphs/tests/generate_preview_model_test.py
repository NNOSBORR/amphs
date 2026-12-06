"""Exercise the production comparison branch, not a parallel implementation."""
from pathlib import Path
import argparse
root = Path(__file__).resolve().parent.parent
parser = argparse.ArgumentParser()
parser.add_argument('--source', type=Path, default=root/'project/core/features/esp/player/player.chams.cpp')
source = parser.parse_args().source.read_text(encoding='utf-8-sig')
start = source.index('if ( comparison >= 0 )')
brace = source.index('{',start)
depth, end = 1, brace+1
while depth:
    depth += (source[end] == '{') - (source[end] == '}')
    end += 1
out = root/'build-clangcl/tests/preview_model_branch.inc'
out.parent.mkdir(parents=True,exist_ok=True)
out.write_text(source[start:end],encoding='utf-8')
