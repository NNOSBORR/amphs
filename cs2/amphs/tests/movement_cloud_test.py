"""Real movement PHP route over HTTP with isolated SQLite storage and auth fixture.

No production credentials, remote writes, existing website source, or CS2 needed.
The fixture models authenticated/expired/banned identities; production auth itself
is outside this test because routes_cloud_api.php is absent from this workspace.
"""
import contextlib
import json
import os
from pathlib import Path
import socket
import sqlite3
import subprocess
import time
import urllib.error
import urllib.request

ROOT = Path(__file__).resolve().parent
PHP = os.environ.get('MOVEMENT_PHP', r'C:/xampp/php/php.exe')


def main():
    # Keep the output directory: project policy forbids deleting directories.
    test_output = ROOT.parent / 'build-clangcl' / 'tests' / 'movement-cloud-contract'
    test_output.mkdir(parents=True, exist_ok=True)
    with contextlib.nullcontext(str(test_output)) as tmp:
        database = Path(tmp) / 'library.sqlite'
        if database.exists():
            database.unlink()
        with sqlite3.connect(database) as db:
            db.executescript('''
                CREATE TABLE users(id INTEGER PRIMARY KEY, username TEXT, banned INTEGER, expired INTEGER);
                INSERT INTO users VALUES(1,'alice',0,0),(2,'bob',0,0),(3,'banned',1,0),(4,'expired',0,1);
                CREATE TABLE movement_records(id INTEGER PRIMARY KEY AUTOINCREMENT,user_id INTEGER,
                    name TEXT,map_name TEXT,duration REAL,is_public INTEGER,data TEXT,data_bytes INTEGER,
                    created_at INTEGER,updated_at INTEGER);
            ''')
        with socket.socket() as sock:
            sock.bind(('127.0.0.1', 0))
            port = sock.getsockname()[1]
        env = dict(os.environ, MOVEMENT_TEST_DB=str(database))
        with (Path(tmp) / 'php.log').open('w') as log:
            server = subprocess.Popen([PHP, '-d', f'sys_temp_dir={tmp}', '-d', f'upload_tmp_dir={tmp}',
                '-d', 'display_errors=0', '-d', 'post_max_size=21M', '-d', 'memory_limit=256M',
                '-S', f'127.0.0.1:{port}', str(ROOT / 'movement_cloud_fixture.php')],
                env=env, stdout=log, stderr=log,
                creationflags=0x08000000 if os.name == 'nt' else 0)
            try:
                for _ in range(100):
                    try:
                        with socket.create_connection(('127.0.0.1', port), .1):
                            break
                    except OSError:
                        time.sleep(.05)
                else:
                    raise RuntimeError('PHP test server failed to start')

                def call(user, action, **fields):
                    headers = {'Content-Type': 'application/json'}
                    if user:
                        headers['Authorization'] = f'Bearer fixture-{user}'
                    body = dict(version=1, action=action, **fields)
                    request = urllib.request.Request(f'http://127.0.0.1:{port}/api/movement.php',
                        json.dumps(body, separators=(',', ':')).encode(), headers)
                    try:
                        with urllib.request.urlopen(request, timeout=10) as reply:
                            return reply.status, json.load(reply)
                    except urllib.error.HTTPError as reply:
                        return reply.code, json.load(reply)

                def payload(name='route', public=False, local_id=None):
                    frame = dict(p=[0, 0, 0], v=[0, 0, 0], impulses=[0, 0, 0], angles=[0, 0],
                                 move=[0, 0, 0], buttons=[0, 0, 0], flags=1, events=0,
                                 subticks=[[0.2, 2, True, 0, 0, 0, 0, 127]])
                    data = dict(version=1, id=local_id or 'test-'+name.replace(' ', '-'), name=name, map='de_mirage', tick_interval=1/64,
                                gravity=800, frames=[frame])
                    return dict(name=name, map='de_mirage', duration=1/64, is_public=public, data=json.dumps(data))

                def listing(user=1, scope='mine', search='', page=1):
                    status, body = call(user, 'list', scope=scope, search=search, page=page)
                    assert status == 200, (status, body)
                    return body

                for user in [None, 3, 4]:
                    assert call(user, 'list', scope='mine')[0] == 401
                assert listing()['entries'] == []
                status, created = call(1, 'create', **payload())
                assert status == 200, created
                route_id = created['id']
                # Same owner/local identity remains one row despite renamed retries.
                retry = payload('retry renamed', True, 'test-route')
                assert call(1, 'create', **retry)[1]['id'] == route_id
                assert len(listing(1)['entries']) == 1
                assert call(1, 'create', **payload())[1]['id'] == route_id
                # Another account using that local identity owns a separate row.
                bob_id = call(2, 'create', **payload())[1]['id']
                assert bob_id != route_id
                assert call(2, 'delete', id=bob_id)[0] == 200
                assert listing(1)['entries'][0]['owned'] is True
                assert listing(2)['entries'] == []
                assert listing(2, 'public')['entries'] == []
                assert call(2, 'load', id=route_id)[0] == 404
                for action, fields in [('update', payload()), ('delete', {}), ('visibility', {'is_public': True})]:
                    assert call(2, action, id=route_id, **fields)[0] == 404
                assert call(1, 'visibility', id=route_id, is_public=True)[0] == 200
                public = listing(2, 'public')['entries'][0]
                assert public['is_public'] is True and public['owned'] is False
                status, loaded = call(2, 'load', id=route_id)
                assert status == 200 and json.loads(loaded['record']['data'])['map'] == 'de_mirage'
                assert call(1, 'update', id=route_id, **payload('renamed', True))[0] == 200
                assert listing(2, 'public', 'renamed')['entries'][0]['name'] == 'renamed'
                assert listing(2, 'public', 'de_mirage')['entries']
                assert listing(2, 'public', 'alice')['entries']
                assert listing(2, 'public', '%')['entries'] == []
                assert call(1, 'visibility', id=route_id, is_public=False)[0] == 200
                assert call(2, 'load', id=route_id)[0] == 404
                assert listing(2, 'public')['entries'] == []
                for bad in [dict(duration=-1), dict(duration=301), dict(duration='1'), dict(name='x' * 61),
                            dict(name='bad\nname'), dict(is_public=1), dict(data='[]'), dict(data='{bad'),
                            dict(data=json.dumps(dict(version=2, frames=[{}]))), dict(map='different')]:
                    candidate = payload()
                    candidate.update(bad)
                    assert call(1, 'create', **candidate)[0] == 400, bad
                for frames in [[], [{}] * 8193, [1]]:
                    candidate = payload()
                    candidate['data'] = json.dumps(dict(version=1, name='route', map='de_mirage', frames=frames))
                    assert call(1, 'create', **candidate)[0] == 400
                # Optional crouch prestate roundtrips without changing legacy route v1.
                for duck in [-1, 0, .35, 1]:
                    candidate = payload('duck prestate')
                    decoded = json.loads(candidate['data'])
                    decoded['frames'][0]['duck_amount'] = duck
                    candidate['data'] = json.dumps(decoded)
                    status, created_duck = call(1, 'create', **candidate)
                    assert status == 200, created_duck
                    downloaded = call(1, 'load', id=created_duck['id'])[1]
                    assert json.loads(downloaded['record']['data'])['frames'][0]['duck_amount'] == duck
                    assert call(1, 'delete', id=created_duck['id'])[0] == 200
                # The backend validates actual frame content, including movement-only buttons.
                for field, bad_value in [('p', [0, 0, 1000001]), ('v', [0, 0, 20001]),
                        ('angles', [90, 0]), ('move', [2, 0, 0]), ('impulses', [5, 0, 0]),
                        ('buttons', [1, 0, 0]), ('buttons', [-1, 0, 0]), ('buttons', [0.5, 0, 0]),
                        ('events', 128), ('flags', 4294967296),
                        ('duck_amount', -.5), ('duck_amount', -2), ('duck_amount', 1.01),
                        ('duck_amount', '1'), ('duck_amount', None), ('duck_amount', True),
                        ('subticks', [[1, 2, True, 0, 0, 0, 0, 127]]),
                        ('subticks', [[0.7, 2, True, 0, 0, 0, 0, 127], [0.2, 2, False, 0, 0, 0, 0, 127]]),
                        ('subticks', [[0.1, 2, True, 0, 0, 0, 0, 127]] * 33),
                        ('subticks', [[0.1, 2, True, 0, 0, 0, 0, 128]])]:
                    candidate = payload()
                    malformed = json.loads(candidate['data'])
                    malformed['frames'][0][field] = bad_value
                    candidate['data'] = json.dumps(malformed)
                    assert call(1, 'create', **candidate)[0] == 400, (field, bad_value)
                candidate = payload()
                candidate['duration'] = 2
                assert call(1, 'create', **candidate)[0] == 400
                candidate = payload()
                candidate['data'] = '{"x":' * 50 + '0' + '}' * 50
                assert call(1, 'create', **candidate)[0] == 400
                candidate['data'] = ' ' * (8388608 + 1)
                assert call(1, 'create', **candidate)[0] == 400
                assert call(1, 'load', id='1')[0] == 400
                assert call(1, 'load', id=-1)[0] == 400
                assert call(1, 'list', scope='private_of_another_user')[0] == 400
                assert call(1, 'list', scope='mine', page=0)[0] == 400
                assert call(1, 'visibility', id=route_id, is_public=1)[0] == 400
                # Several pages, deterministic page bounds, literal wildcard search.
                for index in range(25):
                    assert call(1, 'create', **payload(f'route-{index}', True))[0] == 200
                first = listing(2, 'public')
                second = listing(2, 'public', page=2)
                assert len(first['entries']) == 20 and len(second['entries']) == 5
                assert first['pages'] == 2 and listing(2, 'public', page=999)['page'] == 2
                assert not ({e['id'] for e in first['entries']} & {e['id'] for e in second['entries']})
                # Banning an owner removes public rows and downloads immediately.
                with sqlite3.connect(database) as db:
                    db.execute('UPDATE users SET banned=1 WHERE id=1')
                assert listing(2, 'public')['entries'] == []
                assert call(2, 'load', id=first['entries'][0]['id'])[0] == 404
                with sqlite3.connect(database) as db:
                    db.execute('UPDATE users SET banned=0 WHERE id=1')
                    # Quotas can be tested without allocating large strings or 100 HTTP uploads.
                    db.execute('UPDATE movement_records SET data_bytes=67108864 WHERE id=?', (route_id,))
                assert call(1, 'create', **payload('over quota'))[0] == 409
                assert call(1, 'update', id=route_id, **payload('replaces large'))[0] == 200
                with sqlite3.connect(database) as db:
                    existing = db.execute('SELECT COUNT(*) FROM movement_records WHERE user_id=1').fetchone()[0]
                    for i in range(100 - existing):
                        db.execute('''INSERT INTO movement_records(user_id,name,map_name,duration,is_public,data,data_bytes,created_at,updated_at)
                            VALUES(1,?,'de_mirage',1,0,'{}',2,0,0)''', (f'quota-{i}',))
                assert call(1, 'create', **payload('too many'))[0] == 409
                assert call(1, 'update', id=route_id, **payload('update at quota'))[0] == 200
                assert call(1, 'delete', id=route_id)[0] == 200
                assert call(1, 'load', id=route_id)[0] == 404
                assert call(1, 'create', **payload('freed slot'))[0] == 200
                print('Movement cloud HTTP contracts passed: auth fixture, owner privacy, publication reversal, CRUD, '
                      'metadata validation, search, pagination, banned owner, frame bounds and storage/count quotas.')
            finally:
                server.terminate()
                server.wait(timeout=5)


if __name__ == '__main__':
    main()
