"""Trusted Community Servers: Classic stays Classic, Reborn Operations is the owner's (TekRantGaming, 1 Dec 2026, then
6 Dec 2026: "the presets are there to ensure that classic remains classic. But if a server operator is running reborn
operations, they can also use the presets that we've made there, but they can also fully customize the entire thing to
their liking, whilst also maintaining the trusted community server status"). A trusted host's server keeps its mark on
Classic untouched or on Reborn Operations however it is set up (its rounds with any cloud height, wind and cloud change
rate, or a world all its own); a host from before 0.4.8.6 (it says nothing of its world) is a normal community server
until it updates. Without the game.

Checks:
- server/plasma.py world_preset: Classic; Reborn Operations (any times, any of the three changed); a world of the
  host's own (each switch) is Reborn Operations; an older host is neither; an old Night Ops host is Reborn Operations.
- server/manager.py: a Reborn Operations server keeps the owner's cloud rate, wind and cloud height, and its host gets
  them; a customised server keeps its own; a server's rounds and times are kept whatever its kind, played only on a
  Reborn Operations server with the list rotation; server_status passes the host's "trust" to the page and the
  approval is remembered (trusted_host.json) for the Edit page while the servers are stopped.
- End to end on 127.0.0.5 (FESL 18641, Theater 18646, registry 18650; nothing else of another backend is touched): a
  backend with a promoted list, real hosts (gmhost.py) with host keys: trusted + Classic, trusted + Reborn Operations
  (both times, night only, a changed wind, a changed cloud height), trusted + a world of its own (--custom-world,
  --day-night, --weather-system) = all trusted, the customised ones listed as Reborn Operations; a host not in the
  list = community; one trusted server started Classic, then customised, then Classic again: trusted all the way, its
  kind following; an older host's registration = normal, told why; a Custom Match style status turning customised =
  still trusted, now Reborn Operations; the rows as an older game (0.4.8.5) and Direct connect get them.

    python -I tools/test_trusted_presets.py [--keep]
"""
import atexit
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import types

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DATA = tempfile.mkdtemp(prefix='bf-trusted-presets-data-')
os.environ['BF_SERVER_DATA'] = DATA
sys.path.insert(0, os.path.join(ROOT, 'server'))
import gmhost  # noqa: E402
import manager  # noqa: E402
import plasma  # noqa: E402

PY = sys.executable
HOST = '127.0.0.5'
FESL, THEATER, REG = 18641, 18646, 18650
FAILS = []


def check(what, ok, detail=''):
    print('%s  %s%s' % ('PASS' if ok else 'FAIL', what, '' if ok else '   ' + str(detail)[:600]), flush=True)
    if not ok:
        FAILS.append(what)


def read(path):
    try:
        with open(path, encoding='utf-8', errors='replace') as f:
            return f.read()
    except OSError:
        return ''


def wait_for(test, seconds):
    end = time.time() + seconds
    while time.time() < end:
        try:
            if test():
                return True
        except (OSError, ValueError, KeyError, TypeError):
            pass
        time.sleep(0.3)
    return False


# ---------------------------------------------------------------------------------------------------- world_preset
wp = plasma.world_preset
REBORN = {'custom_world': False, 'event': 'reborn_ops', 'times': ['night', 'dawn'],
          'world': {'cloud_rate': 0.33, 'wind': 0.3, 'cloud_height': 450.0}}
check('world_preset: a plain server is Classic', wp({'custom_world': False}) == ('classic', ''))
check('world_preset: Classic with day and night or the weather system off but values given is Classic',
      wp({'custom_world': False, 'day_night': False, 'weather_system': False})[0] == 'classic')
for what, m in (('Customise the world', {'custom_world': True}), ('day and night', {'custom_world': False, 'day_night': True}),
                ('the weather system', {'custom_world': False, 'weather_system': True})):
    check('world_preset: a world of its own (%s) is Reborn Operations' % what, wp(m) == ('reborn_ops', ''), wp(m))
check('world_preset: Reborn Operations as shipped', wp(REBORN) == ('reborn_ops', ''))
for times in (['night'], ['dawn'], ['plain'], ['night', 'dawn', 'plain']):
    check('world_preset: Reborn Operations with %s is Reborn Operations' % '+'.join(times),
          wp(dict(REBORN, times=times))[0] == 'reborn_ops')
