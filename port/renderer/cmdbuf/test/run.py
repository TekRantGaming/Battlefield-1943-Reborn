"""The test of the command lists (task T-0044).

It builds test_command_lists.cpp with ../src/command_lists.cpp and the native device's draw_state.cpp (T-0040) into
the ignored build folder of this tree and runs it for each seed. The test checks our lists against a model of the
original's packets on the GPU (the comment at the top of the test says how).

Usage: python -I port/renderer/cmdbuf/test/run.py [--seed N ...] [--rounds N]
"""
import argparse
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
RENDERER = HERE.parents[1]


def clang():
    for name in ('clang++', 'clang++.exe'):
        found = shutil.which(name)
        if found:
            return found
    sys.exit('run.py: clang++ not found')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--seed', type=int, nargs='*', default=[1, 2, 3])
    ap.add_argument('--rounds', type=int, default=2000)
    args = ap.parse_args()
    out = ROOT / 'build' / 'cmdbuf_test'
    out.mkdir(parents=True, exist_ok=True)
    exe = out / ('test_command_lists.exe' if sys.platform == 'win32' else 'test_command_lists')
    sources = [HERE / 'test_command_lists.cpp', RENDERER / 'cmdbuf' / 'src' / 'command_lists.cpp',
               RENDERER / 'device' / 'src' / 'draw_state.cpp']
    cmd = [clang(), '-std=c++20', '-O2', '-Wall', '-Werror', '-o', str(exe)] + [str(s) for s in sources]
    if sys.platform != 'win32':
        cmd.append('-pthread')
    built = subprocess.run(cmd)
    if built.returncode:
        print('run.py: the build failed')
        return 1
    bad = 0
    for seed in args.seed:
        bad |= subprocess.run([str(exe), str(seed), str(args.rounds)]).returncode
    print('run.py: all passed' if not bad else 'run.py: FAILED')
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
