"""The land of the Isle of Arran, packed for the program: its heights and what its ground is made of (docs/r2d/arran.md).

  python -I port/reborn/data/arran/make_land.py FOLDER [folder to write into]

FOLDER holds
  land.npz   h: 2048 x 2048 heights in metres over the sea, one each metre, the first row in the north, the first column in the west.
             The place of a height is its column - 1024 (east) and its row - 1024 (south).
             td: how far the nearest trench is, in metres. No blast cuts the ground there. cr: how far the nearest crater's middle, in its radii.
  kind.npz   w: 9 x 2048 x 2048, how much of each kind lies in a square metre, 255 in all; names: grass, dry, heather, rock, sand, mud, burnt,
             stones, path.
  burns.json (may be missing) the burns, [{"way": [[x, y], ..]}, ..], metres east and north of the middle: their beds are painted.

All of it is our own work: the land is made of open data of Scotland (the credits name them) and shaped for play. Nothing of the game goes in.

It writes land.pack (gzip: u32 'LAND', u32 version, u32 number of parts, then each: four letters, u32 size, its bytes) and land.h, whose
text changes with the pack, so the program is built again. The same files give the same bytes. It needs numpy and scipy.

Parts:
  HITE  the heights in the game's own steps (1000 m / 65535) from the height 0 of the level, where the sea is at 215 m: each as what is
        missing to (left + above - left above), its sign in the lowest bit; all low bytes, then all high bytes
  ONE_  how much of the first painted kind lies there, a byte each metre, sixteen steps
  TWO_  the same of the second: earth, gravel, and the stones that lie where rock is not steep
  DEEP  how deep a blast may cut, a byte each metre, 0 not at all, 255 as deep as it does, sixteen steps
  GROW  what grows in each patch of 16 m, 128 x 128 bytes: a number in paint_land.GROWTH
  STEP  what the steps of TONE stand for: u16 each, sixteenths of a screen's 255 steps, each step as much lighter than the one before
  TONE  how light the ground is, each metre, one of those steps (paint_land.py), as what is missing to a guess from its neighbours
  HUE1  how much redder than that it is, each 2 m, in 64ths of how light it is, 64 for none; HUE2 how much bluer
  TRKN  how the earth leans on roads, tracks and paths (make_tracks.py), TRKD how pale it is, TRKM how much of it there is: u32 how it is
        packed, width, height, how many sizes, then the bytes as a level has them
"""
import hashlib
import os
import struct
import sys
import zlib

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import make_tracks  # noqa: E402
import paint_land  # noqa: E402

N, PATCH = 2048, 16
FULL = .28  # the brightest the picture can say: the makers of the level count with it (arran_programs.inc)
UNIT, SEA = 1000 / 65535, 215.0
VERSION = 3


def packed_heights(h):
    """the heights as the pack has them"""
    q = np.clip(np.rint((h.astype(np.float64) + SEA) / UNIT), 0, 65535).astype(np.int64)
    wide = np.zeros((N + 1, N + 1), np.int64)
    wide[1:, 1:] = q
    left = (wide[1:, 1:] - (wide[1:, :-1] + wide[:-1, 1:] - wide[:-1, :-1])) & 0xFFFF
    left = np.where(left < 32768, left, left - 65536)
    zig = np.where(left >= 0, left * 2, -left * 2 - 1).astype(np.uint16)
    return (zig & 255).astype(np.uint8).tobytes() + (zig >> 8).astype(np.uint8).tobytes(), q


def sixteen(v):
    """0 to 1 as a byte of sixteen steps"""
    return (np.rint(np.clip(v, 0, 1) * 15) * 17).astype(np.uint8).tobytes()


def guessed(q):
    """each value as what is missing to the middle one of left, above and left + above - left above"""
    wide = np.zeros((q.shape[0] + 1, q.shape[1] + 1), np.int32)
    wide[1:, 1:] = q
    a, b, c = wide[1:, :-1], wide[:-1, 1:], wide[:-1, :-1]
    d = q - np.where(c >= np.maximum(a, b), np.minimum(a, b), np.where(c <= np.minimum(a, b), np.maximum(a, b), a + b - c))
    return np.where(d >= 0, 2 * d, -2 * d - 1).astype(np.uint8).tobytes()


