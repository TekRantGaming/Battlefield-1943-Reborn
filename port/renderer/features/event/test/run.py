#!/usr/bin/env python3
"""The Christmas drawing in the game, ours against the original at fixed spots.

    python -I port/renderer/features/event/test/run.py BUILD [--case snowman|ice|...] [--one-seat]
    python -I port/renderer/features/event/test/run.py BUILD --show 1|2|3
    python -I port/renderer/features/event/test/run.py BUILD --cost [--side our|ref] [--profile ultra] [--preset Potato]
        [--other BUILD | --against NAME=VALUE] [--no-event] [--spot x,y,z,tx,ty,tz|bulbs] [--turns 2] [--sample 60]
        [--size 1280x720] [--cores 3] [--bots 24] [--counts] [--event-server]

BUILD is our program's folder (a copy made with local/r2d/snap.sh). Each case takes one picture with the reference and
one with BUILD, both with the event on, and fails when too much of the still picture differs. The case `bulbs` looks up
at a garland whose bulbs glow in the air and twinkle, each program by its own clock: there the means of many pictures are
compared, in squares. Run from anywhere; one case is two starts of the game, side by side: one pair in the line for the
seats (rule 14 of docs/recomp-into-decomp.md), so run one run.py at a time. With --one-seat they run one after the other
in one seat: one place in the line.

--show LOOK: the lights of a Community Night over Wake Island, which no round of the event has: 1 the white and yellow
ones, 2 the club in the beats' colours, 3 the club in the storm (4 is the event's own: soldier.py --recipe boss). Both
programs, one after the other in one seat, play the event's song by night, and the pictures of the same second of it stand
side by side in a sheet to look at.

--cost measures instead what the event costs at the snowman spot: on against off, side by side, in the original and in
BUILD (--side: one of them). With --other the pair is BUILD and another build of ours, both with the event on: what a
change of the code gained; --other ref: BUILD and the original. With --event-server the event is what its official servers
make of it: their snowstorm (the heavier of its two strengths) and all of a server's look, so our own sky with its clouds,
its haze and the snow that falls; its other side, without the event, is a plain server. With --against
BF_FEATURES_EXTRAS=0 the pair is BUILD and BUILD with that variable, so one part of ours and the same without it.
--no-event: such a pair without the event. --turns: so many pairs, the two changing places in the line each time. It prints of each run the time of the threads and of the card a frame, the card's time by
part (the original writes the same names). --sample SECONDS: also a sampling profile of our threads, so many seconds after
the first frame, in local/r2d/event/profile-<which>-<on or off>-<turn>.txt. --counts: also what our own code counted. That
makes the code take its own time as it runs, which no player pays, so the times of such a run are a little too long, and
longer with the event than without.
--spot bulbs is the street with the garland. A weak PC: --preset Low --size 1280x720 --cores 3 holds each program to three
cores of its own (scripts/r2d/weak.py), which change places each turn, and no compiler of ours starts meanwhile. This PC
has one card, a fast one: of a weak card such a run tells the event's share of the card's time, not its milliseconds.
"""
import argparse
import ctypes
import json
import os
import re
import shlex
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', '..', '..', '..'))
HOME = os.path.abspath(os.path.join(ROOT, '..', '..'))  # the worktree's home folder
VIEWS = os.path.join(ROOT, 'scripts', 'r2d', 'views.py')
ONE_SEAT = os.path.join(ROOT, 'scripts', 'r2d', 'one_seat.py')
# name: the spot, the switches, the most percent of the still picture 12 levels or more apart, settings beside the
# plain profile's.
SNOWMAN = '240,222,140,232,218,150'
LAGOON = '-40,260,-140,40,214,0'
EVENT = {'BF_DEV_CHRISTMAS': '2'}
SNOWING = dict(EVENT, BF_DEV_KEEP_LOOK='1')
SKY = {'native_x_renderer_sky': 'true', 'native_x_renderer_wetness': 'true', 'native_x_renderer_day_night': 'true'}
# All that the game switches on by itself for a server with a weather of its own (game_menu.cpp, ApplyLook).
LOOK = dict(SKY, native_x_renderer_rain_lens='true', native_x_renderer_lamp_bloom='true', native_x_renderer_lens_flare='true')
CASES = {
    'snowman': (SNOWMAN, EVENT, 0.3, {}),
    'ice': (LAGOON, dict(EVENT, BF_DEV_FROZEN='1'), 0.05, {}),
    'room': ('288.6,236.0,143.6,285.3,235.0,148.3', EVENT, 0.2, {}),
    # Multisampling: the palms' bulbs go into the targets' twins.
    'msaa2': (SNOWMAN, EVENT, 0.3, {'native_x_renderer_msaa': '2'}),
    'msaa4': (SNOWMAN, EVENT, 0.3, {'native_x_renderer_msaa': '4'}),
    # The event's own dusk and lying snow. They are in the renderer's own sky, a setting that is off in the plain
    # profile and that only a server with its own look turns on: here it is given, and kept (BF_DEV_KEEP_LOOK).
    'weather': (SNOWMAN, SNOWING, 3.0, SKY),
    # Snow cleared by a shell (it is seen on lying snow only): one blast on the ground where the camera looks, one
    # second after the decorations.
    'blast': (SNOWMAN, dict(SNOWING, NXR_XMAS_BLAST='232,150,8,1'), 0.3, SKY),
    # Lying snow on the frozen lagoon: drifts along its shores and bare ice in its middle (the cover in the snow's map).
    'ice_snow': (LAGOON, dict(SNOWING, BF_DEV_FROZEN='1'), 0.5, SKY),
}
# What of the picture a case is about, when not the whole of it: left, top, right and bottom, of 1. The palms behind the
# blast stood in the original with only half of their leaves 94 s after the join (24 Dec 2026, 07:11): 0.70% of the whole
# picture was apart, and 0.05% of the ground with its patch.
# The ice lies below the horizon. The clouds above it are the game's and move with the match's clock: 1.27% of the sky was
# apart and 0.005% of the ice and the land (25 Dec 2026, 04:21), 0.67% and 0.005% the evening before.
PARTS = {'blast': (0.1, 0.5, 0.8, 1.0), 'ice': (0.0, 0.24, 1.0, 1.0)}
# The bulbs between two poles beside the airfield, and the soft light round them (D539). The most levels that a square
# of the mean picture may be apart, and that all of them may be on average. Only the part with the garland counts (left,
# top, right, bottom): the clouds over the horizon are the game's, move with the match's clock, and were 37 levels apart
# when the original had needed 18 seconds longer to load (24 Dec 2026, 20:17); the garland was 4.2 there.
BULBS = '297,235.5,229,307,239.5,207'
BULBS_AT = ','.join('%g' % (4 + 0.9 * i) for i in range(24))
BULBS_MOST = (8.0, 1.0)
BULBS_PART = (0.2, 0.0, 0.525, 0.45)
# From the south over the lagoon, a little upwards: the lights' ring, and the mirror ball 340 m over the level's middle.
BALL = '-26,300,-600,-26,440,-61'
SONG = os.path.join(HOME, 'local', 'reborn-0814', 'server', 'event', 'kinetic_krampus.bfmusic')
SONG_FROM = 30  # the second of the song at which a show begins: before it hardly anything beats
# What --cost prints of our report: the event switches the weather's frame on, whose night pass draws the bulbs' light.
COUNTED = ('feature event', 'feature extras', 'weather')


