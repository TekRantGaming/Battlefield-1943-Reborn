"""Server stress run (Server Optimisations, 14 Dec 2026): one dedicated server as the Christmas event will run it, on
the Server session's own loopback set (RUN.md), with bots, the event modes, and test clients joining and leaving.

  python -I srvstress.py run --name s1 --root <worktree> [--server-build DIR] [--client-build DIR] [--minutes 30]
         [--bots 62] [--size 64] [--clients 0] [--life 60,360] [--gap 5,90] [--rejoin 0.2] [--kill 0.5]
         [--queue-cap 0] [--events christmas,boss,coral,presents,frozen] [--rotation wake,coral,iwo,guadalcanal]
         [--tickets 0] [--server-arg ARG ...] [--client-arg ARG ...] [--env K=V ...]
  python -I srvstress.py report <run folder>

Addresses: backend 127.0.0.17, host gateway 127.0.0.18:1000, server 127.0.0.19:1003, clients 127.0.0.20 and up.
A test key in Recomp\\opt-server\\keys (never official.key). Only "user" in Recomp\\game.lock stops a run (checked every
5 s: everything of the run is stopped then). Windows: background, never fullscreen; client 0 has sound, the rest are
muted (one game's sound to listen to, not a choir). Samples every 10 s: CPU and memory of the server, host and backend.
Everything goes to <root>\\runs\\stress\\<name>.
"""
import argparse
import csv
import ctypes
import json
import os
import random
import re
import secrets
import shutil
import signal
import subprocess
import sys
import threading
import time
try:
    from ctypes import wintypes  # (Windows samples only)
except (ImportError, ValueError):
    wintypes = None

WINDOWS = os.name == 'nt'
RECOMP = r'F:\1943 Reborn\Recomp' if WINDOWS else '/mnt/f/1943 Reborn/Recomp'  # (Linux: the WSL server)
GAME_DATA = os.path.join(RECOMP, 'BF-1942-MP-Decomp', 'input', 'pkg')
HOLD = os.path.join(RECOMP, 'game.lock')
KEY = os.path.join(RECOMP, 'opt-server', 'keys', 'stress-test.key')
PY = sys.executable
BACKEND, GATEWAY, SERVER_IP, CLIENT_BASE = '127.0.0.17', '127.0.0.18:1000', '127.0.0.19', 20
LEVELS = {'wake': 'Levels/Wake_island_s', 'iwo': 'Levels/Iwo_Jima_s', 'guadalcanal': 'Levels/Guadal_Canal',
          'coral': 'Levels/Coral_sea'}
TITLES = {'wake': 'Wake Island', 'iwo': 'Iwo Jima', 'guadalcanal': 'Guadalcanal', 'coral': 'Coral Sea'}


def log(run, text):
    line = '%s %s' % (time.strftime('%H:%M:%S'), text)
    print(line, flush=True)
    with open(os.path.join(run, 'stress.log'), 'a', encoding='utf-8') as f:
        f.write(line + '\n')


def held_by_user():
    try:
        with open(HOLD, encoding='utf-8', errors='replace') as f:
            return f.read().strip() == 'user'
    except OSError:
        return False


def test_key():
    if not os.path.exists(KEY):
        os.makedirs(os.path.dirname(KEY), exist_ok=True)
        with open(KEY, 'w', encoding='ascii') as f:
            f.write(secrets.token_hex(24))  # 48 characters: the backend wants 32 or more
    return KEY


def copy_build(src, dst):
    """The build's exe, DLLs and data into one folder of the run's own (a fixed path per kind: no new firewall
    entries, and the build can be rebuilt while a run goes on)."""
    if os.path.exists(dst):
        shutil.rmtree(dst)
    os.makedirs(dst)
    for n in os.listdir(src):
        p = os.path.join(src, n)
        if os.path.isfile(p) and (n.lower().endswith(('.exe', '.dll', '.pdb')) or n == 'bf1943'):
            shutil.copy2(p, dst)
        elif n in ('data', 'fonts', 'glyphs') and os.path.isdir(p):
            shutil.copytree(p, os.path.join(dst, n))
    return dst


