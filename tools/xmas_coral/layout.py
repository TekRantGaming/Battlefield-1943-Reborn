"""Santa's Air Raid's layout on Coral Sea (bf/src/xmas_coral_shared.h; docs/CHRISTMAS-CORAL.md), measured from the
player's own Coral Sea files: the gift clusters, the crackers' loops, Santa's two runs and the depots' sites, each
checked against the ground (Coral Sea's heightfield, as tools/coral_conquest_layout.py reads it) and the level's own
trees, rocks and objects. Prints the C++ tables and the checks.

    python -I tools/xmas_coral/layout.py <game root>

Fair to both teams: the US carriers are in the north west (-614, 834), the Japanese ones in the south east
(605, -844), nearly a point reflection of each other through the map's middle; so every gift cluster and cracker loop
off the middle has its twin at (-x, -z), and the depots' sites come in pairs about as far from each team's carriers.
"""
import argparse
import math
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import coral_conquest_layout as L  # noqa: E402
import level_objects  # noqa: E402

WATER = 61.5
US = (-614.3, 833.7)
JP = (605.0, -843.9)

# Gift clusters: (x, z, height over the sea of the cluster's middle). Each holds kPerCluster gifts round its middle.
CLUSTERS = [
    (0, 0, 190),
    (-260, 260, 150), (260, -260, 150),
    (-520, -90, 120), (520, 90, 120),
    (160, 470, 210), (-160, -470, 210),
    (-720, 420, 110), (720, -420, 110),
]
PER_CLUSTER = 5
# Each gift's offset from its cluster's middle (x, y, z): a loose ring at varied heights.
GIFT_OFFSETS = [(0, 0, 0), (34, 14, 10), (-18, -12, 32), (-30, 22, -20), (14, -20, -36)]

# Cracker loops: (x, z, rx, rz, turn (degrees), height, rise, speed m/s). x = cx + rx cos, z = cz + rz sin(2a) for a
# figure of eight when rz2 is set, else an ellipse; height + rise * sin(2a).
LOOPS = [
    (0, 0, 230, 170, 20, 150, 20, 30),
    (-390, 300, 180, 120, -35, 230, 25, 28), (390, -300, 180, 120, -35, 230, 25, 28),
    (430, 430, 170, 130, 50, 220, 20, 32), (-430, -430, 170, 130, 50, 220, 20, 32),
    (-120, 620, 150, 110, 0, 185, 30, 27), (120, -620, 150, 110, 0, 185, 30, 27),
]
# Santa's runs: from one corner to the other across the teams' line (south west to north east, then back), a sway
# across his way, his height and its swell. Both runs cross the middle, as far from each team.
RUNS = [
    ((-960, -960), (960, 960), 190, 215, 25),    # (from, to, sway m, height, its swell)
    ((960, 960), (-960, -960), 190, 215, 25),
]


def ground_max(g, x, z, r):
    best = -1e9
    for dx in range(-int(r), int(r) + 1, 8):
        for dz in range(-int(r), int(r) + 1, 8):
            if dx * dx + dz * dz <= r * r and -1020 < x + dx < 1020 and -1020 < z + dz < 1020:
                best = max(best, g.at(x + dx, z + dz))
    return best


def loop_at(lp, a):
    cx, cz, rx, rz, turn, h, rise, _ = lp
    lx, lz = rx * math.cos(a), rz * math.sin(2 * a) if False else rz * math.sin(a)
    t = math.radians(turn)
    return (cx + lx * math.cos(t) - lz * math.sin(t), h + rise * math.sin(2 * a), cz + lx * math.sin(t) + lz * math.cos(t))


