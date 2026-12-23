"""Backups of the players' stats, and the way back (docs/STATS.md, "Storage, backups and restore").

TekRantGaming, 22 Dec 2026: "we should probably set up some sort of backup for that database ... We should also have the
functionality to do a restore, an easy restore, built in."

On the backend's machine, while the backend runs or not (or on the server manager's Network page, "Player stats"):
    python -I server/career_backup.py <careers.db> list               every backup, the newest first
    python -I server/career_backup.py <careers.db> make               one more, now
    python -I server/career_backup.py <careers.db> check              every backup opened and checked
    python -I server/career_backup.py <careers.db> restore            back to the newest good one
    python -I server/career_backup.py <careers.db> restore <name>     back to that one
    --accounts accounts.json    a backup holds this file too (protected names and their keys)
    --second <folder>           where a second copy of every backup is
    --accounts-too              restore: the accounts as well (only with the backend stopped; names protected since are lost)

The backend makes one at its start and every hour. Each is one zip in "stats-backups" beside the database: a whole copy of the
database, the accounts file, and a note with their sizes, checksums and counts. A copy is read back and checked before it counts
as made. Kept: every one of the last 2 days, one a day for 30 days, one a week for 12 weeks.

Nothing is ever thrown away by a restore: what was there is backed up first ("before"), or, when it is damaged, moved aside as
careers.db.damaged-<time>. A database that is damaged or gone when the backend starts, or found damaged by the hourly backup, is
put back from the newest good backup by itself, and the log says so. A running backend does the restore itself, on a request file
in the backups' folder: nobody is disconnected.
"""
import argparse
import datetime
import hashlib
import json
import os
import re
import shutil
import sqlite3
import sys
import time
import zipfile

FOLDER = 'stats-backups'             # beside careers.db; another database's (tests) begins with its name
NAME = re.compile(r'stats-(\d{8}-\d{6})-(auto|hand|before)\.zip')
EVERY = 3600
ALL_FOR, DAILY_FOR, WEEKLY_FOR = 2 * 86400, 30 * 86400, 84 * 86400
ALWAYS = 24                       # the newest ones are kept however old they look (a wrong clock)
STARTED_OVER = 'started-over.json'  # tools/stats_reset.py: what is older is not put back by itself
REQUEST, ANSWER = 'restore.request', 'restore.answer'
SIDES = ('-wal', '-shm')


class Bad(Exception):
    """A backup that can't be used, or a restore that did not happen; its text is for people."""