# ---------------------------------------------------------------- process samples (Windows: ctypes, no psutil)
class PMC(ctypes.Structure):
    _fields_ = [('cb', ctypes.c_uint32), ('PageFaultCount', ctypes.c_uint32), ('PeakWorkingSetSize', ctypes.c_size_t),
                ('WorkingSetSize', ctypes.c_size_t), ('QuotaPeakPagedPoolUsage', ctypes.c_size_t),
                ('QuotaPagedPoolUsage', ctypes.c_size_t), ('QuotaPeakNonPagedPoolUsage', ctypes.c_size_t),
                ('QuotaNonPagedPoolUsage', ctypes.c_size_t), ('PagefileUsage', ctypes.c_size_t),
                ('PeakPagefileUsage', ctypes.c_size_t), ('PrivateUsage', ctypes.c_size_t)]


def sample(pid):
    """(cpu seconds, private MB, working set MB, handles) of a process, or None."""
    if WINDOWS:
        k32, psapi = ctypes.windll.kernel32, ctypes.windll.psapi
        h = k32.OpenProcess(0x1000 | 0x0010, False, pid)  # QUERY_LIMITED_INFORMATION | VM_READ
        if not h:
            return None
        try:
            c, e, kt, ut = (wintypes.FILETIME() for _ in range(4))
            if not k32.GetProcessTimes(h, ctypes.byref(c), ctypes.byref(e), ctypes.byref(kt), ctypes.byref(ut)):
                return None
            ft = lambda t: (t.dwHighDateTime << 32 | t.dwLowDateTime) / 1e7
            m = PMC()
            m.cb = ctypes.sizeof(PMC)
            psapi.GetProcessMemoryInfo(h, ctypes.byref(m), m.cb)
            hc = wintypes.DWORD()
            k32.GetProcessHandleCount(h, ctypes.byref(hc))
            return ft(kt) + ft(ut), m.PrivateUsage / 2**20, m.WorkingSetSize / 2**20, hc.value
        finally:
            k32.CloseHandle(h)
    try:
        with open('/proc/%d/stat' % pid) as f:
            st = f.read().rsplit(')', 1)[1].split()
        tick = os.sysconf('SC_CLK_TCK')
        rss = int(st[21]) * os.sysconf('SC_PAGE_SIZE') / 2**20
        with open('/proc/%d/status' % pid) as f:
            priv = next((int(l.split()[1]) / 1024 for l in f if l.startswith('RssAnon:')), 0.0)
        return (int(st[11]) + int(st[12])) / tick, priv, rss, len(os.listdir('/proc/%d/fd' % pid))
    except (OSError, ValueError, IndexError):
        return None


class Sampler(threading.Thread):
    def __init__(self, run, procs):
        super().__init__(daemon=True)
        self.run_dir, self.procs, self.stop = run, procs, threading.Event()

    def run(self):
        path = os.path.join(self.run_dir, 'samples.csv')
        last = {}
        with open(path, 'w', newline='') as f:
            w = csv.writer(f)
            w.writerow(['t', 'proc', 'cpu_pct_core', 'private_mb', 'ws_mb', 'handles', 'clients'])
            t0 = time.time()
            while not self.stop.wait(10):
                now = time.time()
                for name, p in list(self.procs.items()):
                    if not p or p.poll() is not None:
                        continue
                    s = sample(p.pid)
                    if not s:
                        continue
                    prev = last.get(name)
                    pct = (s[0] - prev[1]) / (now - prev[0]) * 100 if prev else float('nan')
                    last[name] = (now, s[0])
                    w.writerow(['%.0f' % (now - t0), name, '%.1f' % pct, '%.1f' % s[1], '%.1f' % s[2], s[3],
                                Clients.live])
                f.flush()


