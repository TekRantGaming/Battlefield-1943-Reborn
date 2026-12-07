#!/usr/bin/env python3
"""The pilot's vehicle and mounted gun readings, from the player's game log of a course run (dev_pad.cpp,
vehicle_mouse.cpp with bf_debug_vehicle_mouse on) and its results (the vehicle's place at each step's start).

  python3 tools/pilot_vehicles.py <run dir> --course tools/pilot_courses/tank_range.course
  python3 tools/pilot_vehicles.py --self-test

Per step (named by the course):
  parts      the seat's turning parts as the game has them: concept 6 (yaw) and 5 (pitch), their limits in degrees
             ("free": all the way round), logged once a seat ("BF vehicle mouse: seat ... part")
  turn       the median turning rate (degrees a second) of the seat's first yaw and pitch parts while they move (over 5
             degrees a second), the time they moved and the input the game read ("BF vehicle mouse rate", 4 a second;
             its rate is the part body's turn, good at 30 Hz: the baseline)
  camera     the camera's places (dev_pad.cpp "BF pilot view") grouped by their distance from the vehicle (the step's
             start in results.jsonl: a parked vehicle) to 0.5 m: each view's median distance and height over it
  heat       the gauge watched (BF_PILOT_HEAT_SCAN's "BF pilot heat watch": the address with most changes in 0..1):
             shots (its rises), its peak, when it reached full and how long it stayed there, and the cooling rate
             (its longest fall, a second or more)
Standard library only.
"""
import argparse
import json
import math
import re
import statistics
import sys
from datetime import datetime
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
from pilot_weapons import course_steps  # noqa: E402

T = r"^\S+ (\d\d:\d\d:\d\d\.\d+)"
STEP = re.compile(T + r".*BF pilot step: (\d+) begins")
RATE = re.compile(T + r".*BF vehicle mouse rate: yaw ([\d.]+) deg/s \(input ([-\d.]+).*pitch ([\d.]+) deg/s \(input ([-\d.]+)")
PART = re.compile(r"BF vehicle mouse: seat #\d+ \(([^)]*)\): part \w+ on concept (\d) \(data \w+, (free, )?limits (-?\d+) to (-?\d+)")
VIEW = re.compile(T + r".*BF pilot view: step (\d+) camera at (-?[\d.]+) (-?[\d.]+) (-?[\d.]+)")
WATCH = re.compile(T + r".*BF pilot heat watch: step (\d+) ([0-9A-F]{8}) (-?[\d.]+)")


def seconds(clock):
    return (datetime.strptime(clock, "%H:%M:%S.%f") - datetime(1900, 1, 1)).total_seconds()


def parse(log_text):
    begins, rates, parts, views, watch = {}, {}, {}, {}, {}
    step = 0
    for line in log_text.splitlines():
        m = STEP.search(line)
        if m:
            step = int(m.group(2))
            begins[step] = seconds(m.group(1))
            continue
        m = RATE.search(line)
        if m and step:
            rates.setdefault(step, []).append((seconds(m.group(1)),) + tuple(float(x) for x in m.groups()[1:]))
            continue
        m = PART.search(line)
        if m and step:
            parts.setdefault(step, set()).add((m.group(1), int(m.group(2)), "free" if m.group(3) else f"{m.group(4)} to {m.group(5)}"))
            continue
        m = VIEW.search(line)
        if m:
            views.setdefault(int(m.group(2)), []).append(tuple(float(x) for x in m.groups()[2:]))
            continue
        m = WATCH.search(line)
        if m:
            watch.setdefault(m.group(3), []).append((seconds(m.group(1)), int(m.group(2)), float(m.group(4))))
    return begins, rates, parts, views, watch


def places(results_text):
    """Each step's first place (the results' note "from x y z"), by name in order."""
    out = {}
    for line in results_text.splitlines():
        try:
            r = json.loads(line)
        except ValueError:
            continue
        m = re.search(r"from (-?[\d.]+) (-?[\d.]+) (-?[\d.]+)", r.get("note", ""))
        if m and r["step"] not in out:
            out[r["step"]] = tuple(float(x) for x in m.groups())
    return out


def turn(samples):
    """(yaw rate, pitch rate, seconds moving, yaw input, pitch input) while the parts moved; None: never."""
    moving = [s for s in samples if s[1] > 5 or s[3] > 5]
    if not moving:
        return None
    yaw = [s[1] for s in moving if s[1] > 5]
    pitch = [s[3] for s in moving if s[3] > 5]
    return (statistics.median(yaw) if yaw else 0.0, statistics.median(pitch) if pitch else 0.0,
            moving[-1][0] - moving[0][0] + 0.25, statistics.median(s[2] for s in moving),
            statistics.median(s[4] for s in moving))


def heat(points, start):
    """Shots, peak, when full (s from the step's start) and for how long, the cooling rate (a second's fall or more)."""
    shots = sum(1 for a, b in zip(points, points[1:]) if b[2] > a[2])
    peak = max(p[2] for p in points)
    full = [p[0] - start for p in points if p[2] >= 0.999]
    best, i = (0, 0, 0), 0
    while i < len(points) - 1:
        j = i
        while j + 1 < len(points) and points[j + 1][2] < points[j][2]:
            j += 1
        if points[j][0] - points[i][0] > best[0]:
            best = (points[j][0] - points[i][0], i, j)
        i = j + 1
    rate = None
    if best[0] >= 1.0:
        a, b = points[best[1]], points[best[2]]
        rate = (a[2] - b[2]) / (b[0] - a[0])
    held = None
    if full:  # from the first full to the first fall after it
        after = [p for p in points if p[0] - start > full[0] and p[2] < 0.999]
        held = (after[0][0] - start - full[0]) if after else None
    return shots, peak, (full[0] if full else None), held, rate


