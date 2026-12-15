"""The Christmas Event card's listing (15 Dec 2026) without the game: a local backend with an official key; an official
Reborn Operations server with the Christmas event on (its events.json), an official one without it, and a community
server whose events.json says Christmas too, all registering through server/gmhost.py.

Checks: the event server is listed with "christmas" true and still "event" "reborn_ops" (an older game lists it as
before); the plain official server is not; a community server's is listed too since 0.4.8.11 (plasma.COMMUNITY_EVENTS on
by default; BF_COMMUNITY_EVENTS=0 ignores it), and never a hidden one's;
the event switched off in events.json takes the server off the card within a status or two, and on again; fill_first
groups the event servers apart from Reborn Operations; christmas_said.

    python -I tools/test_christmas_listing.py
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
REG = 18550  # ports apart from the usual ones and test_registry.py's, so a running backend is not touched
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


def wait_for(what, test, seconds=20):
    end = time.time() + seconds
    while time.time() < end:
        names = listed()
        if test(names):
            return names
        time.sleep(1)
    return listed()


def events(path, on):
    with open(path, 'w', encoding='utf-8') as f:
        json.dump({'christmas': on}, f)
    os.utime(path, (time.time() + 1, time.time() + 1))  # a new stamp even within the clock's step


def main():
    tmp = tempfile.mkdtemp(prefix='bfxmaslist_')
    key = os.path.join(tmp, 'official.key')
    open(key, 'w').write(os.urandom(32).hex())
    env = dict(os.environ, BF_FILL_FIRST='0')  # every server listed: fill_first is checked on its own below
    env.pop('BF_COMMUNITY_EVENTS', None)
    procs = [run(['server/plasma.py', '--host', '127.0.0.1', '--port', '18541', '--theater-port', '18546',
                  '--registry-port', str(REG), '--official-key-file', key, '--log', os.path.join(tmp, 'plasma.log')],
                 os.path.join(tmp, 'p.out'), env)]
    time.sleep(1.5)
    ev_event, ev_community = os.path.join(tmp, 'event.json'), os.path.join(tmp, 'community.json')
    events(ev_event, True)
    events(ev_community, True)
    servers = [('Christmas Event', 18560, ['--official-key-file', key, '--event', 'reborn_ops', '--events-file', ev_event]),
               ('Reborn official', 18561, ['--official-key-file', key, '--event', 'reborn_ops']),
               ('Community claims Christmas', 18562, ['--event', 'reborn_ops', '--events-file', ev_community])]
    for name, port, extra in servers:
        procs.append(run(['server/gmhost.py', '--backend', '127.0.0.1:%d' % REG, '--listen', '127.0.0.1:%d' % port,
                          '--game-server', '127.0.0.1:1', '--name', name] + extra, os.path.join(tmp, 'h%d.out' % port)))
    try:
        names = wait_for('the event listed', lambda n: (n.get('Christmas Event') or {}).get('christmas') is True)
        ev = names.get('Christmas Event', {})
        check('the official event server is listed as the Christmas Event', ev.get('christmas') is True, ev)
        check('... still as Reborn Operations for an older game ("event")', ev.get('event') == 'reborn_ops', ev)
        check('the official server without the event is not', (names.get('Reborn official') or {}).get('christmas') is False,
              names.get('Reborn official'))
        names = wait_for('the community event listed', lambda n: (n.get('Community claims Christmas') or {}).get('christmas') is True)
        check('a community server running the event is listed as the Christmas Event too (0.4.8.11)',
              (names.get('Community claims Christmas') or {}).get('christmas') is True, names.get('Community claims Christmas'))
        events(ev_event, False)
        names = wait_for('the event off', lambda n: (n.get('Christmas Event') or {}).get('christmas') is False)
        check('events.json switched off: off the card', (names.get('Christmas Event') or {}).get('christmas') is False,
              names.get('Christmas Event'))
        events(ev_event, True)
        names = wait_for('the event on', lambda n: (n.get('Christmas Event') or {}).get('christmas') is True)
        check('switched on again: back on the card', (names.get('Christmas Event') or {}).get('christmas') is True,
              names.get('Christmas Event'))
        log = open(os.path.join(tmp, 'plasma.log'), encoding='utf-8', errors='replace').read()
        check('the backend notes the change', 'the Christmas event is off' in log and 'the Christmas event is on' in log)
    finally:
        for p in procs:
            p.kill()
    sys.path.insert(0, os.path.join(ROOT, 'server'))
    import plasma
    check('christmas_said: not said by an older host', plasma.christmas_said({}, True) is None)
    check('christmas_said: an official server\'s', plasma.christmas_said({'christmas': True}, True) is True)
    check('christmas_said: a community server\'s (COMMUNITY_EVENTS on by default since 0.4.8.11)',
          plasma.COMMUNITY_EVENTS is True and plasma.christmas_said({'christmas': True}, False) is True)
    plasma.COMMUNITY_EVENTS = False
    check('christmas_said: a community server\'s ignored with BF_COMMUNITY_EVENTS=0',
          plasma.christmas_said({'christmas': True}, False) is False)
    plasma.COMMUNITY_EVENTS = True
    g = {'GID': 1, 'N': 'x', 'I': '127.0.0.1', 'P': 18300, 'AP': 0, 'MAX-PLAYERS': 32, 'christmas': True}
    check('a checked community server running the event: listed so', plasma.listing(g).get('christmas') is True)
    g['hidden'] = 'not an official build'
    check('a hidden server is never said to run the event', plasma.listing(g).get('christmas') is False)
    os.environ.pop('BF_FILL_FIRST', None)
    row = lambda gid, name, players, christmas: {'gid': gid, 'name': name, 'players': players, 'max_players': 64,
                                                 'official': True, 'event': 'reborn_ops', 'christmas': christmas,
                                                 'region': ''}
    rows = [row('1', 'Reborn A', 0, False), row('2', 'Reborn B', 0, False), row('3', 'Christmas', 0, True)]
    kept = [r['name'] for r in plasma.fill_first(rows)]
    check('fill_first: the empty event server is kept beside an empty Reborn one (its own kind)',
          'Christmas' in kept and kept.count('Reborn A') + kept.count('Reborn B') == 1, kept)
    print('plasma log:', os.path.join(tmp, 'plasma.log'))
    sys.exit(1 if FAILS else 0)


if __name__ == '__main__':
    main()
