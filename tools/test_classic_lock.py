"""Classic locked, customised worlds listed as Reborn Operations (TekRantGaming, 1 Dec 2026: "if they select classic, it
should have pretty much locked into that preset. They can customize it. The second they customize it, it shouldn't be
classed as classic anymore ... if the settings have been modified, they just get listed as a reborn operations
server"). Without the game.

Checks:
- server/gmhost.py World: a plain server is Classic, its world the original game's (CLASSIC_WORLD) whatever values it
  was given; its world answer says so (flag 128); an admin's F9 change is refused and logged; day and night, the
  weather system or --custom-world make a customised world (no flag 128, an admin's change taken); a Reborn
  Operations server is neither.
- server/plasma.py: world_is_custom (a host saying "not customised" with a switch on is customised all the same; an
  event server never), and the listing (a customised server is "event" "reborn_ops" with "custom_world").
- server/manager.py: a new server is Classic and not customised; a Classic server not customised gets the original
  game's world whatever was saved and no --day-night, --weather-system or --custom-world; customised keeps its world
  and passes --custom-world; a server.json from before is customised when its world showed anything.
- End to end: a backend and real hosts on this machine (ports apart from the usual ones): Classic servers (one with
  rain and fog values but no switch) listed Classic; customised ones (day and night, the weather system,
  --custom-world) listed as Reborn Operations with custom_world; a Reborn Operations server as before; an admin's
  F9 on the Classic host refused over UDP (flag 128, its world unchanged); a Custom Match whose host's status turns
  customised listed as Reborn Operations from then on.

    python -I tools/test_classic_lock.py
"""
import json
import os
import socket
import struct
import subprocess
import sys
import tempfile
import time
import types

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DATA = tempfile.mkdtemp(prefix='bf-classic-lock-test-')
os.environ['BF_SERVER_DATA'] = DATA
sys.path.insert(0, os.path.join(ROOT, 'server'))
for k in ('BF_DEV_NIGHT_RAMP', 'BF_DEV_EVENT_RAMP', 'BF_DEV_DAYBREAK_MINUTES'):
    os.environ.pop(k, None)
import gmhost  # noqa: E402
import manager  # noqa: E402
import plasma  # noqa: E402

PY = sys.executable
FAILS = []
KEY = 'test-admin-key'
REG = 18550  # ports apart from the usual ones and from tools/test_registry.py's
near = lambda a, b, e=1e-4: abs(a - b) < e


def check(what, ok, detail=''):
    print('%s  %s%s' % ('PASS' if ok else 'FAIL', what, '' if ok else '   ' + str(detail)[:500]))
    if not ok:
        FAILS.append(what)


class Host:
    def __init__(self):
        self.notes, self.sent = [], []
        self.transport = types.SimpleNamespace(sendto=lambda data, addr: self.sent.append(data))
        self.comms = types.SimpleNamespace(joined_player=lambda name, addr: False, server_chat=lambda t, team=0: None)

    def note(self, text):
        self.notes.append(text)

    def player_names(self):
        return []


def args_of(**over):
    a = dict(night=False, daybreak=False, day_night=False, time=16.0, day_minutes=0, cloud_cover=0.35, cloud_rate=0.33,
             weather=0.0, fog=0.0, ground_fog=0.0, wind=0.3, cloud_height=450, match_file='', admins='',
             admin_key=KEY, event='', times='night,dawn', event_file='', weather_system=False, custom_world=False)
    a.update(over)
    return types.SimpleNamespace(**a)


def world(**over):
    host = Host()
    w = gmhost.World(host)
    w.configure(args_of(**over))
    return w, host


def text(s):
    raw = s.encode('utf-8')
    return bytes([len(raw)]) + raw


