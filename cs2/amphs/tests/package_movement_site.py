"""Package the supplied site without displaying or modifying its credentials."""
import argparse
import hashlib
from pathlib import Path
from zipfile import ZIP_DEFLATED, ZipFile


def package(original: Path) -> None:
    deployment = Path(__file__).resolve().parents[1] / 'deployment'
    site = deployment / 'amphs-site-movement'
    overrides = ('public_html/index.php', 'public_html/inc/db.php',
                 'public_html/inc/routes_movement.php', 'LEIA-ME-MOVEMENT.md')
    payloads = {name: (site / name).read_bytes() for name in overrides}
    original_digest = hashlib.sha256(original.read_bytes()).digest()
    update = deployment / 'amphs.club-movement-update.zip'
    full = deployment / 'amphs.club-movement-full.zip'
    with ZipFile(update, 'w', ZIP_DEFLATED) as output:
        for name, data in payloads.items():
            output.writestr(name, data)
    with ZipFile(original) as source, ZipFile(full, 'w', ZIP_DEFLATED) as output:
        names = source.namelist()
        assert len(names) == len(set(names)), 'Duplicate original archive entries'
        for item in source.infolist():
            output.writestr(item, payloads.get(item.filename, source.read(item)))
        for name, data in payloads.items():
            if name not in names:
                output.writestr(name, data)
    with ZipFile(original) as source, ZipFile(full) as output, ZipFile(update) as patch:
        assert output.testzip() is None and patch.testzip() is None
        assert set(output.namelist()) == set(source.namelist()) | set(payloads)
        assert set(patch.namelist()) == set(payloads)
        unchanged = 0
        for item in source.infolist():
            if item.filename not in payloads:
                assert source.read(item) == output.read(item.filename)
                unchanged += 1
        for name, data in payloads.items():
            assert output.read(name) == patch.read(name) == data
        assert 'public_html/config.php' not in patch.namelist()
        assert 'admin-credentials.txt' not in patch.namelist()
    standalone = deployment / 'amphs-movement-server'
    standalone_names = ('README.md', 'migration.sql', 'inc/routes_movement.php')
    archive = deployment / 'amphs-movement-server.zip'
    with ZipFile(archive, 'w', ZIP_DEFLATED) as output:
        for name in standalone_names:
            output.writestr(name, (standalone / name).read_bytes())
    with ZipFile(archive) as output:
        assert output.testzip() is None
        for name in standalone_names:
            assert output.read(name) == (standalone / name).read_bytes()
        assert output.read('inc/routes_movement.php') == payloads['public_html/inc/routes_movement.php']
    assert hashlib.sha256(original.read_bytes()).digest() == original_digest
    print(f'PASS: packages verified; {unchanged} original entries byte-preserved; original ZIP unchanged')
    print('PASS: update ZIP contains only three PHP files and instructions, no credentials')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('original', type=Path)
    package(parser.parse_args().original)
