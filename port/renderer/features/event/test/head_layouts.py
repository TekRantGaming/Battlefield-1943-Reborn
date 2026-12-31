#!/usr/bin/env python3
"""Where the game's vertex shaders with bones have a vertex's position, bones and weights: ../head_layouts.inc.

    python -I port/renderer/features/event/test/head_layouts.py [LIST] [--write]

A soldier's head and kit are read from the game's memory (hats.cpp), and the original finds a vertex's layout in the
microcode of whatever shader draws it. Ours has a table. This script makes the table out of a stored list of pipelines
(LIST, a file 5841097E.pipelines; without it the newest of local/r2d/builds): each vertex shader whose bones begin at c17,
where the heads are read, by ../../game/matrices.inc. It says whether the table in the tree is the same; --write writes it.
Exit code 0 when it is the same or was written.
"""
import argparse
import glob
import os
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
TABLE = os.path.join(HERE, '..', 'head_layouts.inc')
MATRICES = os.path.join(HERE, '..', '..', 'game', 'matrices.inc')
LISTS = os.path.join(HERE, *['..'] * 7, 'local', 'r2d', 'builds', '*', 'bench-cache', 'renderer', '5841097E.pipelines')
BONES = 17  # hats.cpp: a bone's rows are c[17 + step * bone] and the two after
HALVES, FLOATS, BYTES = 32, 57, 6  # the vertex formats 16_16_16_16_FLOAT, 32_32_32_FLOAT and 8_8_8_8


def bits(word, first, count):
    return word >> first & ((1 << count) - 1)


def vertex_shaders(path):
    """{hash: its microcode's words} of a stored list (port/renderer/shaders/storage_reader.h)."""
    with open(path, 'rb') as f:
        data = f.read()
    at, found = 16, {}
    while at < len(data):
        tag = data[at:at + 1]
        at += 1
        if tag == b'S':
            kind, words, name = struct.unpack_from('<BIQ', data, at)
            at += 13
            if kind == 0:
                found[name] = struct.unpack_from('>%dI' % words, data, at)
            at += 4 * words
        elif tag in (b'T', b'P'):
            at += 17 if tag == b'T' else 128
        else:
            raise SystemExit(f'{path}: no such record at {at - 1}')
    return found


def vertex_fetches(words):
    """[(fetch constant, bytes a vertex, format, offset in bytes)] in the program's order (translate/microcode.cpp)."""
    execs, pairs, first = [], 0, None
    while first is None or pairs < first:  # two instructions of the flow in three words, up to the first place they name
        a, b, c = words[pairs * 3:pairs * 3 + 3]
        for low, high in ((a, b & 0xFFFF), (b >> 16 | c << 16 & 0xFFFFFFFF, c >> 16)):
            if bits(high, 12, 4) in (1, 2, 3, 4, 5, 6, 13, 14) and bits(low, 12, 3):
                execs.append((bits(low, 0, 12), bits(low, 12, 3), bits(low, 16, 12)))
                first = min(first or 1 << 12, execs[-1][0])
        pairs += 1
    found, full = [], None
    for place, count, sequence in execs:
        for i in range(count):
            one = words[(place + i) * 3:(place + i) * 3 + 3]
            if not sequence >> 2 * i & 1 or bits(one[0], 0, 5):  # not a fetch, or one of a texture
                continue
            full = full if bits(one[1], 30, 1) else one  # a small one takes its address from the full one before it
            found.append((bits(full[0], 20, 5) * 3 + bits(full[0], 25, 2), 4 * bits(full[2], 0, 8), bits(one[1], 16, 6),
                          4 * bits(one[2], 8, 23)))
    return found


def rows(path):
    with open(MATRICES, encoding='utf-8') as f:
        bones = {int(name, 16): int(first) for name, first in re.findall(r'\{0x([0-9A-F]+)ull, \d+, \d+, \d+, (\d+)\}', f.read())}
    out, shaders = [], vertex_shaders(path)
    for name in sorted(shaders):
        fetches = vertex_fetches(shaders[name]) if bones.get(name) == BONES else []
        stream = [f for f in fetches if f[0] == fetches[0][0]]
        position = next((f for f in stream if f[2] in (HALVES, FLOATS)), None)
        of_bones = [f[3] for f in stream if f[2] == BYTES]
        if position and of_bones:
            if position[3]:
                raise SystemExit(f'{name:016X}: its position is not at 0')
            out.append('{0x%016Xull, %d, %d, %d, %s},' % (name, position[1], of_bones[0], (of_bones + [-1])[1],
                                                          'true' if position[2] == HALVES else 'false'))
    return out, sorted(n for n, first in bones.items() if first == BONES and n not in shaders)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('list', nargs='?', default='')
    p.add_argument('--write', action='store_true')
    a = p.parse_args()
    path = a.list or max(glob.glob(LISTS), key=os.path.getmtime, default='')
    if not path:
        raise SystemExit('no stored list of pipelines')
    made, missing = rows(path)
    print(f'{len(made)} vertex shaders with bones from c{BONES} on in {os.path.abspath(path)}')
    if missing:
        print('in matrices.inc and not in the list: ' + ' '.join('%016X' % n for n in missing))
    text = '\n'.join(made) + '\n'
    if a.write:
        with open(TABLE, 'w', encoding='utf-8', newline='\n') as f:
            f.write(text)
        return 0
    with open(TABLE, encoding='utf-8') as f:
        same = f.read() == text
    print('head_layouts.inc: ' + ('the same' if same else 'NOT THE SAME'))
    return 0 if same else 1


if __name__ == '__main__':
    sys.exit(main())
