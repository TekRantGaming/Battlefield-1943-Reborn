"""Tests of the camera's motion, the matching of draws, the motion blur and the draws that are moved in the view.

  python -I port/renderer/features/motion/test/run.py [--rounds N] [--seed N ...] [--bench]

test_motion.cpp compares ../camera_vote.cpp, ../object_motion.cpp and ../view_motion.cpp with NativeXRenderer's own
camera_vote.cpp and motion.cpp, built whole from the main checkout's local/reborn-0814 with stand ins (stand_ins/), and
with its ProcessMotion and TakeCameraVote, taken from its draw.cpp and draw.h into the build folder (never committed).
Every answer must be the same to the bit. --bench times both sides on the same draws.

test_moves.cpp compares ../view_moves.cpp with its MoveAttached and MoveWeaponLayer the same way: a draw's constants
must be the same bytes after both. --only motion or moves runs one of the two.
"""
import argparse
import importlib.util
import os
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
MOTION = HERE.parent
ROOT = HERE.parents[4]
sys.path[:0] = [str(ROOT / 'scripts'), str(HERE.parents[1] / 'api' / 'test')]
import bflib  # noqa: E402
import full_power  # noqa: E402

REBORN = Path(bflib.main_root()) / 'local' / 'reborn-0814'
NXR = REBORN / 'bf' / 'third_party' / 'native-x-renderer' / 'src'
OUT = ROOT / 'build' / 'temporal' / 'motion_test'
SWITCHES = ('NXR_MATRIX_TABLE', 'NXR_MATRIX_TABLE_CHECK', 'NXR_MOTION_DUMP', 'NXR_MOTION_MAX_INSTANCES',
            'NXR_MOTION_CROWDED_COPY', 'NXR_MOTION_CROWDED_CHECK', 'NXR_VOTE_LOG')


def module(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    found = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(found)
    return found


draw_test = module('draw_test_run', ROOT / 'port' / 'renderer' / 'draw' / 'test' / 'run.py')
frame_test = module('frame_test_run', ROOT / 'port' / 'renderer' / 'features' / 'game' / 'test' / 'run.py')


def write(path, text):
    """Writes only a new text, so that the object made from the same one stays up to date."""
    if not path.exists() or path.read_text(encoding='utf-8') != text:
        path.write_text(text, encoding='utf-8', newline='\n')


def take_text():
    head = '// Taken by run.py from NativeXRenderer in local/reborn-0814 (MIT). Never committed.\n'
    gtao = (NXR / 'gtao.cpp').read_text(encoding='utf-8')
    draw = (NXR / 'draw.cpp').read_text(encoding='utf-8')
    draw_h = (NXR / 'draw.h').read_text(encoding='utf-8')
    whole, member = frame_test.function_text, frame_test.member_text
    write(OUT / 'nxr_gtao.inc', head + ''.join(whole(gtao, start, 'gtao.cpp') for start in (
        'void Planes(float a, float b, float& near_plane, float& far_plane) {',
        'float GtaoProjection::near_plane() const {', 'float GtaoProjection::far_plane() const {',
        'bool GtaoProjection::valid() const {',
        'bool GtaoProjection::FromMatrix(const Mat4d& m, GtaoProjection& out) {')))
    take = member(draw_h, '  bool TakeCameraVote(Mat4d& reprojection, uint32_t& votes, uint32_t& offers) {', 'draw.h')
    write(OUT / 'nxr_process.inc', head +
          whole(draw, 'void DrawPath::ProcessMotion(const MotionBatch& batch, uint32_t index) {', 'draw.cpp') +
          take.replace('  bool TakeCameraVote(', 'bool DrawPath::TakeCameraVote(', 1))
    record = whole(draw, 'void RecordWeaponLayerMove(const float* move, float fov_degrees) {', 'draw.cpp')
    first = draw.index("// D154: the frames' cameras (position)")
    write(OUT / 'nxr_moves.inc', head + draw[first:draw.index(record)] + record +
          whole(draw, 'void DrawPath::MoveAttached(', 'draw.cpp') +
          whole(draw, 'void DrawPath::MoveWeaponLayer(', 'draw.cpp'))


def build():
    OUT.mkdir(parents=True, exist_ok=True)
    take_text()
    cxx = draw_test.clang()
    ours = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-Wno-missing-field-initializers']
    theirs = ['-std=c++20', '-O2', '-w', '-DXXH_INLINE_ALL', '-I' + str(HERE / 'stand_ins'), '-I' + str(HERE), '-I' + str(OUT),
              '-I' + str(NXR), '-I' + str(ROOT / 'port' / 'third_party' / 'xxHash')]
    clock = ['-include', str(HERE / 'stand_ins' / 'test_clock.h')]
    features = MOTION.parent
    jobs = [(NXR / 'camera_vote.cpp', theirs), (NXR / 'motion.cpp', theirs + clock), (HERE / 'nxr_process.cc', theirs)]
    jobs += [(MOTION / n, ours) for n in ('camera_vote.cpp', 'object_motion.cpp', 'view_motion.cpp')]
    jobs += [(ROOT / 'port' / 'renderer' / 'resources' / 'src' / n, ours) for n in frame_test.RESOURCES]
    jobs += [(features / 'frame' / 'frame_points.cpp', ours), (features / 'game' / 'frame.cpp', ours)]
    # The test sees both sides. The reference's headers are taken as the system's, so that ours keep their warnings.
    jobs += [(HERE / 'test_motion.cpp', ours + ['-I' + str(HERE / 'stand_ins'), '-isystem', str(NXR)] + clock)]
    jobs += [(MOTION / 'view_moves.cpp', ours), (HERE / 'nxr_moves.cc', theirs + clock)]
    jobs += [(HERE / 'test_moves.cpp', ours + ['-I' + str(HERE / 'stand_ins'), '-isystem', str(NXR)])]
    objects = {}
    for source, flags in jobs:
        side = 'nxr_' if NXR in source.parents else ''
        obj = OUT / (side + source.stem + '.o')
        draw_test.compile_one(cxx, source, obj, flags)
        objects[obj.stem] = str(obj)
    moves = ('view_moves', 'nxr_moves', 'test_moves')
    programs = {}
    for name, left_out in (('motion', moves), ('moves', ('motion', 'object_motion', 'view_motion', 'nxr_motion',
                                                         'nxr_process', 'test_motion'))):
        exe = OUT / ('test_' + name + ('.exe' if os.name == 'nt' else ''))
        draw_test.link([cxx, '-static', '-o', str(exe)] + [o for n, o in objects.items() if n not in left_out])
        programs[name] = exe
    return programs


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--rounds', type=int, default=400)
    ap.add_argument('--seed', type=int, action='append')
    ap.add_argument('--bench', action='store_true')
    ap.add_argument('--only', choices=('motion', 'moves'))
    args = ap.parse_args()
    programs = [exe for name, exe in build().items() if args.only in (None, name)]
    env = {k: v for k, v in os.environ.items() if k not in SWITCHES}
    if args.bench:
        return max(full_power.run([str(exe), '--bench'], env=env).returncode for exe in programs)
    failed = 0
    for exe in programs:
        for seed in args.seed or [1, 2, 3]:
            failed += subprocess.run([str(exe), '--seed', str(seed), '--rounds', str(args.rounds)],
                                     env=env).returncode != 0
    print('run.py: %s' % ('every seed passed' if not failed else '%d seeds failed' % failed))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
