#!/usr/bin/env python3
"""Read a bots' trace (bot_trace.jsonl: bots.cpp, BF_BOT_TRACE=<seconds>) and say how the bots played the objective.

  python3 tools/bot_trace.py <bot_trace.jsonl> [--png <folder>]

Per map: how much of the bots' time alive was spent at a flag (within --near metres), how crowded they were (team
mates within 10 m), each flag's captures, what they went for, kills and deaths, and with --png a heat map of where
they were (red: team 1, blue: team 2; white squares: the flags; yellow: kills). Standard library only.
"""
import argparse
import json
import math
import struct
import sys
import zlib
from collections import Counter, defaultdict
from pathlib import Path


def png(path, w, h, pixels):
    """pixels: rows of (r, g, b) tuples."""
    raw = b"".join(b"\0" + bytes(c for px in row for c in px) for row in pixels)
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)
    Path(path).write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) +
                           chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("trace")
    ap.add_argument("--png", help="write a heat map per map into this folder")
    ap.add_argument("--near", type=float, default=25.0, help="metres from a flag that count as at it")
    ap.add_argument("--cell", type=float, default=8.0, help="the heat map's cell in metres")
    a = ap.parse_args()

    maps = defaultdict(lambda: {"flags": [], "snaps": [], "events": Counter(), "kills": [], "goals": Counter(),
                                "caps": Counter(), "first_cap": None, "start": None,
                                "fire_d": []})
    for line in Path(a.trace).read_text(errors="replace").splitlines():
        try:
            r = json.loads(line)
        except ValueError:
            continue
        m = maps[r.get("map", "?")]
        if m["start"] is None:
            m["start"] = r["t"]
        e = r.get("e")
        if e == "level":
            m["flags"] = r["flags"]
        elif e == "snap":
            m["snaps"].append(r)
        elif e == "kill":
            m["kills"].append(r)
        elif e == "fire" and r.get("bot") and "d" in r:
            m["fire_d"].append(r["d"])
        elif e == "goal" and r.get("bot"):
            m["goals"][(r.get("flag") or "(none)") + (" defend" if r.get("defending") else "")] += 1
        elif e == "flag":
            m["caps"][r["flag"]] += 1
            if m["first_cap"] is None:
                m["first_cap"] = r["t"] - m["start"]
        if e:
            m["events"][e] += 1

    for name, m in maps.items():
        snaps = [s for s in m["snaps"] if s.get("bot")]
        flags = [f for f in m["flags"] if f.get("takeable", 1)]
        print(f"== {name}: {len(snaps)} bot snapshots, {len(flags)} flags, {len(m['kills'])} kills")
        if not snaps:
            continue
        def near_flag(s):
            return min((math.hypot(s["x"] - f["x"], s["z"] - f["z"]) for f in flags), default=1e9)
        at = sum(1 for s in snaps if near_flag(s) <= a.near)
        print(f"  at a flag (within {a.near:.0f} m): {100 * at / len(snaps):.0f}% of the bots' time alive")
        # Crowding: team mates within 10 m of each bot, at each snapshot time.
        by_time = defaultdict(list)
        for s in snaps:
            by_time[round(s["t"])].append(s)
        crowd = []
        for group in by_time.values():
            for s in group:
                crowd.append(sum(1 for o in group if o is not s and o["team"] == s["team"] and
                                 math.hypot(o["x"] - s["x"], o["z"] - s["z"]) < 10))
        print(f"  team mates within 10 m: {sum(crowd) / len(crowd):.2f} on average, "
              f"{100 * sum(1 for c in crowd if c >= 3) / len(crowd):.0f}% of the time 3 or more")
        fighting = sum(1 for s in snaps if s.get("fighting"))
        print(f"  fighting: {100 * fighting / len(snaps):.0f}% of snapshots; in a vehicle: "
              f"{100 * sum(1 for s in snaps if s.get('vehicle')) / len(snaps):.0f}%")
        per_flag = Counter()
        for s in snaps:
            if flags:
                f = min(flags, key=lambda f: math.hypot(s["x"] - f["x"], s["z"] - f["z"]))
                if math.hypot(s["x"] - f["x"], s["z"] - f["z"]) <= a.near:
                    per_flag[f["name"]] += 1
        print("  time at each flag: " + ", ".join(f"{f['name']} {per_flag[f['name']]}" for f in flags))
        print("  captures: " + (", ".join(f"{k} {v}" for k, v in m["caps"].items()) or "none") +
              (f"; the first after {m['first_cap']:.0f} s" if m["first_cap"] is not None else ""))
        print("  goals taken: " + ", ".join(f"{k} {v}" for k, v in m["goals"].most_common(8)))
        if m["fire_d"]:  # bursts and kills by range: where the fire is wasted
            edges = [0, 15, 30, 50, 80, 120, 1e9]
            kd = [math.hypot(k["x"] - k["vx"], k["z"] - k["vz"]) for k in m["kills"] if k.get("bot")]
            cells = []
            for lo, hi in zip(edges, edges[1:]):
                b = sum(lo <= d < hi for d in m["fire_d"])
                k = sum(lo <= d < hi for d in kd)
                cells.append(f"{lo:.0f}-{hi:.0f} m {b}/{k}" if hi < 1e9 else f"{lo:.0f}+ m {b}/{k}")
            print("  bursts/kills by range: " + ", ".join(cells))
        print("  actions: " + ", ".join(f"{k} {v}" for k, v in sorted(m["events"].items())))
        if a.png:
            heat_map(Path(a.png) / f"{name.replace(' ', '_')}.png", m, flags, a.cell)


def heat_map(path, m, flags, cell):
    pts = [(s["x"], s["z"]) for s in m["snaps"]] + [(f["x"], f["z"]) for f in flags]
    x0, x1 = min(p[0] for p in pts) - 30, max(p[0] for p in pts) + 30
    z0, z1 = min(p[1] for p in pts) - 30, max(p[1] for p in pts) + 30
    w, h = max(1, int((x1 - x0) / cell)), max(1, int((z1 - z0) / cell))
    counts = [[[0, 0] for _ in range(w)] for _ in range(h)]
    for s in m["snaps"]:
        cx, cz = int((s["x"] - x0) / cell), int((s["z"] - z0) / cell)
        if 0 <= cx < w and 0 <= cz < h:
            counts[h - 1 - cz][cx][0 if s["team"] == 1 else 1] += 1
    top = max(1, max(max(c) for row in counts for c in row))
    rows = [[(min(255, 40 + int(215 * math.sqrt(c[0] / top))) if c[0] else 20, 20,
              min(255, 40 + int(215 * math.sqrt(c[1] / top))) if c[1] else 20) for c in row] for row in counts]
    def mark(x, z, colour, r=1):
        cx, cz = int((x - x0) / cell), h - 1 - int((z - z0) / cell)
        for dz in range(-r, r + 1):
            for dx in range(-r, r + 1):
                if 0 <= cx + dx < w and 0 <= cz + dz < h:
                    rows[cz + dz][cx + dx] = colour
    for k in m["kills"]:
        mark(k.get("vx", k["x"]), k.get("vz", k["z"]), (230, 210, 40), 0)
    for f in flags:
        mark(f["x"], f["z"], (255, 255, 255), 1)
    path.parent.mkdir(parents=True, exist_ok=True)
    png(path, w, h, rows)
    print(f"  heat map: {path} ({w}x{h}, {cell:.0f} m a pixel)")


if __name__ == "__main__":
    sys.exit(main())
