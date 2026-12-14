"""The renderer's bad position lines in a game log, named by the game's own shader constant tables.

    python -I tools/bench/bad_positions.py <bf1943.log> [--game bf/assets] [--list bf/data/shaders/bf1943-shaders.list]

The bad position check (rendering plan stage 1b item 6) runs on vertex shaders that index their float constants
(bone palettes) and looks at every constant such a shader is sent, because an index could reach any of them; it
cannot tell which a draw really reads. Here each case (shader, register, bits) is named from the shader's constant
table (Direct3D's, in the game's shader resources; see tools/light_constants.py):

  inside  the register lies in an array the shader declares (boneMatrices, boneVectors, constants, ...): a draw reads
          it whenever a vertex's index points there: a real source of bad positions, looked into before a release;
  outside the register lies past every constant the shader declares: only a vertex index beyond its bones would read
          it; another shader's data left in the register file (5 Dec 2026: c205 = 0, 800, 1, NaN, the 17th of the
          resolve-vertex effect 74C2EE64's 'constants', flagged in skinned shaders whose bones end at c196). Before the aim matrix fix the eye position with a NaN w
          was inside: cameraPos (c16) and the last bone row, boneMatrices[179] (c197);
  unused  a known case whose bad words the shader never reads (KNOWN below, each checked in the translated shader);
  unnamed the shader is not in the list, or its table was not found.

Exit status 1 when there is an "inside" case (release item 10.7, RELEASES.md), else 0. Hashes and register numbers
only: no shader code is printed.
"""
import argparse
import collections
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..'))
import fbrb_extract  # noqa: E402
from light_constants import constant_table  # noqa: E402

# (shader, register): the components it reads, checked in its translated SPIR-V (NXR_DUMP_SPIRV, spirv-dis). A case
# whose bad words all lie in other components is "unused".
KNOWN = {
    # The smoke and dust particles (D140): constants[17] = c205 = (0, 800, 1, w), read as .x, .y and .z only (5 Dec
    # 2026, runs/r0410/spv19); the game leaves its w unwritten, the default NaN at times (explosions).
    (0x74C2EE64938F7712, 205): (0, 1, 2),
}

LINE = re.compile(r'bad positions: vertex shader ([0-9A-F]{16}) c(\d+) = \([^;]*; bits ([0-9A-F]{8} [0-9A-F]{8} '
                  r'[0-9A-F]{8} [0-9A-F]{8})\)[^(]*\((\d+) times for this shader\)(?:; written from (.*))?$')


def tables(hashes, game, listing):
    """{hash: {name: (register set, register, count)}} for the vertex shaders in `hashes` that the list has."""
    out, archives = {}, {}
    for line in open(listing):
        p = line.split()
        if len(p) < 7 or p[0].startswith('#') or p[3] != 'fbrb' or p[1] != 'v':
            continue
        h = int(p[0], 16)
        if h not in hashes or h in out:
            continue
        if p[4] not in archives:
            _, entries, data = fbrb_extract.read(os.path.join(game, p[4]))
            archives[p[4]] = ({e['name']: e for e in entries}, data)
        entries, data = archives[p[4]]
        e = entries.get(p[5])
        if e is None:
            continue
        t = constant_table(data[e['offset']:e['offset'] + e['size']], int(p[6]), False)
        if t is not None:
            out[h] = t
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('log')
    ap.add_argument('--game', default=os.path.join(HERE, '..', '..', 'bf', 'assets'))
    ap.add_argument('--list', default=os.path.join(HERE, '..', '..', 'bf', 'data', 'shaders', 'bf1943-shaders.list'))
    a = ap.parse_args()
    cases = collections.OrderedDict()  # (hash, register, bits) -> [lines, most times, sources]
    for line in open(a.log, encoding='utf-8', errors='replace'):
        m = LINE.search(line)
        if not m:
            continue
        key = (int(m.group(1), 16), int(m.group(2)), m.group(3))
        c = cases.setdefault(key, [0, 0, set()])
        c[0] += 1
        c[1] = max(c[1], int(m.group(4)))
        c[2].add('?' if m.group(5) is None else 'ring' if 'command ring' in m.group(5) else 'memory')
    if not cases:
        print('%s: no bad position lines' % a.log)
        return 0
    named = tables({k[0] for k in cases}, a.game, a.list)
    kinds = collections.Counter()
    for (h, reg, bits), (lines, most, sources) in cases.items():
        t = named.get(h)
        words = [int(w, 16) for w in bits.split()]
        bad = [i for i, w in enumerate(words) if (w & 0x7FFFFFFF) in (0x7F800000, 0x7FC00000)]
        if (h, reg) in KNOWN and not set(bad) & set(KNOWN[(h, reg)]):
            kind, where = 'unused', 'its bad word(s) %s never read (it reads %s)' % (
                ','.join('xyzw'[i] for i in bad), ','.join('xyzw'[i] for i in KNOWN[(h, reg)]))
        elif t is None:
            kind, where = 'unnamed', ''
        else:
            hit = [(n, r, cnt) for n, (rs, r, cnt) in t.items() if rs == 2 and r <= reg < r + cnt]
            if hit:
                n, r, cnt = hit[0]
                kind, where = 'inside', '%s[%d] (c%d..c%d)' % (n, reg - r, r, r + cnt - 1)
            else:
                last = max((r + cnt - 1 for _, (rs, r, cnt) in t.items() if rs == 2), default=-1)
                kind, where = 'outside', 'past every declared constant (the last is c%d)' % last
        kinds[kind] += 1
        print('%-7s VS %016X c%-3d bits %s  %s; %d line(s), up to %d times; from the %s' %
              (kind, h, reg, bits, where, lines, most, ' and '.join(sorted(sources))))
    print('SUMMARY %s: %d case(s): %d inside a declared array, %d outside, %d unused, %d unnamed' %
          (a.log, len(cases), kinds['inside'], kinds['outside'], kinds['unused'], kinds['unnamed']))
    return 1 if kinds['inside'] else 0


if __name__ == '__main__':
    sys.exit(main())