def views(args):
    done = subprocess.run([sys.executable, '-I', VIEWS] + args, cwd=HOME, capture_output=True, text=True)
    if done.returncode:
        sys.exit('views.py failed:\n' + (done.stdout + done.stderr)[-2000:])
    return done.stdout


def weak_pc():
    """scripts/r2d/weak.py: which processors each of two programs has, and quiet while both run."""
    sys.path.insert(0, os.path.dirname(VIEWS))
    import weak
    return weak


def side_by_side(group, runs, quiet=False):
    """Two runs of views.py shoot as one pair (BF_TEST_TOGETHER): they wait in the line for the seats once and run at
    the same time. `runs`: (arguments, environment) each. Gives each run's folder. `quiet`: no compiler of ours starts
    while both have their seats."""
    started, logs = [], []
    for args, env in runs:
        here = dict(os.environ, BF_TEST_TOGETHER='event-%s-%d,2' % (group, os.getpid()), **env)
        logs.append(os.path.join(HOME, 'local', 'r2d', 'log', 'event-%s-%d-%d.log' % (group, os.getpid(), len(logs))))
        with open(logs[-1], 'w') as log:
            started.append(subprocess.Popen([sys.executable, '-I', VIEWS, 'shoot'] + args, env=here, cwd=HOME, stdout=log,
                                            stderr=subprocess.STDOUT))
    if quiet:
        weak_pc().watch(started, logs)
    folders = []
    for run, log in zip(started, logs):
        run.wait()
        with open(log, encoding='utf-8', errors='replace') as f:
            out = f.read()
        if run.returncode:
            sys.exit('views.py failed:\n' + out[-2000:])
        folders.append(out.strip().splitlines()[-1])
        os.remove(log)
    return folders


