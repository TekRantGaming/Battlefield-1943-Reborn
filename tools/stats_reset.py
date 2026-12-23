"""The reset of every player's stats for 0.4.8.13, with a way back (TekRantGaming, 21 Dec 2026: "achievements can be
retained, but everything else will be reset"). Run it on the backend's machine while the backend is STOPPED, at the release.

    python -I tools/stats_reset.py look  --accounts accounts.json [--leaderboard leaderboard.json] [--careers careers.db]
    python -I tools/stats_reset.py reset --accounts ... --leaderboard ... --careers ... --kept <folder>
    python -I tools/stats_reset.py back  --kept <folder>

look    counts what is there; changes nothing.
reset   copies every file named into <folder> (new or empty) and checks the copies, then: the accounts keep their names, their
        codes' keys and their achievements, and lose the old totals (score, time, captures, counters); the old leaderboard file and
        the careers (from tests before the release) are taken away, so the backend starts new ones.
back    puts every file back exactly as it was, and takes away what the backend made since. Checks both sides.

It prints numbers only, never a name or a key. What players see of it on their own PC is the game's part: 0.4.8.13 erases the
old totals there once (game_menu.cpp, "career_begun") and no version reads old totals from an account any more.
tools/test_stats_reset.py runs the whole way there and back on made up accounts.
"""
import argparse
import hashlib
import json
import os
import shutil
import sqlite3
import sys
import time

NOTE = 'stats_reset.json'
SIDES = ('', '-wal', '-shm')


