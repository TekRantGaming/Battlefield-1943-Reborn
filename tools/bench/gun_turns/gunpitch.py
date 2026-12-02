"""fastturn-gun-0487 (pitch): the drawn arms and gun in the view's own frame, per frame (BF_DEV_GUNVIEW lines), in
degrees. Unlike gunaim.py's yaw about the vertical, this holds straight up and straight down: the gun's mean direction
d is taken against the aim's right, up and forward (the aim's yaw and pitch, no roll), as the screen shows it.

  python -I gunpitch.py <run dir> [...]

  x / y      : the gun's angle across / up the screen against the view (median while still)
  jump       : the largest frame to frame turn of the gun against the view (both axes), and the 99th percentile
  y jump     : the same, up the screen only
  up / down  : the gun's median y while the view pitches up / down (a gap from 'still' = the gun trails the view)
  limit      : the same jump max on frames with the view within 3 degrees of a look limit
  back       : frames where the gun's y against the view reverses by over 0.1 degree twice in a row (back and forth)
"""
import math
import re
import sys
from pathlib import Path

GV = re.compile(r'BF gunview: t (\d+) frame (\d+) update (\d+) tick (\d+) f (\S+) yaw (\S+) pitch (\S+) aim (\S+) '
                r'dir (\S+) (\S+) (\S+)')


def pct(v, p):
    v = sorted(v)
    return v[min(len(v) - 1, max(0, int(round(p / 100 * (len(v) - 1)))))] if v else float('nan')


def rows_of(run):
    rows = []
    for line in open(Path(run) / 'bf1943.log', encoding='utf-8', errors='replace'):
        m = GV.search(line)
        if not m:
            continue
        t = int(m.group(1)) / 1e6
        rel = float(m.group(7))
        a = float(m.group(8))
        d = [float(m.group(i)) for i in (9, 10, 11)]
        n = math.sqrt(sum(x * x for x in d))
        if not n > 0:
            continue
        d = [x / n for x in d]
        p = math.asin(max(-1, min(1, d[1]))) - rel  # the aim's pitch
        fwd = (math.cos(p) * math.sin(a), math.sin(p), math.cos(p) * math.cos(a))
        right = (math.cos(a), 0.0, -math.sin(a))
        up = (-math.sin(p) * math.sin(a), math.cos(p), -math.sin(p) * math.cos(a))
        lx = sum(i * j for i, j in zip(d, right))
        ly = sum(i * j for i, j in zip(d, up))
        lz = sum(i * j for i, j in zip(d, fwd))
        rows.append(dict(t=t, frame=int(m.group(2)), tick=int(m.group(4)), f=float(m.group(5)), aim=a, pitch=p,
                         v=(lx, ly, lz), x=math.degrees(math.atan2(lx, lz)), y=math.degrees(math.atan2(ly, lz))))
    return rows


def ang(u, v):
    c = sum(i * j for i, j in zip(u, v))
    return math.degrees(math.acos(max(-1.0, min(1.0, c))))


def one(run, quiet=False):
    rows = rows_of(run)
    rows = rows[len(rows) // 5:]  # past the spawn
    if len(rows) < 50:
        return f'{Path(run).name}: {len(rows)} frames'
    span = rows[-1]['t'] - rows[0]['t']
    frames = rows[-1]['frame'] - rows[0]['frame'] + 1  # the share of frames the gun was logged on: 'seen'
    lo = min(r['pitch'] for r in rows)
    hi = max(r['pitch'] for r in rows)
    jumps, yj, lim, up, down, still = [], [], [], [], [], []
    pairs = [(a, b) for a, b in zip(rows, rows[1:]) if b['frame'] == a['frame'] + 1]  # consecutive frames only
    for a, b in pairs:
        j = ang(a['v'], b['v'])
        jumps.append(j)
        yj.append(abs(b['y'] - a['y']))
        if min(b['pitch'] - lo, hi - b['pitch']) < math.radians(3):
            lim.append(j)
        dp = b['pitch'] - a['pitch']
        (up if dp > 1e-3 else down if dp < -1e-3 else still).append(b['y'])
    back = 0
    for a, b, c in zip(rows, rows[1:], rows[2:]):
        if not (b['frame'] == a['frame'] + 1 and c['frame'] == b['frame'] + 1):
            continue
        d1, d2 = b['y'] - a['y'], c['y'] - b['y']
        if abs(d1) > 0.1 and abs(d2) > 0.1 and d1 * d2 < 0:
            back += 1
    f = lambda v: f'{pct(v, 50):6.2f}' if v else '     -'
    sx = pct([r['x'] for r in rows], 50)
    return (f'{Path(run).name:20s} fps {frames / span:6.1f} seen {100 * len(rows) / frames:3.0f}%  view pitch {math.degrees(lo):6.1f}..{math.degrees(hi):5.1f}  '
            f'jump max {max(jumps):5.2f} p99 {pct(jumps, 99):5.2f}  y jump max {max(yj):5.2f}  '
            f'limit {max(lim) if lim else 0:5.2f}  back {100 * back / len(rows):4.1f}%  '
            f'x {sx:6.2f}  y still {f(still)} up {f(up)} down {f(down)}')


if __name__ == '__main__':
    for r in sys.argv[1:]:
        print(one(r))
