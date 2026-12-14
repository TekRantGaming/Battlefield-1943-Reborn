"""Summary of a client's 'BF FPS' lines (BF_FRAME_STATS=1, every 5 s) for the stress runs: python -I fps_summary.py <run folder>...
Lines tagged [starting] or in a menu are left out, and the first 60 s in game."""
import glob, os, re, statistics, sys
RX = re.compile(r'^(\d\d):(\d\d):(\d\d)\.\d+ .*BF FPS ([\d.]+): (\d+) frames, average ([\d.]+) ms, 99% ([\d.]+) ms, '
                r'longest ([\d.]+) ms, (\d+) over 50 ms')
ALL = "--all" in sys.argv
for run in [a for a in sys.argv[1:] if a != "--all"]:
    rows = []
    for log in sorted(glob.glob(os.path.join(run, 'client*', 'bf1943-*.log'))):
        first = None
        for line in open(log, encoding='utf-8', errors='replace'):
            line = line[11:] if line[:2] == '20' else line
            m = RX.search(line)
            if not m or (('[starting]' in line or 'menu' in line.lower()) and not ALL):
                continue
            t = int(m[1]) * 3600 + int(m[2]) * 60 + int(m[3])
            first = t if first is None else first
            if t - first >= 60:
                rows.append((float(m[4]), float(m[6]), float(m[7]), float(m[8]), int(m[9])))
    if not rows:
        print('%s: no frame lines' % os.path.basename(run)); continue
    fps = [r[0] for r in rows]; avg = [r[1] for r in rows]; p99 = [r[2] for r in rows]
    print('%s: %d windows; FPS median %.1f (min %.1f); frame avg median %.2f ms; p99 median %.1f ms; longest max %.1f ms;'
          ' over 50 ms %d' % (os.path.basename(run), len(rows), statistics.median(fps), min(fps), statistics.median(avg),
                               statistics.median(p99), max(r[3] for r in rows), sum(r[4] for r in rows)))
