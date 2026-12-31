"""Pictures of the soldier's own view at the same moments in our program and in the original (docs/r2d/temporal.md).

  on_foot.py shoot --name NAME [--build FOLDER] [--map wake] --at 1,2,3,script+41,seat+5 [--script INPUTS]
                   [--vehicle INPUTS] [--blow "script+20=oildrum@-166,-630;..."] [--setting "name = value" ...]
  on_foot.py pair RUN_A RUN_B [--moments 2,script+42] [--box x0,y0,x1,y1] [--sheet FILE.png]
  on_foot.py film RUN ... [--box x0,y0,x1,y1] [--slit]

shoot joins a match on one of our seats (scripts/r2d/views.py: the same server, never a player's settings) and stays with
the soldier. The settings are the profile "plain" with the motion blur and the depth of field at their strongest;
--setting changes them. A picture's time counts in the run's own log, from the moment when the soldier stands in the
world; script+41 is 41 s after the clock of --script began (BF_MATCH_SCRIPT of the original's auto_join.cpp, for example
40:rsr20/20 for a slow turn). So two programs that load at different speeds are still at the same moment. The clock begins
some 10 to 20 s before the soldier stands there.
--vehicle sends the soldier to the nearest vehicle (BF_SEEK_VEHICLE, a walk in a spiral, so never the same way twice) and
gives it these inputs from the moment they sit in it. seat+5 is 5 s after that moment. Such pictures are for the eye.
seat+5:40 is a film: forty pictures one right after the other (features/api/test/film.py), kept as film_seat_005.0.npz.
--blow lets the server blow something up near the soldier (features/api/test/blasts.py): blast1+0.5 is half a second after
the first of them, blast2+1 a second after the second.
pair compares two runs moment by moment, all of the picture or the part --box:

  taken         when each picture was taken. On a full PC it is seconds late at times: such a pair is no pair
  apart         the mean difference in levels of 255, and how much of the picture is 12 levels or more apart. A soldier who
                stands still breathes, so only a still aim gives the same picture
  steps         the mean step between pixels two apart, down and across, in both. A blur along one way flattens the
                steps that way: so two smears can be compared when the moments are not the same to the frame

--sheet writes the pictures in pairs, one moment a row.

film says for each film of a run how evenly things move: in how many of the steps from one picture to the next the squares
that move most stood still. --box looks at a part of the picture alone, here in parts of its width and height. --slit
gives where the right edge of a tank's vision slit stood, in percent of the width: the least, the middle and the most.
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

ROOT = Path(__file__).resolve().parents[5]
SINCE = {'spawn': 'BF menu driver: in the world (on foot)', 'script': 'BF match script: its clock starts',
         'seat': 'BF seek: in a vehicle '}
WALK = 90  # seconds that the way to a vehicle may take
STAMP = re.compile(r'(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d+)')


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


views = load('views', ROOT / 'scripts' / 'r2d' / 'views.py')
effects = load('effects', ROOT / 'port' / 'renderer' / 'features' / 'api' / 'test' / 'effects' / 'run.py')
film = load('film', ROOT / 'port' / 'renderer' / 'features' / 'api' / 'test' / 'film.py')
blasts = load('blasts', ROOT / 'port' / 'renderer' / 'features' / 'api' / 'test' / 'blasts.py')


class Moments(threading.Thread):
    """Takes a picture, or a film of so many, at each (name in SINCE, seconds, number), in that order, counted from that
    line of the run's log."""

    def __init__(self, folder, moments, state, blow=()):
        super().__init__(daemon=True)
        self.folder, self.moments, self.state, self.blow, self.server = folder, moments, state, blow, None
        self.shots, self.stop, self.begins, self.rest, self.inp = [], threading.Event(), {}, '', None

    def begin(self, since):
        """When that line was written, once it is there."""
        while not self.stop.is_set() and since not in self.begins:
            if not self.inp:
                logs = sorted(Path(self.folder).glob('*/bf1943.log'))
                self.inp = open(logs[0], encoding='utf-8', errors='replace') if logs else None
            text = self.inp.read() if self.inp else ''
            if not text:
                time.sleep(0.05)
                continue
            lines = (self.rest + text).split('\n')
            self.rest = lines.pop()
            for line in lines:
                for name, what in SINCE.items():
                    if what in line and STAMP.search(line):
                        self.begins.setdefault(name, effects.seconds_of(STAMP.search(line).group(1)))
        return self.begins.get(since)

    def blast(self, name):
        """Has the server blow up the thing of that number, and returns when it did."""
        since, at, word, x, z = self.blow[int(name[5:]) - 1]
        begin = self.begin(since)
        if begin is None or self.stop.wait(max(0.0, begin + at - time.time())):
            return None
        self.server = self.server or blasts.Server(os.path.dirname(self.inp.name))
        what, when = self.server.blow(word, x, z)
        self.begins[name] = when()
        self.shots.append({'moment': name, 'what': what})
        return self.begins[name]

    def run(self):
        user = views.ctypes.windll.user32
        user.SetThreadDpiAwarenessContext.argtypes = [views.ctypes.c_void_p]
        user.SetThreadDpiAwarenessContext(views.ctypes.c_void_p(-4))
        window, writer = None, views.Writer()
        for since, at, count in self.moments:
            name = '%s+%g' % (since, at)
            try:
                begin = self.blast(since) if since[:5] == 'blast' and since not in self.begins else self.begin(since)
                if begin is None or self.stop.wait(max(0.0, begin + at - time.time())):
                    break
                window = window or views.window_of(self.state['client'])
                if count > 1:
                    pictures, taken, _ = film.film(window, count)
                    file = 'film_%s_%05.1f.npz' % (since, at)
                    np.savez(os.path.join(os.path.dirname(self.inp.name), file), pictures=pictures, taken=taken - begin)
                    self.shots.append({'moment': name, 'at': at, 'taken': round(taken[0] - begin, 3), 'film': file})
                    del pictures
                    continue
                first = time.time()
                picture = views.grab(window)
                taken = (first + time.time()) / 2 - begin
                file = 'foot_%s_%06.2f.png' % (since, at)
                writer.save(picture, os.path.join(os.path.dirname(self.inp.name), file))
                self.shots.append({'moment': name, 'at': at, 'taken': round(taken, 3), 'file': file})
            except Exception as error:  # a missing picture is written down
                self.shots.append({'moment': name, 'at': at, 'taken': at, 'error': str(error)})
        writer.end()
        if self.inp:
            with open(os.path.join(os.path.dirname(self.inp.name), 'on_foot.json'), 'w', newline='\n') as f:
                json.dump(self.shots, f, indent=1)


