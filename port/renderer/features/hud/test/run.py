"""The tests of the HUD's place and of the screen's comfort (docs/r2d/hud.md).

place: takes NativeXRenderer's ClassifyHudDraw, InlineExtent, HudClipExtent and the part of DrawInternal that makes a
draw's viewport, scissor and bars (draw.cpp), with the state it keeps between draws (draw.h), from local/reborn-0814 of
the main checkout into the ignored build folder (never committed), builds it with stand ins (nxr_hud.cc) beside
../hud_place.cpp, and draws the same random HUDs with both. Every number must be the same to the bit.

Usage: python -I port/renderer/features/hud/test/run.py [--rounds N] [--seed N ...]
"""
import argparse
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[4]
sys.path.insert(0, str(ROOT / 'scripts'))
import bflib  # noqa: E402

NXR = 'bf/third_party/native-x-renderer/src'


def clang():
    for name in ('clang++', 'clang++.exe'):
        found = shutil.which(name)
        if found:
            return found
    sys.exit('run.py: clang++ not found')


def compile_one(cxx, source, obj, args):
    result = subprocess.run([cxx, '-c', str(source), '-o', str(obj)] + args, capture_output=True, text=True)
    if result.returncode:
        sys.stderr.write((result.stdout + result.stderr)[:6000])
        sys.exit('run.py: compile failed: %s' % source.name)


def between(text, first, end, where):
    """The text from the line `first` begins to the line `end` begins, `end` not taken."""
    start = text.find(first)
    if start < 0:
        sys.exit('run.py: %s has no %s' % (where, first))
    stop = text.find(end, start + len(first))
    if stop < 0:
        sys.exit('run.py: %s has no %s after %s' % (where, end, first))
    return text[start:stop]


def function_text(text, head, where):
    """One function, from its first line to the closing brace in column 0."""
    return between(text, head, '\n}\n', where) + '\n}\n'


def write_place(nxr, out):
    draw = (nxr / 'draw.cpp').read_text(encoding='utf-8')
    head = (nxr / 'draw.h').read_text(encoding='utf-8')
    files = {
        'nxr_hud_state.inc': between(head, '  struct HudTally {', '  bool wait_for_pipelines_ = false;', 'draw.h') +
        between(head, '  void EndHudFrame() {', '\n  }\n', 'draw.h') + '\n  }\n',
        'nxr_hud_classify.inc':
            function_text(draw, 'bool InlineExtent(std::span<const DrawPath::Copy> copies', 'draw.cpp') +
            function_text(draw, 'bool DrawPath::HudClipExtent(', 'draw.cpp') +
            function_text(draw, 'DrawPath::HudPlace DrawPath::ClassifyHudDraw(', 'draw.cpp'),
        'nxr_hud_place.inc':
            between(draw, '  const RenderScale& target_scale = sized->scale;\n', '  // NXR_XHAIR_LOG=1', 'draw.cpp') +
            between(draw, '  HudPlace place;\n  place.align = aspect_align_;', '  // NXR_BOX_LOG=1', 'draw.cpp') +
            between(draw, '  if (aspect_box_ && place.mode != HudMode::kStretch && target_scale.x != target_scale.y) {\n'
                    '    float uniform', '  // The temporal antialiasing\'s jitter (D47)', 'draw.cpp') +
            between(draw, '  Rect scissor_rect{host_x(scissor.offset[0])', '  // D168: the sniper reticle cut', 'draw.cpp') +
            between(draw, '  std::array<Rect, 4> bars{};', '  // NXR_DRAW_TWICE=1', 'draw.cpp'),
        'nxr_hud_crosshair.inc':
            between(draw, '  // HideCrosshair: a HUD draw (no depth test)', '  HudPlace place;\n', 'draw.cpp'),
    }
    note = '// Taken by run.py from NativeXRenderer in local/reborn-0814. Never committed.\n'
    for name, text in files.items():
        (out / name).write_text(note + text, encoding='utf-8')


def test_place(out, rounds, seeds):
    nxr = Path(bflib.main_root()) / 'local' / 'reborn-0814' / NXR
    if not (nxr / 'draw.cpp').exists():
        sys.exit('run.py: no NativeXRenderer at %s' % nxr)
    write_place(nxr, out)
    cxx = clang()
    flags = ['-std=c++20', '-O2', '-msse4.1', '-Wall', '-Wextra', '-Werror', '-D_CRT_SECURE_NO_WARNINGS',
             '-I%s' % out, '-I%s' % HERE.parent]
    theirs = flags + ['-Wno-unused-variable', '-Wno-unused-but-set-variable', '-Wno-unused-lambda-capture',
                      '-Wno-unused-parameter', '-Wno-unused-value', '-Wno-unused-function']
    objects = []
    for source, args in ((HERE / 'nxr_hud.cc', theirs), (HERE.parent / 'hud_place.cpp', flags),
                         (HERE.parent / 'crosshair.cpp', flags), (HERE / 'test_hud_place.cpp', flags)):
        objects.append(out / (source.stem + '.o'))
        compile_one(cxx, source, objects[-1], args)
    program = out / 'test_hud_place.exe'
    result = subprocess.run([cxx] + [str(o) for o in objects] + ['-o', str(program)], capture_output=True, text=True)
    if result.returncode:
        sys.stderr.write(result.stdout + result.stderr)
        sys.exit('run.py: link failed')
    for seed in seeds:
        done = subprocess.run([str(program), str(seed), str(rounds)], capture_output=True, text=True)
        sys.stdout.write(done.stdout + done.stderr)
        if done.returncode:
            sys.exit('run.py: seed %d failed' % seed)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--rounds', type=int, default=20000, help='frames of HUD draws a seed')
    parser.add_argument('--seed', type=int, action='append')
    opts = parser.parse_args()
    out = ROOT / 'build' / 'r2d-hud' / 'place'
    out.mkdir(parents=True, exist_ok=True)
    test_place(out, opts.rounds, opts.seed or [1, 2, 3])


if __name__ == '__main__':
    main()