def one_after_the_other(name, runs, seconds):
    """Such runs in one seat, for one place in the line where a pair needs two. Their folders."""
    command = [sys.executable, '-I', ONE_SEAT, '--name', 'event-' + name]
    for args, _ in runs:
        command += [str(seconds), shlex.join([sys.executable, '-I', VIEWS, 'shoot'] + args)]
    done = subprocess.run(command, cwd=HOME, env=dict(os.environ, **runs[0][1]), capture_output=True, text=True, errors='replace')
    folders = re.findall(r'^[A-Za-z]:.*[\\/]views[\\/][^\\/\s]+$', done.stdout, re.M)  # (not the folders inside them)
    if done.returncode or len(folders) != len(runs):
        sys.exit('one_seat.py failed:\n' + (done.stdout + done.stderr)[-2000:])
    return folders


def log_of(folder):
    """The game's own log of a run of views.py."""
    name = next(os.path.join(folder, d, 'bf1943.log') for d in os.listdir(folder) if d.startswith('bench-'))
    with open(name, encoding='utf-8', errors='replace') as f:
        return f.read()


def shot(name, spot, settings, build=None, profile='plain', preset=''):
    # With the sky on, ours draws it once its pipelines are made (over a minute on a loaded PC with an empty driver
    # cache), so those pictures are taken later.
    late = ['--after', '90'] if settings.get('native_x_renderer_sky') == 'true' else []
    return (['--name', name, '--map', 'wake', '--profile', profile, '--spot=' + spot] + late
            + (['--preset', preset] if preset else [])
            + ['--setting=cvar.%s = %s' % item for item in settings.items()]
            + (['--build', build] if build else []))


def mean_picture(folder, size=40):
    """The mean of a run's pictures, and of that the mean of each square of so many pixels."""
    import numpy as np
    from PIL import Image
    folder = next(d for d in [folder] + [os.path.join(folder, n) for n in sorted(os.listdir(folder))]
                  if os.path.exists(os.path.join(d, 'views.json')))
    with open(os.path.join(folder, 'views.json')) as f:
        names = [s['file'] for s in json.load(f) if 'file' in s]
    pictures = [np.asarray(Image.open(os.path.join(folder, n)).convert('RGB'), np.float32) for n in names]
    whole = np.mean(pictures, axis=0)
    h, w = whole.shape[0] // size, whole.shape[1] // size
    return len(pictures), whole, whole[:h * size, :w * size].reshape(h, size, w, size, 3).mean(axis=(1, 3))