def shoot(a):
    moments = []
    for x in a.at.split(','):
        if x:
            since, at, count = re.fullmatch(r'(?:(script|seat|blast\d+)\+)?([\d.]+)(?::(\d+))?', x).groups()
            moments.append((since or 'spawn', float(at), int(count or 1)))
    blow = []
    for x in filter(None, a.blow.split(';')):
        since, at, word, far, along = re.fullmatch(r'(?:(script|seat)\+)?([\d.]+)=([^@]+)@(-?[\d.]+),(-?[\d.]+)', x).groups()
        blow.append((since or 'spawn', float(at), word, float(far), float(along)))
    if blow:
        x, z = blow[0][3:]
        blasts.ask_server(x, z, 10 + max(np.hypot(b[3] - x, b[4] - z) for b in blow))
    if a.script:
        os.environ['BF_MATCH_SCRIPT'] = a.script
    if a.vehicle:
        os.environ.update(BF_SEEK_VEHICLE='1', BF_VEHICLE_SCRIPT=a.vehicle)
    a.setting = ['cvar.native_x_renderer_motion_blur = high', 'cvar.native_x_renderer_motion_blur_strength = 100.000000',
                 'cvar.native_x_renderer_ads_dof = true', 'cvar.native_x_renderer_ads_dof_strength = strong'] + a.setting
    views.Shooter = lambda run, times, state, still, burst=None: Moments(run, moments, state, blow)
    a.alone, a.wait, a.spot, a.path = False, 4 * 3600, '', 'flags,0.01'
    # The camera would leave the soldier long after the end; views.py counts the run's length from there.
    a.after = 600
    late = {'blast%d' % (i + 1): b[1] + (WALK if b[0] == 'seat' else 0) for i, b in enumerate(blow)}
    a.seconds = max(at + (WALK if since == 'seat' else late.get(since, 0)) for since, at, _ in moments) + a.more - a.after
    try:
        views.bench_run(a, [at for _, at, _ in moments])
    except SystemExit:  # it says that the camera never left the soldier, as is meant here
        found = effects.run_folder(a.name, 'on_foot.json')
        shots = json.loads((found / 'on_foot.json').read_text())
        return 0 if sum('file' in s or 'film' in s for s in shots) == len(moments) else 1


