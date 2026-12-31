"""Builds and runs the test of this track's features as the program has them (test_program.cpp says what it checks).

The features are this track's files of ../../sources.txt (the ground and the HUD, which are in it too, have tests of
their own), built as the program builds the renderer: no BF_FEATURES_CHECK, and port/reborn/include on the include path,
whose <rex/cvar.h> is the layer's. With them the API's three files, the layer's
settings, the session, the features' frame, and the draw path's test shaders. Everything goes to build/r2d/program_test/.
Nothing of the game, ReXGlue, NativeXRenderer or DiligentCore is built.

Usage: python -I port/renderer/features/api/test/program/run.py [--frames N] [--bench] [--gpu] [--refuse N] [--walk N]
       [--device N]
--refuse N: N programs, each with a driver that refuses other things (test_program.cpp).
--walk N: N programs, each changing the settings by other dice, --frames times.
Exit code 0 when the build and every check passed.
"""
import argparse
import importlib.util
import os
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[5]
RENDERER = ROOT / 'port' / 'renderer'
REBORN = ROOT / 'port' / 'reborn'
DRAW_TEST = RENDERER / 'draw' / 'test' / 'run.py'
sys.path.insert(0, str(HERE.parent))
sys.path.insert(1, str(ROOT / 'scripts'))
import bflib  # noqa: E402
import full_power  # noqa: E402

MINE = tuple('features/%s/' % name for name in ('api', 'aa', 'ao', 'extras', 'shadows'))
MINE += ('features/motion/view_moves.cpp', 'features/motion/game/moves_game.cpp')  # the skin's gun goes with them


def draw_test():
    spec = importlib.util.spec_from_file_location('draw_test_run', DRAW_TEST)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def feature_sources():
    lines = (HERE.parents[1] / 'sources.txt').read_text(encoding='utf-8').splitlines()
    return [RENDERER / line.strip() for line in lines if line.startswith(MINE)]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--frames', type=int, default=8, help='of a check; with --gpu the rounds of each feature')
    ap.add_argument('--bench', action='store_true', help='what the features cost the CPU')
    ap.add_argument('--gpu', action='store_true', help='what each costs the GPU at 1080p, 1440p and 2160p')
    ap.add_argument('--refuse', type=int, default=0, help='so many programs whose driver refuses things')
    ap.add_argument('--walk', type=int, default=0, help='so many programs that change the settings by dice')
    ap.add_argument('--device', type=int)
    args = ap.parse_args()
    draw = draw_test()
    cxx = draw.clang()
    third_party = ROOT / 'port' / 'third_party'
    vulkan = third_party / 'Vulkan-Headers' / 'include'
    if not (vulkan / 'vulkan' / 'vulkan_core.h').exists():
        sys.exit('run.py: no Vulkan headers at %s' % vulkan)
    out = ROOT / 'build' / 'r2d' / 'program_test'
    out.mkdir(parents=True, exist_ok=True)
    sources = [RENDERER / 'backend' / n for n in draw.BACKEND]
    sources += [RENDERER / 'resources' / 'src' / n for n in ('fetch.cpp', 'formats.cpp', 'layout.cpp', 'load.cpp',
                                                             'ranges.cpp')]
    sources += draw.shader_sources()
    sources += [RENDERER / 'draw' / 'src' / n for n in draw.HOST_DRAW_SOURCES + ['program_cache.cpp', 'session.cpp']]
    sources += [RENDERER / 'features' / 'frame' / 'frame_points.cpp']
    sources += [RENDERER / 'features' / 'game' / n for n in ('frame.cpp', 'kept_draws.cpp')]
    sources += [RENDERER / 'features' / 'api' / n for n in ('api.cpp', 'settings.cpp')]
    sources += [REBORN / 'src' / n for n in ('settings.cpp', 'settings_registry.cpp', 'command_line.cpp')]
    weather = RENDERER / 'features' / 'weather'
    sources += [weather / n for n in ('game/scene_masks.cpp', 'game/scene_textures.cpp', 'game/replays.cpp', 'gfx/gfx.cpp',
                                      'gfx/gfx_ahead.cpp', 'gfx/gfx_context.cpp')]
    sources += feature_sources() + [HERE / 'test_program.cpp']
    # The program's definitions (port/app/build/render_build.py).
    flags = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Wno-missing-field-initializers', '-D_CRT_SECURE_NO_WARNINGS',
             '-isystem', str(vulkan),
             '-isystem', str(third_party / 'xxHash'), '-I' + str(REBORN / 'include')]
    # The weather's headers name the interface of WeatherSphere, out of Reborn's tree. Nothing of it is built here.
    sphere = Path(bflib.local_dir()) / 'reborn-0814' / 'bf' / 'third_party' / 'weathersphere'
    flags += ['-isystem', str(sphere / 'include'), '-isystem', str(sphere / 'crates' / 'weathersphere-ffi' / 'include')]
    print('== build (%d files)' % len(sources), flush=True)
    objects = []
    for source in sources:
        obj = out / (source.parent.parent.name + '_' + source.parent.name + '_' + source.name.replace('.cpp', '.o'))
        draw.compile_one(cxx, source, obj, flags)
        objects.append(str(obj))
    exe = out / ('test_program' + ('.exe' if os.name == 'nt' else ''))
    draw.link([cxx, '-o', str(exe)] + objects + (['-ldl'] if os.name != 'nt' else []))
    validator = draw.glslang_validator()
    for name, folder in (('draw_over_test.vert', DRAW_TEST.parent / 'shaders'), ('draw_test.frag', DRAW_TEST.parent / 'shaders')):
        draw.compile_glsl(validator, folder / name, out / (name + '.spv'))
    mask = out / 'surface_mask_ps.spv'
    draw.compile_glsl(validator, weather / 'shaders' / 'surface_mask_ps.frag.glsl', mask)
    print('== run', flush=True)
    # Of our settings only the checking layer's, and the thread for the driver's calls (backend/calls.h).
    environment = {k: v for k, v in os.environ.items()
                   if k.startswith(('BF_RULES_', 'BF_RENDER_CALLS')) or not k.startswith(('BF_', 'NXR_'))}
    command = [str(exe), '--set', str(out / 'program.bfps'), '--vs', str(out / 'draw_over_test.vert.spv'), '--ps',
               str(out / 'draw_test.frag.spv'), '--mask', str(mask), '--frames', str(args.frames)]
    command += [] if args.device is None else ['--device', str(args.device)]
    if args.gpu:
        runs = [['--gpu', '--scale', s] for s in ('1.5', '2', '3')]
    elif args.bench:
        runs = [['--bench']]
    elif args.refuse:
        runs = [['--refuse', str(n + 1)] for n in range(args.refuse)]
    elif args.walk:
        runs = [['--walk', str(n + 1)] for n in range(args.walk)]
    else:
        runs = [[], ['--alone']]  # everything, then the skin and the scope with nothing else that needs the draws
    return max(full_power.run(command + r, env=environment).returncode for r in runs)


if __name__ == '__main__':
    sys.exit(main())
