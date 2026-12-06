"""Compile actual sound delivery methods against a small simulated engine."""
import argparse
from pathlib import Path

root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser()
parser.add_argument('--source', type=Path, default=root/'project/core/features/esp/player/player.sound.cpp')
source = parser.parse_args().source.read_text(encoding='utf-8-sig')
header = (root/'project/core/features/esp/esp.hpp').read_text(encoding='utf-8-sig')

def block(text, start):
    begin = text.index('{', start)
    end, depth = begin + 1, 1
    while depth:
        depth += (text[end] == '{') - (text[end] == '}')
        end += 1
    return text[start:end]

declaration = block(header, header.index('class sound')).replace('class sound', 'class test_sound').replace('private:', 'public:') + ';'
methods = '\n'.join(block(source, source.index('void sound::' + name + '(')) for name in
                    ['clear', 'on_native_step', 'on_footstep', 'update', 'on_death', 'on_render'])
out = root/'build-clangcl/sound-tests/sound_delivery_under_test.inc'
out.parent.mkdir(parents=True, exist_ok=True)
out.write_text('namespace features::esp::player {\n' + declaration + '\n' + methods.replace('sound::', 'test_sound::') + '\n}', encoding='utf-8')
