"""The test of the features' frame, the draw classes and the game side API (task T-0209).

It takes NativeXRenderer's LooksLikePerspective, its table of matrices with FindCameraMatrix, CameraVote::MatrixAt and
FindMatrix (camera_vote.cpp), Planes and GtaoProjection's tests (gtao.cpp), IsScopeMask and DrawPath::ClassifyWeapon
(draw.cpp), DrawPath::IsSeaShader (draw.h), and the rules of the moments (renderer.cpp: ExecuteDraw's fog and effects,
FogBeforeDepthClear) from local/reborn-0814 of the main checkout into the ignored build folder (never committed),
builds them with stand ins (nxr_classes.cc, nxr_moments.cc), builds our side (../frame.cpp, ../matrices.h,
../../frame/frame_points.cpp with the resources of T-0042, ../../api/api.cpp), and runs the test on seeds 1 to 3 or
the ones given.

Usage: python -I port/renderer/features/game/test/run.py [--rounds N] [--seed N ...]
"""
import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[4]
sys.path.insert(0, str(ROOT / 'scripts'))
import bflib  # noqa: E402

NXR = 'bf/third_party/native-x-renderer/src'
RESOURCES = ['fetch.cpp', 'formats.cpp', 'layout.cpp']
NXR_SWITCHES = ('NXR_SCOPE_MASK',)  # research pairs IsScopeMask adds: never set for the test


def clang():
    for name in ('clang++', 'clang++.exe'):
        found = shutil.which(name)
        if found:
            return found
    sys.exit('run.py: clang++ not found')


def compile_one(cxx, source, obj, args):
    result = subprocess.run([cxx, '-c', str(source), '-o', str(obj)] + args, capture_output=True, text=True)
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


def member_text(text, head, where):
    """A function defined inside a class (indented by two), up to its closing brace at that indent."""
    start = text.find(head)
    if start < 0:
        sys.exit('run.py: %s has no %s' % (where, head))
    end = text.find('\n  }\n', start)
    if end < 0:
        sys.exit('run.py: %s: the end of %s is not found' % (where, head))
    return text[start:end + 5]


def block_text(text, head, where):
    """A statement with a block inside a function, from its first line to the brace that closes it."""
    start = text.find(head)
    if start < 0:
        sys.exit('run.py: %s has no %s' % (where, head))
    depth = 0
    i = text.index('{', start + len(head) - 1)
    quote = None
    while i < len(text):
        c = text[i]
        if quote:
            if c == '\\':
                i += 1
            elif c == quote:
                quote = None
        elif c == '"' or (c == "'" and not text[i - 1].isalnum()):
            quote = c
        elif text.startswith('//', i):
            i = text.index('\n', i)
        elif c == '{':
            depth += 1
        elif c == '}':
            depth -= 1
            if not depth:
                return text[start:i + 1] + '\n'
        i += 1
    sys.exit('run.py: %s: the end of %s is not found' % (where, head))


