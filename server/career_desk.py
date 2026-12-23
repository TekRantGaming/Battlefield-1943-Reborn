"""Stats and progression between the backend's connections and the careers (careers.py). plasma.py calls this.

Who a player is: their account key (Protect your name). Every game makes its key at its first start and signs its name check
with it, so a player who never protected a name has one too: what they earn waits for HOLD_DAYS and becomes theirs for good
when they protect a name (the same key).

    a join      the server's host gets {"op": "career", "name", "pid", "kind", "pass", "kept", "values": {...}}: the career its
                game starts from, and a pass for this player that the server sends back with their counts
    counting    {"op": "career_put", "stream", "n", "kind", "at", "rows": [{"pass", "add", "top", "set"}]}
                -> {"op": "career_ok", "stream", "n", "why"}; a server keeps a message until it is confirmed
    a LAN match (its own small backend, lan_backend.cpp, players the main backend never saw): each player's game signs
                "play|<nonce>|<name>|<pid>" for the match, the match sends it on:
                {"op": "career_voucher", "key", "signed", "sig"} -> the "career" above
    the menus   career_board, career_card (anyone's, protected names only), and signed: career_me, career_look, career_claim,
                career_report

Every server counts: official, community, private, LAN and Custom Match (TekRantGaming, 21 Dec 2026: "it has to count on
community hosted servers, private servers, official servers, custom matches, everywhere really"). What keeps it honest: a
server can only add to players whose pass it holds, only so much a minute (careers.py A_MINUTE), every count remembers its
server, and a server can be blocked and its counts taken out again (tools/careers_admin.py).
"""
import hashlib
import hmac
import os
import re
import sqlite3
import time

import careers as C

# A LAN match may be without the internet for weeks: its players' notes, and the passes, stay good for that long. What the
# host itself earned is good for ever: their own game signs a new note for it (careers.cpp SendLeftovers).
VOUCHER_DAYS = 30
PASS_DAYS = VOUCHER_DAYS + 2
IDENTITY_FOR = 7 * 86400         # from the last sign in or join: a game signs in again every half hour
LOOKS_AN_HOUR = 30               # old records one address may look up
NOTES_A_MINUTE = 120             # LAN players' notes checked for one address (each takes some 10 ms)


def is_key(key):
    return isinstance(key, str) and bool(re.fullmatch('[0-9a-f]{64}', key))


