#!/usr/bin/env python3
"""The regression suite (developer builds): bot sims, pilot rounds and a benchmark, each checked, one PASS/FAIL table.

  python3 tools/regress.py --build <dev build> --game <game folder> --settings <muted bf1943-settings.txt>
      [--profile quick|full] [--only walk,sim] [--out runs/regress] [--baseline runs/regress-old/results.json]

What runs (sims first, several at once; then the pilot rounds and the benchmark one at a time, nothing else running):
  sim-*     sim_rounds.py at --speed max: every round ends, no crash or hang, the server keeps its tick rate
  speed-*   one seed at 2x and 4x, compared by trace_diff.py (reported, not checked: see docs/BOT-TRACE.md)
            The sims' rate probes (BF_DEV_RATE_PROBE: a soldier's time to full speed, a jump, a boat's acceleration and
            turn) against the 30 Hz sim: rates.txt (tools/rate_compare.py; reported, not checked: one 3 min seed is
            noisy, compare several seeds before calling a finding)
  walk-*    pilot_rounds.py --walk at a tick rate x client frame rate: 4.00 m/s whatever the combination, no rubber
            banding, the client's ticks a second at the tick rate (the carrier's spawn is near the deck's edge: after
            the first seconds the soldier falls into the sea and the rest is swimming, 4 Dec 2026; still one speed at
            every rate, but not a walk on the deck)
  turn-*    the same with the right stick: every combination turns at the same rate as the first
  jump-*    the soldier standing on the carrier's deck, A every 1.5 s: the view's rise each 5 s (1.26 m at 30; 1.31 at
            60, 1.35 at 100 on 4 Dec 2026); more than 10% from the first jump case fails
  rot-*     a pilot through a rotation: every round played, no crash, no rubber banding
  lan-host  a LAN match hosted while signed in to the main servers: the game signs in to its backend without starting
            again (online_services.cpp), joins, walks at 4.00 m/s
  course-*  the pilot's quick course (tools/pilot_courses/quick.course) on Wake Island, Guadalcanal and Iwo Jima, each
            result against tools/pilot_reference.json (pilot_reference.py check; without a reference: reported only)
  lan-leave the same match left (BF_TEST_LEAVE): back on the main servers, signed in again without starting again
  bench     tools/bench/bench.py (Wake, 16 bots, the free camera's orbit): fps and 1% low; with --baseline, more than
            --bench-drop % below the baseline's fails
Each case's output is in <out>/<case>.txt; results.json holds every number (a later run's --baseline).
Beside each case: what else the machine was doing (machine_state.py: display asleep, busy programs, battery) and an
update pop-up in its logs. Noted only: they never stop or fail a case.
"""
import argparse
import json
import os
import platform
import re
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import machine_state

TOOLS = Path(__file__).resolve().parent
PY = sys.executable


