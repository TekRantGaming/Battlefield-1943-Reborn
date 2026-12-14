"""Wake Island Frozen's ice (docs/CHRISTMAS-FROZEN.md; TekRantGaming, 13 Dec 2026): the lagoon's frozen area, measured
from TekRantGaming's marked picture against Wake Island's own ground, written as the C++ table
bf/src/xmas_frozen_area.inc (which heightfield samples are ice).

    python -I tools/xmas_frozen/area.py <game root> <marked picture> [--inc out.inc] [--png out.png] [--fit]

The picture is the game's overview of Wake Island with the area outlined in red ("all ice in red area"); it is
TekRantGaming's, not in the repository. Each step:

1. The picture onto the world: x = AX + BX u, z = AZ + BZ v for its pixel (u, v). Found by --fit (the picture's land
   against the heightfield's land over 214.5 m, best overlap: 82 %; 0.744 m a pixel, mirrored on both axes as the
   game's overview is drawn) and kept below, so the table does not change with the search.
2. Inside the red line: the line thickened 4 pixels (it has small gaps), filled from the lagoon's middle.
3. Ice = the heightfield samples inside that are under the ice's top (kIceTop, 215.4 m: the sea is at 215.0; 40 cm over it so the water never shows through far off).
4. The line is drawn by hand a little off the beaches in places (up to 30 m out from the north east arm). Along the
   shores the ice goes on to the beach: water outside the line within 30 m of it, in gaps narrower than 50 m between
   the line and the land (a closing of line and land), reached from the ice. Not across the jagged east part of the
   line (the ice's edge on the open sea), which stays where it is drawn.
5. The east edge made natural at a smaller scale than the hand's: moved by up to 2.5 m by two octaves of fixed value
   noise along it (the line's own jags, 10 to 20 m, are kept).
6. Specks under 40 m2 dropped, holes in the ice (water ringed by ice alone) filled.

The heightfield (terrain-00.fbrb, Wake_island_s.Heightfield-000.res): a box of six big endian floats from byte 0
(-1024, 0, -1024, 1024, 1000, 1024), then 2048 x 2048 big endian u16 heights from byte 49, rows z and cells x; a
sample (r, c) stands at x = -1024 + c * 2048 / 2047, z = -1024 + r * 2048 / 2047 (as custom_maps.cpp reads it).
"""
import argparse
import os
import struct
import sys
from collections import deque

import numpy as np
from scipy import ndimage

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import fbrb_extract  # noqa: E402

SEA = 215.0
ICE_TOP = 215.4
SIDE = 2048
# The picture onto the world (step 1, --fit on 13 Dec 2026).
AX, BX, AZ, BZ = 505.6077, -0.744, 320.913, -0.744
# A point in the lagoon's middle, in the picture (step 2's fill starts there).
SEED_UV = (600, 400)
# The jagged east part of the line, in the picture: from where it leaves the north east arm to the south east island.
JAG_U, JAG_V = (735, 870), (535, 705)


def heights(game_root):
    _, entries, data = fbrb_extract.read(os.path.join(game_root, 'dist', 'xenon', 'levels', 'wake_island_s',
                                                      'terrain-00.fbrb'))
    e = [e for e in entries if e['name'].lower().endswith('.heightfield-000.res')][0]
    b = data[e['offset']:e['offset'] + e['size']]
    box = struct.unpack('>6f', b[:24])
    h = np.frombuffer(b[49:49 + SIDE * SIDE * 2], dtype='>u2').astype(np.float64).reshape(SIDE, SIDE)
    return box, box[1] + h / 65535.0 * (box[4] - box[1])


def disk(r):
    y, x = np.mgrid[-r:r + 1, -r:r + 1]
    return x * x + y * y <= r * r


def picture(path):
    from PIL import Image
    p = np.asarray(Image.open(path).convert('RGB')).astype(int)
    return p[..., 0], p[..., 1], p[..., 2]


def fit(R, G, B, y):
    """Step 1: the picture's land (not blue, not the red line) against the ground over 214.5 m."""
    red = (R > 170) & (G < 90) & (B < 90)
    land_p = (R - B > -10) & ~red & ~((R > 120) & (G < 100))
    land_p[1000:, :] = False  # (the carriers)
    land_p[:, 1250:] = False
    land_t = y >= 214.5
    vv, uu = np.mgrid[0:1000:4, 0:1250:4]
    vv, uu = vv.ravel(), uu.ravel()
    lab = land_p[vv, uu]

    def score(ax, bx, az, bz):
        c = np.clip(np.round(ax + bx * uu + 1024).astype(int), 0, SIDE - 1)
        r = np.clip(np.round(az + bz * vv + 1024).astype(int), 0, SIDE - 1)
        t = land_t[r, c]
        return (t & lab).sum() / max((t | lab).sum(), 1)

    pv, pu = np.nonzero(land_p)
    tr, tc = np.nonzero(land_t)
    best = (0, None)
    for sx in (-1, 1):
        for sz in (-1, 1):
            for s in np.arange(0.6, 1.2, 0.01):
                bx, bz = sx * s, sz * s
                cand = (tc.mean() - 1024 - bx * pu.mean(), bx, tr.mean() - 1024 - bz * pv.mean(), bz)
                sc = score(*cand)
                if sc > best[0]:
                    best = (sc, cand)
    sc0, (ax, bx, az, bz) = best
    for step, sstep in ((20, 0.02), (8, 0.01), (3, 0.004), (1, 0.002)):
        better = True
        while better:
            better = False
            for d in [(a, b, c, e) for a in (-step, 0, step) for c in (-step, 0, step) for b in (-sstep, 0, sstep)
                      for e in (-sstep, 0, sstep)]:
                cand = (ax + d[0], bx + d[1] * np.sign(bx), az + d[2], bz + d[3] * np.sign(bz))
                sc = score(*cand)
                if sc > sc0 + 1e-6:
                    sc0, (ax, bx, az, bz), better = sc, cand, True
    return sc0, (ax, bx, az, bz)


