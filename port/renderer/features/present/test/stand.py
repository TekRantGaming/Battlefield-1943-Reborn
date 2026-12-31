"""The search for the stop for good (docs/r2d/platform.md) without the game: builds stand.cpp and runs some at once.

  python -I port/renderer/features/present/test/stand.py [--at-once 2] [--seconds 60] [--rounds 1] [--cores 5555]
         [--jobs 2] [--out folder] [--build-only] [--each="options of one program"]... [-- options of stand.cpp for all]

Each program gets a seed of its own and keeps to the processors of --cores. With --each, once for every program, they
differ from each other. Nothing runs while somebody plays on this PC or a test measures alone, or while memory is short:
then the programs are ended, and the round begins again, with other seeds. The words of every round lie in --out, with a
whole dump of a program that stood, and the sum of all frames, waits and binds. The first stop ends it, with code 9,
and a fault of a program with code 3."""
import argparse
import ctypes
import os
import re
import shlex
import shutil
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import run  # noqa: E402


def build(out, jobs):
    from concurrent.futures import ThreadPoolExecutor
    for name in ('vert', 'frag'):
        source, made = run.HERE / f'stand.{name}', out / f'stand_{name}.inc'
        if not made.exists() or made.stat().st_mtime < source.stat().st_mtime:
            done = subprocess.run([str(run.glslang_validator())] + run.GLSLANG_FLAGS + ['--vn', f'kStand{name.title()}', '-o', str(made),
                                  str(source)], capture_output=True, text=True)
            if done.returncode:
                sys.exit(done.stdout + done.stderr)
            (out / 'stand.o').unlink(missing_ok=True)
    port = run.ROOT / 'port' / 'renderer'
    sources = [port / 'backend' / n for n in run.BACKEND]
    sources += [run.PRESENT / 'src' / n for n in ('rules.cpp', 'presenter.cpp')] + [run.HERE / 'stand.cpp']
    args = ['-std=c++20', '-O2', '-g', '-Wall', '-Wextra', '-Werror', '-Wno-missing-field-initializers',
            '-I' + str(out), '-isystem', str(run.ROOT / 'port' / 'third_party' / 'Vulkan-Headers' / 'include')]
    headers = [p for f in ('backend', 'features/present/src') for p in (port / f).glob('*.[hi]*')]
    newest = max(p.stat().st_mtime for p in headers)
    objects = [out / (s.stem + '.o') for s in sources]
    todo = [(s, o) for s, o in zip(sources, objects)
            if not o.exists() or o.stat().st_mtime < max(newest, s.stat().st_mtime)]
    cxx = run.clang()
    with ThreadPoolExecutor(jobs) as pool:
        list(pool.map(lambda p: run.compile_one(cxx, p[0], p[1], args), todo))
    exe = out / 'bf_stand_test.exe'
    if todo or not exe.exists():
        done = subprocess.run([cxx, '-g', '-o', str(exe)] + [str(o) for o in objects] + ['-luser32'],
                              capture_output=True, text=True)
        if done.returncode:
            sys.exit(done.stdout + done.stderr)
    return exe


def promised():
    """GB that Windows can still promise to programs."""
    if os.name != 'nt':
        return 1e9

    class Status(ctypes.Structure):
        _fields_ = [('length', ctypes.c_uint32), ('load', ctypes.c_uint32)] + [
            (n, ctypes.c_uint64) for n in ('all', 'free', 'pages', 'pages_free', 'virtual', 'virtual_free', 'more')]

    status = Status(length=ctypes.sizeof(Status))
    ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(status))
    return status.pages_free / 2 ** 30


