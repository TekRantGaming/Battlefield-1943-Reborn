"""Tests of gmhost.py's voice and text chat relay (class Comms, docs/COMMS-PLAN.md) without a game: a stand in host
with players joined from their addresses, and the packets the games send. Run: python -I server/test_comms.py"""
import os
import struct
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gmhost  # noqa: E402

MAGIC = gmhost.COMMS


class Sent:
    def __init__(self):
        self.packets = []

    def sendto(self, data, addr):
        self.packets.append((addr, data))


class Player:
    def __init__(self, name):
        self.name = name


class Peer:
    def __init__(self, name, addr):
        self.state, self.player, self.addr = 'joined', Player(name), addr


class Host:
    def __init__(self, players):
        self.transport = Sent()
        self.peers = {addr: Peer(name, addr) for name, addr in players}
        self.notes = []

    def note(self, text):
        self.notes.append(text)

    def muted(self, client):
        return None  # no ban list here: nobody is muted (GameHost.muted)


def text8(s):
    b = s.encode('utf-8')
    return bytes([len(b)]) + b


def hello(name, team=0, squad=0):
    return bytes([gmhost.C_HELLO, gmhost.COMMS_PROTOCOL, team, squad]) + text8(name)


def state(cid, team, squad, pos=(0.0, 0.0, 0.0), flags=1):
    return bytes([gmhost.C_STATE]) + struct.pack('>HBBBfff', cid, team, squad, flags, *pos)


def chat(cid, msg, channel, text):
    raw = text.encode('utf-8')
    return bytes([gmhost.C_CHAT]) + struct.pack('>HHBB', cid, msg, channel, len(raw)) + raw


def voice(cid, seq, pos, frame=b'\x00' * 164):
    return bytes([gmhost.C_VOICE]) + struct.pack('>HHfffBH', cid, seq, *pos, 1, len(frame)) + frame


# Game addresses (port 1000) and each game's comms socket (another port, the same IP).
A, B, C, D = ('10.0.0.1', 1000), ('10.0.0.2', 1000), ('10.0.0.3', 1000), ('10.0.0.4', 1000)
CA, CB, CC, CD = ('10.0.0.1', 50001), ('10.0.0.2', 50002), ('10.0.0.3', 50003), ('10.0.0.4', 50004)


