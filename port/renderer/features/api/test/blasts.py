"""The same explosions, falling houses and flying pieces in our program and in the original (docs/r2d/api.md).

  blasts.py shoot --name NAME [--build FOLDER] --map guadalcanal --spot 20,190,50,38,184,72
                  --blow "6=oildrum@33,68;20=beachhouse_t02@43,79:60" [--at 0.1,0.3,1,3] [--bots 16 --films 5,10,15:40]
                  [--glow] [--sets "40:native_x_renderer_reduce_flashes=minimal|native_x_renderer_reduce_flashes=off"]
  blasts.py pair  RUN_A RUN_B [--sheet FILE.png]

The camera stands still at --spot (scripts/r2d/views.py). The server is the original's in both runs. Reborn's own test
switch (BF_BENCH_EXPLODE, bench_explode.cpp of its developers' build) makes it hit an object as hard as a shell would:
the game itself then blows it up, burns it or lets it fall. --blow says when, in seconds after the camera's take off, and
which: a piece of the object's name and where it stands (x and z in metres). Of those with that name the nearest one is
taken. The server writes the names of all that can break within --reach metres of the point that the camera looks at
into props.txt of the run.

A picture is taken before each blast and at the times --at after it, counted from the server's own line in its log. With
:60 at its end a blast is filmed as well, sixty pictures one right after the other from the moment when it is asked for
(film.py), every eighth in colour. --films films at those times without any blast, for bots that walk and drive.

--glow notes some eighty times a second how bright each of 16 x 9 parts of the picture is, from the take off to the end.
--sets 40:A|B changes the renderer's settings during the run, to A 40 s after the soldier stands in the level, to B 40 s
later and so on, round again after the last.

pair compares each moment. Smoke and pieces fly by chance, so no two runs have the same pixels, not even of one program.
So it says how much of the picture is another one than before the blast (12 levels or more apart), how bright and of what
colour that part is, and for the films how evenly things move. For --glow it says for each stretch between two changes of
the settings how fast the picture grew brighter, and by how much more than Reborn's "Reduce flashing lights" allows.
"""
import argparse
import importlib.util
import json
import os
import re
import sys
import threading
import time
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[4]


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


views = load('views', ROOT / 'scripts' / 'r2d' / 'views.py')
effects = load('effects', HERE / 'effects' / 'run.py')
film = load('film', HERE / 'film.py')
LINE = 'BF explode: '


def ask_server(x, z, reach, damage=1000):
    """The environment of a run whose server lists what can break near (x, z) and hits what trigger.txt names."""
    os.environ.update(BF_BENCH_EXPLODE='view,%g' % damage, BF_BENCH_EXPLODE_WHAT='objects/',
                      BF_BENCH_EXPLODE_NEAR='%g,%g,%g' % (x, z, reach))


class Server:
    """What a run's server can blow up, and how to ask it: out is the folder with props.txt, trigger.txt and server.log."""

    def __init__(self, out):
        self.out, self.log = Path(out), None

    def things(self, wait=60):
        end = time.time() + wait
        while not (self.out / 'props.txt').exists():
            if time.time() > end:
                raise OSError('the server listed nothing that breaks')
            time.sleep(0.2)
        return [line.split() for line in (self.out / 'props.txt').read_text().splitlines()]

    def nearest(self, word, x, z):
        """(number in the list, how far it stands from there, its name): one that has a health to lose."""
        found = [(np.hypot(float(t[0]) - x, float(t[2]) - z), i, t[3]) for i, t in enumerate(self.things())
                 if word.lower() in t[3].lower() and int(t[4])]
        if not found:
            raise OSError('nothing that breaks is called %s' % word)
        far, number, name = min(found)
        return number, float(far), name

    def blow(self, word, x, z):
        """Asks for it. Returns (its name and distance, a function that waits for the moment when the server did it)."""
        number, far, name = self.nearest(word, x, z)
        self.log = self.log or open(self.out / 'server.log', encoding='utf-8', errors='replace')
        self.log.read()
        with open(self.out / 'trigger.txt', 'a', newline='\n') as f:
            f.write('%d\n' % number)

        def when(wait=10):
            end, text = time.time() + wait, ''
            while time.time() < end:
                text += self.log.read()
                for line in text.split('\n')[:-1]:
                    if LINE in line and ' of ' in line and (m := re.search(effects.STAMP, line)):
                        return effects.seconds_of(m.group(1))
                time.sleep(0.01)
            raise OSError('the server did not blow up %s' % name)
        return '%s, %.1f m from there' % (name, far), when