def value_noise(x, z, cell, seed):
    """Fixed smooth value noise in [-1, 1] at world (x, z), on a grid of `cell` metres."""
    gx, gz = np.floor(x / cell).astype(np.int64), np.floor(z / cell).astype(np.int64)
    fx, fz = x / cell - gx, z / cell - gz

    def h(i, j):
        n = (i * 374761393 + j * 668265263 + seed * 1442695041) & 0xFFFFFFFF
        n = ((n ^ (n >> 13)) * 1274126177) & 0xFFFFFFFF
        return ((n ^ (n >> 16)) & 0xFFFF) / 32767.5 - 1.0

    sx, sz = fx * fx * (3 - 2 * fx), fz * fz * (3 - 2 * fz)
    a = h(gx, gz) * (1 - sx) + h(gx + 1, gz) * sx
    b = h(gx, gz + 1) * (1 - sx) + h(gx + 1, gz + 1) * sx
    return a * (1 - sz) + b * sz


def area(R, G, B, y):
    H, W = R.shape
    red = (R > 150) & (G < 110) & (B < 110) & (R - G > 60)
    wall = ndimage.binary_dilation(red, disk(4))
    inside = np.zeros_like(wall)
    q = deque([SEED_UV[::-1]])
    inside[SEED_UV[1], SEED_UV[0]] = True
    while q:
        v, u = q.popleft()
        for dv, du in ((1, 0), (-1, 0), (0, 1), (0, -1)):
            vv, uu = v + dv, u + du
            if 0 <= vv < H and 0 <= uu < W and not inside[vv, uu] and not wall[vv, uu]:
                inside[vv, uu] = True
                q.append((vv, uu))
    if inside[0].any() or inside[-1].any() or inside[:, 0].any() or inside[:, -1].any():
        raise SystemExit('the red line is not closed (the fill reached the picture\'s edge)')
    inside |= wall
    # Each heightfield sample's place in the picture.
    k = np.arange(SIDE) * 2048.0 / 2047.0 - 1024.0
    zz, xx = np.meshgrid(k, k, indexing='ij')
    u = np.round((xx - AX) / BX).astype(int)
    v = np.round((zz - AZ) / BZ).astype(int)
    ok = (u >= 0) & (u < W) & (v >= 0) & (v < H)

    def to_world(m):
        w = np.zeros((SIDE, SIDE), bool)
        w[ok] = m[v[ok], u[ok]]
        return w

    inw = to_world(inside)
    uu_, vv_ = np.meshgrid(np.arange(W), np.arange(H))
    jag = red & (uu_ >= JAG_U[0]) & (uu_ <= JAG_U[1]) & (vv_ >= JAG_V[0]) & (vv_ <= JAG_V[1])
    barrier = to_world(ndimage.binary_dilation(jag, disk(8)))
    water = y < ICE_TOP
    land = ~water
    ice0 = inw & water
    # Step 4: along the shores, on to the beach.
    closed = ndimage.binary_erosion(ndimage.binary_dilation(inw | land, disk(25)), disk(25), border_value=1)
    cand = water & closed & ndimage.binary_dilation(inw, disk(30)) & ~barrier
    ice = ice0.copy()
    q = deque(zip(*np.nonzero(ice0)))
    while q:
        r, c = q.popleft()
        for dr, dc in ((1, 0), (-1, 0), (0, 1), (0, -1)):
            rr, cc = r + dr, c + dc
            if cand[rr, cc] and not ice[rr, cc]:
                ice[rr, cc] = True
                q.append((rr, cc))
    # Step 5: the east edge's small scale.
    near_edge = ndimage.binary_dilation(barrier, disk(6))
    sd = np.where(ice, ndimage.distance_transform_edt(ice), -ndimage.distance_transform_edt(~ice))
    n = 1.7 * value_noise(xx, zz, 9.0, 1) + 0.8 * value_noise(xx, zz, 3.5, 2)
    moved = (sd + n) > 0.5
    ice = np.where(near_edge, moved & water, ice)
    # Step 6: specks and holes.
    lab, count = ndimage.label(ice)
    sizes = ndimage.sum(ice, lab, range(1, count + 1))
    for i, s in enumerate(sizes, 1):
        if s < 40:
            ice[lab == i] = False
    open_water = water & ~ice
    lab, count = ndimage.label(open_water)
    outside = set(np.unique(np.concatenate([lab[0], lab[-1], lab[:, 0], lab[:, -1]]))) - {0}
    # (only water ringed by ice: a pond or a crater on the land below the ice's top is not the lagoon's)
    for i in set(range(1, count + 1)) - outside:
        hole = lab == i
        ring = ndimage.binary_dilation(hole, disk(1)) & ~hole
        if not (ring & land).any():
            ice |= hole
    return ice, inw, barrier


