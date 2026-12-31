"""The swap routine (task T-0016): every function that passes Level 1, swapped into the private Reborn build and
proven on the routes, unattended, end to end.

    python -I port/swap/routine.py run [--frames 7200] [--maps wake guadalcanal iwo coral]
                                       [--scenarios launcher_menus wake_infantry ...] [--seconds N]
                                       [--halve-frames 1800] [--no-build] [--work DIR]
    python -I port/swap/routine.py write --work DIR      only writes data/swap.tsv and docs/swap-status.md again

What `run` does, each step kept in the work folder (by default build/swap/routine/<date>), so a run that stopped
goes on where it was when it is started again with the same --work:

1. The fixed routes of Level 3 (port/record/route.py, scripts/verify/level3/play.py): the bf-route build with
   every Level 1 pass, then for each map a run with nothing on, a second one to show it repeats, and one with every
   function on. A route that differs is halved (scripts/verify/level3/halve.py, with --halve-frames ticks a run);
   the functions it names are switched off and the map is run again, until it is equal.
2. The client scenarios (port/swap/swap.py, scripts/coverage/run.py): the bf-swap build with the same set and the
   switches of step 1, each scenario once, its counters summed (swap.py report). A scenario has no frame hash: its
   result is whether the run script ended well and no generated body of a function that is on ran.
3. data/swap.tsv (address, swapped, routes it ran on, result, date) and docs/swap-status.md.

The game starts only through the copy's tools/run_game.ps1 and tools/run_dedicated_test.ps1, which take the game
slot of the PC (docs/game-tests.md). Exit code 0: every route equal and every scenario ended well, with the
switched off functions listed. 1: a route or a scenario could not be shown (the reason is in the status page).
75: helpers of another run hold the game slot; nothing was started.
"""
import argparse
import datetime
import json
import re
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
sys.path.insert(0, str(ROOT / 'scripts' / 'verify' / 'level3'))
import bflib  # noqa: E402
from compare import read_route  # noqa: E402  (scripts/verify/level3/compare.py)

PY = [sys.executable, '-I']
MAPS = ['wake', 'guadalcanal', 'iwo', 'coral']
SCENARIOS = ['launcher_menus', 'wake_infantry', 'guadalcanal_infantry', 'iwo_infantry', 'coral_infantry']
SLOT_HELD = 75


def log(text):
    print('[routine] %s' % text, flush=True)


def call(args, out=None):
    """Runs a step, its output to the console and to `out`. Returns its exit code and output."""
    log(' '.join(str(a) for a in args))
    done = subprocess.run([str(a) for a in args], cwd=str(ROOT), capture_output=True, text=True, errors='replace')
    text = done.stdout + done.stderr
    print(text[-4000:], flush=True)
    if out:
        Path(out).write_text(text, encoding='utf-8', newline='\n')
    return done.returncode, text


class State:
    """What is done, in work/state.json."""

    def __init__(self, work):
        self.path = Path(work) / 'state.json'
        self.data = json.loads(self.path.read_text(encoding='utf-8')) if self.path.exists() else {}

    def get(self, key, default=None):
        return self.data.get(key, default)

    def set(self, key, value):
        self.data[key] = value
        self.path.write_text(json.dumps(self.data, indent=1, sort_keys=True), encoding='utf-8', newline='\n')


def addresses(path):
    return re.findall(r'^\s*(0x[0-9A-Fa-f]{8})', Path(path).read_text(encoding='utf-8'), flags=re.M)


def write_list(path, functions):
    Path(path).write_text(''.join(a + '\n' for a in functions), encoding='ascii', newline='\n')


def ran(run_folder):
    """Functions that ran ours in a run: the summary.tsv swap.py report writes in its folder."""
    summary = Path(run_folder) / 'summary.tsv'
    if not summary.exists():
        return {}
    calls = {}
    for line in summary.read_text(encoding='utf-8').splitlines()[1:]:
        cols = line.split('\t')
        if len(cols) >= 3 and int(cols[2]):
            calls['0x' + cols[0].upper().replace('0X', '')] = int(cols[2])
    return calls


def play(work, name, map_name, frames, listed):
    """One route of play.py. Returns (exit code, route file)."""
    out = Path(work) / 'routes' / ('%s.route' % name)
    out.parent.mkdir(parents=True, exist_ok=True)
    args = PY + [ROOT / 'scripts' / 'verify' / 'level3' / 'play.py', '--out', out, '--map', map_name,
                 '--frames', str(frames)]
    args += ['--list', listed] if listed else ['--swap', 'off']
    code, _ = call(args)
    run_folder = out.parent / (out.stem + '.run')
    if code == 0 and run_folder.exists():
        call(PY + [HERE / 'swap.py', 'report', run_folder])
    return code, out


