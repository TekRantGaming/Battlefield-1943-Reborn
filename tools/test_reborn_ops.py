"""Reborn Operations (server/gmhost.py World, 1 Dec 2026) without the game: a World on a stand in host and clock, with
the server's rotation_event.txt and match.txt written by hand as server_rotation.cpp and match_rules.cpp write them.

Checks: the first time until the rotation says; the first read of the pair file (a host that just started, perhaps
mid-round) takes the time and the round's progress; a dawn round's storm, fog depth and wind; an admin's F9 hold; the
switch to a night round as the next level loads (hour 18:30 at once, clear, the games' own surface fog, the server's
own wind, the holds gone, flag 16 off); the last round's storm rows still in match.txt passed over; the new round's
chat line with the next round; a restart of the same level keeps the time (never counted from the rounds); a host
restarted mid-round; night to dawn; an old Night Ops server as before.

    python -I tools/test_reborn_ops.py
"""
import os
import struct
import sys
import tempfile
import types

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'server'))
for k in ('BF_DEV_NIGHT_RAMP', 'BF_DEV_EVENT_RAMP', 'BF_DEV_DAYBREAK_MINUTES'):
    os.environ.pop(k, None)
import gmhost  # noqa: E402

FAILS = []
KEY = 'test-admin-key'
near = lambda a, b, e=1e-4: abs(a - b) < e
NIGHT, DAWN = gmhost.World.NIGHT_OPS_HOUR, gmhost.World.DAYBREAK_HOUR


def check(what, ok, detail=''):
    print('%s  %s%s' % ('PASS' if ok else 'FAIL', what, '' if ok else '   ' + str(detail)[:400]))
    if not ok:
        FAILS.append(what)


class Clock:
    def __init__(self):
        self.t = 1000.0

    def monotonic(self):
        return self.t


CLOCK = Clock()
gmhost.time = types.SimpleNamespace(monotonic=CLOCK.monotonic, time=lambda: 0.0)


class Host:
    players = ['Tester']

    def __init__(self):
        self.notes, self.sent, self.peers, self.chat = [], [], {}, []
        self.transport = types.SimpleNamespace(sendto=lambda data, addr: self.sent.append(data))
        self.comms = types.SimpleNamespace(joined_player=lambda name, addr: False,
                                           server_chat=lambda t, team=0: self.chat.append(t))

    def note(self, text):
        self.notes.append(text)
        print('      GMHOST ' + text)

    def player_names(self):
        return list(self.players)


DIR = tempfile.mkdtemp(prefix='reborn_ops_')
EVENT, MATCH = os.path.join(DIR, 'rotation_event.txt'), os.path.join(DIR, 'match.txt')


def deal(seq, time_, title, next_time, next_title):
    with open(EVENT, 'w', encoding='utf-8') as f:
        f.write('%d\t%s\t%s\t%s\t%s\n' % (seq, time_, title, next_time, next_title))


def match(round_, left, tickets=175):
    with open(MATCH, 'w', encoding='utf-8') as f:
        f.write('%u %.3f %d\n' % (round_, left, tickets))


def world(event='reborn_ops', times='night,dawn', night=False, wind=0.3, rate=0.33, cloud_height=450):
    host = Host()
    w = gmhost.World(host)
    args = types.SimpleNamespace(night=night, daybreak=False, day_night=False, time=16.0, day_minutes=0,
                                 cloud_cover=0.35, cloud_rate=rate, weather=0.0, fog=0.0, ground_fog=0.0, wind=wind,
                                 cloud_height=cloud_height, match_file=MATCH, admins='', admin_key=KEY, event=event, times=times,
                                 event_file=EVENT)
    w.configure(args)
    return w, host


def text(s):
    raw = s.encode('utf-8')
    return bytes([len(raw)]) + raw


def ask(key='not-it', change=None, touched=None):
    flags = 1 if change else 4
    b = bytes([1, flags]) + text('Admin') + text(key)
    if not change:
        return b + b'\xff\xff'
    c = change
    b += bytes([1 if c['day_night'] else 0]) + struct.pack('>8f', c['hour'], c['day_minutes'], c['cover'], c['rate'],
                                                           c['weather'], c['fog'], c['ground_fog'], c['wind'])
    b += struct.pack('>f', c['cloud_height']) + bytes([0, 0]) + struct.pack('>ff', 0.5, 0.7)
    if touched is not None:
        b += struct.pack('>H', touched)
    return b