def runs_of(ice):
    out = []
    for r in range(SIDE):
        row = ice[r]
        if not row.any():
            continue
        d = np.diff(np.concatenate([[0], row.astype(np.int8), [0]]))
        starts, ends = np.nonzero(d == 1)[0], np.nonzero(d == -1)[0] - 1
        out += [(r, int(s), int(e)) for s, e in zip(starts, ends)]
    return out


def write_inc(path, ice, y):
    runs = runs_of(ice)
    rows = [r for r, _, _ in runs]
    cells = int(ice.sum())
    lines = ['// Wake Island Frozen: the lagoon\'s ice, the heightfield samples (row r = z, cell c = x; x = -1024 + c * 2048 / 2047)',
             '// that are ice, as runs {row, first cell, last cell}. Generated by tools/xmas_frozen/area.py from',
             '// TekRantGaming\'s marked picture of 13 Dec 2026 and Wake Island\'s own ground; do not edit by hand.',
             '// %d runs, %d samples (%.0f m2), rows %d to %d; under the ice its ground was %.2f to %.2f m (the sea at %.1f m).' % (
                 len(runs), cells, cells * (2048.0 / 2047.0) ** 2, min(rows), max(rows), float(y[ice].min()),
                 float(y[ice].max()), SEA),
             'constexpr int kIceRunCount = %d;' % len(runs),
             'constexpr int16_t kIceRuns[kIceRunCount][3] = {']
    for i in range(0, len(runs), 6):
        lines.append('    ' + ' '.join('{%d, %d, %d},' % t for t in runs[i:i + 6]))
    lines.append('};')
    # The open water beside the ice (the renderer's ice edge there: a slab's side standing out of the sea, the east
    # line): the samples within 3 of the ice that are not ice and whose ground is under the sea.
    open_water = ndimage.binary_dilation(ice, disk(3)) & ~ice & (y < SEA - 0.05)
    open_runs = runs_of(open_water)
    lines += ['// The open water beside the ice: samples within 3 of it, not ice, their ground under the sea (%d samples).' %
              int(open_water.sum()),
              'constexpr int kOpenRunCount = %d;' % len(open_runs),
              'constexpr int16_t kOpenRuns[kOpenRunCount][3] = {']
    for i in range(0, len(open_runs), 6):
        lines.append('    ' + ' '.join('{%d, %d, %d},' % t for t in open_runs[i:i + 6]))
    lines.append('};')
    with open(path, 'w', newline='\n') as f:
        f.write('\n'.join(lines) + '\n')
    return len(runs), cells


def write_png(path, ice, inw, barrier, y, R=None, G=None, B=None):
    from PIL import Image
    water = y < SEA
    img = np.zeros((SIDE, SIDE, 3), np.uint8)
    img[...] = np.where(water[..., None], (30, 60, 120), (110, 130, 80))
    img[ice] = (205, 232, 255)
    edge = inw ^ ndimage.binary_erosion(inw, disk(1))
    img[edge] = (255, 40, 40)
    img[barrier & ~ice & ~edge] = (120, 40, 120)
    crop = img[1024 - 260:1024 + 220, 1024 - 300:1024 + 300][::-1, ::-1]  # as the game's overview faces
    Image.fromarray(crop).resize((crop.shape[1] * 2, crop.shape[0] * 2), Image.NEAREST).save(path)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('game_root')
    ap.add_argument('picture')
    ap.add_argument('--inc', default=os.path.join(HERE, '..', '..', 'bf', 'src', 'xmas_frozen_area.inc'))
    ap.add_argument('--png')
    ap.add_argument('--fit', action='store_true', help='find the picture\'s place again (step 1) and print it')
    a = ap.parse_args()
    box, y = heights(a.game_root)
    R, G, B = picture(a.picture)
    if a.fit:
        sc, t = fit(R, G, B, y)
        print('fit: overlap %.3f, AX %.4f BX %.4f AZ %.4f BZ %.4f' % ((sc,) + tuple(t)))
        return
    ice, inw, barrier = area(R, G, B, y)
    n, cells = write_inc(a.inc, ice, y)
    print('%d runs, %d samples of ice (inside the line %d); written %s' % (n, cells, int((inw & (y < ICE_TOP)).sum()),
                                                                       os.path.normpath(a.inc)))
    if a.png:
        write_png(a.png, ice, inw, barrier, y)


if __name__ == '__main__':
    main()