def compare(base, other):
    code, text = call(PY + [ROOT / 'scripts' / 'verify' / 'level3' / 'compare.py', base, other])
    return code, ' '.join(text.split())[-300:]


def build_routes(opts, state, work):
    """The bf-route build with every Level 1 pass (it also chooses the set)."""
    if not opts.no_build and not state.get('route_built'):
        code, _ = call(PY + [ROOT / 'port' / 'record' / 'route.py', 'prepare', '--set', 'pass'], work / 'route_prepare.log')
        if code:
            raise SystemExit('route.py prepare failed (%d)' % code)
        code, _ = call(PY + [ROOT / 'port' / 'record' / 'route.py', 'build'], work / 'route_build.log')
        if code:
            raise SystemExit('route.py build failed (%d)' % code)
        state.set('route_built', True)


def routes(opts, state, work, chosen):
    """Step 1. Returns the functions switched off by a difference."""
    off = state.get('off', {})
    results = state.get('routes', {})
    for map_name in opts.maps:
        if results.get(map_name, {}).get('result') in ('equal', 'not shown'):
            continue
        r = results.setdefault(map_name, {})
        for attempt in range(1, 6):
            on = [a for a in chosen if a not in off]
            listed = work / ('on_%s_%d.list' % (map_name, attempt))
            write_list(listed, on)
            runs = {}
            for tag, lst in (('base', None), ('again', None), ('on', listed)):
                code, out = play(work, '%s_%s_%d' % (map_name, tag, attempt), map_name, opts.frames, lst)
                if code == SLOT_HELD:
                    raise SystemExit(SLOT_HELD)
                runs[tag] = (code, out)
            if runs['base'][0] or runs['again'][0] or runs['on'][0]:
                r.update(result='not shown', why='a run showed nothing (play.py exit codes %s)' %
                         [runs[t][0] for t in ('base', 'again', 'on')])
                break
            code, why = compare(runs['base'][1], runs['again'][1])
            if code:
                r.update(result='not shown', why='not repeatable with nothing on: ' + why)
                break
            code, why = compare(runs['base'][1], runs['on'][1])
            route = read_route(runs['on'][1])
            r.update(frames=opts.frames, on=len(on), calls=route.ours_calls, attempt=attempt,
                     ran=ran(runs['on'][1].parent / (runs['on'][1].stem + '.run')))
            if code == 0:
                r.update(result='equal', why='')
                break
            if code == 2:
                r.update(result='not shown', why=why)
                break
            # Different: halve on shorter runs, switch the named functions off, run the map again.
            r.setdefault('differences', []).append(why)
            guilty = halve(work, map_name, attempt, listed, opts.halve_frames)
            if not guilty:
                r.update(result='not shown', why='the halving named no function: ' + why)
                break
            for a in guilty:
                off[a] = 'route %s differs (%s)' % (map_name, why)
            state.set('off', off)
        else:
            r.update(result='not shown', why='still different after 5 rounds of halving')
        results[map_name] = r
        state.set('routes', results)
    return off


def halve(work, map_name, attempt, listed, frames):
    folder = work / ('halve_%s_%d' % (map_name, attempt))
    runner = PY + [ROOT / 'scripts' / 'verify' / 'level3' / 'play.py', '--list', '{list}', '--out', '{out}',
                   '--map', map_name, '--frames', str(frames)]
    code, text = call(PY + [ROOT / 'scripts' / 'verify' / 'level3' / 'halve.py', '--list', listed, '--work', folder,
                            '--'] + runner, folder.with_suffix('.log'))
    if code != 1:
        return []
    after = text.split('different with these on', 1)[-1]
    return [a for a in re.findall(r'^(0x[0-9A-Fa-f]{8})\s*$', after, flags=re.M)]


def crash_of(folder):
    """The exit code of a game process that ended by itself with a fault, from the run's run.json, or None."""
    meta = Path(folder) / 'run.json'
    if not meta.exists():
        return None
    tail = json.loads(meta.read_text(encoding='utf-8')).get('tail', '')
    for code in re.findall(r'exited by itself, code (-?\d+)', tail):
        if code not in ('0', '1', '3', '4', '5'):
            return code
    return None


def run_scenario(work, name, listed, seconds, tag):
    """One run of swap.py. Returns (exit code of swap.py, its run folder, its output)."""
    args = PY + [HERE / 'swap.py', 'run', '--scenario', name, '--tag', tag]
    args += ['--list', listed] if listed else ['--off']
    if seconds:
        args += ['--seconds', str(seconds)]
    code, text = call(args, work / ('scenario_%s_%s.log' % (name, tag)))
    folder = re.findall(r'folder (\S+)', text)
    return code, (Path(folder[-1]) if folder else None), text


