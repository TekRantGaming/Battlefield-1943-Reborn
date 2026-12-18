"""A road through a Battlefield 1943 level, from the level's own ground: the built-in benchmark's scripted assault
(bf/src/benchmark_script.h) drives its tank and walks its soldiers on the points this prints.

    python -I tools/bench/road_route.py <game root> --from=X,Z --to=X,Z [--level guadal_canal] [--step 4]
                                        [--box=X0,X1,Z0,Z1] [--upto S] [--png out.png]

The game root holds dist/xenon/levels (bf/assets in a checkout with the game's files). It reads two files of the
level's terrain-00.fbrb:

- <Terrain>-MaterialMap.res: the ground's material, 4096 x 4096 cells of 0.5 m over -1024..1024 (x and z), 4 bits a
  cell (the low nibble first), stored as 128 chunks of 256 rows x 512 cells (16 x 8 of them), each row run length
  coded (a byte; when the next byte repeats it, a third byte: the run's length - 1), the material names at the end.
  Roads and tracks are "Dirt".
- <Terrain>.Heightfield-000.res: 6 big endian floats (the box: min x y z, max x y z), then from byte 49 2048 x 2048 big
  endian u16 heights, 1 m cells (rows z, cells x; y = min y + v (max y - min y) / 65535). It matches the flags' heights
  to within 1 m.

(Give the coordinates with '=': --from=-244.7,-259.8, so the leading minus is not read as an option.)

The route: the cheapest way over 1 m cells from --from to --to (8 neighbours), a dirt cell costing 1 plus more the
nearer it is to the road's edge (so it keeps to the middle) plus more past 8 degrees of slope; any other ground 60 (so
it leaves the road only where there is none). Smoothed (a running mean over 15 cells) and resampled every --step
metres. It prints each point (x, ground y, z), its distance to the road's edge and the ground's slope there, then the
points as a C++ initializer for benchmark_script.h's kRoad. --png draws the stretch: dirt orange, slopes past 20
degrees red, the points black with their distance along the road every 20 m.

Guadalcanal, the benchmark's road (the US base's Sherman down to the Allied bunker):
    python -I tools/bench/road_route.py bf/assets --from=-244.7,-259.8 --to=-160,-45 --box=-420,0,-320,60 --upto 262
"""
import argparse
import heapq
import os
import struct
import sys

import numpy as np

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
import fbrb_extract  # noqa: E402

TERRAINS = {'guadal_canal': 'Guadal_Canal', 'wake_island': 'Wake_Island', 'iwo_jima': 'Iwo_Jima',
            'coral_sea': 'Coral_Sea'}


def terrain_files(game_root, level):
    archive = os.path.join(game_root, 'dist', 'xenon', 'levels', level, 'terrain-00.fbrb')
    _, entries, data = fbrb_extract.read(archive)
    name = TERRAINS.get(level, level)
    want = {'Terrains/%s/%s-MaterialMap.res' % (name, name): None, 'Terrains/%s/%s.Heightfield-000.res' % (name, name): None}
    for e in entries:
        if e['name'] in want:
            want[e['name']] = data[e['offset']:e['offset'] + e['size']]
    missing = [k for k, v in want.items() if v is None]
    if missing:
        raise ValueError('not in %s: %s' % (archive, ', '.join(missing)))
    mat, height = want.values()
    return mat, height