def digest(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for part in iter(lambda: f.read(1 << 20), b''):
            h.update(part)
    return h.hexdigest()


def write(path, data):
    with open(path + '.tmp', 'w', encoding='utf-8') as f:
        json.dump(data, f)
        f.flush()
        os.fsync(f.fileno())
    os.replace(path + '.tmp', path)


def read(path):
    try:
        with open(path, encoding='utf-8') as f:
            data = json.load(f)
        return data if isinstance(data, dict) else None
    except (OSError, ValueError):
        return None


def remove(*paths):
    for p in paths:
        try:
            os.remove(p)
        except OSError:
            pass


def damage(path):
    """What is wrong with a database file, or ''. A busy file or a failing disk is not damage: that raises."""
    db = sqlite3.connect(path, timeout=30)
    try:
        found = db.execute('pragma integrity_check(1)').fetchone()[0]
        if found != 'ok':
            return str(found)[:200]
        db.execute('select count(*) from account').fetchone()
        return ''
    except sqlite3.DatabaseError as e:
        if any(w in str(e) for w in ('malformed', 'not a database', 'no such table')):
            return str(e)
        raise
    finally:
        db.close()


def accounts_good(path):
    data = read(path)
    return data is not None and isinstance(data.get('accounts'), list)


def in_use(path):
    """True while the backend has the database open."""
    if not os.path.exists(path):
        return False
    db = sqlite3.connect(path, timeout=1)
    try:
        db.execute('pragma locking_mode=exclusive')
        db.execute('begin exclusive')
        db.execute('commit')
        return False
    except sqlite3.OperationalError:
        return True
    except sqlite3.DatabaseError:   # damaged: nobody can say; the swap itself fails while it is open
        return False
    finally:
        db.close()


class Vault:
    def __init__(self, careers, accounts='', second='', note=lambda text: None, clock=time.time):
        self.careers, self.accounts, self.second = os.path.abspath(careers), accounts, second
        stem = os.path.splitext(os.path.basename(self.careers))[0]
        self.folder = os.path.join(os.path.dirname(self.careers), FOLDER if stem == 'careers' else stem + '-' + FOLDER)
        self.note, self.clock = note, clock

    def stamp(self):
        return time.strftime('%Y%m%d-%H%M%S', time.gmtime(self.clock()))

    # ---- making one
    def make(self, why='auto'):
        """A checked backup of what is there now. Returns its name; raises Bad (nothing old is deleted then)."""
        os.makedirs(self.folder, exist_ok=True)
        name = 'stats-%s-%s.zip' % (self.stamp(), why)
        copy, tmp = os.path.join(self.folder, 'copy.tmp'), os.path.join(self.folder, name + '.tmp')
        remove(copy, tmp)
        try:
            if not os.path.exists(self.careers):
                raise Bad('there is no %s' % self.careers)
            src, dst = sqlite3.connect(self.careers, timeout=30), sqlite3.connect(copy)
            try:
                src.backup(dst)                       # one moment of it, whatever is counted meanwhile
                dst.execute('pragma journal_mode=delete')
            finally:
                src.close()
                dst.close()
            wrong = damage(copy)
            if wrong:
                raise Bad('the copy is not whole: ' + wrong)
            info = {'at': int(self.clock()), 'why': why, 'files': {}}
            info.update(self.counts(copy))
            parts = {'careers.db': copy}
            if self.accounts and accounts_good(self.accounts):
                parts['accounts.json'] = self.accounts
            with zipfile.ZipFile(tmp, 'w', zipfile.ZIP_DEFLATED) as z:
                for part, path in parts.items():
                    with open(path, 'rb') as f:
                        data = f.read()
                    info['files'][part] = {'size': len(data), 'sha256': hashlib.sha256(data).hexdigest()}
                    z.writestr(part, data)
                z.writestr('note.json', json.dumps(info))
            self.check(tmp)
            os.replace(tmp, os.path.join(self.folder, name))
        except (OSError, sqlite3.Error, zipfile.BadZipFile) as e:
            raise Bad('%s: %s' % (type(e).__name__, e))
        finally:
            remove(copy, tmp)
        if self.second:
            try:
                os.makedirs(self.second, exist_ok=True)
                there = os.path.join(self.second, name)
                shutil.copyfile(os.path.join(self.folder, name), there + '.tmp')
                if digest(there + '.tmp') != digest(os.path.join(self.folder, name)):
                    raise OSError('the copy is not the same')
                os.replace(there + '.tmp', there)
                self.prune(self.second)
            except OSError as e:
                self.note('careers: THE SECOND COPY OF THE BACKUP FAILED (%s): %s' % (self.second, e))
        self.prune(self.folder)
        return name

    @staticmethod
    def counts(path):
        db = sqlite3.connect(path)
        try:
            one = lambda sql: db.execute(sql).fetchone()[0]
            return {'players': one('select count(*) from account where kept'),
                    'careers': one("select count(*) from career where period='all'"),
                    'score': int(one("select coalesce(sum(score), 0) from career where period='all'"))}
        finally:
            db.close()

    def check(self, path):
        """The note of a good backup; raises Bad for any other."""
        try:
            with zipfile.ZipFile(path) as z:
                info = json.loads(z.read('note.json'))
                for part, want in info['files'].items():
                    h, size = hashlib.sha256(), 0
                    with z.open(part) as f:
                        for data in iter(lambda: f.read(1 << 20), b''):
                            h.update(data)
                            size += len(data)
                    if size != want['size'] or h.hexdigest() != want['sha256']:
                        raise Bad('%s in it is not what was put in' % part)
                if 'careers.db' not in info['files']:
                    raise Bad('there is no database in it')
                return info
        except Bad:
            raise
        except Exception as e:  # a zip can be broken in many ways
            raise Bad('%s: %s' % (type(e).__name__, e))

    # ---- what there is
    def list(self):
        """Every backup, the newest first: {"name", "path", "at", "why", "size", "players", "careers", "score"}."""
        out = {}
        for folder in (self.second, self.folder):  # (one in both places: the first folder's)
            for name in os.listdir(folder) if folder and os.path.isdir(folder) else ():
                m = NAME.fullmatch(name)
                if not m:
                    continue
                path = os.path.join(folder, name)
                try:
                    at = datetime.datetime.strptime(m.group(1), '%Y%m%d-%H%M%S').replace(tzinfo=datetime.timezone.utc).timestamp()
                    b = {'name': name, 'path': path, 'at': int(at), 'why': m.group(2), 'size': os.path.getsize(path)}
                    with zipfile.ZipFile(path) as z:
                        info = json.loads(z.read('note.json'))
                    b.update({k: int(info[k]) for k in ('players', 'careers', 'score')})
                except Exception:
                    if name in out:
                        continue  # the second copy is readable
                    b = {'name': name, 'path': path, 'at': 0, 'why': 'broken', 'size': 0, 'players': 0, 'careers': 0, 'score': 0}
                out[name] = b
        return sorted(out.values(), key=lambda b: b['name'], reverse=True)

    def prune(self, folder):
        now, seen, newer = self.clock(), set(), None
        for i, b in enumerate(Vault(os.path.join(folder, 'x'), second=folder).list()):
            age = now - b['at']
            t = time.gmtime(b['at'])
            slot = None if age < ALL_FOR or b['why'] in ('hand', 'before') else ('day', time.strftime('%Y%j', t)) if age < DAILY_FOR else \
                ('week', time.strftime('%G%V', t))
            lost = newer and newer['careers'] < b['careers'] / 2  # the last one before most of it went: kept
            newer = b
            if i < ALWAYS or b['why'] == 'broken' or (age < WEEKLY_FOR and (slot is None or slot not in seen or lost)):
                seen.add(slot)
                continue
            remove(b['path'])

    def good(self):
        """The newest backup that is whole, made since the last start over: (its entry, its note). Never one of what a restore
        put away ("before"): somebody did not want that; back to it only by its name."""
        since = (read(os.path.join(self.folder, STARTED_OVER)) or {}).get('at', 0)
        for b in self.list():
            if b['why'] in ('broken', 'before') or b['at'] < since:
                continue
            try:
                return b, self.check(b['path'])
            except Bad as e:
                self.note('careers: the backup %s is passed over: %s' % (b['name'], e))
        return None, None

    # ---- the way back
    def restore(self, name='', accounts_too=False, close=lambda: None):
        """The database (and the accounts) as in a backup, the newest good one without a name. The file must not be open: close()
        is called when everything is ready. Returns what was done, in words; raises Bad, and then what was there is still there."""
        if name:
            b = next((b for b in self.list() if b['name'] == name or b['name'].startswith('stats-%s-' % name)), None)
            if not b:
                raise Bad('there is no backup %s' % name)
            info = self.check(b['path'])
        else:
            b, info = self.good()
            if not b:
                raise Bad('there is no good backup')
        new = self.careers + '.restoring'
        new_accounts = self.accounts + '.restoring' if accounts_too else ''
        said = []
        if accounts_too and (not self.accounts or 'accounts.json' not in info['files']):
            raise Bad('no accounts file in that backup, or none named')
        try:
            with zipfile.ZipFile(b['path']) as z:
                for part, path in (('careers.db', new), ('accounts.json', new_accounts)):
                    if path:
                        with z.open(part) as f, open(path, 'wb') as out:
                            shutil.copyfileobj(f, out, 1 << 20)
                            out.flush()
                            os.fsync(out.fileno())
                        if digest(path) != info['files'][part]['sha256']:
                            raise Bad('%s did not come out whole' % part)
            wrong = damage(new)
            if wrong:
                raise Bad('the database in it is damaged: ' + wrong)
            if os.path.exists(self.careers):
                wrong = damage(self.careers)
                if wrong:
                    said.append('what was there was damaged (%s) and is kept as %s' % (wrong, self.aside(close)))
                else:
                    said.append('what was there is kept as ' + self.make('before'))
            close()
            self.swap(new, self.careers, SIDES)
            if accounts_too:
                if os.path.exists(self.accounts) and not accounts_good(self.accounts):
                    shutil.copyfile(self.accounts, self.accounts + '.damaged-' + self.stamp())
                self.swap(new_accounts, self.accounts)
        except (OSError, sqlite3.Error) as e:
            raise Bad('%s: %s' % (type(e).__name__, e))
        finally:
            remove(new, *([new_accounts] if new_accounts else []))
        try:
            self.make()  # the newest one is what is wanted now
        except Bad as e:
            self.note('careers: no backup after the restore: %s' % e)
        return 'the stats are as at %s UTC (%s, %d careers)%s; %s' % (
            time.strftime('%Y-%m-%d %H:%M', time.gmtime(b['at'])), b['name'], info['careers'], ', the accounts too' if accounts_too else '',
            '; '.join(said) or 'nothing was there before')

    def aside(self, close):
        close()
        to = self.careers + '.damaged-' + self.stamp()
        os.replace(self.careers, to)
        for side in SIDES:
            if os.path.exists(self.careers + side):
                os.replace(self.careers + side, to + side)
        return os.path.basename(to)

    @staticmethod
    def swap(new, path, sides=()):
        """new becomes path; whatever goes wrong, path is the old one or the new one, whole."""
        old = path + '.old'
        remove(old, *(old + s for s in sides))
        moved = []
        try:
            for p in (path,) + tuple(path + s for s in sides):
                if os.path.exists(p):
                    os.replace(p, old + p[len(path):])
                    moved.append(p)
            os.replace(new, path)
        except OSError:
            for p in moved:
                os.replace(old + p[len(path):], p)
            raise
        remove(old, *(old + s for s in sides))

    def heal(self):
        """Before the backend opens its files: a damaged or missing one comes from the newest good backup."""
        if self.accounts and (os.path.exists(self.accounts) or self.good()[0]) and not accounts_good(self.accounts):
            self.heal_accounts()
        there = os.path.exists(self.careers)
        wrong = damage(self.careers) if there else 'it is gone'
        if not wrong or (not there and not self.good()[0]):  # whole, or the very first start
            return
        self.note('careers: THE DATABASE IS NOT WHOLE (%s)' % wrong)
        try:
            self.note('careers: RESTORED: ' + self.restore())
        except Bad as e:
            self.note('careers: NOT RESTORED (%s)' % e)
            if there and os.path.exists(self.careers):
                self.note('careers: a new database is begun; the damaged one is kept as ' + self.aside(lambda: None))

    def heal_accounts(self):
        kept = ''
        if os.path.exists(self.accounts):  # it would be written over at the next change
            kept = self.accounts + '.damaged-' + self.stamp()
            os.replace(self.accounts, kept)
        for b in self.list():
            try:
                info = self.check(b['path'])
                if 'accounts.json' not in info['files']:
                    continue
                with zipfile.ZipFile(b['path']) as z:
                    data = z.read('accounts.json')
                with open(self.accounts + '.restoring', 'wb') as f:
                    f.write(data)
                    f.flush()
                    os.fsync(f.fileno())
                os.replace(self.accounts + '.restoring', self.accounts)
                self.note('accounts: THE FILE WAS %s; RESTORED from %s' % ('DAMAGED (kept as %s)' % os.path.basename(kept) if kept else 'GONE', b['name']))
                return
            except Bad:
                continue
        self.note('accounts: THE FILE IS DAMAGED (kept as %s) and no backup has one' % os.path.basename(kept))

    # ---- between a person's tool and the running backend
    def ask(self, name='', wait=120):
        """A restore, by the running backend when there is one, else here. Returns what was done; raises Bad."""
        if not in_use(self.careers):
            return self.restore(name)
        os.makedirs(self.folder, exist_ok=True)
        request, answer = os.path.join(self.folder, REQUEST), os.path.join(self.folder, ANSWER)
        remove(answer)
        me = os.urandom(8).hex()
        write(request, {'id': me, 'name': name, 'at': int(self.clock())})
        for _ in range(int(wait * 4)):
            got = read(answer)
            if got and got.get('id') == me:
                remove(answer)
                if got.get('ok'):
                    return got['text']
                raise Bad(got.get('text', ''))
            time.sleep(0.25)
        remove(request)
        raise Bad('the backend has the database open and did not answer: nothing was changed. An older backend? Stop it and try again')

    def asked(self):
        """The backend's side: a waiting request, taken, or None. Answer it with told()."""
        path = os.path.join(self.folder, REQUEST)
        if not os.path.exists(path):
            return None
        got = read(path)
        remove(path)
        return got if got and self.clock() - got.get('at', 0) < 300 else None

    def told(self, request, ok, text):
        write(os.path.join(self.folder, ANSWER), {'id': request.get('id'), 'ok': ok, 'text': text})


def line(b):
    return '%s  %s UTC  %7d KB  %6d protected names, %6d careers, %12d points' % (
        b['name'], time.strftime('%Y-%m-%d %H:%M', time.gmtime(b['at'])), b['size'] // 1024, b['players'], b['careers'], b['score'])


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('careers')
    ap.add_argument('do', choices=('list', 'make', 'check', 'restore'))
    ap.add_argument('name', nargs='?', default='')
    ap.add_argument('--accounts', default='')
    ap.add_argument('--second', default='')
    ap.add_argument('--accounts-too', action='store_true')
    a = ap.parse_args()
    v = Vault(a.careers, a.accounts, a.second, note=print)
    try:
        if a.do == 'list':
            print('\n'.join(line(b) for b in v.list()) or 'no backups yet')
        elif a.do == 'make':
            print('made ' + v.make('hand'))
        elif a.do == 'check':
            bad = 0
            for b in v.list():
                try:
                    v.check(b['path'])
                    print('good     ' + line(b))
                except Bad as e:
                    bad += 1
                    print('BROKEN   %s: %s' % (b['name'], e))
            return 1 if bad else 0
        elif a.accounts_too:
            if in_use(v.careers):
                raise Bad('the accounts come back only with the backend stopped')
            print('done: ' + v.restore(a.name, True))
        else:
            print('done: ' + v.ask(a.name))
    except Bad as e:
        raise SystemExit('not done: %s' % e)


if __name__ == '__main__':
    sys.exit(main())
