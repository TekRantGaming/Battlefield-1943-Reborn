"""fastturn-gun-0487: the drawn first person gun against the rendered view, frame by frame.

  python gunan.py <run dir> [<run dir> ...] [--svg out.svg --from <s> --len <s>]

From BF_DEV_GUNVIEW (the arms and gun's mean direction from the eye, after the skeleton's last pass) and BF_DEV_VIEWLINES
(the rendered camera of each client update). For every frame: the gun's yaw and pitch in the view (degrees), the view's
yaw and its turn rate (deg/s). Figures over the turning window:
 - jit: the gun's yaw against its own smooth curve (a centred 50 ms mean): RMS and 99th percentile (degrees);
 - back: frames where the gun's yaw against the view changes direction by more than 0.05 degrees both ways (%);
 - lead: frames turning over 100 deg/s where the gun sits on the side the view turns to (it should trail) (%);
 - step: the largest frame to frame change of the gun's yaw against the view (degrees);
 - range: the gun's yaw against the view, 1st and 99th percentiles (how far it swings).
"""
import math
import re
import sys
from pathlib import Path

GV = re.compile(r'BF gunview: t (\d+) frame (\d+) update (\d+) tick (\d+) f (\S+) yaw (\S+) pitch (\S+) aim (\S+) '
                r'dir (\S+) (\S+) (\S+) eye (\S+) (\S+) (\S+)')
VIEW = re.compile(r'BF view: update (\d+) pos (\S+) (\S+) (\S+) rows (\S+) (\S+) (\S+) (\S+) (\S+) (\S+) (\S+) (\S+) (\S+)')


def load(run):
    views, frames = {}, {}
    for line in open(Path(run) / 'stdout.txt', encoding='utf-8', errors='replace'):
        if 'BF view:' in line:
            m = VIEW.search(line)
            if m:
                g = [float(x) for x in m.groups()[1:]]
                views.setdefault(int(m.group(1)), (g[0:3], g[3:6], g[6:9], g[9:12]))
            continue
        if 'BF gunview:' in line:
            m = GV.search(line)
            if m:
                g = m.groups()
                frames[int(g[1])] = dict(t=int(g[0]) / 1e6, update=int(g[2]), tick=int(g[3]), f=float(g[4]),
                                         ayaw=math.degrees(float(g[5])), apitch=math.degrees(float(g[6])),
                                         aim=float(g[7]), d=[float(x) for x in g[8:11]])
    seq = []
    for fr in sorted(frames):
        x = frames[fr]
        v = views.get(x['update'])
        if not v:
            continue
        _, right, up, back = v
        d = x['d']
        r = sum(a * b for a, b in zip(d, right))
        u = sum(a * b for a, b in zip(d, up))
        z = -sum(a * b for a, b in zip(d, back))
        if z <= 0.05:
            continue
        x['gyaw'] = math.degrees(math.atan2(r, z))  # + right of the view's centre
        x['gpitch'] = math.degrees(math.atan2(u, math.hypot(r, z)))
        x['vyaw'] = math.degrees(math.atan2(-back[0], -back[2]))
        x['frame'] = fr
        seq.append(x)
    # the view's turn rate (deg/s, unwrapped)
    for a, b in zip(seq, seq[1:]):
        dt = b['t'] - a['t']
        dy = (b['vyaw'] - a['vyaw'] + 180) % 360 - 180
        b['rate'] = dy / dt if dt > 0 else 0.0
    if seq:
        seq[0]['rate'] = 0.0
    return seq


