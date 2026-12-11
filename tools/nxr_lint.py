"""Rendering plan stage 0 step 7: checks a shipped pipeline set (data/shaders/5841097E.nxr) before a release.

  python -I tools/nxr_lint.py <5841097E.nxr> [--min-pipelines N]

Fails (exit 1) on: a file that does not parse, a state size other than the renderer's PipelineState (96 bytes), a
retired colour format, a record with shader pointers or padding that is not zero or a depth bias out of range, a
pipeline whose vertex shader has no translation in the file, two records the same once the device's variant bits are worked out
(D164, D265: the game would prepare one twice), or fewer pipelines than --min-pipelines (default 2000: an emptied
set). Prints the counts by MSAA setting and by depth format.
"""
import collections
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import shader_list as S  # noqa: E402

STATE_SIZE = 96
MOTION_PIXEL_HASH = (1 << 64) - 1  # storage.h's kMotionPixelHash


def lint(path, min_pipelines=2000):
    bad = []
    r = S.read_nxr(path)
    if r is None:
        return [f'{path}: not a NativeXRenderer storage file'], {}
    header, shaders, trans, pipes = r
    d = open(path, 'rb').read()
    state = struct.unpack_from('<I', d, 8)[0]
    if state != STATE_SIZE:
        bad.append(f'state size {state}, the renderer has {STATE_SIZE}')
    # The shipped file carries no shader code (the game files do): a pipeline's vertex shader must have a translation.
    vertex = {h for (t, h) in shaders if t == 0} | {struct.unpack_from('<Q', x, 2)[0] for x in trans if x[1] == 0}
    seen, same, retired, odd, no_vs = set(), 0, 0, 0, 0
    for x in pipes:
        st = x[33:]
        if any(st[0:16]) or any(st[47:52]) or any(st[92:96]):
            odd += 1
            continue
        bias, slope = struct.unpack_from('<if', st, 52)
        if not (abs(bias) < (1 << 24) and slope == slope and abs(slope) <= 64.0):
            odd += 1
            continue
        vh = struct.unpack_from('<Q', x, 1)[0]
        if vh not in vertex:
            no_vs += 1
        c = S.canonical_pipeline(x)
        if c is None:
            retired += 1
            continue
        if c in seen:
            same += 1
        seen.add(c)
    if retired:
        bad.append(f'{retired} pipelines with a retired colour format')
    if odd:
        bad.append(f'{odd} pipelines with pointers, padding or a bias that a stored record never has')
    if no_vs:
        bad.append(f'{no_vs} pipelines whose vertex shader has no translation in the file')
    if same:
        bad.append(f'{same} pipelines the same as another once the variant bits are worked out (D164, D265)')
    if len(pipes) < min_pipelines:
        bad.append(f'{len(pipes)} pipelines, fewer than {min_pipelines}')
    fields = [S.state_fields(x) for x in pipes]
    info = {'shaders': len(shaders), 'translations': len(trans), 'pipelines': len(pipes),
            'by_msaa': dict(sorted(collections.Counter(f['samples'] for f in fields).items())),
            'by_depth_format': dict(sorted(collections.Counter(f['dsv'] for f in fields).items())),
            'motion': sum(1 for x in pipes if struct.unpack_from('<Q', x, 17)[0] == MOTION_PIXEL_HASH)}
    return bad, info


def main():
    args = sys.argv[1:]
    min_p = 2000
    if '--min-pipelines' in args:
        i = args.index('--min-pipelines')
        min_p = int(args[i + 1])
        del args[i:i + 2]
    failed = False
    for p in args:
        bad, info = lint(p, min_p)
        print(p, info)
        for b in bad:
            print('  FAIL:', b)
        failed = failed or bool(bad)
    sys.exit(1 if failed else 0)


if __name__ == '__main__':
    main()
