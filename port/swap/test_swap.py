"""Test when a swap or record run waits for every game of the PC (task T-0201). No game is run.

    python -I port/swap/test_swap.py

swap.run is called with made up copies in a folder under build/ of this tree. The PowerShell call, the look for
bf1943.exe (other_games of scripts/coverage/run.py), the sleep and the counter report are replaced, so nothing is
started and nothing waits. Checked:

- a copy with the game slot (tools/game_slot.ps1): the default run never calls other_games, so the copy's script
  waits for its seat alone. So does a run whose options have no switch at all (port/record/record.py run).
- the same copy with --wait-all-games: other_games is called before the script starts, and while it counts games
  the run sleeps 60 s a time, at most 120 times, then starts the script, as before
- a copy without the game slot: the run waits for every game even without the switch, as before
- main() passes the switch to run, and leaves it off by default
Exit code 0 when every check passes.
"""
import shutil
import sys
import types
import uuid
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
sys.path.insert(0, str(HERE))
import swap  # noqa: E402
import run as coverage  # noqa: E402  scripts/coverage/run.py, put on the path by swap

failures = []
checks = 0


def check(ok, what):
    global checks
    checks += 1
    if not ok:
        failures.append(what)
        print('FAIL ' + what)


class Result:
    returncode = 0
    stdout = ''
    stderr = ''


class Fakes:
    """Stands in for the PC: how many games other_games sees on each call, and what was done in which order."""

    def __init__(self, games):
        self.games = list(games)
        self.events = []

    def other_games(self):
        n = self.games.pop(0) if self.games else 0
        self.events.append(('other_games', n))
        return n

    def sleep(self, seconds):
        self.events.append(('sleep', seconds))

    def run(self, cmd, **kwargs):
        self.events.append(('script', cmd[-1]))
        return Result()

    def count(self, kind):
        return sum(1 for e in self.events if e[0] == kind)

    def script_last(self):
        return bool(self.events) and self.events[-1][0] == 'script' and self.count('script') == 1


def make_copy(base, name, slot):
    copy = base / name
    (copy / 'tools').mkdir(parents=True, exist_ok=True)
    if slot:
        (copy / 'tools' / 'game_slot.ps1').write_text('# made up\n', encoding='utf-8')
    return copy


def run_with(copy, out, fakes, **options):
    out = out / uuid.uuid4().hex[:8]  # a folder of its own: two runs in one second have the same stamp
    swap.reborn_dir = lambda: copy
    swap.out_dir = lambda: out
    swap.report_folder = lambda folder, stays=None: None
    coverage.other_games = fakes.other_games
    swap.time.sleep = fakes.sleep
    swap.subprocess.run = fakes.run
    values = {'scenario': 'wake_infantry', 'seconds': 0, 'list': None, 'off': False, 'tag': 'test',
              'platform': 'windows'}
    values.update(options)
    swap.run(types.SimpleNamespace(**values))


def main():
    base = ROOT / 'build' / ('test_swap_%s' % uuid.uuid4().hex[:8])
    saved = (swap.reborn_dir, swap.out_dir, swap.report_folder, coverage.other_games, swap.time.sleep,
             swap.subprocess.run, swap.run)
    try:
        with_slot = make_copy(base, 'with_slot', True)
        without_slot = make_copy(base, 'without_slot', False)
        out = base / 'out'

        fakes = Fakes([3, 3])
        run_with(with_slot, out, fakes, wait_all_games=False)
        check(fakes.count('other_games') == 0, 'a copy with the slot: no look for other games by default')
        check(fakes.count('sleep') == 0, 'a copy with the slot: no sleep by default')
        check(fakes.script_last(), 'a copy with the slot: the script starts at once')

        fakes = Fakes([3, 3])
        run_with(with_slot, out, fakes)
        check(fakes.count('other_games') == 0, 'options without the switch (record.py run): no look for other games')
        check(fakes.script_last(), 'options without the switch: the script starts at once')

        fakes = Fakes([2, 1, 0])
        run_with(with_slot, out, fakes, wait_all_games=True)
        check(fakes.count('other_games') == 3, 'the switch: other_games until it counts none')
        check(fakes.count('sleep') == 2 and all(e[1] == 60 for e in fakes.events if e[0] == 'sleep'),
              'the switch: 60 s between the looks')
        check(fakes.script_last(), 'the switch: the script starts after the wait')

        fakes = Fakes([1] * 200)
        run_with(with_slot, out, fakes, wait_all_games=True)
        check(fakes.count('other_games') == 120 and fakes.count('sleep') == 120,
              'the switch: at most 120 looks and sleeps, as before')
        check(fakes.script_last(), 'the switch: the script starts after the longest wait, as before')

        fakes = Fakes([1, 0])
        run_with(without_slot, out, fakes, wait_all_games=False)
        check(fakes.count('other_games') == 2 and fakes.count('sleep') == 1,
              'a copy without the slot: waits for every game without the switch')
        check(fakes.script_last(), 'a copy without the slot: the script starts after the wait')

        seen = []
        swap.run = lambda opts: seen.append(opts)
        for argv, want in ((['swap.py', 'run'], False), (['swap.py', 'run', '--wait-all-games'], True)):
            old_argv = sys.argv
            sys.argv = argv
            try:
                swap.main()
            finally:
                sys.argv = old_argv
            check(seen and getattr(seen[-1], 'wait_all_games', None) is want,
                  'main passes wait_all_games=%s for %s' % (want, ' '.join(argv[1:])))
    finally:
        (swap.reborn_dir, swap.out_dir, swap.report_folder, coverage.other_games, swap.time.sleep,
         swap.subprocess.run, swap.run) = saved
        shutil.rmtree(base, ignore_errors=True)
    print('%d checks, %d failed' % (checks, len(failures)))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
