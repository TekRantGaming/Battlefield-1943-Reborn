#!/usr/bin/env python3
"""Compare two reports of the built-in benchmark (docs/BENCHMARK.md), as the game's results page does.

Each argument is a report's folder (<user>/benchmarks/<yyyymmdd-hhmmss>) or its results.json. The first is the
baseline (A), the second the new run (B). One line per scope (the whole run, each section, scene and shot): both
average FPS, the change, the noise margin, the 1% low change and a verdict:

  faster / slower   beyond the noise margin (3% for the average, or the runs' own spread if wider)
  within_noise      inside it
  busy              another program used the processor or graphics card in that scene: not comparable
  changed           the scene's script changed between the builds: not comparable
  missing           in one report only

The rules are the game's (bf/src/benchmark_report.cpp Compare), so both give the same verdicts.

    python tools/bench/compare.py <A> <B>
    python tools/bench/compare.py <A> <B> --json             # the rows as JSON
    python tools/bench/compare.py <A> <B> --fail-slower 5    # exit 1 if a scene is 5% or more slower
"""

import argparse
import json
import sys
from pathlib import Path

NOISE_AVERAGE = 3.0  # percent (benchmark_report.h kNoiseAverage)
NOISE_LOW = 6.0  # percent, the 1% low (kNoiseLow)


def load(arg: str) -> dict:
    p = Path(arg)
    if p.is_dir():
        p = p / "results.json"
    with p.open(encoding="utf-8") as f:
        report = json.load(f)
    if report.get("kind") != "1943-reborn-benchmark":
        raise SystemExit(f"{p}: not a 1943 Reborn benchmark report")
    report["_path"] = str(p)
    return report


def summaries(report: dict) -> dict:
    return {s["id"]: s for s in report.get("summaries", [])}


def depth(scope_id: str) -> int:
    return 0 if scope_id == "total" else scope_id.count(".") + 1


def warnings(a: dict, b: dict) -> list:
    out = []
    pa, pb = a.get("pc", {}), b.get("pc", {})
    if pa.get("gpu") != pb.get("gpu") or pa.get("cpu") != pb.get("cpu"):
        out.append("The two runs were on different hardware.")
    elif pa.get("driver") != pb.get("driver"):
        out.append("The graphics driver changed between the runs.")
    da, db = a.get("display", {}), b.get("display", {})
    if any(da.get(k) != db.get(k) for k in ("output_w", "output_h", "render_w", "render_h")):
        out.append("The resolution differs between the runs.")
    if a.get("settings") != b.get("settings") or da.get("upscaler") != db.get("upscaler"):
        out.append("The graphics settings differ between the runs.")
    if da.get("cap_fps") != db.get("cap_fps") or da.get("vsync") != db.get("vsync"):
        out.append("The frame limit or vsync differs between the runs.")
    if not a.get("complete") or not b.get("complete"):
        out.append("A run was cancelled before the end.")
    return out


def compare(a: dict, b: dict) -> list:
    sa_all = summaries(a)
    rows = []
    for sid, sb in summaries(b).items():
        row = {"id": sid, "title": sb.get("title", sid), "depth": depth(sid),
               "b_fps": sb["frames"]["average_fps"], "b_low": sb["frames"]["low1_fps"]}
        sa = sa_all.get(sid)
        if not sa or not sa["frames"]["count"] or not sb["frames"]["count"]:
            row["verdict"] = "missing"
            rows.append(row)
            continue
        row["a_fps"], row["a_low"] = sa["frames"]["average_fps"], sa["frames"]["low1_fps"]
        row["change"] = (row["b_fps"] / row["a_fps"] - 1) * 100 if row["a_fps"] > 0 else 0.0
        row["low_change"] = (row["b_low"] / row["a_low"] - 1) * 100 if row["a_low"] > 0 else 0.0
        row["noise"] = max(NOISE_AVERAGE, sa.get("spread", 0) or 0, sb.get("spread", 0) or 0)
        row["low_noise"] = max(NOISE_LOW, row["noise"])
        if sa.get("version") != sb.get("version"):
            row["verdict"] = "changed"
        elif sa.get("busy") or sb.get("busy"):
            row["verdict"] = "busy"
        elif row["change"] > row["noise"]:
            row["verdict"] = "faster"
        elif row["change"] < -row["noise"]:
            row["verdict"] = "slower"
        else:
            row["verdict"] = "within_noise"
        rows.append(row)
    return rows


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("a", help="the baseline report (folder or results.json)")
    ap.add_argument("b", help="the new report")
    ap.add_argument("--json", action="store_true", help="print the rows as JSON")
    ap.add_argument("--fail-slower", type=float, metavar="PCT",
                    help="exit 1 when a comparable scope is this many percent slower or more, beyond its noise")
    args = ap.parse_args()
    a, b = load(args.a), load(args.b)
    rows, warns = compare(a, b), warnings(a, b)
    if args.json:
        print(json.dumps({"a": a["_path"], "b": b["_path"], "warnings": warns, "rows": rows}, indent=2))
    else:
        for name, r in (("A", a), ("B", b)):
            build = r.get("build", {})
            print(f"{name}: {r.get('started')}  {build.get('version')} {build.get('commit')}  ({r['_path']})")
        for w in warns:
            print(f"WARNING: {w}")
        print()
        print(f"{'Scope':46}{'A FPS':>9}{'B FPS':>9}{'Change':>9}{'Noise':>8}{'1% low':>9}  Verdict")
        for r in rows:
            name = "  " * max(0, r["depth"] - 1) + r["title"]
            if r["verdict"] == "missing":
                print(f"{name:46}{'':>9}{r['b_fps']:9.1f}{'':>9}{'':>8}{'':>9}  missing")
                continue
            print(f"{name:46}{r['a_fps']:9.1f}{r['b_fps']:9.1f}{r['change']:+8.1f}%{r['noise']:7.1f}%"
                  f"{r['low_change']:+8.1f}%  {r['verdict']}")
    if args.fail_slower is not None:
        bad = [r for r in rows if r["verdict"] == "slower" and r["change"] <= -args.fail_slower]
        if bad:
            print(f"\n{len(bad)} scope(s) {args.fail_slower:g}% or more slower: "
                  + ", ".join(r["title"] for r in bad), file=sys.stderr)
            return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
