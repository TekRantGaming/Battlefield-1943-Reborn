"""Every player's career, kept by the backend: the original game's own values (career_keys.py) and our extra counters.

TekRantGaming, 21 Dec 2026: stats and progression rebuilt for 0.4.8.13. A career belongs to an account (its public key,
plasma.py "Protect your name"), never to a name, and there are two of each: "classic" (a Classic server, untouched) and
"reborn" (everything else). Original careers from the battlefield.rip archive can be claimed and count in Classic only.

What a server sends is what changed since its last message, never a total, so two servers can't overwrite each other:
    put(stream, n, server, rows)   n counts up by one in a stream, and a message seen before is not added again
    rows: {"key": account, "kind": set, "add": {value: more}, "top": {value: highest}, "set": {value: now}}
Values of the original keep their names. Ours start with "r_" (r_botkills, r_streak, r_veh_plane, r_wake_kills ...).

Kept in SQLite (one file, written as one step or not at all; its backups and restore: career_backup.py). Every count also remembers its server and day (ledger), so
forget_server() takes one server's counts back out of everyone's career.
    python -I tools/test_careers.py   (the checks)
"""
import datetime
import hashlib
import json
import os
import sqlite3
import struct
import threading
import time
import zlib

import career_keys as K

SETS = ('classic', 'reborn')
PERIODS = ('all', 'month', 'week')
SORTS = ('score', 'kills', 'kd', 'botkills', 'captures', 'seconds', 'headshots', 'wins', 'vk_plane', 'vk_tank')
# The board's columns and the career value each one shows.
COLUMNS = {'score': 'score', 'kills': 'kills', 'deaths': 'deaths', 'botkills': 'r_botkills', 'captures': 'r_captures',
           'seconds': 'time', 'headshots': 'r_headshots', 'wins': 'wins', 'rounds': 'r_rounds',
           'vk_plane': 'r_vk_plane', 'vk_tank': 'r_vk_tank'}
SCORE_PARTS = ('sc_general', 'sc_team', 'sc_bonus', 'sc_squad', 'sc_objective')  # the game's own formula for "score"
DATES = frozenset(k for k in K.HIGH if k.endswith('_01'))   # when an award was last given: the latest wins
TOPS = DATES | {'gm_coralsea', 'r_streak'}                  # joined by the highest; every other counter adds up
KNOWN = K.INCREMENT | K.HIGH | K.SET
_MAPS, _VEHICLES = ('wake', 'iwo', 'guadalcanal', 'coral'), ('plane', 'tank', 'jeep', 'boat')
# Our own counters, every name there is (server_stats.cpp, careers.cpp). No other is taken: a career goes to a player's server
# as one line, and names a server made up would let it grow without end.
OURS = frozenset('r_' + k for k in (
    'botkills', 'botdeaths', 'headshots', 'suicides', 'rounds', 'streak', 'captures', 'defends', 'repairs', 'heals', 'assists',
    'melee', 'tag_bronze', 'tag_silver', 'tag_gold', 'bottags', 'kit_infantry', 'kit_rifleman', 'kit_scout') + tuple('map_' + m for m in _MAPS)
    + tuple(a + v for a in ('vk_', 'veh_') for v in _VEHICLES)
    + tuple('%s_%s' % (m, k) for m in _MAPS for k in ('kills', 'deaths', 'wins', 'losses')))
MOST_AT_ONCE = {'r_streak': 2000, 'gm_coralsea': 100000}    # the highest a best value can be
AWARD_DAY_0 = 1199145600    # the original's award dates are days since 1 January 2008
KD_KILLS = 50               # kills a player needs to be on the K/D board
HOLD_DAYS = 30              # what a player without a protected name earned waits this long for them to protect it
# The most one player can honestly add in a minute (well above the busiest real minutes); more is kept aside (held).
A_MINUTE = {'score': 3000, 'kills': 60, 'deaths': 30, 'r_botkills': 120, 'r_captures': 20, 'time': 75, 'wins': 2,
            'losses': 2, 'r_rounds': 2, 'games': 2, 'dogt': 60, 'dogr': 30, 'r_tag_bronze': 60, 'r_tag_silver': 60, 'r_tag_gold': 60,
            'r_bottags': 120}