def report(steps, begins, rates, parts, views, watch, at):
    gauge = None
    # A gauge: every reading within 0..1 and some between (run pilot-tank2: a flag reading huge numbers between its
    # 0s and 1s was taken for one).
    cands = [(a, v) for a, v in watch.items()
             if any(0 < p[2] < 1 for p in v) and all(0.0 <= p[2] <= 1.0 for p in v)]
    if cands:
        gauge = max(cands, key=lambda kv: len(kv[1]))
    lines = []
    for n in sorted(steps):
        name = steps[n][0]
        out = []
        for seat, concept, limits in sorted(parts.get(n, ())):
            out.append(f"part ({seat}) concept {concept}: {limits}")
        t = turn(rates.get(n, []))
        if t:
            out.append(f"turn yaw {t[0]:.1f} deg/s, pitch {t[1]:.1f} deg/s, for {t[2]:.2f} s (input {t[3]:.2f}, {t[4]:.2f})")
        if n in views and name in at:
            v = at[name]
            # Its views: the camera's places grouped by distance (0.5 m): a turret's sweep turns the camera round
            # at one distance, a view switch moves it to another.
            groups = {}
            for c in views[n]:
                groups.setdefault(round(math.dist(c, v) * 2) / 2, []).append(c)
            for d in sorted(groups):
                cs = groups[d]
                dist = statistics.median(math.dist(c, v) for c in cs)
                up = statistics.median(c[1] - v[1] for c in cs)
                out.append(f"camera {dist:.2f} m from the vehicle, {up:.2f} m up ({len(cs)} places)")
        if gauge and n in begins:
            pts = [p for p in gauge[1] if p[1] == n]
            if len(pts) > 2:
                shots, peak, full, held, rate = heat(pts, begins[n])
                s = f"heat {gauge[0]}: {shots} shots, peak {peak:.3f}"
                if full is not None:
                    s += f", full at {full:.2f} s" + (f", held {held:.2f} s" if held is not None else "")
                if rate:
                    s += f", cooling {rate:.4f}/s"
                out.append(s)
        for o in out:
            lines.append(f"{n:4} {name:22} {o}")
    return "\n".join(lines)


def self_test():
    steps = course_steps("at a\nstep sweep look=1,0 seconds=4\nstep fire press=fire/0.3 seconds=3\nstep view press=view/3 seconds=4\n")
    assert steps[2][0] == "sweep" and steps[4][0] == "view", steps
    log = "\n".join([
        "2026-12-06 00:00:00.000 I core t1 BF pilot step: 2 begins",
        "2026-12-06 00:00:00.010 I core t1 BF vehicle mouse: seat #3 (driver): part 1F2F10A8 on concept 6 (data 1F7872B0, free, limits 0 to 0 degrees, squared input)",
        "2026-12-06 00:00:00.010 I core t1 BF vehicle mouse: seat #3 (driver): part 1F2F14B8 on concept 5 (data 1F787350, limits -25 to 12 degrees, squared input)",
        "2026-12-06 00:00:00.250 I core t1 BF vehicle mouse rate: yaw 120.0 deg/s (input 1.000, push 1.000), pitch 0.0 deg/s (input 0.000, push 0.000); push 1.000 in all",
        "2026-12-06 00:00:00.500 I core t1 BF vehicle mouse rate: yaw 124.0 deg/s (input 1.000, push 1.000), pitch 0.0 deg/s (input 0.000, push 0.000); push 1.000 in all",
        "2026-12-06 00:00:04.000 I core t1 BF pilot step: 3 begins",
        "2026-12-06 00:00:04.100 I core t1 BF pilot heat watch: step 3 1F6C076C 0.0740",
        "2026-12-06 00:00:04.200 I core t1 BF pilot heat watch: step 3 1F6C076C 0.0660",
        "2026-12-06 00:00:04.500 I core t1 BF pilot heat watch: step 3 1F6C076C 0.1400",
        "2026-12-06 00:00:05.000 I core t1 BF pilot heat watch: step 3 1F6C076C 0.0800",
        "2026-12-06 00:00:06.000 I core t1 BF pilot heat watch: step 3 1F6C076C 0.0000",
        "2026-12-06 00:00:07.000 I core t1 BF pilot step: 4 begins",
        "2026-12-06 00:00:07.100 I core t1 BF pilot view: step 4 camera at 0.00 11.00 -8.00",
    ])
    begins, rates, parts, views, watch = parse(log)
    at = places('{"step":"view","metric":"done","value":4,"status":"ok","note":"3 samples, from 0.0 10.0 0.0"}\n')
    text = report(steps, begins, rates, parts, views, watch, at)
    assert "concept 6: free" in text and "concept 5: -25 to 12" in text, text
    assert "turn yaw 122.0 deg/s" in text, text
    assert "heat 1F6C076C: 1 shots, peak 0.140" in text and "cooling 0.0933/s" in text, text
    assert "camera 8.06 m from the vehicle, 1.00 m up (1 places)" in text, text
    print("pilot_vehicles self-test: ok")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("run", nargs="?", help="a pilot_rounds.py --out folder (user/bf1943.log, results.jsonl)")
    ap.add_argument("--course", required=False)
    ap.add_argument("--self-test", action="store_true")
    a = ap.parse_args()
    if a.self_test:
        return self_test()
    run = Path(a.run)
    steps = course_steps(Path(a.course).read_text())
    begins, rates, parts, views, watch = parse((run / "user" / "bf1943.log").read_text(errors="replace"))
    at = places((run / "results.jsonl").read_text(errors="replace"))
    print(report(steps, begins, rates, parts, views, watch, at))


if __name__ == "__main__":
    sys.exit(main())
