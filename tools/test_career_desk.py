"""Stats and progression over the backend's own connections (server/plasma.py, career_desk.py, careers.py), with made-up
players and a made-up archive of old records: a real backend on 127.0.0.7 (ports 28541, 28546, 28550), servers registering,
games signing in (FESL), joining (Theater's EGAM) and asking for their career (rank/GetStats).
    python -I tools/test_career_desk.py
"""
import json
import os
import socket
import sqlite3
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path[:0] = [os.path.join(ROOT, 'server'), os.path.join(ROOT, 'tools')]
import ed25519  # noqa: E402
import plasma  # noqa: E402
import careers as C  # noqa: E402
import test_careers  # noqa: E402

HOST, FESL, THEATER, REG = '127.0.0.7', 28541, 28546, 28550
FAILS = []


def check(what, ok, got=''):
    print('%-74s %s' % (what, 'ok' if ok else 'FAILED %s' % str(got)[:400]))
    if not ok:
        FAILS.append(what)


class Link:
    """A connection to the registry, JSON lines both ways."""
    def __init__(self, source='127.0.0.1'):
        self.s = socket.socket()
        self.s.settimeout(5)
        self.s.bind((source, 0))
        self.s.connect((HOST, REG))
        self.f = self.s.makefile('r', encoding='utf-8')

    def send(self, m):
        self.s.sendall((json.dumps(m) + '\n').encode())

    def read(self, op, seconds=5):
        end = time.time() + seconds
        while time.time() < end:
            self.s.settimeout(max(0.05, end - time.time()))
            try:
                line = self.f.readline()
            except (socket.timeout, TimeoutError):
                self.f = self.s.makefile('r', encoding='utf-8')
                return None
            if not line:
                return None
            m = json.loads(line)
            if m.get('op') == op:
                return m
        return None

    def ask(self, m, op=None):
        self.send(m)
        return self.read(op or m['op'])


class Server(Link):
    def __init__(self, source, name, port, **more):
        super().__init__(source)
        self.stream, self.n = 'st%d' % port, 0
        self.gid = self.ask(dict({'op': 'register', 'name': name, 'port': port, 'map': 'Wake Island', 'custom_world': False}, **more),
                            'registered')['gid']

    def put(self, rows, kind='classic', **more):
        self.n += 1
        self.send(dict({'op': 'career_put', 'stream': self.stream, 'n': self.n, 'kind': kind, 'rows': rows}, **more))
        return self.read('career_ok')


class Game:
    """A player's game."""
    def __init__(self, name, source, seed=None):
        self.name, self.source = name, source
        self.seed = seed or os.urandom(32)
        self.key = ed25519.public_key(self.seed).hex()
        self.pid = '%08X' % (int.from_bytes(os.urandom(4), 'big') | 1)
        self.n = 2

    def signed(self, op, *fields):
        link = Link(self.source)
        nonce = link.ask({'op': 'challenge'})['nonce']
        text = '|'.join([op, nonce] + list(fields))
        got = link.ask({'op': op, 'key': self.key, 'signed': text, 'sig': ed25519.sign(self.seed, text.encode()).hex()})
        link.s.close()
        return got

    def sign_in(self):
        self.signed('name', self.name, self.pid)
        self.log_in()

    def log_in(self):
        self.fesl = socket.socket()
        self.fesl.settimeout(5)
        self.fesl.bind((self.source, 0))
        self.fesl.connect((HOST, FESL))
        f = self.request('acct', {'TXN': 'NuXBL360Login', 'gamertag': self.name, 'xuid': str(0x0009000000000000 | int(self.pid, 16))})
        self.lkey, self.persona = f['lkey'], f['personaName']

    def packet(self, sock, want):
        while True:
            head = b''
            while len(head) < 12:
                head += sock.recv(12 - len(head))
            size, body = int.from_bytes(head[8:12], 'big') - 12, b''
            while len(body) < size:
                body += sock.recv(size - len(body))
            if head[:4].decode() == want:
                return plasma.parse_payload(body)

    def request(self, kind, fields):
        self.n += 1
        self.fesl.sendall(plasma.build(kind, plasma.REQUEST, self.n, fields))
        return self.packet(self.fesl, kind)

    def stats(self, *keys):
        f = self.request('rank', dict({'TXN': 'GetStats', 'keys.[]': len(keys)}, **{'keys.%d' % i: k for i, k in enumerate(keys)}))
        return {f['stats.%d.key' % i]: f['stats.%d.value' % i] for i in range(len(keys))}

    def join(self, gid):
        t = socket.socket()
        t.settimeout(5)
        t.bind((self.source, 0))
        t.connect((HOST, THEATER))
        for i, (kind, f) in enumerate((('CONN', {'PROT': 2}), ('USER', {'LKEY': self.lkey}), ('EGAM', {'LID': 1, 'GID': gid, 'PORT': 1000}))):
            t.sendall(plasma.build(kind, 0x40000000, 0, dict(f, TID=i + 1)))
        got = self.packet(t, 'EGEG')
        t.close()
        return got


