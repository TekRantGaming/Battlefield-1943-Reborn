"""How bright smoke is with each number of native_x_renderer_effects_sky_light, beside the original (docs/r2d/event.md).

  python smoke_gain.py mist RUN [RUN ...]      the mist at the US base of Guadalcanal, runs of soldier.py --recipe gain-foot
  python smoke_gain.py trails RUN [RUN ...]    how much the trails of gain-foot differ from the sky behind them, by distance
  python smoke_gain.py boxes RUN FIRST LAST x,y,w,h/x,y,w,h ...   any place: smoke's box and the box beside it without smoke

A RUN is a folder of local/r2d/event. In our program the number goes round all the time (soldier.py, gains), so the same
smoke is seen with each. Which picture has which number comes from the program's own log, and a picture taken within 80 ms
after a change is left out. Boxes are in parts of a thousand of the picture's width and height.
"""
import json
import os
import re
import sys
from datetime import datetime

import numpy as np
from PIL import Image

STAMP = r'^\[?(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d+).*'
SET = re.compile(STAMP + r'native_x_renderer_effects_sky_light set to ([\d.]+)')
START = re.compile(STAMP + 'BF match script: its clock starts')
SEATED = re.compile(STAMP + 'BF seek: in a vehicle')
SETTLED = 0.08


def seconds(stamp):
    return datetime.strptime(stamp, '%Y-%m-%d %H:%M:%S.%f').timestamp()


class Side:
    """One program of a run: its pictures in order, each (seconds of the PC's clock, name, number or None for the original)."""

    def __init__(self, folder, told, command):
        self.side, self.pictures, self.films = told['side'], [], {}
        self.changes, self.start, self.seated = [], None, None
        with open(os.path.join(told['run'], 'bf1943.log'), encoding='utf-8', errors='replace') as f:
            for line in f:
                if m := SET.search(line):
                    self.changes.append((seconds(m[1]), float(m[2])))
                elif self.start is None and (m := START.search(line)):
                    self.start = seconds(m[1])
                elif self.seated is None and (m := SEATED.search(line)):
                    self.seated = seconds(m[1])
        after, films, by_seat = command
        for shot in told['shots']:
            if 'taken' in shot:
                at = self.start + after + shot['taken']
                self.pictures.append((at, os.path.join(folder, shot['file']), self.number(at)))
        for number, frames in told['films'].items():
            begin = (self.seated if by_seat else self.start) + films[int(number) - 1][0]
            self.films[int(number)] = [(begin + ms / 1000, os.path.join(folder, '%s_f%s_%04d.jpg' % (self.side, number, ms)),
                                        self.number(begin + ms / 1000)) for ms in frames]

    def number(self, at):
        """The number a picture has: None in the original, 0 when it had just changed."""
        if self.side == 'ref':
            return None
        before = [c for c in self.changes if c[0] <= at]
        if not before:
            return 1.8
        near = at - before[-1][0] < SETTLED or any(0 <= c[0] - at < 0.02 for c in self.changes)
        return 0 if near and (len(before) < 2 or before[-1][1] != before[-2][1]) else before[-1][1]


def read(folder):
    """The sides of a run, by name."""
    import importlib.util
    spec = importlib.util.spec_from_file_location('soldier', os.path.join(os.path.dirname(os.path.abspath(__file__)), 'soldier.py'))
    soldier = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(soldier)
    with open(os.path.join(folder, 'run.json')) as f:
        told = json.load(f)
    if 'film' not in told:
        words = told['command']
        recipe = soldier.RECIPES[words[words.index('--recipe') + 1]] if '--recipe' in words else {}
        told['film'] = words[words.index('--film') + 1] if '--film' in words else recipe.get('film', '')
        told['after'], told['by_seat'] = recipe.get('after', 40), 'film_from' not in recipe
    command = (told['after'], soldier.films(told['film']), told['by_seat'])
    return {p['side']: Side(folder, p, command) for p in told['programs'] if p['run']}


def grey(path, size=(800, 450)):
    return np.asarray(Image.open(path).convert('L').resize(size, Image.BOX), dtype=np.float32)


def box(picture, b):
    """The mean of a box given in parts of a thousand."""
    h, w = picture.shape
    x, y, bw, bh = b
    return float(picture[round(y * h / 1000):round((y + bh) * h / 1000), round(x * w / 1000):round((x + bw) * w / 1000)].mean())


# At the mist's spot, of 800 x 450: a dark place and a light one beside it, and what is only looked at for its brightness.
PAIRS = {'door': ((288, 222, 10, 12), (318, 222, 12, 12)), 'bush': ((362, 215, 20, 17), (395, 190, 30, 10)),
         'bags': ((520, 232, 40, 14), (440, 250, 30, 12))}
LEVELS = {'tower': (537, 162, 50, 88), 'ground': (200, 240, 280, 60), 'sky': (100, 60, 600, 40)}


def parts(b):
    return b[0] / 0.8, b[1] / 0.45, b[2] / 0.8, b[3] / 0.45


