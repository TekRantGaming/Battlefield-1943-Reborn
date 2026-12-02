#!/usr/bin/env python3
"""Low-end release gate (perf-04861, 2 Dec 2026): a release candidate against the previous release on a PC held to a
slow processor's shape. Fails on more than 3% less frames a second in any scenario, or on any first person gun
regression. Windows, developer builds (BF_DEV_TOOLS: the bf-dev preset) of both versions. See docs/RELEASES.md.

  python tools/bench/lowend_gate.py --old <previous release's bf-dev folder> --new <candidate's bf-dev folder>
                                    [--reps 2] [--game <game files>] [--out runs/lowend] [--only fps|gun]

What it runs (every run as tools/bench/bench.py measures, on this PC's own test backend at 127.0.0.5, muted, the window
in the background, never fullscreen):
 - The processor: the game held to 3 physical cores with one thread each (a job object's affinity, set before its
   first thread runs), the SMT siblings of those cores kept busy by a stress helper (an integer loop and a 24 MB random
   walk each, tools/bench/stress.c built on first use), so each game thread gets about a Zen 1 / Skylake core's speed
   and cache: the minimum test PC profile in docs/RELEASES.md. The server on the PC's last two cores (a remote host).
 - FPS scenarios, Potato preset, no frame limit, a 24 bot match, the soldier turning on the spot: Wake Island in a
   Reborn Operations storm, Guadalcanal at Daybreak (the weather look held on), Wake Island by day. A warm-up run per
   build first (the shader caches), then the builds by turns (A B, B A, ...).
 - The gun: the first person bone nearest the eye against its own client update's camera, frame to frame, while the
   view turns (BF_DEV_BONELOG, BF_DEV_VIEWLINES), at a steady 45 FPS and at a rate wandering between 38 and 66 FPS
   (BF_DEV_SLOW_FRAMES), all cores.
A run that other programs disturbed (more than 2.5 cores of their own during the window) is run again, up to 3 times.

Pass: in every FPS scenario the candidate's average FPS is at least 97% of the previous release's (the mean of the
reps), and its 1% low at least 95%; in every gun scenario its share of frames where the gun moves over 5 mm against the
view is no more than the previous release's plus 0.5 points, and its 99th percentile no more than 1.25 times the
previous plus 0.3 mm. Exit code 0 on a pass, 1 on a failure, 2 when it could not measure. report.md in the out folder.
"""
import argparse
import ctypes
import ctypes.wintypes as wt
import datetime
import json
import math
import os
import re
import shutil
import signal
import statistics
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PY = sys.executable
BACKEND = '127.0.0.5'
LEVELS = {'wake': 'Levels/Wake_island_s', 'guadalcanal': 'Levels/Guadal_Canal'}
LOOK = ['native_x_renderer_day_night', 'native_x_renderer_sky', 'native_x_renderer_rain_lens',
        'native_x_renderer_wetness', 'native_x_renderer_lamp_bloom', 'native_x_renderer_lens_flare']
WORLDS = {
    'day': [],
    'storm': ['--bf_world_day_night=true', '--bf_world_time=18.5', '--bf_world_day_minutes=0', '--bf_world_cloud_cover=0.9',
              '--bf_world_weather=1', '--bf_world_fog=0.5', '--bf_world_ground_fog=0.5', '--bf_world_wind=0.8',
              '--bf_world_weather_system=true'],
    'dawn': ['--bf_world_day_night=true', '--bf_world_time=6.1667', '--bf_world_day_minutes=0', '--bf_world_cloud_cover=0.9',
             '--bf_world_weather=1', '--bf_world_fog=0.5', '--bf_world_ground_fog=0.35', '--bf_world_wind=0.8',
             '--bf_world_ground_fog_height=1.2', '--bf_world_ground_fog_sparse=0.6', '--bf_world_weather_system=true'],
}
FPS_SCENARIOS = {'wake_storm': ('wake', 'storm'), 'guadalcanal_dawn': ('guadalcanal', 'dawn'), 'wake_day': ('wake', 'day')}
GUN_SCENARIOS = {'gun45': '22.222,22.222', 'gun_uneven': '15,26'}

k32 = ctypes.WinDLL('kernel32', use_last_error=True) if os.name == 'nt' else None


# ---- the processor shape

