"""The M-COM Station of Rush, packed for the program: its model, its pictures and its collision (docs/r2d/rush.md).

  python -I port/reborn/data/rush/make_station.py FOLDER [folder to write into]

FOLDER holds the finished files of the model, at any depth, found by their names:
  Station_Mesh.res, Station_Mesh_lod0_data.res and so on, Station_Mesh_lod0_Soot.res and so on    the crate
  Station_Glass_Mesh.res and so on                                                                the glasses of its lamps
  Station_Charge_Mesh.res and so on                                                               the charge that lies on it when it is armed
  Station_Wreck_Mesh.res and so on                                                                what is left of it
  Station_C.res, Station_N.res, Station_S.res, Station_M.res                                      the pictures
  Station_J.res                                                                                   Station_C with Japanese words
  shapes.json   {"Station": {"h": boxes, "e": boxes}, "Station_Glass": {...}, .., "lamps": [[x, y, z], ...]}
    h: what soldiers, vehicles and grenades meet. e: what bullets meet. A box is [[x, y, z], [x, y, z]], its two corners.
    Instead of boxes also {"points": [[x, y, z], ...], "triangles": [[a, b, c], ...]}. The lamps: the middle of the large glass on the
    lid, of the small one and of the one at the antenna's tip, in the model's own metres.

All of it is our own work: nothing of the game goes in. What the station takes from the game (the outer form of its files and
the programs that draw it) is made on the player's PC from the player's own files (port/reborn/src/rush_station_level.cpp).

It writes station.pack (gzip: u32 number of files, then each: name, type, u32 size, bytes) and station.h, whose text changes with
the pack, so the program is built again. The same files give the same bytes."""
import hashlib
import json
import math
import os
import re
import struct
import sys
import zlib

OBJECTS = ('Station', 'Station_Glass', 'Station_Charge', 'Station_Wreck')
DIR = 'Objects/Rush/Station/'
MARGIN = .01
KINDS = (('_Mesh.res', 'RigidMeshSet'), ('_data.res', 'MeshData'), ('_Soot.res', 'SootMesh'))


def triangles_of(boxes):
    """points and triangles of boxes, all sides outwards"""
    points, triangles = [], []
    for lo, hi in boxes:
        assert all(a < b for a, b in zip(lo, hi)), 'a box is inside out: %s %s' % (lo, hi)
        n = len(points)
        points += [[(lo, hi)[k >> q & 1][q] for q in range(3)] for k in range(8)]
        for a, b, c, d in ((0, 4, 6, 2), (1, 3, 7, 5), (0, 1, 5, 4), (2, 6, 7, 3), (0, 2, 3, 1), (4, 5, 7, 6)):
            triangles += [[n + a, n + b, n + c], [n + a, n + c, n + d]]
    return points, triangles


class Tree:
    """Havok's small code over the boxes of triangles ("MOPP"), as Mopp in include/bf/reborn/game/large_physics.h makes it, with
    short numbers. parts: (number, lowest corner, highest corner)"""

    def __init__(self, parts, at, scale):
        self.parts, self.at, self.scale = list(parts), at, scale

    def box(self, a, b):
        lo = [min(math.floor((p[1][q] - self.at[q]) * self.scale) for p in self.parts[a:b]) for q in range(3)]
        hi = [max(math.ceil((p[2][q] - self.at[q]) * self.scale) for p in self.parts[a:b]) for q in range(3)]
        return lo, hi

    @staticmethod
    def down(v, base, s):
        return max(0, min(255, (v - base) >> s))

    @staticmethod
    def up(v, base, s):
        return max(0, min(255, (v - base + (1 << s) - 1) >> s))

    def make(self, a, b, base=(0, 0, 0), s=16):
        out = bytearray()
        lo, hi = self.box(a, b)
        if b - a > 1 or s == 16:
            for k in range(4, 1 if b - a > 3 else 3, -1):  # closer: the same byte for a smaller step
                if s - k < 8:
                    continue
                step, to, fits = [], [], True
                for q in range(3):
                    c = max(0, (lo[q] - base[q] - (1 << (s - k))) >> s)
                    step.append(c & 255)
                    to.append(base[q] + (c << s))
                    fits &= c < 256 and hi[q] <= to[q] + (254 << (s - k))
                if fits:
                    out += bytes([k] + step)
                    base, s = tuple(to), s - k
                    break
        if b - a == 1:
            for q in (0, 2, 1):
                out += bytes([0x26 + q, self.down(lo[q], base[q], s), self.up(hi[q], base[q], s)])
            k = self.parts[a][0]
            return bytes(out + (bytes([0x30 + k]) if k < 32 else bytes([0x50, k]) if k < 256 else bytes([0x51, k >> 8, k & 255])))
        middle = [[p[1][q] + p[2][q] for p in self.parts[a:b]] for q in range(3)]
        axis = max(range(3), key=lambda q: max(middle[q]) - min(middle[q]))
        half = (a + b) // 2
        self.parts[a:b] = sorted(self.parts[a:b], key=lambda p: (p[1][axis] + p[2][axis], p[0]))
        first, second = self.up(self.box(a, half)[1][axis], base[axis], s), self.down(self.box(half, b)[0][axis], base[axis], s)
        left, right = self.make(a, half, base, s), self.make(half, b, base, s)
        if len(left) < 256:
            out += bytes([0x10 + axis, first, second, len(left)])
        else:
            out += bytes([0x23 + axis, first, second, 0, 0, len(left) >> 8, len(left) & 255])
        return bytes(out + left + right)


