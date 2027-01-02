"""The soldiers' pack (docs/r2d/sides.md): pictures that are ours, drawn here from numbers. Nothing of the game is read.

    python make_soldiers.py [FOLDER]      -> soldiers.pack and soldiers.h beside it; FOLDER: the pictures to look at
"""
import os
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pack

rng = np.random.default_rng(43)


def mix(a, b, m): return a * (1 - m[..., None]) + b * m[..., None]


def splinter(z):
    """The German cape and smock of the scout: hard edged pieces of green and brown on sand, and the thin strokes of rain."""
    im = Image.new('RGB', (z * 2, z * 2), (171, 159, 122))
    d = ImageDraw.Draw(im)

    def shards(c, n, l, t):
        for _ in range(n):
            p = rng.uniform(0, 2 * z, 2)
            a = rng.choice([0, .5, 1.05, 1.57, 2.1, 2.6]) + rng.normal(0, .12)
            L, T = rng.uniform(.5, 1) * l, rng.uniform(.5, 1) * t
            u = np.array([np.cos(a), np.sin(a)])
            v = np.array([-u[1], u[0]])
            d.polygon([tuple(p + u * q * L + v * s * T) for q, s in ((-.5, -.25), (-.1, -.5), (.5, -.35), (.3, .15), (.55, .5), (-.2, .3))], fill=c)
    k = z / 2048
    shards((84, 104, 74), 520, 300 * k, 150 * k)
    shards((112, 82, 58), 430, 260 * k, 120 * k)
    shards((171, 159, 122), 170, 150 * k, 60 * k)
    for _ in range(2600):
        x, y = rng.uniform(0, 2 * z, 2)
        d.line([(x, y), (x + 4 * k, y + 34 * k)], fill=(74, 90, 64), width=max(1, int(3 * k)))
    return np.asarray(im.resize((z, z), Image.LANCZOS))


def brush(z):
    """The British scout's smock: broad dry strokes of green and brown on sand."""
    def strokes(seed, th, sx, sy):
        r = np.random.default_rng(seed).normal(0, 1, (z, z))
        f = np.fft.rfft2(r)
        fy, fx = np.fft.fftfreq(z)[:, None], np.fft.rfftfreq(z)[None]

        def soft(a, b):
            n = np.fft.irfft2(f * np.exp(-2 * np.pi ** 2 * ((fx * a) ** 2 + (fy * b) ** 2)), (z, z))
            return n / n.std()
        return np.clip((soft(sx, sy) - th + .28 * soft(60 * z / 2048, 1.2 * z / 2048)) * 5, 0, 1)
    k = z / 2048
    a = np.ones((z, z, 3)) * (158, 148, 104)
    a = mix(a, np.ones_like(a) * (92, 104, 62), strokes(1, .35, 70 * k, 13 * k) * .95)
    return mix(a, np.ones_like(a) * (104, 74, 48), strokes(2, .55, 70 * k, 13 * k) * .95)


def bracken(z):
    """One frond of bracken, its root at the bottom: colour and where it is."""
    im, al = Image.new('RGB', (z * 2, z * 2), (38, 42, 20)), Image.new('L', (z * 2, z * 2), 0)
    d, e = ImageDraw.Draw(im), ImageDraw.Draw(al)
    for t in np.linspace(.05, .96, 17):
        y0 = 1000 - t * 950
        long = 470 * (1 - t) ** .7 * (.6 + .4 * min(1, t * 5)) + 40
        for sd in (-1, 1):
            light = rng.uniform(.75, 1.15)
            c = tuple(int(v * light * rng.uniform(.95, 1.05)) for v in ((64, 76, 40) if rng.random() > .2 else (84, 76, 46)))
            a = -np.pi / 2 + sd * (1.12 - .35 * t)
            u = np.array([np.cos(a), np.sin(a)])
            v = np.array([-u[1], u[0]])
            p = np.array((512, y0))
            leaf = [tuple(p + u * long * q + v * 74 * (1 - .45 * t) * s) for q, s in ((0, 0), (.25, .5), (.6, .42), (1, 0), (.6, -.42), (.25, -.5))]
            d.polygon(leaf, fill=c)
            e.polygon(leaf, fill=255)
            d.line([(512, y0), tuple(p + u * long * .9)], fill=tuple(int(q * 1.3) for q in c), width=4)
    d.line([(512, 1020), (512, 40)], fill=(110, 98, 58), width=9)
    e.line([(512, 1020), (512, 40)], fill=255, width=9)
    return np.dstack([np.asarray(x.resize((z, z), Image.LANCZOS)) for x in (im, al)])