def decode_materials(d):
    side, total = struct.unpack('>II', d[:8])
    out = bytearray()
    pos = 8
    while len(out) < total:
        n = struct.unpack('>H', d[pos:pos + 2])[0]
        data = d[pos + 2:pos + 2 + n]
        rows = struct.unpack('>256H', d[pos + 2 + n:pos + 2 + n + 512])
        o = 0
        for r in rows:
            buf = data[o:o + r]
            o += r
            i = 0
            while i < len(buf):
                b = buf[i]
                out.append(b)
                i += 1
                if i < len(buf) and buf[i] == b:
                    out.append(b)
                    i += 1
                    if i < len(buf):
                        out += bytes([b]) * (buf[i] - 1)
                        i += 1
        pos += 2 + n + 512 + 2
    size = struct.unpack('>I', d[pos:pos + 4])[0]
    names = [n.decode('latin-1') for n in d[pos + 4:pos + 4 + size].split(b'\0') if n]
    a = np.frombuffer(bytes(out), np.uint8)
    cells = np.empty(a.size * 2, np.uint8)
    cells[0::2], cells[1::2] = a & 15, a >> 4
    m = cells.reshape(side // 256, side // 512, 256, 512).transpose(0, 2, 1, 3).reshape(side, side)
    return m, names


def decode_heights(d):
    box = struct.unpack('>6f', d[:24])
    h = np.frombuffer(d[49:49 + 2048 * 2048 * 2], '>u2').reshape(2048, 2048).astype(np.float32)
    return box[1] + h * (box[4] - box[1]) / 65535.0


def edt(mask):
    """Each cell's distance to the nearest cell outside `mask` (metres; two passes of a 3 x 3 chamfer)."""
    big = 1e9
    d = np.where(mask, big, 0.0)
    h, w = d.shape
    for i in range(h):
        row = d[i]
        if i:
            up = d[i - 1]
            row = np.minimum(row, up + 1)
            row[1:] = np.minimum(row[1:], up[:-1] + 1.414)
            row[:-1] = np.minimum(row[:-1], up[1:] + 1.414)
        for j in range(1, w):
            row[j] = min(row[j], row[j - 1] + 1)
        d[i] = row
    for i in range(h - 1, -1, -1):
        row = d[i]
        if i < h - 1:
            dn = d[i + 1]
            row = np.minimum(row, dn + 1)
            row[1:] = np.minimum(row[1:], dn[:-1] + 1.414)
            row[:-1] = np.minimum(row[:-1], dn[1:] + 1.414)
        for j in range(w - 2, -1, -1):
            row[j] = min(row[j], row[j + 1] + 1)
        d[i] = row
    return d


def route(a, b, box, dirt, dist, slope):
    x0, x1, z0, z1 = box

    def cost(x, z):
        i, j = z + 1024, x + 1024
        if not dirt[i, j]:
            return 60.0
        return 1.0 + 6.0 / (1.0 + dist[i - (z0 + 1024), j - (x0 + 1024)]) + 0.5 * max(0.0, slope[i, j] - 8.0)

    sa, sb = (int(a[0]), int(a[1])), (int(b[0]), int(b[1]))
    best, prev, pq = {sa: 0.0}, {}, [(0.0, sa)]
    while pq:
        dcur, p = heapq.heappop(pq)
        if p == sb:
            break
        if dcur > best.get(p, 1e18):
            continue
        for dx in (-1, 0, 1):
            for dz in (-1, 0, 1):
                if not dx and not dz:
                    continue
                q = (p[0] + dx, p[1] + dz)
                if not (x0 <= q[0] < x1 and z0 <= q[1] < z1):
                    continue
                nd = dcur + cost(*q) * (1.414 if dx and dz else 1.0)
                if nd < best.get(q, 1e18):
                    best[q], prev[q] = nd, p
                    heapq.heappush(pq, (nd, q))
    if sb not in prev:
        raise ValueError('no way from %s to %s inside the box' % (a, b))
    path = [sb]
    while path[-1] != sa:
        path.append(prev[path[-1]])
    return path[::-1]


def resample(path, step):
    p = np.array(path, float)
    k = 7
    pad = np.pad(p, ((k, k), (0, 0)), mode='edge')
    sm = np.array([pad[i:i + 2 * k + 1].mean(0) for i in range(len(p))])
    seg = np.hypot(*np.diff(sm, axis=0).T)
    s = np.concatenate([[0], np.cumsum(seg)])
    out = []
    for t in np.arange(0, s[-1], step):
        i = max(0, min(np.searchsorted(s, t) - 1, len(sm) - 2))
        f = (t - s[i]) / max(seg[i], 1e-6)
        out.append(sm[i] + f * (sm[i + 1] - sm[i]))
    out.append(sm[-1])
    return np.array(out)


def height_at(H, x, z):
    fx, fz = x + 1024, z + 1024
    i, j = int(np.floor(fz)), int(np.floor(fx))
    a, b = fz - i, fx - j
    return float((H[i, j] * (1 - b) + H[i, j + 1] * b) * (1 - a) + (H[i + 1, j] * (1 - b) + H[i + 1, j + 1] * b) * a)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('game_root')
    ap.add_argument('--level', default='guadal_canal')
    ap.add_argument('--from', dest='a', required=True, help='x,z')
    ap.add_argument('--to', dest='b', required=True, help='x,z')
    ap.add_argument('--box', default=None, help='x0,x1,z0,z1: the search box (default: the two ends and 120 m round)')
    ap.add_argument('--step', type=float, default=4.0)
    ap.add_argument('--upto', type=float, default=None, help='only the points up to this far along the road (m)')
    ap.add_argument('--png', default=None)
    args = ap.parse_args()
    a = tuple(map(float, args.a.split(',')))
    b = tuple(map(float, args.b.split(',')))
    if args.box:
        box = tuple(int(float(v)) for v in args.box.split(','))
    else:
        box = (int(min(a[0], b[0])) - 120, int(max(a[0], b[0])) + 120, int(min(a[1], b[1])) - 120,
               int(max(a[1], b[1])) + 120)
    box = (max(box[0], -1022), min(box[1], 1022), max(box[2], -1022), min(box[3], 1022))
    mat_res, height_res = terrain_files(args.game_root, args.level)
    m, names = decode_materials(mat_res)
    H = decode_heights(height_res)
    if 'Dirt' not in names:
        raise ValueError('no Dirt material on this level: %s' % names)
    dirt_id = names.index('Dirt')
    # 1 m cells: dirt where any of its four 0.5 m cells is.
    dirt = (m.reshape(2048, 2, 2048, 2) == dirt_id).any(axis=(1, 3))
    gz, gx = np.gradient(H)
    slope = np.degrees(np.arctan(np.hypot(gx, gz)))
    x0, x1, z0, z1 = box
    dist = edt(dirt[z0 + 1024:z1 + 1024, x0 + 1024:x1 + 1024])
    pts = resample(route(a, b, box, dirt, dist, slope), args.step)
    s = np.concatenate([[0], np.cumsum(np.hypot(*np.diff(pts, axis=0).T))])
    if args.upto is not None:
        pts, s = pts[s <= args.upto], s[s <= args.upto]
    print('%s, %s: %d points, %.1f m (the materials: %s)' % (args.level, args.a + ' to ' + args.b, len(pts), s[-1],
                                                            ', '.join(names)))
    rows = []
    for (x, z), t in zip(pts, s):
        i, j = int(round(z)) + 1024, int(round(x)) + 1024
        e = dist[i - (z0 + 1024), j - (x0 + 1024)] if dirt[i, j] else 0.0
        y = height_at(H, x, z)
        rows.append((x, y, z))
        print('  s %6.1f  %8.1f %6.1f %8.1f  to the edge %4.1f m  slope %4.1f' % (t, x, y, z, e, slope[i, j]))
    print('inline constexpr P kRoad[] = {')
    for k in range(0, len(rows), 4):
        print('    ' + ', '.join('{%.1ff, %.1ff, %.1ff}' % r for r in rows[k:k + 4]) + ',')
    print('};')
    if args.png:
        import cv2  # (only for the picture)
        sub = H[z0 + 1024:z1 + 1024, x0 + 1024:x1 + 1024]
        sz, sx = np.gradient(sub)
        img = np.repeat(np.clip(128 + (sx - sz) * 60, 0, 255).astype(np.uint8)[..., None], 3, axis=2)
        dd = dirt[z0 + 1024:z1 + 1024, x0 + 1024:x1 + 1024]
        img[dd] = (img[dd] * 0.4 + np.array([0, 140, 255]) * 0.6).astype(np.uint8)
        steep = slope[z0 + 1024:z1 + 1024, x0 + 1024:x1 + 1024] > 20
        img[steep] = (img[steep] * 0.5 + np.array([0, 0, 200]) * 0.5).astype(np.uint8)
        k = max(1, int(900 / max(x1 - x0, z1 - z0)))
        big = cv2.resize(img, None, fx=k, fy=k, interpolation=cv2.INTER_NEAREST)
        last = -20.0
        for (x, z), t in zip(pts, s):
            c = (int((x - x0) * k), int((z - z0) * k))
            cv2.circle(big, c, 3, (0, 0, 0), -1)
            if t - last >= 20:
                last = t
                cv2.putText(big, str(int(t)), (c[0] + 5, c[1]), cv2.FONT_HERSHEY_SIMPLEX, 0.4, (0, 0, 0), 1)
        cv2.imwrite(args.png, big)
        print('the picture:', args.png)


if __name__ == '__main__':
    main()