def bulbs(build):
    """The case `bulbs`: whether the light and the glow of a garland's bulbs are the original's."""
    import numpy as np
    from PIL import Image
    runs = side_by_side('bulbs', [(shot('event-test-%s-bulbs' % side, BULBS, {}, folder) + ['--at', BULBS_AT], EVENT)
                                  for side, folder in (('ref', None), ('our', build))])
    (a, first, x), (b, second, y) = [mean_picture(folder) for folder in runs]
    left, top, right, bottom = BULBS_PART
    apart = np.abs(y - x).max(axis=2)
    apart = apart[int(top * len(apart)):int(bottom * len(apart)), int(left * len(apart[0])):int(right * len(apart[0]))]
    ok = apart.max() <= BULBS_MOST[0] and apart.mean() <= BULBS_MOST[1]
    out = os.path.join(HOME, 'local', 'r2d', 'event', 'bulbs-%d.png' % os.getpid())
    Image.fromarray(np.concatenate([first, second, np.clip(128 + 4 * (second - first), 0, 255)], axis=1).astype(np.uint8)).save(out)
    print('bulbs: the means of %d and %d pictures round the garland, in squares: %.2f levels apart at most, %.2f on average, at most %g and '
          '%g: %s  %s' % (a, b, apart.max(), apart.mean(), *BULBS_MOST, 'ok' if ok else 'FAILED', out), flush=True)
    return ok


def world(case):
    """What tells the tests' server one of the weather's cases (features/weather/test/pair.py)."""
    sys.path.insert(0, os.path.join(ROOT, 'port', 'renderer', 'features', 'weather', 'test'))
    import pair as weather
    return ['--server-arg=' + x for x in weather.world_args(case)]


def show(build, look):
    """--show: whether every picture was taken with the song playing. The sheet is for the eye."""
    import datetime
    from PIL import Image, ImageDraw
    env = dict(BF_DEV_KEEP_LOOK='1', BF_DEV_EVENT_MUSIC=SONG, BF_DEV_EVENT_MUSIC_DELAY='80', BF_DEV_EVENT_MUSIC_SEEK=str(SONG_FROM),
               BF_DEV_EVENT_MUSIC_FLAGS=str(2 * look + (look > 1)))  # (the lowest bit: the sky takes the beats' colours too)
    more = ['--at', ','.join('%d' % s for s in range(8, 60, 2))]
    more += world('nightstorm' if look == 3 else 'night')
    runs = one_after_the_other('show%d' % look, [(shot('event-show%d-%s' % (look, side), BALL, SKY, folder) + more, env)
                                                 for side, folder in (('ref', None), ('our', build))], 190)
    taken = []
    for folder in runs:
        log = log_of(folder)
        folder = next(os.path.join(folder, n) for n in os.listdir(folder) if n.startswith('bench-'))
        stamps = [re.search(r'(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d+).*' + words, log)
                  for words in ('BF bench: free camera on', 'BF event music: BF_DEV_EVENT_MUSIC starts')]
        if not all(stamps):
            sys.exit('no song in ' + folder)
        flies, plays = [datetime.datetime.strptime(m[1], '%Y-%m-%d %H:%M:%S.%f').timestamp() for m in stamps]
        with open(os.path.join(folder, 'views.json')) as f:
            taken.append([(SONG_FROM + flies - plays + s['taken'], os.path.join(folder, s['file'])) for s in json.load(f) if 'file' in s])
    rows = [(one, min(taken[1], key=lambda other: abs(other[0] - one[0]))) for one in taken[0] if one[0] > SONG_FROM + 1]
    rows = [r for r in rows if abs(r[0][0] - r[1][0]) <= 1.0]
    w, h = 960, 540
    sheet = Image.new('RGB', (2 * w, h * len(rows)))
    for y, row in enumerate(rows):
        for x, (second, path) in enumerate(row):
            sheet.paste(Image.open(path).convert('RGB').resize((w, h)), (x * w, y * h))
            ImageDraw.Draw(sheet).text((x * w + 8, y * h + 6), '%s, %.1f s of the song' % (('ref', 'our')[x], second), fill=(255, 255, 0))
    out = os.path.join(HOME, 'local', 'r2d', 'event', 'show%d-%d.jpg' % (look, os.getpid()))
    if rows:
        sheet.save(out, quality=88)
    print('show %d: %d moments of the song in both, %.2f s apart at most: %s' % (
        look, len(rows), max([abs(a[0] - b[0]) for a, b in rows], default=0), out if rows else 'FAILED'), flush=True)
    return bool(rows)


