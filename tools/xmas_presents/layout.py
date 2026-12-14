"""Present Run's layout on Iwo Jima (bf/src/xmas_presents_sites.inc; docs/CHRISTMAS-PRESENTS.md), measured from the
player's own Iwo Jima files: the sites where presents lie, each checked against the ground (Iwo Jima's heightfield) and
the level's own objects, trees and rocks. Writes the C++ table and prints the checks.

    python -I tools/xmas_presents/layout.py <game root> [--out bf/src/xmas_presents_sites.inc]

Iwo Jima's heightfield (terrain-00.fbrb, Terrains/Iwo_Jima_s/Iwo_Jima_s.Heightfield-000.res): a box (six big endian
floats: -1024 0 -1024 to 1024 1000 1024), then 2048 x 2048 big endian u16 heights from byte 49 (rows z, cells x; a
metre a cell; height = min y + v (max y - min y) / 65535); the sea at 5.3 m (not 0: run p2 put a site under water). The level's flags (as the server reads them,
run p1 of 13 Dec 2026): five on the island, and both teams' bases on their carriers' decks at sea (home trees there).

A site is dry land (2 m over the sea at least: 7.3 m), not a cliff (its slope under 0.55 within 3 m and its ground within
1.6 m across 4 m), 7 m clear of the level's objects and 2.5 m of its trees and rocks, 30 m from every flag (the trees),
within 170 m of a flag on the island (the play area), and 22 m from every other site. The middle sites (the golden
present's) are 70 m or more from every flag and within 240 m of the flags' middle: the ground between them.
"""
import argparse
import math
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import coral_conquest_layout as C  # noqa: E402  (dbx_nodes)
import fbrb_extract  # noqa: E402
import level_objects  # noqa: E402

LEVEL = 'iwo_jima_s'
SEA = 5.3  # the water's height (the players' renderer logs it: "over the sea at 5.3"; run p2, 13 Dec 2026)
FLAGS = {  # (x, y, z) as the server logs them (bots.cpp ScanFlags)
    'LIGHT': (-137.9, 17.6, -206.1), 'HUT': (-272.1, 7.2, -218.8), 'MOUNTAIN': (-295.9, 36.5, -329.3),
    'BUNKERS': (-103.5, 20.3, -7.7), 'AIRFIELD': (45.0, 26.4, 78.7),
}
SPACING = 22.0


class Ground:
    def __init__(self, game):
        _, entries, data = fbrb_extract.read(os.path.join(game, 'dist', 'xenon', 'levels', LEVEL, 'terrain-00.fbrb'))
        e = [e for e in entries if e['name'].endswith('.Heightfield-000.res')][0]
        o = e['offset']
        box = struct.unpack('>6f', data[o:o + 24])
        self.lo, self.k = box[1], (box[4] - box[1]) / 65535.0
        self.h = struct.unpack('>%dH' % (2048 * 2048), data[o + 49:o + 49 + 2048 * 2048 * 2])

    def cell(self, r, c):
        return self.lo + self.h[r * 2048 + c] * self.k

    def at(self, x, z):  # bilinear
        c, r = x + 1024.0, z + 1024.0
        c0, r0 = int(math.floor(c)), int(math.floor(r))
        fc, fr = c - c0, r - r0
        g = self.cell
        return (g(r0, c0) * (1 - fc) * (1 - fr) + g(r0, c0 + 1) * fc * (1 - fr) + g(r0 + 1, c0) * (1 - fc) * fr
                + g(r0 + 1, c0 + 1) * fc * fr)

    def slope(self, x, z, r=3.0):
        a = [self.at(x + dx, z + dz) for dx, dz in ((r, 0), (-r, 0), (0, r), (0, -r))]
        return max(abs(a[0] - a[1]), abs(a[2] - a[3])) / (2 * r)

    def rough(self, x, z, r=4.0):
        a = [self.at(x + dx, z + dz) for dx in (-r, 0, r) for dz in (-r, 0, r)]
        return max(a) - min(a)


