"""Builds and runs the test of the matcher of the motion vectors (test_moving.cpp). No card and no game.

Usage: python -I port/renderer/features/temporal/test/run.py
Everything goes to build/temporal_test/. Exit code 0 when every check passed.
"""
import os
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[4]
RENDERER = ROOT / 'port' / 'renderer'


def main():
    clang = shutil.which('clang++')
    if not clang:
        sys.exit('run.py: clang++ not found')
    out = ROOT / 'build' / 'temporal_test'
    out.mkdir(parents=True, exist_ok=True)
    program = out / ('test_moving.exe' if os.name == 'nt' else 'test_moving')
    sources = [HERE / 'test_moving.cpp', HERE.parent / 'moving.cpp', RENDERER / 'features' / 'game' / 'frame.cpp',
               RENDERER / 'features' / 'frame' / 'frame_points.cpp']
    sources += [RENDERER / 'resources' / 'src' / name for name in ('fetch.cpp', 'formats.cpp', 'layout.cpp')]
    command = [clang, '-std=c++20', '-O1', '-Wall', '-Wextra', '-o', program] + sources
    command[5:5] = ['-isystem', ROOT / 'port' / 'third_party' / 'Vulkan-Headers' / 'include']
    if subprocess.run([str(word) for word in command]).returncode:
        sys.exit('run.py: it does not compile')
    sys.exit(subprocess.run([str(program)]).returncode)


if __name__ == '__main__':
    main()