def physical_cores():
    """Each physical core's logical processor mask, in order (GetLogicalProcessorInformation)."""
    n = wt.DWORD(0)
    k32.GetLogicalProcessorInformation(None, ctypes.byref(n))
    buf = ctypes.create_string_buffer(n.value)
    if not k32.GetLogicalProcessorInformation(buf, ctypes.byref(n)):
        sys.exit('GetLogicalProcessorInformation failed')
    cores = []
    for off in range(0, n.value, 32):
        mask = int.from_bytes(buf.raw[off:off + 8], 'little')
        relation = int.from_bytes(buf.raw[off + 8:off + 12], 'little')
        if relation == 0:  # RelationProcessorCore
            cores.append(mask)
    return cores


def shape():
    """(game mask, stress mask, server mask): 3 cores one thread each, their siblings busy, the last 2 cores' server."""
    cores = physical_cores()
    if len(cores) < 6:
        sys.exit(f'this PC has {len(cores)} cores: the gate needs 6 (3 for the game, the server apart)')
    game = stress = 0
    for m in cores[:3]:
        low = m & -m
        game |= low
        stress |= m & ~low
    server = cores[-1] | cores[-2]
    if not stress:
        print('note: no SMT on this PC: the game cores run at their full speed (no stress helper)', file=sys.stderr)
    return game, stress, server


def stress_exe(out):
    exe = out / 'stress.exe'
    if exe.exists():
        return exe
    src = Path(__file__).with_name('stress.c')
    for cc in ('clang', 'clang-cl', 'cl'):
        if shutil.which(cc):
            args = [cc, '-O2', str(src), '-o', str(exe)] if cc == 'clang' else [cc, '/O2', str(src), f'/Fe:{exe}']
            if subprocess.run(args, capture_output=True, cwd=str(out)).returncode == 0 and exe.exists():
                return exe
    sys.exit('could not build tools/bench/stress.c (needs clang or cl on PATH: a Visual Studio prompt)')


class JOBLIMIT(ctypes.Structure):
    _fields_ = [('PerProcessUserTimeLimit', ctypes.c_int64), ('PerJobUserTimeLimit', ctypes.c_int64),
                ('LimitFlags', wt.DWORD), ('MinimumWorkingSetSize', ctypes.c_size_t),
                ('MaximumWorkingSetSize', ctypes.c_size_t), ('ActiveProcessLimit', wt.DWORD),
                ('Affinity', ctypes.c_size_t), ('PriorityClass', wt.DWORD), ('SchedulingClass', wt.DWORD)]


class PPTS(ctypes.Structure):
    _fields_ = [('Version', wt.ULONG), ('ControlMask', wt.ULONG), ('StateMask', wt.ULONG)]


class FILETIME(ctypes.Structure):
    _fields_ = [('lo', wt.DWORD), ('hi', wt.DWORD)]


k32.OpenProcess.restype = wt.HANDLE
k32.OpenProcess.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
k32.CreateJobObjectW.restype = wt.HANDLE
k32.CreateJobObjectW.argtypes = [ctypes.c_void_p, ctypes.c_wchar_p]
k32.SetInformationJobObject.argtypes = [wt.HANDLE, ctypes.c_int, ctypes.c_void_p, wt.DWORD]
k32.AssignProcessToJobObject.argtypes = [wt.HANDLE, wt.HANDLE]
k32.SetProcessInformation.argtypes = [wt.HANDLE, ctypes.c_int, ctypes.c_void_p, wt.DWORD]
k32.GetProcessTimes.argtypes = [wt.HANDLE] + [ctypes.c_void_p] * 4
k32.GetSystemTimes.argtypes = [ctypes.c_void_p] * 3
k32.CloseHandle.argtypes = [wt.HANDLE]
k32.CreateMutexW.restype = wt.HANDLE
ntdll = ctypes.WinDLL('ntdll')
ntdll.NtResumeProcess.argtypes = [wt.HANDLE]


def limit(pid, mask, jobs):
    """The process (created suspended) held to the mask by a job object, then resumed."""
    h = k32.OpenProcess(0x0200 | 0x0800 | 0x1000 | 0x0100 | 0x0001, False, pid)
    job = k32.CreateJobObjectW(None, None)
    info = JOBLIMIT()
    info.LimitFlags = 0x10  # JOB_OBJECT_LIMIT_AFFINITY
    info.Affinity = mask
    ok = k32.SetInformationJobObject(job, 2, ctypes.byref(info), ctypes.sizeof(info)) and k32.AssignProcessToJobObject(job, h)
    jobs.append(job)
    ntdll.NtResumeProcess(h)
    k32.CloseHandle(h)
    return ok