def ask(key=KEY, change=None):
    b = bytes([1, 1 if change else 4]) + text('Admin') + text(key)
    if not change:
        return b + b'\xff\xff'
    c = change
    b += bytes([1 if c.get('day_night') else 0]) + struct.pack('>8f', c['hour'], c['day_minutes'], c['cover'], c['rate'],
                                                               c['weather'], c['fog'], c['ground_fog'], c['wind'])
    b += struct.pack('>f', c.get('cloud_height', 450.0)) + bytes([0, 0]) + struct.pack('>ff', 0.5, 0.7)
    return b + struct.pack('>H', 0x3FF)


STORM = dict(day_night=True, hour=22.0, day_minutes=0.0, cover=0.9, rate=0.5, weather=1.0, fog=0.6, ground_fog=0.7,
             wind=0.8, cloud_height=300.0)


def answer(w, host, body=None):
    host.sent.clear()
    w.receive(body or ask(), ('127.0.0.1', 5000))
    r = host.sent[0]
    return r[9], struct.unpack_from('>8f', r, 10)


def classic_values(w):
    return (not w.day_night and near(w.hour, 16) and w.day_minutes == 0 and near(w.cover, 0.35) and near(w.rate, 0.33)
            and w.weather == 0 and w.fog == 0 and w.ground_fog == 0 and near(w.wind, 0.3) and near(w.cloud_height, 450))


def now(w):
    return {k: getattr(w, k) for k in gmhost.CLASSIC_WORLD}


# ---------------------------------------------------------------------------------------------------- gmhost World
w, host = world()
check('a plain server is Classic, not customised', w.classic and not w.custom, (w.classic, w.custom))
check('its log says Classic, locked', any('Classic' in n and 'locked' in n for n in host.notes), host.notes)
flags, vals = answer(w, host)
check('its world answer says Classic (flag 128), no day and night, no weather system',
      flags & 128 and not flags & 1 and not flags & 32 and flags & 64, flags)
flags, vals = answer(w, host, ask(change=STORM))
check("an admin's F9 change on a Classic server is refused: the world stays the original game's",
      classic_values(w) and flags & 128 and flags & 2 and not flags & 1, (flags, now(w)))
check('the refusal is in the log', any('refused' in n and 'Classic' in n for n in host.notes), host.notes[-2:])

w, host = world(time=8.0, cloud_cover=0.9, weather=0.7, fog=0.5, ground_fog=0.5, wind=1.0, cloud_height=200)
check('values without day and night or the weather system show nothing: Classic, put back to the original game\'s',
      w.classic and classic_values(w), now(w))

for what, over in (('day and night', {'day_night': True}), ('the weather system', {'weather_system': True}),
                   ('--custom-world', {'custom_world': True})):
    w, host = world(time=8.0, cloud_cover=0.9, **over)
    check('%s: a customised world (not Classic), its values kept' % what,
          w.custom and not w.classic and near(w.hour, 8.0) and near(w.cover, 0.9), now(w))
    check('%s: customised in the log, listed as Reborn Operations' % what,
          any('customised' in n for n in host.notes), host.notes)
    flags, vals = answer(w, host, ask(change=STORM))
    check("%s: no flag 128, an admin's change taken" % what,
          not flags & 128 and near(w.hour, 22.0) and w.day_night and near(w.cover, 0.9), (flags, now(w)))
    check('%s: the registration helper says customised' % what, gmhost.custom_world(args_of(**over)))

w, host = world(event='reborn_ops')
check('a Reborn Operations server is neither Classic nor customised', not w.classic and not w.custom and w.scheduled)
flags, vals = answer(w, host)
check('its answer has no flag 128', not flags & 128 and flags & 4, flags)
check('custom_world(): an event server never', not gmhost.custom_world(args_of(event='reborn_ops', day_night=True)) and
      not gmhost.custom_world(args_of(night=True, weather_system=True)))
check('custom_world(): a plain server not', not gmhost.custom_world(args_of(weather=1.0, fog=1.0)))

