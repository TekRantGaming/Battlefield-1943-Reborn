"""The colour of the Isle of Arran, one for each square metre (docs/r2d/arran.md): the kinds of ground of kind.npz in their colours, changed by
height, steepness and wetness and by patches of many sizes, so that no kind of ground ends in a line and nothing repeats. make_land.py
packs it. The game's own pictures of grass, rock, sand and earth lie on it and give it its grain.

paint(land, kinds_of(land, kind)) gives 2048 x 2048 x 3, how much light the ground gives back (0 to 1, linear). The game's own ground gives back 3 to 15
hundredths; a slope in the sun of noon makes six times that on the screen, so what gives back more than 15 burns out to white there.
"""
import json
import os

import numpy as np
from scipy.ndimage import distance_transform_edt, gaussian_filter, gaussian_filter1d, map_coordinates, zoom
from scipy.spatial import cKDTree

N = 2048


def back(r, g, b):
    """a colour of ground: how much red, green and blue it gives back, in hundredths"""
    return np.array([r, g, b], np.float32) / 100


def screen(v):
    """0 to 1 as a screen's picture holds it: more steps for what is dark"""
    v = np.clip(v, 0, 1)
    return np.where(v <= .0031308, v * 12.92, 1.055 * v ** (1 / 2.4) - .055)


def soft(t):
    t = np.clip(t, 0, 1)
    return t * t * (3 - 2 * t)