def cases(profile):
    """(name, kind, tool options, extra environment). Kinds: sim, speed, walk, turn, rot, bench."""
    sims = [(30, "wake"), (60, "wake"), (100, "wake")] + ([(75, "iwo"), (120, "guadalcanal")] if profile == "full" else [])
    walks = [(30, "30"), (100, "30"), (60, "unlimited")] + ([(60, "60"), (75, "90"), (120, "unlimited")] if profile == "full" else [])
    turns = [(30, "30"), (100, "unlimited")] + ([(60, "30"), (120, "60")] if profile == "full" else [])
    out = [(f"sim-{r}-{m}", "sim", ["--rate", str(r), "--maps", m, "--minutes", "3", "--speed", "max", "--seed", "1"],
            {"BF_DEV_RATE_PROBE": "1"}) for r, m in sims]
    out += [(f"speed-{s}x", "speed", ["--rate", "60", "--maps", "wake", "--minutes", "2", "--speed", s, "--seed", "3"],
             {"BF_DEV_SETTINGS": "Game.XenonJobThread2Enable=00"}) for s in ("2", "4")]
    out += [(f"walk-{r}-{f}", "walk", ["--rate", str(r), "--fps", f, "--walk", "20", "--maps", "wake", "--minutes", "1",
                                       "--bots", "8"], {}) for r, f in walks]
    # Uneven frames (24 to 42 ms) at 100 Hz: the input path's worst case on any machine.
    out.append(("walk-100-uneven", "walk", ["--rate", "100", "--fps", "unlimited", "--walk", "20", "--maps", "wake",
                                            "--minutes", "1", "--bots", "4"], {"BF_DEV_SLOW_FRAMES": "24,42"}))
    out += [(f"turn-{r}-{f}", "turn", ["--rate", str(r), "--fps", f, "--walk", "20", "--walk-stick", "rx", "--maps", "wake",
                                       "--minutes", "1", "--bots", "4"], {}) for r, f in turns]
    jumps = [(30, "30"), (100, "unlimited")] + ([(60, "60")] if profile == "full" else [])
    out += [(f"jump-{r}-{f}", "jump", ["--rate", str(r), "--fps", f, "--walk", "20", "--walk-press", "a/1.5", "--maps",
                                       "wake", "--minutes", "1", "--bots", "2"], {"BF_WALK_AMOUNT": "0"}) for r, f in jumps]
    rots = [(30, "wake,iwo")] + ([(60, "wake,guadalcanal,iwo")] if profile == "full" else [])
    out += [(f"rot-{r}", "rot", ["--rate", str(r), "--maps", m, "--minutes", "2", "--bots", "16"], {}) for r, m in rots]
    # Backend switches without a restart, hosted after 10 s signed in to the main servers (the switch's cut then).
    lan = ["--lan", "--rate", "30", "--fps", "30", "--walk", "20", "--maps", "wake", "--minutes", "3", "--bots", "4"]
    out.append(("lan-host", "lan", lan, {"BF_TEST_HOST_DELAY": "10"}))
    out.append(("lan-leave", "lan", lan + ["--after-leave", "25"], {"BF_TEST_HOST_DELAY": "10", "BF_TEST_LEAVE": "20"}))
    # The pilot's quick course on each infantry map (tools/pilot_courses), checked against tools/pilot_reference.json.
    course = str(TOOLS / "pilot_courses" / "quick.course")
    out += [(f"course-{m}", "course", ["--course", course, "--maps", m, "--rate", "30", "--fps", "30", "--minutes", "30"],
             {}) for m in ("wake", "guadalcanal", "iwo")]
    out.append(("bench", "bench", [], {}))
    return out


def num(pattern, text, default=None):
    m = re.search(pattern, text)
    return float(m.group(1)) if m else default