class Blasts(views.Shooter):
    def __init__(self, folder, a, state):
        super().__init__(folder, [0], state, True)
        self.a = a

    def grab(self, name, at, more):
        begin = time.time()
        picture = views.grab(self.window)
        file = '%s.png' % name
        self.writer.save(picture, os.path.join(self.out, file))
        self.shots.append(dict(more, at=at, taken=round((begin + time.time()) / 2 - self.zero, 3), file=file))

    def film(self, name, count, more):
        """Returns its pictures in colour, each with its moment, for keep() once the blast's own moment is known."""
        pictures, taken, coloured = film.film(self.window, count, 8 if more.get('what') else 0)
        file = '%s.npz' % name
        np.savez(os.path.join(self.out, file), pictures=pictures, taken=taken)
        self.shots.append(dict(more, taken=float(taken[0]), film=file))
        return [(float(taken[k]), picture) for k, picture in coloured.items()]

    def keep(self, name, coloured, more):
        for taken, picture in coloured:
            if taken >= self.zero:
                file = '%s_film_%05.2f.png' % (name, taken - self.zero)
                self.writer.save(Image.fromarray(picture), os.path.join(self.out, file))
                self.shots.append(dict(more, at=round(taken - self.zero, 2), taken=round(taken - self.zero, 3), file=file))

    def glow(self):
        views.ctypes.windll.user32.SetThreadDpiAwarenessContext(views.ctypes.c_void_p(-4))
        parts, taken = film.glow(self.window, self.done)
        np.savez(os.path.join(self.out, 'glow.npz'), parts=parts, taken=taken)

    def run(self):
        views.ctypes.windll.user32.SetThreadDpiAwarenessContext.argtypes = [views.ctypes.c_void_p]
        views.ctypes.windll.user32.SetThreadDpiAwarenessContext(views.ctypes.c_void_p(-4))
        start, self.out = self.take_off()
        if start is None:
            return
        self.window, self.writer, server = views.window_of(self.state['client']), views.Writer(), Server(self.out)
        glow = threading.Thread(target=self.glow, daemon=True) if self.a.glow else None
        self.done = threading.Event()
        if glow:
            glow.start()
        for at, word, x, z, count in self.a.steps:
            if self.stop.wait(max(0.0, start + at - time.time())):
                break
            more = {'blast': '%g=%s' % (at, word or 'film')}
            try:
                if not word:
                    self.film('film_%05.1f' % at, count, more)
                    continue
                self.zero = time.time()
                self.grab('blast_%05.1f_before' % at, 0, more)
                more['what'], when = server.blow(word, x, z)
                coloured = self.film('blast_%05.1f' % at, count, more) if count else []
                self.zero = when()
                self.keep('blast_%05.1f' % at, coloured, more)
                for after in self.a.at_times:
                    if count and self.zero + after < time.time() - 0.05:
                        continue  # the film has that moment
                    if self.stop.wait(max(0.0, self.zero + after - time.time())):
                        break
                    self.grab('blast_%05.1f_%05.2f' % (at, after), after, more)
            except Exception as error:  # what is missing is written down
                self.shots.append(dict(more, error=str(error)))
        if glow:
            self.stop.wait(max(0.0, start + self.a.length - time.time()))
            self.done.set()
            glow.join(10)
        self.writer.end()
        with open(os.path.join(self.out, 'blasts.json'), 'w', newline='\n') as f:
            json.dump(self.shots, f, indent=1)