def run(link, server, custom):
    ann, bob = Game('Ann_Test', '127.0.0.21'), Game('Bob_Test', '127.0.0.22')
    for g in (ann, bob):
        g.sign_in()
    check('a new player\'s original career is empty', ann.stats('kills', 's7_00') == {'kills': '0.0', 's7_00': '0.0'})
    ann.join(server.gid)
    got = server.read('career')
    check('the server gets the joining player\'s career and a pass', got and got['name'] == 'Ann_Test' and got['kind'] == 'classic'
          and got['values'] == {} and got['kept'] is False, got)
    card = got['pass']
    r = server.put([{'pass': card, 'add': {'kills': 5, 'sc_general': 50, 'time': 60, 's7_00': 1, 'r_botkills': 3}, 'set': {'elo': 1010}}])
    check('its counts are taken', r == {'op': 'career_ok', 'stream': server.stream, 'n': 1, 'why': ''}, r)
    server.n = 0
    r = server.put([{'pass': card, 'add': {'kills': 5}}])
    check('the same message again counts once', r and r['why'] == 'again', r)
    server.n = 1
    r = server.put([{'pass': card[:-1] + ('0' if card[-1] != '0' else '1'), 'add': {'kills': 5}}, {'add': {'kills': 9}}, 7])
    check('counts without a good pass go nowhere', r and r['why'] == '' and ann.stats('kills')['kills'] == '5.0', r)
    check('the game reads its career at the next sign in', ann.stats('kills', 's7_00', 'elo') ==
          {'kills': '5.0', 's7_00': '1.0', 'elo': '1010.0'})
    b = link.ask({'op': 'career_board', 'set': 'classic'})
    check('a player without a protected name is on no board', b['rows'] == [], b)
    me = ann.signed('career_me', 'classic')
    check('they see their own waiting record', me['found'] and me['kept'] is False and me['values']['kills'] == 5, me)
    check('others do not', link.ask({'op': 'career_card', 'name': 'Ann_Test'})['found'] is False)
    r = ann.signed('claim', 'Ann_Test', ann.pid)
    check('they protect their name', r['ok'], r)
    b = link.ask({'op': 'career_board', 'set': 'classic', 'me': 'Ann_Test'})
    check('and what they earned is on the board', [x['name'] for x in b['rows']] == ['Ann_Test'] and b['rows'][0]['score'] == 50
          and b['me']['place'] == 1, b)
    # Reborn
    ann.join(custom.gid)
    got = custom.read('career')
    check('a customised, unlisted server counts too, for Reborn', got and got['kind'] == 'reborn' and got['kept'] and got['values'] == {}, got)
    custom.put([{'pass': got['pass'], 'add': {'kills': 8, 'sc_general': 80}}], kind='classic')
    check('and never for Classic, whatever it says', ann.signed('career_me', 'reborn')['values']['kills'] == 8
          and ann.signed('career_me', 'classic')['values']['kills'] == 5)
    two = ann.signed('career_me', 'both')
    check('the menus get both at once', two['found'] and two['classic']['values']['kills'] == 5 and two['reborn']['values']['kills'] == 8, two)
    two = link.ask({'op': 'career_card', 'name': 'Ann_Test', 'set': 'both'})
    check('anyone\'s too', two['found'] and two['reborn']['values']['kills'] == 8 and 'claims' not in two['classic'], two)
    # a classic server that stops being one
    server.send({'op': 'status', 'players': 1, 'map': 'Wake Island', 'custom_world': True})
    server.put([{'pass': card, 'add': {'kills': 2}}])
    check('a server that stops being Classic counts for Reborn', ann.signed('career_me', 'reborn')['values']['kills'] == 10)
    # claims
    check('an old record is found by its exact name', ann.signed('career_look', 'ps3', 'old soldier').get('kills') == 400)
    check('no record for another name', ann.signed('career_look', 'ps3', 'old')['found'] is False)
    r = bob.signed('career_claim', 'ps3', 'Old Soldier')
    check('a claim needs a protected name', r == {'op': 'career_claim', 'ok': False, 'why': 'protect_first'}, r)
    r = ann.signed('career_claim', 'ps3', 'Old Soldier')
    check('the first with one gets it', r['ok'] and ann.stats('kills')['kills'] == '405.0', r)
    bob.signed('claim', 'Bob_Test', bob.pid)
    check('the next does not', bob.signed('career_claim', 'ps3', 'Old Soldier')['why'] == 'taken')
    b1, b2 = (link.ask({'op': 'career_board', 'set': 'classic', 'original': o}) for o in (False, True))
    check('the board shows play since the reset, or with the old record', b1['rows'][0]['kills'] == 5 and b2['rows'][0]['kills'] == 405
          and b1['rows'][0]['full'] == b2['rows'][0]['score'] > b1['rows'][0]['score'])
    c = link.ask({'op': 'career_card', 'name': 'Ann_Test'})
    check('anyone\'s card shows no claims', c['found'] and 'claims' not in c and c['values']['kills'] == 405, c)
    r = bob.signed('career_report', 'ps3', 'Old Soldier', 'that was me')
    check('a report freezes the claim', r['ok'] and ann.stats('kills')['kills'] == '5.0', r)
    check('an unsigned question gets nothing', link.ask({'op': 'career_me', 'key': ann.key})['found'] is False)
    # another key on the same PC (a recovery code entered): it is that account from then on
    carl, code = Game('Carl_Test', '127.0.0.23'), Game('Dora_Test', '127.0.0.23')
    code.pid = carl.pid
    carl.sign_in()
    code.sign_in()
    code.join(custom.gid)
    got = custom.read('career')
    check('a recovery code entered on a PC: the next join is that account\'s', got and got['pass'].split('.')[0] == code.key, got)
    # a provider that sends each connection from another address of its network
    b2 = Game('Emma_Test', '127.0.0.24')
    b2.sign_in()
    b2.source = '127.0.7.9'
    b2.join(custom.gid)
    got = custom.read('career')
    check('a join from another address of the same network finds its career', got and got['name'] == 'Emma_Test', got)
    # what a hosted match could not send comes again from its player's own game: counted once
    hosted = Server('127.0.0.35', 'Emma match', 18904, listed=False)
    row = [{'pass': got['pass'], 'add': {'deaths': 4}}]
    hosted.send({'op': 'career_put', 'stream': 'emmastream', 'n': 1, 'kind': 'reborn', 'rows': row})
    first = hosted.read('career_ok')
    own = Link('127.0.0.24')
    own.send({'op': 'career_link', 'name': 'LAN match', 'kind': 'classic', 'version': '0.4.8.13'})
    own.read('career_link')
    own.send({'op': 'career_put', 'stream': 'emmastream', 'n': 1, 'kind': 'reborn', 'rows': row})
    check('a message sent again by the player\'s game counts once', first['why'] == '' and own.read('career_ok')['why'] == 'again', first)
    # a server whose clock is a day behind, and one that is a day ahead
    now = int(time.time())
    for n, wrong in enumerate((-86400, 86400), 2):
        own.send({'op': 'career_put', 'stream': 'emmastream', 'n': n, 'kind': 'reborn', 'from': now + wrong - 10, 'at': now + wrong, 'now': now + wrong,
                  'rows': [{'pass': got['pass'], 'add': {'deaths': 1}}]})
        own.read('career_ok')
    card = b2.signed('career_me', 'reborn')
    check('a server\'s wrong clock changes nothing', card['week'].get('deaths') == card['values'].get('deaths'), (card.get('week'), card.get('values')))
    rows = {r['name']: r.get('counts') for r in link.ask({'op': 'list', 'version': '0.4.8.13'}, 'servers')['servers']}
    check('the list says what each server counts for', rows.get('Test classic') in ('classic', 'reborn'), rows)
    # a LAN match's voucher
    text = 'play|%d-%s|Bob_Test|%s' % (time.time() // 86400, os.urandom(8).hex(), bob.pid)
    m = {'op': 'career_voucher', 'key': bob.key, 'signed': text, 'sig': ed25519.sign(bob.seed, text.encode()).hex()}
    custom.send(m)
    got = custom.read('career')
    check('a LAN match\'s player, by the note their game signed', got and got['name'] == 'Bob_Test' and got['pass'], got)
    custom.send(dict(m, signed=text.replace('Bob', 'Rob')))
    check('a changed note is refused', custom.read('career', 1) is None)
    # a PC whose clock is years off: told what day it is, so its game signs again
    wrong = 'play|3-%s|Bob_Test|%s' % (os.urandom(8).hex(), bob.pid)
    wrong = dict(m, signed=wrong, sig=ed25519.sign(bob.seed, wrong.encode()).hex())
    lan = Link('127.0.0.36')
    lan.send({'op': 'career_link', 'name': 'LAN match', 'kind': 'classic', 'version': '0.4.8.13'})
    got = lan.read('career_link')
    check('a LAN match is told the time', got and abs(got.get('now', 0) - time.time()) < 5, got)
    got = lan.ask(wrong)
    check('a note of a wrong day is refused with the time', got and got['ok'] is False and got['why'] == 'date' and
          abs(got['now'] - time.time()) < 5, got)
    # one address that sends notes without end holds nobody up
    lan.s.sendall((json.dumps(dict(m, signed=text.replace('Bob', 'Rob'))) + '\n').encode() * 1500)
    slow = 0
    for _ in range(20):
        t = time.time()
        link.ask({'op': 'challenge'})
        slow = max(slow, time.time() - t)
    check('a flood of notes holds nobody up (%d ms)' % (slow * 1000), slow < 0.5)
    check('and is answered "busy"', any((lan.read('career_voucher') or {}).get('why') == 'busy' for _ in range(400)))
    # A LAN match's server on a link of its own, and matches hosted from the game: their host says whether they changed anything.
    for kind in ('classic', 'reborn'):
        lan = Link('127.0.0.33')
        lan.send({'op': 'career_link', 'name': 'LAN match', 'kind': kind, 'version': '0.4.8.13'})
        lan.read('career_link')
        lan.send(m)
        got = lan.read('career')
        check('a LAN match (%s) gets that career' % kind, got and got['kind'] == kind, got)
        lan.send({'op': 'career_put', 'stream': 'lan' + kind, 'n': 1, 'kind': kind, 'rows': [{'pass': got['pass'], 'add': {'deaths': 7}}]})
        r = lan.read('career_ok')
        check('and its counts are taken', r and r['why'] == '' and bob.signed('career_me', kind)['values'].get('deaths') == 7, r)
    hosted = Server('127.0.0.34', 'Bob match', 18903, custom_world=True, listed=False, original_match=True)
    got = hosted.ask(m, 'career')
    check('a match hosted from the game with nothing changed is Classic', got and got['kind'] == 'classic', got)
    hosted.send({'op': 'status', 'players': 1, 'map': 'Wake Island', 'custom_world': True, 'original_match': False})
    got = hosted.ask(m, 'career')
    check('and Reborn once its host changes something', got and got['kind'] == 'reborn', got)
    # an older game's leaderboard request
    b = link.ask({'op': 'leaderboard'})
    check('an older game still gets a leaderboard', b['rows'] and b['rows'][0]['name'] == 'Ann_Test', b)
    r = ann.signed('stats_put', 'Ann_Test', '999999', '5', '5', '', '1,7')
    b = link.ask({'op': 'career_board', 'set': 'classic'})
    check('a game\'s own word for its score counts nowhere', b['rows'][0]['score'] == 50 and r['ok'], b)
    return ann


def lan_word(d, main, want):
    """What a LAN backend (the server manager's) tells a player's game about where the match's results go."""
    global REG
    p = subprocess.Popen([sys.executable, '-I', os.path.join(ROOT, 'server', 'plasma.py'), '--lan', '--host', HOST, '--port', '18441',
                          '--theater-host', HOST, '--theater-port', '18446', '--registry-port', '18450', '--log', os.path.join(d, 'lan.log')]
                         + (['--careers-main', main] if main else []), stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)
    was, REG = REG, 18450
    try:
        got = None
        for _ in range(50):
            try:
                got = Link().ask({'op': 'career_voucher', 'key': 'a' * 64, 'signed': 'play|1|x|1', 'sig': 'b' * 128})
                if got and got.get('counts') == want:
                    break
            except OSError:
                pass
            time.sleep(0.1)
        check('a LAN backend says "%s"' % want, got and got.get('ok') and got.get('counts') == want, got)
        # Its servers wait to be told what they count for before they link to the main backend (careers.cpp OwnLinkThread).
        server = Server('127.0.0.34', 'Manager LAN', 18499)
        now = {'op': 'status', 'players': 1, 'map': 'Wake Island', 'custom_world': False}
        server.send(now)
        got = server.read('career_kind')
        check('a LAN backend tells its server it is Classic', got and got['kind'] == 'classic', got)
        server.send(dict(now, custom_world=True))
        got = server.read('career_kind')
        check('and Reborn once its world is customised', got and got['kind'] == 'reborn', got)
        Link().ask({'op': 'career_voucher', 'key': 'a' * 64, 'signed': 'play|1|x|1', 'sig': 'b' * 128})
        check('a player\'s note is passed on to it', server.read('career_voucher'))
    finally:
        REG = was
        p.terminate()
        p.wait()


def trouble(d, link, server, ann):
    """The careers' database cannot answer for a while: nobody is thrown out, and nothing is lost."""
    db = sqlite3.connect(os.path.join(d, 'careers.db'), isolation_level=None)
    ann.join(server.gid)
    card = server.read('career')['pass']
    was = ann.signed('career_me', 'reborn')['values']['kills']
    db.execute('alter table career rename to career_away')
    server.n += 1
    m = {'op': 'career_put', 'stream': server.stream, 'n': server.n, 'kind': 'reborn', 'rows': [{'pass': card, 'add': {'kills': 6}}]}
    server.send(m)
    check('a database in trouble: the message is not confirmed', server.read('career_ok', 1) is None)
    check('a player still joins', bool(ann.join(server.gid)))
    check('the menus get an answer', ann.signed('career_me', 'reborn').get('why') == 'busy' and
          link.ask({'op': 'career_board', 'set': 'classic'})['rows'] == [])
    listed = [r['name'] for r in link.ask({'op': 'list', 'version': '0.4.8.13'}, 'servers')['servers']]
    check('the servers stay in the list', 'Test classic' in listed, listed)
    db.execute('alter table career_away rename to career')
    db.close()
    r = server.ask(m, 'career_ok')
    check('and it counts once the database is back', r and r['why'] == '' and
          ann.signed('career_me', 'reborn')['values']['kills'] == was + 6, r)


def no_database(d):
    """A database that cannot be opened at all: the servers and the list work without it."""
    global REG
    p = subprocess.Popen([sys.executable, '-I', os.path.join(ROOT, 'server', 'plasma.py'), '--host', HOST, '--port', '18441',
                          '--theater-host', HOST, '--theater-port', '18446', '--registry-port', '18450', '--log', os.path.join(d, 'none.log'),
                          '--careers', os.path.join(d, 'originals.db', 'careers.db')], stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)
    was, REG = REG, 18450
    try:
        got = None
        for _ in range(50):
            try:
                got = Link().ask({'op': 'list', 'version': '0.4.8.13'}, 'servers')
                break
            except OSError:
                time.sleep(0.1)
        check('a database that does not open: the backend runs', got is not None, got)
        check('and says so in its log', 'THE DATABASE DOES NOT OPEN' in open(os.path.join(d, 'none.log')).read())
    finally:
        REG = was
        p.terminate()
        p.wait()


def main():
    d = tempfile.mkdtemp(prefix='bfcareer_')
    old = {'sc_general': 5000, 'kills': 400, 'deaths': 200, 'rank': 7, 'score': 5000}
    test_careers.make_archive(os.path.join(d, 'originals.db'), [(1, 'ps3', 'Old Soldier', 5000, old)])
    log = os.path.join(d, 'plasma.log')

    def start():
        p = subprocess.Popen([sys.executable, '-I', os.path.join(ROOT, 'server', 'plasma.py'), '--host', HOST, '--port', str(FESL),
                              '--theater-host', HOST, '--theater-port', str(THEATER), '--registry-port', str(REG), '--accounts',
                              os.path.join(d, 'accounts.json'), '--careers', os.path.join(d, 'careers.db'), '--career-archive',
                              os.path.join(d, 'originals.db'), '--log', log, '--accounts-save-every', '0.5', '--login-delay', '0'],
                             stdout=open(os.path.join(d, 'out.txt'), 'a'), stderr=subprocess.STDOUT)
        for _ in range(50):
            try:
                socket.create_connection((HOST, REG), 0.2).close()
                return p
            except OSError:
                time.sleep(0.1)
        return p
    p = start()
    try:
        link, classic = Link(), Server('127.0.0.31', 'Test classic', 18901)
        ann = run(link, classic, Server('127.0.0.32', 'Test custom', 18902, custom_world=True, listed=False))
        trouble(d, link, classic, ann)
        no_database(d)
        lan_word(d, '', 'no')
        lan_word(d, '%s:%d' % (HOST, REG), 'yes')
        lan_word(d, HOST + ':18499', 'later')
        time.sleep(1)
        p.terminate()  # as a crash: nothing is told to save
        p.wait()
        p = start()
        check('everything is there after a crash', ann.signed('career_me', 'reborn')['values']['kills'] == 16)
        again = Server('127.0.0.32', 'Test custom', 18902, custom_world=True, listed=False)
        ann.log_in()                                                   # (the game's own sign in alone)
        ann.join(again.gid)
        got = again.read('career')
        check('and who is signed in too', got and got['pass'].split('.')[0] == ann.key, got)
    finally:
        p.terminate()
        p.wait()
        if FAILS:
            print(open(os.path.join(d, 'out.txt')).read()[-3000:])
    print('FAILED: %s' % FAILS if FAILS else 'ALL PASSED')
    return not FAILS


if __name__ == '__main__':
    sys.exit(0 if main() else 1)