# ---------------------------------------------------------------- the clients
class Clients(threading.Thread):
    live = 0

    def __init__(self, a, run, cbin):
        super().__init__(daemon=True)
        self.a, self.run_dir, self.cbin, self.stop = a, run, cbin, threading.Event()
        self.procs, self.lives, self.events = {}, {}, []
        lo, hi = (float(x) for x in a.life.split(','))
        glo, ghi = (float(x) for x in a.gap.split(','))
        self.life, self.gap = (lo, hi), (glo, ghi)

    def start_one(self, slot):
        d = os.path.join(self.run_dir, 'client%02d' % slot)
        user = os.path.join(d, 'user')  # kept across lives: its shader cache and name stay (a returning player)
        os.makedirs(user, exist_ok=True)
        n = self.lives.get(slot, 0) + 1
        self.lives[slot] = n
        env = dict(os.environ)
        env.update({'BF_LOOPBACK_ONLY': '1', 'BF_LOOPBACK_ADDR': '127.0.0.%d' % (CLIENT_BASE + slot),
                    'BF_AUTO_JOIN': '1', 'BF_DEV_SCRIPTED': '1', 'BF_DEV_NO_OPEN': '1', 'BF_DEV_PAD': '',
                    'SDL_WINDOW_ACTIVATE_WHEN_SHOWN': '0', 'SDL_WINDOW_ACTIVATE_WHEN_RAISED': '0'})
        args = [os.path.join(self.cbin, 'bf1943.exe'), '--game_data_root=' + GAME_DATA, '--user_data_root=' + user,
                '--log_file=' + os.path.join(d, 'bf1943-%03d.log' % n), '--fullscreen=false',
                '--window_start=background', '--bf_online_host=' + BACKEND, '--bf_share_pipelines=false',
                '--bf_pipelines_url=http://127.0.0.1:9/no-upload', '--bf_report_endpoint=http://127.0.0.1:9/no-report',
                '--bf_update_feed=http://127.0.0.1:9/no-feed', '--mnk_mode=false', '--bf_discord_status=false',
                '--bf_master_volume=%d' % (100 if slot == 0 else 0), '--bf_voice_volume=0'] + self.a.client_arg
        if self.a.name_per_life:  # a new player each life (the server's stats table past 128 names)
            args.append('--bf_player_name=S%02dL%03d' % (slot, n))
        si = None
        if WINDOWS:
            si = subprocess.STARTUPINFO()
            si.dwFlags |= subprocess.STARTF_USESHOWWINDOW
            si.wShowWindow = 7  # SW_SHOWMINNOACTIVE
        out = open(os.path.join(d, 'stdout-%03d.txt' % n), 'wb')
        # Below normal: the clients' shader builds and rendering (several cores each at first) must not take the processor
        # from the server under test (churn1: the machine at 100 %, the server's ticks waiting) or from other sessions.
        flags = subprocess.BELOW_NORMAL_PRIORITY_CLASS if WINDOWS and not self.a.client_normal else 0
        p = subprocess.Popen(args, cwd=self.cbin, env=env, stdout=out, stderr=subprocess.STDOUT, startupinfo=si,
                             creationflags=flags)
        self.procs[slot] = p
        self.note('join', slot, n, p.pid)

    def leave(self, slot, how):
        p = self.procs.pop(slot, None)
        if not p or p.poll() is not None:
            return
        if how == 'close' and WINDOWS:
            # WM_CLOSE to its windows: the game closes as a player's would (its own disconnect).
            subprocess.run(['taskkill', '/PID', str(p.pid)], capture_output=True)
            try:
                p.wait(15)
            except subprocess.TimeoutExpired:
                how = 'kill (close timed out)'
        if p.poll() is None:
            p.kill()
            try:
                p.wait(10)
            except subprocess.TimeoutExpired:
                # (churn1, 14 Dec: a client slow to go raised here and ended this thread; the clients stopped churning
                # 5 minutes in and four stayed for the run) The whole tree forced, and the run goes on.
                if WINDOWS:
                    subprocess.run(['taskkill', '/F', '/T', '/PID', str(p.pid)], capture_output=True)
                how += ' (slow to end)'
        self.note('leave', slot, self.lives.get(slot, 0), p.pid, how)

    def note(self, *what):
        self.events.append((time.time(),) + what)
        with open(os.path.join(self.run_dir, 'clients.csv'), 'a', encoding='utf-8') as f:
            f.write(','.join(str(x) for x in (time.strftime('%H:%M:%S'),) + what) + '\n')
        Clients.live = sum(1 for p in self.procs.values() if p.poll() is None)

    def run(self):
        try:
            self.churn()
        except Exception as e:  # never silently: the run's log says the clients stopped
            log(self.run_dir, 'clients thread stopped: %r' % e)
            for s in list(self.procs):
                try:
                    self.leave(s, 'clients thread stopped')
                except Exception:
                    pass

    def churn(self):
        due = {s: time.time() + 20 + s * 25 for s in range(self.a.clients)}  # staggered first joins (shader loads)
        until = {}
        while not self.stop.wait(1):
            now = time.time()
            for s in range(self.a.clients):
                p = self.procs.get(s)
                if p is None and now >= due[s]:
                    self.start_one(s)
                    until[s] = now + random.uniform(*self.life)
                elif p is not None and p.poll() is not None:
                    self.note('exited', s, self.lives[s], p.pid, 'code %s' % p.returncode)
                    self.procs.pop(s)
                    due[s] = now + random.uniform(*self.gap)
                elif p is not None and now >= until.get(s, now + 1):
                    self.leave(s, 'kill' if random.random() < self.a.kill else 'close')
                    # Some come straight back (the 30 s rejoin path, Community Night's crash B).
                    due[s] = now + (random.uniform(3, 25) if random.random() < self.a.rejoin else random.uniform(*self.gap))
        for s in list(self.procs):
            self.leave(s, 'end of run')