def shoot(a):
    a.spot = effects.SPOTS.get(a.map, {}).get(a.spot, a.spot)
    look = [float(v) for v in a.spot.split(',')]
    a.steps = []
    for item in filter(None, a.blow.split(';')):
        at, word, x, z, count = re.fullmatch(r'([\d.]+)=([^@]+)@(-?[\d.]+),(-?[\d.]+)(?::(\d+))?', item).groups()
        a.steps.append((float(at), word, float(x), float(z), int(count or 0)))
    times, _, count = a.films.partition(':')
    a.steps += [(float(t), '', 0, 0, int(count or 40)) for t in times.split(',') if t]
    a.steps.sort()
    a.at_times = [float(t) for t in a.at.split(',')]
    ask_server(look[3], look[5], a.reach)
    views.Shooter = lambda run, times, state, still, burst=None: Blasts(run, a, state)
    if a.sets:
        every, _, lines = a.sets.partition(':')
        sets = Path(views.VIEWS) / 'steps' / ('%s.txt' % a.name)
        sets.parent.mkdir(parents=True, exist_ok=True)
        sets.write_text(lines.replace('|', '\n') + '\n', newline='\n')
        os.environ['BF_DEV_CVAR_SETS'] = '%s,%s' % (sets, every)
    a.alone, a.wait, a.path, a.after = False, 4 * 3600, '', 12
    last = a.steps[-1] if a.steps else (0, '')
    a.length = max(last[0] + (a.at_times[-1] if last[1] else 3), a.length)
    a.seconds = a.length + 6
    try:
        views.bench_run(a, [0])
    except SystemExit:
        found = effects.run_folder(a.name, 'blasts.json')
        shots = json.loads((found / 'blasts.json').read_text())
        for s in shots:
            if 'error' in s:
                print('%s: %s' % (s['blast'], s['error']))
        return 1 if any('error' in s for s in shots) or not (shots or a.glow) else 0