for key, value in (('wind', 0.8), ('cloud_rate', 0.9), ('cloud_height', 300.0)):
    check('world_preset: Reborn Operations with its %s changed is still Reborn Operations' % key.replace('_', ' '),
          wp(dict(REBORN, world=dict(REBORN['world'], **{key: value}))) == ('reborn_ops', ''))
check('world_preset: Reborn Operations whose world is not said is still Reborn Operations',
      wp({k: v for k, v in REBORN.items() if k != 'world'})[0] == 'reborn_ops')
p, why = wp({'name': 'old', 'night': False})
check('world_preset: an older host (no custom_world) is neither', p == '' and 'older' in why, (p, why))
check('world_preset: an old Night Ops host that says its world is Reborn Operations',
      wp({'custom_world': False, 'night': True})[0] == 'reborn_ops')

# ---------------------------------------------------------------------------------------------------- manager


def server(**fields):
    return manager.clean_config({'servers': [dict({'name': 'Test', 'maps': ['wake', 'iwo']}, **fields)]})['servers'][0]


def commands(entry):
    m = manager.Manager.__new__(manager.Manager)
    m.cfg = manager.clean_config({'servers': [entry]})
    m.flags = {'official': False, 'night_ops': True, 'main_backend': False}
    return manager.Manager.commands(m, 1)[1]


s = server(event='reborn_ops', wind=80, cloud_rate=90, cloud_height=300)
check("manager: a Reborn Operations server keeps the owner's cloud rate, wind and cloud height",
      (s['cloud_rate'], s['wind'], s['cloud_height']) == (90, 80, 300), s)
h = commands(s)
check('manager: ... and its host gets them (--cloud-rate 0.9, --wind 0.8, --cloud-height 300)',
      h[h.index('--cloud-rate') + 1] == '0.9' and h[h.index('--wind') + 1] == '0.8' and
      h[h.index('--cloud-height') + 1] == '300', ' '.join(h))
s = server(night=True, wind=70)  # a Night Ops server.json of 0.4.8: Reborn Operations at night
check('manager: a Night Ops server.json from before is Reborn Operations and keeps its wind',
      s['event'] == 'reborn_ops' and s['wind'] == 70, s)
s = server(custom_world=True, wind=70, cloud_height=300)
check('manager: a server with its own world keeps its own wind and cloud height', s['wind'] == 70 and s['cloud_height'] == 300, s)
ROUNDS = ['wake:night', 'iwo:plain', 'wake:plain']
s = server(event='reborn_ops', rotation='list', times=['night', 'plain'], rounds=ROUNDS)
h = commands(s)
check('manager: a Reborn Operations list rotation keeps its rounds (Daytime (Classic) too) and its host has the times',
      s['rounds'] == ROUNDS and h[h.index('--times') + 1] == 'night,plain', (s['rounds'], ' '.join(h)))
s = server(custom_world=True, rotation='list', times=['night', 'plain'], rounds=ROUNDS)
check("manager: Your own world keeps the rounds and times for later, and its host plays neither",
      s['rounds'] == ROUNDS and s['times'] == ['night', 'plain'] and '--event' not in commands(s) and
      '--custom-world' in commands(s), (s, commands(s)))
s = server(event='reborn_ops', rotation='deck', times=['night'], rounds=ROUNDS)
check('manager: a round whose time is not ticked is left out', s['rounds'] == ['wake:night'], s['rounds'])


class Proc:
    def poll(self):
        return None


def status_of(status):
    m = manager.Manager.__new__(manager.Manager)
    m.cfg = manager.clean_config({'servers': [{'name': 'Test', 'maps': ['wake']}]})
    m.run = {1: {'wanted': True, 'game': Proc(), 'host': Proc()}}
    os.makedirs(m.server_dir(1), exist_ok=True)
    with open(os.path.join(m.server_dir(1), 'status.json'), 'w', encoding='utf-8') as f:
        json.dump(status, f)
    return m, m.server_status(1)