def run_at(rn, u):
    (fx, fz), (tx, tz), sway, h, swell = rn
    dx, dz = tx - fx, tz - fz
    l = math.hypot(dx, dz)
    sx, sz = -dz / l, dx / l
    s = sway * math.sin(2 * math.pi * u)
    return (fx + dx * u + sx * s, h + swell * math.sin(2 * math.pi * u * 2), fz + dz * u + sz * s)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('game_root')
    a = ap.parse_args()
    g = L.Ground(a.game_root)
    objects = []
    for o in level_objects.placed_objects(a.game_root, 'coral_sea')[1]:
        bp = o['blueprint']
        if any(k in bp for k in ('clouds', 'skydome', 'carrier')):
            continue
        objects.append((o['m'][12], o['m'][14], 6))
    veg = L.vegetation(a.game_root)
    ok = True
    print('// ---- gifts: %d clusters of %d' % (len(CLUSTERS), PER_CLUSTER))
    print('constexpr float kGifts[][3] = {')
    for cx, cz, h in CLUSTERS:
        row = []
        for ox, oy, oz in GIFT_OFFSETS[:PER_CLUSTER]:
            x, z, y = cx + ox, cz + oz, WATER + h + oy
            clear = y - ground_max(g, x, z, 30)
            if clear < 35:
                ok = False
                print('// !! gift at %.0f %.0f is %.0f m over the ground' % (x, z, clear))
            row.append('{%.0f, %.1f, %.0f}' % (x, y, z))
        print('    ' + ', '.join(row) + ',  // %d m up' % h)
    print('};')
    print('// ---- cracker loops')
    for i, lp in enumerate(LOOPS):
        worst, length, last = 1e9, 0.0, None
        for k in range(720):
            p = loop_at(lp, 2 * math.pi * k / 720)
            worst = min(worst, p[1] - ground_max(g, p[0], p[2], 24))
            if last:
                length += math.dist(p, last)
            last = p
        if worst < 40:
            ok = False
        print('// loop %d: %.0f m round, %.0f s at %.0f m/s, %.0f m over the ground at its lowest%s' % (
            i, length, length / lp[7], lp[7], worst, '' if worst >= 40 else '  !! too low'))
        print('    {%.0f, %.0f, %.0f, %.0f, %.3f, %.1f, %.0f, %.1f},' % (
            lp[0], lp[1], lp[2], lp[3], math.radians(lp[4]), WATER + lp[5], lp[6], length / lp[7]))
    print('// ---- Santa\'s runs')
    for i, rn in enumerate(RUNS):
        worst, length, last = 1e9, 0.0, None
        for k in range(1001):
            p = run_at(rn, k / 1000)
            worst = min(worst, p[1] - ground_max(g, p[0], p[2], 30))
            if last:
                length += math.dist(p, last)
            last = p
        mid = run_at(rn, 0.5)
        print('// run %d: %.0f m, %.0f m/s over 90 s, %.0f m over the ground at its lowest; middle %.0f %.0f (US %.0f m, '
              'Japan %.0f m)%s' % (i, length, length / 90, worst, mid[0], mid[2], math.dist((mid[0], mid[2]), US),
                                   math.dist((mid[0], mid[2]), JP), '' if worst >= 40 else '  !! too low'))
        if worst < 40:
            ok = False
    print('// ---- depot sites: flat ground (under 4.5 m of rise over 9 m), 2.5 m clear of trees and rocks, 10 m of objects')
    sites = []
    for x in range(-1000, 1001, 12):
        for z in range(-1000, 1001, 12):
            h = g.at(x, z)
            if h < WATER + 1.0 or h > WATER + 70:
                continue
            ring = [g.at(x + 9 * math.cos(t), z + 9 * math.sin(t)) for t in [k * math.pi / 4 for k in range(8)]]
            if max(ring + [h]) - min(ring + [h]) > 4.5:
                continue
            if any(math.dist((x, z), (ox, oz)) < r + 10 for ox, oz, r in objects) or any(
                    math.dist((x, z), (ox, oz)) < r + 2.5 for ox, oz, r in veg):
                continue
            sites.append((x, h, z))
    print('// %d flat places found' % len(sites))
    # Islands: places within 160 m are one island; the flattest of each island's places, two apart by 120 m or more.
    chosen = []
    for s in sorted(sites, key=lambda s: (abs(math.dist((s[0], s[2]), US) - math.dist((s[0], s[2]), JP)))):
        if all(math.dist((s[0], s[2]), (c[0], c[2])) > 120 for c in chosen):
            chosen.append(s)
    chosen = chosen[:14]
    print('constexpr float kDepotSites[][3] = {')
    for s in sorted(chosen, key=lambda s: (s[0], s[2])):
        print('    {%.0f, %.1f, %.0f},  // US %.0f m, Japan %.0f m' % (
            s[0], s[1], s[2], math.dist((s[0], s[2]), US), math.dist((s[0], s[2]), JP)))
    print('};')
    print('// checks %s' % ('passed' if ok else 'FAILED'))
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
