#!/usr/bin/env python3
"""What else the machine is doing around a test run: noted beside the results, never a reason to stop or fail one.

  python3 tools/machine_state.py        prints the state now (JSON)

state() -> {"display_asleep": bool|None, "busy": ["OBS 199%", ...], "battery": "8% discharging"|None}
notes(state) -> short warnings for a results table ("display asleep", "busy: OBS 199%", "battery 8% discharging").
A slow benchmark on 4 Dec 2026 was the Mac Studio's display asleep and OBS at 200% of a core; the Deck ran out of
battery mid-suite.
"""
import json
import os
import platform
import re
import subprocess
from pathlib import Path

BUSY_PERCENT = 50  # of one core
OURS = ("bf1943", "python", "Python", "(Python)")  # the run itself


def _run(cmd, timeout=15):
    try:
        return subprocess.run(cmd, capture_output=True, text=True, timeout=timeout).stdout
    except (OSError, subprocess.TimeoutExpired):
        return ""


def _display_asleep():
    if platform.system() == "Darwin":
        m = re.search(r"Display Asleep: (Yes|No)", _run(["system_profiler", "SPDisplaysDataType"]))
        return m.group(1) == "Yes" if m else None
    return None  # ponytail: macOS only; Linux (DPMS) and Windows when a run there is spoiled by it


def _busy():
    if os.name == "nt":
        text = _run(["powershell", "-NoProfile", "-Command",
                     "(Get-Counter '\\Process(*)\\% Processor Time' -ErrorAction SilentlyContinue).CounterSamples |"
                     " ForEach-Object { '{0} {1:N0}' -f $_.InstanceName, $_.CookedValue }"])
        rows = [(float(v.replace(",", "")), n) for n, v in (line.rsplit(" ", 1) for line in text.splitlines() if " " in line)
                if n not in ("_total", "idle")]
    else:
        rows = []
        for line in _run(["ps", "-Ao", "pcpu=,comm="]).splitlines():
            parts = line.strip().split(None, 1)
            if len(parts) == 2:
                rows.append((float(parts[0]), Path(parts[1]).name))
    return [f"{n} {p:.0f}%" for p, n in sorted(rows, reverse=True)
            if p >= BUSY_PERCENT and not n.startswith(OURS)][:5]


def _battery():
    system = platform.system()
    if system == "Darwin":
        m = re.search(r"(\d+)%; (\w+)", _run(["pmset", "-g", "batt"]))
        return f"{m.group(1)}% {m.group(2)}" if m else None
    if system == "Linux":
        for b in sorted(Path("/sys/class/power_supply").glob("BAT*")):
            try:
                return f"{(b / 'capacity').read_text().strip()}% {(b / 'status').read_text().strip().lower()}"
            except OSError:
                pass
        return None
    m = re.search(r"(\d+)", _run(["powershell", "-NoProfile", "-Command",
                                  "(Get-CimInstance Win32_Battery).EstimatedChargeRemaining"]))
    return f"{m.group(1)}%" if m else None


def state():
    return {"display_asleep": _display_asleep(), "busy": _busy(), "battery": _battery()}


def merge(before, after):
    """One state for a whole run: the display asleep at either end, each busy program at its most, the battery after."""
    busy = {}
    for row in before.get("busy", []) + after.get("busy", []):
        name, pct = row.rsplit(" ", 1)
        busy[name] = max(busy.get(name, 0), int(pct.rstrip("%")))
    return {"display_asleep": bool(before.get("display_asleep") or after.get("display_asleep")),
            "busy": [f"{n} {p}%" for n, p in sorted(busy.items(), key=lambda x: -x[1])],
            "battery": after.get("battery") or before.get("battery")}


def notes(s):
    out = []
    if s.get("display_asleep"):
        out.append("display asleep")
    if s.get("busy"):
        out.append("busy: " + ", ".join(s["busy"]))
    b = s.get("battery")
    if b and ("discharging" in b or int(b.split("%")[0]) < 20):
        out.append(f"battery {b}")
    return out


if __name__ == "__main__":
    s = state()
    print(json.dumps(s, indent=1))
    print("notes:", "; ".join(notes(s)) or "none")
