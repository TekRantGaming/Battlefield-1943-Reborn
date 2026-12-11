"""fastturn-gun-0487: one gun run (a match on our own server, the gun logged per frame during fast turns).
Developer builds (bf-dev preset) only. Output in runs/gun/<name>; then gunaim.py / gunan.py on it.

  python -I tools/bench/gun_turns/gunrun.py <name> <build dir> <rate> <input> [KEY=VALUE env ...] [--arg=value ...]

KEY=VALUE: environment for the game, or cvar.<name>=<value> written to its settings file (the player's settings).
rate:  uncapped | a number (the settings file's frame rate with V-Sync, as a player's) | 40 | 45 | 52 | 90 | uneven
       (40 to 90 and uneven: BF_DEV_SLOW_FRAMES, no limit)
input: none                             (no turning: KEY=VALUE's BF_SPAWN_PRESSES / BF_MATCH_SCRIPT only)
       flick:<counts/s>:<on s>:<off s>  (developer mouse flicks: right, still, left, still)
       flickxy:<x counts/s>:<y counts/s>:<on s>:<off s>  (diagonal flicks)
       mswing:<counts/s>:<period s>       (developer mouse swung by a sine)
       mhold:<counts/s>                   (developer mouse turning steadily)
       stick:<strength>:<swing s>[:<deg>] (right stick; swing < 0 square, 0 held; deg its direction, 90 up/down)
Runs in the game test slot (Global\\BF1943-game-test-slot), never while another bf1943.exe runs; windowed, in the back.
"""
import os
import subprocess
import sys
import time
import json
import shutil
from pathlib import Path

WT = Path(__file__).resolve().parents[3]  # the checkout
sys.path.insert(0, str(WT / 'tools' / 'bench'))
import lowend_gate as G  # noqa: E402

OUT = WT / 'runs' / 'gun'
GAME = str(WT / 'input' / 'pkg')


