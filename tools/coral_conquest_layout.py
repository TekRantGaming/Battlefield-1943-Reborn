"""Coral Sea Conquest's layout (bf/src/coral_conquest.cpp kFlags) from the player's own Coral Sea files: each flag's
place on flat ground, its soldier spawns, its anti aircraft gun, its boat's water, and a check that a soldier can walk
from the flag to a beach. Prints the C++ table.

    python -I tools/coral_conquest_layout.py <game root>

Coral Sea's heightfield (terrain-00.fbrb, Terrains/Coral_sea/Coral_sea.Heightfield-000.res): a box (min x y z, max x y
z: -1024 0 -1024 to 1024 250 1024), six words, then 2048 x 2048 little endian u16 from byte 48, row major; a metre a
cell, x = column - 1024, z = row - 1024, height = value x 250 / 65535 (the level's placed trees and rocks stand within
a metre of it). The sea is at 61.5 m.
"""
import argparse
import heapq
import math
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fbrb_extract  # noqa: E402
import level_objects  # noqa: E402

WATER = 61.5
# The flags' places as chosen (TekRantGaming, 17 Nov 2026: "on each island in places that would make sence"): near
# these, the flattest ground within 10 m is taken.
WANT = {'A': (-327, 67), 'B': (378, 263), 'C': (-8, -33), 'D': (-331, -230), 'E': (421, -105)}
# Each flag's reason to be there (TekRantGaming, 17 Nov 2026: "a dock, a reason for the flag to exist, maybe a village
# or a hut or a house here or there ... make it look like a professional conquest map like the other maps"): Wake
# Island's and Coral Sea's own buildings and props. (name, footprint radius m, most rise across it m, nearest and
# farthest from the flag m, facing: 'flag' or 'sea'.)
HOUSE, T02, TOWER = ('beachhouse_t01', 9, 1.2, 16, 44, 'flag'), ('beachhouse_t02', 8, 1.0, 16, 44, 'flag'), ('guardtower_t01', 6, 0.9, 10, 30, 'sea')
BUNKER, PILLBOX, STORE = ('mil_bunker_t01v01', 7, 1.0, 14, 38, 'sea'), ('pillboxbunker', 5, 1.0, 10, 30, 'sea'), ('storeroom_t01', 9, 1.2, 14, 40, 'flag')
SHED = ('shed_t01v01', 4, 0.8, 10, 40, 'flag')  # Iwo Jima's
WATER_TOWER, SANDBAGS = ('watertower_t01v01_br', 4, 0.8, 14, 36, 'flag'), ('barriersandbagcorner_1', 1.5, 0.6, 6, 12, 'sea')
def small(name, near=5, far=24):
    return (name, 1.0, 0.5, near, far, 'flag')
BOX, DRUM, BOOM, PALLET, PLANKS = small('box_medium'), small('oildrumempty_t01v01_br_dy'), small('oildrumexplosive_t01v01_br_dy'), small('pallet_t01v01_br_dy'), small('pileplanks_t01v01_br')
# (Not Wake Island's gas cylinders: their model lies on its side, and Wake Island stands it up with its forward axis.)
TIRE, LOCKER, PROPANE, SIGN = small('tire'), small('locker_01'), small('propanetank'), small('signpost', 8, 20)
TABLE, CHAIR, ANTENNA1, ANTENNA2, HEDGEHOG = small('gardentable', 10, 30), small('gardenchair', 10, 30), small('antenna_01', 10, 30), small('antenna_02', 10, 30), ('metal_hedgehog_t01v01', 1.0, 0.8, 10, 40, 'sea')
KITS = {
    'A': [TOWER, BUNKER, SHED, SANDBAGS, SANDBAGS, SANDBAGS, SANDBAGS, BOX, BOX, BOX, DRUM, DRUM, BOOM, PALLET, SIGN],  # OUTPOST
    'B': [HOUSE, HOUSE, T02, T02, WATER_TOWER, PALLET, PLANKS, PLANKS, TIRE, TIRE, TABLE, CHAIR, CHAIR, BOX, DRUM],  # FISHING VILLAGE
    'C': [STORE, SHED, ANTENNA1, ANTENNA2, BUNKER, SANDBAGS, SANDBAGS, LOCKER, LOCKER, PROPANE, BOOM, DRUM, BOX, BOX],  # SIGNAL STATION
    'D': [PILLBOX, PILLBOX, SANDBAGS, SANDBAGS, SANDBAGS, SANDBAGS, HEDGEHOG, HEDGEHOG, HEDGEHOG, HEDGEHOG, BOX, BOX, DRUM],  # RIDGE
    'E': [T02, HOUSE, TOWER, SHED, SANDBAGS, SANDBAGS, HEDGEHOG, HEDGEHOG, HEDGEHOG, BOX, BOX, DRUM, BOOM, PALLET, SIGN],  # BEACH
}
DOCK = {'A', 'C', 'D', 'E'}  # B's harbour has its own jetties and boat house
KEYS = {'A': 'CQ_MP_BASE_CANAL_OUTPOST', 'B': 'CQ_MP_BASE_IWO_HUT', 'C': 'CQ_MP_BASE_WAKE_SOUTH_BASE',
        'D': 'CQ_MP_BASE_CANAL_HILL', 'E': 'CQ_MP_BASE_WAKE_BEACH'}


