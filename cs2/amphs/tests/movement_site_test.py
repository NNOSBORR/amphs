"""Exercise the actual site entry point against an isolated, disposable MariaDB.

Only PHP source is copied; the supplied production config is never read, copied or
executed. No services are installed and no remote hosts are contacted. All child
processes are hidden and owned by this test. Output directories are retained in
accordance with project policy; generated database files are removed after success.
"""
from contextlib import ExitStack
import hashlib
import http.cookiejar
import json
import os
from pathlib import Path
import re
import shutil
import socket
import subprocess
import time
import urllib.error
import urllib.parse
import urllib.request
import uuid

ROOT = Path(__file__).resolve().parents[1]
SOURCE = Path(os.environ.get('MOVEMENT_SITE_ROOT', ROOT / 'deployment/amphs-site-movement/public_html'))
PHP = Path(os.environ.get('MOVEMENT_PHP', 'C:/xampp/php/php.exe'))
MYSQL_BIN = Path(os.environ.get('MOVEMENT_MYSQL_BIN', 'C:/xampp/mysql/bin'))
HIDDEN = 0x08000000 if os.name == 'nt' else 0


def free_port():
    with socket.socket() as sock:
        sock.bind(('127.0.0.1', 0))
        return sock.getsockname()[1]


def wait_port(port, process):
    deadline = time.monotonic() + 25
    while time.monotonic() < deadline:
        if process.poll() is not None:
            raise RuntimeError('An isolated test server exited; see its local test log')
        try:
            with socket.create_connection(('127.0.0.1', port), .15):
                return
        except OSError:
            time.sleep(.1)
    raise RuntimeError('Isolated test server startup timed out')


