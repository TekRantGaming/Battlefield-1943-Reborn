"""ads-fire-0487: the gun against the view around each shot, from a run's BF_DEV_GUNVIEW / BF_DEV_STEADY_LOG lines.

  python -I gunshots.py <run dir> [...]

A run (a Rifleman, aimed down the sights, single shots 1.5 s apart, a frame burst over two of them):
  python -I gunrun.py <name> <build> 45 none BF_SPAWN_PRESSES=up,up,a,up,lsl,a,a,a BF_DEV_STEADY_LOG=200000       BF_MATCH_SCRIPT=31:lt/40,34:rt/0.12,35.5:rt/0.12,...,36.8:dump NXR_FRAME_DUMP=<existing dir>,rain,100,2

Per run: frames, FPS, share of uneven frames; for each shot (the shots counter going up) the gun's angle against the
aim (yaw, pitch, degrees) from 2 frames before to 24 after, relative to the frame before the shot; and the steady gun's
turn in those frames. Summary: per frame after the shot (mean over shots) and the largest frame to frame change.
"""
import math
import re
import sys
from pathlib import Path

GV = re.compile(r'BF gunview: t (\d+) frame (\d+) update (\d+) tick (\d+) f ([\d.]+) yaw (\S+) pitch (\S+) aim (\S+) '
                r'dir \S+ \S+ \S+ eye \S+ \S+ \S+ near (\d+) shots (\d+) uneven (\w+)')
ST = re.compile(r'BF steady gun: update (\d+) tick (\d+) raw (\S+) (\S+) turn (\S+) (\S+) uneven (\w+) near (\d+) shots (\d+)')
D = 180 / math.pi


def load(run):
    log = Path(run) / 'bf1943.log'
    gv, st = [], {}
    for line in open(log, encoding='utf-8', errors='replace'):
        m = GV.search(line)
        if m:
            gv.append(dict(t=int(m[1]) / 1e6, frame=int(m[2]), update=int(m[3]), tick=int(m[4]), yaw=float(m[6]) * D,
                           pitch=float(m[7]) * D, near=int(m[9]), shots=int(m[10]), uneven=m[11] in ('true', '1')))
            continue
        m = ST.search(line)
        if m:
            st[int(m[1])] = dict(raw_yaw=float(m[3]) * D, raw_pitch=float(m[4]) * D, turn_yaw=float(m[5]) * D,
                                 turn_pitch=float(m[6]) * D)
    return gv, st


def analyse(run, before=2, after=24):
    gv, st = load(run)
    if not gv:
        print(run, 'no gunview lines')
        return
    span = gv[-1]['t'] - gv[0]['t']
    print(f'== {Path(run).name}: {len(gv)} frames, {len(gv) / span:.1f} FPS, uneven {100 * sum(g["uneven"] for g in gv) / len(gv):.0f}%,'
          f' shots {gv[-1]["shots"] - gv[0]["shots"]}')
    starts = [i for i in range(1, len(gv)) if gv[i]['shots'] > gv[i - 1]['shots'] and gv[i]['update'] - gv[i - 1]['update'] <= 1]
    rows = []
    for i in starts:
        if i - before < 0 or i + after >= len(gv):
            continue
        ref = gv[i - 1]
        w = gv[i - before:i + after]
        # only a still view: the aim must not move (the kick is the camera's own; the aim stays)
        if max(abs(g['yaw'] - ref['yaw']) for g in w) > 20:
            continue
        rows.append([(g['yaw'] - ref['yaw'], g['pitch'] - ref['pitch'],
                      st.get(g['update'], {}).get('turn_yaw', 0.0), st.get(g['update'], {}).get('turn_pitch', 0.0),
                      g['near']) for g in w])
    if not rows:
        print('  no usable shots')
        return
    print(f'  {len(rows)} shots; per frame from the shot (mean): gun yaw, pitch against the aim; steady turn yaw, pitch; '
          f'bones near')
    for k in range(before + after):
        n = len(rows)
        m = [sum(r[k][j] for r in rows) / n for j in range(5)]
        print(f'  {k - before:+3d}  gun {m[0]:+7.3f} {m[1]:+7.3f}   turn {m[2]:+7.3f} {m[3]:+7.3f}   near {m[4]:.0f}')
    jumps = [max(math.hypot(r[k][0] - r[k - 1][0], r[k][1] - r[k - 1][1]) for k in range(1, len(r))) for r in rows]
    turns = [max(math.hypot(x[2], x[3]) for x in r) for r in rows]
    print(f'  largest frame to frame gun change per shot: max {max(jumps):.3f} mean {sum(jumps) / len(jumps):.3f} deg;'
          f' largest steady turn per shot: max {max(turns):.3f} mean {sum(turns) / len(turns):.3f} deg')


if __name__ == '__main__':
    for r in sys.argv[1:]:
        analyse(r)