def films(a):
    box = [float(x) for x in a.box.split(',')] if a.box else None
    for name in a.runs:
        folder = effects.run_folder(name, 'on_foot.json')
        print(folder)
        for shot in json.loads((folder / 'on_foot.json').read_text()):
            if 'film' not in shot:
                continue
            kept = np.load(folder / shot['film'])
            pictures, taken = film.new_frames(kept['pictures'], kept['taken'])
            step = 1000 * np.diff(taken)
            still, moved, squares = film.evenness(pictures, box)
            line = '  %-12s %3d new frames of %d, %5.1f ms apart (at most %.0f); the %d squares that move most: %4.1f levels a ' \
                   'step, still in %2.0f%% of the steps' % (shot['moment'], len(pictures), len(kept['pictures']),
                                                           np.median(step), step.max(), squares, moved, 100 * still)
            if a.slit:
                edge = np.array(film.slit(pictures))
                line += '; the slit ends at %.1f, %.1f, %.1f%%, %.2f from one to the next' % (
                    np.nanmin(edge), np.nanmedian(edge), np.nanmax(edge), np.nanmean(np.abs(np.diff(edge))))
            print(line)


def pair(a):
    from PIL import Image, ImageDraw
    runs = []
    for name in (a.a, a.b):
        folder = effects.run_folder(name, 'on_foot.json')
        runs.append((folder, {s['moment']: s for s in json.loads((folder / 'on_foot.json').read_text()) if 'file' in s}))
    wanted = [x if '+' in x else 'spawn+' + x for x in a.moments.split(',') if x]
    times = [m for m in runs[0][1] if m in runs[1][1] and (not wanted or m in wanted)]
    if not times:
        raise SystemExit('no moment in both runs')
    box = [int(x) for x in a.box.split(',')] if a.box else None
    print('A %s\nB %s\n%-13s %15s %14s   %s' % (runs[0][0], runs[1][0], 'moment', 'taken A, B', 'apart',
                                               'steps down and across, A, then B'))
    out = draw = None
    for row, at in enumerate(times):
        both = [Image.open(folder / shots[at]['file']).convert('RGB') for folder, shots in runs]
        both = [p.crop(box) if box else p for p in both]
        x, y = [np.asarray(p, dtype=np.float32) for p in both]
        steps = []
        for p in (x, y):
            grey = p.mean(axis=2)
            steps += [np.abs(grey[2:] - grey[:-2]).mean(), np.abs(grey[:, 2:] - grey[:, :-2]).mean()]
        d = np.abs(x - y)
        print('%-13s %7.2f %7.2f %7.2f %5.1f%%   %6.2f %6.2f  %6.2f %6.2f' % (
            at, runs[0][1][at]['taken'], runs[1][1][at]['taken'], d.mean(), 100 * (d.max(axis=2) >= 12).mean(), *steps))
        if not a.sheet:
            continue
        w = min(960, both[0].size[0])
        h = w * both[0].size[1] // both[0].size[0]
        if not out:
            out = Image.new('RGB', (2 * w + 8, len(times) * (h + 16)), 'black')
            draw = ImageDraw.Draw(out)
        for column, picture in enumerate(both):
            out.paste(picture.resize((w, h), Image.LANCZOS), (column * (w + 8), row * (h + 16) + 16))
            draw.text((column * (w + 8) + 4, row * (h + 16) + 2),
                      '%s  %s s (taken %.2f)' % ('AB'[column], at, runs[column][1][at]['taken']), fill='white')
    if a.sheet:
        Path(a.sheet).parent.mkdir(parents=True, exist_ok=True)
        out.save(a.sheet)
        print(a.sheet)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='what', required=True)
    p = sub.add_parser('shoot')
    p.add_argument('--name', required=True)
    p.add_argument('--build', default='')
    p.add_argument('--map', default='wake', choices=['wake', 'guadalcanal', 'iwo', 'coral'])
    p.add_argument('--profile', default='plain', choices=sorted(views.PROFILES))
    p.add_argument('--at', required=True, help='seconds after the spawn, script+seconds or seat+seconds; :N makes a film')
    p.add_argument('--script', default='', help='BF_MATCH_SCRIPT')
    p.add_argument('--vehicle', default='', help='BF_VEHICLE_SCRIPT')
    p.add_argument('--blow', default='', help='[script+|seat+]SECONDS=NAME@X,Z;...')
    p.add_argument('--more', type=float, default=15, help='seconds that the run goes on after the last picture')
    p.add_argument('--bots', type=int, default=0)
    p.add_argument('--setting', action='append', default=[], help='a line of the settings file (name = value)')
    p.add_argument('--arg', action='append', default=[])
    p.add_argument('--server-arg', action='append', default=[])
    p = sub.add_parser('pair')
    p.add_argument('a')
    p.add_argument('b')
    p.add_argument('--moments', default='')
    p.add_argument('--box', default='')
    p.add_argument('--sheet', default='')
    p = sub.add_parser('film')
    p.add_argument('runs', nargs='+')
    p.add_argument('--box', default='')
    p.add_argument('--slit', action='store_true')
    a = ap.parse_args()
    return {'shoot': shoot, 'pair': pair, 'film': films}[a.what](a)


if __name__ == '__main__':
    sys.exit(main())