class Desk:
    def __init__(self, path='', archive='', note=lambda text: None, clock=time.time):
        self.note, self.clock = note, clock
        self.path, self.archive = path, archive
        self.looks = {}        # address -> times of its look ups
        self.notes = {}        # address -> times of its players' notes
        self.open()

    def open(self):
        """At the start, and again after a restore (career_backup.py) put another database there."""
        clock = self.clock
        self.c = C.Careers(self.path or ':memory:', self.archive or None, clock, self.note)
        row = self.c.db.execute("select value from meta where name='secret'").fetchone()
        if not row:
            row = (os.urandom(32).hex(),)
            self.c.db.execute("insert into meta values('secret', ?)", row)
        self.secret = bytes.fromhex(row[0])
        # key -> (pid, address, its network, until): the game that signed in with this key; kept over a restart
        self.c.db.execute('create table if not exists signed(key text primary key, pid integer, at text, net text, until integer)')
        self.identities = {r[0]: tuple(r[1:]) for r in self.c.db.execute(
            'select key, pid, at, net, until from signed where until > ?', (int(clock()),))}

    # ---- who plays
    def signed_in(self, key, pid, address, name, protected):
        """A game's signed name check: this player id at this address is that key from now on, and no earlier one (a recovery
        code was entered there: what they earn next is that account's)."""
        now = self.clock()
        if len(self.identities) > 20000:
            self.identities = {k: v for k, v in self.identities.items() if v[3] > now}
        got = (int(pid) & 0xFFFFFFFF, self.place(address), self.net(address), int(now + IDENTITY_FOR))
        for k in [k for k, v in self.identities.items() if v[:2] == got[:2] and k != key]:
            del self.identities[k]
            self.c.db.execute('delete from signed where key=?', (k,))
        self.identities[key] = got
        self.c.db.execute('insert or replace into signed values(?,?,?,?,?)', (key,) + got)
        if protected:
            self.c.account(key, name, True)

    def place(self, address):
        """An address as it is kept: never readable."""
        return hashlib.sha256(self.secret + str(address).encode()).hexdigest()[:20]

    def net(self, address):
        return self.place('net ' + '.'.join(str(address).split('.')[:2]))

    def key_of(self, pid_hex, address):
        """The key a joining game signed in with. Its address is the same, or, for a provider that sends each connection from
        another of its addresses, one of the same network while only one player there has this player id."""
        now = self.clock()
        here = [(k, v) for k, v in self.identities.items() if '%08X' % v[0] == pid_hex and v[3] > now]
        exact = [e for e in here if e[1][1] == self.place(address)]
        near = [e for e in here if e[1][2] == self.net(address)]
        if not exact and len(near) != 1:
            return ''
        key, (pid, at, net, until) = (exact or near)[0]
        if until - now < IDENTITY_FOR / 2:  # still playing: it stays known
            self.identities[key] = (pid, at, net, int(now + IDENTITY_FOR))
            self.c.db.execute('update signed set until=? where key=?', (int(now + IDENTITY_FOR), key))
        return key

    def protected(self, key, name):
        """The account protects this name now: what it earned before is kept for good."""
        self.c.account(key, name, True)

    # ---- servers
    def server_id(self, g):
        """A server's name in the records: from its host key, else its address and port, never readable."""
        who = 'key ' + g['host_key'] if g.get('host_key') else 'official ' + g.get('N', '') if g.get('official') else \
            'at %s:%s' % (g.get('from') or g.get('I', ''), g.get('P', ''))
        return hashlib.sha256(self.secret + who.encode()).hexdigest()[:20]

    def make_pass(self, key, kind):
        text = '%s.%s.%d' % (key, kind, int(self.clock()) // 86400)
        return text + '.' + hmac.new(self.secret, text.encode(), hashlib.sha256).hexdigest()[:32]

    def read_pass(self, text):
        """(key, kind) of a pass we gave, or None."""
        parts = text.split('.') if isinstance(text, str) and len(text) < 200 else []
        if len(parts) != 4 or not is_key(parts[0]) or parts[1] not in C.SETS or not parts[2].isdigit():
            return None
        want = hmac.new(self.secret, '.'.join(parts[:3]).encode(), hashlib.sha256).hexdigest()[:32]
        if not hmac.compare_digest(want, parts[3]) or not 0 <= int(self.clock()) // 86400 - int(parts[2]) <= PASS_DAYS:
            return None
        return parts[0], parts[1]

    def career(self, key, name, pid, kind):
        """What a server gets for a player who joins it."""
        account = self.c.account(key, make=False)  # (a new one is made with the first counts)
        kept = account is not None and bool(self.c.db.execute('select kept from account where id=?', (account,)).fetchone()[0])
        return {'op': 'career', 'name': name, 'pid': pid, 'kind': kind, 'kept': kept, 'pass': self.make_pass(key, kind),
                'values': C.tidy(self.c.values(key, kind))}

    def voucher(self, m, kind, verify, address=''):
        """A LAN match's player, by the note their own game signed for it. Refused: {"ok": False, "why"}: "busy" (ask again
        later), "date" (the PC that signed it has a wrong clock: "now" says what time it is) or "bad"."""
        now = self.clock()
        times = [t for t in self.notes.get(address, []) if now - t < 60]
        busy = len(times) >= NOTES_A_MINUTE
        if not busy:
            times.append(now)
        if len(self.notes) > 5000:
            self.notes = {a: ts for a, ts in self.notes.items() if ts and now - ts[-1] < 60}
        self.notes[address] = times
        why = 'busy' if busy else self.wrong_note(m, verify)
        if why:
            return {'op': 'career_voucher', 'ok': False, 'why': why, 'now': int(now)}
        parts = m['signed'].split('|')
        return self.career(m['key'], parts[2][:20], parts[3][:12], kind)

    def wrong_note(self, m, verify):
        key, text, sig = m.get('key'), m.get('signed'), m.get('sig')
        if not (is_key(key) and isinstance(text, str) and isinstance(sig, str) and len(text) < 200):
            return 'bad'
        parts = text.split('|')
        if len(parts) != 4 or parts[0] != 'play' or not re.fullmatch('[0-9]{1,6}-[0-9a-f]{16,64}', parts[1]):
            return 'bad'
        if not -1 <= int(self.clock()) // 86400 - int(parts[1].split('-')[0]) <= VOUCHER_DAYS:
            return 'date'
        try:
            good = len(sig) == 128 and verify(bytes.fromhex(key), text.encode('utf-8'), bytes.fromhex(sig))
        except ValueError:
            good = False
        return '' if good else 'bad'

    def put(self, m, g, kind):
        """A server's counts. kind: what the backend takes the server for now; the lower of all three words counts, so a
        server that stopped being Classic never adds to Classic."""
        stream, n = str(m.get('stream', ''))[:40], m.get('n')
        rows = []
        for r in m.get('rows') if isinstance(m.get('rows'), list) else ():
            who = self.read_pass(r.get('pass')) if isinstance(r, dict) else None
            if who:
                classic = who[1] == kind == 'classic' and m.get('kind') == 'classic'
                rows.append({'key': who[0], 'kind': 'classic' if classic else 'reborn', 'add': r.get('add'), 'top': r.get('top'),
                             'set': r.get('set')})
        server = self.server_id(g)
        # When it was made, by our clock: the server says its own time as it sends ("now"), so a wrong clock there does no harm.
        at, sent, since, now = m.get('at'), m.get('now'), m.get('from'), self.clock()
        if C.number(at) and C.number(sent):
            at = now - max(0, sent - at)
        if C.number(at) and C.number(since) and C.number(m.get('at')):
            since = at - max(0, m['at'] - since)
        # (The stream alone, 24 random letters, says what was counted already: what a hosted match could not send in time comes
        # again from the player's own game, perhaps from another address.)
        try:
            why = self.c.put(stream, n, server, rows, g.get('N', ''), at, since)
        except sqlite3.Error:
            raise  # the database: the message stays with the server and comes again
        except Exception as e:  # something odd in it: sent again it would hold up everything behind it for ever
            self.note('careers: A MESSAGE COULD NOT BE COUNTED: %r' % e)
            why = 'bad'
        return {'op': 'career_ok', 'stream': stream, 'n': n if type(n) is int else 0, 'why': '' if why == 'ok' else why}

    # ---- the menus
    def board(self, m, key_of_name):
        me = m.get('me')
        key = key_of_name(str(me)[:20]) if me else None
        return dict(self.c.board(str(m.get('set', '')), str(m.get('sort', '')), str(m.get('period', '')),
                                 m.get('original') is True, 50, key), op='career_board')

    def card(self, name, kind, key_of_name):
        """Anyone's record, by name: protected names only. kind "both": {"classic": ..., "reborn": ...}."""
        key = key_of_name(str(name)[:20])
        if kind == 'both':
            two = {k: self.card(name, k, lambda n: key) for k in C.SETS}
            return dict(two, op='career_card', found=two['classic']['found'], name=str(name)[:20])
        card = self.c.card(key, kind if kind in C.SETS else 'classic') if key else None
        if not card or not card['kept']:
            return {'op': 'career_card', 'found': False, 'name': str(name)[:20]}
        card.pop('claims')      # which old account somebody had is their own business
        card.pop('own')
        return self.tidy_card(dict(card, op='career_card', found=True))

    @staticmethod
    def tidy_card(card):
        for part in ('values', 'own', 'week'):
            if isinstance(card.get(part), dict):
                card[part] = C.tidy(card[part])
        return card

    def me(self, key, kind):
        if kind == 'both':
            two = {k: self.me(key, k) for k in C.SETS}
            return dict(two, op='career_me', found=two['classic']['found'], archive=bool(self.c.archive))
        card = self.c.card(key, kind if kind in C.SETS else 'classic')
        if not card:
            return {'op': 'career_me', 'found': False, 'archive': bool(self.c.archive)}
        return self.tidy_card(dict(card, op='career_me', found=True, archive=bool(self.c.archive)))

    def look(self, platform, name, address):
        now = self.clock()
        times = [t for t in self.looks.get(address, []) if now - t < 3600]
        if len(times) >= LOOKS_AN_HOUR:
            return {'op': 'career_look', 'found': False, 'why': 'too_many'}
        if len(self.looks) > 5000:
            self.looks = {a: t for a, t in self.looks.items() if t and now - t[-1] < 3600}
        self.looks[address] = times + [now]
        if not self.c.archive:
            return {'op': 'career_look', 'found': False, 'why': 'off'}
        found = self.c.look_up(platform, name)
        return dict(found, op='career_look', found=True) if found else {'op': 'career_look', 'found': False, 'why': 'not_found'}

    def claim(self, key, platform, name):
        ok, why = self.c.claim(key, platform, name)
        self.note('an old record was claimed: %s' % (why or 'yes') if ok else 'a claim of an old record was refused: %s' % why)
        return {'op': 'career_claim', 'ok': ok, 'why': why}

    def report(self, key, platform, name, text):
        ok = self.c.report_claim(key, platform, name, text)
        if ok:
            self.note('a claimed old record was reported: frozen until somebody decides (tools/careers_admin.py claims)')
        return {'op': 'career_report', 'ok': ok}

    def get_stats(self, key, kind='classic'):
        """The values for the game's own request at its sign in (rank/GetStats): its medals screens."""
        return self.c.values(key, kind) if key else {}

    # ---- upkeep
    def daily(self):
        self.c.db.execute('delete from signed where until < ?', (int(self.clock()),))
        gone = self.c.forget_waiting()
        if gone:
            self.note('careers: %d unprotected ones unused for %d days deleted' % (gone, C.HOLD_DAYS))