def pair(a):
    runs = []
    for name in (a.a, a.b):
        folder = effects.run_folder(name, 'blasts.json')
        runs.append((folder, json.loads((folder / 'blasts.json').read_text())))
        print(folder)
        for s in runs[-1][1]:
            if 'error' in s:
                print('  %s: %s' % (s['blast'], s['error']))
    rows = []
    for blast in dict.fromkeys(s['blast'] for s in runs[0][1]):
        mine = [[s for s in shots if s['blast'] == blast] for _, shots in runs]
        print('%s   %s' % (blast, '   |   '.join(next((s['what'] for s in m if 'what' in s), '') for m in mine)))
        before = [next((np.asarray(Image.open(folder / s['file']).convert('RGB'), np.int16) for s in m
                        if 'file' in s and not s['at']), None) for (folder, _), m in zip(runs, mine)]
        for at in sorted(s['at'] for s in mine[0] if s.get('at')):
            line, shown = [], []
            for (folder, _), m, first in zip(runs, mine, before):
                # The pictures out of a film are not at the same moments: the nearest one.
                s = min((s for s in m if s.get('at')), key=lambda s: abs(s['at'] - at), default=None)
                if s is None or abs(s['at'] - at) > 0.09:
                    break
                now = np.asarray(Image.open(folder / s['file']).convert('RGB'), np.int16)
                first = first if first.shape == now.shape else first[::2, ::2][:now.shape[0], :now.shape[1]]
                other = np.abs(now - first).max(axis=2) >= 12
                colour = now[other].mean(axis=0) if other.any() else np.zeros(3)
                line.append('taken %6.2f  another %5.1f%%  red, green, blue %3.0f %3.0f %3.0f' % (
                    s['taken'], 100 * other.mean(), *colour))
                shown.append(folder / s['file'])
            if len(shown) < 2:
                continue
            print('  %5.2f s   %s' % (at, '   |   '.join(line)))
            rows.append(('%s after %g s' % (blast, at), shown))
        for (folder, _), m, who in zip(runs, mine, 'AB'):
            for s in m:
                if 'film' in s:
                    kept = np.load(folder / s['film'])
                    pictures, taken = film.new_frames(kept['pictures'], kept['taken'])
                    still, moved, squares = film.evenness(pictures)
                    print('  film %s: %d new pictures of %d, %.1f ms apart; the %d squares that move most: %.1f levels a step, '
                          'still in %.0f%% of the steps' % (who, len(pictures), len(kept['pictures']),
                                                            1000 * np.median(np.diff(taken)), squares, moved, 100 * still))
    for folder, _ in runs:
        if (folder / 'glow.npz').exists():
            kept, sets = np.load(folder / 'glow.npz'), []
            for line in open(folder / 'bf1943.log', encoding='utf-8', errors='replace'):
                if m := re.search(effects.STAMP + r'.*BF dev cvar sets: line \d+ set \(\d+ settings, (.*) first', line):
                    sets.append((effects.seconds_of(m.group(1)), m.group(2)))
            sets = [(0, 'as the run began')] + sets + [(float('inf'), '')]
            print(folder)
            for (begin, what), (end, _) in zip(sets, sets[1:]):
                chosen = (kept['taken'] > begin + 0.5) & (kept['taken'] < end)
                if chosen.sum() > 10:
                    seconds, between = np.ptp(kept['taken'][chosen]), np.median(np.diff(kept['taken'][chosen]))
                    fastest, count, above = film.flashes(kept['parts'][chosen], kept['taken'][chosen])
                    print('  %-50s %4.0f s, %4.1f ms apart: %d flashes, at most %.3f brighter in 0.1 s, %.3f over what '
                          '"minimal" allows' % (what, seconds, 1000 * between, count, fastest, above))
    if a.sheet and rows:
        w = 960
        first = Image.open(rows[0][1][0]).size
        h = w * first[1] // first[0]
        out = Image.new('RGB', (2 * w + 8, len(rows) * (h + 16)), 'black')
        draw = ImageDraw.Draw(out)
        for y, (name, files) in enumerate(rows):
            for x, file in enumerate(files):
                out.paste(Image.open(file).convert('RGB').resize((w, h), Image.LANCZOS), (x * (w + 8), y * (h + 16) + 16))
                draw.text((x * (w + 8) + 4, y * (h + 16) + 2), '%s  %s' % ('AB'[x], name), fill='white')
        Path(a.sheet).parent.mkdir(parents=True, exist_ok=True)
        out.save(a.sheet)
        print(a.sheet)
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='what', required=True)
    p = sub.add_parser('shoot')
    p.add_argument('--name', required=True)
    p.add_argument('--build', default='')
    p.add_argument('--map', default='guadalcanal', choices=['wake', 'guadalcanal', 'iwo', 'coral'])
    p.add_argument('--profile', default='ultra', choices=sorted(views.PROFILES))
    p.add_argument('--spot', required=True, help='x,y,z of the camera and of the point it looks at, or a name of effects/run.py')
    p.add_argument('--blow', default='', help='SECONDS=NAME@X,Z[:PICTURES OF A FILM];...')
    p.add_argument('--at', default='0.1,0.25,0.5,1,2,4,8', help='seconds after each blast')
    p.add_argument('--films', default='', help='SECONDS,SECONDS:PICTURES, without a blast')
    p.add_argument('--glow', action='store_true')
    p.add_argument('--sets', default='')
    p.add_argument('--length', type=float, default=0, help='seconds after the take off, when longer than the last blast')
    p.add_argument('--reach', type=float, default=80, help='metres round the point looked at')
    p.add_argument('--bots', type=int, default=0)
    p.add_argument('--setting', action='append', default=[], help='a line of the settings file (name = value)')
    p.add_argument('--arg', action='append', default=[])
    p.add_argument('--server-arg', action='append', default=[])
    p = sub.add_parser('pair')
    p.add_argument('a')
    p.add_argument('b')
    p.add_argument('--sheet', default='')
    a = ap.parse_args()
    return shoot(a) if a.what == 'shoot' else pair(a)


if __name__ == '__main__':
    sys.exit(main())