m, out = status_of({'state': 'registered', 'gid': '201'})
check('manager: a host the backend said nothing of: not trusted, nothing remembered',
      out['trusted'] is False and out['trust_approved'] is False and not m.trust_known() and
      not os.path.exists(manager.TRUST_FILE), out)
m, out = status_of({'state': 'registered', 'trust_approved': True, 'trusted': False,
                    'trust_why': 'an older server package'})
check("manager: the host's trust passed to the page (paused, why)", out['trust_approved'] and not out['trusted'] and
      out['trust_why'] == 'an older server package', out)
m2 = manager.Manager.__new__(manager.Manager)
check('manager: the approval remembered for the Edit page (trusted_host.json, a new manager reads it)',
      m2.trust_known() is True and json.loads(read(manager.TRUST_FILE)).get('approved') is True, read(manager.TRUST_FILE))
m, out = status_of({'state': 'registered', 'trust_approved': True, 'trusted': True, 'trust_why': ''})
check('manager: trusted', out['trusted'] and out['trust_approved'], out)
m, out = status_of({'state': 'registered', 'trust_approved': False, 'trusted': False})
check('manager: a host no longer approved (demoted) is forgotten',
      not out['trust_approved'] and json.loads(read(manager.TRUST_FILE)).get('approved') is False, read(manager.TRUST_FILE))

# ---------------------------------------------------------------------------------------------------- end to end
keep = '--keep' in sys.argv
base = tempfile.mkdtemp(prefix='bf-trusted-presets-e2e-')
pkg = os.path.join(base, 'pkg')  # a tiny stand-in package: the build report is made from it (no build check here)
os.makedirs(os.path.join(pkg, 'server'))
with open(os.path.join(pkg, 'version.txt'), 'w') as f:
    f.write('0.4.8.6-test\n')
procs = []
atexit.register(lambda: [p.kill() for p in procs if p.poll() is None])


def start(args, out, env=None):
    p = subprocess.Popen([PY, '-I'] + args, cwd=ROOT, stdout=open(out, 'w'), stderr=subprocess.STDOUT,
                         env=env or dict(os.environ), creationflags=0x08000000 if os.name == 'nt' else 0)
    procs.append(p)
    return p


def ask(obj):
    with socket.create_connection((HOST, REG), timeout=10) as s:
        s.sendall((json.dumps(obj) + '\n').encode())
        return json.loads(s.makefile().readline())


def listed(version='0.4.8.6'):
    return {r['name']: r for r in ask({'op': 'list', 'version': version, 'platform': 'windows'})['servers']}


SEED = os.urandom(32)  # the trusted host's key: every server of one host shares it
OTHER = os.urandom(32)
seed_file, other_file = os.path.join(base, 'host.key'), os.path.join(base, 'other.key')
for path, seed in ((seed_file, SEED), (other_file, OTHER)):
    with open(path, 'w') as f:
        f.write(seed.hex())
import ed25519  # noqa: E402  (server/ed25519.py)
TRUSTED_KEY = ed25519.public_key(SEED).hex()
promoted_file = os.path.join(base, 'promoted_servers.json')
with open(promoted_file, 'w') as f:
    json.dump({'servers': [{'key': TRUSTED_KEY, 'note': 'test host', 'since': '2026-12-01 00:00:00 UTC'}]}, f)
backend_log = os.path.join(base, 'plasma.log')
start(['server/plasma.py', '--host', HOST, '--theater-host', HOST, '--port', str(FESL), '--theater-port', str(THEATER),
       '--registry-port', str(REG), '--promoted-file', promoted_file, '--log', backend_log], os.path.join(base, 'p.out'))
check('e2e: the test backend answers', wait_for(lambda: ask({'op': 'list'}) is not None, 20), read(os.path.join(base, 'p.out')))
HOSTS = {}


def host(name, port, extra, key=seed_file):
    env = dict(os.environ, BF_SERVER_ROOT=pkg)
    HOSTS[name] = (port, os.path.join(base, 'status_%d.json' % port))
    return start(['server/gmhost.py', '--backend', '%s:%d' % (HOST, REG), '--listen', '%s:%d' % (HOST, port),
                  '--game-server', '%s:9' % HOST, '--name', name, '--host-key-file', key,
                  '--status-file', HOSTS[name][1], '--log', os.path.join(base, 'host_%d.log' % port)] + extra,
                 os.path.join(base, 'h%d.out' % port), env)


