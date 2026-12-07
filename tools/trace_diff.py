#!/usr/bin/env python3
"""Two bots' traces (BF_BOT_TRACE) of seeded runs (tools/sim_rounds.py --seed): the same match?

  python3 tools/trace_diff.py runs/simA/user/bot_trace.jsonl runs/simB/user/bot_trace.jsonl

Lines are compared in order without their wall-clock "t"; the server's tick "k" is counted from the level's start. Prints the first
difference, then each run's kills, captures and deaths, and how many lines match.
"""
import json
import sys
from collections import Counter


def load(path):
    # "k" counted from each level's first line: a level loads in real time, so at 4x it takes more ticks to be ready.
    out, base = [], 0
    for line in open(path, errors="replace"):
        try:
            d = json.loads(line)
        except ValueError:
            continue
        d.pop("t", None)
        if d.get("e") == "level":
            base = d.get("k", 0)
        if "k" in d:
            d["k"] -= base
        out.append(d)
    return out


def main(a, b):
    ra, rb = load(a), load(b)
    first = next((i for i, (x, y) in enumerate(zip(ra, rb)) if x != y), None)
    if first is None and len(ra) == len(rb):
        print(f"identical: {len(ra)} lines")
    else:
        i = first if first is not None else min(len(ra), len(rb))
        print(f"the same for {i} of {len(ra)} / {len(rb)} lines; first difference at tick {(ra[i] if i < len(ra) else rb[i]).get('k')}:")
        for name, r in (("A", ra), ("B", rb)):
            if i < len(r):
                d = r[i]
                keys = [k for k in d if i >= len(ra) or i >= len(rb) or d.get(k) != (rb if name == "A" else ra)[i].get(k)]
                print(f"  {name}: {json.dumps({k: d[k] for k in ['k', 'e'] + keys if k in d})[:400]}")
    for name, r in (("A", ra), ("B", rb)):
        c = Counter(d.get("e") for d in r)
        print(f"  {name}: {c.get('kill', 0)} kills, {c.get('flag', 0)} flag changes, {c.get('fire', 0)} fire events, {c.get('snap', 0)} snapshots, "
              f"last tick {r[-1].get('k') if r else None}")
    return 0 if first is None and len(ra) == len(rb) else 1


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    sys.exit(main(sys.argv[1], sys.argv[2]))