# ---------------------------------------------------------------------------------------------------- plasma
wc = plasma.world_is_custom
check('world_is_custom: Classic', not wc({}) and not wc({'custom_world': False, 'day_night': False, 'weather_system': False}))
check('world_is_custom: customised', wc({'custom_world': True}) and wc({'day_night': True}) and wc({'weather_system': True}))
check('world_is_custom: a host saying "not customised" with a switch on is customised all the same',
      wc({'custom_world': False, 'weather_system': True}) and wc({'custom_world': False, 'day_night': True}))
check('world_is_custom: an event server never', not wc({'event': 'reborn_ops', 'custom_world': True}) and
      not wc({'night': True, 'day_night': True}) and not wc({'daybreak': True, 'weather_system': True}))


def game(**over):
    g = {'GID': '201', 'N': 'Test', 'I': '127.0.0.1', 'P': 18300, 'AP': 0, 'MAX-PLAYERS': 32}
    g.update(over)
    return plasma.listing(g)


row = game()
check('listing: a Classic server has no event and no custom_world', row['event'] == '' and 'custom_world' not in row, row)
row = game(custom_world=True)
check('listing: a customised server is Reborn Operations (event reborn_ops) with custom_world, no times',
      row['event'] == 'reborn_ops' and row['custom_world'] is True and row['times'] == '' and not row['night'] and
      not row['daybreak'], row)
row = game(event='reborn_ops', times=['night', 'dawn'], night=True)
check('listing: a Reborn Operations server as before', row['event'] == 'reborn_ops' and row['times'] == 'night,dawn' and
      'custom_world' not in row, row)
check('fill_first: a customised official server is of the Reborn kind',
      len(plasma.fill_first([dict(game(custom_world=True), official=True, region='eu'),
                             dict(game(GID='202', event='reborn_ops', times=['night']), official=True, region='eu')])) == 1)


def official(gid, name, bots, players=0, **over):
    return dict(game(GID=gid, N=name, AP=players, bots=bots, **over), official=True, region='eu')


# One with bots and one without for each kind (TekRantGaming, 4 Dec 2026): the no-bots servers are their own group.
four = [official('301', '1943 Reborn: Classic', 22), official('302', '1943 Reborn: Classic (No Bots)', 0),
        official('303', '1943 Reborn: Reborn Operations', 19, 3, event='reborn_ops'),
        official('304', '1943 Reborn: Reborn Operations (No Bots)', 0, event='reborn_ops')]
check('fill_first: all empty or with room, the four (bots and no bots of each kind) all listed',
      sorted(r['gid'] for r in plasma.fill_first(four)) == ['301', '302', '303', '304'])
two = [official('301', 'A', 22), official('305', 'B', 20), official('302', 'C (No Bots)', 0),
       official('306', 'D (No Bots)', 0)]
check('fill_first: of two empty ones with bots one is listed, of two without bots one',
      sorted(r['gid'] for r in plasma.fill_first(two)) == ['301', '302'])
plasma.GAMES['307'] = {'has_bots': True}
try:
    loading = [official('307', '1943 Reborn: Classic', 0), official('302', '1943 Reborn: Classic (No Bots)', 0)]
    check('fill_first: a server with bots that says 0 for a moment (a map load) stays with bots',
          sorted(r['gid'] for r in plasma.fill_first(loading)) == ['302', '307'])
finally:
    plasma.GAMES.pop('307', None)

# ---------------------------------------------------------------------------------------------------- manager


def server(**fields):
    return manager.clean_config({'servers': [dict({'name': 'Test', 'maps': ['wake', 'iwo']}, **fields)]})['servers'][0]


def commands(entry):
    m = manager.Manager.__new__(manager.Manager)
    m.cfg = manager.clean_config({'servers': [entry]})
    m.flags = {'official': False, 'night_ops': True, 'main_backend': False}
    game_, host_, env, directory = manager.Manager.commands(m, 1)
    return host_


s = server()
check('manager: a new server is Classic, not customised', s['event'] == '' and s['custom_world'] is False, s)
WORLD = dict(day_night=True, weather_system=True, time=20.0, day_minutes=30, cloud_cover=80, weather=60, fog=30,
             ground_fog=40, wind=70, cloud_height=300)
