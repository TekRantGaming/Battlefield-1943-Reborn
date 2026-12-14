"""An admin's F9 on the Christmas event server (server/gmhost.py World, D609, 14 Dec 2026) without the game: a World on
a stand in host, asked with the bytes world_sync.cpp sends (the builder of tools/test_night_ops_admin.py).

Checks: with the event on, the event's storm wanders; an admin's change is taken, stops the storm for good (nothing put
back over it) and the answer carries flag 8 (players' games then draw the host's hour and weather); a non admin's
change does neither; with the event off the hold is dropped; without the event an admin's change sets no flag 8.

    python -I tools/test_christmas_admin.py
"""
import os
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'server'))
import types  # noqa: E402

import gmhost  # noqa: E402

FAILS = []
KEY = 'test-admin-key'


class Host:
    def __init__(self):
        self.notes, self.sent, self.peers = [], [], {}
        self.transport = types.SimpleNamespace(sendto=lambda data, addr: self.sent.append(data))
        self.comms = types.SimpleNamespace(joined_player=lambda name, addr: False)

    def note(self, text):
        self.notes.append(text)
        print('      GMHOST ' + text)

    def player_names(self):
        return []


def world(night, weather_system=False, day_night=False):
    host = Host()
    w = gmhost.World(host)
    args = types.SimpleNamespace(night=night, day_night=day_night, time=16.0, day_minutes=0, cloud_cover=0.35,
                                 cloud_rate=0.33, weather=0.0, fog=0.0, ground_fog=0.0, wind=0.3, cloud_height=450,
                                 match_file='', admins='', admin_key=KEY, weather_system=weather_system)
    w.configure(args)
    return w, host


def text(s):
    raw = s.encode('utf-8')
    return bytes([len(raw)]) + raw


def ask(key=KEY, change=None, touched=None, back=False, name='Admin'):
    """world_sync.cpp's BF43WRLD body (after the 8 byte tag): a change is a dict of Settings, `touched` its mask."""
    flags = (1 if change else 0) | (8 if back else 0) | (0 if change or back else 4)
    b = bytes([1, flags]) + text(name) + text(key)
    if not change:
        return b + (b'\xff\xff' if flags & 4 else b'')
    c = change
    b += bytes([1 if c['day_night'] else 0]) + struct.pack('>8f', c['hour'], c['day_minutes'], c['cover'], c['rate'],
                                                           c['weather'], c['fog'], c['ground_fog'], c['wind'])
    b += struct.pack('>f', c['cloud_height']) + bytes([0, 0]) + struct.pack('>ff', 0.5, 0.7)
    if touched is not None:
        b += struct.pack('>H', touched)
    return b


base = types.SimpleNamespace(world=world, ask=ask)


def check(what, ok, detail=''):
    print('%s  %s%s' % ('PASS' if ok else 'FAIL', what, '' if ok else '   ' + str(detail)[:400]))
    if not ok:
        FAILS.append(what)


def flags_of(host):
    replies = [d for d in host.sent if d[:8] == b'BF43WRLR']
    return replies[-1][9] if replies else None


CHANGE = dict(day_night=True, hour=11.0, day_minutes=0.0, cover=0.2, rate=0.3, weather=0.1, fog=0.0, ground_fog=0.0,
              wind=0.4, cloud_height=450.0)

w, host = base.world(night=False, weather_system=True)
w.classic = False
host.comms.events_flags = gmhost.EVENT_CHRISTMAS
w.christmas_storm(1.0)
check('the event on: its storm wanders', w.xmas_wander is not None)
w.receive(base.ask(key='wrong', change=CHANGE), ('10.0.0.9', 5))
check("a non admin's change: no hold, the storm goes on", not w.xmas_admin and w.xmas_wander is not None)
w.receive(base.ask(change=CHANGE), ('10.0.0.1', 5))
check("an admin's change is taken", abs(w.hour - 11.0) < 1e-6 and abs(w.cover - 0.2) < 1e-6, (w.hour, w.cover))
check('the answer carries flag 8 (held)', (flags_of(host) or 0) & 8 != 0, flags_of(host))
w.christmas_storm(2.0)
check("the storm stops and the admin's world stays", w.xmas_wander is None and abs(w.cover - 0.2) < 1e-6, w.cover)
w.christmas_storm(400.0)
check('it stays stopped', w.xmas_wander is None and abs(w.cover - 0.2) < 1e-6)
host.comms.events_flags = 0
w.christmas_storm(401.0)
w.receive(base.ask(), ('10.0.0.1', 5))
check('the event off: the hold dropped, no flag 8', not w.xmas_admin and not (flags_of(host) or 0) & 8, flags_of(host))

w, host = base.world(night=False, weather_system=True)
host.comms.events_flags = 0
w.receive(base.ask(change=CHANGE), ('10.0.0.1', 5))
check("no event: an admin's change sets no flag 8", not (flags_of(host) or 0) & 8, flags_of(host))

print('all passed' if not FAILS else '%d failed' % len(FAILS))
sys.exit(1 if FAILS else 0)
