"""Pinned servers without the game (server/plasma.py Pinned, Registry.refresh_pinned; server/manager.py pin, unpin,
pinned): TekRantGaming pins an event's or a community night's server to the top of every game's browser for a while.

Everything on this PC's loopback: a backend of its own on 127.0.0.78 (registry 18250 on that address only; nothing of
another backend is touched) with a TEST official key made here (never the real one) and the pinned list in a data
folder of its own; two hosts (gmhost.py, no game behind them) on 127.0.0.79, an official one and a community one; a
manager of the official package (no servers of its own) asking the backend.

    python -I tools/test_pinned.py [--keep]   (--keep: leave the folder for a look; about a minute)
"""
import atexit
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PY = sys.executable
HOST = '127.0.0.78'
HOSTS = '127.0.0.79'
REG = 18250
NEW = {'version': '0.4.8.12', 'platform': 'windows', 'notice': 1}
FAILS = []


def check(what, ok, detail=''):
    print('%s  %s%s' % ('PASS' if ok else 'FAIL', what, '' if ok else '   ' + str(detail)[:600]), flush=True)
    if not ok:
        FAILS.append(what)


def ask(obj):
    s = socket.create_connection((HOST, REG), timeout=10)
    s.sendall((json.dumps(obj) + '\n').encode())
    line = s.makefile('rb').readline()
    s.close()
    return json.loads(line) if line else None


def listed():
    return {s['name']: s for s in ask(dict(NEW, op='list'))['servers']}


def wait_for(test, seconds):
    end = time.time() + seconds
    while time.time() < end:
        try:
            if test():
                return True
        except (OSError, ValueError, KeyError, TypeError):
            pass
        time.sleep(0.5)
    return False


def read(path):
    try:
        with open(path, encoding='utf-8', errors='replace') as f:
            return f.read()
    except OSError:
        return ''


