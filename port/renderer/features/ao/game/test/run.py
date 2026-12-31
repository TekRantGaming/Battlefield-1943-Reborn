"""Builds and runs the tests of the frame's hooks and the AO and GI feature on them (task T-0224, test_hooks.cpp), of the
effects with real draws (test_effects.cpp), and of our own form of their programs against NativeXRenderer's
(test_programs.cpp, with the SPIR-V that ../../test/shaders.py makes of both).

It builds the session with every piece of port/renderer/draw/src it holds (as port/renderer/draw/test/run.py builds
its test_session, with that file's compiler and lists), the features' frame (frame_points.cpp, frame.cpp,
kept_draws.cpp), the effects (../../src) and the feature (../ao_glue.cpp, with
stub/rex/cvar.h in place of the settings' own), and the tests, into build/T-0224/ao_hooks/ of this tree. The shaders of
test_effects are the draw path's own test's, compiled with our glslang. The Vulkan headers are ours (port/third_party).
Nothing of the game, ReXGlue, NativeXRenderer or DiligentCore is built.

Usage: python -I port/renderer/features/ao/game/test/run.py [--only hooks|effects|programs] [--seed N ...] [--rounds N]
       [--frames N] [--device N] [--bench] [--each medium|high|ultra] [--reference] [--scale F]
--bench: only the effects' times on the GPU and the CPU, --frames frames of each preset. With --scale only each pass of
--each (High unless asked) at that size, as the game runs it.
--reference: only our pictures against those of NativeXRenderer's own occlusion and light (reference/reference.cpp on
DiligentCore, out of the finished build of Reborn 0.4.8.14), the same depth and colour under both, 3200 x 1800 or --scale
times 1280 x 720: every case of reference/runs.h, texel by texel (the light the same, the occlusion within a level or two of 255). Then the card's time of the menu's presets, both by
turns, the shortest frame.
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
sys.path.insert(0, str(HERE.parents[2] / 'api' / 'test'))
import full_power  # noqa: E402


def draw_test():
    spec = importlib.util.spec_from_file_location('draw_test_run', DRAW_TEST)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def ao_shaders():
    spec = importlib.util.spec_from_file_location('ao_shaders', HERE.parents[1] / 'test' / 'shaders.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def reference(command, out):
    """Our pictures and times against those of NativeXRenderer's own two classes. `command`: our test, ready to run."""
    import re
    import numpy as np
    spec = importlib.util.spec_from_file_location('hud_gpu_run',
                                                  HERE.parents[2] / 'hud' / 'test' / 'gpu' / 'run.py')
    hud = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(hud)
    hud.HERE, hud.OUT = HERE / 'reference', out
    program, made, _ = hud.reference_program()
    env = dict(os.environ, PATH='%s;%s' % (made, os.environ['PATH']))
    folder = out / 'pictures'
    folder.mkdir(exist_ok=True)

    def run(what, more):
        p = full_power.run([str(x) for x in what] + more, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                           errors='replace', env=env)
        if p.returncode:
            sys.exit('run.py: %s ended with %d\n%s' % (what[0], p.returncode, p.stdout[-3000:]))
        return p.stdout

    ours, theirs = command + ['--reference', folder], [program, folder]
    run(ours, []), run(theirs, [])
    failed = 0
    before = np.fromfile(folder / 'color.bin', np.float16).reshape(-1, 4).astype(np.float32)
    print('case               changed by the effect, texels that differ, the most in levels of 255')
    for line in (folder / 'cases.txt').read_text().splitlines():
        name = line.split()[0]
        a, b = (np.fromfile(folder / ('%s_%s.bin' % (who, name)), np.float16).reshape(-1, 4) for who in ('ours', 'theirs'))
        wrong = (a.view(np.uint16) != b.view(np.uint16)).any(axis=1)
        a, b = a.astype(np.float32), b.astype(np.float32)
        most = 255 * np.abs(a - b).max()
        print('%-18s %6.2f%% %10d of %d %8.3f' % (name, 100 * (np.abs(b - before).max(axis=1) > 1e-6).mean(), wrong.sum(),
                                                  len(wrong), most))
        # Our occlusion reckons in another order and lies in smaller pictures: a level now and then, and the last bits.
        far = (np.abs(a - b).max(axis=1) > 0.6 / 255).mean()
        failed += bool(most > 2 or far > 1e-3 or (wrong.any() and name.startswith('light')))
    best = {}
    for _ in range(3):
        for column, text in enumerate((run(ours, ['--bench']), run(theirs, ['--times']))):
            for name, ao, gi in re.findall(r'^time (\S+) (\S+) (\S+)$', text, re.M):
                row = best.setdefault(name, [1e9] * 4)
                row[column] = min(row[column], float(ao))
                row[column + 2] = min(row[column + 2], float(gi))
    print('ms of the card     occlusion: ours, NativeXRenderer   light: ours, NativeXRenderer')
    for name, row in best.items():
        print('%-18s %15.3f %8.3f %20.3f %8.3f' % (name, *row))
    return failed


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--reference', action='store_true')
    ap.add_argument('--seed', type=int, action='append')
    ap.add_argument('--rounds', type=int, default=2000)
    ap.add_argument('--frames', type=int)
    ap.add_argument('--only', choices=['hooks', 'effects', 'programs'])
    ap.add_argument('--bench', action='store_true')
    ap.add_argument('--scale', type=float)
    ap.add_argument('--each', choices=['medium', 'high', 'ultra'], default='high')
    ap.add_argument('--device', type=int)
    args = ap.parse_args()
    draw = draw_test()
    cxx = draw.clang()
    vulkan = ROOT / 'port' / 'third_party' / 'Vulkan-Headers' / 'include'
    if not (vulkan / 'vulkan' / 'vulkan_core.h').exists():
        sys.exit('run.py: no Vulkan headers at %s' % vulkan)
    out = ROOT / 'build' / 'T-0224' / 'ao_hooks'
    out.mkdir(parents=True, exist_ok=True)
    renderer = ROOT / 'port' / 'renderer'
    resources = renderer / 'resources' / 'src'
    ao = renderer / 'features' / 'ao'
    sources = [renderer / 'backend' / n for n in draw.BACKEND]
    sources += [resources / n for n in ('fetch.cpp', 'formats.cpp', 'layout.cpp', 'load.cpp', 'ranges.cpp')]
    sources += draw.shader_sources()
    sources += [renderer / 'draw' / 'src' / n for n in draw.HOST_DRAW_SOURCES + ['program_cache.cpp', 'session.cpp']]
    sources += [renderer / 'features' / 'frame' / 'frame_points.cpp']
    sources += [renderer / 'features' / 'game' / n for n in ('frame.cpp', 'kept_draws.cpp')]
    sources += sorted((ao / 'src').glob('*.cpp'))
    # BF_FEATURES_CHECK: features/api/feature_switch.h. getenv and tmpfile need no warning here.
    flags = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-Wno-missing-field-initializers',
             '-D_CRT_SECURE_NO_WARNINGS', '-DBF_FEATURES_CHECK=1',
             '-I' + str(vulkan), '-I' + str(HERE / 'stub'), '-isystem', draw.shader_setup().xxhash()]
    tests = {'hooks': [ao / 'game' / 'ao_glue.cpp', HERE / 'test_hooks.cpp'], 'effects': [HERE / 'test_effects.cpp'],
             'programs': [HERE / 'test_programs.cpp']}
    if args.bench or args.reference:
        args.only = 'effects'
    tests = {name: own for name, own in tests.items() if args.only in (None, name)}
    print('== build (%d files)' % (len(sources) + sum(len(own) for own in tests.values())), flush=True)

    def build(files):
        objects = []
        for source in files:
            obj = out / (source.parent.parent.name + '_' + source.parent.name + '_' + source.name.replace('.cpp', '.o'))
            draw.compile_one(cxx, source, obj, flags)
            objects.append(str(obj))
        return objects

    shared = build(sources)
    own = {name: build(files) for name, files in tests.items()}
    libs = [] if os.name == 'nt' else ['-ldl']
    exes = {}
    for name in tests:
        exes[name] = out / ('test_' + name + ('.exe' if os.name == 'nt' else ''))
        draw.link([cxx, '-o', str(exes[name])] + shared + own[name] + libs)
    print('== run', flush=True)
    failed = 0
    seeds = args.seed or [1, 2, 3]
    device = [] if args.device is None else ['--device', str(args.device)]
    for i, seed in enumerate(seeds if 'hooks' in tests else []):
        command = [str(exes['hooks']), '--seed', str(seed), '--rounds', str(args.rounds)]
        if i == 0:  # the GPU part once
            command += ['--frames', str(args.frames or 6)] + device
        failed += subprocess.run(command).returncode != 0
    if 'effects' in tests:
        validator = draw.glslang_validator()
        for name in ('draw_test.vert', 'draw_test.frag'):
            draw.compile_glsl(validator, DRAW_TEST.parent / 'shaders' / name, out / (name + '.spv'))
        for seed in seeds[:1] if args.bench or args.reference else seeds:
            command = [str(exes['effects']), '--seed', str(seed), '--set', str(out / 'effects.bfps'), '--vs',
                       str(out / 'draw_test.vert.spv'), '--ps', str(out / 'draw_test.frag.spv')] + device
            if args.reference:
                failed += reference(command + ['--scale', str(args.scale or 2.5)], out)
                continue
            if args.bench:
                command += ['--bench', '--frames', str(args.frames or 100)]
                command += ['--scale', str(args.scale)] if args.scale else []
                command += ['--each', str(['medium', 'high', 'ultra'].index(args.each))]
            failed += full_power.run(command).returncode != 0
    if 'programs' in tests:
        folder, pairs = ao_shaders().both_forms()
        for seed in seeds:
            command = [str(exes['programs']), '--spirv', str(folder), '--pairs', ','.join(pairs), '--seed', str(seed)]
            failed += subprocess.run(command + device).returncode != 0
    print('run.py: %s' % ('every run passed' if not failed else '%d runs failed' % failed))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
