"""Compile the production model lifecycle against a controlled engine boundary."""
from pathlib import Path
import re
import sys
import zipfile

root = Path(__file__).resolve().parents[1]
out = root / 'build-clangcl/player-model-tests'
out.mkdir(parents=True, exist_ok=True)
source = (root / 'project/core/features/changer/impl/player_models.cpp').read_text(encoding='utf-8-sig')
header = (root / 'project/core/features/changer/changer.hpp').read_text(encoding='utf-8-sig')
if '--before' in sys.argv:
    with zipfile.ZipFile(sys.argv[sys.argv.index('--before') + 1]) as backup:
        source = backup.read('player_models.cpp').decode('utf-8-sig')
        header = backup.read('changer.hpp').decode('utf-8-sig')
start = header.index('\tclass player_models')
end = header.index('\n\tclass gloves', start)
(out / 'player_models_class.inc').write_text('namespace features::changer {\n' + header[start:end] + '\n}', encoding='utf-8')
source = re.sub(r'^#include[^\n]*\n', '', source, flags=re.M)
(out / 'player_models_impl.inc').write_text(source, encoding='utf-8')
print('Extracted production class and implementation')