def halve_crash(work, name, functions, seconds):
    """The functions with which a scenario's game crashes (delta debugging), [] when it does not crash with all
    of them, None when nothing is shown (it crashes with nothing on too)."""
    from halve import smallest  # scripts/verify/level3/halve.py
    folder = work / ('crash_%s' % name)
    folder.mkdir(parents=True, exist_ok=True)
    count = [0]

    def crashes(subset):
        count[0] += 1
        listed = folder / ('run%03d.list' % count[0])
        write_list(listed, subset)
        code, run, text = run_scenario(folder, name, listed if subset else None, seconds, 'h%03d' % count[0])
        if code == SLOT_HELD or 'code 75' in text:
            raise SystemExit(SLOT_HELD)
        return run is not None and crash_of(run) is not None

    if crashes([]):
        return None
    if not crashes(functions):
        return []
    guilty = smallest(functions, crashes)
    log('%s crashes with %s (%d runs)' % (name, ' '.join(guilty), count[0]))
    return guilty


def scenarios(opts, state, work, chosen, off):
    """Step 2."""
    results = state.get('scenarios', {})
    if not opts.no_build and not state.get('swap_built'):
        code, _ = call(PY + [HERE / 'swap.py', 'prepare', '--set', 'pass'], work / 'swap_prepare.log')
        if code:
            raise SystemExit('swap.py prepare failed (%d)' % code)
        code, _ = call(PY + [HERE / 'swap.py', 'build'], work / 'swap_build.log')
        if code:
            raise SystemExit('swap.py build failed (%d)' % code)
        state.set('swap_built', True)
    listed = work / 'scenarios.list'
    write_list(listed, [a for a in chosen if a not in off] + ['-' + a for a in sorted(off)])
    for name in opts.scenarios:
        if name in results:
            continue
        code, folder, text = run_scenario(work, name, listed, opts.seconds, 'routine')
        if code == SLOT_HELD or 'code 75' in text:
            raise SystemExit(SLOT_HELD)
        meta = json.loads((folder / 'run.json').read_text(encoding='utf-8')) if folder and (folder / 'run.json').exists() else {}
        bad = sum(int(n) for n in re.findall(r'generated bodies run while ours is on: (\d+)', text))
        left = [int(n) for n in re.findall(r'with no source: (\d+)', text)]
        generated = [int(n) for n in re.findall(r'generated functions run: (\d+)', text)]
        crash = crash_of(folder) if folder else None
        ok = meta.get('returncode') == 0 and bad == 0 and bool(left) and crash is None
        results[name] = {'result': 'ended well' if ok else ('crashed (%s)' % crash if crash else 'not shown'),
                         'returncode': meta.get('returncode'), 'crash': crash,
                         'generated_while_ours_on': bad, 'generated_run': generated, 'no_source': left,
                         'folder': str(folder) if folder else '', 'ran': ran(folder) if folder else {}}
        state.set('scenarios', results)
    return results


def crashes_step(opts, state, work, chosen):
    """While a scenario crashes: halve the first one that does, switch the named functions off, and run every
    scenario that crashed again (at most 5 rounds)."""
    off = state.get('off', {})
    results = state.get('scenarios', {})
    for _ in range(5):
        crashed = [n for n, r in results.items() if r.get('crash')]
        if not crashed:
            break
        name = crashed[0]
        r = results[name]
        guilty = halve_crash(work, name, [a for a in chosen if a not in off], opts.halve_seconds)
        if guilty is None:
            r.update(result='crashed with nothing on too (%s)' % r['crash'], crash=None)
        elif not guilty:
            r.update(result='crashed once, not again with every function on', crash=None)
        else:
            for a in guilty:
                off[a] = 'scenario %s crashes (%s)' % (name, r['crash'])
            state.set('off', off)
            for n in crashed:
                del results[n]
        state.set('scenarios', results)
        results = scenarios(opts, state, work, chosen, off)
    return off


