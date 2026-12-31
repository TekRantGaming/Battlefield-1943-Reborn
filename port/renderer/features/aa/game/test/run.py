"""Builds and runs the test of the hooks a feature draws with (task T-0221, test_hooks.cpp), on the GPU.

It builds the session with every piece of port/renderer/draw/src it holds (as port/renderer/draw/test/run.py builds
its test_session, with that file's compiler and lists), the features' frame (frame_points.cpp, frame.cpp,
kept_draws.cpp), the post antialiasing (aa.cpp) and its game listener (game/aa_game.cpp, with the definitions of a
private copy), and test_hooks.cpp, into build/T-0221/hooks_test/ of this tree. The Vulkan headers are those of the
SDK in the main checkout's local/reborn-0814. Nothing of the game, ReXGlue, NativeXRenderer or DiligentCore is built.

Usage: python -I port/renderer/features/aa/game/test/run.py [--frames N] [--device N]
Exit code 0 when the build and every check passed.
"""
import argparse
import importlib.util
import os
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[5]
DRAW_TEST = ROOT / 'port' / 'renderer' / 'draw' / 'test' / 'run.py'


def draw_test():
    spec = importlib.util.spec_from_file_location('draw_test_run', DRAW_TEST)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--frames', type=int, default=4)
    ap.add_argument('--device', type=int)
    args = ap.parse_args()
    draw = draw_test()
    cxx = draw.clang()
    vulkan = ROOT / 'port' / 'third_party' / 'Vulkan-Headers' / 'include'
    if not (vulkan / 'vulkan' / 'vulkan_core.h').exists():
        sys.exit('run.py: no Vulkan headers at %s' % vulkan)
    out = ROOT / 'build' / 'T-0221' / 'hooks_test'
    out.mkdir(parents=True, exist_ok=True)
    renderer = ROOT / 'port' / 'renderer'
    resources = renderer / 'resources' / 'src'
    sources = [renderer / 'backend' / n for n in draw.BACKEND]
    sources += [resources / n for n in ('fetch.cpp', 'formats.cpp', 'layout.cpp', 'load.cpp', 'ranges.cpp')]
    sources += draw.shader_sources()
    sources += [renderer / 'draw' / 'src' / n for n in draw.HOST_DRAW_SOURCES + ['program_cache.cpp', 'session.cpp']]
    sources += [renderer / 'features' / 'frame' / 'frame_points.cpp']
    sources += [renderer / 'features' / 'game' / n for n in ('frame.cpp', 'kept_draws.cpp')]
    sources += [renderer / 'features' / 'aa' / 'aa.cpp', renderer / 'features' / 'aa' / 'game' / 'aa_game.cpp']
    sources += [HERE / 'test_hooks.cpp']
    # BF_FEATURES_CHECK: features/api/feature_switch.h. getenv and fopen need no warning here.
    flags = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-Wno-missing-field-initializers',
             '-D_CRT_SECURE_NO_WARNINGS', '-DBF_FEATURES_CHECK=1',
             '-I' + str(vulkan), '-isystem', draw.shader_setup().xxhash()]
    print('== build (%d files)' % len(sources), flush=True)
    objects = []
    for source in sources:
        obj = out / (source.parent.parent.name + '_' + source.parent.name + '_' + source.name.replace('.cpp', '.o'))
        draw.compile_one(cxx, source, obj, flags)
        objects.append(obj)
    exe = out / ('test_hooks' + ('.exe' if os.name == 'nt' else ''))
    libs = [] if os.name == 'nt' else ['-ldl']
    draw.link([cxx, '-o', str(exe)] + [str(o) for o in objects] + libs)
    print('== run', flush=True)
    command = [str(exe), '--frames', str(args.frames)]
    if args.device is not None:
        command += ['--device', str(args.device)]
    return subprocess.run(command).returncode


if __name__ == '__main__':
    sys.exit(main())
