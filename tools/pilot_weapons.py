#!/usr/bin/env python3
"""The pilot's weapon timings, from the player's game log (dev_pad.cpp: "BF pilot step: N begins" and each change of
the magazine's count, "BF pilot magazine: step N count C").

  python3 tools/pilot_weapons.py <run dir> --course tools/pilot_courses/weapons.course
  python3 tools/pilot_weapons.py --self-test

Per step (named by the course; the weapon in hand from the server's results.jsonl note "held A>B"):
  shots      the count's steps down by one
  shot_interval  the median time between one weapon's shots in the step (a launcher's: its next round's loading;
             a step that taps fire is limited by its taps)
  switch     a switch step's start to the count's first change (the new weapon in hand, this side's view)
  draw_fire  a switch step's start to the first shot after that change (the draw, to the new weapon firing)
  reload     a reload step's start to the count's refill (a manual reload)
  reload_empty  the count reaching 0 to its refill (ammo is unlimited: an empty weapon refills after a timer)
  available  a step named *_wait (pressing a switch over and over): the last change in hand before it (a launcher's
             swap back to the gun) to the first change in it (the weapon back in hand)
Times are this side's log clock (ms), read once a pad poll: about one frame's resolution. Standard library only.
"""
import argparse
import json
import re
import sys
from datetime import datetime
from pathlib import Path

DRAW_WINDOW = 5.0  # s: a first shot later than this after a switch is not its draw (a tool has no count)
SWITCHES = ("next_weapon", "previous_weapon", "quick_switch")
LINE = re.compile(r"^(\S+ \S+) .*BF pilot (?:step: (\d+) begins|magazine: step (\d+) count (\d+) \(state (\w+)(, new)?\))")


def course_steps(text):
    """The course's steps in order (bot_pilot_course.cpp ParseCourse: at, survey and step lines; kit lines are not
    steps): number (1-based, the plan's) -> (name, kit, the step line's words)."""
    steps, kit = {}, -1
    for raw in text.splitlines():
        words = raw.split("#")[0].split()
        if not words:
            continue
        if words[0] == "kit":
            kit = int(words[1])
            continue
        name = {"at": lambda: "at " + words[1], "survey": lambda: "survey", "step": lambda: words[1]}.get(words[0])
        if name:
            steps[len(steps) + 1] = (name(), kit, words)
    return steps


def held_by_step(results_text):
    """Each step's weapon in hand, in the results' order (a name may repeat: a list per name)."""
    held = {}
    for line in results_text.splitlines():
        try:
            r = json.loads(line)
        except ValueError:
            continue
        m = re.search(r"held (\S+)", r.get("note", ""))
        if m:
            held.setdefault(r["step"], []).append(m.group(1).rstrip(","))
    return held


def parse_log(text):
    begins, mags = {}, []
    for line in text.splitlines():
        m = LINE.match(line)
        if not m:
            continue
        t = datetime.strptime(m.group(1), "%Y-%m-%d %H:%M:%S.%f").timestamp()
        if m.group(2):
            begins.setdefault(int(m.group(2)), t)  # a course's second life repeats no number: the first start
        else:
            mags.append((t, int(m.group(3)), int(m.group(4)), bool(m.group(6))))
    return begins, mags