class CommsTest(unittest.TestCase):
    def setUp(self):
        self.host = Host([('Alpha', A), ('Bravo', B), ('Charlie', C), ('Delta', D)])
        self.comms = gmhost.Comms(self.host)

    def sent(self, kind=None):
        out = [(addr, data[9:]) for addr, data in self.host.transport.packets
               if data[:8] == MAGIC and (kind is None or data[8] == kind)]
        self.host.transport.packets.clear()
        return out

    def join(self, name, addr, team, squad, pos=(0.0, 0.0, 0.0)):
        self.comms.receive(hello(name, team, squad), addr)
        welcome = self.sent(gmhost.C_WELCOME)
        self.assertEqual(len(welcome), 1)
        cid = struct.unpack_from('>H', welcome[0][1])[0]
        self.comms.receive(state(cid, team, squad, pos), addr)
        return cid

    def test_hello_needs_a_player_in_the_game_from_the_same_ip(self):
        self.comms.receive(hello('Nobody'), ('10.0.0.9', 5000))
        self.assertEqual(self.sent(gmhost.C_REFUSED)[0][1][0], 1)
        self.comms.receive(hello('Alpha'), ('10.0.0.9', 5000))  # Alpha's name from another IP
        self.assertEqual(self.sent(gmhost.C_REFUSED)[0][1][0], 1)
        self.host.peers[B].state = 'joining'
        self.comms.receive(hello('Bravo'), CB)  # not joined yet
        self.assertEqual(self.sent(gmhost.C_REFUSED)[0][1][0], 1)
        self.comms.receive(bytes([gmhost.C_HELLO, 99, 0, 0]) + text8('Alpha'), CA)  # another protocol
        self.assertEqual(self.sent(gmhost.C_REFUSED)[0][1][0], 2)
        self.comms.receive(hello('Alpha'), CA)
        self.assertEqual(len(self.sent(gmhost.C_WELCOME)), 1)

    def test_packets_before_hello_are_refused(self):
        self.comms.receive(chat(1, 1, gmhost.CHAT_ALL, 'hi'), CA)
        self.assertEqual(self.sent(gmhost.C_REFUSED)[0][1][0], 3)

    def test_ids_kept_across_a_rejoin(self):
        first = self.join('Alpha', CA, 1, 1)
        self.comms.receive(bytes([gmhost.C_BYE]) + struct.pack('>H', first), CA)
        again = self.join('Alpha', ('10.0.0.1', 50111), 1, 1)
        self.assertEqual(first, again)

    def test_chat_channels(self):
        a = self.join('Alpha', CA, 1, 1)
        self.join('Bravo', CB, 1, 1)
        self.join('Charlie', CC, 1, 2)
        self.join('Delta', CD, 2, 1)
        self.sent()

        def receivers(channel, text):
            self.comms.receive(chat(a, len(text), channel, text), CA)
            got = self.sent(gmhost.C_CHAT_RELAY)
            for addr, body in got:
                frm, msg, ch, team = struct.unpack_from('>HHBB', body)
                n = body[6]
                self.assertEqual((frm, ch, team, body[7:7 + n].decode()), (a, channel, 1, 'Alpha'))
                self.assertEqual(body[8 + n:].decode(), text)
            return sorted({addr for addr, _ in got}), len(got)

        self.assertEqual(receivers(gmhost.CHAT_ALL, 'to all'), ([CA, CB, CC, CD], 8))  # each twice
        self.comms.receive(chat(a, len('to all'), gmhost.CHAT_ALL, 'to all'), CA)  # the game's second copy
        self.assertEqual(self.sent(gmhost.C_CHAT_RELAY), [])
        self.assertEqual(receivers(gmhost.CHAT_TEAM, 'to team'), ([CA, CB, CC], 6))
        self.assertEqual(receivers(gmhost.CHAT_SQUAD, 'to squad'), ([CA, CB], 4))

    def test_team_and_squad_chat_need_them_known(self):
        a = self.join('Alpha', CA, 0, 0)
        self.join('Bravo', CB, 0, 0)
        self.join('Delta', CD, 2, 1)
        self.sent()
        for channel in (gmhost.CHAT_TEAM, gmhost.CHAT_SQUAD):
            self.comms.receive(chat(a, channel, channel, 'secret'), CA)
            self.assertEqual(self.sent(gmhost.C_CHAT_RELAY), [])
        self.comms.receive(state(a, 2, 0), CA)  # a team now, still no squad
        self.comms.receive(chat(a, 9, gmhost.CHAT_SQUAD, 'secret'), CA)
        self.assertEqual(self.sent(gmhost.C_CHAT_RELAY), [])
        self.comms.receive(chat(a, 10, gmhost.CHAT_TEAM, 'team two'), CA)
        self.assertEqual(sorted({addr for addr, _ in self.sent(gmhost.C_CHAT_RELAY)}), [CA, CD])

    def test_chat_limit_and_bad_input(self):
        a = self.join('Alpha', CA, 1, 1)
        self.sent()
        for i in range(8):
            self.comms.receive(chat(a, i, gmhost.CHAT_ALL, 'spam %d' % i), CA)
        self.assertEqual(len(self.sent(gmhost.C_CHAT_RELAY)), 5 * 2)  # 5 in 5 s
        self.comms.receive(chat(a, 50, 7, 'no such channel'), CA)
        self.comms.receive(bytes([gmhost.C_CHAT, 0]), CA)  # cut short
        self.comms.receive(chat(a, 51, gmhost.CHAT_ALL, '   '), CA)
        self.assertEqual(self.sent(gmhost.C_CHAT_RELAY), [])

    def test_voice_goes_to_both_teams_within_range_never_back(self):
        a = self.join('Alpha', CA, 1, 1, (0.0, 0.0, 0.0))
        self.join('Bravo', CB, 1, 1, (30.0, 0.0, 0.0))
        self.join('Charlie', CC, 2, 1, (0.0, 0.0, 70.0))   # the other team, in range
        self.join('Delta', CD, 2, 1, (500.0, 0.0, 0.0))    # out of range
        self.sent()
        self.comms.receive(voice(a, 1, (0.0, 0.0, 0.0)), CA)
        got = self.sent(gmhost.C_VOICE_RELAY)
        self.assertEqual(sorted(addr for addr, _ in got), [CB, CC])
        frm, seq = struct.unpack_from('>HH', got[0][1])
        self.assertEqual((frm, seq), (a, 1))
        self.assertEqual(len(got[0][1]), 2 + 17 + 164)

    def test_voice_rate_limit(self):
        a = self.join('Alpha', CA, 1, 1)
        self.join('Bravo', CB, 1, 1)
        self.sent()
        for i in range(100):
            self.comms.receive(voice(a, i, (0.0, 0.0, 0.0)), CA)
        self.assertLessEqual(len(self.sent(gmhost.C_VOICE_RELAY)), 60)

    def test_tick_drops_players_who_left_and_sends_the_roster(self):
        self.join('Alpha', CA, 1, 1)
        self.join('Bravo', CB, 2, 3)
        self.sent()
        self.comms.tick(10 ** 9)  # far later: both silent too long
        self.assertEqual(self.comms.clients, {})
        a = self.join('Alpha', CA, 1, 1)
        self.join('Bravo', CB, 2, 3)
        del self.host.peers[B]  # Bravo left the game
        self.sent()
        self.comms.roster_at = 0
        import time
        self.comms.tick(time.monotonic())
        roster = self.sent(gmhost.C_ROSTER)
        self.assertEqual([addr for addr, _ in roster], [CA])
        body = roster[0][1]
        self.assertEqual(body[0], 1)
        self.assertEqual(struct.unpack_from('>HBB', body, 1), (a, 1, 1))

    def test_broadcast_reaches_everyone_and_a_player_who_links_while_it_shows(self):
        import time
        self.join('Alpha', CA, 1, 1)
        self.join('Bravo', CB, 2, 3)
        self.sent()
        self.comms.broadcast('This server will restart in 5 minutes', 'restart', 10)
        self.comms.tick(time.monotonic() + 1.0)
        got = self.sent(gmhost.C_BROADCAST)
        self.assertEqual(sorted(a for a, _ in got), [CA] * 3 + [CB] * 3)  # three times each: it is UDP
        body = got[0][1]
        self.assertEqual(struct.unpack_from('>HBB', body), (1, 2, 10))  # the first, a restart, ten seconds on screen
        self.assertEqual(body[5:5 + body[4]].decode('utf-8'), 'This server will restart in 5 minutes')
        self.assertTrue(all(b == body for _, b in got))
        # Charlie links while the message is still on the others' screens: it gets it too, with its welcome.
        self.comms.receive(hello('Charlie', 1, 1), CC)
        self.assertEqual([a for a, _ in self.sent(gmhost.C_BROADCAST)], [CC])
        # A second hello from the same player (the games repeat it) does not send it again.
        self.comms.receive(hello('Charlie', 1, 1), CC)
        self.assertEqual(self.sent(gmhost.C_BROADCAST), [])
        # Once its time is over a new player gets nothing.
        self.comms.broadcast_last = (time.monotonic() - 1, body)
        self.comms.receive(hello('Delta', 2, 1), CD)
        self.assertEqual(self.sent(gmhost.C_BROADCAST), [])

    def test_broadcast_text_is_cleaned_and_kinds_are_numbered(self):
        import time
        self.join('Alpha', CA, 1, 1)
        self.sent()
        self.comms.broadcast('  Hello\n\tthere \x07 ' + 'x' * 300, 'custom', 99)
        self.comms.broadcast('', 'update', 10)  # nothing to say: not sent
        self.comms.broadcast('New version', 'update', 1)
        self.comms.tick(time.monotonic() + 1.0)
        bodies = sorted({b for _, b in self.sent(gmhost.C_BROADCAST)})
        self.assertEqual(len(bodies), 2)
        first, second = bodies
        self.assertEqual(struct.unpack_from('>HBB', first), (1, 0, 30))  # custom; at most 30 s on screen
        said = first[5:5 + first[4]].decode('utf-8')
        self.assertTrue(said.startswith('Hello there x') and len(said) == 200)
        self.assertEqual(struct.unpack_from('>HBB', second), (2, 1, 3))  # a game update; at least 3 s
        self.assertEqual(second[5:5 + second[4]].decode('utf-8'), 'New version')

    def test_broadcast_file_sends_each_new_message_once(self):
        import json
        import tempfile
        import time
        self.join('Alpha', CA, 1, 1)
        self.sent()
        path = os.path.join(tempfile.mkdtemp(prefix='bfbc_'), 'broadcast.json')
        self.comms.broadcast_file = path

        def write(seq, text, kind='custom'):
            with open(path, 'w', encoding='utf-8') as f:
                json.dump({'seq': seq, 'kind': kind, 'text': text, 'seconds': 10}, f)

        now = time.monotonic()
        write(7, 'left from the last run')
        self.comms.tick(now)  # the host's first look: what is there was for an earlier run
        self.comms.tick(now + 2)
        self.assertEqual(self.sent(gmhost.C_BROADCAST), [])
        write(8, 'Game has updated to a new version server restarting in 10 minutes', 'update')
        self.comms.tick(now + 3)
        self.comms.tick(now + 5)
        got = self.sent(gmhost.C_BROADCAST)
        self.assertEqual(len(got), 3)
        self.assertEqual(got[0][1][2], 1)  # a game update
        self.comms.tick(now + 6)  # the same file again: nothing new
        self.comms.tick(now + 8)
        self.assertEqual(self.sent(gmhost.C_BROADCAST), [])
        with open(path, 'w', encoding='utf-8') as f:
            f.write('{"seq": 9, "text": ')  # half written: skipped, and the host goes on
        self.comms.tick(now + 9)
        write(10, 'This server will restart in 1 minute', 'restart')
        self.comms.tick(now + 10)
        self.comms.tick(now + 12)
        self.assertEqual(len(self.sent(gmhost.C_BROADCAST)), 3)

    def test_balance_file_tells_the_players(self):
        import json
        import tempfile
        import time
        self.join('Alpha', CA, 1, 1)
        self.join('Bravo', CB, 1, 2)
        self.join('Delta', CD, 2, 1)
        self.sent()
        path = os.path.join(tempfile.mkdtemp(prefix='bfbal_'), 'balance.txt')
        self.comms.balance_file = path

        def add(*events, mode='a'):
            with open(path, mode, encoding='utf-8') as f:
                for e in events:
                    f.write(json.dumps(e) + '\n')

        def chat_lines():
            out = []
            for addr, body in self.sent(gmhost.C_CHAT_RELAY):
                frm, msg, ch, team = struct.unpack_from('>HHBB', body)
                n = body[6]
                out.append((addr, frm, ch, body[7:7 + n].decode(), body[8 + n:].decode()))
            return out

        now = time.monotonic()
        add({'seq': 1, 'kind': 'moved', 'name': 'Alpha', 'team': 1, 'to': 2}, mode='w')
        self.comms.tick(now)  # the host's first look: an earlier run's lines are not told
        add({'seq': 2, 'kind': 'warn', 'name': '', 'team': 1, 'to': 2})
        self.comms.tick(now + 1)
        lines = chat_lines()
        self.assertEqual(sorted({l[0] for l in lines}), [CA, CB])  # the bigger team only, twice each
        self.assertEqual(len(lines), 4)
        self.assertEqual(lines[0][1:4], (0, gmhost.CHAT_TEAM, 'Server'))
        self.assertIn('next US player', lines[0][4])
        add({'seq': 3, 'kind': 'moved', 'name': 'Bravo', 'team': 1, 'to': 2})
        self.comms.tick(now + 2)
        boxes = self.host.transport.packets[:]
        lines = chat_lines()
        self.assertEqual(sorted({l[0] for l in lines}), [CA, CB, CD])
        self.assertEqual(lines[0][4], 'Bravo was moved to Japan to even the teams')
        told = [(addr, data[9:]) for addr, data in boxes if data[8] == gmhost.C_BROADCAST]
        self.assertEqual({addr for addr, _ in told}, {CB})  # the message box: the moved player only
        self.assertIn('No points lost', told[0][1][5:].decode())
        add({'seq': 4, 'kind': 'refused', 'name': 'Delta', 'team': 2, 'to': 1})
        with open(path, 'a', encoding='utf-8') as f:
            f.write('{"seq": 5, "kind": "mo')  # half written: read once it is whole
        self.comms.tick(now + 3)
        told = self.sent(gmhost.C_BROADCAST)
        self.assertEqual({addr for addr, _ in told}, {CD})
        self.assertIn('refused', told[0][1][5:].decode())
        with open(path, 'a', encoding='utf-8') as f:
            f.write('ved", "name": "Delta", "team": 2, "to": 1}\n')
        self.comms.tick(now + 4)
        self.assertEqual(chat_lines()[0][4], 'Delta was moved to US to even the teams')
        add({'seq': 1, 'kind': 'moved', 'name': 'Alpha', 'team': 2, 'to': 1}, mode='w')  # the server started again
        self.comms.tick(now + 5)
        self.assertEqual(chat_lines()[0][4], 'Alpha was moved to US to even the teams')


    def test_squads_requests_out_and_answers_in(self):
        """Squad management (docs/SQUADS.md): a game's SQUAD is a line in a file of the server's inbox; the server's
        notes go to their player three times, its state to everyone every 2 s."""
        import json
        import tempfile
        import time
        cid = self.join('Alpha', CA, 1, 1)
        self.join('Bravo', CB, 1, 0)
        for c in self.comms.clients.values():
            if c.name == 'Bravo':
                c.name = '[TAG]Bravo'  # its clan tag shown (a note names the plain name)
        self.sent()
        d = tempfile.mkdtemp(prefix='bfsquad_')
        self.comms.squad_inbox = os.path.join(d, 'squads')
        self.comms.squad_events = os.path.join(d, 'squads.txt')
        self.comms.receive(bytes([gmhost.C_SQUAD]) + bytes([1, 3]) + text8(''), CA)  # Alpha: join squad 3
        self.comms.receive(bytes([gmhost.C_SQUAD]) + bytes([8, 0]) + text8('Bra\tvo'), CA)  # invite, a tab in it
        files = sorted(os.listdir(self.comms.squad_inbox))
        self.assertEqual(len(files), 2)
        self.assertTrue(all(f.endswith('.txt') for f in files))
        with open(os.path.join(self.comms.squad_inbox, files[0]), encoding='utf-8') as f:
            self.assertEqual(f.read(), 'Alpha\t1\t3\t\n')
        with open(os.path.join(self.comms.squad_inbox, files[1]), encoding='utf-8') as f:
            self.assertEqual(f.read(), 'Alpha\t8\t0\tBra vo\n')
        with open(self.comms.squad_events, 'w', encoding='utf-8') as f:
            f.write(json.dumps({'seq': 1, 'kind': 'note', 'to': 'Bravo', 'note': 2, 'squad': 3, 'name': 'Alpha'}) + '\n')
            f.write(json.dumps({'seq': 2, 'kind': 'state', 'us': 8, 'japan': 0, 'leaders': [[1, 3, 'Alpha']]}) + '\n')
        now = time.monotonic()
        self.comms.tick(now)
        packets = self.host.transport.packets[:]  # (sent() takes them all)
        notes = self.sent(gmhost.C_SQUAD_NOTE)
        self.assertEqual([a for a, _ in notes], [CB] * 3)  # "[TAG]Bravo" is Bravo
        nid, kind, squad = struct.unpack_from('>HBB', notes[0][1])
        self.assertEqual((kind, squad, notes[0][1][5:].decode()), (2, 3, 'Alpha'))
        self.host.transport.packets[:] = packets
        state = self.sent(gmhost.C_SQUADS)
        self.assertEqual(sorted(a for a, _ in state), sorted([CA, CB]))
        self.assertEqual(state[0][1], bytes([1, 0, 0, 8, 0, 0, 0, 1, 1, 3]) + text8('Alpha'))
        self.comms.tick(now + 1)
        self.assertEqual(self.sent(gmhost.C_SQUADS), [])  # not again before 2 s
        self.comms.tick(now + 2.5)
        self.assertEqual([a for a, _ in self.sent(gmhost.C_SQUADS)], [CA])  # (the stand-in host drops "[TAG]Bravo")
        self.assertTrue(cid)

    def test_squad_requests_limited(self):
        """At most 5 squad requests in 5 s from a player; none at all past SQUAD_INBOX_MAX files waiting; a state
        change is sent at most every half second; a bad events line skips only itself."""
        import json
        import tempfile
        import time
        self.join('Alpha', CA, 1, 1)
        self.join('Bravo', CB, 1, 0)
        self.sent()
        d = tempfile.mkdtemp(prefix='bfsquad_')
        self.comms.squad_inbox = os.path.join(d, 'squads')
        self.comms.squad_events = os.path.join(d, 'squads.txt')
        for _ in range(8):  # make private, public, private ... as fast as the game can send them
            self.comms.receive(bytes([gmhost.C_SQUAD]) + bytes([4, 1]) + text8(''), CA)
        self.assertEqual(len(os.listdir(self.comms.squad_inbox)), 5)
        self.comms.receive(bytes([gmhost.C_SQUAD]) + bytes([1, 2]) + text8(''), CB)  # another player is not held up
        self.assertEqual(len(os.listdir(self.comms.squad_inbox)), 6)
        for c in self.comms.clients.values():
            c.squad_times = []  # the 5 s over
        for i in range(gmhost.SQUAD_INBOX_MAX):
            open(os.path.join(self.comms.squad_inbox, 'x%04d.txt' % i), 'w').close()
        self.comms.receive(bytes([gmhost.C_SQUAD]) + bytes([3, 0]) + text8(''), CB)
        self.assertEqual(len(os.listdir(self.comms.squad_inbox)), gmhost.SQUAD_INBOX_MAX + 6)  # no server reading
        now = time.monotonic()
        with open(self.comms.squad_events, 'w', encoding='utf-8') as f:
            f.write(json.dumps({'seq': 1, 'kind': 'state', 'us': 2, 'japan': 0, 'leaders': []}) + '\n')
        self.comms.tick(now)
        self.assertEqual(len(self.sent(gmhost.C_SQUADS)), 2)
        with open(self.comms.squad_events, 'a', encoding='utf-8') as f:
            f.write('{"seq": 2, "kind": "note", "to": "Alpha", "note": "x"}\n')  # a bad line: skipped, not the rest
            f.write(json.dumps({'seq': 3, 'kind': 'state', 'us': 0, 'japan': 0, 'leaders': []}) + '\n')
        self.comms.squad_looked = 0
        self.comms.tick(now + 0.3)
        self.assertEqual(self.sent(gmhost.C_SQUADS), [])  # changed, but not again within half a second
        self.comms.tick(now + 0.6)
        state = self.sent(gmhost.C_SQUADS)
        self.assertEqual(len(state), 2)
        self.assertEqual(state[0][1][:4], bytes([1, 0, 0, 0]))  # the second state, after the bad line

    def test_events_christmas_switch(self):
        """The event server's events.json: {"christmas": true} sends C_EVENTS flag 1 to every player every 2 s; a
        change is told at once; no file, a bad file or false is 0."""
        import json
        import tempfile
        import time
        self.join('Alpha', CA, 1, 1)
        self.join('Bravo', CB, 2, 0)
        self.sent()
        d = tempfile.mkdtemp(prefix='bfevents_')
        self.comms.events_file = os.path.join(d, 'events.json')
        now = time.monotonic()
        self.comms.tick(now)
        ev = self.sent(gmhost.C_EVENTS)
        self.assertEqual(sorted(a for a, _ in ev), sorted([CA, CB]))
        self.assertEqual(ev[0][1], bytes([1, 0]))  # no file: off
        with open(self.comms.events_file, 'w', encoding='utf-8-sig') as f:  # with a byte order mark (PowerShell, Notepad)
            json.dump({'christmas': True}, f)
        self.comms.tick(now + 1)
        self.assertEqual(self.sent(gmhost.C_EVENTS), [])  # the file looked at every 2 s
        self.comms.tick(now + 2.1)
        ev = self.sent(gmhost.C_EVENTS)
        self.assertEqual([b for _, b in ev], [bytes([1, 1])] * 2)  # on, at once for both
        self.comms.tick(now + 3)
        self.assertEqual(self.sent(gmhost.C_EVENTS), [])
        self.comms.tick(now + 4.2)
        self.assertEqual([b for _, b in self.sent(gmhost.C_EVENTS)], [bytes([1, 1])] * 2)  # again every 2 s
        with open(self.comms.events_file, 'w', encoding='utf-8') as f:
            f.write('{"christmas": "yes"')  # broken: off
        self.comms.tick(now + 6.3)
        self.assertEqual([b for _, b in self.sent(gmhost.C_EVENTS)], [bytes([1, 0])] * 2)
        with open(self.comms.events_file, 'w', encoding='utf-8') as f:
            json.dump({'christmas': True, 'note': 'Christmas 2026'}, f)
        self.comms.tick(now + 8.4)
        self.assertEqual([b for _, b in self.sent(gmhost.C_EVENTS)], [bytes([1, 1])] * 2)
        os.remove(self.comms.events_file)
        self.comms.tick(now + 10.5)
        self.assertEqual([b for _, b in self.sent(gmhost.C_EVENTS)], [bytes([1, 0])] * 2)  # file gone: off

if __name__ == '__main__':
    unittest.main(verbosity=2)
