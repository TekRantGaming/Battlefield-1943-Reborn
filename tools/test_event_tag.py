"""The browser's event tags (18 Dec 2026) without the game: a local backend; a community server tagged Community event
(gmhost.py --event-tag community), one tagged Event, one running the Christmas event with no tag (its events.json), one
with both, and a plain one, all registering through server/gmhost.py. Then manager.py's side: server.json keeps a good
tag and drops a bad one, the host is started with --event-tag, and manager.py tag sets it in server.json.

Checks: each server's "event_tag" as its host said it ('' for none and for an unknown word); "christmas" follows the
events.json switch alone, whatever the tag; plasma.listing passes the tag; public() keeps it out of the older lists.

    python -I tools/test_event_tag.py
"""
import json
import os
import socket
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PY = sys.executable
REG = 18650  # ports apart from the usual ones and the other tests', so a running backend is not touched
FAILS = []


def run(args, log, env=None):
    return subprocess.Popen([PY, '-I'] + args, cwd=ROOT, stdout=open(log, 'w'), stderr=subprocess.STDOUT, env=env)


def ask(obj):
    with socket.create_connection(('127.0.0.1', REG), timeout=5) as s:
        s.sendall((json.dumps(obj) + '\n').encode())
        return json.loads(s.makefile().readline())


def check(what, ok, detail=''):
    print(('ok    ' if ok else 'FAIL  ') + what + ('' if ok else '   ' + str(detail)[:300]))
    if not ok:
        FAILS.append(what)


def listed():
    return {s['name']: s for s in ask({'op': 'list'})['servers']}


def wait_for(test, seconds=20):
    end = time.time() + seconds
    while time.time() < end:
        names = listed()
        if test(names):
            return names
        time.sleep(1)
    return listed()