# ---------------------------------------------------------------- the run
TIMING_LOCK = r'F:\1943 Reborn\Recomp\optim-1214\timing.lock'
OUR_SESSION = 'Server Optimisations'


def take_timing_lock(name):
    """RUN.md: stress and timing runs hold Recomp/optim-1214/timing.lock (session name and time; stale after 30 min).
    Returns True when this run wrote it (and so removes it), False when our session already held it; exits when another
    session holds a fresh one (14 Dec: churn1 ran without it over opt-win's timed run)."""
    if not WINDOWS:
        return False
    if os.path.exists(TIMING_LOCK):
        try:
            text = open(TIMING_LOCK, encoding='utf-8-sig', errors='replace').read()
        except OSError:
            text = ''
        if OUR_SESSION in text:
            return False
        if time.time() - os.path.getmtime(TIMING_LOCK) < 30 * 60:
            sys.exit('another session holds the timing lock: ' + text.strip()[:200])
    with open(TIMING_LOCK, 'w', encoding='utf-8') as f:
        f.write('%s (opt-server) %s: stress run %s\n' % (OUR_SESSION, time.strftime('%Y-%m-%d %H:%M'), name))
    return True


def run(a):
    root = os.path.abspath(a.root)
    run_dir = os.path.join(root, 'runs', 'stress', a.name)
    if os.path.exists(run_dir):
        sys.exit('run folder exists: ' + run_dir)
    if held_by_user():
        sys.exit('TekRantGaming holds the game slot (user)')
    # A soak (memory over hours, no clients) takes no timing lock: it would hold the other sessions' timed runs off
    # for hours; its server runs below normal priority instead, so it gives way to them.
    if a.soak and a.clients:
        sys.exit('a soak runs no clients')
    own_lock = False if a.soak else take_timing_lock(a.name)
    os.makedirs(run_dir)
    try:
        run_locked(a, root, run_dir)
    finally:
        if own_lock:
            try:
                os.remove(TIMING_LOCK)
            except OSError:
                pass


