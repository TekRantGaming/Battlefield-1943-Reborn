"""Builds and runs the test of the fences, the refresh of the screen, the gamma table and when a frame begins. No game is
needed.

Usage: python -I port/renderer/sync/test/unit.py
"""
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
sys.path.insert(0, str(ROOT / 'scripts'))
sys.path.insert(0, str(ROOT / 'scripts' / 'verify'))
import bfverify  # noqa: E402


def main():
    out = ROOT / 'build' / 'sync'
    out.mkdir(parents=True, exist_ok=True)
    program = out / 'unit.exe'
    names = ('fences.cpp', 'refresh.cpp', 'gamma.cpp', 'late_begin.cpp', 'moment_wait.cpp', 'screen_clock.cpp')
    reborn = ROOT / 'port' / 'reborn'
    sources = [HERE.parent / 'src' / name for name in names] + [reborn / 'src' / 'frame_beat.cpp', HERE / 'unit.cpp']
    command = [bfverify.default_cxx(), '-std=c++23', '-O1', '-Wall', '-Wextra', '-I', str(ROOT / 'port'), '-I', str(reborn / 'include'),
               '-o', str(program)]
    build = subprocess.run(command + [str(s) for s in sources], capture_output=True, text=True, errors='replace')
    if build.returncode:
        print('\n'.join(build.stderr.splitlines()[:60]))
        return 2
    return subprocess.run([str(program)]).returncode


if __name__ == '__main__':
    sys.exit(main())