def write(work, state, chosen):
    """Step 3: data/swap.tsv and docs/swap-status.md."""
    today = datetime.date.today().isoformat()
    off = state.get('off', {})
    routes_ = state.get('routes', {})
    scen = state.get('scenarios', {})
    rows = ['address\tswapped\tran_on\tresult\tdate']
    for a in chosen:
        where = [m for m, r in routes_.items() if a in r.get('ran', {})] + \
                [s for s, r in scen.items() if a in r.get('ran', {})]
        if a in off:
            result = 'off: ' + off[a]
        elif not where:
            result = 'not run on a route'
        elif any(routes_[m].get('result') != 'equal' for m in where if m in routes_) or \
                any(scen[s].get('result') != 'ended well' for s in where if s in scen):
            result = 'not shown on every route'
        else:
            result = 'equal'
        rows.append('%s\t%s\t%s\t%s\t%s' % (a, 'no' if a in off else 'yes', ','.join(where) or '-', result, today))
    (ROOT / 'data' / 'swap.tsv').write_text('\n'.join(rows) + '\n', encoding='utf-8', newline='\n')

    lines = ['# Swap status', '',
             'Written by `port/swap/routine.py write` (task T-0016) from the work folder `%s`, %s. Every function '
             'of the set passes Level 1. `data/swap.tsv` has one row for each.' % (Path(work).name, today), '',
             '## The fixed routes (dedicated server, 16 bots, no player)', '',
             '| Map | Frames | On | Ran ours | Calls of ours | Result | Why |', '|---|---:|---:|---:|---:|---|---|']
    for m in MAPS:
        r = routes_.get(m)
        if r:
            lines.append('| %s | %s | %s | %d | %s | %s | %s |' % (m, r.get('frames', ''), r.get('on', ''),
                         len(r.get('ran', {})), r.get('calls', ''), r.get('result', ''), r.get('why', '')))
    lines += ['', '## The client scenarios (Reborn\'s own test scripts, one client)', '',
              '| Scenario | Result | Run script code | Ran ours | Generated while ours on | Generated functions run | '
              'With no source (work left) |', '|---|---|---:|---:|---:|---|---|']
    for s, r in scen.items():
        lines.append('| %s | %s | %s | %d | %s | %s | %s |' % (
            s, r['result'], r.get('returncode'), len(r.get('ran', {})), r.get('generated_while_ours_on'),
            ' and '.join(str(n) for n in r.get('generated_run', [])),
            ' and '.join(str(n) for n in r.get('no_source', []))))
    lines += ['', 'The two numbers of a scenario are its two processes (client and server), in the order of their '
              'counter files.', '', '## Switched off', '']
    if off:
        lines += ['| Function | Why |', '|---|---|'] + ['| %s | %s |' % (a, why) for a, why in sorted(off.items())]
    else:
        lines.append('None.')
    lines += ['', '## Counts', '',
              '- In the set: %d. Switched off: %d. Ran on at least one route or scenario: %d.' % (
                  len(chosen), len(off), sum(1 for row in rows[1:] if row.split('\t')[2] != '-')), '']
    (ROOT / 'docs' / 'swap-status.md').write_text('\n'.join(lines), encoding='utf-8', newline='\n')
    log('wrote data/swap.tsv and docs/swap-status.md')


def chosen_set(state):
    """The functions of the pass set, from swap.py prepare (build/swap/swapped.txt)."""
    if state.get('chosen'):
        return state.get('chosen')
    path = ROOT / 'build' / 'route' / 'swap' / 'swapped.txt'
    if not path.exists():
        path = ROOT / 'build' / 'swap' / 'swapped.txt'
    chosen = addresses(path) if path.exists() else []
    if chosen:
        state.set('chosen', chosen)
    return chosen


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='step', required=True)
    p = sub.add_parser('run')
    p.add_argument('--frames', type=int, default=7200)
    p.add_argument('--halve-frames', type=int, default=1800)
    p.add_argument('--maps', nargs='+', default=MAPS, choices=MAPS)
    p.add_argument('--scenarios', nargs='+', default=SCENARIOS)
    p.add_argument('--seconds', type=int, default=0, help='real time of a scenario (its own by default)')
    p.add_argument('--halve-seconds', type=int, default=150, help='real time of a scenario run while halving a crash')
    p.add_argument('--no-build', action='store_true', help='use the builds as they are')
    p.add_argument('--work')
    w = sub.add_parser('write')
    w.add_argument('--work', required=True)
    opts = ap.parse_args(argv)
    work = Path(opts.work) if opts.work else ROOT / 'build' / 'swap' / 'routine' / datetime.date.today().isoformat()
    work = work.resolve()
    work.mkdir(parents=True, exist_ok=True)
    state = State(work)
    if opts.step == 'write':
        write(work, state, chosen_set(state))
        return 0
    try:
        build_routes(opts, state, work)
        chosen = chosen_set(state)
        if not chosen:
            raise SystemExit('no function was chosen (route.py prepare --set pass)')
        log('%d functions in the set' % len(chosen))
        off = routes(opts, state, work, chosen)
        scenarios(opts, state, work, chosen, off)
        crashes_step(opts, state, work, chosen)
    except SystemExit as stop:
        write(work, state, chosen_set(state))
        if stop.code == SLOT_HELD:
            log('helpers of another run hold the game slot: stopped, nothing started (docs/game-tests.md)')
            return SLOT_HELD
        raise
    write(work, state, chosen)
    good = all(r.get('result') == 'equal' for r in state.get('routes', {}).values()) and \
        all(r.get('result') == 'ended well' for r in state.get('scenarios', {}).values()) and \
        not any(r.get('crash') for r in state.get('scenarios', {}).values())
    return 0 if good else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