def trust_line(f):
    """The next "trust" line a host's registry link gets (a "reachable" one may come first)."""
    for _ in range(5):
        m = json.loads(f.readline())
        if m.get('op') == 'trust':
            return m
    return {}


def status(name):
    return json.loads(read(HOSTS[name][1]) or '{}')


START = [('Trusted Classic', 18660, []),
         ('Trusted Reborn', 18661, ['--event', 'reborn_ops', '--times', 'night,dawn']),
         ('Trusted Reborn night only', 18662, ['--event', 'reborn_ops', '--times', 'night']),
         ('Trusted Customised', 18663, ['--custom-world']),
         ('Trusted Day and night', 18664, ['--day-night', '--time', '21']),
         ('Trusted Weather', 18665, ['--weather-system', '--weather', '0.8']),
         ('Trusted Reborn wind', 18666, ['--event', 'reborn_ops', '--wind', '0.8']),
         ('Trusted Reborn clouds', 18667, ['--event', 'reborn_ops', '--cloud-height', '300']),
         ('Untrusted Classic', 18668, [], other_file),
         ('Trusted Switch', 18669, [])]
for row in START:
    host(*row)
link = None
try:
    ok = wait_for(lambda: {n for n, *_ in START} <= set(listed()) and
                  all('trust_approved' in status(n) for n, *_ in START), 30)
    check('e2e: every host registered, listed and told its trust', ok,
          {n: (n in listed(), status(n).get('trust_approved')) for n, *_ in START})
    time.sleep(1)
    rows = listed()
    trusted = lambda r: r.get('promoted') is True and r.get('official') is True
    community = lambda r: r.get('promoted') is False and r.get('official') is False
    for name in ('Trusted Classic', 'Trusted Reborn', 'Trusted Reborn night only', 'Trusted Switch',
                 'Trusted Customised', 'Trusted Day and night', 'Trusted Weather', 'Trusted Reborn wind',
                 'Trusted Reborn clouds'):
        check('e2e: trusted host, "%s": on the Reborn tab, marked trusted' % name, trusted(rows[name]), rows[name])
        st = status(name)
        check('e2e: ... and its host is told so (its manager shows Trusted)', st.get('trust_approved') is True and
              st.get('trusted') is True and st.get('trust_why') == '', st)
    for name in ('Trusted Customised', 'Trusted Day and night', 'Trusted Weather'):
        check('e2e: "%s", a world of its own, is listed as Reborn Operations (custom world)' % name,
              rows[name].get('event') == 'reborn_ops' and rows[name].get('custom_world'), rows[name])
    check('e2e: Classic untouched is listed as Classic', not rows['Trusted Classic'].get('custom_world') and
          not rows['Trusted Classic'].get('event'), rows['Trusted Classic'])
    check('e2e: a host not in the list: community, told not approved', community(rows['Untrusted Classic']) and
          status('Untrusted Classic').get('trust_approved') is False, (rows['Untrusted Classic'], status('Untrusted Classic')))
    log = read(backend_log)
    check("e2e: the backend's log pauses none of them", "is a trusted host's" not in log, log[-1500:])
    # The rows as an older game gets them (0.4.8.5: it reads official and promoted only) and Direct connect.
    old = listed('0.4.8.5')
    check('e2e: an older game (0.4.8.5) sees the customised and the Classic one as trusted',
          trusted(old['Trusted Customised']) and trusted(old['Trusted Classic']),
          (old['Trusted Customised'], old['Trusted Classic']))
    found = ask({'op': 'find', 'address': HOST, 'port': 18663, 'version': '0.4.8.6'}).get('server') or {}
    check('e2e: Direct connect (find) says promoted for the customised one', found.get('promoted') is True and
          found.get('official') is True, found)

    # One trusted server: Classic (trusted above), then customised, then Classic again, the list untouched.
    next(p for p in procs if 'Trusted Switch' in p.args).terminate()
    check('e2e: Trusted Switch stopped: off the list', wait_for(lambda: 'Trusted Switch' not in listed(), 20))
    host('Trusted Switch', 18669, ['--custom-world', '--day-night', '--time', '21'])
    check('e2e: Trusted Switch customised: still trusted, now Reborn Operations',
          wait_for(lambda: trusted(listed()['Trusted Switch']) and listed()['Trusted Switch'].get('custom_world')
                   and status('Trusted Switch').get('trusted') is True, 20),
          (listed().get('Trusted Switch'), status('Trusted Switch')))
    procs[-1].terminate()
    check('e2e: Trusted Switch stopped again', wait_for(lambda: 'Trusted Switch' not in listed(), 20))
    host('Trusted Switch', 18669, [])
    check('e2e: Trusted Switch back on Classic: trusted, listed as Classic',
          wait_for(lambda: trusted(listed()['Trusted Switch']) and not listed()['Trusted Switch'].get('custom_world')
                   and status('Trusted Switch').get('trusted') is True, 20),
          (listed().get('Trusted Switch'), status('Trusted Switch')))
    check('e2e: the promoted list was never changed', json.loads(read(promoted_file))['servers'][0]['key'] == TRUSTED_KEY)

    # An older host (no custom_world in its registration), with a valid host key: normal until it updates.
    build = {'version': '0.4.8.5', 'platform': 'windows', 'digest': 'ab' * 32, 'files': 1}
    with socket.create_connection((HOST, REG), timeout=10) as s:
        s.sendall((json.dumps({'op': 'register', 'name': 'Trusted Old', 'port': 18670, 'map': 'Wake Island',
                               'max_players': 32, 'maps': ['wake'], 'listed': True, 'address': [HOST, 18670],
                               'build': build, 'host': gmhost.host_proof(SEED, 'Trusted Old', build['digest'])})
                   + '\n').encode())
        f = s.makefile()
        f.readline()
        told = trust_line(f)
        check('e2e: an older trusted host (says nothing of its world): a normal community server',
              community(listed()['Trusted Old']), listed()['Trusted Old'])
        check('e2e: ... told why (an older server package)', told.get('op') == 'trust' and told.get('approved') is True and
              told.get('trusted') is False and 'older server package' in told.get('why', ''), told)
        log = read(backend_log)
        check("e2e: the backend's log says the older one is paused, its approval kept",
              log.count("is a trusted host's") == 1 and 'older server package' in log and '(its approval stays)' in log,
              log[-1500:])
    # A Custom Match style host whose status turns customised after it registered trusted.
    link = socket.create_connection((HOST, REG), timeout=10)
    lf = link.makefile()
    build = {'version': '0.4.8.6-test', 'platform': 'windows', 'digest': 'cd' * 32, 'files': 1}
    link.sendall((json.dumps({'op': 'register', 'name': 'Trusted Match', 'port': 18671, 'map': 'Wake Island',
                              'max_players': 24, 'maps': ['wake'], 'listed': True, 'address': [HOST, 18671],
                              'custom_world': False, 'day_night': False, 'weather_system': False, 'build': build,
                              'host': gmhost.host_proof(SEED, 'Trusted Match', build['digest'])}) + '\n').encode())
    lf.readline()
    told = trust_line(lf)
    check('e2e: a trusted Classic registration: trusted, told so', trusted(listed()['Trusted Match']) and
          told.get('trusted') is True, (listed()['Trusted Match'], told))
    link.sendall((json.dumps({'op': 'status', 'players': 1, 'map': 'Wake Island', 'custom_world': True}) + '\n').encode())
    check('e2e: its status turns customised: still trusted, listed as Reborn Operations now',
          wait_for(lambda: trusted(listed()['Trusted Match']) and listed()['Trusted Match'].get('custom_world'), 10),
          listed()['Trusted Match'])
finally:
    if link:
        link.close()
    for p in procs:
        if p.poll() is None:
            p.terminate()
    for p in procs:
        try:
            p.wait(5)
        except subprocess.TimeoutExpired:
            p.kill()

print()
print('FAILED: %s' % ', '.join(FAILS) if FAILS else 'ALL PASSED')
print('(logs: %s)' % base)
if not keep and not FAILS:
    shutil.rmtree(DATA, ignore_errors=True)
sys.exit(1 if FAILS else 0)