def main():
    keep = '--keep' in sys.argv
    base = tempfile.mkdtemp(prefix='bf_pinned_')
    data = os.path.join(base, 'data')
    os.makedirs(os.path.join(data, 'logs'))
    with open(os.path.join(data, 'official.key'), 'wb') as f:
        f.write(os.urandom(32).hex().encode())  # a TEST key, made here
    pinned_file = os.path.join(data, 'pinned_servers.json')
    procs = []
    atexit.register(lambda: [p.kill() for p in procs if p.poll() is None])

    def start(args, out):
        p = subprocess.Popen(args, stdout=open(out, 'w'), stderr=subprocess.STDOUT, env=dict(os.environ),
                             creationflags=0x08000000 if os.name == 'nt' else 0)
        procs.append(p)
        return p

    backend_log = os.path.join(base, 'backend.log')
    start([PY, '-I', os.path.join(ROOT, 'server', 'plasma.py'), '--host', HOST, '--theater-host', HOST,
           '--log', backend_log, '--official-key-file', os.path.join(data, 'official.key'),
           '--pinned-file', pinned_file], os.path.join(base, 'backend.out'))
    check('the test backend answers', wait_for(lambda: ask({'op': 'list'}) is not None, 20))

    def host(tag, port, official=False):
        key_file = os.path.join(base, 'host_%s.key' % tag)
        with open(key_file, 'w') as f:
            f.write(os.urandom(32).hex())
        args = [PY, '-I', os.path.join(ROOT, 'server', 'gmhost.py'), '--backend', '%s:%d' % (HOST, REG),
                '--listen', '%s:%d' % (HOSTS, port), '--game-server', '%s:9' % HOSTS,
                '--name', 'Test %s' % tag, '--host-key-file', key_file, '--log', os.path.join(base, 'host_%s.log' % tag),
                '--status-file', os.path.join(base, 'status_%s.json' % tag)]
        if official:
            args += ['--official-key-file', os.path.join(data, 'official.key')]
        start(args, os.path.join(base, 'host_%s.out' % tag))

    host('official', 18871, official=True)
    host('community', 18872)
    check('both hosts registered', wait_for(lambda: {'Test official', 'Test community'} <= set(listed()), 40),
          [read(os.path.join(base, 'host_%s.log' % t))[-400:] for t in ('official', 'community')])

    s = listed()
    check('nothing pinned at first', not any(r.get('pinned') for r in s.values()), s)

    mgr_root = os.path.join(base, 'mgr')
    shutil.copytree(os.path.join(ROOT, 'server'), os.path.join(mgr_root, 'server'),
                    ignore=shutil.ignore_patterns('__pycache__'))
    with open(os.path.join(mgr_root, 'package.json'), 'w') as f:
        json.dump({'official': True}, f)
    with open(os.path.join(mgr_root, 'version.txt'), 'w') as f:
        f.write('0.4.8.12-test\n')
    menv = dict(os.environ, BF_SERVER_ROOT=mgr_root, BF_SERVER_DATA=data, BF_SERVER_BACKEND_BIND=HOST,
                BF_SERVER_NO_BROWSER='1', BF_SERVER_LOOPBACK_BASE='81')

    def mgr(*args):
        r = subprocess.run([PY, '-I', os.path.join(mgr_root, 'server', 'manager.py')] + list(args), env=menv,
                           capture_output=True, text=True, timeout=60)
        return (r.stdout + r.stderr).strip()

    out = mgr('pinned', '--all')
    check('manager.py pinned --all: none pinned, both servers with their game numbers',
          'No server is pinned' in out and 'Test official' in out and 'Test community' in out, out)
    out = mgr('pin', 'Test')
    check('pin "Test" matches two servers: refused, both named', 'matches 2 servers' in out and
          not os.path.exists(pinned_file), out)
    out = mgr('pin', 'Test community', '--until', '2001-01-01 10:00')
    check('an end in the past is refused', 'in the past' in out, out)

    out = mgr('pin', 'test COMMUNITY', '--note', 'Community night tonight, 8 pm UK', '--hours', '2')
    print('      ' + out)
    check('pin by the whole name (any case) writes the pinned list', 'Test community' in read(pinned_file), out)
    rows = json.loads(read(pinned_file) or '{}').get('servers', [])
    check('... by its host key and port, its end 2 hours on', len(rows) == 1 and len(rows[0].get('key', '')) == 64 and
          rows[0]['port'] == 18872 and abs(rows[0]['until'] - (time.time() + 7200)) < 120, rows)
    check('the list says it pinned within 10 s, with its line and end',
          wait_for(lambda: listed()['Test community'].get('pinned') is True, 10), listed().get('Test community'))
    c = listed()['Test community']
    check('... pin_note and pin_until', c.get('pin_note') == 'Community night tonight, 8 pm UK' and
          abs(c.get('pin_until', 0) - rows[0]['until']) < 2, c)
    check('the official server is not pinned', listed()['Test official'].get('pinned') is False, listed()['Test official'])
    found = ask(dict(NEW, op='find', address=HOSTS, port=18872))
    check('Direct connect (find) says pinned too', (found.get('server') or {}).get('pinned') is True, found)
    check('the backend log says so', 'pinned at the top of the browser: Community night' in read(backend_log))

    gid = str(listed()['Test official']['gid'])
    out = mgr('pin', gid, '--hours', '0.004')  # about 14 seconds
    check('pin by game number (the official one), a short pin', 'Test official' in out, out)
    check('both pinned', wait_for(lambda: all(r.get('pinned') for r in listed().values()), 10), listed())
    out = mgr('pinned')
    check('manager.py pinned: both shown, with their ends',
          out.count('shown, game') == 2 and 'left)' in out and 'Community night' in out, out)
    check('the short pin is over by itself', wait_for(lambda: listed()['Test official'].get('pinned') is False, 25),
          listed()['Test official'])
    check('... and said in the log', 'no longer pinned' in read(backend_log))
    check('the community one stays pinned', listed()['Test community'].get('pinned') is True)

    out = mgr('pin', 'community', '--note', 'Moved to Sunday', '--hours', '0')
    rows = json.loads(read(pinned_file) or '{}').get('servers', [])
    check('pinning it again replaces its pin (one row, no end, the over one dropped)',
          len(rows) == 1 and rows[0]['until'] == 0 and rows[0]['note'] == 'Moved to Sunday', (out, rows))
    check('the new line in the list', wait_for(lambda: listed()['Test community'].get('pin_note') == 'Moved to Sunday', 10))
    out = mgr('unpin', 'community')
    check('unpin by a part of its name', 'unpinned "Test community"' in out, out)
    check('back unpinned within 10 s', wait_for(lambda: listed()['Test community'].get('pinned') is False, 10))
    out = mgr('unpin', 'nothing like it')
    check('unpin of no pinned server is refused', 'No pinned server' in out, out)

    for p in procs:
        p.kill()
    print('\n%s (%s)' % ('ALL PASS' if not FAILS else '%d FAILED: %s' % (len(FAILS), ', '.join(FAILS)), base))
    if not keep:
        time.sleep(1)
        shutil.rmtree(base, ignore_errors=True)
    return 1 if FAILS else 0


if __name__ == '__main__':
    sys.exit(main())