def run(name, build, rate, inp, extra_env, extra_args, seconds=45.0):
    out = OUT / name
    if out.exists():
        shutil.rmtree(out)
    (out / 'user').mkdir(parents=True)
    (out / 'server-user').mkdir(parents=True)
    capped = rate.isdigit() and rate not in ('40', '45', '30', '52', '90')
    settings = [f'frame_rate = {rate}' if capped else 'frame_rate = unlimited', 'vsync = on' if capped else 'vsync = off',
                'fullscreen = off', 'cvar.bf_master_volume = 0', 'cvar.bf_voice_volume = 0']
    settings += [k + ' = ' + v for k, v in extra_env.items() if k.startswith('cvar.')]
    # GUNRUN_SEED_USER=<folder> (rendering plan stage 4): the client's user folder starts as a copy of that one (its
    # cache and settings: a second start), the run's own settings over its settings.
    seed = extra_env.get('GUNRUN_SEED_USER')
    if seed:
        shutil.copytree(seed, out / 'user', dirs_exist_ok=True)
        ours = {line.split('=', 1)[0].strip() for line in settings}
        old = out / 'user' / 'bf1943-settings.txt'
        kept = [line for line in (old.read_text().splitlines() if old.exists() else [])
                if '=' in line and line.split('=', 1)[0].strip() not in ours]
        settings = kept + settings
    extra_env = {k: v for k, v in extra_env.items() if not k.startswith('cvar.') and k != 'GUNRUN_SEED_USER'}
    (out / 'user' / 'bf1943-settings.txt').write_text('\n'.join(settings) + '\n')
    exe = Path(build) / 'bf1943.exe'
    flags = subprocess.CREATE_NEW_PROCESS_GROUP
    common = ['--fullscreen=false', f'--game_data_root={GAME}', '--bf_update_feed=http://127.0.0.1:9/no-feed']
    env = dict(os.environ, BF_LOOPBACK_ONLY='1', BF_DEV_SCRIPTED='1', BF_DEV_NO_OPEN='1', SDL_AUDIO_DRIVER='dummy')
    procs = {}
    jobs = []
    try:
        procs['backend'] = subprocess.Popen([G.PY, '-I', str(WT / 'server' / 'plasma.py'), '--seconds', '900', '--log',
                                             str(out / 'plasma.log'), '--host', G.BACKEND, '--theater-host', G.BACKEND],
                                            cwd=str(WT), stdout=open(out / 'plasma.out', 'w'), stderr=subprocess.STDOUT,
                                            creationflags=flags | 0x08000000)
        time.sleep(2)
        sa = [str(exe), *common, f'--user_data_root={out / "server-user"}', f'--log_file={out / "server.log"}',
              '--window_start=hidden', '--server', f'--cl=-dedicated -level {G.LEVELS["wake"]}', '--bf_map_rotation=wake',
              '--bf_round_end_delay=45', f'--bf_gm_backend={G.BACKEND}:18250', '--bf_gm_listen=127.0.0.2:1000',
              '--bf_gm_name=fastturn gun', '--bf_gm_listed=true', '--bf_gm_upnp=false', '--bf_bots=8',
              '--bf_gm_max_players=32', '--bf_master_volume=0', '--bf_discord_status=false', f'--bf_online_host={G.BACKEND}']
        procs['server'] = subprocess.Popen(sa, cwd=str(exe.parent), env=env, stdout=open(out / 'server-stdout.txt', 'w'),
                                           stderr=subprocess.STDOUT, creationflags=flags)
        if not G.wait_for(out / 'server.log', 'registered with the backend', 150, procs['server']):
            return {'error': 'the server never registered'}
        cenv = dict(env, BF_AUTO_JOIN='1', BF_FRAME_STATS='1', BF_FRAME_TIMES=str(out / 'frame_times.txt'),
                    BF_BENCH_PRESET='Potato', BF_DEV_GUNVIEW='400000', BF_DEV_VIEWLINES='800000')
        kind, *p = inp.split(':')
        if kind == 'flickxy':  # flickxy:<x counts/s>:<y counts/s>:<on>:<off> (diagonal flicks: yaw and pitch)
            cenv.update(BF_DEV_MOUSE=f'{p[0]},{p[1]}', BF_DEV_MOUSE_AT='25', BF_DEV_MOUSE_FOR='600',
                        BF_DEV_MOUSE_FLICK=f'{p[2]},{p[3]}')
        elif kind == 'flick':
            cenv.update(BF_DEV_MOUSE=f'{p[0]},0', BF_DEV_MOUSE_AT='25', BF_DEV_MOUSE_FOR='600',
                        BF_DEV_MOUSE_FLICK=f'{p[1]},{p[2]}')
        elif kind == 'mswing':
            cenv.update(BF_DEV_MOUSE=f'{p[0]},0', BF_DEV_MOUSE_AT='25', BF_DEV_MOUSE_FOR='600', BF_DEV_MOUSE_SWING=p[1])
        elif kind == 'mhold':
            cenv.update(BF_DEV_MOUSE=f'{p[0]},0', BF_DEV_MOUSE_AT='25', BF_DEV_MOUSE_FOR='600')
        elif kind == 'stick':
            cenv.update(BF_BENCH_TURN=f'25,{p[0]},{p[1]}' + (f',{p[2]}' if len(p) > 2 else ''))
        elif kind == 'none':  # no turning: the run's own BF_SPAWN_PRESSES / BF_MATCH_SCRIPT (ads-fire-0487: shots)
            pass
        else:
            sys.exit(f'input? {inp}')
        rates = {'40': '25,25', '52': '19.231,19.231', '90': '11.111,11.111', '45': '22.222,22.222', 'uneven': '15,26', '30': '33.333,33.333'}
        ca = [str(exe), *common, f'--user_data_root={out / "user"}', f'--log_file={out / "bf1943.log"}',
              f'--bf_online_host={G.BACKEND}', '--native_x_renderer=true', '--bf_engine_d3d_path=true',
              '--window_start=background', '--bf_master_volume=0', '--bf_voice_volume=0', '--bf_achievement_sound=false',
              '--bf_discord_status=false']
        if rate in rates:
            cenv['BF_DEV_SLOW_FRAMES'] = rates[rate]
            ca.append('--bf_max_fps=0')
        elif rate == 'uncapped':
            ca.append('--bf_max_fps=0')
        # a number: the settings file's frame rate with V-Sync (as a player's)
        cenv.update(extra_env)
        ca += extra_args
        procs['client'] = subprocess.Popen(ca, cwd=str(exe.parent), env=cenv, stdout=open(out / 'stdout.txt', 'w'),
                                           stderr=subprocess.STDOUT, creationflags=flags)
        if not G.wait_for(out / 'bf1943.log', 'level loaded, spawning', 300, procs['client']):
            return {'error': 'the game never reached the level'}
        G.no_ecoqos(procs['client'].pid)
        # The window measured, watched for other programs' compiles (a game beside one fell to 30 FPS with 100 ms
        # hitches: run g_still_120): such a run is done again.
        end = time.time() + 25 + seconds
        while time.time() < end:
            if busy_now():
                return {'error': 'disturbed', 'busy': busy_now()}
            time.sleep(5)
        if procs['client'].poll() is not None:
            return {'error': 'the game ended early'}
    finally:
        for k in ('client', 'server', 'backend'):
            G.stop(procs.get(k))
    (out / 'run.json').write_text(json.dumps({'name': name, 'build': str(build), 'rate': rate, 'input': inp,
                                              'env': extra_env, 'args': extra_args}, indent=1))
    return {'ok': str(out)}


BUSY = ('clang-22.exe', 'clang++.exe', 'clang-cl.exe', 'cl.exe', 'ninja.exe', 'lld-link.exe', 'link.exe', 'ffmpeg.exe')


def busy_now():
    out = subprocess.run(['tasklist', '/fo', 'csv', '/nh'], capture_output=True, text=True).stdout.lower()
    return [b for b in BUSY if '"' + b + '"' in out]


def quiet(limit=3600):
    """Timing runs only on a quiet machine: wait (up to an hour) until no compiler or encoder of anyone's runs."""
    t0 = time.time()
    while time.time() - t0 < limit:
        busy = busy_now()
        if not busy:
            return
        print('waiting, busy:', busy, flush=True)
        time.sleep(30)


def main():
    name, build, rate, inp = sys.argv[1:5]
    env, args = {}, []
    for x in sys.argv[5:]:
        if x.startswith('--'):
            args.append(x)
        else:
            k, v = x.split('=', 1)
            env[k] = v
    for attempt in range(4):
        quiet()  # before taking the slot (never hold it while waiting), and again once it is ours
        with G.Slot():
            quiet()
            r = run(name, build, rate, inp, env, args)
        if r.get('error') != 'disturbed':
            break
        print(name, 'disturbed by', r['busy'], ': again', flush=True)
    print(name, r, flush=True)


if __name__ == '__main__':
    main()