ANY_A_MINUTE = 20000
HELD_A_SERVER = 2000        # rows kept aside for one server at most: past that they are only noted
BURST = 3                   # minutes that may arrive at once (a server that lost its link sends on when it is back)
LONGEST = 3600              # seconds one message may be about (a match without the internet joins its messages)
LIVE = 60                   # older than this, a message is late: it has an allowance of its own for each server
STREAM_DAYS = 400           # how long a stream is remembered: a message sent again after that would count twice
LATE_DAYS = 90              # results that come late (played offline) count on the day they were made; older ones on the first of these
CLAIM_HOLD_TOP = 1000       # the top records of each platform wait for a person to approve them
OPEN_REPORTS = 2            # one account can say of so many records at once that they are its own (one for each console)
PLATFORMS = {'ps3': 2, 'xbox': 3}
SYNC_TIDY = 4 << 20         # bytes of changes beside the database before they go into it

SCHEMA = """
create table if not exists meta(name text primary key, value text);
create table if not exists account(id integer primary key, key text not null unique, name text not null default '',
  kept int not null default 0, created int not null, seen int not null);
create index if not exists account_wait on account(kept, seen);
create table if not exists career(account int not null, kind int not null, period text not null, data text not null,
  score real not null default 0, kills real not null default 0, deaths real not null default 0,
  botkills real not null default 0, captures real not null default 0, seconds real not null default 0,
  headshots real not null default 0, wins real not null default 0, rounds real not null default 0,
  vk_plane real not null default 0, vk_tank real not null default 0, at int not null,
  primary key(account, kind, period)) without rowid;
create table if not exists ledger(server text not null, account int not null, kind int not null, day text not null,
  data text not null, primary key(server, account, kind, day)) without rowid;
create index if not exists ledger_account on ledger(account, kind);
create table if not exists stream(id text primary key, n int not null, at int not null) without rowid;
create table if not exists server(id text primary key, name text not null default '', first int not null,
  last int not null, blocked text not null default '') without rowid;
create table if not exists held(id integer primary key, at int not null, server text not null, account int not null,
  kind int not null, why text not null, data text not null);
create index if not exists held_server on held(server);
create table if not exists claim(platform int not null, record int not null, account int not null, at int not null,
  state text not null, data text not null, name text not null, primary key(platform, record)) without rowid;
create index if not exists claim_account on claim(account);
create table if not exists report(id integer primary key, platform int not null, record int not null,
  account int not null, at int not null, text text not null, state text not null default 'open');
"""


def period_ids(now):
    d = datetime.datetime.fromtimestamp(now, datetime.timezone.utc)
    year, week, _ = d.isocalendar()
    return {'all': 'all', 'month': '%04d-%02d' % (d.year, d.month), 'week': '%04d-W%02d' % (year, week)}


def score_of(v):
    return sum(v.get(k, 0) for k in SCORE_PARTS)


def number(x):
    return type(x) in (int, float) and x == x and abs(x) < 1e12


def join(into, more):
    """More counts joined to a career: counters add up, dates and best values keep the highest."""
    for k, x in more.items():
        into[k] = max(into.get(k, x), x) if k in TOPS else into.get(k, 0) + x
    return into


def tidy(v):
    """Whole numbers as whole numbers (shorter, and exact), nothing that is zero."""
    return {k: int(x) if x == int(x) else round(x, 4) for k, x in v.items() if x}


def name_key(name):
    return ' '.join(str(name).lower().split())


