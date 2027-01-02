"""The wheel tracks and trodden trails on the Isle of Arran's roads (docs/r2d/arran.md): three pictures of our own in the place of the ones that
the game's roads wear. make_land.py packs them, arran_tracks.h puts them into the level.

One round of them is 20 m of road, so that nothing comes back while one looks along it. Side by side lie three kinds of way, each in real size:
  a road    4.4 m, two lanes in which lorries and tanks have driven one over the other
  a track   3.0 m, one pair of narrow ruts
  a path    2.2 m, trodden by feet, without any wheel
The pictures are: how the ground leans (two numbers), how pale the earth is, and how much of it covers the grass.

  python -I port/reborn/data/arran/make_tracks.py OUT.png     shows them in the light of the evening
"""
import struct
import sys

import numpy as np
from scipy.ndimage import gaussian_filter, zoom

ROUND = 20.0                        # metres of way in one round
HIGH, WIDE = 2048, 512              # texels along and across
KINDS = {'road': (0, 256, 4.4), 'track': (256, 192, 3.0), 'path': (448, 64, 2.2)}   # first texel, texels, metres


def soft(v, a, b):
    t = np.clip((v - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


class Noise:
    """Noise without a seam along the way."""

    def __init__(self, seed):
        self.rng = np.random.default_rng(seed)

    def line(self, n, low, high):
        """along the way only: `low` to `high` waves in one round, mean 0, spread 1"""
        t = np.arange(n) / n * 2 * np.pi
        v = np.zeros(n)
        for k in range(low, high + 1):
            a, b = self.rng.normal(size=2) / k ** .7
            v += a * np.cos(k * t) + b * np.sin(k * t)
        return v / v.std()

    def field(self, shape, cell, size):
        """grains of `size` metres on points of `cell` = (along, across) metres, mean 0, spread 1"""
        v = gaussian_filter(self.rng.normal(size=shape), (size / cell[0] / 2, size / cell[1] / 2), mode=('wrap', 'nearest'))
        return v / v.std()


def rut(h, pale, x, y, middle, half, depth, tread, pitch, lug, there, phase=0.0):
    """One wheel's print over what lies there. middle, depth, there: along the way; tread: 'v' a tyre's, '|' a tank's, '' a worn one."""
    s = (x - middle[:, None]) / half
    a = np.abs(s)
    m = (1 - soft(a, .8, 1.1)) * there[:, None]
    if tread == 'v':
        t = np.abs((y / pitch + a * .9 + phase + (s > 0) * .5) % 1 - .5) * 4 - 1
    elif tread == '|':
        t = np.abs((y / pitch + .05 * np.sin(s * 3) + phase) % 1 - .5) * 4 - 1
    else:
        t = np.zeros_like(h)
    t = np.clip(t * 1.6, -1, 1) * (1 - soft(a, .72, .98))
    lip = np.exp(-((a - 1.3) / .24) ** 2) * depth[:, None] * .5 * there[:, None]
    h += m * (.25 * h - depth[:, None] + t * lug - h) + lip * (1 - m)
    pale += m * (.12 * t - .05 - pale * .5) + .10 * lip / np.maximum(depth[:, None], 1e-3) * (1 - m)


def heights(kind, n_along, n_across, metres):
    """-> height in metres, how pale, how much it covers, on a grid of points"""
    o = Noise({'road': 11, 'track': 23, 'path': 37}[kind])
    cell = (ROUND / n_along, metres / n_across)
    y = (np.arange(n_along) + .5)[:, None] * cell[0]
    x = ((np.arange(n_across) + .5) * cell[1] - metres / 2)[None, :]
    shape = (n_along, n_across)
    clods, grain, patch = o.field(shape, cell, .09), o.field(shape, cell, .035), o.field(shape, cell, .5)
    h = .0035 * clods + .0012 * grain + .006 * patch
    pale = .05 * clods + .04 * grain + .10 * patch
    one = np.ones(n_along)
    edge = .5 * o.field(shape, cell, .22) + .8 * o.field(shape, cell, .7)

    def strength(low, rest=.0):
        """comes and goes along the way, a few metres for it"""
        return rest + (1 - rest) * soft(o.line(n_along, 1, 3) + low, -.7, .7)

    if kind == 'road':
        sway = .07 * o.line(n_along, 1, 3)
        lanes = (-1.06, 1.1)
        for lane in lanes:      # the worn bed of a lane
            s = np.abs(x - lane - sway[:, None]) / .62
            h -= .018 * (1 - soft(s, .5, 1.15))
            pale += .05 * (1 - soft(s, .5, 1.1))
        for k in range(7):      # older prints, each with a way of its own
            side = lanes[k % 2] + o.rng.uniform(-.34, .34)
            middle = side + sway + .10 * o.line(n_along, 1, 2) + .02 * o.line(n_along, 3, 6)
            rut(h, pale, x, y, middle, o.rng.uniform(.10, .15), .018 + .006 * o.line(n_along, 2, 5).clip(-1.5, 1.5), 'v', o.rng.choice([.08, .1, .125]), .006, .85 * strength(-.15), o.rng.uniform())
        for lane in lanes:      # one tank
            middle = lane * 1.0 + .5 * sway + .05 * o.line(n_along, 1, 3)
            rut(h, pale, x, y, middle, .21, .024 * one, '|', .125, .0085, .9 * strength(.25), o.rng.uniform())
        pair = .6 * sway + .06 * o.line(n_along, 1, 3)
        for lane in lanes:      # and the last lorry
            rut(h, pale, x, y, lane * .93 + pair + .012 * o.line(n_along, 3, 8), .12, .03 + .006 * o.line(n_along, 2, 6).clip(-1.5, 1.5), 'v', .1, .0075, strength(.7, .15), o.rng.uniform())
        near = np.minimum(np.abs(x - lanes[0] - sway[:, None]), np.abs(x - lanes[1] - sway[:, None]))
        cover = np.maximum(1 - soft(near + .09 * edge, .44, .86), .30 * (1 - soft(np.abs(x) + .12 * edge, .5, 1.1)) * soft(patch + .4 * edge, -.9, 1.2))
    elif kind == 'track':
        sway = .06 * o.line(n_along, 1, 3)
        for side in (-.64, .64):
            s = np.abs(x - side - sway[:, None]) / .3
            h -= .02 * (1 - soft(s, .35, 1.2))
            pale += .06 * (1 - soft(s, .4, 1.1))
        for k in range(2):      # an older pair, a little beside it
            off = o.rng.uniform(.05, .13) * (1 if k else -1) + .05 * o.line(n_along, 1, 3)
            there = .7 * strength(-.2)
            for side in (-.64, .64):
                rut(h, pale, x, y, side + sway + off, .085, .014 * one, 'v', .075, .005, there, o.rng.uniform())
        for side in (-.64, .64):
            rut(h, pale, x, y, side + sway + .012 * o.line(n_along, 2, 7), .085, .028 + .006 * o.line(n_along, 2, 6).clip(-1.5, 1.5), 'v', .075, .0065, strength(.8, .25), o.rng.uniform())
        near = np.minimum(np.abs(x + .64 - sway[:, None]), np.abs(x - .64 - sway[:, None]))
        cover = np.maximum(.95 * (1 - soft(near + .06 * edge, .17, .44)), .12 * (1 - soft(np.abs(x) + .1 * edge, .3, .7)))
    else:
        sway = .10 * o.line(n_along, 1, 4)
        s = np.abs(x - sway[:, None])
        bed = 1 - soft(s + .05 * edge, .16, .62)
        h += -.03 * bed + .0045 * o.field(shape, cell, .16) * (1 - .4 * bed) + .004 * o.field(shape, cell, .3) * bed
        pale += .22 * bed
        cover = .92 * (1 - soft(s + .10 * edge, .26, .78))
    # small stones, pressed into the earth
    for size, many in ((.022, 260), (.035, 90)):
        m = int(many * metres / 4.4 * 2)
        cy, cx = o.rng.uniform(0, ROUND, m), o.rng.uniform(-metres / 2 + .1, metres / 2 - .1, m)
        for a, b, big in zip(cy, cx, o.rng.uniform(.6, 1.3, m) * size):
            i0, j0 = int(a / cell[0]), int((b + metres / 2) / cell[1])
            ri, rj = int(big * 1.6 / cell[0]) + 1, int(big * 1.6 / cell[1]) + 1
            jj = np.arange(max(0, j0 - rj), min(n_across, j0 + rj + 1))
            ii = np.arange(i0 - ri, i0 + ri + 1)
            d = np.hypot((ii[:, None] + .5) * cell[0] - a, x[0, jj][None, :] - b) / big
            bump = np.clip(1 - d * d, 0, 1)
            at = np.ix_(ii % n_along, jj)
            h[at] += big * .3 * bump
            pale[at] += .35 * soft(bump, 0, .5)
    return h, pale, np.clip(cover, 0, 1)


def pictures():
    """-> leaning (HIGH, WIDE, 2) -1..1, pale (HIGH, WIDE) 0..1, cover (HIGH, WIDE) 0..1"""
    lean, pale, cover = np.zeros((HIGH, WIDE, 2)), np.zeros((HIGH, WIDE)), np.zeros((HIGH, WIDE))
    for kind, (first, texels, metres) in KINDS.items():
        k = 2
        h, p, c = heights(kind, HIGH * k, texels * k, metres)
        dy = (np.roll(h, -1, 0) - np.roll(h, 1, 0)) / (2 * ROUND / (HIGH * k))
        dx = np.gradient(h, metres / (texels * k), axis=1)
        long = np.sqrt(1 + dx * dx + dy * dy)
        small = lambda v: v.reshape(HIGH, k, texels, k).mean((1, 3))
        at = slice(first, first + texels)
        lean[:, at, 0], lean[:, at, 1] = small(-dx / long), small(dy / long)
        pale[:, at], cover[:, at] = small(np.clip(.34 + p, .02, 1)), small(c)
        rim = np.minimum(np.arange(texels) + .5, texels - np.arange(texels) - .5)    # nothing at the seam to the next kind
        cover[:, at] *= soft(rim, 1, 6)
        lean[:, at] *= soft(rim, 0, 5)[:, None]
    seen = soft(gaussian_filter(cover, 3, mode=('wrap', 'nearest')), .01, .06)    # plain where nothing of it is seen: that packs to nothing
    return lean * seen[..., None], .34 + (pale - .34) * seen, cover


def sizes(v, least=1):
    """All the sizes of a picture, each half the one before."""
    o = [v]
    while max(o[-1].shape[:2]) > least:
        a = o[-1]
        h, w = a.shape[:2]
        if h > 1:
            a = (a[0::2] + a[1::2]) / 2
        if w > 1:
            a = (a[:, 0::2] + a[:, 1::2]) / 2
        o.append(a)
    return o


def squares(v):
    """(h, w) -> (number of squares of 4 x 4, 16), the last row and column again where the picture is smaller"""
    h, w = v.shape
    v = np.pad(v, ((0, -h % 4), (0, -w % 4)), mode='edge')
    h, w = v.shape
    return v.reshape(h // 4, 4, w // 4, 4).swapaxes(1, 2).reshape(-1, 16)


def eight(v):
    """One channel (0..255) as the card's 8 bytes: two ends and six places between them."""
    q = squares(v)
    lo, hi = np.floor(q.min(1)).astype(int), np.ceil(q.max(1)).astype(int)
    hi = np.maximum(hi, lo + 1)
    over = hi > 255
    lo[over], hi[over] = 254, 255
    place = np.stack([hi] + [lo] + [((7 - i) * hi + i * lo) // 7 for i in range(1, 7)], 1).astype(float)
    i = np.abs(q[:, :, None] - place[:, None, :]).argmin(2).astype(np.uint64)
    bits = (i << (np.uint64(3) * np.arange(16, dtype=np.uint64))).sum(1)
    o = np.zeros((len(q), 8), np.uint8)
    o[:, 0], o[:, 1] = hi, lo
    for b in range(6):
        o[:, 2 + b] = (bits >> np.uint64(8 * b)) & np.uint64(255)
    return o


def four(v, grey):
    """One channel (0..255) as the card's 8 bytes of colour: two ends and two places between them; grey, or in the green alone."""
    q = squares(v) / 255
    lo, hi = np.floor(q.min(1) * 63).astype(int), np.ceil(q.max(1) * 63).astype(int)
    if grey:        # red and blue have half as many steps: even ones
        lo, hi = lo & ~1, np.minimum((hi + 1) & ~1, 62)
    hi = np.maximum(hi, lo + (2 if grey else 1))
    over = hi > 63
    lo[over], hi[over] = 62, 63
    if grey:
        lo, hi = np.minimum(lo, 60), np.maximum(np.minimum(hi, 62), np.minimum(lo, 60) + 2)
    word = (lambda a: (a // 2) << 11 | a << 5 | (a // 2)) if grey else (lambda a: a << 5)
    place = np.stack([hi, lo, (2 * hi + lo) / 3, (hi + 2 * lo) / 3], 1) / 63
    i = np.abs(q[:, :, None] - place[:, None, :]).argmin(2).astype(np.uint32)
    bits = (i << (2 * np.arange(16, dtype=np.uint32))).sum(1).astype(np.uint32)
    o = np.zeros((len(q), 8), np.uint8)
    for at, w in ((0, word(hi)), (2, word(lo))):
        o[:, at], o[:, at + 1] = w & 255, w >> 8
    for b in range(4):
        o[:, 4 + b] = (bits >> np.uint32(8 * b)) & np.uint32(255)
    return o


def tiled(x, y, wide, size):
    """The number of a square in a room that is `wide` squares wide, in the order of the console, for squares of `size` bytes."""
    lb = {8: 3, 16: 4}[size]
    macro = ((x >> 5) + (y >> 5) * (wide >> 5)) << (lb + 7)
    micro = ((x & 7) + ((y & 6) << 2)) << lb
    off = macro + ((micro & ~15) << 1) + (micro & 15) + ((y & 8) << (3 + lb)) + ((y & 1) << 4)
    return (((off & ~511) << 3) + ((off & 448) << 2) + (off & 63) + ((y & 16) << 7) + (((((y & 8) >> 2) + (x >> 3)) & 3) << 6)) >> lb


def rooms(w, h, levels, size):
    """For every size of the picture: its room's first byte, the squares in a row of the room, the place of its first square; and the bytes in all."""
    lg = lambda v: int(v - 1).bit_length()
    room = lambda a, b: (((a + 3) // 4 + 31) & ~31, ((b + 3) // 4 + 31) & ~31)
    base = max(0, min(lg(w), lg(h)) - 4)    # from a smaller side of 16 on they share one room
    out, at, tail = [], 0, None
    for n in range(levels):
        r = room(max(1, w >> n), max(1, h >> n))
        if n < base:
            out.append((at, r[0], 0, 0))
            at += r[0] * r[1] * size
            continue
        if tail is None:
            tail = (at, r[0])
            at += r[0] * r[1] * size
        k = n - base
        across = w > h
        if k < 3:
            x, y = (0, 16 >> k) if across else (16 >> k, 0)
        else:
            x, y = ((w >> base) >> (k - 2), 0) if across else (0, (h >> base) >> (k - 2))
        out.append((tail[0], tail[1], x // 4, y // 4))
    return out, at


def stored(levels, size):
    """The sizes of a picture, each a list of squares, as the game's files hold them: in rooms, tiled, the two bytes of every word changed over."""
    w, h = levels[0][0], levels[0][1]
    place, whole = rooms(w, h, len(levels), size)
    out = np.zeros((whole // size, size), np.uint8)
    for (lw, lh, b), (at, wide, x0, y0) in zip(levels, place):
        bw, bh = (lw + 3) // 4, (lh + 3) // 4
        y, x = np.mgrid[0:bh, 0:bw]
        out[at // size + tiled(x0 + x.ravel(), y0 + y.ravel(), wide, size)] = b
    return out.reshape(-1, 2)[:, ::-1].tobytes()


def screen(v):
    """light to the steps of a screen"""
    return np.where(v <= .0031308, v * 12.92, 1.055 * np.clip(v, 0, 1) ** (1 / 2.4) - .055)


def files():
    """-> the three pictures' bytes as the level keeps them: (width, height, sizes, data) for the leaning, the paleness and the cover"""
    lean, pale, cover = pictures()
    both = lambda of: [(v.shape[1], v.shape[0], v) for v in of]
    n = [(w, h, np.hstack([eight(np.clip(x[..., 0] * .5 + .5, 0, 1) * 255), four(np.clip(x[..., 1] * .5 + .5, 0, 1) * 255, False)])) for w, h, x in both(sizes(lean))]
    p = [(w, h, four(screen(x) * 255, True)) for w, h, x in both(sizes(pale)[1:])]      # half as fine is enough for it
    less = cover.reshape(HIGH // 4, 4, WIDE // 2, 2).mean((1, 3))
    c = [(w, h, np.hstack([eight(np.full_like(x, 255)), four(x * 255, True)])) for w, h, x in both(sizes(less))]
    return [(k[0][0], k[0][1], len(k), stored(k, s)) for k, s in ((n, 16), (p, 8), (c, 16))]


if __name__ == '__main__':
    from PIL import Image
    lean, pale, cover = pictures()
    print('leaning', lean.reshape(-1, 2).std(0).round(3), 'pale', pale.mean().round(3), 'cover', {k: cover[:, a:a + n].mean().round(3) for k, (a, n, m) in KINDS.items()})
    e, rows = np.radians(17), []
    for az in (0, 60, 120, 180):
        a, strips = np.radians(az), []
        for kind, (first, texels, metres) in KINDS.items():
            at = slice(first, first + texels)
            x, y, p, c = lean[:, at, 0], -lean[:, at, 1], pale[:, at], cover[:, at][..., None]
            z = np.sqrt(np.clip(1 - x * x - y * y, 0, 1))
            d = np.clip(x * np.cos(e) * np.cos(a) + y * np.cos(e) * np.sin(a) + z * np.sin(e), 0, 1)[..., None]
            earth = np.array([.165, .145, .12]) * (.586 + .414 * p[..., None]) / .73 * (d * np.array([2.3, 1.7, 1.]) + .3)
            grass = np.array([.075, .085, .04]) * (np.sin(e) * np.array([2.3, 1.7, 1.]) + .3)
            s = (earth * c * .75 + grass * (1 - c * .75)) * 2.2
            s = zoom(s, (1000 / HIGH * 1.0, metres * 50 / texels, 1), order=1)
            strips += [s, np.zeros((s.shape[0], 8, 3))]
        rows.append(np.hstack(strips))
    Image.fromarray((np.clip(np.hstack(rows), 0, 1) ** (1 / 2.2) * 255).astype(np.uint8)).save(sys.argv[1])
