"""A camera's flight round a Battlefield 1943 level, from the level's own ground: the built-in benchmark's Feature cost
scene (bf/src/benchmark_script.h kTour) flies it once round while each feature is turned off and on.

    python -I tools/bench/tour_route.py <game root> --via=X,Z;X,Z;... [--level guadal_canal] [--clear 30]
                                        [--radius 35] [--step 20] [--png out.png]

The game root holds dist/xenon/levels (bf/assets in a checkout with the game's files); the ground is the level's
heightfield (road_route.py's reading of terrain-00.fbrb). --via: the points the flight passes, in order, as a closed
loop (back to the first at the end). The flight is a closed centripetal Catmull-Rom spline through them (as the game's
camera_path::Spline draws one), sampled every metre. Its height: --clear metres over the highest ground within --radius
metres (trees and roofs stand on it), as a running mean over 161 m of a running maximum over 161 m, so it rises before a
hill and comes down after it, and never dips under (each sample's mean takes in maxima that all cover the sample).

It prints the loop's length, its lowest clearance (over the ground under it and over the highest ground near it), the
steepest climb, then the points every --step metres (x, the camera's height, z, and the ground's height there as a
running mean over 81 m: what it looks down at) as a C++ initializer for benchmark_script.h's kTour. --png draws it:
the ground shaded, the flags, the flight coloured by its height over the ground, its distance every 100 m.

Guadalcanal, the benchmark's flight (the five middle flags: the Allied bunker, the village, the Axis bunker, the outpost,
the hill, and out over the beach and the jungle between them):
    python -I tools/bench/tour_route.py bf/assets "--via=-148,-24;40,-10;41,65;95,208;-60,230;-168,164;-80,54"
"""
import argparse
import math
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import road_route  # noqa: E402

FLAGS = {  # Guadalcanal's capture points (the server's log, BF bots: flag ... at x y z)
    'guadal_canal': [('Allied bunker', -147.9, -24.1), ('Allied base', -266.6, -263.1), ('Outpost', -167.7, 163.7),
                     ('Hill', -80.3, 53.6), ('Axis bunker', 94.8, 207.5), ('Axis base', 196.3, 382.4),
                     ('Village', 40.9, 65.0)],
}


def spline(points, per_metre=1.0):
    """A closed centripetal Catmull-Rom spline through the points (x, z), sampled about every metre."""
    p = [np.array(q, float) for q in points]
    n = len(p)
    out = []
    for i in range(n):
        p0, p1, p2, p3 = p[(i - 1) % n], p[i], p[(i + 1) % n], p[(i + 2) % n]

        def knot(t, a, b):
            return t + math.sqrt(math.sqrt(float(np.dot(b - a, b - a)))) + 1e-3

        t0 = 0.0
        t1 = knot(t0, p0, p1)
        t2 = knot(t1, p1, p2)
        t3 = knot(t2, p2, p3)
        steps = max(8, int(np.hypot(*(p2 - p1)) * per_metre * 2))
        for s in range(steps):
            t = t1 + (t2 - t1) * s / steps
            a1 = p0 * (t1 - t) / (t1 - t0) + p1 * (t - t0) / (t1 - t0)
            a2 = p1 * (t2 - t) / (t2 - t1) + p2 * (t - t1) / (t2 - t1)
            a3 = p2 * (t3 - t) / (t3 - t2) + p3 * (t - t2) / (t3 - t2)
            b1 = a1 * (t2 - t) / (t2 - t0) + a2 * (t - t0) / (t2 - t0)
            b2 = a2 * (t3 - t) / (t3 - t1) + a3 * (t - t1) / (t3 - t1)
            out.append(b1 * (t2 - t) / (t2 - t1) + b2 * (t - t1) / (t2 - t1))
    out.append(out[0])
    pts = np.array(out)
    s = np.concatenate([[0], np.cumsum(np.hypot(*np.diff(pts, axis=0).T))])
    # Every metre along it (closed: the last sample is the first).
    even = np.arange(0, s[-1], 1.0 / per_metre)
    x = np.interp(even, s, pts[:, 0])
    z = np.interp(even, s, pts[:, 1])
    return np.stack([x, z], 1), s[-1]


