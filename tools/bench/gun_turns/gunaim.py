"""fastturn-gun-0487: the drawn arms and gun against the aim matrix the camera copies (BF_DEV_GUNVIEW yaw/pitch),
per frame, in degrees. python -I gunaim.py <run dir> [...]

  spread  : the gun's yaw against the aim, 1st to 99th percentile width (0 = it never moves against the view)
  max     : the largest distance from its median (degrees)
  jump    : the largest frame to frame change of that angle, and the 99th percentile
  turning : the median while the view turns right / left (a gap from 'still' = the gun trails the view)
"""
import math
import re
import sys
from pathlib import Path

GV = re.compile(r'BF gunview: t (\d+) frame (\d+) update (\d+) tick (\d+) f (\S+) yaw (\S+) pitch (\S+) aim (\S+)')


def pct(v, p):
    v = sorted(v)
    return v[min(len(v) - 1, max(0, int(round(p / 100 * (len(v) - 1)))))]


def one(run):
    rows = []
    log = Path(run) / 'bf1943.log'
    for line in open(log, encoding='utf-8', errors='replace'):
        m = GV.search(line)
        if m:
            rows.append((int(m.group(1)) / 1e6, math.degrees(float(m.group(6))), math.degrees(float(m.group(7))),
                         float(m.group(8))))
    rows = rows[len(rows) // 5:]  # past the spawn
    if len(rows) < 50:
        return f'{Path(run).name}: {len(rows)} frames'
    span = rows[-1][0] - rows[0][0]
    yaw = [r[1] for r in rows]
    pit = [r[2] for r in rows]
    med = pct(yaw, 50)
    still, right, left = [], [], []
    for a, b in zip(rows, rows[1:]):
        d = math.remainder(b[3] - a[3], 2 * math.pi)
        (right if d > 1e-3 else left if d < -1e-3 else still).append(b[1])
    jumps = [abs(b - a) for a, b in zip(yaw, yaw[1:])]
    pj = [abs(b - a) for a, b in zip(pit, pit[1:])]
    f = lambda v: f'{pct(v, 50):.2f}' if v else '-'
    return (f'{Path(run).name:22s} fps {len(rows) / span:6.1f}  spread {pct(yaw, 99) - pct(yaw, 1):5.2f}  '
            f'max {max(abs(y - med) for y in yaw):5.2f}  jump max {max(jumps):5.2f} p99 {pct(jumps, 99):4.2f}  '
            f'pitch jump max {max(pj):4.2f}  still {f(still)} right {f(right)} left {f(left)}')


if __name__ == '__main__':
    for r in sys.argv[1:]:
        print(one(r))