def pair(first, second, part=None):
    """The percent of the still picture, or of this part of it, 12 levels or more apart."""
    found = re.search(r'12 levels or more apart ([0-9.]+)%', views(['pair', first, second]))
    if not part or not found:
        return float(found.group(1)) if found else 100.0
    import numpy as np
    from PIL import Image
    sys.path.insert(0, os.path.dirname(VIEWS))
    import views as pictures
    frames = []
    for folder in (first, second):
        folder = pictures.run_folder(folder)
        with open(os.path.join(folder, 'views.json')) as f:
            shown = [np.asarray(Image.open(os.path.join(folder, x['file'])).convert('RGB')) for x in json.load(f) if 'file' in x]
        h, w = shown[0].shape[:2]
        x0, y0, x1, y1 = (round(n * size) for n, size in zip(part, (w, h, w, h)))
        frames.append([x[y0:y1, x0:x1] for x in shown])
    still, difference = pictures.compare_still(frames)
    return 100.0 * float(np.mean(np.abs(difference[still]).max(axis=1) >= pictures.SEEN)) if still.any() else 100.0


def parts(folder):
    """The card's milliseconds a frame by part: the mean of the log's lines after the first two (the match's start)."""
    lines = [x for x in log_of(folder).splitlines() if 'ms a frame by part' in x]
    found = {}
    for line in lines[2:]:
        for name, ms in re.findall(r"([a-zA-Z][a-zA-Z0-9' ]+?) ([0-9]+[.][0-9]+) [(][0-9]+[)]", line):
            found.setdefault(name, []).append(float(ms))
    return ['%8.3f  the card, %s' % (sum(v) / len(lines[2:]), name) for name, v in found.items()]


