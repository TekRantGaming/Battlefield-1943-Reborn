"""The test of the frame points (task T-0046, docs/renderer-parity.md section 4).

It takes NativeXRenderer's CaptureResolve, ResolveGuestBytes and the tests of ExecuteResolve from renderer.cpp in
local/reborn of the main checkout into the ignored build folder (never committed), builds them with stand ins
(nxr_frame_points.cc) and with the SDK's texture layout, builds our side (../frame_points.cpp with the resources of
T-0042), and runs the test on seeds 1 to 3 or the ones given.

Since Reborn 0.4.8.7 (SDK 0.12, task T-0249) the SDK's texture_util of 0.10 is in rex::xenos (src/xenos), and
NativeXRenderer reaches it through the names of Reborn's own compat headers (bf/src/compat), as Reborn's build does.

Usage: python -I port/renderer/features/frame/test/run.py [--rounds N] [--seed N ...]
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[4]
sys.path.insert(0, str(ROOT / 'scripts'))
import bflib  # noqa: E402

NXR = 'bf/third_party/native-x-renderer/src'
SDK_FILES = ['src/xenos/texture_layout.cpp', 'src/xenos/texture_info_format.cpp']
COMPAT = 'bf/src/compat'  # Reborn's headers with the names of SDK 0.10, such as rex/graphics/pipeline/texture/util.h
RESOURCES = ['fetch.cpp', 'formats.cpp', 'layout.cpp']
# Environment switches of CaptureResolve that change what it does: never set for the test.
NXR_SWITCHES = ('NXR_RESOLVE_LOG', 'NXR_D165_OFF')


def clang():
    for name in ('clang++', 'clang++.exe'):
        found = shutil.which(name)
        if found:
            return found
    sys.exit('run.py: clang++ not found')


def compile_one(cxx, source, obj, args):
    cmd = [cxx, '-c', str(source), '-o', str(obj)] + args
    result = subprocess.run(cmd, capture_output=True, text=True)
    if result.returncode:
        sys.stderr.write(result.stdout + result.stderr)
        sys.exit('run.py: compile failed: %s' % source.name)


def function_text(text, head, where):
    """One function of NativeXRenderer, from its first line to the closing brace in column 0."""
    start = text.find(head)
    if start < 0:
        sys.exit('run.py: %s has no %s' % (where, head))
    end = text.find('\n}\n', start)
    if end < 0:
        sys.exit('run.py: %s: the end of %s is not found' % (where, head))
    return text[start:end + 3]


def between(text, start, end, where):
    """The text after `start` up to `end` (neither included)."""
    a = text.find(start)
    if a < 0:
        sys.exit('run.py: %s: "%s" is not found' % (where, start.strip()[:60]))
    a += len(start)
    b = text.find(end, a)
    if b < 0:
        sys.exit('run.py: %s: the end "%s" is not found' % (where, end.strip()[:60]))
    return text[a:b]


def squeeze(text):
    return re.sub(r'\s+', ' ', text).strip()


def write_incs(nxr, out):
    head = '// Taken by run.py from renderer.cpp of NativeXRenderer in local/reborn. Never committed.\n'
    renderer = (nxr / 'renderer.cpp').read_text(encoding='utf-8')
    (out / 'nxr_resolve_guest_bytes.inc').write_text(
        head + function_text(renderer, 'uint32_t ResolveGuestBytes(uint32_t fetch0, uint32_t fetch5', 'renderer.cpp'),
        encoding='utf-8')
    capture = function_text(renderer, 'void CaptureResolve(const uint8_t* base, const Arguments& a, '
                                      'const PacketScan& scan) {', 'renderer.cpp')
    (out / 'nxr_capture_resolve.inc').write_text(head + capture, encoding='utf-8')

    execute = function_text(renderer, 'void ExecuteResolve(const Command& c) {', 'renderer.cpp')
    where = 'renderer.cpp ExecuteResolve'
    # The first test of ExecuteResolve: the late sky, the fog and the lens at the upscale point.
    upscale = between(execute, '  if (c.caller == g_profile->upscale_resolve_caller', ') {\n', where)
    upscale = 'c.caller == g_profile->upscale_resolve_caller' + upscale
    # D132: the state before it (the effects on, the view open, not done this frame) is the caller's.
    state = '(g_gtao_on || g_ssgi_on) && g_scene_view && !g_gtao_done && '
    ao = between(execute, state, ') {\n', where)
    if not ao.startswith('c.caller == g_profile->ao_resolve_caller'):
        sys.exit('run.py: %s: the AO point is not tested as it was' % where)
    # D163.
    end = execute.find(') NoteNightCamera();')
    start = execute.rfind('if (', 0, end)
    night = execute[start + len('if ('):end] if end >= 0 and start >= 0 else ''
    if 'ao_resolve_caller' not in night or '\n' in night:
        sys.exit('run.py: %s: the test before NoteNightCamera is not where it was' % where)
    # D41: the scene copy's test, after the antialiasing's own mode.
    scene = between(execute, 'g_aa.mode() != Antialiasing::Mode::kOff && ', ' &&\n      !(g_profile->scene_resolve_once',
                    where)
    if 'target->guest_width' not in scene or 'c.scene_caller' not in scene:
        sys.exit('run.py: %s: the scene copy is not tested as it was' % where)
    # The other uses of the scene copy (the 2D box, the night, the scope, the grass) must test the same.
    uses = squeeze(execute).count(squeeze(scene))
    print('run.py: the scene copy test is used %d times in ExecuteResolve' % uses)
    if uses < 4:
        sys.exit('run.py: %s: fewer uses of the scene copy test than the 4 known' % where)
    tests = [
        'inline bool NxrUpscalePoint(const Command& c, const GuestSurface& surface) {\n  return %s;\n}\n' % upscale,
        'inline bool NxrAoPoint(const Command& c, const GuestSurface& surface) {\n  return %s;\n}\n' % ao,
        'inline bool NxrAoCallerDepth(const Command& c, const GuestSurface& surface) {\n  return %s;\n}\n' % night,
        'inline bool NxrSceneCopy(const Command& c, const Target* target, uint32_t slice) {\n  return %s;\n}\n'
        % scene,
    ]
    (out / 'nxr_resolve_tests.inc').write_text(head + '\n'.join(tests), encoding='utf-8')


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--rounds', type=int, default=20000)
    parser.add_argument('--seed', type=int, action='append')
    args = parser.parse_args()

    reborn = Path(bflib.main_root()) / 'local' / 'reborn'
    nxr = reborn / NXR
    sdk = reborn / 'sdk' / 'src-bf'
    compat = reborn / COMPAT
    if not (nxr / 'renderer.cpp').exists() or not (sdk / SDK_FILES[0]).exists() or not compat.is_dir():
        sys.exit('run.py: NativeXRenderer, the SDK (0.12) or the compat headers of Reborn are not in %s' % reborn)
    installed = sdk / 'out' / 'install' / 'win-amd64' / 'include'
    out = ROOT / 'build' / 'T-0046' / 'frame_test'
    out.mkdir(parents=True, exist_ok=True)
    write_incs(nxr, out)
    cxx = clang()
    ours = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-Wno-missing-field-initializers']
    sdk_flags = ['-std=c++23', '-O2', '-DNDEBUG', '-w', '-mssse3', '-DSPDLOG_FMT_EXTERNAL', '-DFMT_HEADER_ONLY',
                 '-I' + str(compat), '-I' + str(sdk / 'include'), '-I' + str(installed)]
    objects = []
    obj = out / 'nxr_frame_points.o'
    compile_one(cxx, HERE / 'nxr_frame_points.cc', obj, sdk_flags + ['-I' + str(out), '-I' + str(HERE)])
    objects.append(obj)
    for rel in SDK_FILES:
        obj = out / ('sdk_' + Path(rel).name.replace('.cpp', '.o'))
        compile_one(cxx, sdk / rel, obj, sdk_flags)
        objects.append(obj)
    resources = ROOT / 'port' / 'renderer' / 'resources' / 'src'
    sources = [resources / n for n in RESOURCES] + [HERE.parent / 'frame_points.cpp', HERE / 'test_frame_points.cpp']
    for source in sources:
        obj = out / ('ours_' + source.name.replace('.cpp', '.o'))
        compile_one(cxx, source, obj, ours)
        objects.append(obj)
    exe = out / ('test_frame_points' + ('.exe' if os.name == 'nt' else ''))
    result = subprocess.run([cxx, '-o', str(exe)] + [str(o) for o in objects], capture_output=True, text=True)
    if result.returncode:
        sys.stderr.write(result.stdout + result.stderr)
        sys.exit('run.py: link failed')

    env = {k: v for k, v in os.environ.items() if k not in NXR_SWITCHES}
    failed = 0
    for seed in args.seed or [1, 2, 3]:
        result = subprocess.run([str(exe), '--seed', str(seed), '--rounds', str(args.rounds)], env=env)
        failed += result.returncode != 0
    print('run.py: %s' % ('every seed passed' if not failed else '%d seeds failed' % failed))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