class Careers:
    def __init__(self, path=':memory:', archive=None, clock=time.time, note=lambda text: None):
        self.clock, self.note = clock, note
        self.db = sqlite3.connect(path, isolation_level=None)
        self.db.executescript('pragma journal_mode=wal; pragma synchronous=normal; pragma busy_timeout=5000; '
                              'pragma wal_autocheckpoint=20000;' + SCHEMA)
        self.path = path
        self.disk, self.closed = threading.Lock(), False  # (sync)
        self.archive = None
        if archive and os.path.exists(archive):
            try:
                self.archive = Archive(archive)
            except (ValueError, sqlite3.Error) as e:  # never the reason nobody can play
                note('THE ORIGINAL RECORDS ARE OFF: %s' % e)
        self.budget = {}  # (account, value[, server when late]) -> (allowance left, when): the limits a minute

    def sync(self):
        """What was counted until now is on the disk itself when this returns: a power cut does not take it back. On a thread of its
        own, never the one that answers players: a busy disk takes a second for it."""
        with self.disk:
            if self.closed or self.path == ':memory:':
                return
            try:
                with open(self.path + '-wal', 'r+b') as f:
                    os.fsync(f.fileno())
                    size = os.fstat(f.fileno()).st_size
            except FileNotFoundError:
                return  # nothing written since it was opened
            if size > SYNC_TIDY:  # into the database proper: a long job for the disk too
                db = sqlite3.connect(self.path, timeout=1)
                try:
                    db.execute('pragma wal_checkpoint(passive)').fetchone()
                finally:
                    db.close()

    def close(self):
        with self.disk:
            self.closed = True
            self.db.close()
        if self.archive:
            self.archive.close()

    def step(self):
        """One change, all of it or none of it: with self.step(): ..."""
        return Step(self.db)

    # ---- accounts
    def account(self, key, name='', kept=None, make=True):
        """The account's number for a public key; a new one is made for a player seen the first time."""
        now = int(self.clock())
        row = self.db.execute('select id, name, kept from account where key=?', (key,)).fetchone()
        if row is None:
            if not make:
                return None
            cur = self.db.execute('insert into account(key, name, kept, created, seen) values(?,?,?,?,?)',
                                  (key, name, int(bool(kept)), now, now))
            return cur.lastrowid
        keep = row[2] if kept is None else int(bool(kept))
        self.db.execute('update account set name=?, kept=?, seen=? where id=?', (name or row[1], keep, now, row[0]))
        return row[0]

    def forget_waiting(self):
        """Careers of players who never protected a name, unused for HOLD_DAYS: deleted. Returns how many."""
        old = int(self.clock()) - HOLD_DAYS * 86400
        with self.step():
            ids = [r[0] for r in self.db.execute('select id from account where kept=0 and seen<?', (old,))]
            for i in ids:
                for table in ('career', 'ledger', 'held'):
                    self.db.execute('delete from %s where account=?' % table, (i,))
                self.db.execute('delete from account where id=?', (i,))
            self.db.execute('delete from stream where at<?', (int(self.clock()) - STREAM_DAYS * 86400,))
            self.db.execute("delete from career where period not in ('all', 'total') and at<?", (int(self.clock()) - 40 * 86400,))
        return len(ids)

    # ---- counting
    def put(self, stream, n, server, rows, server_name='', at=None, since=None):
        """One message from a server: rows of {"key", "kind", "add", "top", "set"}. at: when it was made, for one that
        comes late (the limits and the day follow it); since: when what it counts began. Returns 'ok', 'again' (seen before: confirmed, not counted), or why it was not
        taken ('bad', 'blocked')."""
        if type(n) is not int or n < 1 or not isinstance(rows, list) or not stream or not server:
            return 'bad'
        now = int(self.clock())
        made = int(min(now, max(at, 0))) if number(at) else now
        span = min(LONGEST, max(0, made - since)) if number(since) else 0
        with self.step():
            seen = self.db.execute('select n from stream where id=?', (stream,)).fetchone()
            if seen and n <= seen[0]:
                return 'again'
            self.db.execute('insert into stream values(?,?,?) on conflict(id) do update set n=excluded.n, at=excluded.at',
                            (stream, n, now))
            self.db.execute('insert into server(id, name, first, last) values(?,?,?,?) on conflict(id) do update set '
                            'last=excluded.last, name=excluded.name', (server, server_name[:64], now, now))
            if self.db.execute('select blocked from server where id=?', (server,)).fetchone()[0]:
                return 'blocked'
            for r in rows[:64]:
                self._row(r, server, made, span)
        return 'ok'

    def _row(self, r, server, made, span):
        if not isinstance(r, dict) or not isinstance(r.get('key'), str) or r.get('kind') not in SETS:
            return
        kind = SETS.index(r['kind'])
        account = self.account(r['key'])
        more = {}
        for part in ('add', 'top'):
            got = r.get(part)
            for k, x in list(got.items())[:600] if isinstance(got, dict) else ():
                if not isinstance(k, str) or not number(x) or not (k in KNOWN or k in OURS):
                    continue
                if k in DATES and x > (int(self.clock()) - AWARD_DAY_0) / 86400 + 1 or x > MOST_AT_ONCE.get(k, x):
                    continue  # an award of a day to come would stand for ever
                if (part == 'top') != (k in TOPS) or k in K.SET:
                    continue
                if x < 0 and k not in SCORE_PARTS:  # points can be taken away (a team kill); nothing else can
                    continue
                more[k] = x
        sets = {k: x for k, x in r['set'].items() if k in K.SET and k not in ('score', 'rank') and number(x)} \
            if isinstance(r.get('set'), dict) else {}
        now = int(self.clock())
        why = self._over(account, more, made, span, server if now - made > LIVE else None)
        now = max(made, now - LATE_DAYS * 86400)  # the day it counts on
        if why:
            if self.db.execute('select count(*) from (select 1 from held where server=? limit ?)', (server, HELD_A_SERVER)).fetchone()[0] \
                    < HELD_A_SERVER:
                self.db.execute('insert into held(at, server, account, kind, why, data) values(?,?,?,?,?,?)',
                                (now, server, account, kind, why, json.dumps(tidy(more))))
            self.note('counts held: %s from server %s' % (why, server[:12]))
            return
        if more or sets:
            self._count(account, server, kind, more, sets, now)

    def _over(self, account, more, now, span=0, late=None):
        """Which value goes past what a player can add in the time, or '' (each value has its own allowance). now: when it was
        made. Late results of one server don't meet the allowance of what was played since, which is ahead of them."""
        lane = (late,) if late else ()
        asked = {k: x for k, x in more.items() if k not in TOPS and k not in SCORE_PARTS and x > 0}
        score = sum(abs(more.get(k, 0)) for k in SCORE_PARTS)  # (points taken away have the same limit)
        if score:
            asked['score'] = score
        left = {}
        for k, x in asked.items():
            rate = A_MINUTE.get(k, ANY_A_MINUTE)
            most = rate * (BURST + span / 60.0)
            have, at = self.budget.get((account, k) + lane, (most, now))
            have = min(most, have + rate * max(0, now - at) / 60.0)
            if x > have:
                return '%s %d' % (k, x)
            left[k] = have - x
        for k, have in left.items():
            self.budget[(account, k) + lane] = (have, max(now, self.budget.get((account, k) + lane, (0, 0))[1]))
        if len(self.budget) > 200000:
            self.budget = {k: v for k, v in self.budget.items() if self.clock() - v[1] < 600}
        return ''

    def _count(self, account, server, kind, more, sets, now):
        day = datetime.datetime.fromtimestamp(now, datetime.timezone.utc).strftime('%Y-%m-%d')
        shown = period_ids(self.clock())
        for what, pid in period_ids(now).items():
            if pid != shown[what]:
                continue  # (a week or month that is over is on no board)
            v = self._raw(account, kind, pid)
            join(v, more)
            if pid == 'all':
                v.update(sets)
            self._save(account, kind, pid, v, now)
        row = self.db.execute('select data from ledger where server=? and account=? and kind=? and day=?',
                              (server, account, kind, day)).fetchone()
        self.db.execute('replace into ledger values(?,?,?,?,?)',
                        (server, account, kind, day, json.dumps(tidy(join(json.loads(row[0]) if row else {}, more)))))
        if kind == 0:
            self._original(account, now)

    def _raw(self, account, kind, pid):
        row = self.db.execute('select data from career where account=? and kind=? and period=?', (account, kind, pid)).fetchone()
        return json.loads(row[0]) if row else {}

    def _save(self, account, kind, pid, v, now):
        v['score'] = score_of(v)
        cols = list(COLUMNS)
        self.db.execute('replace into career(account, kind, period, data, at, %s) values(?,?,?,?,?%s)' % (
            ', '.join(cols), ',?' * len(cols)), [account, kind, pid, json.dumps(tidy(v)), now] + [v.get(COLUMNS[c], 0) for c in cols])

    def release(self, server):
        """What one server's limits held aside, counted after all (a person looked at it). Returns how many messages."""
        with self.step():
            rows = self.db.execute('select id, at, account, kind, data from held where server=? order by id', (server,)).fetchall()
            for i, at, account, kind, data in rows:
                self._count(account, server, kind, json.loads(data), {}, at)
                self.db.execute('delete from held where id=?', (i,))
        return len(rows)

    # ---- taking a server's counts back
    def block_server(self, server, why):
        """A server whose counts are not taken from now on ('' lets it count again)."""
        now = int(self.clock())
        self.db.execute('insert into server(id, first, last, blocked) values(?,?,?,?) on conflict(id) do update set '
                        'blocked=excluded.blocked', (server, now, now, why))

    def forget_server(self, server):
        """Everything one server ever counted, out of every career again. Returns how many careers changed."""
        with self.step():
            hit = self.db.execute('select distinct account, kind from ledger where server=?', (server,)).fetchall()
            self.db.execute('delete from ledger where server=?', (server,))
            for account, kind in hit:
                self._rebuild(account, kind)
        return len(hit)

    def _rebuild(self, account, kind):
        """A career made again from its ledger: all time, and the month and week now running."""
        now = int(self.clock())
        old = self._raw(account, kind, 'all')
        ids = period_ids(now)
        made = {pid: {} for pid in ids.values()}
        for day, data in self.db.execute('select day, data from ledger where account=? and kind=?', (account, kind)):
            t = datetime.datetime.strptime(day, '%Y-%m-%d').replace(tzinfo=datetime.timezone.utc).timestamp()
            for pid in period_ids(t).values():
                if pid in made:
                    join(made[pid], json.loads(data))
        made['all'].update({k: x for k, x in old.items() if k in K.SET and k != 'score'})
        self.db.execute('delete from career where account=? and kind=?', (account, kind))
        for pid, v in made.items():
            if v:
                self._save(account, kind, pid, v, now)
        if kind == 0:
            self._original(account, now)

    # ---- the original careers (battlefield.rip)
    def _claims(self, account):
        return [json.loads(r[0]) for r in self.db.execute(
            "select data from claim where account=? and state='active'", (account,))]

    def _original(self, account, now):
        """The Classic career with its claimed records joined, kept as its own row ("total") for the boards."""
        claims = self._claims(account)
        self.db.execute("delete from career where account=? and kind=0 and period='total'", (account,))
        if claims:
            v = self._raw(account, 0, 'all')
            for c in claims:
                join(v, c)
            self._save(account, 0, 'total', v, now)

    def look_up(self, platform, name):
        """An archived record by its exact old name, for a player about to claim it: a summary, or None."""
        found = self.archive.find(platform, name) if self.archive and platform in PLATFORMS else None
        if not found:
            return None
        v = found['values']
        taken = self.db.execute('select state from claim where platform=? and record=?',
                                (PLATFORMS[platform], found['record'])).fetchone()
        return {'platform': platform, 'name': found['name'], 'rank': int(v.get('rank', 0)), 'score': int(v.get('score', 0)),
                'kills': int(v.get('kills', 0)), 'deaths': int(v.get('deaths', 0)), 'seconds': int(v.get('time', 0)),
                'taken': bool(taken), 'review': found['place'] <= CLAIM_HOLD_TOP}

    def claim(self, key, platform, name):
        """An account claims an old record. Returns (ok, why): why 'review' when it waits for a person."""
        account = self.account(key, make=False)
        kept = account and self.db.execute('select kept from account where id=?', (account,)).fetchone()[0]
        if not kept:
            return False, 'protect_first'
        found = self.archive.find(platform, name) if self.archive and platform in PLATFORMS else None
        if not found:
            return False, 'not_found'
        p, now = PLATFORMS[platform], int(self.clock())
        with self.step():
            if self.db.execute("select 1 from claim where account=? and platform=? and state!='refused'", (account, p)).fetchone():
                return False, 'have_one'
            if self.db.execute('select 1 from claim where platform=? and record=?', (p, found['record'])).fetchone():
                return False, 'taken'
            v = dict(found['values'])
            v = {k: x for k, x in v.items() if k in KNOWN and k not in K.SET}
            v.update(from_original(v))
            state = 'review' if found['place'] <= CLAIM_HOLD_TOP else 'active'
            self.db.execute('insert into claim values(?,?,?,?,?,?,?)',
                            (p, found['record'], account, now, state, json.dumps(tidy(v)), found['name']))
            self._original(account, now)
        return True, '' if state == 'active' else 'review'

    def report_claim(self, key, platform, name, text):
        """Another player says a claimed record is theirs: it is frozen until a person decides."""
        account = self.account(key, make=False)
        found = self.archive.find(platform, name) if self.archive and platform in PLATFORMS else None
        if not account or not found:
            return False
        p, now = PLATFORMS[platform], int(self.clock())
        with self.step():
            row = self.db.execute('select account from claim where platform=? and record=?', (p, found['record'])).fetchone()
            if not row or row[0] == account:
                return False
            if self.db.execute("select 1 from report where platform=? and record=? and account=?",
                               (p, found['record'], account)).fetchone():
                return False
            if self.db.execute("select count(*) from report where account=? and state!='closed'", (account,)).fetchone()[0] >= OPEN_REPORTS:
                return False
            self.db.execute('insert into report(platform, record, account, at, text) values(?,?,?,?,?)',
                            (p, found['record'], account, now, str(text)[:500]))
            # Decided for its holder before: another report waits for a person, but the record stays theirs until then.
            if not self.db.execute("select 1 from report where platform=? and record=? and state='closed'", (p, found['record'])).fetchone():
                self.db.execute("update claim set state='frozen' where platform=? and record=? and state='active'", (p, found['record']))
            self._original(row[0], now)
        return True

    def decide_claim(self, platform, record, yes):
        """A person's decision on a record that waits (review) or was reported (frozen): kept, or let go again."""
        p, now = PLATFORMS[platform], int(self.clock())
        with self.step():
            row = self.db.execute('select account from claim where platform=? and record=?', (p, record)).fetchone()
            if not row:
                return False
            if yes:
                self.db.execute("update claim set state='active' where platform=? and record=?", (p, record))
            else:
                self.db.execute('delete from claim where platform=? and record=?', (p, record))
            self.db.execute("update report set state='closed' where platform=? and record=?", (p, record))
            self._original(row[0], now)
        return True

    def waiting_claims(self):
        """The records a person has to look at: held for approval, or reported (each report with who made it and when)."""
        out = [dict(zip(('platform', 'record', 'name', 'state', 'account', 'at'), r)) for r in self.db.execute(
            "select platform, record, claim.name, state, account.name, at from claim join account on account.id=account "
            "where state in ('review', 'frozen') or exists (select 1 from report r where r.platform=claim.platform and "
            "r.record=claim.record and r.state!='closed') order by at")]
        for w in out:
            w['reports'] = [dict(zip(('account', 'at', 'text'), r)) for r in self.db.execute(
                "select account.name, at, text from report join account on account.id=report.account where platform=? and record=? "
                "and state!='closed' order by at", (w['platform'], w['record']))]
        return out

    # ---- reading
    def values(self, key, kind):
        """The career a server gives the game for this player: with the claimed records in Classic. {} for a new one."""
        account = self.account(key, make=False)
        if account is None or kind not in SETS:
            return {}
        i = SETS.index(kind)
        return (i == 0 and self._raw(account, 0, 'total')) or self._raw(account, i, 'all')

    def card(self, key, kind):
        """One player's record for the stats screens: every value, the week's, their places and their claims."""
        account = self.account(key, make=False)
        if account is None or kind not in SETS:
            return None
        i, now = SETS.index(kind), self.clock()
        own, week = self._raw(account, i, 'all'), self._raw(account, i, period_ids(now)['week'])
        total = self._raw(account, 0, 'total') if i == 0 else {}
        name, kept = self.db.execute('select name, kept from account where id=?', (account,)).fetchone()
        out = {'name': name, 'kept': bool(kept), 'set': kind, 'values': total or own, 'own': own if total else None, 'week': week,
               'claims': [{'platform': next(p for p, n in PLATFORMS.items() if n == r[0]), 'name': r[1], 'state': r[2]}
                          for r in self.db.execute('select platform, name, state from claim where account=?', (account,))]}
        out['places'] = {s: self.place(account, i, s) for s in ('score', 'kills', 'kd', 'captures', 'headshots', 'vk_plane', 'vk_tank')} \
            if kept else {}
        return out

    @staticmethod
    def _order(sort):
        return 'kills / max(1, deaths)' if sort == 'kd' else sort

    def place(self, account, i, sort, period='all'):
        what = self._order(sort)
        need = ' and kills>=%d' % KD_KILLS if sort == 'kd' else ''
        mine = self.db.execute('select %s from career where account=? and kind=? and period=?%s' % (what, need),
                               (account, i, period)).fetchone()
        if not mine:
            return None
        above, total = self.db.execute(
            'select coalesce(sum(%s>?), 0), count(*) from career join account on account.id=account where kind=? and period=? '
            'and kept=1%s' % (what, need), (mine[0], i, period)).fetchone()
        return [above + 1, total]

    def board(self, kind='classic', sort='score', period='all', original=False, count=50, me=None):
        """A leaderboard: protected names only. original: Classic with the claimed records joined (all time only)."""
        i = SETS.index(kind) if kind in SETS else 0
        sort = sort if sort in SORTS else 'score'
        period = period if period in PERIODS else 'all'
        original = bool(original and i == 0 and period == 'all')
        pid, what = period_ids(self.clock())[period], self._order(sort)
        need = ' and kills>=%d' % KD_KILLS if sort == 'kd' else ''
        source = 'career join account on account.id=career.account where kept=1 and kind=:i and period=:p' + need
        if original:  # everyone's joined row where they have one, else their own
            source = ("career join account on account.id=career.account where kept=1 and kind=0 and (period='total' or "
                      "(period='all' and not exists (select 1 from career t where t.account=career.account and t.kind=0 "
                      "and t.period='total')))" + need)
        cols = list(COLUMNS)
        args = {'i': i, 'p': pid, 'n': count}
        def line(r, place):
            t = self._line(r, place, cols)
            if i == 0:  # the rank a Classic player has comes from their score with the old record joined
                full = self.db.execute("select score from career where account=? and kind=0 and period in ('total', 'all') "
                                       'order by period desc', (r[0],)).fetchone()
                t['full'] = int(full[0]) if full else t['score']
            elif period != 'all':
                t['full'] = int(self._raw(r[0], i, 'all').get('score', 0))
            return t
        rows = self.db.execute('select account.id, account.name, %s from %s order by %s desc, lower(account.name) limit :n' % (
            ', '.join(cols), source, what), args).fetchall()
        out = {'rows': [line(r, n + 1) for n, r in enumerate(rows)], 'set': SETS[i], 'sort': sort, 'period': period,
               'original': original, 'total': self.db.execute('select count(*) from ' + source, args).fetchone()[0]}
        mine = self.account(me, make=False) if me else None
        if mine:
            r = self.db.execute('select account.id, account.name, %s, %s from %s and account.id=%d' % (
                ', '.join(cols), what, source, mine), args).fetchone()
            if r:
                above = self.db.execute('select count(*) from %s and (%s > :v or (%s = :v and lower(account.name) < lower(:m)))' % (
                    source, what, what), dict(args, v=r[-1], m=r[1])).fetchone()[0]
                out['me'] = line(r, above + 1)
        return out

    @staticmethod
    def _line(r, place, cols):
        t = {c: int(x) for c, x in zip(cols, r[2:])}
        return dict(t, name=r[1], kd=round(t['kills'] / max(1, t['deaths']), 2), place=place)