def answer(w, host, body=None):
    host.sent.clear()
    w.receive(body or ask(), ('127.0.0.1', 5000))
    r = host.sent[0]
    assert r[:8] == b'BF43WRLR'
    vals = struct.unpack_from('>8f', r, 10)
    tail = (r[71],) + struct.unpack_from('>ff', r, 72)
    return r[9], vals, tail


def step(seconds=0.6):
    CLOCK.t += seconds


for f in (EVENT, MATCH):
    if os.path.exists(f):
        os.remove(f)

# --- a Reborn Operations host before the server's rotation has said anything: its first time
w, host = world(times='night,dawn')
check('configured as Reborn Operations, the first time (night) until the rotation says',
      w.reborn_ops and w.night_ops and not w.daybreak and w.times == ['night', 'dawn'], (w.reborn_ops, w.times))
flags, vals, tail = parse = answer(w, host)
check('answer: an event server (4), not Daybreak (16 off), held at 18:30', flags & 4 and not flags & 16 and
      near(vals[0], NIGHT), (flags, vals[0]))

# --- the server's first round: dawn on Wake Island (the host's first read), round 1 under way
deal(1, 'dawn', 'Wake Island', 'night', 'Iwo Jima')
match(1, 1.0)
step()
flags, vals, tail = answer(w, host)
check('first read: Daybreak on Wake Island, 06:10, flag 16, surface fog 1.2 m / 0.6',
      w.daybreak and flags & 16 and near(vals[0], DAWN) and near(tail[1], 1.2) and near(tail[2], 0.6), (flags, vals, tail))
check('the next round known: Night Ops on Iwo Jima', w.next_said() == 'Night Ops on Iwo Jima', w.next_said())
match(1, 0.0)  # tickets run out: the full storm
step()
flags, vals, tail = answer(w, host)
check("dawn round's full storm: weather 100%, ground fog 35%, Daybreak's wind 80%",
      near(vals[4], 1.0) and near(vals[6], 0.35) and near(vals[7], 0.8), vals)
# an admin moves the hour (F9): held for the round
c = {'day_night': True, 'hour': 12.0, 'day_minutes': 0, 'cover': vals[2], 'rate': vals[3], 'weather': vals[4],
     'fog': vals[5], 'ground_fog': vals[6], 'wind': vals[7], 'cloud_height': 450}
w.admins = set()
answer(w, host, ask(key=KEY, change=c, touched=gmhost.World.TOUCHED['hour']))
check('an admin set noon: the clock held this round', 'clock' in w.held and near(w.hour, 12.0), (w.held, w.hour))

# --- the round ends; the server asks for the next level: night on Iwo Jima. match.txt still says round 1, storm.
deal(2, 'night', 'Iwo Jima', 'dawn', 'Guadalcanal')
step()
flags, vals, tail = answer(w, host)
check('switch as the level loads: Night Ops, 18:30 at once, flag 16 off',
      w.night_ops and not w.daybreak and near(vals[0], NIGHT) and not flags & 16, (flags, vals[0]))
check('switch: clear (no storm from the last round), the games\' own surface fog 0.5 m / 0.7',
      near(vals[4], 0.0) and near(vals[2], 0.15) and near(tail[1], 0.5) and near(tail[2], 0.7), (vals, tail))
check("switch: the server's own wind (30%), not Daybreak's storm wind", near(vals[7], 0.3), vals[7])
check("switch: the admin's hold of the last round is gone", not w.held and not flags & 8, (w.held, flags))
for _ in range(4):  # the old round's rows are read again and again while the level loads
    step()
    flags, vals, tail = answer(w, host)
check("the last round's storm rows in match.txt are passed over", near(vals[4], 0.0) and near(vals[0], NIGHT), vals)
check('no chat line yet (the new round has not started)', not host.chat, host.chat)

# --- the new level's ticket counters are made: round 2
match(2, 1.0)
step()
answer(w, host)
check('round 2 starts clear at night', w.round == 2 and near(w.weather, 0.0) and near(w.hour, NIGHT), (w.round, w.weather))
step(16)
answer(w, host)
check('15 s into the round: one chat line with the round and the next',
      len(host.chat) == 1 and 'Night Ops on Iwo Jima' in host.chat[0] and 'Next round: Daybreak on Guadalcanal' in host.chat[0],
      host.chat)