def patches(rng, size):
    """soft patches about `size` metres wide, mean 0, spread 1"""
    k = max(1, int(size // 6))
    n = N // k + 4
    a = gaussian_filter(rng.standard_normal((n, n)).astype(np.float32), size / k / 2.2, mode='wrap')
    a = gaussian_filter(zoom(a, k, order=1)[:N, :N], k * .5) if k > 1 else a[:N, :N]
    return (a - a.mean()) / a.std()


def mix(a, b, t):
    return a + (b - a) * t[..., None]


def running(h, steep, a, level=False):
    """`a` drawn out along the way that water takes down a slope: streaks some 20 m long on walls, `a` itself on flat ground. `level`: drawn out
    along the wall instead, as the joints of granite lie."""
    down = gaussian_filter(h, 3)
    gr, gc = np.gradient(down)
    length = np.hypot(gr, gc) + 1e-6
    gr, gc = gr / length, gc / length
    if level:
        gr, gc = -gc, gr
    r0, c0 = np.mgrid[0:N, 0:N].astype(np.float32)
    total, count = a.copy(), 1
    for way in (-1.5, 1.5):
        r, c = r0.copy(), c0.copy()
        for _ in range(7):
            at = [r, c]
            r, c = r + way * map_coordinates(gr, at, order=1, mode='nearest'), c + way * map_coordinates(gc, at, order=1, mode='nearest')
            total += map_coordinates(a, [r, c], order=1, mode='nearest')
            count += 1
    total /= count
    total *= 1 / max(1e-6, total[steep > 40].std())
    return mix(a[..., None], total[..., None], soft((steep - 18) / 14))[..., 0]


def joints(h, steep, a, b):
    """Lines and bands on rock: on high walls they run down with the water (`a`), on slopes that one walks or drives along they lie level (`b`). Who
    looks along such a slope sees everything drawn together, and what ran down it was a row of smears."""
    return mix(running(h, steep, b, True)[..., None], running(h, steep, a)[..., None], .75 * soft((gaussian_filter(steep, 4) - 55) / 11))[..., 0]


class Slopes:
    """What runs down the land: rain, stones, the wet under a ledge. Each is many drops that go down the steepest way, a metre a step."""

    def __init__(self, h, rng):
        self.rng = rng
        self.h = gaussian_filter(h, 1.5)
        gr, gc = np.gradient(self.h)
        rise = np.hypot(gr, gc)
        self.steep = np.degrees(np.arctan(rise)).astype(np.float32)
        self.gr, self.gc = (gr / (rise + 1e-4)).astype(np.float32), (gc / (rise + 1e-4)).astype(np.float32)

    def run(self, start, steps, left):
        """`start`: how many drops begin in each square metre. `left`: how much of a drop each step leaves behind, by place; 0 keeps it
        whole and counts its way. How much came by, or how much stayed."""
        k = np.repeat(np.arange(N * N), self.rng.poisson(np.maximum(start, 0).ravel()))
        r = (k // N).astype(np.float32) + self.rng.random(len(k), np.float32)
        c = (k % N).astype(np.float32) + self.rng.random(len(k), np.float32)
        gr, gc, total, much = self.gr.ravel(), self.gc.ravel(), np.zeros(N * N, np.float32), np.ones(len(k), np.float32)
        left = None if left is None else left.ravel()
        for _ in range(steps):
            at = r.astype(np.int32).clip(0, N - 1) * N + c.astype(np.int32).clip(0, N - 1)
            if left is None:
                total += np.bincount(at, minlength=N * N)
            else:
                stays = much * left[at]
                total += np.bincount(at, stays, minlength=N * N)
                much -= stays
            r, c = r - gr[at], c - gc[at]
        return total.reshape(N, N)


def granite(h, rng):
    """How light the walls are (1 on the whole), where loose stones lie below them and where they are wet. Water has cut gullies, the ribs between
    them are bare and light; upright joints, never for long in a line; stones gather at the foot of a wall, and it stays wet under a ledge."""
    s = Slopes(h, rng)
    n40, n13, n6, n3 = [patches(rng, size) for size in (40, 13, 6, 3)]
    wall = soft((s.steep - 33) / 13)
    rain = gaussian_filter(np.log1p(s.run((h > 0) * .6, 110, None)), 1)
    gully = soft((rain - gaussian_filter(rain, 11) - .25) / 1.5) * soft((gaussian_filter(rain, 2) - 2.2) / 1.5)
    joint = joints(h, s.steep, (n6 + .6 * n3) / 1.17, (n6 + .9 * n3) / 1.35)
    light = -.34 * gully - .24 * np.exp(-(joint / .17) ** 2) * soft(.5 + n13) + .09 * np.clip(joint, -1.5, 1.5) + .05 * n40
    for fine, wide, much in ((2.4, 5.5, .32), (4, 11, .11)):  # bent out is a rib, bent in a hollow. (The ledges of the land, 5 m apart, would be stripes.)
        light += np.clip((gaussian_filter(h, fine) - gaussian_filter(h, wide)) * much, -.2, .2)
    # a stone runs on where it is steep and stays where it is not
    stays = np.interp(s.steep, [18, 30, 37, 42], [.3, .07, .02, 0]).astype(np.float32)
    stones = s.run(.8 * (s.steep > 46), 150, stays)
    scree = soft((gaussian_filter(stones, 1.9) * (1 + .45 * n6) - .2) / 1.1) * soft((44 - s.steep) / 7)
    # the brink of a ledge: steep here and not five metres further up
    r, c = np.mgrid[0:N, 0:N].astype(np.float32)
    above = map_coordinates(s.steep, [r + 5 * s.gr, c + 5 * s.gc], order=1, mode='nearest')
    brink = (s.steep > 46) & (above < 38) & (n13 + .5 * n3 > .35)
    wet = soft(gaussian_filter(s.run(1.5 * brink, 26, np.full((N, N), .07, np.float32)), .8) / .55)
    return 1 + light * wall, scree, wet * wall * (.35 + .65 * soft((s.steep - 54) / 10))


def burns(source, h):
    """The burns of `source`/burns.json, [{"way": [[x, y], ..]}, ..], x east and y north: how far each square metre is from the side of a
    burn's bed (below 0 in the bed), and how steep the burn runs there. The land's own maker cuts the beds as wide as they are here."""
    off, fall = np.full((N, N), 1e6, np.float32), np.zeros((N, N), np.float32)
    name = os.path.join(source, 'burns.json')
    if not os.path.exists(name):
        return off, fall
    with open(name, encoding='utf8') as f:
        ways = [np.array(b['way'], float) for b in json.load(f)]
    for way in ways:
        gone = np.r_[0, np.cumsum(np.hypot(*np.diff(way, axis=0).T))]
        k = np.arange(0, gone[-1], 1.)
        c = gaussian_filter1d(np.interp(k, gone, way[:, 0]), 2, mode='nearest') + N / 2
        r = N / 2 - gaussian_filter1d(np.interp(k, gone, way[:, 1]), 2, mode='nearest')
        wide = 1.15 + .35 * np.sin(k * .37 + np.sin(k * .11) * 2)
        down = gaussian_filter1d(-np.gradient(gaussian_filter1d(map_coordinates(h, [r, c], order=1, mode='nearest'), 2)), 2)
        r0, r1, c0, c1 = [int(v) for v in (max(r.min() - 9, 0), min(r.max() + 10, N), max(c.min() - 9, 0), min(c.max() + 10, N))]
        rows, cols = np.mgrid[r0:r1, c0:c1]
        far, at = cKDTree(np.c_[r, c]).query(np.c_[rows.ravel(), cols.ravel()], distance_upper_bound=8)
        near = np.isfinite(far).reshape(rows.shape)
        at = np.where(np.isfinite(far), at, 0).reshape(rows.shape)
        d = np.where(near, far.reshape(rows.shape) - wide[at], 1e6)
        box = (slice(r0, r1), slice(c0, c1))
        fall[box] = np.where(d < off[box], down[at], fall[box])
        off[box] = np.minimum(off[box], d)
    return off, fall


def kinds_of(land, kind, burn=None):
    """how much of each kind lies in each square metre, 0 to 1, with ragged edges: a field of earth has no straight side. What lies in a
    trench, in a crater, on a road or right beside them stays where it is."""
    rng = np.random.default_rng(1707)
    part = dict(zip([str(n) for n in kind['names']], kind['w'].astype(np.float32) / 255))
    still = soft((land['td'] - 1) / 3) * soft(land['cr'] - 1.1) * (1 - .8 * soft(gaussian_filter(part['path'], 2) * 3))
    r, c = np.mgrid[0:N, 0:N].astype(np.float32)
    at = [v + still * (1.5 * patches(rng, 11) + 1.1 * patches(rng, 5) + .45 * patches(rng, 3)) for v in (r, c)]
    for name in part:
        part[name] = map_coordinates(part[name], at, order=1, mode='nearest')
    # A road is a worn strip, with what grows beside it reaching in from both sides. Yards and the airstrip stay whole.
    near = land['near']
    yard = soft(gaussian_filter(np.where(near > 2.2, part['path'], 0), 2.5) * 4)
    worn = np.maximum(soft(.5 - (near + .75 + .5 * patches(rng, 7) + .3 * patches(rng, 3)) / 1.5), yard)
    beside = {name: gaussian_filter(part[name], 5) + always for name, always in (('grass', .05), ('dry', .05), ('heather', 0), ('mud', 0), ('burnt', 0))}
    total = sum(beside.values())
    for name in beside:
        part[name] = part[name] + part['path'] * (1 - worn) * beside[name] / total
    part['path'] = part['path'] * worn
    # Fire and shells leave no carpet of earth: between the craters tongues and islands of what grew there are still alive.
    earth = part['burnt'] + part['mud']
    free = soft((land['td'] - 2.5) / 3) * soft((land['cr'] - 1.25) / .5) * (1 - soft(gaussian_filter(part['path'], 2) * 3)) * soft((land['foot'] - 3) / 5)
    alive = (.55 * patches(rng, 46) + .75 * patches(rng, 19) + .4 * patches(rng, 8)) / 1.01
    alive = soft((alive + .95 - 1.05 * gaussian_filter(earth, 6)) / .65) * free
    around = {name: gaussian_filter(part[name], 28) * share + always for name, share, always in (('grass', .8, .25), ('dry', 1.3, .55), ('heather', .5, 0))}
    total = sum(around.values())
    for name in around:
        part[name] = part[name] + earth * alive * around[name] / total
    for name in ('burnt', 'mud'):
        part[name] = part[name] * (1 - alive)
    # No earth and no sand lies on a bank of more than 35 degrees, but for trenches and craters: it is overgrown, and a wall is bare rock.
    # (Their pictures lie on from above and are drawn out there.)
    steep = np.degrees(np.arctan(np.hypot(*np.gradient(gaussian_filter(land['h'], 1)))))
    bank = soft((steep - 31.5 + 1.5 * patches(rng, 6)) / 6) * soft((land['td'] - 2.5) / 3) * soft((land['cr'] - 1.25) / .5)
    for name in ('burnt', 'mud', 'path', 'sand'):
        part['dry'] = part['dry'] + part[name] * bank * .6
        part['grass'] = part['grass'] + part[name] * bank * .4
        part[name] = part[name] * (1 - bank)
    # Nothing grows on a wall. The ground's programs draw rock from 39 degrees on whatever lies there, so it has to have the colour of rock.
    wall = soft((steep - 41 + 2.5 * patches(rng, 9) + 1.5 * patches(rng, 4)) / 7)
    # (and the crest between two walls is too narrow for grass)
    between = gaussian_filter((steep > 42).astype(np.float32), 4) + .1 * patches(rng, 9) + .06 * patches(rng, 4)
    wall = np.maximum(wall, soft((between - .48) / .3) * (1 - soft(gaussian_filter(part['path'], 2) * 3)))
    for name in ('grass', 'dry', 'heather'):
        part['rock'] = part['rock'] + part[name] * wall
        part[name] = part[name] * (1 - wall)
    # A burn runs over gravel and has a strip of it at both sides, here wider and there narrower. No road and no trench gives way to it.
    if burn is not None:
        rng = np.random.default_rng(1746)
        bed = soft((.95 + .5 * patches(rng, 9) + .3 * patches(rng, 4) - burn[0]) / 1.1) * soft(land['near'] / 1.2) * soft((land['td'] - 2) / 2)
        for name in part:
            part[name] = part[name] * (1 - bed)
        part['stones'] = part['stones'] + bed
    return part


def paint(land, part, burn=None):
    """`part`: what kinds_of says, `burn`: what burns says"""
    h = land['h']
    rng = np.random.default_rng(1943)
    wide, n70, n28, n11, n5 = [patches(rng, s) for s in (200, 70, 28, 11, 5)]
    m70, m28, m11, m3 = [patches(rng, s) for s in (70, 28, 11, 3)]
    smooth = gaussian_filter(h, 2)
    steep = np.degrees(np.arctan(np.hypot(*np.gradient(smooth))))
    hollow, dip = gaussian_filter(h, 14) - smooth, gaussian_filter(h, 3) - h  # above 0 in hollows, of 30 m and of a crater's size
    wet = soft(.45 + hollow * .35 + .25 * n70 - (h - 20) / 160 - (steep - 12) / 60)
    warp = .55 * n28 + .35 * n11 + .2 * n5
    runs = joints(h, steep, (m3 + .8 * n5) / 1.28, (m3 + .8 * n5) / 1.28)
    out = np.zeros((N, N, 3), np.float32)

    def lay(name, colour):
        out[:] += colour * part[name][..., None]

    # meadow: a cool green, fresh in hollows and low down, olive on the backs
    c = mix(back(5.0, 6.4, 3.2), back(3.5, 5.2, 2.5), np.clip(wet + .25 * warp, 0, 1))
    lay('grass', mix(c, back(6.9, 7.2, 3.9), np.clip(.26 * n11 + .2 * n28 - .12 + .2 * (1 - wet), 0, .55)))
    # moor: straw and olive
    c = mix(back(8.1, 7.6, 4.9), back(5.3, 5.7, 3.2), soft(.5 + .5 * warp))
    lay('dry', mix(c, back(4.1, 5.1, 2.5), np.clip(.35 * wet + .2 * n11, 0, .5)))
    # heather: brown stems, a dull purple in patches, grass between
    c = mix(back(3.8, 3.2, 2.5), back(4.7, 3.4, 3.6), soft(.42 + .42 * m28 + .25 * m11 + .12 * n5))  # (the plants' own: 4.1, 2.8, 2.7)
    lay('heather', mix(c, back(4.7, 4.7, 2.6), np.clip(.3 * n11 + .2 * m11 - .05, 0, .5)))
    # granite: a warm grey, darker where water runs down, lichen in patches, moss where it is low and less steep
    c = mix(back(5.7, 5.5, 5.0), back(4.5, 4.35, 4.0), soft(.5 + .4 * m70 + .3 * m28))
    c = mix(c, back(2.4, 2.35, 2.2), np.clip(.3 * runs + .14 * n11 - .06, 0, .75))
    c = mix(c, back(5.3, 5.6, 4.0), np.clip(soft(.9 * m11 + .5 * n28 - .45) * .55, 0, 1))
    # Goat Fell's upper part: pale granite, tongues of light scree down the slope, green between them wherever a foot would stand
    top = soft((h - 62) / 60)
    c = mix(c, back(7.2, 7.0, 6.4), .5 * top)
    c = mix(c, back(8.2, 7.9, 7.1), top * np.clip(soft(.3 * m28 - .75 * runs - .1) * .8, 0, 1))
    c = mix(c, back(3.6, 4.3, 2.3), np.clip(soft((44 - steep) / 16) * .5 + .22 * m11 + .1 * runs - .14 + (40 - np.minimum(h, 70)) / 260, 0, .62))
    c = mix(c, back(4.9, 5.6, 2.9), top * np.clip(soft(.9 * n11 + .7 * n28 + (46 - steep) / 20 - .55) * .7, 0, 1))
    # ledges: where a face leans back, grass and moss sit on its steps, in bands that lie level and end after some metres
    step = running(h, steep, (m3 + n5 + .7 * n11) / 1.58, True)
    c = mix(c, mix(back(3.7, 4.7, 2.4), back(5.2, 5.5, 3.2), soft(.5 + .5 * n11)), .85 * soft((step - .15 + .35 * n28) / .75) * soft((60 - steep) / 13))
    light, scree, drips = granite(h, rng)
    c = mix(c, c * np.array([1.1, .985, .94], np.float32), soft(.5 + .6 * m70))  # here and there a little pink
    c = mix(c * np.clip(light, .58, 1.45)[..., None], back(2.6, 2.6, 2.4), .5 * drips)
    lay('rock', mix(c, back(7.6, 7.25, 6.6) * (1 + .16 * n5 + .1 * m3)[..., None], .75 * scree))
    for name in ('grass', 'dry', 'heather'):  # stones lie on what grows below a wall, thinner and thinner
        out += (back(7.2, 6.9, 6.2) * (1 + .16 * n5)[..., None] - out / np.maximum(1e-3, sum(part[k] for k in ('grass', 'dry', 'heather', 'rock')))[..., None]) * (part[name] * .55 * scree)[..., None]
    lay('sand', mix(back(13.3, 11.8, 9.1), back(10.2, 9.0, 6.9), soft(.5 + .5 * warp)))
    # turned earth and peat: dark brown, darker where it is wet, dry clods on the edges
    c = mix(back(4.5, 3.95, 3.0), back(2.65, 2.35, 1.85), soft(.45 + .35 * m11 + .3 * n5 + dip * 1.1))
    lay('mud', mix(c, back(5.8, 5.1, 3.9), np.clip(.25 * n28 + .25 * n5 - .14 - dip * .5, 0, .45)))
    c = mix(back(2.35, 2.1, 1.7), back(1.4, 1.28, 1.1), soft(.5 + .4 * n5 + .3 * n11 + dip * .6))
    c = mix(c, back(4.0, 3.5, 2.7), np.clip(.5 * m28 + .25 * n5 - .15, 0, .7))  # bare earth
    lay('burnt', mix(c, back(4.7, 4.5, 4.15), np.clip(.45 * m11 + .3 * m3 - .42, 0, .6)))  # ash
    lay('stones', mix(back(7.3, 7.1, 6.5), back(4.5, 4.35, 4.0), soft(.5 + .5 * n5)))
    # gravel: light where wheels run, brown earth towards its edge
    c = mix(back(7.5, 6.9, 5.7), back(5.1, 4.7, 3.9), soft(.5 + .35 * n11 + .3 * n5))
    lay('path', mix(c, back(4.2, 3.75, 2.9), .7 * soft((land['near'] + 2.1 + .3 * n5) / 1.6) * (land['near'] < 2)))
    if burn is not None:
        # a burn's bed: dark and brown under still water, wet gravel at its edge, grey and white where it breaks over stones
        off, fall = burn
        rng = np.random.default_rng(1747)
        b6, b3, b2 = [patches(rng, s) for s in (6, 3, 2)]
        c = mix(back(2.3, 2.05, 1.5), back(4.3, 4.0, 3.3), soft(.4 + .35 * b6 + .3 * b2))
        c = mix(c, back(9.6, 9.5, 9.1), .85 * soft((fall + .03 * b6 - .1) / .1) * soft(.55 + .5 * b3 + .35 * b2))
        out = mix(out, c, soft((.45 - off) / .9) * np.minimum(1, part['stones']))
    # what lies deep is darker, most so in turned earth, backs and edges are lighter
    bare = np.clip(part['mud'] + part['burnt'], 0, 1)
    dip = dip * (1 - soft((steep - 36) / 8))  # the walls have their own light and dark
    out *= ((1 - (.34 + .2 * bare) * np.clip(dip * 1.15, -.45, 1) - .1 * np.clip(hollow * .16, -1, 1)) * (1 + .05 * n5 + .05 * wide))[..., None]
    # under water an even tone, darker where weed and rocks would be: the game's own sea floor lies on it
    floor = mix(np.array([.2, .2, .2], np.float32), np.array([.14, .15, .14], np.float32), soft(.35 + .45 * n28 + .3 * n11))
    return np.clip(mix(out, floor, soft((-h - .15) / 1.1)), 0, 1).astype(np.float32)


def in_bloom(colour, part, grows):
    """the same with a touch more purple where heather stands, so that no clump of it is seen coming in from afar: the plants' own colour, half way"""
    there = gaussian_filter(np.kron(np.isin(grows, (6, 7, 12)), np.ones((16, 16), np.float32)), 9) * np.clip(sum(part[n] for n in ('grass', 'dry', 'heather')), 0, 1)
    return np.clip(colour * (1 + there[..., None] * np.array([.08, .06, .11], np.float32)), 0, 1)


# what grows in a patch of 16 m: arran_ground.h has the numbers. From the meadow to the heather each list is only a little different from the next.
GROWTH = ('none', 'lawn', 'meadow', 'meadow with moor grass', 'moor', 'moor with some heather', 'moor with heather', 'heather', 'bracken', 'meadow with bracken', 'wet meadow', 'steep moor', 'steep heather',
          'lawn with thistles', 'meadow with thistles', 'lawn with foxgloves', 'meadow with foxgloves', 'bracken with foxgloves', 'lawn with cotton grass', 'meadow with cotton grass', 'moor with cotton grass',
          'moor with some bracken')
# what a few flowers make of a patch: 1 thistles beside roads and on trodden fields, 2 foxgloves at walls and woods, 3 cotton grass on the wet flats (flowers.npy of the land's folder)
FLOWERS = {1: {1: 13, 2: 14, 3: 14, 9: 14}, 2: {1: 15, 2: 16, 3: 16, 8: 17, 9: 17}, 3: {1: 18, 2: 19, 9: 19, 3: 20, 4: 20, 5: 20, 6: 20, 21: 20}}


def growth(land, part, flowers=None):
    """128 x 128: which of these grows in each patch of 16 m. Where earth, sand, a road or rock lies in it nothing grows all the same."""
    def whole(v):
        return v.reshape(128, 16, 128, 16).mean((1, 3))

    rng = np.random.default_rng(1310)
    h = np.maximum(land['h'], 0)
    steep = whole(np.degrees(np.arctan(np.hypot(*np.gradient(gaussian_filter(h, 3))))))
    here = [part[n] * (land['h'] > .2) for n in ('grass', 'dry', 'heather')]
    fields = whole(sum(here))
    green, straw, heather = [whole(gaussian_filter(v, 9)) + 1e-4 for v in here]  # with what lies around it, so that no patch stands out
    ragged = whole(patches(rng, 24))
    fern = whole(patches(rng, 60)) + .35 * ragged
    moor = (straw + heather) / (green + straw + heather) + .1 * ragged   # 0 in the meadow, 1 on the moor
    bloom = heather / (green + straw + heather) + .08 * ragged
    out = np.select([bloom > .6, bloom > .38, bloom > .16, moor > .6, moor > .3], [7, 6, 5, 4, 3], 2)
    ferny = (fern > .6) & (steep > 6) & (steep < 33) & (whole(h) > 5) & (whole(h) < 85)
    out[ferny & (out == 2)] = 9
    out[ferny & np.isin(out, (3, 4, 5))] = 8
    cliff = steep > 27      # no tufts on a steep face, they lie on it like combs; the mean of 16 m, single places in it are steeper
    out[cliff] = np.where(bloom[cliff] > .38, 12, 11)
    # soft rush on flat wet ground beside the river, which is water with land at both sides
    water = land['h'] < -.05
    sea = distance_transform_edt(distance_transform_edt(water) < 24) < 40
    wet = (distance_transform_edt(~(water & ~sea)) < 13) & ~water & (land['h'] < 3.2)
    out[(whole(wet * sum(here)) > .06) & (steep < 26)] = 10
    out[whole((land['foot'] < 11) | (land['near'] < 5)) > .4] = 1
    near = gaussian_filter((out == 8).astype(np.float32), .8, truncate=1.3) > 0      # bracken does not end at the line of a patch
    out[near & np.isin(out, (3, 4, 5))] = 21
    out[fields < .06] = 0
    grown = out.copy()
    for flower, on in FLOWERS.items() if flowers is not None else ():
        for without, mixed in on.items():
            out[(flowers == flower) & (grown == without)] = mixed
    return out.astype(np.uint8)