def dbx_nodes(d):
    """A binary dbx as (tag, attrs, value, children) nodes (as tools/level_objects.py reads it)."""
    start, count = struct.unpack('>I', d[8:12])[0], struct.unpack('>I', d[20:24])[0]
    base = 28 + (count - 1) * 4
    strs = []
    for k in range(count - 1):
        at = base + struct.unpack('>I', d[28 + k * 4:32 + k * 4])[0]
        strs.append(d[at:d.index(b'\x00', at)].decode('latin-1'))
    pos = [start]

    def vi():
        v, sh = 0, 0
        while True:
            c = d[pos[0]]
            pos[0] += 1
            v |= (c & 0x7F) << sh
            sh += 7
            if not c & 0x80:
                return v

    S = lambda i: strs[i - 1] if 0 < i <= len(strs) else ''

    def node():
        tag = vi()
        if tag == 0:
            return None
        fl = d[pos[0]]
        pos[0] += 1
        attrs = dict((S(vi()), S(vi())) for _ in range(fl & 15))
        kind, val = (fl >> 4) & 7, None
        if kind == 2:
            val = S(vi())
        elif kind == 6:
            c = vi()
            val = d[pos[0]:pos[0] + c]
            pos[0] += c
        elif kind == 7:
            c = vi()
            size = d[pos[0]]
            pos[0] += 1
            val = d[pos[0]:pos[0] + c * size]
            pos[0] += c * size
        kids = []
        if fl & 0x80:
            while True:
                n = node()
                if n is None:
                    break
                kids.append(n)
        return (S(tag), attrs, val, kids)
    return node()