def one_round(exe, out, turn, a, more):
    """The codes of one round's programs, or None when it was given up for somebody who plays, or for want of memory."""
    run.quiet.wait()
    while promised() < a.memory:
        time.sleep(5)
    programs = []
    each = a.each or [''] * a.at_once
    if sum('--hidden' not in shlex.split(e) + more for e in each) > 2:
        sys.exit('two visible windows at a time, somebody may sit at this PC')
    for i, own in enumerate(each):
        name = '%s-%d-%d' % (a.name, turn, i)
        log = open(out / (name + '.txt'), 'w')
        words = [str(exe), '--seconds', '%g' % a.seconds, '--seed', str(a.seed + turn * len(each) + i),
                 '--cores', a.cores, '--at', '0,%d' % (380 * i), '--dump', str(out / (name + '.dmp'))] + more + shlex.split(own)
        store = out / 'store' / ('%s-%d' % (a.name, i))  # an empty one, so that no player's shaders are pushed out
        shutil.rmtree(store, ignore_errors=True)
        store.mkdir(parents=True)
        env = dict(os.environ, __GL_SHADER_DISK_CACHE_PATH=str(store))
        programs.append((name, subprocess.Popen(words, stdout=log, stderr=subprocess.STDOUT, env=env), log))
    end = time.time() + a.seconds + 90
    given_up = stood = late = False
    while any(p.poll() is None for _, p, _ in programs):
        time.sleep(1)
        given_up = run.quiet.plays() or run.quiet.measured_alone() or promised() < a.memory / 2
        stood = any(p.poll() == 9 for _, p, _ in programs)  # one is enough: the others would only cover its traces
        late = time.time() > end
        if given_up or stood or late:
            # Nobody ends a program while the card stands with its submits (docs/r2d/platform.md). It ends itself.
            patience = time.time() + 60
            while time.time() < patience and any(p.poll() is None and stands(out / (n + '.txt')) for n, p, _ in programs):
                time.sleep(1)
            for _, p, _ in programs:
                p.kill()  # our own children alone
            break
    codes = []
    for name, p, log in programs:
        codes.append(p.wait())
        log.close()
        ended = codes[-1] in (0, 3, 9)
        text = (out / (name + '.txt')).read_text(errors='replace')
        if late and not ended:
            print('%s DID NOT END by itself' % name, flush=True)
            codes[-1] = 9
        given_up = given_up or not (ended or stood or late)  # ended from outside: the guard of the PC's memory
        words = r'NO STOP|STOOD|IT WENT ON|THE FRAMES STAND|stand:' + ('' if ended else r'|.*frames, ')
        last = ([line for line in text.splitlines() if re.match(words, line)] or ['no last line'])[-1]
        count(text, out / (a.name + '.sum'))
        times = len(re.findall(r'^THE FRAMES STAND', text, re.M))
        print('%s: code %d, stood for 2 s %d times; %s' % (name, codes[-1], times, last), flush=True)
    return None if given_up and 9 not in codes else codes


def stands(log):
    text = log.read_text(errors='replace')
    return text.count('THE FRAMES STAND') > text.count('IT WENT ON')


def count(text, book):
    """Adds a program's frames, waits and binds to the sum of all rounds, a round that was given up too."""
    add = []
    for pattern in (r'(\d+) frames, [\d.]+ a second', r'(\d+) (?:submits waited for their|images told by us)',
                    r'(\d+) binds', r'the card stood at (\d+)'):
        found = re.findall(pattern, text, re.I)
        add.append(int(found[-1]) if found else 0)
    old = [int(v) for v in book.read_text().split()] if book.exists() else [0] * len(add)
    book.write_text(' '.join(str(x + y) for x, y in zip(old, add)))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--at-once', type=int, default=2)
    ap.add_argument('--seconds', type=float, default=60)
    ap.add_argument('--each', action='append')
    ap.add_argument('--rounds', type=int, default=1)
    ap.add_argument('--seed', type=int, default=1)
    ap.add_argument('--cores', default='5555')
    ap.add_argument('--memory', type=float, default=8, help='GB that Windows must have left; given up under half of it')
    ap.add_argument('--jobs', type=int, default=2)
    ap.add_argument('--name', default='stand')
    ap.add_argument('--out', default=str(run.ROOT / 'build' / 'stand'))
    ap.add_argument('--build-only', action='store_true')
    words = sys.argv[1:]
    more = words[words.index('--') + 1:] if '--' in words else []
    a = ap.parse_args(words[:words.index('--')] if '--' in words else words)
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    exe = build(out, a.jobs)
    print(exe, flush=True)
    if a.build_only:
        return 0
    turn, stood = 0, False
    while turn < a.rounds:
        codes = one_round(exe, out, turn, a, more)
        if codes is None:
            print('round %d begins again: somebody plays, a test measures alone, or memory is short' % turn, flush=True)
            a.seed += 1000
            continue
        turn += 1
        if 9 in codes:
            stood = True
            break
        if 3 in codes:
            print('FAILED: a program ended with a fault of its own, nothing more is run', flush=True)
            return 3
    book = out / (a.name + '.sum')
    if book.exists():
        sums = tuple(book.read_text().split())
        print('all rounds of this name so far: %s frames, %s waited for their image, %s binds; the card stood at %s of the waits' % sums,
              flush=True)
    return 9 if stood else 0


if __name__ == '__main__':
    os.environ.setdefault('PYTHONIOENCODING', 'utf-8')
    sys.exit(main())