def packed_colours(colour):
    s = paint_land.screen(colour / FULL)
    tone = (5 * s[..., 0] + 9 * s[..., 1] + 2 * s[..., 2]) / 16
    steps, least = 96, .08
    q = np.clip(np.rint(np.log(np.maximum(tone, least) / least) / np.log(1 / least) * (steps - 1)), 0, steps - 1).astype(np.int32)
    means = np.rint(least ** (1 - np.arange(steps) / (steps - 1)) * 255 * 16).astype(np.uint16)
    hue = [np.rint(((s[..., k] - tone) / np.maximum(tone, least)).reshape(N // 2, 2, N // 2, 2).mean((1, 3)) * 64).astype(np.int32) + 64 for k in (0, 2)]
    return [(b'STEP', means.astype('>u2').tobytes()), (b'TONE', guessed(q))] + [(n, guessed(np.clip(v, 0, 127))) for n, v in zip((b'HUE1', b'HUE2'), hue)]


def soft(v, a, b):
    t = np.clip((v - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


def main():
    source = sys.argv[1]
    out = sys.argv[2] if len(sys.argv) > 2 else os.path.dirname(os.path.abspath(__file__))
    flowers = os.path.join(source, 'flowers.npy')
    flowers = np.load(flowers) if os.path.exists(flowers) else None
    with np.load(os.path.join(source, 'land.npz')) as land, np.load(os.path.join(source, 'kind.npz')) as kind:
        h, trench = land['h'], land['td']
        burn = paint_land.burns(source, h)
        part = paint_land.kinds_of(land, kind, burn)
        colour, grows = paint_land.paint(land, part, burn), paint_land.growth(land, part, flowers)
        colour = paint_land.in_bloom(colour, part, grows)
    assert h.shape == (N, N), 'the land is not 2048 x 2048'
    heights, _ = packed_heights(h)
    dry_land = soft(h, -1.2, -.2)  # under water the game's own sea floor and our sand are enough
    first = part['sand'] * (1 - soft(-h, 5, 13))
    steep = np.degrees(np.arctan(np.hypot(*np.gradient(paint_land.gaussian_filter(h, 1)))))  # the ground's programs draw rock on slopes of 39 to 47 degrees and more (arran_programs.inc)
    second = (part['mud'] + part['burnt'] + part['path'] + part['stones'] + part['rock'] * (1 - soft(steep, 38, 44))) * dry_land
    second = np.maximum(second - .2, 0) / .8  # a trace of earth forbids no plants: in the game the least of it does
    parts = [(b'HITE', heights), (b'ONE_', sixteen(first)), (b'TWO_', sixteen(second)),
             (b'DEEP', sixteen(soft(trench, 6, 9) * (1 - soft(part['path'], .2, .6)))), (b'GROW', grows.tobytes())] + packed_colours(colour)
    for name, packed, (wide, high, sizes, data) in zip((b'TRKN', b'TRKD', b'TRKM'), (19, 0, 2), make_tracks.files()):
        parts.append((name, struct.pack('>IIII', packed, wide, high, sizes) + data))
    raw = struct.pack('>III', 0x4C414E44, VERSION, len(parts)) + b''.join(n + struct.pack('>I', len(b)) + b for n, b in parts)
    press = zlib.compressobj(9, zlib.DEFLATED, -15, 9)
    pack = b'\x1f\x8b\x08\0\0\0\0\0\x02\x0b' + press.compress(raw) + press.flush() + struct.pack('<II', zlib.crc32(raw), len(raw) & 0xFFFFFFFF)
    made = hashlib.sha256(pack).hexdigest()[:16]
    words = ('// Written by make_land.py with land.pack: the program is built again when the pack changes.\n#pragma once\n'
             '#define BF_ARRAN_LAND_MADE "%s"\n' % made)
    for name, text in (('land.pack', pack), ('land.h', words.encode('ascii'))):  # whole files only, whoever reads them meanwhile
        with open(os.path.join(out, name + '.new'), 'wb') as f:
            f.write(text)
        os.replace(os.path.join(out, name + '.new'), os.path.join(out, name))
    print('land.pack %d bytes (%d unpacked), %s' % (len(pack), len(raw), made))


if __name__ == '__main__':
    main()