def run_locked(a, root, run_dir):
    sbuild = a.server_build or os.path.join(root, 'bf', 'out', 'build', 'bf-dev')
    cbuild = a.client_build or os.path.join(root, 'bf', 'out', 'build', 'bf-dev')
    # Linux: run from the build's AppDir as it is (its libraries beside it and in ../lib).
    sbin = copy_build(sbuild, os.path.join(root, 'runs', 'stress', '_sbin')) if WINDOWS else sbuild
    cbin = copy_build(cbuild, os.path.join(root, 'runs', 'stress', '_cbin')) if a.clients else None
    key = test_key()
    sdir = os.path.join(run_dir, 'server')
    suser = os.path.join(sdir, 'user')
    os.makedirs(os.path.join(sdir, 'squads'), exist_ok=True)
    os.makedirs(suser, exist_ok=True)
    if a.seed_bots:  # a server's bot data to start from (its own learned stores and grids, as a long-running server's)
        shutil.copytree(a.seed_bots, os.path.join(suser, 'bots'))
    events = {}
    for e in (x for x in a.events.split(',') if x):
        events[e] = True
    with open(os.path.join(sdir, 'events.json'), 'w', encoding='utf-8') as f:
        json.dump(events, f)
    maps = [m for m in a.rotation.split(',') if m in LEVELS]
    for e in a.env:
        k, v = e.split('=', 1)
        os.environ[k] = v
    with open(os.path.join(run_dir, 'args.json'), 'w', encoding='utf-8') as f:
        json.dump(vars(a), f, indent=1)

    procs = {}
    plasma = [PY, '-I', os.path.join(root, 'server', 'plasma.py'), '--host', BACKEND, '--theater-host', BACKEND,
              '--official-key-file', key, '--log', os.path.join(run_dir, 'backend.log'),
              *(['--careers-main', a.careers_main] if a.careers_main else  # as a server manager's own backend on a LAN
                ['--careers', os.path.join(run_dir, 'careers.db')])]  # the players' careers, to look at after the run
    procs['backend'] = subprocess.Popen(plasma, stdout=open(os.path.join(run_dir, 'backend.out'), 'wb'),
                                        stderr=subprocess.STDOUT)
    time.sleep(1.5)
    host = [PY, '-I', os.path.join(root, 'server', 'gmhost.py'), '--backend', BACKEND + ':18250', '--listen', GATEWAY,
            '--game-server', SERVER_IP + ':1003', '--name', 'Stress %s' % a.name, '--map', TITLES[maps[0]],
            '--maps', ','.join(TITLES[m] for m in maps), '--map-file', os.path.join(suser, 'current_map.txt'),
            '--match-file', os.path.join(suser, 'match.txt'), '--status-file', os.path.join(sdir, 'status.json'),
            '--log', os.path.join(sdir, 'host.log'), '--max-players', str(a.queue_cap or a.size), '--tick', '60',
            '--broadcast-file', os.path.join(sdir, 'broadcast.json'), '--events-file', os.path.join(sdir, 'events.json'),
            '--balance-file', os.path.join(sdir, 'balance.txt'), '--squad-inbox', os.path.join(sdir, 'squads'),
            '--squad-events', os.path.join(sdir, 'squads.txt'), '--stats-file', os.path.join(sdir, 'stats.txt'),
            '--official-key-file', key, '--custom-world', '--weather-system'] + list(a.host_arg)
    procs['host'] = subprocess.Popen(host, stdout=open(os.path.join(sdir, 'host.out'), 'wb'), stderr=subprocess.STDOUT)
    time.sleep(1)
    game = [os.path.join(sbin, 'bf1943.exe' if WINDOWS else 'bf1943'), '--game_data_root=' + GAME_DATA,
            '--user_data_root=' + suser, '--log_file=' + os.path.join(sdir, 'server.log'), '--fullscreen=false',
            '--window_start=hidden', '--server', '--cl=-dedicated -level ' + LEVELS[maps[0]],
            '--bf_map_rotation=' + ','.join(maps), '--bf_round_end_delay=15', '--bf_gm_max_players=%d' % a.size,
            '--bf_match_tickets=%d' % a.tickets, '--bf_bots=%d' % a.bots, '--bf_bots_difficulty=1',
            '--bf_team_balance=true', '--bf_balance_gap=2', '--bf_balance_min_players=4', '--bf_balance_delay=20',
            '--bf_balance_block_stacking=true', '--bf_balance_events=' + os.path.join(sdir, 'balance.txt'),
            '--bf_squad_inbox=' + os.path.join(sdir, 'squads'), '--bf_squad_events=' + os.path.join(sdir, 'squads.txt'),
            '--bf_stats_file=' + os.path.join(sdir, 'stats.txt'), '--bf_tick_rate=60', '--bf_net_update_rate=20',
            '--job_wait_floor_ms=20', '--bf_discord_status=false'] + a.server_arg
    env = dict(os.environ)
    env.update({'BF_LOOPBACK_ONLY': '1', 'BF_LOOPBACK_ADDR': SERVER_IP, 'SDL_AUDIO_DRIVER': 'dummy',
                'SDL_WINDOW_ACTIVATE_WHEN_SHOWN': '0'})
    if not WINDOWS:
        env.update({'SDL_VIDEO_DRIVER': 'offscreen', 'SDL_VIDEODRIVER': 'offscreen', 'LD_LIBRARY_PATH': sbin + os.pathsep + os.path.join(os.path.dirname(sbin), 'lib')})
    soak_flags = subprocess.BELOW_NORMAL_PRIORITY_CLASS if (a.soak and WINDOWS) else 0
    procs['server'] = subprocess.Popen(game, cwd=sbin, env=env, creationflags=soak_flags,
                                       stdout=open(os.path.join(sdir, 'stdout.txt'), 'wb'),
                                       stderr=subprocess.STDOUT)
    log(run_dir, 'started: backend %d, host %d, server %d (%s), %d bots, size %d, maps %s, events %s' % (
        procs['backend'].pid, procs['host'].pid, procs['server'].pid, sbuild, a.bots, a.size, maps, events))
    sampler = Sampler(run_dir, procs)
    sampler.start()
    clients = None
    if a.clients:
        time.sleep(40)  # the server's level up first
        clients = Clients(a, run_dir, cbin)
        clients.start()
    end = time.time() + a.minutes * 60
    why = 'time up'
    try:
        while time.time() < end:
            time.sleep(5)
            if held_by_user():
                why = 'TekRantGaming took the game slot (user)'
                break
            if procs['server'].poll() is not None:
                why = 'the server stopped, code %s' % procs['server'].returncode
                break
    except KeyboardInterrupt:
        why = 'stopped by hand'
    log(run_dir, 'ending: ' + why)
    if clients:
        clients.stop.set()
        clients.join(60)
        for p in list(clients.procs.values()):  # (none should be left; never one of ours running after the run)
            if p.poll() is None:
                p.kill()
    sampler.stop.set()
    for name in ('server', 'host', 'backend'):
        p = procs[name]
        if p.poll() is None:
            p.kill()
            p.wait(15)
    log(run_dir, 'all stopped')
    print(report(run_dir))