def digest(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for part in iter(lambda: f.read(1 << 20), b''):
            h.update(part)
    return h.hexdigest()


def write(path, text):
    with open(path + '.tmp', 'w', encoding='utf-8') as f:
        f.write(text)
        f.flush()
        os.fsync(f.fileno())
    os.replace(path + '.tmp', path)


def read_accounts(path):
    with open(path, encoding='utf-8') as f:
        data = json.load(f)
    if not isinstance(data, dict) or not isinstance(data.get('accounts'), list):
        raise SystemExit('%s is not an accounts file' % path)
    return data


def cleared(data):
    """The accounts with only their achievements left of their progress."""
    out = dict(data, accounts=[])
    for a in data['accounts']:
        p = a.get('progress') if isinstance(a.get('progress'), dict) else {}
        out['accounts'].append(dict(a, progress={'achievements': p['achievements']} if p.get('achievements') else {}))
    return out


def told(data):
    ps = [a.get('progress') or {} for a in data['accounts']]
    return '%d accounts, %d with old totals, %d with achievements (%d in all)' % (
        len(ps), sum(any(p.get(k) for k in ('score', 'seconds', 'captures', 'stats')) for p in ps),
        sum(bool(p.get('achievements')) for p in ps), sum(len(p.get('achievements') or ()) for p in ps))


def running(files):
    """True when the careers file is in use (the backend is running)."""
    path = files.get('careers')
    if not path or not os.path.exists(path):
        return False
    db = sqlite3.connect(path, timeout=1)
    try:
        db.execute('pragma locking_mode=exclusive')
        db.execute('begin exclusive')
        db.execute('commit')
        return False
    except sqlite3.OperationalError:
        return True
    finally:
        db.close()


def started_over(careers):
    return os.path.join(os.path.dirname(os.path.abspath(careers)), 'stats-backups', 'started-over.json')


def look(files):
    if files.get('accounts'):
        print('accounts:     ' + told(read_accounts(files['accounts'])))
    path = files.get('leaderboard')
    if path:
        print('leaderboard:  ' + ('%d KB' % (os.path.getsize(path) // 1024) if os.path.exists(path) else 'none'))
    path = files.get('careers')
    if path and os.path.exists(path):
        db = sqlite3.connect('file:%s?mode=ro' % path.replace('\\', '/'), uri=True)
        print('careers:      %d accounts, %d careers, %d claims' % tuple(
            db.execute('select count(*) from ' + t).fetchone()[0] for t in ('account', "career where period='all'", 'claim')))
        db.close()
    elif path:
        print('careers:      none yet')


def reset(files, kept):
    if running(files):
        raise SystemExit('the careers file is in use: stop the backend first')
    if os.path.isdir(kept) and os.listdir(kept):
        raise SystemExit('%s is not empty: a folder of its own for each reset' % kept)
    before = read_accounts(files['accounts'])
    os.makedirs(kept, exist_ok=True)
    note = {'at': int(time.time()), 'files': []}
    for what, path in files.items():
        for side in SIDES if what == 'careers' else ('',):
            entry = {'what': what, 'path': os.path.abspath(path + side), 'copy': '', 'sha256': ''}
            if os.path.exists(path + side):
                entry['copy'] = what + (side or '.file')
                shutil.copy2(path + side, os.path.join(kept, entry['copy']))
                entry['sha256'] = digest(path + side)
                if digest(os.path.join(kept, entry['copy'])) != entry['sha256']:
                    raise SystemExit('the copy of %s is not the same: nothing was changed' % what)
            note['files'].append(entry)
    write(os.path.join(kept, NOTE), json.dumps(note, indent=1))
    after = cleared(before)
    write(files['accounts'], json.dumps(after))
    again = read_accounts(files['accounts'])
    same = [{k: v for k, v in a.items() if k != 'progress'} for a in before['accounts']] == \
           [{k: v for k, v in a.items() if k != 'progress'} for a in again['accounts']]
    if not same or told(again).split('totals, ')[1] != told(before).split('totals, ')[1]:
        raise SystemExit('the accounts did not come out as they should: run "back --kept %s"' % kept)
    for e in note['files']:
        if e['what'] != 'accounts' and os.path.exists(e['path']):
            os.remove(e['path'])
    if files.get('careers'):  # a backup from before is not put back by the backend itself (server/career_backup.py)
        path = started_over(files['careers'])
        os.makedirs(os.path.dirname(path), exist_ok=True)
        write(path, json.dumps({'at': int(time.time()) + 1}))
    print('before:  ' + told(before))
    print('after:   ' + told(again))
    print('kept in %s: %d files. The way back: stats_reset.py back --kept <that folder>' % (kept, sum(bool(e['copy']) for e in note['files'])))


def back(kept):
    with open(os.path.join(kept, NOTE), encoding='utf-8') as f:
        note = json.load(f)
    for e in note['files']:
        if e['copy'] and digest(os.path.join(kept, e['copy'])) != e['sha256']:
            raise SystemExit('the kept copy of %s has changed: nothing was put back' % e['what'])
    careers = [e['path'] for e in note['files'] if e['what'] == 'careers']
    if careers and running({'careers': careers[0]}):
        raise SystemExit('the careers file is in use: stop the backend first')
    # What the backend made since the reset is kept beside, not thrown away.
    since = os.path.join(kept, 'since-%d' % int(time.time()))
    os.makedirs(since)
    for e in note['files']:
        if os.path.exists(e['path']):
            shutil.move(e['path'], os.path.join(since, os.path.basename(e['path'])))
        if e['copy']:
            shutil.copy2(os.path.join(kept, e['copy']), e['path'])
            if digest(e['path']) != e['sha256']:
                raise SystemExit('%s did not come back whole' % e['what'])
    if careers and os.path.exists(started_over(careers[0])):
        os.remove(started_over(careers[0]))
    print('%d files are back as they were; what was made since is in %s' % (sum(bool(e['copy']) for e in note['files']), since))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('do', choices=('look', 'reset', 'back'))
    for name in ('accounts', 'leaderboard', 'careers', 'kept'):
        ap.add_argument('--' + name, default='')
    a = ap.parse_args()
    files = {k: getattr(a, k) for k in ('accounts', 'leaderboard', 'careers') if getattr(a, k)}
    if a.do == 'back':
        if not a.kept:
            ap.error('back needs --kept')
        return back(a.kept)
    if not files.get('accounts'):
        ap.error('--accounts is needed')
    if a.do == 'look':
        return look(files)
    if not a.kept:
        ap.error('reset needs --kept')
    reset(files, a.kept)


if __name__ == '__main__':
    sys.exit(main())