def no_ecoqos(pid):
    """Windows 11 never throttles the background test window (as a player's game in front)."""
    h = k32.OpenProcess(0x0200, False, pid)
    if h:
        st = PPTS(1, 0x1 | 0x4, 0)
        k32.SetProcessInformation(h, 4, ctypes.byref(st), ctypes.sizeof(st))
        k32.CloseHandle(h)


def seconds_of(t):
    return ((t.hi << 32) | t.lo) / 1e7


def cpu_seconds(pid):
    h = k32.OpenProcess(0x1000, False, pid)
    if not h:
        return 0.0
    c, e, k, u = FILETIME(), FILETIME(), FILETIME(), FILETIME()
    k32.GetProcessTimes(h, ctypes.byref(c), ctypes.byref(e), ctypes.byref(k), ctypes.byref(u))
    k32.CloseHandle(h)
    return seconds_of(k) + seconds_of(u)


def system_busy():
    i, k, u = FILETIME(), FILETIME(), FILETIME()
    k32.GetSystemTimes(ctypes.byref(i), ctypes.byref(k), ctypes.byref(u))
    return seconds_of(k) + seconds_of(u) - seconds_of(i)


# ---- the PC's game test slot

def other_games():
    r = subprocess.run(['powershell', '-NoProfile', '-Command',
                        "Get-CimInstance Win32_Process -Filter \"Name='bf1943.exe'\" | ForEach-Object { $_.ExecutablePath }"],
                       capture_output=True, text=True)
    return [p for p in r.stdout.split() if p.strip()]


class Slot:
    """Global\\BF1943-game-test-slot: one game test at a time on this PC; never while another game runs."""

    def __enter__(self):
        self.h = k32.CreateMutexW(None, False, 'Global\\BF1943-game-test-slot')
        if k32.WaitForSingleObject(self.h, 3 * 3600 * 1000) not in (0, 0x80):
            sys.exit('the game test slot was never free in 3 h')
        waited = 0
        while other_games():
            if waited > 3 * 3600:
                sys.exit('another game ran for 3 h')
            time.sleep(15)
            waited += 15
        return self

    def __exit__(self, *e):
        k32.ReleaseMutex(self.h)
        k32.CloseHandle(self.h)


# ---- one run

def wait_for(path, text, seconds, proc):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        try:
            if text in path.read_text(errors='replace'):
                return True
        except OSError:
            pass
        if proc.poll() is not None:
            return False
        time.sleep(1)
    return False


def line_count(path):
    try:
        with open(path, 'rb') as f:
            return sum(1 for _ in f)
    except OSError:
        return 0


def stop(proc):
    if proc is None or proc.poll() is not None:
        return
    try:
        proc.send_signal(signal.CTRL_BREAK_EVENT)
        proc.wait(8)
    except Exception:
        pass
    if proc.poll() is None:
        subprocess.run(['taskkill', '/F', '/T', '/PID', str(proc.pid)], capture_output=True)


