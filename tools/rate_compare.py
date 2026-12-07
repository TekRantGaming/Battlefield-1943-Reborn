#!/usr/bin/env python3
"""Compare bot sim runs at different tick rates against the 30 Hz run (tick-rate independence, 2 Dec 2026).

  python3 tools/rate_compare.py runs/sim/rate-30:30 runs/sim/rate-60:60 runs/sim/rate-90 ...
  python3 tools/rate_compare.py --self-test

Each run is a tools/sim_rounds.py --trace folder (user/bot_trace.jsonl); its rate is the `:N` given, or the
server.log's --bf_tick_rate=N, or 30. One row per run: game seconds, foot and vehicle speed (median/p90, m/s across the
ground between 0.5 s snaps), fire events per bot-minute, kills, flag changes, and the dev rate probes' medians
(BF rate probe: lines in server.log). Last, every metric further from the 30 Hz row than --spread (a share) is named.
Standard library only.

Seed-to-seed spread (2 Dec 2026, Wake, 4 min, seeds 1..3 at 30): foot median within 1%, vehicle p90 within 1%, the
foot probes (to_full_speed, jump_height) within 5%; fire per bot-minute, kills and flags vary 50% and more between
seeds of one rate (fire 1.5 to 5.3 at 120 against 1.6 to 2.2 at 30): those are printed, never flagged. Compare several
seeds a rate (medians) before calling anything a finding.
"""
import argparse
import json
import re
import statistics
import sys
from collections import defaultdict
from pathlib import Path


def pct(xs, p):
    if not xs:
        return 0.0
    xs = sorted(xs)
    return xs[min(len(xs) - 1, int(p * len(xs)))]


def summarize(lines):
    """lines: the trace's events (dicts). Returns the run's metrics."""
    last = {}
    foot, veh = [], []
    fires = kills = flags = snaps = 0
    t_end = 0.0
    for e in lines:
        t_end = max(t_end, e.get("t", 0.0))
        kind, who = e.get("e"), e.get("who")
        if kind == "snap":
            snaps += 1
            p = last.get(who)
            if p and 0.2 < e["t"] - p["t"] < 0.8:
                dt = e["t"] - p["t"]
                v = ((e["x"] - p["x"]) ** 2 + (e["z"] - p["z"]) ** 2) ** 0.5 / dt
                if e.get("vehicle") and p.get("vehicle"):
                    if 1.0 < v < 150:
                        veh.append(v)
                elif not e.get("vehicle") and not p.get("vehicle") and 0.5 < v < 15:
                    foot.append(v)
            last[who] = e
        elif kind in ("spawn", "death"):
            last.pop(who, None)
        elif kind == "fire":
            fires += 1
        elif kind == "kill":
            kills += 1
        elif kind == "flag":
            flags += 1
    bot_min = snaps * 0.5 / 60 or 1
    return {"game_s": round(t_end), "foot_p50": statistics.median(foot) if foot else 0, "foot_p90": pct(foot, .9),
            "veh_p50": statistics.median(veh) if veh else 0, "veh_p90": pct(veh, .9),
            "fire_per_bot_min": fires / bot_min, "kills": kills, "flags": flags}


PROBE = re.compile(r"BF rate probe: (\S+)(?: (\S+))? (-?[0-9.]+)\s*$")


def probes(log_text):
    """The dev probes (tick_rate.cpp, BF_DEV_RATE_PROBE=1): median per probe name (and weapon/flag/vehicle)."""
    got = defaultdict(list)
    for line in log_text.splitlines():
        m = PROBE.search(line)
        if m:
            got[m.group(1) + (":" + m.group(2) if m.group(2) else "")].append(float(m.group(3)))
    return {k: statistics.median(v) for k, v in got.items()}


def load(arg):
    path, _, rate = arg.partition(":")
    d = Path(path)
    log = (d / "server.log").read_text(errors="replace") if (d / "server.log").exists() else ""
    if not rate:
        m = re.search(r"BF tick rate: (\d+) ticks a second", log)
        rate = m.group(1) if m else "30"
    trace = d / "user" / "bot_trace.jsonl"
    events = []
    for line in trace.read_text(errors="replace").splitlines():
        try:
            events.append(json.loads(line))
        except json.JSONDecodeError:
            pass
    row = summarize(events)
    row.update(probes(log))
    return int(rate), row


NOISY = {"game_s", "fire_per_bot_min", "kills", "flags", "foot_p90", "veh_p50", "to_stop"}


def report(rows, spread):
    keys = list(dict.fromkeys(k for _, r in rows for k in r))
    print("rate " + " ".join(f"{k:>16}" for k in keys))
    for rate, r in rows:
        print(f"{rate:>4} " + " ".join(f"{r.get(k, float('nan')):>16.2f}" for k in keys))
    ref = next((r for rate, r in rows if rate == 30), None)
    if not ref:
        print("no 30 Hz run to compare with")
        return []
    off = []
    for rate, r in rows:
        for k in keys:
            a, b = ref.get(k), r.get(k)
            if rate != 30 and a and b is not None and k not in NOISY and abs(b - a) / abs(a) > spread:
                off.append(f"{rate}:{k} {b:.2f} vs {a:.2f}")
    print("beyond spread: " + ("; ".join(off) if off else "none"))
    return off


def self_test():
    def run(rate):
        ev = []
        for t2 in range(0, 240):  # a bot walking 4 m per game second, snaps every 0.5 s, one fire a second
            t = t2 / 2
            ev.append({"t": t, "k": int(t * rate), "e": "snap", "who": "a", "x": 4.0 * t, "y": 0, "z": 0, "vehicle": 0})
            if t2 % 2 == 0:
                ev.append({"t": t, "e": "fire", "who": "a"})
        return summarize(ev)
    a, b = run(30), run(60)
    assert abs(a["foot_p50"] - 4.0) < 1e-6 and abs(b["foot_p50"] - 4.0) < 1e-6, (a, b)
    assert abs(a["fire_per_bot_min"] - b["fire_per_bot_min"]) < 1e-6
    assert probes("x BF rate probe: jump_height 0.40\nx BF rate probe: shots_per_s m1 8.5\n") == \
        {"jump_height": 0.40, "shots_per_s:m1": 8.5}
    assert report([(30, a), (60, b)], 0.05) == []
    print("self-test ok")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("runs", nargs="*", help="run folder[:rate]")
    ap.add_argument("--spread", type=float, default=0.05, help="share off the 30 Hz row that is flagged")
    ap.add_argument("--self-test", action="store_true")
    a = ap.parse_args()
    if a.self_test:
        return self_test()
    report(sorted((load(r) for r in a.runs), key=lambda x: x[0]), a.spread)


if __name__ == "__main__":
    sys.exit(main())