def jack(w, h):
    """The Union Jack, standing on its side as it lies on the sleeve's picture."""
    W, H = 480, 288
    im = Image.new('RGB', (W, H), (28, 42, 92))
    d = ImageDraw.Draw(im)
    for c, wide in (((222, 216, 200), 58), ((166, 34, 38), 20)):
        for l in ([(0, 0), (W, H)], [(0, H), (W, 0)]):
            d.line(l, fill=c, width=wide)
    for c, r in (((222, 216, 200), 48), ((166, 34, 38), 28)):
        d.rectangle([W / 2 - r, 0, W / 2 + r, H], fill=c)
        d.rectangle([0, H / 2 - r, W, H / 2 + r], fill=c)
    return np.asarray(im.rotate(90, expand=True).resize((w, h), Image.LANCZOS))


def pocket():
    """The large pocket on the thigh: how light or dark its seams make the cloth (128: as it is). From 765, 920 to 888, 1090 of 1400."""
    k = 2048 / 1400
    im = Image.new('L', (2048, 2048), 128)
    d = ImageDraw.Draw(im)
    x0, y0, x1, y1 = [v * k for v in (775, 930, 878, 1080)]
    for o, c in ((0, 40), (6, 190), (12, 96)):
        d.line([(x0 + o, y0 + o), (x0 + o, y1 - o), (x1 - o, y1 - o), (x1 - o, y0 + o)], fill=c, width=6)
    d.line([(x0 - 5, y0 + 34 * k), (x0 + 6, y0 + 34 * k + 6), (x1 - 6, y0 + 34 * k + 6), (x1 + 5, y0 + 34 * k)], fill=34, width=8)
    d.line([(x0 - 5, y0 + 34 * k - 7), (x1 + 5, y0 + 34 * k - 7)], fill=165, width=3)
    d.line([(x0 - 5, y0), (x1 + 5, y0)], fill=70, width=5)
    d.ellipse([(x0 + x1) / 2 - 9, y0 + 20 * k, (x0 + x1) / 2 + 9, y0 + 20 * k + 18], fill=70)
    a = np.asarray(im.filter(ImageFilter.GaussianBlur(1.6)))
    return a[round(920 * k):round(1090 * k), round(765 * k):round(888 * k), None]


def net():
    """The net over the British helmet: its cords and, softer, their shadow. From 336, 34 to 600, 300 of 600."""
    z, q = 1024, 1024 / 600
    im = Image.new('L', (z, z), 0)
    d = ImageDraw.Draw(im)
    for t in range(-300, 900, 13):
        d.line([(t * q, 0), ((t + 300) * q, 300 * q)], fill=255, width=3)
        d.line([(t * q, 300 * q), ((t + 300) * q, 0)], fill=255, width=3)
    both = np.dstack([np.asarray(im.filter(ImageFilter.GaussianBlur(r))) for r in (.8, 3)])
    return both[round(34 * q):round(300 * q), round(336 * q):round(600 * q)]


def worn(im):
    """A sign on a parachute, as worn as the game's own two are, in their size."""
    a = np.asarray(im.resize((128, 128), Image.LANCZOS)).astype(float)
    n = np.asarray(Image.fromarray(rng.integers(0, 256, (48, 48), 'uint8')).resize((128, 128), Image.BICUBIC)) / 255.
    return a * (1 - .8 * np.clip((n - .86) * 12, 0, 1))[..., None]


# The cloth shows through a parachute's sign by how little red it has: blue is a light blue here, and black cannot be had.
def roundel():
    im = Image.new('RGB', (512, 512), 0)
    d = ImageDraw.Draw(im)
    for r, c in ((236, (98, 116, 236)), (164, (232, 230, 226)), (82, (206, 20, 24))):
        d.ellipse([256 - r, 256 - r, 256 + r, 256 + r], fill=c)
    return worn(im)


def cross():
    """The straight cross by its white edges."""
    im = Image.new('RGB', (512, 512), 0)
    d = ImageDraw.Draw(im)
    for c, a in (((232, 230, 226), 74), ((64, 64, 66), 44)):
        d.rectangle([256 - a, 24, 256 + a, 488], fill=c)
        d.rectangle([24, 256 - a, 488, 256 + a], fill=c)
    return worn(im)


if __name__ == '__main__':
    all_of_it = {'splinter': splinter(1024), 'brush': brush(1024), 'bracken': bracken(512), 'jack': jack(54, 64), 'jack small': jack(28, 54), 'pocket': pocket(), 'net': net(),
                 'roundel': roundel(), 'cross': cross()}
    if len(sys.argv) > 1:
        for name, a in all_of_it.items():
            a = np.clip(a, 0, 255).astype('uint8')
            Image.fromarray(a[:, :, 0] if a.shape[2] < 3 else a[:, :, :3]).save(os.path.join(sys.argv[1], name + '.png'))
    pack.write('soldiers', {name: pack.colours(np.clip(a, 0, 255)) for name, a in all_of_it.items()})