def median(xs):
    xs = sorted(xs)
    return xs[len(xs) // 2] if xs else None


def run_case(a, name, kind, opts, env, port):
    out = Path(a.out).resolve()
    txt = out / f"{name}.txt"
    common = ["--build", a.build, "--game", a.game]
    if kind in ("sim", "speed"):
        # The rate sims' snaps 0.5 s apart: rate_compare.py's walking and driving speeds are measured between them.
        cmd = [PY, str(TOOLS / "sim_rounds.py")] + common + opts + ["--port", str(port), "--trace", "0.5" if kind == "sim" else "5",
                                                                     "--out", str(out / name)]
    elif kind == "bench":
        cmd = [PY, str(TOOLS / "bench" / "bench.py"), "run", "--build", a.build, "--game", a.game, "--settings", a.settings,
               "--map", "wake", "--bots", "16", "--freecam", "60,orbit,30", "--preset", a.bench_preset,
               "--label", "regress", "--out", str(out / name)]
    else:
        # The match goes through the main servers (their version gate: a release upstream newer than this build
        # stops the pilot cases); --lan hosts it on its own backend instead.
        cmd = [PY, str(TOOLS / "pilot_rounds.py")] + common + ["--settings", a.settings, "--version", a.version] + (
            ["--lan"] if a.lan else []) + opts + [
            "--out", str(out / name)]
    started, before = time.time(), machine_state.state()
    with open(txt, "w") as f:
        code = subprocess.call(cmd, stdout=f, stderr=subprocess.STDOUT, env=dict(os.environ, **env))
    r = {"name": name, "kind": kind, "exit": code, "seconds": round(time.time() - started)}
    after = machine_state.state()
    r["machine"] = {"before": before, "after": after}
    notes = machine_state.notes(machine_state.merge(before, after))
    logs = "".join(f.read_text(errors="replace") for f in (out / name).rglob("bf1943*.log")) if (out / name).exists() else ""
    if re.search(r"refused by the version gate|BF update: v\S+ found", logs):
        notes.append("update pop-up")
    r["notes"] = notes
    text = txt.read_text(errors="replace")
    rate = float(opts[opts.index("--rate") + 1]) if "--rate" in opts else 0
    fails = []
    if kind in ("sim", "speed"):
        # sim_rounds.py's summary line needs a 30 s ticks report, which a short run at max speed never reaches.
        ends = re.findall(r"round (\d+) of (\d+) over after (\d+) s", text)
        want = len(opts[opts.index("--maps") + 1].split(","))
        r["rounds"] = f"{len(ends)}/{want}"
        game_s = want * float(opts[opts.index("--minutes") + 1]) * 60
        r["speed_x"] = round(game_s / max(1, int(ends[-1][2])), 1) if ends else None  # loading counts: a floor
        r["ticks_a_second"] = num(r"ticks a second: median ([\d.]+)", text)
        r["tick_work_ms"] = num(r"tick work median ([\d.]+) ms", text)
        if len(ends) != want:
            fails.append(f"rounds {r['rounds']}")
        crashes = list((out / name / "user" / "crashes").glob("*")) if (out / name / "user" / "crashes").exists() else []
        if crashes or re.search(r"BF server hang|SIGSEGV|SIGBUS", text):
            fails.append("crash or hang")
        if kind == "sim" and (r["speed_x"] or 0) < 1:  # flat out: never slower than real time
            fails.append(f"{r['speed_x']}x real time")
    elif kind == "bench":
        runs = sorted((out / name).glob("bench-*"))
        s = (runs[-1] / "summary.txt").read_text() if runs and (runs[-1] / "summary.txt").exists() else ""
        r["fps"], r["low1_fps"] = num(r"(?m)^fps:\s*([\d.]+)", s), num(r"(?m)^low1_fps:\s*([\d.]+)", s)
        if r["fps"] is None:
            fails.append("no summary")
        elif a.base.get("bench", {}).get("fps"):
            b = a.base["bench"]["fps"]
            r["vs_baseline"] = f"{(r['fps'] / b - 1) * 100:+.1f}%"
            if r["fps"] < b * (1 - a.bench_drop / 100):
                fails.append(f"fps {r['fps']} vs baseline {b}")
    else:
        # A hang report the game came back from (a slow first load compiling shaders) is a warning; a crash fails.
        dumps = [f for d in (out / name).rglob("crashes") for f in d.glob("*")]
        r["crashes"] = sum(1 for f in dumps if not f.name.startswith("hang-"))
        r["hangs"] = sum(1 for f in dumps if f.name.startswith("hang-")) or None
        r["rubber_band_jumps"] = sum(int(x) for x in re.findall(r"rubber banding: (\d+) jump", text))
        r["client_ticks"] = median([float(x) for x in re.findall(r"[\d.]+", (re.search(
            r"client ticks a second by stretch[^:]*: (.*)", text) or [None, ""])[1])][1:])  # the first stretch: loading
        r["fps"] = median([float(x) for x in re.findall(r"[\d.]+", (re.search(
            r"client frames a second by stretch: (.*)", text) or [None, ""])[1])][1:])
        if r["crashes"]:
            fails.append(f"{r['crashes']} crash(es)")
        if r["rubber_band_jumps"]:
            fails.append(f"{r['rubber_band_jumps']} rubber band jump(s)")
        if r["client_ticks"] is None or abs(r["client_ticks"] - rate) > rate * 0.03:
            fails.append(f"client {r['client_ticks']} ticks/s at {rate:.0f} Hz")
        if kind == "course":
            # The course's results against the reference (pilot_reference.py check): without one, reported only.
            res = out / name / "results.jsonl"
            ref = TOOLS / "pilot_reference.json"
            if not res.exists():
                fails.append("no course results")
            else:
                chk = subprocess.run([PY, str(TOOLS / "pilot_reference.py"), "check", str(res), "--reference", str(ref)],
                                     capture_output=True, text=True)
                (out / f"{name}-check.txt").write_text(chk.stdout)
                r["course_checks"] = (chk.stdout.strip().splitlines() or ["?"])[-1]
                if ref.exists() and chk.returncode:
                    fails.append(f"{chk.returncode} result(s) off the reference ({name}-check.txt)")
        if kind == "lan":
            # The switch to the match's backend (and, leaving it, back to the main servers): each signed in again
            # without the game starting again.
            r["signed_in_again"] = len(re.findall(r"BF online: signed in again after the switch \(([\d.]+) s", logs))
            want = 2 if name == "lan-leave" else 1
            if r["signed_in_again"] < want:
                fails.append(f"signed in again after {r['signed_in_again']} of {want} switch(es)")
            if "started itself again" in text:
                fails.append("the game started again (the restart fallback)")
        if kind == "walk" or name == "lan-host":
            r["walk_mps"] = num(r"speed median ([\d.]+) m/s", text)
            if r["walk_mps"] is None or abs(r["walk_mps"] - 4.0) > 0.1:
                fails.append(f"walk {r['walk_mps']} m/s")
        elif kind == "jump":
            r["jump_m"] = num(r"height span: median ([\d.]+) m", text)  # checked against the first jump case after
        elif kind == "turn":
            r["turn_rad_s"] = num(r"turn: median ([\d.]+) rad/s", text)  # checked against the first turn case after
        elif kind == "rot":
            m = re.search(r"(\d+) of (\d+) round\(s\) played", text)
            r["rounds"] = f"{m.group(1)}/{m.group(2)}" if m else "0/?"
            if not m or m.group(1) != m.group(2):
                fails.append(f"rounds {r['rounds']}")
    if code and not fails:
        fails.append(f"exit code {code}")
    r["fails"] = fails
    warn = f" (warning: {r['hangs']} hang report(s))" if r.get("hangs") else ""
    warn += f" (noted: {'; '.join(notes)})" if notes else ""
    print(f"  {name}: {'PASS' if not fails else 'FAIL ' + '; '.join(fails)}{warn} ({r['seconds']} s)", flush=True)
    return r


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--build", required=True, help="the developer build's folder")
    ap.add_argument("--game", required=True, help="the game files folder")
    ap.add_argument("--settings", required=True, help="a muted bf1943-settings.txt")
    ap.add_argument("--profile", choices=("quick", "full"), default="quick", help="quick ~35 min, full ~80 min")
    ap.add_argument("--only", default="", help="kinds or case names to run, comma separated (e.g. walk,turn,sim-30-wake)")
    ap.add_argument("--out", default="runs/regress")
    ap.add_argument("--version", default="0.4.8.8", help="the settings' last_version (no what's-new screen)")
    ap.add_argument("--baseline", help="an earlier run's results.json: the benchmark compared against it")
    ap.add_argument("--bench-drop", type=float, default=7, help="%% below the baseline's fps that fails (default 7)")
    ap.add_argument("--bench-preset", default="Medium")
    ap.add_argument("--lan", action="store_true", help="pilot matches on their own backend, not the main servers")
    ap.add_argument("--parallel", type=int, default=3, help="sims at once (default 3)")
    a = ap.parse_args()
    a.build, a.game, a.settings = (str(Path(x).resolve()) for x in (a.build, a.game, a.settings))  # bench.py runs elsewhere
    a.base = {r["name"]: r for r in json.load(open(a.baseline))["results"]} if a.baseline else {}
    out = Path(a.out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    only = set(filter(None, a.only.split(",")))
    todo = [c for c in cases(a.profile) if not only or c[0] in only or c[1] in only]
    print(f"regress: {len(todo)} case(s), {a.profile}, {platform.node()} ({platform.system()}); output in {out}", flush=True)
    sims = [c for c in todo if c[1] in ("sim", "speed")]
    with ThreadPoolExecutor(a.parallel) as pool:
        results = list(pool.map(lambda ic: run_case(a, *ic[1], 18500 + ic[0] * 4), enumerate(sims)))
    results += [run_case(a, *c, 0) for c in todo if c[1] not in ("sim", "speed")]

    # Across cases: the same turn rate at every tick and frame rate; the seeded match at 2x and 4x.
    turns = [r for r in results if r["kind"] == "turn"]
    ref = next((r.get("turn_rad_s") for r in turns if r.get("turn_rad_s")), None)
    for r in turns:
        if r.get("turn_rad_s") is None or not ref or abs(r["turn_rad_s"] / ref - 1) > 0.05:
            r["fails"].append(f"turn {r.get('turn_rad_s')} rad/s vs {ref}")
    rate_sims = [r for r in results if r["kind"] == "sim" and (out / r["name"] / "server.log").exists()]
    if len(rate_sims) > 1:
        runs = [f"{out / r['name']}:{r['name'].split('-')[1]}" for r in rate_sims]
        d = subprocess.run([PY, str(TOOLS / "rate_compare.py")] + runs, capture_output=True, text=True).stdout
        (out / "rates.txt").write_text(d)
        print(f"rate probes against 30 Hz: {out / 'rates.txt'}", flush=True)
    jumps = [r for r in results if r["kind"] == "jump"]
    ref_jump = next((r.get("jump_m") for r in jumps if r.get("jump_m")), None)
    for r in jumps:
        if r.get("jump_m") is None or not ref_jump or abs(r["jump_m"] / ref_jump - 1) > 0.10:
            r["fails"].append(f"jump {r.get('jump_m')} m vs {ref_jump}")
    if {"speed-2x", "speed-4x"} <= {r["name"] for r in results}:
        d = subprocess.run([PY, str(TOOLS / "trace_diff.py"), str(out / "speed-2x/user/bot_trace.jsonl"),
                            str(out / "speed-4x/user/bot_trace.jsonl")], capture_output=True, text=True).stdout
        (out / "speed-diff.txt").write_text(d)
        next(r for r in results if r["name"] == "speed-4x")["trace_vs_2x"] = (d.strip().splitlines() or ["?"])[-1][:80]

    print(f"\n{'case':18} {'result':6}  numbers")
    keys = ("rounds", "speed_x", "walk_mps", "turn_rad_s", "jump_m", "client_ticks", "fps", "low1_fps", "vs_baseline", "ticks_a_second",
            "tick_work_ms", "rubber_band_jumps", "hangs", "signed_in_again", "course_checks", "trace_vs_2x")
    for r in results:
        nums = ", ".join(f"{k} {r[k]}" for k in keys if r.get(k) is not None)
        print(f"{r['name']:18} {'PASS' if not r['fails'] else 'FAIL':6}  {nums}" + (
            f"\n{'':26}{'; '.join(r['fails'])}" if r["fails"] else "") + (
            f"\n{'':26}noted: {'; '.join(r['notes'])}" if r.get("notes") else ""))
    failed = sum(1 for r in results if r["fails"])
    print(f"\n{len(results) - failed} passed, {failed} failed")
    (out / "results.json").write_text(json.dumps({"machine": platform.node(), "system": platform.system(),
                                                  "profile": a.profile, "time": time.strftime("%Y-%m-%d %H:%M"),
                                                  "results": results}, indent=1))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