s = server(custom_world=False, **WORLD)
check("manager: Classic not customised: the original game's world whatever was saved",
      all(s[k] == v for k, v in manager.CLASSIC_WORLD.items()), {k: s[k] for k in manager.CLASSIC_WORLD})
h = commands(server(custom_world=False, **WORLD))
check('manager: ... and its host gets no --day-night, --weather-system or --custom-world, the original values',
      not {'--day-night', '--weather-system', '--custom-world'} & set(h) and h[h.index('--time') + 1] == '16.0' and
      h[h.index('--fog') + 1] == '0.0', ' '.join(h))
s = server(custom_world=True, **WORLD)
check('manager: customised keeps its world', s['custom_world'] and s['time'] == 20.0 and s['weather'] == 60 and
      s['day_night'] and s['weather_system'], s)
h = commands(server(custom_world=True, **WORLD))
check('manager: customised passes --custom-world, --day-night and --weather-system',
      {'--day-night', '--weather-system', '--custom-world'} <= set(h), ' '.join(h))
h = commands(server(custom_world=True))
check('manager: customised with the original values still passes --custom-world (listed as Reborn Operations)',
      '--custom-world' in h and '--day-night' not in h, ' '.join(h))
s = server(day_night=True, time=12.0)
check('manager: a server.json from before with day and night: customised, its world kept',
      s['custom_world'] and s['day_night'] and s['time'] == 12.0, s)
s = server(weather=50, fog=20)  # D254's own rule: rain or fog saved means the weather system was on
check('manager: a server.json from before with rain and fog (the weather system then): customised',
      s['custom_world'] and s['weather_system'] and s['weather'] == 50, s)
s = server(time=12.0, cloud_cover=90)
check('manager: a server.json from before whose world showed nothing: Classic, put back',
      not s['custom_world'] and s['time'] == 16.0 and s['cloud_cover'] == 35, s)
s = server(event='reborn_ops', custom_world=True, day_night=True)
h = commands(s)
check('manager: Reborn Operations is never "customised" (its event says what it is), no --custom-world',
      s['custom_world'] is False and '--custom-world' not in h and '--event' in h, ' '.join(h))


# ---------------------------------------------------------------------------------------------------- end to end
def run(args, log):
    return subprocess.Popen([PY, '-I'] + args, cwd=ROOT, stdout=open(log, 'w'), stderr=subprocess.STDOUT)


def registry(obj):
    with socket.create_connection(('127.0.0.1', REG), timeout=5) as s:
        s.sendall((json.dumps(obj) + '\n').encode())
        return json.loads(s.makefile().readline())


tmp = tempfile.mkdtemp(prefix='bf-classic-lock-e2e-')
procs = [run(['server/plasma.py', '--port', '18541', '--theater-port', '18546', '--registry-port', str(REG),
              '--log', os.path.join(tmp, 'plasma.log')], os.path.join(tmp, 'p.out'))]
time.sleep(1.5)
HOSTS = [('Classic plain', 18560, []),
         ('Classic with values only', 18561, ['--weather', '0.8', '--fog', '0.5', '--ground-fog', '0.5', '--time', '21',
                                              '--cloud-cover', '0.9']),
         ('Custom day and night', 18562, ['--day-night', '--time', '21']),
         ('Custom weather', 18563, ['--weather-system', '--weather', '0.8']),
         ('Custom flag only', 18564, ['--custom-world']),
         ('Reborn Ops', 18565, ['--event', 'reborn_ops', '--times', 'night,dawn'])]
for name, port, extra in HOSTS:
    procs.append(run(['server/gmhost.py', '--backend', '127.0.0.1:%d' % REG, '--listen', '127.0.0.1:%d' % port,
                      '--game-server', '127.0.0.1:1', '--name', name, '--admin-key', KEY] + extra,
                     os.path.join(tmp, 'h%d.out' % port)))