step(16)
answer(w, host)
check('said once a round', len(host.chat) == 1, host.chat)
match(2, 0.4)
step()
flags, vals, tail = answer(w, host)
check("night round builds with the tickets (60% gone: the clouds gather)", vals[2] > 0.15 and w.night_ops, vals)

# --- not enough players: the game restarts the same level (round 3, no new pair): still night, from its start
match(3, 1.0)
step()
flags, vals, tail = answer(w, host)
check('a restart of the same level keeps the time (night), clear again', w.night_ops and near(vals[0], NIGHT) and
      near(vals[4], 0.0) and w.round == 3, (w.night_ops, vals))

# --- gmhost restarted mid-round (the manager starts it again): it reads the pair file and the round's progress
w2, host2 = world()
match(3, 0.3)
step()
answer(w2, host2)
step()
flags, vals, tail = answer(w2, host2)
check('a host restarted mid-round: night (not the first time\'s default), and the round\'s storm (70% gone)',
      w2.night_ops and near(vals[0], NIGHT) and vals[4] > 0.5, (w2.night_ops, vals))

# --- night to dawn
deal(3, 'dawn', 'Guadalcanal', 'night', 'Wake Island')
step()
flags, vals, tail = answer(w, host)
check('night to dawn: 06:10, flag 16, Daybreak\'s mist and fog depth', w.daybreak and near(vals[0], DAWN) and flags & 16
      and near(tail[1], 1.2) and near(vals[6], 0.35), (flags, vals, tail))
match(4, 1.0)
step()
answer(w, host)
check('the dawn round starts at first light', w.round == 4 and w.daybreak and near(w.hour, DAWN), (w.round, w.hour))

# --- one time only (an owner who ticked Night only): the first time is night
w3, host3 = world(times='night')
check('a night-only Reborn Operations server starts at night', w3.night_ops and w3.times == ['night'], w3.times)

# --- the owner's wind, cloud change rate and cloud height stay for every round (0.4.8.9: a Daytime (Classic) round put
# the original game's 30%, 33% and 450 m in their place for the rest of the run)
for f in (EVENT, MATCH):
    if os.path.exists(f):
        os.remove(f)
w5, host5 = world(times='plain,night', wind=0.6, rate=0.1, cloud_height=900)
check("a first Daytime (Classic) round keeps the owner's three, the rest the original game's",
      w5.plain and near(w5.wind, 0.6) and near(w5.rate, 0.1) and near(w5.cloud_height, 900) and near(w5.hour, 16.0)
      and not w5.day_night, (w5.wind, w5.rate, w5.cloud_height, w5.hour))
deal(1, 'plain', 'Wake Island', 'night', 'Iwo Jima')
match(1, 1.0)
step()
answer(w5, host5)
deal(2, 'night', 'Iwo Jima', 'plain', 'Guadalcanal')
step()
answer(w5, host5)
check("the night after it: the owner's three still", w5.night_ops and near(w5.wind, 0.6) and near(w5.rate, 0.1) and
      near(w5.cloud_height, 900), (w5.wind, w5.rate, w5.cloud_height))
w5.rate, w5.cloud_height = 0.5, 300  # an admin's F9 for the round
deal(3, 'plain', 'Guadalcanal', 'night', 'Wake Island')
step()
answer(w5, host5)
check("the next Daytime round: the owner's three again (an admin's change was for its round)", w5.plain and
      near(w5.rate, 0.1) and near(w5.cloud_height, 900) and near(w5.wind, 0.6) and near(w5.cover, 0.35),
      (w5.rate, w5.cloud_height, w5.wind, w5.cover))

# --- an old Night Ops server (no --event): as before, the pair file never read
w4, host4 = world(event='', night=True)
deal(9, 'dawn', 'Wake Island', 'night', 'Iwo Jima')
step()
flags, vals, tail = answer(w4, host4)
check('an old Night Ops server ignores the pair file', w4.night_ops and not w4.reborn_ops and not flags & 16 and
      near(vals[0], NIGHT), (flags, vals[0]))
check('event_times reads the owner\'s words', gmhost.event_times('Daybreak, night_ops') == ['dawn', 'night'] and
      gmhost.event_times('') == ['night', 'dawn'])

print('%d FAILED: %s' % (len(FAILS), ', '.join(FAILS)) if FAILS else 'ALL PASSED')
sys.exit(1 if FAILS else 0)