def analyse(steps, begins, mags):
    """[(step number, name, kit, metric, value)]. The weapon in hand changes the count to its own (a swap); a refill
    brings it back to the most it held since the last swap (the weapon's size: a launcher's one loaded round too)."""
    out, shots, gaps = [], {}, {}
    prev, size, last_shot, empty_at, empty_step = None, 0, None, None, None
    switch_seen = {}  # switch step -> the time its new weapon came in hand
    last_switch = None
    add = lambda n, metric, v: out.append((n, *steps.get(n, ("?", -1, []))[:2], metric, v))
    for t, n, count, new in mags:
        words = steps.get(n, ("", -1, []))[2]
        press = next((w[6:] for w in words if w.startswith("press=")), "")
        is_switch = any(s in press for s in SWITCHES)
        if is_switch and n != last_switch:
            last_switch = n
        if new or prev is None:
            prev = size = count
            last_shot = empty_at = None
            continue
        if count == prev - 1:  # a shot
            shots.setdefault(n, []).append(t)
            if last_shot is not None and last_shot[1] == n:  # within one step: across steps is the course's pause
                gaps.setdefault(n, []).append(t - last_shot[0])
            last_shot = (t, n)
            if last_switch in switch_seen and not any(m[0] == last_switch and m[3] == "draw_fire" for m in out):
                if last_switch in begins and t - begins[last_switch] < DRAW_WINDOW:
                    add(last_switch, "draw_fire", t - begins[last_switch])
            if count == 0:
                empty_at, empty_step = t, n
        elif count != prev:
            if count == size and not (is_switch and n not in switch_seen):  # a refill of the weapon in hand
                if empty_at is not None:
                    add(empty_step, "reload_empty", t - empty_at)
                elif "reload" in press and n in begins:
                    add(n, "reload", t - begins[n])
            else:  # another weapon in hand
                if is_switch and n not in switch_seen:
                    switch_seen[n] = t
                    if n in begins:
                        add(n, "switch", t - begins[n])
                size, last_shot = count, None
            empty_at = None
        size = max(size, count)
        prev = count
    for n, (name, kit, _) in steps.items():  # a _wait step: its first change in hand, from the last one before it
        if not name.endswith("_wait") or n not in begins:
            continue
        before = [m for m in mags if m[0] < begins[n]]
        came = next((m for m in mags if m[1] == n and m[0] >= begins[n]), None)
        if before and came:
            out.append((n, name, kit, "available", came[0] - before[-1][0]))
    for n, ts in shots.items():
        name, kit, _ = steps.get(n, ("?", -1, []))
        out.append((n, name, kit, "shots", len(ts)))
    for n, g in gaps.items():  # the time between shots of one weapon, more ammo in it (its median in the step)
        g = sorted(g)
        add(n, "shot_interval", g[len(g) // 2])
    return sorted(out, key=lambda r: (r[0], r[3]))


def report(rows, held, steps):
    lines = []
    for n, name, kit, metric, value in rows:
        i = sum(1 for k, st in steps.items() if k < n and st[0] == name)  # the name's place in the course
        h = held.get(name, [])
        weapon = h[i] if i < len(h) else ""
        v = f"{value:d}" if isinstance(value, int) else f"{value:.3f}"
        if metric == "reload" and ">" in weapon:
            weapon += "  (the weapon changed: not a reload)"
        if metric == "draw_fire" and any(g in weapon.split(">")[-1] for g in ("HG", "Expack")):
            weapon += "  (thrown: the count's 1 to 0, ready in hand, not a throw)"
        lines.append(f"{n:4d}  kit {kit:2d}  {name:18s} {metric:13s} {v:>8s}  {weapon}")
    return "\n".join(lines)


def self_test():
    course = "kit 0\nat base_us\nstep fire hold=fire seconds=2\nstep rl press=reload/10 seconds=4\n" \
             "step to_b press=next_weapon/10 hold=fire seconds=2\nstep to_c press=quick_switch/10 seconds=2\nstep sec_wait press=next_weapon/0.3 seconds=9\n"
    steps = course_steps(course)
    assert steps[1][0] == "at base_us" and steps[4][0] == "to_b" and steps[4][1] == 0, steps
    d = "2026-12-05 10:00:"
    log = "\n".join([
        f"{d}00.000 I core t1 BF pilot step: 1 begins",
        f"{d}00.100 I core t1 BF pilot magazine: step 1 count 3 (state DEF1, new)",
        f"{d}01.000 I core t1 BF pilot step: 2 begins",
        f"{d}01.000 I core t1 BF pilot magazine: step 2 count 2 (state DEF1)",
        f"{d}01.100 I core t1 BF pilot magazine: step 2 count 1 (state DEF1)",
        f"{d}01.200 I core t1 BF pilot magazine: step 2 count 0 (state DEF1)",
        f"{d}03.000 I core t1 BF pilot step: 3 begins",
        f"{d}04.200 I core t1 BF pilot magazine: step 3 count 3 (state DEF1)",  # refill after empty: 3.0 s
        f"{d}05.000 I core t1 BF pilot step: 4 begins",
        f"{d}05.050 I core t1 BF pilot magazine: step 4 count 2 (state DEF1)",  # the old weapon's shot: not the draw
        f"{d}05.100 I core t1 BF pilot magazine: step 4 count 7 (state DEF1)",  # the new weapon in hand
        f"{d}05.600 I core t1 BF pilot magazine: step 4 count 6 (state DEF1)",  # its first shot
        f"{d}06.000 I core t1 BF pilot step: 5 begins",
        f"{d}06.100 I core t1 BF pilot magazine: step 5 count 1 (state DEF1)",  # a tool: no shot within the window
        f"{d}20.000 I core t1 BF pilot magazine: step 5 count 0 (state DEF1)",
        f"{d}21.000 I core t1 BF pilot step: 6 begins",
        f"{d}25.500 I core t1 BF pilot magazine: step 6 count 1 (state DEF1)",  # back 5.5 s after the last change
    ])
    begins, mags = parse_log(log)
    got = {(r[0], r[3]): r[4] for r in analyse(steps, begins, mags)}
    near = lambda k, v: abs(got[k] - v) < 1e-4
    assert got[(2, "shots")] == 3 and near((2, "shot_interval"), 0.1), got
    assert near((2, "reload_empty"), 3.0) and (3, "reload") not in got, got
    assert (6, "reload_empty") not in got, got  # 0 to another weapon's count: a swap, not a refill
    assert near((4, "switch"), 0.1) and near((4, "draw_fire"), 0.6), got
    assert (5, "switch") in got and (5, "draw_fire") not in got, got
    assert near((6, "available"), 5.5), got
    held = held_by_step('{"step":"to_b","note":"12 samples, held A>B"}')
    assert held == {"to_b": ["A>B"]}, held
    print("self-test ok")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("run", nargs="?", help="a pilot_rounds.py --out folder (user/bf1943.log, results.jsonl)")
    ap.add_argument("--course", default="tools/pilot_courses/weapons.course")
    ap.add_argument("--self-test", action="store_true")
    a = ap.parse_args()
    if a.self_test:
        return self_test()
    if not a.run:
        ap.error("a run folder, or --self-test")
    run = Path(a.run)
    begins, mags = parse_log((run / "user" / "bf1943.log").read_text(errors="replace"))
    if not begins:
        print("note: no 'BF pilot step' lines (a build before them): switch, draw_fire and reload not timed")
    results = run / "results.jsonl"
    held = held_by_step(results.read_text()) if results.exists() else {}
    steps = course_steps(Path(a.course).read_text())
    print(report(analyse(steps, begins, mags), held, steps))


if __name__ == "__main__":
    sys.exit(main())
