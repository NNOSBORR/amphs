"""Run the actual cloud regression code in normal and self-mapped fixture DLLs.

The optional before fixture documents the original crash. Only test child
processes are involved; CS2 and the deployed DLL are never opened or injected.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / 'build-clangcl/tests'


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--skip-build', action='store_true')
    parser.add_argument('--before-fixture', type=Path)
    args = parser.parse_args()
    hidden = 0x08000000 if os.name == 'nt' else 0
    if not args.skip_build:
        build = subprocess.run([os.environ.get('COMSPEC', 'cmd.exe'), '/d', '/c',
            str(ROOT / 'tests/build_movement_cloud_mapped_test.bat')], creationflags=hidden, timeout=90)
        if build.returncode:
            raise RuntimeError('Cloud mapped fixture build failed')
    host = OUT / 'movement_cloud_mapped_host.exe'
    current = OUT / 'movement_cloud_mapped_fixture.dll'
    report = {'process_scope': 'test children only; no game process access', 'results': []}

    def check(path, label, mode, expected):
        result = subprocess.run([str(host), mode, str(path.resolve())], capture_output=True,
            creationflags=hidden, timeout=30)
        code = result.returncode & 0xffffffff
        report['results'].append(dict(fixture=label, mode=mode, exit=f'0x{code:08x}',
            sha256=hashlib.sha256(path.read_bytes()).hexdigest()))
        if code != expected:
            raise AssertionError(f'{label}/{mode}: expected 0x{expected:08x}, got 0x{code:08x}')
        print(f'{label}/{mode}: 0x{code:08x}')

    if args.before_fixture:
        check(args.before_fixture, 'before', 'normal', 0)
        check(args.before_fixture, 'before', 'mapped', 0xc0000409)
    check(current, 'fixed', 'normal', 0)
    check(current, 'fixed', 'mapped', 0)
    (OUT / 'movement_cloud_mapped_result.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    print('PASS: cloud errors and malformed recordings remain ordinary errors in the mapped fixture.')


if __name__ == '__main__':
    main()