class Step:
    def __init__(self, db):
        self.db = db

    def __enter__(self):
        self.outer = self.db.in_transaction
        if not self.outer:
            self.db.execute('begin immediate')

    def __exit__(self, kind, value, trace):
        if not self.outer:
            self.db.execute('rollback' if kind else 'commit')


def from_original(v):
    """Our own counters that an original record can also fill, from its values."""
    def add(*keys):
        return sum(v.get(k, 0) for k in keys)
    out = {'r_rounds': add('games') or add('wins', 'losses'),
           'r_headshots': sum(x for k, x in v.items() if k.endswith('_hsh_g')),
           'r_vk_plane': add('c__Corsair_ki_g', 'c__Zero_ki_g', 'c__bombers_ki_g'),
           'r_vk_tank': add('c__Sherman_ki_g', 'c__Chiha_ki_g')}
    return {k: x for k, x in out.items() if x}


# ---- our copy of the archive: one file, only read here (tools/stats_archive_import.py makes it)
ORDER = sorted(KNOWN)


def pack(values):
    """{value: number} small enough for four million players: whole numbers, the bytes of a kind side by side, squeezed."""
    items = sorted((ORDER.index(k), int(round(x))) for k, x in values.items() if int(round(x)))
    index, value = b''.join(struct.pack('<H', i) for i, _ in items), b''.join(struct.pack('<i', x) for _, x in items)
    return zlib.compress(b''.join([index[b::2] for b in range(2)] + [value[b::4] for b in range(4)]), 6)


def unpack(blob):
    raw = zlib.decompress(blob)
    n = len(raw) // 6
    lane = [raw[i * n:(i + 1) * n] for i in range(6)]
    return {ORDER[lo | hi << 8]: struct.unpack('<i', bytes(v))[0] for lo, hi, *v in zip(*lane)}


class Archive:
    def __init__(self, path):
        self.db = sqlite3.connect('file:%s?mode=ro' % path.replace('\\', '/').replace('?', '%3f').replace('#', '%23'), uri=True)
        try:
            order = self.db.execute("select value from info where name='order'").fetchone()
        except sqlite3.Error:
            self.db.close()
            raise
        if not order or order[0] != order_id():
            self.db.close()
            raise ValueError('the archive was made for other career values: import it again')

    def close(self):
        self.db.close()

    def find(self, platform, name):
        row = self.db.execute('select id, name, place, data from record where platform=? and name_key=? '
                              'order by place', (PLATFORMS[platform], name_key(name))).fetchone()
        return {'record': row[0], 'name': row[1], 'place': row[2], 'values': unpack(row[3])} if row else None


def order_id():
    return hashlib.sha256(' '.join(ORDER).encode()).hexdigest()[:16]
