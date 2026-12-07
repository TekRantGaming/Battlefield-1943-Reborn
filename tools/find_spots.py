#!/usr/bin/env python3
"""Flat test spots for the pilot's courses, from a level's navigation mesh (docs/superpowers/specs/2026-12-04-bot-pilot-design.md).

  bot_nav_dump bf/data/bots/navmesh/Wake_Island.nav > polys.txt    (bf/tests/bot_nav_dump.cpp)
  python3 tools/find_spots.py polys.txt --map Wake_Island [--near X,Z] [--count 10]
  python3 tools/find_spots.py --self-test

A candidate: a rectangle 25 m long and 10 m wide, along x or z, wholly on walkable ground (area 1) whose heights vary
less than 0.2 m. Printed as spots-file lines (`<map> flat <x> <y> <z> <heading>`, the heading along its length, the
position at its start), nearest --near first (else the largest flat region first). Standard library only.
"""
import argparse
import math
import sys
from collections import defaultdict

CELL = 1.0
LENGTH, WIDTH, SPREAD = 25, 10, 0.2


def polys(lines):
    """(area, [(x, y, z), ...]) from bot_nav_dump's lines: area n x y z ..."""
    for line in lines:
        p = line.split()
        if len(p) < 5:
            continue
        v = list(map(float, p[2:]))
        yield int(p[0]), [tuple(v[i:i + 3]) for i in range(0, len(v), 3)]


def inside(px, pz, pts):
    """Point in a convex or simple polygon (x, z), ray casting."""
    hit = False
    for i in range(len(pts)):
        x1, _, z1 = pts[i]
        x2, _, z2 = pts[i - 1]
        if (z1 > pz) != (z2 > pz) and px < (x2 - x1) * (pz - z1) / (z2 - z1) + x1:
            hit = not hit
    return hit


def grid(ps):
    """Cell (i, k) -> (lowest, highest) ground height over 1 m cells covered by ground polygons."""
    cells = {}
    for area, pts in ps:
        if area != 1 or len(pts) < 3:
            continue
        xs, zs, ys = [p[0] for p in pts], [p[2] for p in pts], [p[1] for p in pts]
        lo, hi = min(ys), max(ys)
        for i in range(math.floor(min(xs) / CELL), math.ceil(max(xs) / CELL)):
            for k in range(math.floor(min(zs) / CELL), math.ceil(max(zs) / CELL)):
                if inside((i + 0.5) * CELL, (k + 0.5) * CELL, pts):
                    a, b = cells.get((i, k), (lo, hi))
                    cells[(i, k)] = (min(a, lo), max(b, hi))
    return cells


def candidates(cells, length=LENGTH, width=WIDTH, spread=SPREAD):
    """Rectangles length x width (both ways) of ground cells within spread: (x, y, z, heading, i, k), not overlapping."""
    out, used = [], set()
    for (i, k) in sorted(cells):
        for along_x in (True, False):
            w, h = (length, width) if along_x else (width, length)
            rect = [(i + a, k + b) for a in range(w) for b in range(h)]
            if any(c not in cells or c in used for c in rect):
                continue
            lo = min(cells[c][0] for c in rect)
            hi = max(cells[c][1] for c in rect)
            if hi - lo >= spread:
                continue
            used.update(rect)
            mid = (k + h / 2) * CELL if along_x else (i + w / 2) * CELL
            # The start of its length, facing along it (YawTo: forward = (-sin h, 0, cos h)): +x is -pi/2, +z is 0.
            x, z = ((i + 1) * CELL, mid) if along_x else (mid, (k + 1) * CELL)
            out.append((x, (lo + hi) / 2, z, -math.pi / 2 if along_x else 0.0))
            break
    return out


def self_test():
    flat = [(1, [(0, 10, 0), (40, 10, 0), (40, 10, 40), (0, 10, 40)])]
    found = candidates(grid(flat))
    assert found, "a flat 40 m square has a spot"
    x, y, z, h = found[0]
    assert abs(y - 10) < 1e-6 and 0 <= x <= 40 and 0 <= z <= 40, found[0]
    slope = [(1, [(0, 10, 0), (40, 14, 0), (40, 14, 40), (0, 10, 40)])]
    assert not candidates(grid(slope)), "a slope (4 m over 40 m) has none"
    water = [(3, [(0, 10, 0), (40, 10, 0), (40, 10, 40), (0, 10, 40)])]
    assert not candidates(grid(water)), "water has none"
    small = [(1, [(0, 10, 0), (20, 10, 0), (20, 10, 8), (0, 10, 8)])]
    assert not candidates(grid(small)), "20 x 8 m is too small"
    assert not candidates(grid(flat), length=60), "a 40 m square has no 60 m drive"
    assert candidates(grid(slope), spread=5), "4 m over 40 m within a 5 m spread"
    print("find_spots self-test: ok")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("polys", nargs="?")
    ap.add_argument("--map", default="?")
    ap.add_argument("--near", help="x,z: candidates nearest it first")
    ap.add_argument("--count", type=int, default=10)
    ap.add_argument("--length", type=int, default=LENGTH, help="m along (a vehicle's drive: 150 or more)")
    ap.add_argument("--width", type=int, default=WIDTH, help="m across")
    ap.add_argument("--spread", type=float, default=SPREAD, help="m of height the ground may vary within")
    ap.add_argument("--self-test", action="store_true")
    a = ap.parse_args()
    if a.self_test:
        return self_test()
    found = candidates(grid(polys(open(a.polys))), a.length, a.width, a.spread)
    if a.near:
        nx, nz = map(float, a.near.split(","))
        found.sort(key=lambda c: math.hypot(c[0] - nx, c[2] - nz))
    for x, y, z, h in found[:a.count]:
        print(f"{a.map} flat {x:.1f} {y:.2f} {z:.1f} {h:.4f}")
    print(f"# {len(found)} candidates", file=sys.stderr)


if __name__ == "__main__":
    sys.exit(main())