def write_incs(nxr, out):
    head = '// Taken by run.py from NativeXRenderer in local/reborn-0814. Never committed.\n'
    renderer = (nxr / 'renderer.cpp').read_text(encoding='utf-8')
    vote = (nxr / 'camera_vote.cpp').read_text(encoding='utf-8')
    gtao = (nxr / 'gtao.cpp').read_text(encoding='utf-8')
    draw = (nxr / 'draw.cpp').read_text(encoding='utf-8')
    draw_h = (nxr / 'draw.h').read_text(encoding='utf-8')
    files = {
        'nxr_looks_like.inc': function_text(vote, 'bool LooksLikePerspective(const uint8_t* constants, bool transposed) {',
                                            'camera_vote.cpp'),
        'nxr_camera_vote.inc': function_text(vote, 'Mat4d CameraVote::MatrixAt(', 'camera_vote.cpp') +
        function_text(vote, 'bool CameraVote::FindMatrix(', 'camera_vote.cpp') +
        function_text(vote, 'bool CameraVote::ListedMatrices(', 'camera_vote.cpp') +
        function_text(vote, 'bool CameraVote::FindCameraMatrix(', 'camera_vote.cpp') +
        function_text(vote, 'Mat4d Mat4dMultiply(', 'camera_vote.cpp') +
        function_text(vote, 'bool Mat4dInvert(', 'camera_vote.cpp'),
        'nxr_matrix_table.inc': vote[vote.index('struct MatrixRegisters {'):
                                     vote.index('// 0 the table off (NXR_MATRIX_TABLE=0)')] +
        function_text(vote, 'const MatrixRegisters* MatrixRow(uint64_t hash) {', 'camera_vote.cpp') +
        function_text(vote, 'bool NamedMatrixAt(', 'camera_vote.cpp'),
        'bf_matrices.inc': (nxr / 'bf_matrices.inc').read_text(encoding='utf-8'),
        'nxr_moments_fog.inc': block_text(renderer, '  if ((g_fog_ready || g_sky_late) && c.programs[1]) {',
                                          'renderer.cpp'),
        'nxr_moments_effects.inc': block_text(
            renderer, '  if (g_temporal && g_scene_view && c.programs[1] && REXCVAR_GET(native_x_renderer_reactive_mask) &&'
            '\n      REXCVAR_GET(native_x_renderer_reactive_before_effects)) {', 'renderer.cpp'),
        'nxr_moments_clear.inc': function_text(renderer, 'void FogBeforeDepthClear(const HostTarget* target) {',
                                               'renderer.cpp'),
        'nxr_gtao.inc': function_text(gtao, 'void Planes(float a, float b, float& near_plane, float& far_plane) {',
                                      'gtao.cpp') +
        function_text(gtao, 'float GtaoProjection::near_plane() const {', 'gtao.cpp') +
        function_text(gtao, 'float GtaoProjection::far_plane() const {', 'gtao.cpp') +
        function_text(gtao, 'bool GtaoProjection::valid() const {', 'gtao.cpp') +
        function_text(gtao, 'bool GtaoProjection::FromMatrix(const Mat4d& m, GtaoProjection& out) {', 'gtao.cpp'),
        'nxr_scope_mask.inc': function_text(draw, 'bool IsScopeMask(uint64_t vs, uint64_t ps) {', 'draw.cpp'),
        'nxr_sea.inc': member_text(draw_h, 'static bool IsSeaShader(uint64_t ps) {', 'draw.h'),
        'nxr_weapon.inc': function_text(draw, 'void DrawPath::ClassifyWeapon(', 'draw.cpp').replace(
            'void DrawPath::ClassifyWeapon(', 'void WeaponRef::ClassifyWeapon(', 1),
    }
    for name, text in files.items():
        (out / name).write_text(head + text, encoding='utf-8')


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--rounds', type=int, default=20000)
    parser.add_argument('--seed', type=int, action='append')
    args = parser.parse_args()

    reborn = Path(bflib.main_root()) / 'local' / 'reborn-0814'
    nxr = reborn / NXR
    if not (nxr / 'camera_vote.cpp').exists():
        sys.exit('run.py: NativeXRenderer is not in %s' % reborn)
    out = ROOT / 'build' / 'T-0209' / 'frame_test'
    out.mkdir(parents=True, exist_ok=True)
    write_incs(nxr, out)
    cxx = clang()
    ours = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-Wno-missing-field-initializers']
    theirs = ['-std=c++20', '-O2', '-w', '-I' + str(out), '-I' + str(HERE)]
    objects = []
    for name in ('nxr_classes', 'nxr_moments'):
        obj = out / (name + '.o')
        compile_one(cxx, HERE / (name + '.cc'), obj, theirs)
        objects.append(obj)
    resources = ROOT / 'port' / 'renderer' / 'resources' / 'src'
    features = HERE.parents[1]
    sources = [resources / n for n in RESOURCES] + [features / 'frame' / 'frame_points.cpp', HERE.parent / 'frame.cpp',
                                                    features / 'api' / 'api.cpp', HERE / 'test_frame.cpp']
    for source in sources:
        obj = out / ('ours_' + source.name.replace('.cpp', '.o'))
        compile_one(cxx, source, obj, ours)
        objects.append(obj)
    exe = out / ('test_frame' + ('.exe' if os.name == 'nt' else ''))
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
