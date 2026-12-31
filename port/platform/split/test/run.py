"""Builds and runs the test of the second player's controller between two programs (two_pads.cpp), with our build of SDL 3, and of both
players' share of the card (even_test.cpp), and of the parts of the window for two to four players (parts_test.cpp).

  python -I port/platform/split/test/run.py [--sdl <SDL3.dll or libSDL3.so.0>]

Every controller is made up inside the program. Exit code 0 when every check passed.
"""
import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
WINDOWS = os.name == 'nt'
OUT = ROOT / 'build' / 'split' / ('windows' if WINDOWS else 'linux') / 'pads'


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--sdl', default='')
    a = ap.parse_args()
    name = 'SDL3.dll' if WINDOWS else 'libSDL3.so.0'
    sdl = Path(a.sdl) if a.sdl else ROOT / 'build' / 'reborn' / ('windows' if WINDOWS else 'linux') / 'libraries' / 'sdl3' / name
    if not sdl.exists():
        sys.exit('run.py: %s is not there: build the program first, or name another with --sdl' % sdl)
    OUT.mkdir(parents=True, exist_ok=True)
    shutil.copy2(sdl, OUT / name)
    program = OUT / ('two_pads' + ('.exe' if WINDOWS else ''))
    command = ['clang++' if WINDOWS or shutil.which('clang++') else 'clang++-20', '-std=c++20', '-O2', '-g', '-Wall', '-Wextra', '-Werror',
               '-Wno-missing-field-initializers', '-I' + str(ROOT / 'port' / 'third_party' / 'sdl3' / 'include'), '-o', str(program),
               str(HERE / 'two_pads.cpp'), str(HERE.parent / 'pads.cpp'), str(HERE.parent / 'link.cpp'), str(OUT / name)]
    command += ['-D_CRT_SECURE_NO_WARNINGS'] if WINDOWS else ['-lpthread', '-Wl,-rpath,$ORIGIN']
    if subprocess.run(command).returncode:
        sys.exit('run.py: it does not build')
    even = OUT / ('even_test' + ('.exe' if WINDOWS else ''))
    if subprocess.run(command[:7] + ['-o', str(even), str(HERE / 'even_test.cpp')]).returncode:
        sys.exit('run.py: even_test does not build')
    share = subprocess.run([str(even)], timeout=60).returncode
    parts = OUT / ('parts_test' + ('.exe' if WINDOWS else ''))
    if subprocess.run(command[:7] + ['-o', str(parts), str(HERE / 'parts_test.cpp'), str(HERE.parent / 'screen.cpp'), str(HERE.parent / 'link.cpp'),
                                     str(HERE.parent / 'pads.cpp'), str(OUT / name)] + command[command.index(str(OUT / name)) + 1:]).returncode:
        sys.exit('run.py: parts_test does not build')
    share = subprocess.run([str(parts)], timeout=60).returncode or share
    return subprocess.run([str(program)], timeout=300).returncode or share


if __name__ == '__main__':
    sys.exit(main())