# ---------------------------------------------------------------- the report
TICKS = re.compile(r'BF server ticks: ([\d.]+) a second over (\d+) s, longest gap ([\d.]+) ms; gaps p50 ([\d.]+) '
                   r'p99 ([\d.]+) p99\.9 ([\d.]+) ms, (\d+) a tick late; the tick\'s work ([\d.]+) ms average '
                   r'\(([\d.]+) of it ours[^)]*\), ([\d.]+) ms longest \(([\d.]+) ours\); (\d+) ticks of 25 ms or more, '
                   r'(\d+) of 100 ms or more, (\d+) waits')
BOTCOST = re.compile(r'BF bots: cost over \d+ s with (\d+) bots: ([\d.]+) ms a tick on average, ([\d.]+) ms the worst')
TRAFFIC = re.compile(r'GMHOST traffic over 60 s: (\d+) players, to them ([\d.]+) kB/s each \(([\d.]+) kB/s in all\), '
                     r'from them ([\d.]+) kB/s each')
TROUBLE = re.compile(r'^\S+ \S+ [WEC] |FATAL|hang:|guard|no team: [1-9]|refused as full|ending the process')
LEVELCHG = re.compile(r'BF bots: level change to (.+?) took ([\d.]+) ms on the tick(?: \([^)]*\))?: the old map\'s save ([\d.]+), learned '
                      r'([\d.]+), grid ([\d.]+), style ([\d.]+), navmesh ([\d.]+)')
STALL = re.compile(r'BF server stall: (?:a tick took )?([\d.]+) ms')
WILL_LEAVE = re.compile(r'BF bots: (.+?) will leave (for a player|to even the teams|to make room)')
LEAVES = re.compile(r'BF bots: (.+?) (leaves \(|leaves at once|stays after all|is no longer in the player list)')
STAMP = re.compile(r'^\S+ (\d+):(\d+):(\d+(?:\.\d+)?) ')
LINE_HEAD = re.compile(r'^\S+ \S+ [A-Z] \S+\s+t\d+ ')


def pct(xs, p):
    xs = sorted(xs)
    return xs[min(len(xs) - 1, int(p / 100.0 * len(xs)))] if xs else float('nan')