def shape(what):
    """a body's surface: numbers, points, triangles and the tree that finds them"""
    points, triangles = (what['points'], what['triangles']) if isinstance(what, dict) else triangles_of(what)
    points = [struct.unpack('>3f', struct.pack('>3f', *p)) for p in points]  # as they are stored
    assert 4 <= len(points) < 65536 and 4 <= len(triangles) < 65536 and all(0 <= k < len(points) for t in triangles for k in t)
    volume = 0
    for a, b, c in ([points[k] for k in t] for t in triangles):
        volume += a[0] * (b[1] * c[2] - b[2] * c[1]) + a[1] * (b[2] * c[0] - b[0] * c[2]) + a[2] * (b[0] * c[1] - b[1] * c[0])
    assert volume > 0, 'the surface is inside out'
    lo, hi = [min(p[q] for p in points) for q in range(3)], [max(p[q] for p in points) for q in range(3)]
    at = [v - MARGIN for v in lo]
    scale = 254 * 65536 / max(b + MARGIN - a for a, b in zip(at, hi))
    parts = [(k, [min(points[i][q] for i in t) - MARGIN for q in range(3)], [max(points[i][q] for i in t) + MARGIN for q in range(3)]) for k, t in enumerate(triangles)]
    code = Tree(parts, at, scale).make(0, len(parts))
    far = max(math.sqrt(sum(v * v for v in p)) for p in points) * 1.12
    out = struct.pack('>11f3I', *at, scale, *lo, *hi, far, len(points), len(triangles), len(code))
    return out + b''.join(struct.pack('>3f', *p) for p in points) + b''.join(struct.pack('>3H', *t) for t in triangles) + code


def difference(old, new):
    """what makes `new` out of `old`, two pictures of one size: u32 number of pieces, then each: u32 where, u32 how long, bytes"""
    assert len(old) == len(new), 'the two pictures have different sizes'
    pieces, step = [], 16
    for at in range(0, len(new), step):
        if old[at:at + step] != new[at:at + step]:
            if pieces and pieces[-1][1] == at:
                pieces[-1][1] = min(at + step, len(new))
            else:
                pieces.append([at, min(at + step, len(new))])
    return struct.pack('>I', len(pieces)) + b''.join(struct.pack('>II', a, b - a) + new[a:b] for a, b in pieces)


def main():
    folder, out = sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else os.path.dirname(os.path.abspath(__file__))
    found = {}
    for root, _, names in os.walk(folder):
        for name in names:
            assert name not in found or not name.startswith('Station'), 'twice in the folder: ' + name
            found[name] = os.path.join(root, name)

    def read(name):
        if name not in found:
            raise SystemExit('%s is not in %s' % (name, folder))
        with open(found[name], 'rb') as inp:
            return inp.read()

    files = []
    for one in OBJECTS:
        mine = sorted(n for n in found if re.fullmatch(one + r'_Mesh(_lod\d_(data|Soot))?\.res', n))
        levels = sum(n.endswith('_data.res') for n in mine)
        assert levels and len(mine) == 1 + 2 * levels, 'the files of %s: %s' % (one, mine)
        files += [(DIR + n, next(t for end, t in KINDS if n.endswith(end)), read(n)) for n in mine]
    files += [(DIR + 'Textures/Station_%s.res' % c, 'XenonTexture', read('Station_%s.res' % c)) for c in 'CNSM']
    files.append(('Station/japanese', 'difference', difference(read('Station_C.res'), read('Station_J.res'))))
    shapes = json.loads(read('shapes.json'))
    for one in OBJECTS:
        files += [(one + '/' + body, 'shape', shape(shapes[one][body])) for body in 'he']
    lamps = shapes['lamps']
    assert len(lamps) == 3 and all(len(p) == 3 for p in lamps), 'three lamps'
    files.append(('Station/lamps', 'lamps', b''.join(struct.pack('>3f', *p) for p in lamps)))
    raw = struct.pack('>I', len(files)) + b''.join(n.encode() + b'\0' + t.encode() + b'\0' + struct.pack('>I', len(b)) + b for n, t, b in files)
    packer = zlib.compressobj(9, zlib.DEFLATED, -15)
    body = packer.compress(raw) + packer.flush()
    pack = b'\x1f\x8b\x08\0\0\0\0\0\x02\x0b' + body + struct.pack('<II', zlib.crc32(raw), len(raw))
    with open(os.path.join(out, 'station.pack'), 'wb') as f:
        f.write(pack)
    with open(os.path.join(out, 'station.h'), 'w', encoding='utf-8', newline='\n') as f:
        f.write('// Written by make_station.py with station.pack: the program is built again when the pack changes.\n#pragma once\n'
                '#define BF_RUSH_STATION_MADE "%s"\n' % hashlib.sha256(pack).hexdigest()[:16])
    for n, t, b in files:
        print('  %-52s %-14s %8d' % (n, t, len(b)))
    print('station.pack: %d files, %d bytes, unpacked %d' % (len(files), len(pack), len(raw)))


if __name__ == '__main__':
    main()