def vegetation(game):
    """The level's trees, bushes and rocks (its forest's and model groups' physics: a transform each): (x, z, radius)."""
    _, entries, data = fbrb_extract.read(os.path.join(game, 'dist', 'xenon', 'levels', 'coral_sea', 'reduced-level-00.fbrb'))
    out = []
    for e in entries:
        n = e['name'].lower()
        if not (n.startswith('levels/coral_sea/') and n.endswith('_havokasset.dbx')):
            continue
        part = dbx_nodes(data[e['offset']:e['offset'] + e['size']])
        for inst in part[3]:
            tf = [c for c in inst[3] if c[1].get('name') == 'Transforms']
            assets = [c for c in inst[3] if c[1].get('name') == 'Assets']
            if not tf or not assets:
                continue
            m = struct.unpack('>%df' % (len(tf[0][2]) // 4), tf[0][2])
            for i, a in enumerate(assets[0][3]):
                kind = a[1].get('ref', '')
                radius = 1.5 if '/trees/' in kind else 3.0 if 'boulder' in kind or 'rock' in kind else 1.0  # a trunk, a rock, a bush
                out.append((m[i * 16 + 12], m[i * 16 + 14], radius))
    return out


class Ground:
    def __init__(self, game):
        _, entries, data = fbrb_extract.read(os.path.join(game, 'dist', 'xenon', 'levels', 'coral_sea', 'terrain-00.fbrb'))
        e = [e for e in entries if e['name'].endswith('.Heightfield-000.res')][0]
        raw = data[e['offset'] + 48:e['offset'] + 48 + 2048 * 2048 * 2]
        self.h = struct.unpack('<%dH' % (2048 * 2048), raw)

    def at(self, x, z):  # bilinear
        c, r = x + 1024.0, z + 1024.0
        c0, r0 = int(math.floor(c)), int(math.floor(r))
        fc, fr = c - c0, r - r0
        g = lambda rr, cc: self.h[rr * 2048 + cc] * 250.0 / 65535.0
        return (g(r0, c0) * (1 - fc) * (1 - fr) + g(r0, c0 + 1) * fc * (1 - fr) + g(r0 + 1, c0) * (1 - fc) * fr
                + g(r0 + 1, c0 + 1) * fc * fr)

    def open_water(self, x, z, r):  # no ground above the sea within r metres of the cell
        r0, c0 = int(round(z + 1024)), int(round(x + 1024))
        for dr in range(-r, r + 1):
            for dc in range(-r, r + 1):
                if dr * dr + dc * dc < r * r and self.h[(r0 + dr) * 2048 + c0 + dc] * 250.0 / 65535.0 >= WATER:
                    return False
        return True

    def slope(self, x, z, r=3.0):
        a = [self.at(x + dx, z + dz) for dx, dz in ((r, 0), (-r, 0), (0, r), (0, -r))]
        return max(abs(a[0] - a[1]), abs(a[2] - a[3])) / (2 * r)

    def walk_to_beach(self, x, z, steepest=0.8, limit=1500):
        """The length of the shortest walk from (x, z) to the beach line, no 1 m step steeper than `steepest`."""
        cell = lambda r, c: self.h[r * 2048 + c] * 250.0 / 65535.0
        start = (int(round(z + 1024)), int(round(x + 1024)))
        best = {start: 0.0}
        todo = [(0.0, start)]
        while todo:
            d, (r, c) = heapq.heappop(todo)
            if d > best.get((r, c), 1e9) or d > limit:
                continue
            if cell(r, c) < 62.0:
                return d
            for dr, dc in ((1, 0), (-1, 0), (0, 1), (0, -1), (1, 1), (1, -1), (-1, 1), (-1, -1)):
                rr, cc, run = r + dr, c + dc, math.hypot(dr, dc)
                if abs(cell(rr, cc) - cell(r, c)) / run > steepest:
                    continue
                if d + run < best.get((rr, cc), 1e9):
                    best[(rr, cc)] = d + run
                    heapq.heappush(todo, (d + run, (rr, cc)))
        return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('game_root')
    a = ap.parse_args()
    g = Ground(a.game_root)
    objects = []
    for o in level_objects.placed_objects(a.game_root, 'coral_sea')[1]:
        bp = o['blueprint']
        if any(k in bp for k in ('clouds', 'wake_', 'skydome', 'carrier')):
            continue
        radius = 12 if ('bunker' in bp or 'radar' in bp) else 7 if 'boat_house' in bp else 5 if 'jetty' in bp else 3
        objects.append((o['m'][12], o['m'][14], radius))
    veg = vegetation(a.game_root)
    # The props also keep clear of the level's trees, bushes and rocks (the flags, spawns and guns were placed before).
    clear_prop = lambda x, z, extra=0: all(math.dist((x, z), (ox, oz)) > r + extra for ox, oz, r in objects + veg)
    clear = lambda x, z, extra=0: all(math.dist((x, z), (ox, oz)) > r + extra for ox, oz, r in objects)
    ok = lambda x, z, steep: g.at(x, z) > WATER + 0.8 and g.slope(x, z) < steep and clear(x, z)
    ring = lambda cx, cz, r, step: [(cx + r * math.cos(math.radians(t)), cz + r * math.sin(math.radians(t))) for t in range(0, 360, step)]
    ALL = []
    for k, (wx, wz) in sorted(WANT.items()):
        cands = [(g.slope(x, z) + 0.01 * r, x, z) for r in range(0, 11) for x, z in ring(wx, wz, r, 15)
                 if g.at(x, z) >= WATER + 1 and clear(x, z, 2)]
        _, fx, fz = min(cands)
        fx, fz = round(fx, 1), round(fz, 1)
        spawns = []
        for r in (6, 8, 10, 12, 14):
            for x, z in ring(fx, fz, r, 20):
                if ok(x, z, 0.3) and all(math.dist((x, z), p) > 5 for p in spawns):
                    spawns.append((x, z))
        spawns = sorted(spawns, key=lambda p: g.slope(*p))[:5]
        aa = next(((x, z) for r in range(12, 30, 2) for x, z in ring(fx, fz, r, 15)
                   if ok(x, z, 0.18) and all(math.dist((x, z), p) > 6 for p in spawns) and math.dist((x, z), (fx, fz)) > 8), None)
        boat = None  # the nearest water 2.5 m deep, 12 m or more from any shore, clear of the jetties
        for r in range(20, 200, 2):
            for x, z in ring(fx, fz, r, 5):
                if g.at(x, z) < WATER - 2.5 and g.open_water(x, z, 12) and clear(x, z, 8):
                    boat = (x, z)
                    break
            if boat:
                break
        # A dock from the beach out to the boat (jetty pieces 7.5 m long, their origin 3.7 m under the sea), the boat
        # alongside its far end, facing out to sea.
        dock = []
        if k in DOCK:
            dx, dz = boat[0] - fx, boat[1] - fz
            n = math.hypot(dx, dz)
            dx, dz = dx / n, dz / n
            t = 0.0
            while g.at(fx + dx * t, fz + dz * t) > WATER + 0.2 and t < 200:
                t += 0.5
            sx, sz = fx + dx * t, fz + dz * t
            for i in range(6):
                cx, cz = sx + dx * (3.75 + 7.5 * i), sz + dz * (3.75 + 7.5 * i)
                dock.append((cx, cz))
                if i >= 2 and g.at(cx + dx * 3.75, cz + dz * 3.75) < WATER - 2.5:
                    break
            ex, ez = dock[-1]
            for side in (1, -1):
                bx, bz = ex + dx * 1.5 - dz * 5.5 * side, ez + dz * 1.5 + dx * 5.5 * side
                if g.at(bx, bz) < WATER - 2.0:
                    boat = (bx, bz)
                    break
            boat_facing = (dx, dz)
        else:
            boat_facing = (fx - boat[0], fz - boat[1])
        taken = [(fx, fz, 6.0)] + [(x, z, 2.5) for x, z in spawns] + [(aa[0], aa[1], 3.0)] + [(x, z, 4.5) for x, z in dock]
        props = []
        for i, (name, rad, rise, near, far, facing) in enumerate(KITS[k]):
            best = None
            # A second, wider and rougher look: bunkers dug into the slope, houses on poles, the tower on its thick base.
            second = rise * (1.8 if rad < 4 else 2.0 if name == 'guardtower_t01' else 2.5)
            # A third, for a building the others found no room for among the trees (E's beach is narrow under a steep
            # hill; C's gully is wooded): further out, rougher ground (a house on poles).
            looks = [(rise, far), (second, min(far * 2.0, 45.0))] + ([(second * 1.3, 75.0)] if rad >= 4 else [])
            for max_rise, max_far in looks:
                for r in range(int(near), int(max_far) + 1, 2):
                    for t in range(0, 360, 10):
                        a = math.radians(t + 37 * i)  # each prop starts its search at another bearing
                        x, z = fx + r * math.cos(a), fz + r * math.sin(a)
                        hs = [g.at(x + rad * 0.7 * math.cos(math.radians(q)), z + rad * 0.7 * math.sin(math.radians(q)))
                              for q in range(0, 360, 45)] + [g.at(x, z)]
                        if min(hs) < WATER + 0.6 or max(hs) - min(hs) > max_rise or not clear_prop(x, z, rad - 2.5):
                            continue
                        # A house stays on the flag's level; a bunker, pillbox or tower may look down on it from a rise.
                        if rad >= 4 and abs(sum(hs) / len(hs) - g.at(fx, fz)) > (8 if 'house' in name or name in (STORE[0], SHED[0]) else 25):
                            continue
                        if any(math.dist((x, z), (ox, oz)) < rad + orad for ox, oz, orad in taken):
                            continue
                        best = (x, z, sum(hs) / len(hs), max(hs) - min(hs))
                        break
                    if best:
                        break
                if best:
                    break
            if not best:
                print('// %s: no place for %s' % (k, name))
                continue
            x, z, y, rise_used = best
            if facing == 'flag':
                fdx, fdz = fx - x, fz - z
            else:  # away from the island: towards the lowest ground 15 m round it
                low = min(range(0, 360, 15), key=lambda q: g.at(x + 15 * math.cos(math.radians(q)), z + 15 * math.sin(math.radians(q))))
                fdx, fdz = math.cos(math.radians(low)), math.sin(math.radians(low))
            taken.append((x, z, rad))
            props.append((name, x, y, z, fdx, fdz))
            if name == 'beachhouse_t01':  # on its stone foundation, or on poles where the ground falls away, as Wake Island's
                props.append(('stoneground' if rise_used <= 1.2 else 'poleground', x, y, z, fdx, fdz))
        for x, z in dock:
            props.append(('jettysmall_1', x, WATER - 3.7, z, dx, dz))
        # Paths of duckboards (Iwo Jima's ground_boards: 6 m long along their forward axis, laid end to end as Iwo Jima
        # lays them, 6 m apart), each tilted to the ground under it: from the beach where the dock starts (or the
        # harbour's shore) to the flag, and from the flag to each building's front. None in the water, on ground
        # steeper than 0.7 or too uneven for a straight board, on a trunk, rock or prop, in the flag's circle's middle,
        # inside a building, or across another path's board.
        if not dock:  # B: its shore towards its boat
            bdx, bdz = boat[0] - fx, boat[1] - fz
            n = math.hypot(bdx, bdz)
            bdx, bdz = bdx / n, bdz / n
            t = 0.0
            while g.at(fx + bdx * t, fz + bdz * t) > WATER + 0.2 and t < 200:
                t += 0.5
            shore = (fx + bdx * t, fz + bdz * t)
        else:
            shore = (sx, sz)
        buildings = [(px, pz, dict((kk[0], kk[1]) for kk in KITS[k])[pn]) for pn, px, py, pz, _, _ in props
                     if pn in ('beachhouse_t01', 'beachhouse_t02', 'storeroom_t01', 'mil_bunker_t01v01', 'guardtower_t01',
                               'pillboxbunker', 'shed_t01v01', 'watertower_t01v01_br')]
        smalls = [(px, pz) for pn, px, py, pz, _, _ in props if pn not in [b for b in ('jettysmall_1',)]]
        legs = [(shore, (fx, fz))]
        for bx2, bz2, brad in buildings:
            ux, uz = fx - bx2, fz - bz2
            n = math.hypot(ux, uz)
            legs.append(((fx, fz), (bx2 + ux / n * (brad + 1.0), bz2 + uz / n * (brad + 1.0))))
        boards = []
        for (ax0, az0), (ax1, az1) in legs:
            length = math.dist((ax0, az0), (ax1, az1))
            if length < 6:
                continue
            ldx, ldz = (ax1 - ax0) / length, (az1 - az0) / length
            t2 = 3.0
            while t2 + 2.0 <= length:
                x, z = ax0 + ldx * t2, az0 + ldz * t2
                t2 += 6.0
                h = g.at(x, z)
                if h < WATER + 0.3 or g.slope(x, z, 2.5) > 0.7 or math.dist((x, z), (fx, fz)) < 7:
                    continue
                # the board's ends and sides: a straight board where the ground is near a plane under it
                h0, h1 = g.at(x - ldx * 3, z - ldz * 3), g.at(x + ldx * 3, z + ldz * 3)
                c0, c1 = g.at(x + ldz, z - ldx), g.at(x - ldz, z + ldx)
                if min(h0, h1) < WATER + 0.3 or abs((h0 + h1) / 2 - h) > 0.4:
                    continue
                if any(math.dist((x, z), (bx2, bz2)) < brad for bx2, bz2, brad in buildings):
                    continue
                if any(math.dist((x, z), (ox, oz)) < r + 0.8 for ox, oz, r in objects + veg):
                    continue
                if any(math.dist((x + ldx * e, z + ldz * e), q) < 1.2 for q in smalls for e in (-2.5, 0, 2.5)):
                    continue
                if any(math.dist((x, z), (bb[0], bb[2])) < 6.5 and abs(ldx * bb[3] + ldz * bb[4]) < 0.98 or
                       math.dist((x, z), (bb[0], bb[2])) < 5.5 for bb in boards):
                    continue
                # the ground's slope along the board (end to end) and across it (1 m each side): its normal
                sa, sc = (h1 - h0) / 6.0, (c1 - c0) / 2.0
                gx, gz = sa * ldx - sc * ldz, sa * ldz + sc * ldx
                nn = math.sqrt(gx * gx + 1 + gz * gz)
                boards.append((x, max(h, (h0 + h1) / 2) + 0.03, z, ldx, ldz, -gx / nn, -gz / nn))
        for x, y, z, ldx, ldz, ux, uz in boards:
            props.append(('ground_boards', x, y, z, ldx, ldz, ux, uz))
        # A supply landing at the dock's head: crates and drums beside where the dock meets the beach.
        if dock:
            for j, (name, side, back) in enumerate((('box_medium', 3.0, 2.0), ('box_medium', 3.6, 3.2),
                                                     ('oildrumempty_t01v01_br_dy', -3.0, 2.5), ('box_medium_dark_e', 3.2, 4.4))):
                x, z = sx - dx * back - dz * side, sz - dz * back + dx * side
                if g.at(x, z) > WATER + 0.3 and all(math.dist((x, z), (ox, oz)) > r + 0.6 for ox, oz, r in objects + veg):
                    props.append((name, x, g.at(x, z), z, dx, dz))
        # Telegraph poles along the main paths, 20 m apart, 3 m to one side, and the wire between each two (Wake
        # Island's: its wire's middle between the poles, 6.5 m up, turned across the span).
        for (ax0, az0), (ax1, az1) in legs[:3]:
            length = math.dist((ax0, az0), (ax1, az1))
            if length < 25:
                continue
            ldx, ldz = (ax1 - ax0) / length, (az1 - az0) / length
            poles = []
            t2 = 4.0
            while t2 <= length:
                x, z = ax0 + ldx * t2 - ldz * 3.0, az0 + ldz * t2 + ldx * 3.0
                if (g.at(x, z) > WATER + 0.5 and all(math.dist((x, z), (ox, oz)) > r + 0.8 for ox, oz, r in objects + veg)
                        and not any(math.dist((x, z), (bx2, bz2)) < brad + 1 for bx2, bz2, brad in buildings)):
                    poles.append((x, g.at(x, z), z))
                t2 += 20.0
            for x, y, z in poles:
                props.append(('lamppost_01', x, y, z, -ldz, ldx))
            for (x0, y0, z0), (x1, y1, z1) in zip(poles, poles[1:]):
                if 15 < math.dist((x0, z0), (x1, z1)) < 25:
                    props.append(('wire_13m', (x0 + x1) / 2, (y0 + y1) / 2 + 6.5, (z0 + z1) / 2, -(z1 - z0), x1 - x0))
        if False:  # (lamp posts every third board: replaced by the pole lines)
            for i3, (x, y, z, ldx, ldz, ux, uz) in enumerate(boards):
                if i3 % 3 == 1:
                    lx, lz = x - ldz * 2.5, z + ldx * 2.5
                    if g.at(lx, lz) > WATER + 0.5 and all(math.dist((lx, lz), (ox, oz)) > r + 0.5 for ox, oz, r in objects + veg):
                        props.append(('lamppost_01', lx, g.at(lx, lz), lz, ldx, ldz))
        ALL.append((k, props, boat, boat_facing))
        walk = g.walk_to_beach(fx, fz)
        P = lambda p: '{%s, %s, %s}' % (round(p[0], 1), round(g.at(*p) + 0.3, 2), round(p[1], 1))
        print('// %s: ground slope %.2f, a %s walk to the beach' % (k, g.slope(fx, fz), '%.0f m' % walk if walk is not None else 'NO'))
        print('{\'%s\', "%s", {%s, %s, %s}, {%s}, %d, %s, {%s, %s, %s}},' % (
            k, KEYS[k], fx, round(g.at(fx, fz), 2), fz, ', '.join(P(p) for p in spawns), len(spawns), P(aa),
            round(boat[0], 1), WATER, round(boat[1], 1)))
    print('// The props: flag, blueprint, x, y, z, facing x, z; the boats (moved beside the docks) and their facing.')
    for k, props, boat, (bfx, bfz) in ALL:
        n = math.hypot(bfx, bfz)
        print('// %s boat {%.1f, %.1f}, facing {%.3f, %.3f}' % (k, boat[0], boat[1], bfx / n, bfz / n))
        for pr in props:
            name, x, y, z, fdx, fdz = pr[:6]
            ux, uz = pr[6:8] if len(pr) > 6 else (0.0, 0.0)
            n = math.hypot(fdx, fdz)
            print("{'%s', \"%s\", %.1f, %.2f, %.1f, %.3f, %.3f, %.3f, %.3f}," % (k, name, x, y, z, fdx / n, fdz / n, ux, uz))


if __name__ == '__main__':
    main()