def one_run(a, build, out, level, world, masks, gun=None, warm_from=None, seconds=60.0):
    """A match on our own server: returns the measured window's figures, or {'error': ...}."""
    game_mask, stress_mask, server_mask = masks
    exe = Path(build) / 'bf1943.exe'
    if out.exists():
        shutil.rmtree(out)
    if warm_from:
        shutil.copytree(warm_from / 'user', out / 'user', ignore=shutil.ignore_patterns('*.log', 'crashes', 'bf1943-settings.txt'))
    else:
        (out / 'user').mkdir(parents=True)
    (out / 'server-user').mkdir(parents=True)
    settings = ['frame_rate = unlimited', 'vsync = off', 'fullscreen = off', 'cvar.bf_master_volume = 0',
                'cvar.bf_voice_volume = 0']
    look = world != 'day'
    if look:
        settings += [f'cvar.{c} = true' for c in LOOK]
    (out / 'user' / 'bf1943-settings.txt').write_text('\n'.join(settings) + '\n')
    flags = subprocess.CREATE_NEW_PROCESS_GROUP
    common = ['--fullscreen=false', f'--game_data_root={a.game}', '--bf_update_feed=http://127.0.0.1:9/no-feed']
    env = dict(os.environ, BF_LOOPBACK_ONLY='1', BF_DEV_SCRIPTED='1', BF_DEV_NO_OPEN='1', SDL_AUDIO_DRIVER='dummy')
    if look:
        env['BF_DEV_KEEP_LOOK'] = '1'
    jobs, procs = [], {}
    try:
        procs['backend'] = subprocess.Popen([PY, '-I', str(ROOT / 'server' / 'plasma.py'), '--seconds', '900', '--log',
                                             str(out / 'plasma.log'), '--host', BACKEND, '--theater-host', BACKEND],
                                            cwd=str(ROOT), stdout=open(out / 'plasma.out', 'w'), stderr=subprocess.STDOUT,
                                            creationflags=flags | 0x08000000)
        time.sleep(2)
        sa = [str(exe), *common, f'--user_data_root={out / "server-user"}', f'--log_file={out / "server.log"}',
              '--window_start=hidden', '--server', f'--cl=-dedicated -level {LEVELS[level]}', f'--bf_map_rotation={level}',
              '--bf_round_end_delay=45', f'--bf_gm_backend={BACKEND}:18250', '--bf_gm_listen=127.0.0.2:1000',
              '--bf_gm_name=lowend gate', '--bf_gm_listed=true', '--bf_gm_upnp=false', '--bf_bots=24',
              '--bf_gm_max_players=32', '--bf_master_volume=0', '--bf_discord_status=false', f'--bf_online_host={BACKEND}',
              *WORLDS[world]]
        procs['server'] = subprocess.Popen(sa, cwd=str(exe.parent), env=env, stdout=open(out / 'server-stdout.txt', 'w'),
                                           stderr=subprocess.STDOUT, creationflags=flags | 0x4)
        limit(procs['server'].pid, server_mask, jobs)
        no_ecoqos(procs['server'].pid)
        if not wait_for(out / 'server.log', 'registered with the backend', 150, procs['server']):
            return {'error': 'the server never registered'}
        cenv = dict(env, BF_AUTO_JOIN='1', BF_FRAME_STATS='1', BF_FRAME_TIMES=str(out / 'frame_times.txt'),
                    BF_BENCH_PRESET='Potato', BF_BENCH_TURN='30,' + ('1.0' if gun else '0.5'))
        if gun:
            # The gun: the right stick held full; the followed bone the one moving most within 0.5 m of the eye (the
            # weapon in the hands; 1.2 m finds a hip bone that hides the shake).
            cenv.update(BF_DEV_SLOW_FRAMES=gun, BF_DEV_BONELOG='1', BF_DEV_BONELOG_R='0.5',
                        BF_DEV_BONELOG_AFTER='45:4800', BF_DEV_VIEWLINES='200000')
        ca = [str(exe), *common, f'--user_data_root={out / "user"}', f'--log_file={out / "bf1943.log"}',
              f'--bf_online_host={BACKEND}', '--native_x_renderer=true', '--bf_engine_d3d_path=true',
              '--window_start=background', '--bf_master_volume=0', '--bf_voice_volume=0', '--bf_achievement_sound=false',
              '--bf_discord_status=false', '--bf_max_fps=0']
        if look:
            ca += [f'--{c}=true' for c in LOOK]
        procs['client'] = subprocess.Popen(ca, cwd=str(exe.parent), env=cenv, stdout=open(out / 'stdout.txt', 'w'),
                                           stderr=subprocess.STDOUT, creationflags=flags | (0x4 if not gun else 0))
        stress_pid = None
        if not gun:  # the FPS runs: the processor's shape; the gun runs keep every core (their rate is set)
            if not limit(procs['client'].pid, game_mask, jobs):
                return {'error': 'the job object (CPU limit) failed'}
            if stress_mask:
                procs['stress'] = subprocess.Popen([str(a.stress), f'{stress_mask:X}', '24', '900'],
                                                   stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT, creationflags=0x08000000)
                stress_pid = procs['stress'].pid
        if not wait_for(out / 'bf1943.log', 'level loaded, spawning', 300, procs['client']):
            return {'error': 'the game never reached the level'}
        no_ecoqos(procs['client'].pid)
        time.sleep(40)
        if procs['client'].poll() is not None:
            return {'error': 'the game ended early'}
        no_ecoqos(procs['client'].pid)
        pids = [procs['client'].pid, procs['server'].pid] + ([stress_pid] if stress_pid else [])
        f0, t0, s0, own0 = line_count(out / 'frame_times.txt'), time.time(), system_busy(), sum(cpu_seconds(p) for p in pids)
        c0 = cpu_seconds(procs['client'].pid)
        time.sleep(seconds)
        f1, t1, s1, own1 = line_count(out / 'frame_times.txt'), time.time(), system_busy(), sum(cpu_seconds(p) for p in pids)
        c1 = cpu_seconds(procs['client'].pid)
    finally:
        for k in ('client', 'server', 'backend'):
            stop(procs.get(k))
        if procs.get('stress') is not None and procs['stress'].poll() is None:
            subprocess.run(['taskkill', '/F', '/PID', str(procs['stress'].pid)], capture_output=True)
        for j in jobs:
            k32.CloseHandle(j)
    ft = [float(x) for x in open(out / 'frame_times.txt') if x.strip()][f0:f1]
    if not ft:
        return {'error': 'no frames in the window'}
    s = sorted(ft)
    n1 = max(1, len(s) // 100)
    res = {'fps': len(ft) / (sum(ft) / 1000), 'low1': 1000 / (sum(s[-n1:]) / n1), 'frames': len(ft),
           'cpu_cores': (c1 - c0) / (t1 - t0), 'other_cores': ((s1 - s0) - (own1 - own0)) / (t1 - t0)}
    if gun:
        res.update(gun_measure(out / 'stdout.txt'))
    (out / 'result.json').write_text(json.dumps(res, indent=1))
    return res


BONE = re.compile(r'BF bones: frame (\d+) f \S+ blended \w+ world (\S+) (\S+) (\S+) camera .* tick (\d+) update (\d+)')
VIEW = re.compile(r'BF view: update (\d+) pos (\S+) (\S+) (\S+) rows (\S+) (\S+) (\S+) (\S+) (\S+) (\S+) (\S+) (\S+) (\S+)')


def gun_measure(path):
    """The followed first person bone in its own client update's camera (right, up, forward), frame to frame: the
    share of frames it moves over 5 mm against the view, the 99th percentile (mm), and how often it goes back and forth."""
    views, bones = {}, {}
    for line in open(path, encoding='utf-8', errors='replace'):
        m = VIEW.search(line)
        if m:
            g = [float(x) for x in m.groups()[1:]]
            views.setdefault(int(m.group(1)), (g[0:3], [g[3:6], g[6:9], g[9:12]]))
            continue
        m = BONE.search(line)
        if m:  # a frame's last line (bf_steady_fp_gun's second pass logs the drawn bones again)
            bones[int(m.group(1))] = (int(m.group(6)), [float(x) for x in m.groups()[1:4]])
    seq = []
    for f in sorted(bones):
        u, w = bones[f]
        if u in views:  # a bone line can come before its update's view line: matched once all are read
            p, r = views[u]
            seq.append((f, [sum((w[c] - p[c]) * r[k][c] for c in range(3)) for k in range(3)]))
    steps, back, prev, pd = [], 0, None, None
    for f, v in seq:
        if prev and f == prev[0] + 1:
            d = [x - y for x, y in zip(v, prev[1])]
            l = math.sqrt(sum(x * x for x in d)) * 1000
            if l < 200:
                steps.append(l)
                if pd and l > 1 and pd[1] > 1 and sum(x * y for x, y in zip(d, pd[0])) < 0:
                    back += 1
                pd = (d, l)
        prev = (f, v)
    if len(steps) < 300:
        return {'gun_error': f'only {len(steps)} gun frames'}
    s = sorted(steps)
    return {'gun_frames': len(s), 'gun_over5': 100 * sum(x > 5 for x in s) / len(s), 'gun_p99': s[99 * len(s) // 100],
            'gun_back': 100 * back / len(s)}


def measured(a, build, out, *args, **kw):
    """A run, again while other programs disturbed it (over 2.5 cores of their own), up to 3 times."""
    for attempt in range(4):
        r = one_run(a, build, out, *args, **kw)
        if 'error' in r or r['other_cores'] <= 2.5 or attempt == 3:
            return r
        print(f'  {out.name}: other programs used {r["other_cores"]:.1f} cores: again', flush=True)
        time.sleep(60)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--old', required=True, help='the previous release\'s developer build folder')
    p.add_argument('--new', required=True, help='the candidate\'s developer build folder')
    p.add_argument('--reps', type=int, default=2)
    p.add_argument('--game', default=os.environ.get('BF_GAME_DATA', str(ROOT / 'input' / 'pkg')))
    p.add_argument('--out', default=str(ROOT / 'runs' / 'lowend'))
    p.add_argument('--only', choices=('fps', 'gun'))
    a = p.parse_args()
    if os.name != 'nt':
        sys.exit('the gate runs on Windows (job objects)')
    out = Path(a.out) / datetime.datetime.now().strftime('%Y%m%d-%H%M')
    out.mkdir(parents=True)
    masks = shape()
    a.stress = stress_exe(out) if masks[1] else None
    builds = {'old': a.old, 'new': a.new}
    results = {}
    with Slot():
        if a.only != 'gun':
            for sc, (level, world) in FPS_SCENARIOS.items():
                for b in builds:
                    print(f'{sc} {b}: warm-up', flush=True)
                    measured(a, builds[b], out / f'{sc}_{b}_warm', level, world, masks, seconds=20)
                for r in range(a.reps):
                    for b in (('old', 'new') if r % 2 == 0 else ('new', 'old')):
                        res = measured(a, builds[b], out / f'{sc}_{b}_r{r}', level, world, masks,
                                       warm_from=out / f'{sc}_{b}_warm')
                        print(f'{sc} {b} r{r}: {res}', flush=True)
                        results.setdefault(sc, {}).setdefault(b, []).append(res)
        if a.only != 'fps':
            for sc, rate in GUN_SCENARIOS.items():
                for r in range(a.reps):
                    for b in (('old', 'new') if r % 2 == 0 else ('new', 'old')):
                        res = measured(a, builds[b], out / f'{sc}_{b}_r{r}', 'wake', 'day', masks, gun=rate)
                        print(f'{sc} {b} r{r}: {res}', flush=True)
                        results.setdefault(sc, {}).setdefault(b, []).append(res)
    (out / 'results.json').write_text(json.dumps(results, indent=1))
    lines = [f'# Low-end gate {out.name}', '', f'old: {a.old}', f'new: {a.new}', '',
             '| scenario | figure | old | new | change | verdict |', '|---|---|---|---|---|---|']
    failed = broken = False

    def mean(rs, k):
        v = [x[k] for x in rs if k in x]
        return statistics.mean(v) if v else None

    for sc, by in results.items():
        o, n = by.get('old', []), by.get('new', [])
        if any('error' in x or 'gun_error' in x for x in o + n):
            broken = True
            lines.append(f'| {sc} | runs | | | | not measured: {[x.get("error") or x.get("gun_error") for x in o + n]} |')
            continue
        if sc in FPS_SCENARIOS:
            for k, floor in (('fps', 0.97), ('low1', 0.95)):
                mo, mn = mean(o, k), mean(n, k)
                ok = mn >= mo * floor
                failed |= not ok
                lines.append(f'| {sc} | {k} | {mo:.1f} | {mn:.1f} | {100 * (mn / mo - 1):+.1f}% | {"pass" if ok else "FAIL"} |')
        else:
            mo, mn = mean(o, 'gun_over5'), mean(n, 'gun_over5')
            ok = mn <= mo + 0.5
            failed |= not ok
            lines.append(f'| {sc} | gun over 5 mm (% frames) | {mo:.2f} | {mn:.2f} | {mn - mo:+.2f} | {"pass" if ok else "FAIL"} |')
            mo, mn = mean(o, 'gun_p99'), mean(n, 'gun_p99')
            ok = mn <= mo * 1.25 + 0.3
            failed |= not ok
            lines.append(f'| {sc} | gun 99% (mm) | {mo:.2f} | {mn:.2f} | {mn - mo:+.2f} | {"pass" if ok else "FAIL"} |')
    verdict = 'NOT MEASURED' if broken else 'FAIL' if failed else 'PASS'
    lines += ['', f'**{verdict}**']
    (out / 'report.md').write_text('\n'.join(lines) + '\n')
    print('\n'.join(lines))
    sys.exit(2 if broken else 1 if failed else 0)


if __name__ == '__main__':
    main()