def cost(a, build):
    """What the event costs, or what a change of our code gained: two runs side by side (BF_TEST_TOGETHER), so both get
    the same share of the PC."""
    os.environ.pop('BF_DEV_CHRISTMAS', None)
    settings = {'native_x_renderer_gpu_sections': 'true'}
    out = os.path.join(HOME, 'local', 'r2d', 'event')
    os.makedirs(out, exist_ok=True)
    event = {} if a.no_event else EVENT
    pairs = None
    if a.other:
        pairs = [('our', 'on', build, event), ('ref', 'on', None, event) if a.other == 'ref' else
                 ('other', 'on', os.path.abspath(a.other), event)]
    if a.against:
        name, value = a.against.split('=', 1)
        pairs = [('our', 'with', build, event), ('our', 'without', build, dict(event, **{name: value}))]
    window, sets = [], None
    if a.size:  # a window is given in the system's units, 2.5 pixels each where Windows enlarges by 250%
        ctypes.windll.user32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))
        scale = ctypes.windll.user32.GetDpiForSystem() / 96
        window = ['--arg=--window_%s=%d' % (name, round(int(x) / scale)) for name, x in zip(('width', 'height'), a.size.split('x'))]
    if a.cores:
        sets = weak_pc().core_sets(weak_pc().physical_cores(), a.cores)
    for turn in range(a.turns):
        for side in ([None] if pairs else [a.side] if a.side else ['ref', 'our']):
            two = pairs or [(side, 'on', build if side == 'our' else None, EVENT), (side, 'off', build if side == 'our' else None, {})]
            runs, reports = [], []
            for label, what, folder, env in reversed(two) if turn % 2 else two:
                report = os.path.join(out, 'report-%d-%s-%s-%d' % (os.getpid(), label, what, turn))
                reports.append((label, what, report))
                here = dict(env, BF_DRAW_REPORT=report) if a.counts else dict(env)
                if a.sample:  # (ours alone) where the renderer's threads are: 20 s in the match
                    here.update(BF_RENDER_PROFILE='%s,20' % a.sample, BF_RENDER_PROFILE_OUT=os.path.join(
                        out, 'profile-%s-%s-%d.txt' % (label, what, turn)))
                    # Without this the names come only while the build's own worktree has not been linked again.
                    here.setdefault('_NT_SYMBOL_PATH', folder or '')
                more = ['--bots', str(a.bots)] + window
                if sets:  # the first in the line has the first set: they change places each turn
                    more += ['--cores', '%x,%x' % sets[len(runs)]]
                own = dict(settings)
                if a.event_server and env:
                    own.update(LOOK)
                    here['BF_DEV_KEEP_LOOK'] = '1'
                    more += world('blizzard')
                elif a.event_server:  # (as late as the one with the sky: both cameras fly at the same time)
                    more += ['--after', '90']
                runs.append((shot('event-cost-%s-%s' % (label, what), a.spot, own, folder, a.profile, a.preset)
                             + ['--at', '40'] + more, here))
            for (label, what, report), folder in zip(reports, side_by_side('cost-%d' % turn, runs, bool(sets))):
                with open(os.path.join(folder, 'cost.txt')) as f:
                    print('%s, %s, turn %d: %s\n%s' % (label, what, turn + 1, folder, f.read().rstrip()))
                print('\n'.join(parts(folder)))
                for name in sorted(os.listdir(out)):
                    if name.startswith(os.path.basename(report) + '.'):
                        with open(os.path.join(out, name), encoding='utf-8', errors='replace') as f:
                            if '.features.' in name:
                                print(''.join('          ' + x for x in f if x.startswith(COUNTED)).rstrip())
                        os.remove(os.path.join(out, name))
                print(flush=True)


def main():
    p = argparse.ArgumentParser()
    p.add_argument('build')
    p.add_argument('--case', choices=sorted(CASES) + ['bulbs'], action='append', help='one or more cases, else all')
    p.add_argument('--show', type=int, choices=[1, 2, 3])
    p.add_argument('--cost', action='store_true')
    p.add_argument('--side', choices=['ref', 'our'])
    p.add_argument('--other', default='')
    p.add_argument('--against', default='')
    p.add_argument('--no-event', action='store_true')
    p.add_argument('--profile', default='plain')
    p.add_argument('--preset', default='')
    p.add_argument('--spot', default=SNOWMAN)
    p.add_argument('--turns', type=int, default=1)
    p.add_argument('--sample', default='')
    p.add_argument('--size', default='', help='the window in pixels')
    p.add_argument('--cores', type=int, default=0)
    p.add_argument('--bots', type=int, default=0)
    p.add_argument('--counts', action='store_true')
    p.add_argument('--event-server', action='store_true')
    p.add_argument('--one-seat', action='store_true')
    a = p.parse_args()
    build = os.path.abspath(a.build)
    a.spot = BULBS if a.spot == 'bulbs' else a.spot
    if a.cost:
        cost(a, build)
        return 0
    if a.show:
        return 0 if show(build, a.show) else 1
    failed = 0
    if not a.case or 'bulbs' in a.case:
        failed += not bulbs(build)
    for name, (spot, env, most, settings) in sorted(CASES.items()):
        if a.case and name not in a.case:
            continue
        both = [(shot('event-test-ref-' + name, spot, settings), env), (shot('event-test-our-' + name, spot, settings, build), env)]
        ref, our = one_after_the_other(name, both, 170 if '--after' in both[0][0] else 90) if a.one_seat else side_by_side(name, both)
        apart = pair(ref, our, PARTS.get(name))
        ok = apart <= most
        failed += not ok
        print('%s: %.2f%% apart, at most %.2f%%: %s' % (name, apart, most, 'ok' if ok else 'FAILED'), flush=True)
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
