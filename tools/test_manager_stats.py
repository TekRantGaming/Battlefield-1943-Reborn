"""The players' stats on the server manager's page and command line: backups and restore, with an official package's own main
backend (throwaway folder and key, loopback addresses of its own, no game, made up players).

    python -I tools/test_manager_stats.py            the checks
    python -I tools/test_manager_stats.py --serve 300   and the page stays there that many seconds, to look at (its address is printed)
"""
import http.client
import json
import os
import socket
import subprocess
import sys
import tempfile
import threading
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DATA = tempfile.mkdtemp(prefix='bf-managerstats-')
BIND = '127.0.0.177'
os.environ.update(BF_SERVER_DATA=DATA, BF_SERVER_ROOT=DATA, BF_SERVER_BACKEND_BIND=BIND, BF_SERVER_FEED='http://127.0.0.1:9/none',
                  BF_SERVER_NO_BROWSER='1')
sys.path.insert(0, os.path.join(ROOT, 'server'))
import careers as C  # noqa: E402
import manager  # noqa: E402

FAILS = []


def check(what, ok, detail=''):
    print('%s  %s%s' % ('PASS' if ok else 'FAIL', what, '' if ok else '   ' + str(detail)[:500]))
    if not ok:
        FAILS.append(what)


def call(port, token, path, data=None):
    c = http.client.HTTPConnection('127.0.0.1', port, timeout=60)
    c.request('GET' if data is None else 'POST', path, None if data is None else json.dumps(data),
              {'X-BF-Token': token, 'X-Requested-With': 'bf1943'})
    r = c.getresponse()
    out = r.status, json.loads(r.read() or b'{}')
    c.close()
    return out


def score():
    try:
        with socket.create_connection((BIND, manager.REGISTRY_PORT), 5) as s:
            s.sendall(b'{"op": "career_card", "set": "classic", "name": "Player 1"}\n')
            return json.loads(s.makefile('rb').readline()).get('values', {}).get('score', 0)
    except OSError:
        return None


def main():
    serve = int(sys.argv[2]) if sys.argv[1:2] == ['--serve'] else 0
    with open(os.path.join(DATA, 'package.json'), 'w') as f:
        json.dump({'official': True}, f)
    with open(os.path.join(DATA, 'official.key'), 'w') as f:
        f.write('07' * 32)   # nobody's
    keys = ['%064x' % (i + 1) for i in range(40)]
    with open(os.path.join(DATA, 'accounts.json'), 'w') as f:
        json.dump({'version': 1, 'accounts': [{'key': k, 'name': 'Player %d' % (i + 1), 'seen': 1} for i, k in enumerate(keys)]}, f)
    db = os.path.join(DATA, 'careers.db')
    c = C.Careers(db)
    for i, k in enumerate(keys):
        c.account(k, 'Player %d' % (i + 1), True)
        c.put('s', i + 1, 'server', [{'key': k, 'kind': 'classic', 'add': {'kills': 5, 'r_botkills': 20, 'sc_general': 250}}])
    c.close()
    m = manager.Manager()
    m.cfg['upnp'], m.cfg['version_gate'], m.cfg['stats_second'] = False, False, os.path.join(DATA, 'second disk')
    manager.Handler.manager = m
    server = manager.Server(('127.0.0.1', 0), manager.Handler)
    port = server.server_address[1]
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        m.ensure_backend()
        for _ in range(100):
            if score() is not None and call(port, m.token, '/api/stats')[1].get('backups'):
                break
            time.sleep(0.1)
        code, got = call(port, m.token, '/api/stats')
        check('a backup was made at the start, and shown', code == 200 and len(got['backups']) == 1 and got['backups'][0]['careers'] == 40, got)
        check('and a second copy', len(os.listdir(m.cfg['stats_second'])) == 1)
        check('no path in what the page gets', 'path' not in got['backups'][0])
        time.sleep(1.1)
        code, r = call(port, m.token, '/api/stats/backup', {})
        check('one more by hand', code == 200 and '-hand.zip' in r.get('text', ''), r)
        c = C.Careers(db)
        c.put('s', 100, 'server', [{'key': keys[0], 'kind': 'classic', 'add': {'sc_general': 300}}])
        c.close()
        check('a player earned more', score() == 550, score())
        pid = m.backend.pid
        time.sleep(1.1)
        code, r = call(port, m.token, '/api/stats/restore', {})
        check('the newest is back', code == 200 and r['text'].startswith('Restored: ') and score() == 250, (r, score()))
        check('the backend never stopped', m.backend.poll() is None and m.backend.pid == pid)
        list_ = call(port, m.token, '/api/stats')[1]['backups']
        before = [b for b in list_ if b['why'] == 'before']
        check('what was there is a backup too', len(before) == 1 and before[0]['score'] == 40 * 250 + 300, list_)
        time.sleep(1.1)
        code, r = call(port, m.token, '/api/stats/restore', {'name': before[0]['name']})
        check('and forward again, by its name', code == 200 and score() == 550, (r, score()))
        code, r = call(port, m.token, '/api/stats/restore', {'name': '../../x'})
        check('a name that is none: refused, in words', code == 400 and 'no backup' in r.get('error', '') and score() == 550, (code, r))
        if serve:
            manager.Handler.allowed = lambda self: True  # no sign in for a look at made up numbers
            print('http://127.0.0.1:%d/' % port, flush=True)
            time.sleep(serve)
    finally:
        manager.stop_process(m.backend)
        m.close_local_page()
        server.shutdown()
    print('%d failed' % len(FAILS))
    return 1 if FAILS else 0


if __name__ == '__main__':
    sys.exit(main())
