"""The differential test of the native resources (task T-0042).

It builds test_resources.cpp with our code of ../src, and sdk_reference.cpp with the SDK's texture_util from
local/reborn-048 of the main checkout (never committed; the SDK of Reborn 0.4.8, whose files the draw tests use too),
into the ignored build folder, and runs it.

Usage: python -I port/renderer/resources/test/run.py [--rounds N] [--seed N ...]
"""
import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
sys.path.insert(0, str(ROOT / 'scripts'))
import bflib  # noqa: E402

OURS = ['formats.cpp', 'fetch.cpp', 'layout.cpp', 'load.cpp', 'ranges.cpp']
SDK_FILES = ['src/graphics/pipeline/texture/util.cpp', 'src/graphics/pipeline/texture/info_formats.cpp']


def clang():
    for name in ('clang++', 'clang++.exe'):
        found = shutil.which(name)
        if found:
            return found
    sys.exit('run.py: clang++ not found')


def compile_one(cxx, source, obj, flags):
    if obj.exists() and obj.stat().st_mtime > source.stat().st_mtime and not flags.get('force'):
        return
    cmd = [cxx, '-c', str(source), '-o', str(obj)] + flags['args']
    result = subprocess.run(cmd, capture_output=True, text=True)
    if result.returncode:
        sys.stderr.write(result.stdout + result.stderr)
        sys.exit('run.py: compile failed: %s' % source.name)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--rounds', type=int, default=20000)
    parser.add_argument('--seed', type=int, action='append')
    args = parser.parse_args()

    local = Path(bflib.main_root()) / 'local'
    sdk = next((local / name / 'sdk' / 'src-bf' for name in ('reborn', 'reborn-048')
                if (local / name / 'sdk' / 'src-bf' / SDK_FILES[0]).exists()), local / 'reborn' / 'sdk' / 'src-bf')
    if not (sdk / SDK_FILES[0]).exists():
        sys.exit('run.py: the SDK is not at %s' % sdk)
    out = ROOT / 'build' / 'T-0042' / 'resources_test'
    out.mkdir(parents=True, exist_ok=True)
    cxx = clang()
    ours_flags = {'args': ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter']}
    sdk_flags = {'args': ['-std=c++23', '-O2', '-DNDEBUG', '-w', '-I' + str(sdk / 'include')]}
    objects = []
    for name in OURS:
        obj = out / ('ours_' + name.replace('.cpp', '.o'))
        compile_one(cxx, HERE.parent / 'src' / name, obj, dict(ours_flags, force=True))
        objects.append(obj)
    obj = out / 'test_resources.o'
    compile_one(cxx, HERE / 'test_resources.cpp', obj, dict(ours_flags, force=True))
    objects.append(obj)
    obj = out / 'sdk_reference.o'
    compile_one(cxx, HERE / 'sdk_reference.cpp', obj, dict(sdk_flags, force=True))
    objects.append(obj)
    for rel in SDK_FILES:
        obj = out / ('sdk_' + Path(rel).name.replace('.cpp', '.o'))
        compile_one(cxx, sdk / rel, obj, sdk_flags)
        objects.append(obj)
    exe = out / ('test_resources' + ('.exe' if os.name == 'nt' else ''))
    result = subprocess.run([cxx, '-o', str(exe)] + [str(o) for o in objects], capture_output=True, text=True)
    if result.returncode:
        sys.stderr.write(result.stdout + result.stderr)
        sys.exit('run.py: link failed')

    failed = 0
    for seed in args.seed or [1, 2, 3]:
        result = subprocess.run([str(exe), '--seed', str(seed), '--rounds', str(args.rounds)])
        failed += result.returncode != 0
    sys.exit(1 if failed else 0)


if __name__ == '__main__':
    main()