def running(f, v, w):
    """f (np.max or np.mean) over a window of w samples round each, the loop closed."""
    k = w // 2
    pad = np.concatenate([v[-k:], v, v[:k]])
    win = np.lib.stride_tricks.sliding_window_view(pad, w)
    return f(win, axis=1)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('game_root')
    ap.add_argument('--level', default='guadal_canal')
    ap.add_argument('--via', required=True, help='x,z;x,z;...: the loop\'s points, in order')
    ap.add_argument('--clear', type=float, default=30.0, help='metres over the highest ground near it')
    ap.add_argument('--radius', type=float, default=35.0, help='how near (m)')
    ap.add_argument('--step', type=float, default=20.0)
    ap.add_argument('--png', default=None)
    args = ap.parse_args()
    via = [tuple(map(float, q.split(','))) for q in args.via.split(';') if q.strip()]
    _, height_res = road_route.terrain_files(args.game_root, args.level)
    H = road_route.decode_heights(height_res)
    import cv2  # the highest ground near each cell (a disc's maximum)
    r = int(round(args.radius))
    disc = cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (2 * r + 1, 2 * r + 1))
    Hmax = cv2.dilate(H, disc)
    xz, length = spline(via)
    ground = np.array([road_route.height_at(H, x, z) for x, z in xz])
    near = np.array([road_route.height_at(Hmax, x, z) for x, z in xz])
    want = near + args.clear
    y = running(np.mean, running(np.max, want, 161), 161)
    floor = running(np.mean, ground, 81)  # the ground it looks down at, smoothed
    over_ground, over_near = y - ground, y - near
    climb = np.degrees(np.arctan(np.abs(np.diff(y))))
    print('%s: %d points via, the loop %.0f m; height over the ground %.1f to %.1f m, over the highest ground within %.0f m'
          ' at least %.1f m; the steepest climb %.1f degrees' % (args.level, len(via), length, over_ground.min(),
                                                                  over_ground.max(), args.radius, over_near.min(),
                                                                  climb.max()))
    idx = np.arange(0, len(xz), int(round(args.step)))
    rows = [(xz[i, 0], y[i], xz[i, 1], floor[i]) for i in idx]
    for i, (x, h, z, g) in zip(idx, rows):
        print('  s %6.0f  %8.1f %6.1f %8.1f  over the ground %5.1f m, the ground round it %6.1f' % (i, x, h, z,
                                                                                           over_ground[i], g))
    print('inline constexpr TourPoint kTour[] = {')
    for k in range(0, len(rows), 3):
        print('    ' + ', '.join('{%.1ff, %.1ff, %.1ff, %.1ff}' % q for q in rows[k:k + 3]) + ',')
    print('};')
    if args.png:
        xs = [q[0] for q in via] + [f[1] for f in FLAGS.get(args.level, [])]
        zs = [q[1] for q in via] + [f[2] for f in FLAGS.get(args.level, [])]
        x0, x1 = int(min(xs)) - 120, int(max(xs)) + 120
        z0, z1 = int(min(zs)) - 120, int(max(zs)) + 120
        x0, x1, z0, z1 = max(x0, -1022), min(x1, 1022), max(z0, -1022), min(z1, 1022)
        sub = H[z0 + 1024:z1 + 1024, x0 + 1024:x1 + 1024]
        sz, sx = np.gradient(sub)
        shade = np.clip(128 + (sx - sz) * 40, 0, 255)
        sea = sub < np.percentile(H, 1) + 0.5
        img = np.repeat(shade.astype(np.uint8)[..., None], 3, axis=2)
        img[sea] = (img[sea] * 0.4 + np.array([160, 90, 20]) * 0.6).astype(np.uint8)
        k = max(1, 1000 / max(x1 - x0, z1 - z0))
        big = cv2.resize(img, None, fx=k, fy=k, interpolation=cv2.INTER_LINEAR)
        to = lambda x, z: (int((x - x0) * k), int((z - z0) * k))  # noqa: E731
        lo, hi = over_ground.min(), over_ground.max()
        for i in range(0, len(xz) - 1, 2):
            f = (over_ground[i] - lo) / max(1e-3, hi - lo)
            cv2.line(big, to(*xz[i]), to(*xz[i + 1]), (int(255 * (1 - f)), 60, int(255 * f)), 3)
        for i in range(0, len(xz), 100):
            cv2.putText(big, str(i), to(*xz[i]), cv2.FONT_HERSHEY_SIMPLEX, 0.45, (255, 255, 255), 1)
        for name, x, z in FLAGS.get(args.level, []):
            cv2.circle(big, to(x, z), 6, (0, 220, 255), -1)
            cv2.putText(big, name, (to(x, z)[0] + 8, to(x, z)[1] + 4), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 220, 255), 1)
        cv2.imwrite(args.png, big)
        print('the picture:', args.png)


if __name__ == '__main__':
    main()
