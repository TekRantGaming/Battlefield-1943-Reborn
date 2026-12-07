#!/usr/bin/env python3
"""The pilot's reference: the original game's values for each course result, and checks of runs against it.

  python3 tools/pilot_reference.py build <run dir or results.jsonl>... -o tools/pilot_reference.json
  python3 tools/pilot_reference.py check <results.jsonl> [--reference tools/pilot_reference.json]
  python3 tools/pilot_reference.py --self-test

build: the reference runs (docs/superpowers/specs/2026-12-04-bot-pilot-design.md: the original game at 30 ticks and 30
frames a second, Reborn's adjustments off: pilot_rounds.py --reference, three runs a map). Per map and step.metric: the
median of the runs and a tolerance, the runs' spread or a floor for the metric's kind, whichever is larger.
--leave-out step.metric (repeatable): left out of the reference, so only noted by check.
check: each result of a run against it, PASS or FAIL; a result the reference lacks is noted, not checked; a step
that failed or was skipped fails. Exit code: the number of failures. Standard library only.
"""
import argparse
import json
import statistics
import sys
import time
from pathlib import Path

FLOORS = {"speed": 0.05, "drift": 0.05, "rise": 0.03, "air_time": 0.05, "yaw_rate": 0.03, "pitch_rate": 0.03,
          "pitch_min": 0.03, "pitch_max": 0.03, "time_to_speed": 0.05, "time_to_stop": 0.05, "sprint_time": 0.1,
          "death": 0.2, "spread": 0.05, "done": 0.5}


def load(path):
    p = Path(path)
    if p.is_dir():
        p = p / "results.jsonl"
    out = []
    for line in p.read_text().splitlines():
        try:
            out.append(json.loads(line))
        except json.JSONDecodeError:
            pass
    return out


def key(r):
    return f"{r['step']}.{r['metric']}" if r.get("metric") else r["step"]


def build(runs, leave_out=()):
    values = {}
    for rows in runs:
        for r in rows:
            if r.get("status") in ("ok", "death") and key(r) not in leave_out:
                values.setdefault(r["map"], {}).setdefault(key(r), []).append(r["value"])
    ref = {}
    for m, metrics in values.items():
        for k, vs in metrics.items():
            floor = FLOORS.get(k.rsplit(".", 1)[-1], 0.05)
            ref.setdefault(m, {})[k] = {"value": round(statistics.median(vs), 4),
                                        "tol": round(max(max(vs) - min(vs), floor), 4), "runs": len(vs)}
    return ref


def check(rows, ref):
    """[(key, verdict, text)]; verdict PASS, FAIL or NOTE."""
    out = []
    for r in rows:
        k, m = key(r), r.get("map", "?")
        if r.get("status") == "interrupted":
            continue
        if r.get("status") not in ("ok", "death"):
            out.append((k, "FAIL", f"{r.get('status')}: {r.get('note', '')}"))
            continue
        want = ref.get(m, {}).get(k)
        if not want:
            out.append((k, "NOTE", f"{r['value']:.3f} (no reference)"))
        elif abs(r["value"] - want["value"]) > want["tol"]:
            out.append((k, "FAIL", f"{r['value']:.3f} vs {want['value']:.3f} +- {want['tol']:.3f}"))
        else:
            out.append((k, "PASS", f"{r['value']:.3f} vs {want['value']:.3f} +- {want['tol']:.3f}"))
    return out


def self_test():
    run = lambda v: [{"map": "Wake_Island", "step": "walk", "metric": "speed", "value": v, "status": "ok", "note": ""}]
    ref = build([run(4.40), run(4.50), run(4.45)])
    w = ref["Wake_Island"]["walk.speed"]
    assert w["value"] == 4.45 and abs(w["tol"] - 0.10) < 1e-9 and w["runs"] == 3, w
    tight = build([run(4.45), run(4.45), run(4.45)])["Wake_Island"]["walk.speed"]
    assert tight["tol"] == 0.05, "a floor when the runs agree exactly"
    assert check(run(4.52), ref)[0][1] == "PASS"
    assert check(run(4.60), ref)[0][1] == "FAIL"
    skipped = [{"map": "Wake_Island", "step": "walk", "metric": "", "value": 0, "status": "skipped", "note": "no spot"}]
    assert check(skipped, ref)[0][1] == "FAIL", "a skipped step fails"
    assert check(run(9.0), {})[0][1] == "NOTE", "no reference: noted"
    assert "walk.speed" not in build([run(4.4)], leave_out={"walk.speed"}).get("Wake_Island", {}), "left out"
    print("pilot_reference self-test: ok")


def main():
    if "--self-test" in sys.argv:
        return self_test()
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    b = sub.add_parser("build")
    b.add_argument("runs", nargs="+")
    b.add_argument("-o", "--out", required=True)
    b.add_argument("--leave-out", action="append", default=[], help="a step.metric the runs measure too noisily")
    c = sub.add_parser("check")
    c.add_argument("results")
    c.add_argument("--reference", default=str(Path(__file__).with_name("pilot_reference.json")))
    a = ap.parse_args()
    if a.cmd == "build":
        ref = build([load(r) for r in a.runs], set(a.leave_out))
        Path(a.out).write_text(json.dumps({"made": time.strftime("%Y-%m-%d %H:%M"), "runs": a.runs,
                                           "left_out": a.leave_out,
                                           "conditions": "30 ticks and 30 frames a second, Reborn's adjustments off "
                                                         "(tools/pilot_reference_cvars.txt)", "maps": ref}, indent=1))
        for m, metrics in ref.items():
            for k, v in metrics.items():
                print(f"{m:12} {k:32} {v['value']:9.3f} +- {v['tol']:.3f} ({v['runs']} runs)")
        return 0
    ref = json.loads(Path(a.reference).read_text())["maps"] if Path(a.reference).exists() else {}
    results = check(load(a.results), ref)
    for k, verdict, text in results:
        print(f"  {verdict:4} {k:32} {text}")
    fails = sum(1 for _, v, _ in results if v == "FAIL")
    print(f"{len(results) - fails} passed or noted, {fails} failed" + ("" if ref else " (no reference yet: nothing checked)"))
    return fails


if __name__ == "__main__":
    sys.exit(main())