def table(rows, names):
    """rows: number -> list of lists. Prints the mean of each and its own uncertainty."""
    print('%-9s %4s  ' % ('', 'n') + '  '.join('%12s' % n for n in names))
    for number in sorted(rows, key=lambda n: (n is not None, -(n or 0))):
        v = np.array(rows[number])
        print('%-9s %4d  ' % ('original' if number is None else number, len(v)) + '  '.join(
            '%6.1f +-%4.1f' % (v[:, i].mean(), v[:, i].std() / max(len(v) / 3, 1) ** 0.5) for i in range(v.shape[1])))


def mist(folders, first=2, last=62):
    rows = {}
    for folder in folders:
        for side in read(folder).values():
            for at, path, number in side.pictures:
                since = at - side.start - 40
                if number == 0 or not first < since < last or not os.path.exists(path):
                    continue
                p = grey(path)
                rows.setdefault(number, []).append(
                    [box(p, parts(light)) - box(p, parts(dark)) for dark, light in PAIRS.values()] +
                    [box(p, parts(b)) for b in LEVELS.values()])
    table(rows, list(PAIRS) + list(LEVELS))


def boxes(folder, first, last, pairs):
    rows = {}
    pairs = [[tuple(float(x) for x in b.split(',')) for b in pair.split('/')] for pair in pairs]
    for side in read(folder).values():
        for at, path, number in side.pictures:
            if number != 0 and float(first) < at - side.start - 40 < float(last) and os.path.exists(path):
                p = grey(path)
                rows.setdefault(number, []).append([x for smoke, clear in pairs for x in (box(p, smoke), box(p, smoke) - box(p, clear))])
    table(rows, [n for i in range(len(pairs)) for n in ('smoke %d' % (i + 1), 'against %d' % (i + 1))])


# gain-foot's camera: six metres beside the shooter, the same way. Half the picture's width is tan(half the view's width).
ASIDE, HALF = 6.0, 0.9254
STEPS = (8, 10, 12.5, 16, 20, 25, 32, 40, 50)


def smooth(a, wide, high):
    """A box of wide x high around each pixel."""
    a = np.pad(a, ((high // 2, high // 2), (wide // 2, wide // 2)), mode='edge').astype(np.float64)
    c = np.pad(a.cumsum(0).cumsum(1), ((1, 0), (1, 0)))
    return (c[high:, wide:] - c[:-high, wide:] - c[high:, :-wide] + c[:-high, :-wide]) / (wide * high)


def trail(film, low=0.0):
    """For each picture of a film: its second, its number, how much brighter (or darker) the trail is than the sky was before
    the shot in each step of distance, and how much as large a band beside it changed by itself (clouds, noise)."""
    size = (960, 540)
    pictures = [grey(path, size) for _, path, _ in film]
    when = [at - film[0][0] for at, _, _ in film]
    before = np.median([p for p, t in zip(pictures, when) if t < 0.2], 0)
    rows = []
    for p, t, (_, _, number) in zip(pictures, when, film):
        change = smooth(p - before, 9, 3)
        steps, noise = [], []
        for near, far in zip(STEPS, STEPS[1:]):
            left, right = (int(size[0] / 2 * (1 - ASIDE / d / HALF)) for d in (near, far))
            line = 270 + (1 - (left + right) / size[0]) * low * size[1]
            cut = [change[int(line + o - 14):int(line + o + 15), max(left, 0):right] for o in (0, -42, 42)]
            best = [c[np.abs(c).argmax(0), np.arange(c.shape[1])] for c in cut]
            steps.append(float(np.median(best[0])))
            noise.append(float(np.median(np.abs(np.concatenate(best[1:])))))
        rows.append((t, number, steps, noise))
    return rows


def trails(folders):
    print('levels of 255 against the sky, from %s m to %s m' % (STEPS[0], STEPS[-1]))
    for folder in folders:
        for name, side in read(folder).items():
            for film, pictures in sorted(side.films.items()):
                rows = trail(pictures, 0.056 if film < 7 else 0.02)
                for first, last in ((0.9, 1.1), (1.5, 1.7), (2.2, 2.5)):
                    some = [r for r in rows if first < r[0] < last]
                    if some:
                        print('%s film %-2d %-4s %.1f s ' % (name, film, some[0][1] or '', (first + last) / 2)
                              + ' '.join('%5.0f' % v for v in np.mean([r[2] for r in some], 0)) + '   beside it '
                              + ' '.join('%3.0f' % v for v in np.mean([r[3] for r in some], 0)))


if __name__ == '__main__':
    if sys.argv[1:2] == ['mist'] and len(sys.argv) > 2:
        mist(sys.argv[2:])
    elif sys.argv[1:2] == ['trails'] and len(sys.argv) > 2:
        trails(sys.argv[2:])
    elif sys.argv[1:2] == ['boxes'] and len(sys.argv) > 5:
        boxes(sys.argv[2], sys.argv[3], sys.argv[4], sys.argv[5:])
    else:
        sys.exit(__doc__)