def report(run_dir):
    out = ['# %s' % os.path.basename(run_dir)]
    slog = os.path.join(run_dir, 'server', 'server.log')
    rows, bots, trouble = [], [], {}
    levels, stalls, waits, leaving, last_t, day = [], [], [], {}, None, 0.0
    try:
        with open(slog, encoding='utf-8', errors='replace') as f:
            for line in f:
                m = TICKS.search(line)
                if m:
                    rows.append([float(x) for x in m.groups()])
                m = BOTCOST.search(line)
                if m:
                    bots.append((int(m[1]), float(m[2]), float(m[3])))
                m = LEVELCHG.search(line)
                if m:
                    levels.append((m[1],) + tuple(float(x) for x in m.groups()[1:]))
                m = STALL.search(line)
                if m:
                    stalls.append(float(m[1]))
                st = STAMP.match(line)
                if st:
                    t = int(st[1]) * 3600 + int(st[2]) * 60 + float(st[3])
                    if last_t is not None and t < last_t - 43200:
                        day += 86400
                    last_t = t
                    t += day
                    m = WILL_LEAVE.search(line)
                    if m and m[1] not in leaving:
                        leaving[m[1]] = t
                    m = LEAVES.search(line)
                    if m and m[1] in leaving:
                        told = leaving.pop(m[1])
                        if m[2] != 'stays after all':  # (kept on when a player left: no wait to count)
                            waits.append(t - told)
                if TROUBLE.search(line):
                    key = re.sub(r'\d+', 'N', LINE_HEAD.sub('', line).strip())[:120]
                    trouble[key] = trouble.get(key, 0) + 1
    except OSError:
        out.append('no server.log')
    if rows:
        rate = [r[0] for r in rows]
        late = [r[6] for r in rows]
        out.append('ticks: %d windows; rate min %.1f median %.1f; ticks late per 30 s median %d max %d; p99 gap median '
                   '%.2f max %.2f ms; longest gap max %.1f ms; work avg median %.2f ms (ours %.2f); work longest max '
                   '%.1f ms; ticks >=25 ms total %d, >=100 ms total %d' % (
                       len(rows), min(rate), pct(rate, 50), pct(late, 50), max(late), pct([r[4] for r in rows], 50),
                       max(r[4] for r in rows), max(r[2] for r in rows), pct([r[7] for r in rows], 50),
                       pct([r[8] for r in rows], 50), max(r[9] for r in rows), sum(r[11] for r in rows),
                       sum(r[12] for r in rows)))
    if bots:
        out.append('bots cost: %d windows, bots %d-%d, avg ms median %.3f, worst max %.1f' % (
            len(bots), min(b[0] for b in bots), max(b[0] for b in bots), pct([b[1] for b in bots], 50),
            max(b[2] for b in bots)))
    if levels:
        out.append('level changes: %d; on the tick ms median %.1f max %.1f (save %.1f, learned %.1f, grid %.1f, style %.1f, '
                   'navmesh %.1f at the median of each)' % (
                       len(levels), pct([l[1] for l in levels], 50), max(l[1] for l in levels),
                       *[pct([l[i] for l in levels], 50) for i in range(2, 7)]))
        out.append('  each: ' + '; '.join('%s %.1f (learned %.1f, grid %.1f, navmesh %.1f)' % (l[0], l[1], l[3], l[4], l[6])
                                          for l in levels))
    if stalls:
        out.append('stall lines: %d, longest %.0f ms, median %.0f ms' % (len(stalls), max(stalls), pct(stalls, 50)))
    if waits or leaving:
        out.append('bots leaving: %d left after median %.1f s, max %.1f s, %d over 60 s; %d still leaving at the end' % (
            len(waits), pct(waits, 50) if waits else 0, max(waits) if waits else 0, sum(w > 60 for w in waits),
            len(leaving)))
    traffic = []
    try:
        with open(os.path.join(run_dir, 'server', 'host.log'), encoding='utf-8', errors='replace') as f:
            traffic = [m.groups() for m in map(TRAFFIC.search, f) if m]
    except OSError:
        pass
    if traffic:
        busy = [t for t in traffic if int(t[0]) > 0]
        if busy:
            out.append('traffic (with players): %d minutes, to each player median %.1f kB/s, from each %.1f kB/s' % (
                len(busy), pct([float(t[1]) for t in busy], 50), pct([float(t[3]) for t in busy], 50)))
    try:
        with open(os.path.join(run_dir, 'samples.csv'), encoding='utf-8') as f:
            s = list(csv.DictReader(f))
        for name in ('server', 'host', 'backend'):
            v = [r for r in s if r['proc'] == name and r['cpu_pct_core'] != 'nan']
            if v:
                priv = [float(r['private_mb']) for r in v]
                t = [float(r['t']) for r in v]
                slope = 0.0
                if len(v) > 6:  # MB an hour, least squares over the second half (the start's loading left out)
                    h = len(v) // 2
                    tx, py_ = t[h:], priv[h:]
                    mt, mp = sum(tx) / len(tx), sum(py_) / len(py_)
                    den = sum((x - mt) ** 2 for x in tx)
                    slope = sum((x - mt) * (y - mp) for x, y in zip(tx, py_)) / den * 3600 if den else 0.0
                out.append('%s: cpu %% of a core median %.1f p95 %.1f; private MB start %.0f end %.0f max %.0f; '
                           'slope %.1f MB/h (second half); handles end %s' % (
                               name, pct([float(r['cpu_pct_core']) for r in v], 50),
                               pct([float(r['cpu_pct_core']) for r in v], 95), priv[0], priv[-1], max(priv), slope,
                               v[-1]['handles']))
    except OSError:
        pass
    if trouble:
        out.append('trouble lines (normalised, count):')
        for k, n in sorted(trouble.items(), key=lambda x: -x[1])[:40]:
            out.append('  %5d  %s' % (n, k))
    text = '\n'.join(out)
    with open(os.path.join(run_dir, 'report.txt'), 'w', encoding='utf-8') as f:
        f.write(text + '\n')
    return text


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest='cmd', required=True)
    r = sub.add_parser('run')
    r.add_argument('--name', required=True)
    r.add_argument('--root', required=True, help='the worktree')
    r.add_argument('--server-build', default='')
    r.add_argument('--client-build', default='')
    r.add_argument('--minutes', type=float, default=30)
    r.add_argument('--bots', type=int, default=62)
    r.add_argument('--size', type=int, default=64)
    r.add_argument('--clients', type=int, default=0)
    r.add_argument('--life', default='60,360', help='a client stays this many seconds (min,max)')
    r.add_argument('--gap', default='5,90', help='seconds before a client joins again (min,max)')
    r.add_argument('--rejoin', type=float, default=0.2, help='share of leaves followed by a rejoin within 25 s')
    r.add_argument('--kill', type=float, default=0.5, help='share of leaves by a kill (else a window close)')
    r.add_argument('--queue-cap', type=int, default=0, help="the host's --max-players (the backend's cap): set it under "
                   'the clients for a queue')
    r.add_argument('--events', default='christmas,boss,coral,presents,frozen')
    r.add_argument('--rotation', default='wake,coral,iwo,wake,guadalcanal')  # (Wake twice: boss and frozen take turns)
    r.add_argument('--tickets', type=int, default=0, help='bf_match_tickets: 0 auto, small for short rounds')
    r.add_argument('--server-arg', action='append', default=[])
    r.add_argument('--host-arg', action='append', default=[], help="an argument for gmhost.py (e.g. --host-arg=--admin-key=K)")
    r.add_argument('--client-arg', action='append', default=[])
    r.add_argument('--name-per-life', action='store_true', help='each client life joins under a new name')
    r.add_argument('--careers-main', default='', help='the backend keeps no careers: the main one is here (host:port), and '
                   'the server gets --bf_careers_backend by --server-arg')
    r.add_argument('--client-normal', action='store_true', help='the clients at normal priority: on a busy PC they never start '
                   'otherwise (for what happens in a match, not for timing)')
    r.add_argument('--soak', action='store_true', help='memory over hours: no timing lock, the server below normal priority (no clients)')
    r.add_argument('--seed-bots', default='', help="a bots folder copied into the server's user data first")
    r.add_argument('--env', action='append', default=[], help='K=V for every process of the run')
    p = sub.add_parser('report')
    p.add_argument('dir')
    a = ap.parse_args()
    if a.cmd == 'run':
        run(a)
    else:
        print(report(a.dir))


if __name__ == '__main__':
    main()