def vegetation(game):
    """The level's trees, bushes and rocks (its forests' and model groups' physics: a transform each): (x, z, radius)."""
    _, entries, data = fbrb_extract.read(os.path.join(game, 'dist', 'xenon', 'levels', LEVEL, 'reduced-level-00.fbrb'))
    out = []
    for e in entries:
        n = e['name'].lower()
        if not (n.startswith('levels/%s/' % LEVEL) and n.endswith('_havokasset.dbx')):
            continue
        part = C.dbx_nodes(data[e['offset']:e['offset'] + e['size']])
        for inst in part[3]:
            tf = [c for c in inst[3] if c[1].get('name') == 'Transforms']
            assets = [c for c in inst[3] if c[1].get('name') == 'Assets']
            if not tf or not assets:
                continue
            m = struct.unpack('>%df' % (len(tf[0][2]) // 4), tf[0][2])
            for i, a in enumerate(assets[0][3]):
                kind = a[1].get('ref', '')
                radius = 1.5 if '/trees/' in kind else 3.0 if 'boulder' in kind or 'rock' in kind else 1.0
                out.append((m[i * 16 + 12], m[i * 16 + 14], radius))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('game_root')
    ap.add_argument('--out', default='')
    a = ap.parse_args()
    g = Ground(a.game_root)
    objects = [(o['m'][12], o['m'][14]) for o in level_objects.placed_objects(a.game_root, LEVEL)[1]]
    veg = vegetation(a.game_root)
    print('// %d placed objects, %d trees and rocks' % (len(objects), len(veg)))
    fx = sum(f[0] for f in FLAGS.values()) / len(FLAGS)
    fz = sum(f[2] for f in FLAGS.values()) / len(FLAGS)
    # Candidates on a 4 m grid, the best (flattest) first within each 16 m square, then spaced.
    cands = []
    for x in range(-520, 400, 4):
        for z in range(-560, 420, 4):
            y = g.at(x, z)
            if y < SEA + 2.0:
                continue
            near_flag = min(math.hypot(x - f[0], z - f[2]) for f in FLAGS.values())
            if near_flag < 30.0 or near_flag > 170.0:
                continue
            if g.slope(x, z) > 0.55 or g.rough(x, z) > 1.6:
                continue
            if any(abs(ox - x) < 7 and abs(oz - z) < 7 and math.hypot(ox - x, oz - z) < 7.0 for ox, oz in objects):
                continue
            if any(abs(vx - x) < 6 and abs(vz - z) < 6 and math.hypot(vx - x, vz - z) < r + 2.5 for vx, vz, r in veg):
                continue
            middle = near_flag >= 70.0 and math.hypot(x - fx, z - fz) <= 240.0
            cands.append((g.slope(x, z) + 0.1 * g.rough(x, z), x, y, z, middle))
    cands.sort()
    sites = []
    for _, x, y, z, middle in cands:
        if all(math.hypot(x - s[0], z - s[2]) >= SPACING for s in sites):
            sites.append((x, y, z, middle))
    sites.sort(key=lambda s: (s[2], s[0]))
    if len(sites) > 120:
        sites = sites[:120]
    n_mid = sum(1 for s in sites if s[3])
    print('// %d sites (%d in the middle, for the golden present); flags\' middle %.0f %.0f' % (len(sites), n_mid, fx, fz))
    for name, f in FLAGS.items():
        near = sum(1 for s in sites if math.hypot(s[0] - f[0], s[2] - f[2]) < 120)
        print('//   %-9s %d sites within 120 m' % (name, near))
    lines = ['// Present Run\'s sites on Iwo Jima (written by tools/xmas_presents/layout.py: do not edit by hand). Each is dry,',
             '// level ground 30 m or more from every flag, clear of the level\'s objects, trees and rocks; kMiddle marks the',
             '// golden present\'s (70 m from every flag, between them).',
             'constexpr int kSiteCount = %d;' % len(sites),
             'constexpr float kSites[kSiteCount][3] = {']
    row = []
    for x, y, z, _ in sites:
        row.append('{%d, %.1f, %d}' % (x, y + 0.05, z))
        if len(row) == 6:
            lines.append('    ' + ', '.join(row) + ',')
            row = []
    if row:
        lines.append('    ' + ', '.join(row) + ',')
    lines.append('};')
    lines.append('constexpr bool kMiddle[kSiteCount] = {')
    flags = ['true' if s[3] else 'false' for s in sites]
    for i in range(0, len(flags), 12):
        lines.append('    ' + ', '.join(flags[i:i + 12]) + ',')
    lines.append('};')
    text = '\n'.join(lines) + '\n'
    if a.out:
        with open(a.out, 'w', encoding='utf-8', newline='\n') as f:
            f.write(text)
        print('// written: %s' % a.out)
    else:
        print(text)


if __name__ == '__main__':
    main()