def figures(seq, t0=None, t1=None):
    s = [x for x in seq if (t0 is None or x['t'] >= t0) and (t1 is None or x['t'] <= t1)]
    turning = [x for x in s if abs(x['rate']) > 30]
    if len(s) < 100:
        return {'error': f'{len(s)} frames'}
    # smooth curve: centred mean over +-25 ms
    ts = [x['t'] for x in s]
    ys = [x['gyaw'] for x in s]
    res = []
    j0 = 0
    j1 = 0
    acc = 0.0
    n = len(s)
    for i in range(n):
        while j1 < n and ts[j1] <= ts[i] + 0.025:
            acc += ys[j1]
            j1 += 1
        while ts[j0] < ts[i] - 0.025:
            acc -= ys[j0]
            j0 += 1
        res.append(ys[i] - acc / (j1 - j0))
    a = sorted(abs(r) for r in res)
    back = 0
    steps = []
    for i in range(1, n - 1):
        d1, d2 = ys[i] - ys[i - 1], ys[i + 1] - ys[i]
        steps.append(abs(d1))
        if abs(d1) > 0.05 and abs(d2) > 0.05 and d1 * d2 < 0:
            back += 1
    fast = [x for x in s if abs(x['rate']) > 100]
    lead = sum(1 for x in fast if x['gyaw'] * x['rate'] > 0 and abs(x['gyaw']) > 0.3)
    srt = sorted(ys)
    dts = sorted(b['t'] - a['t'] for a, b in zip(s, s[1:]))
    return {'frames': n, 'fps': 1 / dts[len(dts) // 2], 'turning': len(turning),
            'maxrate': max(abs(x['rate']) for x in s),
            'jit_rms': math.sqrt(sum(r * r for r in res) / n), 'jit_p99': a[99 * n // 100], 'jit_max': a[-1],
            'back%': 100 * back / n, 'lead%': 100 * lead / max(1, len(fast)), 'step_max': max(steps),
            'step_p99': sorted(steps)[99 * len(steps) // 100],
            'range': (srt[n // 100], srt[99 * n // 100])}


def svg(seqs, names, out, t_from, t_len):
    W, H = 1200, 260 * len(seqs) + 40
    parts = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{W}" height="{H}" font-family="sans-serif" font-size="12">',
             '<rect width="100%" height="100%" fill="white"/>']
    for k, (seq, name) in enumerate(zip(seqs, names)):
        y0 = 20 + k * 260
        s0 = [x for x in seq if abs(x['rate']) > 100]
        base = s0[0]['t'] + t_from if s0 else seq[0]['t'] + t_from
        s = [x for x in seq if base <= x['t'] <= base + t_len]
        if not s:
            continue
        parts.append(f'<text x="10" y="{y0 + 12}">{name}: gun yaw against the view (blue, degrees, scale left), '
                     f'view turn rate (grey, deg/s / 100)</text>')
        gy = [x['gyaw'] for x in s]
        lim = max(1.0, max(abs(v) for v in gy) * 1.1, max(abs(x['rate']) for x in s) / 100 * 1.05)
        def px(t):
            return 50 + (t - base) / t_len * (W - 70)
        def py(v):
            return y0 + 130 - v / lim * 105
        parts.append(f'<line x1="50" x2="{W - 20}" y1="{py(0)}" y2="{py(0)}" stroke="#ccc"/>')
        for v in (-lim, lim):
            parts.append(f'<text x="5" y="{py(v) + 4}">{v:+.1f}</text>')
        parts.append('<polyline fill="none" stroke="#999" stroke-width="1" points="' +
                     ' '.join(f'{px(x["t"]):.1f},{py(x["rate"] / 100):.1f}' for x in s) + '"/>')
        parts.append('<polyline fill="none" stroke="#1060d0" stroke-width="1.2" points="' +
                     ' '.join(f'{px(x["t"]):.1f},{py(x["gyaw"]):.1f}' for x in s) + '"/>')
        for x in s:
            parts.append(f'<circle cx="{px(x["t"]):.1f}" cy="{py(x["gyaw"]):.1f}" r="1.3" fill="#1060d0"/>')
    parts.append('</svg>')
    Path(out).write_text('\n'.join(parts))


def main():
    args = sys.argv[1:]
    out = None
    t_from, t_len = 0.0, 2.0
    runs = []
    i = 0
    while i < len(args):
        if args[i] == '--svg':
            out = args[i + 1]; i += 2
        elif args[i] == '--from':
            t_from = float(args[i + 1]); i += 2
        elif args[i] == '--len':
            t_len = float(args[i + 1]); i += 2
        else:
            runs.append(args[i]); i += 1
    seqs = []
    for r in runs:
        seq = load(r)
        seqs.append(seq)
        mv = [x for x in seq if abs(x['rate']) > 30]
        t0 = mv[0]['t'] if mv else None
        f = figures(seq, t0, t0 + 40 if t0 else None)
        print(Path(r).name, {k: (round(v, 3) if isinstance(v, float) else
                                 tuple(round(z, 2) for z in v) if isinstance(v, tuple) else v) for k, v in f.items()})
    if out:
        svg(seqs, [Path(r).name for r in runs], out, t_from, t_len)


if __name__ == '__main__':
    main()