time.sleep(8)
link = None
try:
    rows = {r['name']: r for r in registry({'op': 'list'})['servers']}
    kind = lambda r: 'reborn' if r.get('event') == 'reborn_ops' or r.get('night') or r.get('daybreak') else 'classic'
    check('e2e: every host listed', {n for n, _, _ in HOSTS} <= set(rows), sorted(rows))
    for name in ('Classic plain', 'Classic with values only'):
        r = rows.get(name, {})
        check('e2e: "%s" listed as Classic' % name, kind(r) == 'classic' and not r.get('custom_world'), r)
    for name in ('Custom day and night', 'Custom weather', 'Custom flag only'):
        r = rows.get(name, {})
        check('e2e: "%s" listed as Reborn Operations, custom_world' % name,
              kind(r) == 'reborn' and r.get('custom_world') is True, r)
    r = rows.get('Reborn Ops', {})
    check('e2e: the Reborn Operations server as before (its times, no custom_world)',
          r.get('event') == 'reborn_ops' and r.get('times') == 'night,dawn' and not r.get('custom_world'), r)
    # An admin's F9 on the Classic host, over UDP as a game sends it.
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as u:
        u.settimeout(3)
        u.sendto(b'BF43WRLD' + ask(change=STORM), ('127.0.0.1', 18560))
        data = u.recv(2048)
        while data[:8] != b'BF43WRLR':
            data = u.recv(2048)
        vals = struct.unpack_from('>8f', data, 10)
    check("e2e: the Classic host refuses an admin's F9 (flag 128, admin, 16:00, no rain or fog)",
          data[9] & 128 and data[9] & 2 and not data[9] & 1 and near(vals[0], 16) and vals[4] == 0 and vals[5] == 0 and
          vals[6] == 0, (data[9], vals))
    log = open(os.path.join(tmp, 'h18560.out'), encoding='utf-8', errors='replace').read()
    check("e2e: the Classic host's log says the change was refused", 'refused (Classic keeps' in log, log[-600:])
    # A Custom Match whose host turns its world customised after it registered (gm_host.cpp's status).
    link = socket.create_connection(('127.0.0.1', REG), timeout=5)
    lf = link.makefile()
    link.sendall((json.dumps({'op': 'register', 'name': 'Custom Match', 'port': 18566, 'map': 'Wake Island',
                              'max_players': 24, 'mode': 'classic', 'maps': ['Wake Island'], 'listed': True,
                              'address': ['127.0.0.1', 18566]}) + '\n').encode())
    reply = json.loads(lf.readline())
    rows = {r['name']: r for r in registry({'op': 'list'})['servers']}
    check('e2e: a Custom Match registered without a customised world: Classic',
          'Custom Match' in rows and kind(rows['Custom Match']) == 'classic', (reply, rows.get('Custom Match')))
    link.sendall((json.dumps({'op': 'status', 'players': 1, 'map': 'Wake Island', 'custom_world': True}) + '\n').encode())
    time.sleep(0.5)
    link.sendall((json.dumps({'op': 'status', 'players': 1, 'map': 'Wake Island'}) + '\n').encode())
    time.sleep(0.5)
    rows = {r['name']: r for r in registry({'op': 'list'})['servers']}
    check('e2e: its status said customised: Reborn Operations from then on, also after a status without it',
          kind(rows.get('Custom Match', {})) == 'reborn' and rows['Custom Match'].get('custom_world') is True,
          rows.get('Custom Match'))
    plog = open(os.path.join(tmp, 'plasma.log'), encoding='utf-8', errors='replace').read()
    check("e2e: the backend's log says which were listed as customised",
          plog.count('customised world: listed as Reborn Operations') == 3 and 'customised now' in plog, plog[-800:])
finally:
    if link:
        link.close()
    for p in procs:
        p.terminate()
    for p in procs:
        try:
            p.wait(5)
        except subprocess.TimeoutExpired:
            p.kill()

print()
print('FAILED: %s' % ', '.join(FAILS) if FAILS else 'ALL PASSED')
print('(logs: %s)' % tmp)
sys.exit(1 if FAILS else 0)
