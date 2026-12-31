"""Tests of the ambient occlusion and the global illumination (task T-0212).

  python -I port/renderer/features/ao/test/run.py [--rounds N] [--seed N ...]

1. The shaders (shaders.py): the .inc files of ../src are what ../shaders compile to, and every program taken from
   NativeXRenderer is the same SPIR-V as its own strings compile to.
2. The constants (test_constants.cpp): ours against NativeXRenderer's own Apply, taken from gtao.cpp and ssgi.cpp in
   the main checkout's local/reborn-0814 into the build folder at test time (nxr_gtao.cc, nxr_ssgi.cc; never committed),
   with reference_nxr.h for the types in place of DiligentCore's.

Needs clang++. No GPU.
"""
import argparse
import importlib.util
import os
import re
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
AO = HERE.parent
ROOT = HERE.parents[4]
sys.path.insert(0, str(ROOT / 'scripts'))
import bflib  # noqa: E402

NXR = 'bf/third_party/native-x-renderer/src'
BACKEND = re.findall(r'_bf_backend_dir\}/(\w+\.cpp)"',  # as its own build lists them
                     (ROOT / 'port' / 'renderer' / 'backend' / 'backend.cmake').read_text(encoding='utf-8'))


def draw_test():
    """port/renderer/draw/test/run.py: its compiler, and its pool that compiles only what changed."""
    spec = importlib.util.spec_from_file_location('draw_test_run', ROOT / 'port' / 'renderer' / 'draw' / 'test' /
                                                  'run.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def write(path, text):
    """Writes only a new text, so that the object made from the same one stays up to date."""
    if not path.exists() or path.read_text(encoding='utf-8') != text:
        path.write_text(text, encoding='utf-8', newline='\n')


def between(text, start, end, what):
    a = text.find(start)
    if a < 0:
        sys.exit('run.py: NativeXRenderer changed, not found: %s (%s)' % (start.strip(), what))
    b = text.find(end, a)
    if b < 0:
        sys.exit('run.py: NativeXRenderer changed, not found: %s (%s)' % (end.strip(), what))
    return text[a:b]


def function(text, signature, what):
    """A whole definition at column 0, from its signature to the first closing brace at column 0."""
    a = text.find(signature)
    if a < 0 or (a and text[a - 1] != '\n'):
        sys.exit('run.py: NativeXRenderer changed, not found: %s (%s)' % (signature, what))
    b = text.find('\n}\n', a)
    return text[a:b + 3]


def nxr_sources(out):
    src = Path(bflib.main_root()) / 'local' / 'reborn-0814' / NXR
    gtao = (src / 'gtao.cpp').read_text(encoding='utf-8')
    ssgi = (src / 'ssgi.cpp').read_text(encoding='utf-8')
    head = ('// Taken by run.py from NativeXRenderer in local/reborn-0814 (MIT). Never committed.\n'
            '#include "reference_nxr.h"\n\nnamespace native_x_renderer {\nnamespace renderer {\n'
            'bool AoDiscardOldNow();\n}\n')
    # gtao.cpp: its constants and helpers, the camera, the strength's values, and Apply from the resolution to the
    # constants (the camera's and the depth range's names are Apply's).
    parts = [head, 'namespace renderer {\nbool AoDiscardOldNow() { return false; }\n}\n', 'namespace {\n',
             between(gtao, 'struct XeGtaoConstants {', 'RefCntAutoPtr<IShader> CreateShader', 'gtao.cpp constants'),
             '}  // namespace\n',
             between(gtao, 'float GtaoProjection::near_plane() const {', 'bool GtaoProjection::FromViewProjectionRows',
                     'gtao.cpp camera'),
             between(gtao, 'float Gtao::RadiusInNearPlanes(int strength) {', '// ------', 'gtao.cpp values'),
             'bool Gtao::Reference(const Inputs& in, void* out, bool& half_out, bool& temporal_out) {\n'
             '  const GtaoSettings& s = settings_;\n  const GtaoProjection& p = in.projection;\n'
             '  const float zs = in.z_max - in.z_min, zo = in.z_min;\n',
             between(gtao, '  // Half resolution from a render scale', '  {\n    void* data = nullptr;',
                     'gtao.cpp Apply'),
             '  std::memcpy(out, &k, sizeof(k));\n  half_out = half;\n  temporal_out = temporal;\n'
             '  last_key_ = key;\n  return true;\n}\n', '}  // namespace native_x_renderer\n']
    write(out / 'nxr_gtao.cc', ''.join(parts))
    parts = [head, 'namespace {\n',
             between(ssgi, 'struct XeGtaoConstants {', 'RefCntAutoPtr<IShader> CreateShader', 'ssgi.cpp constants'),
             '}  // namespace\n',
             between(ssgi, 'SsgiLevel Ssgi::LevelFor(int quality) {', '// ------', 'ssgi.cpp values'),
             'bool Ssgi::Reference(const Inputs& in, void* out, bool& half_out, bool& local_out, bool& history_out) {\n'
             '  const SsgiSettings& s = settings_;\n  const GtaoProjection& p = in.projection;\n'
             '  const float zs = in.z_max - in.z_min, zo = in.z_min;\n  const int cd = 0;\n',
             between(ssgi, '  // The level, and the working resolution', '  WriteConstants(context, &k, sizeof(k));',
                     'ssgi.cpp Apply'),
             '  std::memcpy(out, &k, sizeof(k));\n  half_out = half;\n  local_out = local;\n  history_out = history;\n'
             '  last_key_ = key;\n  return true;\n}\n', '}  // namespace native_x_renderer\n']
    write(out / 'nxr_ssgi.cc', ''.join(parts))
    return [out / 'nxr_gtao.cc', out / 'nxr_ssgi.cc']


def build(out):
    vulkan = ROOT / 'port' / 'third_party' / 'Vulkan-Headers' / 'include'
    draw = draw_test()
    cxx = draw.clang()
    flags = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-Wno-missing-field-initializers', '-I' + str(vulkan),
             '-I' + str(HERE)]
    renderer = ROOT / 'port' / 'renderer'
    sources = [renderer / 'backend' / n for n in BACKEND]
    sources += [renderer / 'draw' / 'src' / 'targets.cpp', renderer / 'draw' / 'src' / 'blit.cpp', renderer / 'features' / 'game' / 'frame.cpp',
                renderer / 'features' / 'frame' / 'frame_points.cpp']
    sources += [renderer / 'resources' / 'src' / n for n in ('fetch.cpp', 'formats.cpp', 'layout.cpp', 'ranges.cpp')]
    sources += [AO / 'src' / n for n in ('compute.cpp', 'gtao.cpp', 'ssgi.cpp')]
    sources += [HERE / 'test_constants.cpp']
    sources += nxr_sources(out)
    objects = []
    for source in sources:
        obj = out / (source.parent.name + '_' + source.name.replace('.cpp', '.o').replace('.cc', '.o'))
        extra = ['-Wno-unused-function', '-Wno-unused-variable', '-Wno-unused-parameter'] if source.suffix == '.cc' else []
        draw.compile_one(cxx, source, obj, flags + extra)
        objects.append(obj)
    exe = out / ('test_constants' + ('.exe' if os.name == 'nt' else ''))
    libs = [] if os.name == 'nt' else ['-ldl']
    draw.link([cxx, '-o', str(exe)] + [str(o) for o in objects] + libs)
    return exe


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--rounds', type=int, default=20000)
    ap.add_argument('--seed', type=int, action='append')
    ap.add_argument('--no-shaders', action='store_true')
    args = ap.parse_args()
    out = ROOT / 'build' / 'T-0212' / 'test'
    out.mkdir(parents=True, exist_ok=True)
    failed = 0
    if not args.no_shaders:
        failed += subprocess.run([sys.executable, '-I', str(HERE / 'shaders.py')]).returncode != 0
    exe = build(out)
    for seed in args.seed or [1, 2, 3]:
        failed += subprocess.run([str(exe), '--seed', str(seed), '--rounds', str(args.rounds)]).returncode != 0
    print('ao tests: %s' % ('pass' if not failed else 'FAIL %d' % failed))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