def main():
    tmp = tempfile.mkdtemp(prefix='bfeventtag_')
    env = dict(os.environ, BF_FILL_FIRST='0')
    env.pop('BF_COMMUNITY_EVENTS', None)
    procs = [run(['server/plasma.py', '--host', '127.0.0.1', '--port', '18641', '--theater-port', '18646',
                  '--registry-port', str(REG), '--log', os.path.join(tmp, 'plasma.log')], os.path.join(tmp, 'p.out'), env)]
    time.sleep(1.5)
    xmas = os.path.join(tmp, 'xmas.json')
    with open(xmas, 'w', encoding='utf-8') as f:
        json.dump({'christmas': True}, f)
    ctf = os.path.join(tmp, 'ctf.json')
    with open(ctf, 'w', encoding='utf-8') as f:
        json.dump({'ctf': True}, f)  # Capture the Flag alone: no Christmas look, so no Christmas chip
    servers = [('Community CTF night', 18660, ['--event', 'reborn_ops', '--event-tag', 'community', '--events-file', ctf]),
               ('Tagged Event', 18661, ['--event-tag', 'event']),
               ('Christmas untagged', 18662, ['--event', 'reborn_ops', '--events-file', xmas]),
               ('Christmas and Community', 18663, ['--event', 'reborn_ops', '--events-file', xmas, '--event-tag', 'community']),
               ('Plain', 18664, [])]
    for name, port, extra in servers:
        procs.append(run(['server/gmhost.py', '--backend', '127.0.0.1:%d' % REG, '--listen', '127.0.0.1:%d' % port,
                          '--game-server', '127.0.0.1:1', '--name', name] + extra, os.path.join(tmp, 'h%d.out' % port)))
    try:
        names = wait_for(lambda n: len(n) >= 5 and (n.get('Christmas untagged') or {}).get('christmas') is True and
                         (n.get('Christmas and Community') or {}).get('christmas') is True)
        get = lambda name: names.get(name) or {}
        check('a Community event tag is listed', get('Community CTF night').get('event_tag') == 'community', get('Community CTF night'))
        check('... and a CTF server without "christmas" is not the Christmas event',
              get('Community CTF night').get('christmas') is False, get('Community CTF night'))
        check('an Event tag is listed', get('Tagged Event').get('event_tag') == 'event', get('Tagged Event'))
        check('the Christmas event with no tag: christmas, no tag',
              get('Christmas untagged').get('christmas') is True and get('Christmas untagged').get('event_tag') == '',
              get('Christmas untagged'))
        check('both said: both listed (the game shows the owner\'s tag)',
              get('Christmas and Community').get('christmas') is True and get('Christmas and Community').get('event_tag') == 'community',
              get('Christmas and Community'))
        check('a plain server: no tag, no event', get('Plain').get('event_tag') == '' and get('Plain').get('christmas') is False,
              get('Plain'))
        bad = subprocess.run([PY, '-I', 'server/gmhost.py', '--event-tag', 'party', '--name', 'x'], cwd=ROOT,
                             capture_output=True, text=True, timeout=30)
        check('the host refuses an unknown tag', bad.returncode != 0 and 'event-tag' in bad.stderr, bad.stderr[-200:])
    finally:
        for p in procs:
            p.kill()
    sys.path.insert(0, os.path.join(ROOT, 'server'))
    import plasma
    g = {'GID': 1, 'N': 'x', 'I': '127.0.0.1', 'P': 18300, 'AP': 0, 'MAX-PLAYERS': 32, 'event_tag': 'community'}
    check('listing passes the tag', plasma.listing(g).get('event_tag') == 'community')
    check('public() leaves it out (the older lists)', 'event_tag' not in plasma.public(g))
    check('a hidden server never shows its tag', plasma.listing(dict(g, hidden='not an official build')).get('event_tag') == '')
    check('no tag: listed as ""', plasma.listing({k: v for k, v in g.items() if k != 'event_tag'}).get('event_tag') == '')

    # manager.py: server.json, the host's arguments and manager.py tag, in a data folder of the test's own.
    data = os.path.join(tmp, 'data')
    os.makedirs(data)
    with open(os.path.join(data, 'server.json'), 'w', encoding='utf-8') as f:
        json.dump({'servers': [{'name': 'A', 'event_tag': 'community'}, {'name': 'B', 'event_tag': 'party'},
                               {'name': 'C'}]}, f)
    os.environ['BF_SERVER_DATA'] = data
    import manager
    cfg = manager.load_config()
    tags = [s['event_tag'] for s in cfg['servers']]
    check('server.json keeps a good tag, drops a bad one, defaults to none', tags == ['community', '', ''], tags)
    out = subprocess.run([PY, '-I', 'server/manager.py', 'tag', '3', 'event'], cwd=ROOT, capture_output=True, text=True,
                         timeout=60, env=dict(os.environ, BF_SERVER_DATA=data))
    saved = json.load(open(os.path.join(data, 'server.json'), encoding='utf-8'))
    check('manager.py tag 3 event: saved in server.json', [s.get('event_tag') for s in saved['servers']] ==
          ['community', '', 'event'], (out.stdout + out.stderr)[-300:])
    check('... and it says so', 'tagged Event' in out.stdout, out.stdout + out.stderr)
    out = subprocess.run([PY, '-I', 'server/manager.py', 'tag', '1', 'none'], cwd=ROOT, capture_output=True, text=True,
                         timeout=60, env=dict(os.environ, BF_SERVER_DATA=data))
    saved = json.load(open(os.path.join(data, 'server.json'), encoding='utf-8'))
    check('manager.py tag 1 none: taken off', saved['servers'][0].get('event_tag') == '', out.stdout + out.stderr)
    src = open(os.path.join(ROOT, 'server', 'manager.py'), encoding='utf-8').read()
    check('the host is started with --event-tag', "host += ['--event-tag', s['event_tag']]" in src)
    print('plasma log:', os.path.join(tmp, 'plasma.log'))
    sys.exit(1 if FAILS else 0)


if __name__ == '__main__':
    main()
