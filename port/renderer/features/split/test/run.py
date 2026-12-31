"""Builds and runs the test of split screen's way between two programs (two_programs.cpp).

  python -I port/renderer/features/split/test/run.py [--platform windows|linux] [--build-only] [-- words for the program]

Without words it runs every case: both ways of telling that a picture is whole, another size in the middle, and each of the two
programs killed in the middle of its work. On Linux it builds in WSL (clang++-20) and runs there with Mesa's software card, or
takes the program to the ROG Ally by local/r2d/ally.sh. Output: build/split/<platform>/two_programs.
Exit code 0 when every check passed.
"""
import argparse
import os
import re
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[4]
sys.path.append(str(HERE.parents[2] / 'backend' / 'test'))
import quiet  # noqa: E402

BACKEND = ROOT / 'port' / 'renderer' / 'backend'
SOURCES = [HERE / 'two_programs.cpp', HERE.parent / 'pictures.cpp', ROOT / 'port' / 'platform' / 'split' / 'link.cpp'] + [
    BACKEND / n for n in re.findall(r'_bf_backend_dir\}/(\w+\.cpp)"', (BACKEND / 'backend.cmake').read_text(encoding='utf-8'))]
FLAGS = ['-std=c++20', '-O2', '-g', '-Wall', '-Wextra', '-Werror', '-Wno-missing-field-initializers']
CASES = [('as in the game', ['--validation']), ('at the pace of a screen', ['--rate', '60', '--frames', '300']),
         ("the card waits for the other's semaphore", ['--card']), ('other sizes in the middle', ['--resize', '--validation']),
         ('4K in two halves', ['--width', '3840', '--height', '1080', '--rate', '120']),
         ('the second is killed', ['--die', 'second', '--frames', '100000']),
         ('the first is killed', ['--die', 'first', '--frames', '100000'])]


def wsl(path):
    text = str(Path(path).resolve()).replace('\\', '/')
    return '/mnt/%s%s' % (text[0].lower(), text[2:]) if text[1:2] == ':' else text


def compile_all(out, command, name):
    out.mkdir(parents=True, exist_ok=True)
    objects = []
    newest = max(p.stat().st_mtime for f in (HERE, HERE.parent, BACKEND, ROOT / 'port' / 'platform' / 'split') for p in f.iterdir() if p.is_file())
    for source in SOURCES:
        obj = out / (source.stem + '.o')
        objects.append(obj)
        if obj.exists() and obj.stat().st_mtime > newest:
            continue
        quiet.wait()
        if subprocess.run(command(source, obj)).returncode:
            sys.exit('run.py: %s failed' % source.name)
    return out / name, objects


def windows():
    include = ['-I' + str(ROOT / 'port' / 'third_party' / 'Vulkan-Headers' / 'include')]
    program, objects = compile_all(ROOT / 'build' / 'split' / 'windows',
                                   lambda s, o: ['clang++', '-c', str(s), '-o', str(o), '-D_CRT_SECURE_NO_WARNINGS'] + FLAGS + include,
                                   'two_programs.exe')
    if subprocess.run(['clang++', '-o', str(program)] + [str(o) for o in objects] + ['-luser32', '-lgdi32', '-ladvapi32', '-ldbghelp']).returncode:
        sys.exit('run.py: the link failed')
    return [str(program)]


def linux():
    include = '-I' + wsl(ROOT / 'port' / 'third_party' / 'Vulkan-Headers' / 'include')
    to = ['wsl', '-d', 'Ubuntu-24.04', '--exec', 'clang++-20']
    program, objects = compile_all(ROOT / 'build' / 'split' / 'linux',
                                   lambda s, o: to + ['-c', wsl(s), '-o', wsl(o)] + FLAGS + [include], 'two_programs')
    if subprocess.run(to + ['-o', wsl(program)] + [wsl(o) for o in objects] + ['-ldl', '-lpthread', '-lxcb', '-static-libstdc++',
                                                                             '-static-libgcc']).returncode:
        sys.exit('run.py: the link failed')
    return ['wsl', '-d', 'Ubuntu-24.04', '--exec', wsl(program)]


def lives(pid):
    if os.name == 'nt':
        return str(pid) in subprocess.run(['tasklist', '/FI', 'PID eq %d' % pid, '/NH'], capture_output=True, text=True).stdout
    return os.path.exists('/proc/%d' % pid)


def main():
    argv = sys.argv[1:]
    words = argv[argv.index('--') + 1:] if '--' in argv else None
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--platform', choices=['windows', 'linux'], default='windows')
    ap.add_argument('--build-only', action='store_true')
    a = ap.parse_args(argv[:argv.index('--')] if '--' in argv else argv)
    command = windows() if a.platform == 'windows' else linux()
    if a.build_only:
        return 0
    if words is not None:
        return subprocess.run(command + words).returncode
    failed = 0
    for name, case in CASES:
        print('== ' + name, flush=True)
        p = subprocess.run(command + case, capture_output=True, text=True, errors='replace')
        print(p.stdout.strip() + p.stderr[-2000:], flush=True)
        good = p.returncode == 0
        if case[:2] == ['--die', 'first']:
            found = re.search(r'the second is (\d+)', p.stdout)
            time.sleep(1)
            if a.platform == 'windows':
                good = bool(found) and not lives(int(found[1]))
            else:
                good = bool(found) and subprocess.run(['wsl', '-d', 'Ubuntu-24.04', '--exec', 'test', '-e', '/proc/' + found[1]]).returncode != 0
            print('%s  the second is gone a second later' % ('ok    ' if good else 'FAILED'))
        failed += not good
    print('%d cases, %d failed' % (len(CASES), failed))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