def main():
    assert (SOURCE / 'inc/routes_movement.php').is_file(), 'Site integration is not present yet'
    run = ROOT / 'build-clangcl/tests/movement-site' / uuid.uuid4().hex
    site = run / 'public_html'
    datadir = run / 'mysql-data'
    temp = run / 'temp'
    for directory in [site, temp]:
        directory.mkdir(parents=True, exist_ok=True)
    # Use exactly the integrated PHP files, excluding all real config and uploaded content.
    for source in SOURCE.rglob('*.php'):
        relative = source.relative_to(SOURCE)
        if relative.as_posix() == 'config.php' or relative.parts[0] == 'uploads':
            continue
        target = site / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, target)
    db_port, web_port = free_port(), free_port()
    test_password = 'MovementFixture-' + uuid.uuid4().hex
    db_password = 'IsolatedRoot-' + uuid.uuid4().hex
    constants = dict(DB_HOST=f'127.0.0.1;port={db_port}', DB_NAME='movement_test', DB_USER='root',
        DB_PASS=db_password, AMPHS_SECURE=False, SITE_ORIGIN=f'http://127.0.0.1:{web_port}',
        TRUST_CLOUDFLARE=False, SMTP_HOST='', SMTP_PORT=25, SMTP_USER='', SMTP_PASS='',
        MAIL_FROM='fixture@example.invalid', MAIL_FROM_NAME='Test', INVITE_TTL_DAYS=7,
        SESSION_TTL_DAYS=7, RESET_TTL_MIN=30, ASSET_V='test')
    config = '<?php\n// Generated LOCAL TEST config. No production config has been copied.\n'
    for key, value in constants.items():
        config += f'define({json.dumps(key)}, {json.dumps(value)});\n'
    (site / 'config.php').write_text(config, encoding='utf-8')
    env = dict(os.environ, MYSQL_PWD=db_password, MOVEMENT_FIXTURE_PASSWORD=test_password)
    processes = []
    succeeded = False
    with ExitStack() as stack:
        install_log = stack.enter_context((run / 'mysql-install.log').open('w'))
        db_log = stack.enter_context((run / 'mysql.log').open('w'))
        php_log = stack.enter_context((run / 'php.log').open('w'))
        try:
            installed = subprocess.run([str(MYSQL_BIN / 'mysql_install_db.exe'), f'--datadir={datadir}',
                f'--password={db_password}', f'--port={db_port}', '--silent'],
                stdout=install_log, stderr=install_log, creationflags=HIDDEN, timeout=60)
            if installed.returncode:
                raise RuntimeError('Isolated MariaDB initialization failed; see mysql-install.log')
            db_process = subprocess.Popen([str(MYSQL_BIN / 'mysqld.exe'), '--no-defaults',
                f'--basedir={MYSQL_BIN.parent}', f'--datadir={datadir}', f'--port={db_port}',
                '--bind-address=127.0.0.1', '--innodb-buffer-pool-size=32M', '--innodb-log-file-size=4M',
                '--max-connections=12', '--skip-name-resolve', '--console'],
                stdout=db_log, stderr=db_log, creationflags=HIDDEN)
            processes.append(db_process)
            wait_port(db_port, db_process)

            def sql(statement):
                reply = subprocess.run([str(MYSQL_BIN / 'mysql.exe'), '--no-defaults', '--protocol=tcp',
                    '--host=127.0.0.1', f'--port={db_port}', '--user=root', '--batch', '--raw', '--skip-column-names'],
                    input=statement, text=True, capture_output=True, env=env, timeout=15, creationflags=HIDDEN)
                if reply.returncode:
                    raise RuntimeError('An isolated test SQL statement failed')
                return reply.stdout.strip()

            sql('CREATE DATABASE movement_test CHARACTER SET utf8mb4 COLLATE utf8mb4_unicode_ci;')
            php_process = subprocess.Popen([str(PHP), '-d', f'sys_temp_dir={temp}', '-d', f'upload_tmp_dir={temp}',
                '-d', 'display_errors=0', '-d', 'log_errors=1', '-d', 'post_max_size=212M', '-d', 'memory_limit=256M',
                '-S', f'127.0.0.1:{web_port}', '-t', str(site), str(site / 'index.php')],
                stdout=php_log, stderr=php_log, env=env, creationflags=HIDDEN)
            processes.append(php_process)
            wait_port(web_port, php_process)
            base = f'http://127.0.0.1:{web_port}'

            def request(path, body=None, token=None, opener=None, form=False):
                headers = {}
                if token:
                    headers['Authorization'] = 'Bearer ' + token
                encoded = None
                if body is not None:
                    headers['Content-Type'] = 'application/x-www-form-urlencoded' if form else 'application/json'
                    encoded = (urllib.parse.urlencode(body) if form else json.dumps(body)).encode()
                query = urllib.request.Request(base + path, encoded, headers)
                try:
                    response = (opener.open(query, timeout=15) if opener else urllib.request.urlopen(query, timeout=15))
                except urllib.error.HTTPError as error:
                    response = error
                with response:
                    raw = response.read()
                    content_type = response.headers.get('Content-Type', '')
                    parsed = json.loads(raw) if 'application/json' in content_type else raw.decode(errors='replace')
                    return response.code, parsed

            def movement(token, action, **values):
                return request('/api/movement.php', dict(version=1, action=action, **values), token)

            # First HTTP request goes through the actual index.php, schema installation and migration.
            assert movement(None, 'list', scope='mine')[0] == 401
            assert sql("USE movement_test; SHOW TABLES LIKE 'movement_records';") == 'movement_records'
            # Seed fixture identities with the site's actual password hashing implementation.
            seed = site / 'fixture-seed.php'
            seed.write_text('''<?php
require __DIR__.'/config.php'; require __DIR__.'/inc/db.php'; require __DIR__.'/inc/auth.php';
$hash=hash_password(getenv('MOVEMENT_FIXTURE_PASSWORD')); $now=now_ms();
foreach (['fixture_alice','fixture_bob'] as $name)
  q("INSERT INTO users(username,pass_hash,role,created_at,license_plan,license_expires_at)
     VALUES(?,?,'user',?,'premium',?)",[$name,$hash,$now,$now+86400000]);
''', encoding='utf-8')
            seeded = subprocess.run([str(PHP), str(seed)], env=env, capture_output=True, creationflags=HIDDEN, timeout=15)
            assert seeded.returncode == 0, 'Fixture account seeding failed'
            seed.unlink()  # Never leave this fixture helper as a web endpoint during tests.

            def login(name):
                code, body = request('/api/menu_login', dict(usuario=name, senha=test_password, hwid='12345678'))
                assert code == 200 and body.get('success') is True, 'Real menu_login failed'
                return body['token']

            alice, bob = login('fixture_alice'), login('fixture_bob')
            uid_a = int(sql("USE movement_test; SELECT id FROM users WHERE username='fixture_alice';"))
            uid_b = int(sql("USE movement_test; SELECT id FROM users WHERE username='fixture_bob';"))
            assert sql('USE movement_test; SELECT COUNT(*) FROM menu_tokens;') == '2'
            assert movement(alice, 'list', scope='mine')[1]['entries'] == []

            # Existing configurations continue through their original API and separate table.
            code, cfg = request('/api/cloud_config.php', dict(action='create', name='legacy-fixture',
                data='{"fixture":true}', is_public=0), alice)
            assert code == 200 and cfg['success'] is True
            cfg_id = cfg['id']
            before_users = sql('USE movement_test; SELECT id,username,pass_hash FROM users ORDER BY id;')
            before_cfg = sql('USE movement_test; SELECT id,user_id,name,data FROM cloud_configs ORDER BY id;')
            # Force the added migration path as an upgrade; existing tables and their contents stay intact.
            sql('USE movement_test; DROP TABLE movement_records;')
            for _ in range(3):
                assert movement(alice, 'list', scope='mine')[0] == 200
            assert sql('USE movement_test; SELECT id,username,pass_hash FROM users ORDER BY id;') == before_users
            assert sql('USE movement_test; SELECT id,user_id,name,data FROM cloud_configs ORDER BY id;') == before_cfg
            assert request('/api/cloud_config.php', dict(action='load_id', id=cfg_id), alice)[1]['config']['data'] == '{"fixture":true}'

            frame = dict(p=[0,0,0], v=[0,0,0], impulses=[0,0,0], angles=[0,0], move=[0,0,0],
                buttons=[0,0,0], flags=1, events=0, subticks=[[.2,2,True,0,0,0,0,127]])
            route = dict(version=1, id='site-test', name='Site route', map='de_mirage',
                gravity=800, tick_interval=1/64, frames=[frame])
            upload = dict(name='Site route', map='de_mirage', duration=1/64, is_public=False, data=json.dumps(route))
            code, created = movement(alice, 'create', **upload)
            assert code == 200 and created['success'] is True
            route_id = created['id']
            # Simulate response loss/restart: repeat create with the same local ID.
            assert movement(alice, 'create', **upload)[1]['id'] == route_id
            assert sql('USE movement_test; SELECT COUNT(*) FROM movement_records;') == '1'
            duplicate_other = movement(bob, 'create', **upload)[1]['id']
            assert duplicate_other != route_id
            assert movement(bob, 'delete', id=duplicate_other)[0] == 200
            assert movement(bob, 'list', scope='public')[1]['entries'] == []
            assert movement(bob, 'load', id=route_id)[0] == 404
            assert movement(bob, 'delete', id=route_id)[0] == 404
            assert movement(bob, 'visibility', id=route_id, is_public=True)[0] == 404
            assert movement(alice, 'visibility', id=route_id, is_public=True)[0] == 200
            assert movement(bob, 'list', scope='public', search='mirage')[1]['entries'][0]['owned'] is False
            assert json.loads(movement(bob, 'load', id=route_id)[1]['record']['data'])['name'] == 'Site route'
            assert movement(alice, 'visibility', id=route_id, is_public=False)[0] == 200
            assert movement(bob, 'load', id=route_id)[0] == 404
            malformed = dict(upload, duration=5)
            assert movement(alice, 'create', **malformed)[0] == 400

            # Both legacy and crouch-aware recordings use v1; preserve optional
            # prestate through the real front controller, database and download.
            for duck in [-1, 0, .35, 1]:
                frame['duck_amount'] = duck
                candidate = dict(upload, data=json.dumps(route))
                assert movement(alice, 'update', id=route_id, **candidate)[0] == 200
                loaded = movement(alice, 'load', id=route_id)[1]['record']['data']
                assert json.loads(loaded)['frames'][0]['duck_amount'] == duck
            for duck in [-2, -.5, 1.01, None, True, '1']:
                frame['duck_amount'] = duck
                candidate = dict(upload, data=json.dumps(route))
                assert movement(alice, 'update', id=route_id, **candidate)[0] == 400
            del frame['duck_amount']
            assert movement(alice, 'update', id=route_id, **upload)[0] == 200

            # Real browser login produces a real cookie session, then CSRF policy is exercised via index.php.
            jar = http.cookiejar.CookieJar()
            browser = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(jar))
            code, page = request('/login', opener=browser)
            assert code == 200 and isinstance(page, str)
            match = re.search(r'name="_csrf" value="([^"]+)"', page)
            assert match, 'Real login form did not expose its CSRF token'
            code, _ = request('/login', dict(username='fixture_alice', password=test_password,
                stay='1', _csrf=match.group(1)), opener=browser, form=True)
            assert code == 200 and any(cookie.name == 'amphs_session' for cookie in jar), 'Real cookie login failed'
            assert request('/api/movement.php', dict(version=1, action='list', scope='mine'), opener=browser)[0] == 401
            assert request('/api/movement.php', dict(version=1, action='list', scope='mine'), alice, browser)[0] == 200
            assert request('/logout', {}, opener=browser, form=True)[0] == 403, 'Unrelated CSRF guard was weakened'

            # Synchronization still authenticates and exchanges an empty but valid loadout.
            sync = dict(version=2, action='exchange', steam_id='76561198000000001', badge=True,
                roster=[], loadout=dict(ct={}, t={}, agents=dict(ct=0, t=0)))
            code, result = request('/api/synchronization.php', sync, alice)
            assert code == 200 and result['success'] is True and result['version'] == 2
            assert request('/api/synchronization.php', dict(version=2, action='leave', steam_id=sync['steam_id']), alice)[0] == 200

            # Real authentication rejects account changes immediately, even with a formerly valid token.
            sql(f'USE movement_test; UPDATE users SET banned=1 WHERE id={uid_b};')
            assert movement(bob, 'list', scope='mine')[0] == 401
            sql(f'USE movement_test; UPDATE users SET banned=0,license_expires_at=1 WHERE id={uid_b};')
            assert movement(bob, 'list', scope='mine')[0] == 401
            sql(f"USE movement_test; UPDATE users SET role='mod',license_plan='none' WHERE id={uid_b};")
            assert movement(bob, 'list', scope='mine')[0] == 200
            token_hash = hashlib.sha256(bob.encode()).hexdigest()
            sql(f"USE movement_test; UPDATE menu_tokens SET expires_at=1 WHERE token_hash='{token_hash}';")
            assert movement(bob, 'list', scope='mine')[0] == 401
            assert movement('invalid-fixture-token', 'list', scope='mine')[0] == 401
            assert movement(alice, 'delete', id=route_id)[0] == 200
            assert sql('USE movement_test; SELECT COUNT(*) FROM movement_records;') == '0'
            assert sql('USE movement_test; SELECT id,user_id,name,data FROM cloud_configs ORDER BY id;') == before_cfg
            succeeded = True
            print('Full-site integration passed: actual index.php, MySQL schema installation and repeated migration, '
                'real menu login and SHA256 Bearer auth, cookie login/CSRF isolation, private/public recordings, '
                'legacy configs, synchronization, revoked access, and unchanged existing records.')
        finally:
            # Shut down only the exact child processes created above, never any installed service.
            for process in reversed(processes):
                if process.poll() is None:
                    process.terminate()
                    try:
                        process.wait(timeout=8)
                    except subprocess.TimeoutExpired:
                        process.kill()
                        process.wait(timeout=5)
    if succeeded:
        # Keep every directory; remove only regenerable isolated database files to avoid repo weight.
        resolved_run = run.resolve()
        for location in [datadir, temp]:
            assert location.resolve().is_relative_to(resolved_run)
            for file in location.rglob('*'):
                if file.is_file() and not file.is_symlink():
                    file.unlink()
        (site / 'config.php').unlink()
        credential_stub = run / 'admin-credentials.txt'
        if credential_stub.exists():
            credential_stub.unlink()
        (run / 'result.txt').write_text('PASS: full-site HTTP + isolated MariaDB integration\n', encoding='utf-8')


if __name__ == '__main__':
    main()
