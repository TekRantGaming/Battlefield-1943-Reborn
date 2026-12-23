"""Checks of tools/stats_reset.py on made up accounts: there, a backend working on them, and back.

    python -I tools/test_stats_reset.py
"""
import hashlib
import json
import os
import random
import sqlite3
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', 'server'))
import careers as C  # noqa: E402

bad = 0


def check(what, ok, more=''):
    global bad
    bad += not ok
    print('%-78s %s' % (what, 'ok' if ok else 'FAILED %s' % (more,)))


def run(*args):
    p = subprocess.run([sys.executable, '-I', os.path.join(HERE, 'stats_reset.py'), *args], capture_output=True, text=True)
    return p.returncode, p.stdout + p.stderr


def files_of(folder):
    return {n: hashlib.sha256(open(os.path.join(folder, n), 'rb').read()).hexdigest() for n in sorted(os.listdir(folder))
            if os.path.isfile(os.path.join(folder, n))}


with tempfile.TemporaryDirectory() as tmp:
    data, kept = os.path.join(tmp, 'data'), os.path.join(tmp, 'kept')
    os.makedirs(data)
    r = random.Random(1943)
    accounts = [{'key': hashlib.sha256(b'%d' % i).hexdigest(), 'name': 'Tester%d' % i, 'created': 1, 'seen': 2, 'progress': p}
                for i, p in enumerate([{}, {'score': 5000, 'seconds': 60, 'captures': 2, 'stats': {'Kill': '3,30'}},
                                       {'score': 9, 'stats': {}, 'achievements': [1, 7]}] +
                                      [{'score': r.randint(1, 9 ** 6), 'achievements': r.sample(range(1, 21), r.randint(0, 9))}
                                       for _ in range(200)])]
    a, l, c = (os.path.join(data, n) for n in ('accounts.json', 'leaderboard.json', 'careers.db'))
    json.dump({'version': 1, 'accounts': accounts}, open(a, 'w', encoding='utf-8'))
    json.dump({'players': [1, 2, 3]}, open(l, 'w'))
    d = C.Careers(c)
    d.account(accounts[1]['key'], 'Tester1', True)
    d.put('s', 1, 'server', [{'key': accounts[1]['key'], 'kind': 'classic', 'add': {'kills': 3}}])
    named = ('--accounts', a, '--leaderboard', l, '--careers', c)
    before = files_of(data)
    code, out = run('look', *named)
    check('look counts and changes nothing', code == 0 and '203 accounts, 202 with old totals' in out and
          files_of(data)['accounts.json'] == before['accounts.json'], out)
    check('nobody is named', 'Tester' not in out and accounts[1]['key'] not in out)
    code, out = run('reset', *named, '--kept', kept)
    check('not while a backend has the careers open', code != 0 and 'in use' in out and not os.path.exists(kept), out)
    d.close()
    before = files_of(data)

    code, out = run('reset', *named, '--kept', kept)
    after = json.load(open(a, encoding='utf-8'))['accounts']
    check('the reset ran', code == 0, out)
    check('every account is there with its name and key', [(x['key'], x['name'], x['created']) for x in after] ==
          [(x['key'], x['name'], x['created']) for x in accounts])
    check('achievements stay, all else is gone', all(
        set(x['progress']) <= {'achievements'} and x['progress'].get('achievements', []) == (y['progress'].get('achievements') or [])
        for x, y in zip(after, accounts)))
    check('the old leaderboard and careers are gone', not os.path.exists(l) and not os.path.exists(c))
    check('nobody is named', 'Tester' not in out)
    code, out = run('reset', *named, '--kept', kept)
    check('a second reset does not write over the first copies', code != 0 and 'not empty' in out, out)

    d = C.Careers(c)     # the backend after the release
    d.account(accounts[2]['key'], 'Tester2', True)
    check('a new career starts at nothing', d.values(accounts[1]['key'], 'classic') == {})
    d.put('s', 1, 'server', [{'key': accounts[2]['key'], 'kind': 'reborn', 'add': {'kills': 1}}])
    d.close()

    code, out = run('back', '--kept', kept)
    check('the way back: every file as it was, byte for byte', code == 0 and files_of(data) == before, out)
    since = [n for n in os.listdir(kept) if n.startswith('since-')]
    check('what was made since is kept', len(since) == 1 and 'careers.db' in os.listdir(os.path.join(kept, since[0])))
    with open(os.path.join(kept, 'accounts.file'), 'a') as f:
        f.write(' ')
    code, out = run('back', '--kept', kept)
    check('a damaged copy is not put back', code != 0 and 'has changed' in out and files_of(data) == before, out)
print('ALL PASSED' if not bad else '%d FAILED' % bad)
sys.exit(bool(bad))
