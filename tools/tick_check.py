#!/usr/bin/env python3
"""Tick-rate check: the same scripted play at several tick rates, measured and compared with 30 a second.

The Xbox 360 game ran 30 ticks and 30 frames a second, so 30 is the truth: at 60, 75 or 100 ticks, and at a slow frame
rate, the soldier should walk and jump as at 30, and the game's clock should keep up with the real one. Each run hosts a
LAN match on Wake Island from a developer build (bf-dev), moves the US carrier's spawn points to flat ground by the
airfield (BF_DEV_MOVE_SPAWNS), deploys, and plays a match script (BF_MATCH_SCRIPT): standing jumps, then walks forward
and back. The game logs its timers every 5 s (BF_CALL_RATE=1) and the camera's place every pad read
(BF_DEV_POS_TRACE). From those:

  ticks/s     the main timer's ticks over real time (should be the rate)
  fps         frames a second
  walk m/s    the median ground speed in the middle of each walk (the game's 4.0 at 30)
  jump m      a standing jump's rise of the camera (about 0.40 at 30)
  air s       how long the camera stays above its standing height in a jump

Usage (one run each line of --runs; see --help):
  python tools/tick_check.py --build bf/out/build/bf-dev --runs-dir ../source/runs --profile ../source/runs/cspom_tmpl/user ^
      --run t30:30 --run t100:100 --run t100slow:100:slow --run t100slow_off:100:slow:bf_tick_catch_up=false
  python tools/tick_check.py --analyse ../source/runs/t30 ../source/runs/t100   (measure finished runs again)

A run is <name>:<rate>[:slow][:<cvar>=<value>...] (<rate> the match hosted, before the game starts). slow makes every frame 33 to 50 ms (BF_DEV_SLOW_FRAMES: 20 to 30
FPS). The shared test slot (<runs-dir>/game.lock, "free" when free) is taken for each run and given back; only this
run's own processes are stopped. Every run binds loopback only (BF_LOOPBACK_ONLY=1). Windows only (the game's window
is started minimised).
"""

from __future__ import annotations

import argparse
import os
import re
import shutil
import statistics
import subprocess
import sys
import time
from pathlib import Path

# Wake Island: the US carrier's spawn points (the level file's values) and the airfield's flat ground they move to.
CARRIER_SPAWNS = ("-550.925293,229.494919,24.6692505;-549.501709,229.592499,33.4558983;-549.1604,229.597183,13.7068348;"
                  "-548.393433,229.592468,31.3473587;-547.285156,229.592438,29.2388191;-548.030212,229.597382,14.986475;"
                  "-546.900024,229.59758,16.2661152")
FLAT_GROUND = "-550.925293,229.494919,24.6692505"
# From the match's first pad read: time to deploy and land, three standing jumps, then walks forward and back.
MATCH_SCRIPT = "14:a,17:a,20:a,24:lsu/4,30:lsd/4,36:lsu/4,42:lsd/4"
SETTINGS_DROP = re.compile(r"^(shaders_prepared_for|last_version|language_chosen|private_match_map|private_match_tick|"
                           r"cvar\.bf_master_volume) = ")


def be_free(lock: Path) -> bool:
    try:
        return lock.read_text(encoding="ascii").strip() == "free"
    except OSError:
        return False


def games_running() -> list[str]:
    out = subprocess.run(["tasklist", "/FI", "IMAGENAME eq bf1943.exe", "/FO", "CSV", "/NH"], capture_output=True,
                         text=True).stdout
    return [line for line in out.splitlines() if line.startswith('"bf1943.exe"')]


def take_slot(lock: Path, name: str, wait_s: float = 1200) -> bool:
    """The shared slot: free and no game for three checks in a row, then ours, checked again 12 s later."""
    end, streak = time.time() + wait_s, 0
    while time.time() < end:
        streak = streak + 1 if be_free(lock) and not games_running() else 0
        if streak >= 3:
            lock.write_text(f"{name} {time.strftime('%Y-%m-%dT%H:%M:%S')}\n", encoding="ascii")
            time.sleep(12)
            if not games_running() and name in lock.read_text(encoding="ascii"):
                return True
            streak = 0
        time.sleep(4)
    return False


def own_pids(bin_dir: Path) -> list[int]:
    """bf1943.exe processes started from this run's own folder (the game and the match server it hosts)."""
    ps = ("Get-CimInstance Win32_Process -Filter \"Name = 'bf1943.exe'\" | "
          "ForEach-Object { \"$($_.ProcessId)|$($_.ExecutablePath)\" }")
    out = subprocess.run(["powershell", "-NoProfile", "-Command", ps], capture_output=True, text=True).stdout
    pids = []
    for line in out.splitlines():
        pid, _, path = line.partition("|")
        if path and Path(path).resolve().is_relative_to(bin_dir.resolve()):
            pids.append(int(pid))
    return pids


def prepare(run: Path, build: Path, profile: Path, rate: int, version: str) -> Path:
    bin_dir, user = run / "bin", run / "user"
    bin_dir.mkdir(parents=True)
    shutil.copy2(build / "bf1943.exe", bin_dir)
    for dll in build.glob("*.dll"):
        shutil.copy2(dll, bin_dir)
    for d in ("fonts", "data", "glyphs"):
        if (build / d).is_dir():
            shutil.copytree(build / d, bin_dir / d)
    shutil.copytree(profile, user)
    settings = user / "bf1943-settings.txt"
    lines = [l for l in settings.read_text(encoding="utf-8-sig").splitlines() if not SETTINGS_DROP.match(l)]
    lines += [f"shaders_prepared_for = {version}", f"last_version = {version}", "language_chosen = 1",
              "private_match_map = 0", f"private_match_tick = {rate}", "cvar.bf_master_volume = 0.000000"]
    settings.write_text("\n".join(lines) + "\n", encoding="utf-8")
    return bin_dir


def play(run: Path, bin_dir: Path, game_root: Path, rate: int, slow: bool, cvars: list[str], seconds: float) -> None:
    env = dict(os.environ)
    env.update({
        "BF_LOOPBACK_ONLY": "1", "BF_DEV_SCRIPTED": "1", "BF_DEV_NO_OPEN": "1", "BF_HOST_LAN_AT_START": "1",
        "BF_SPAWN_PRESSES": "a,a,a", "BF_MATCH_SCRIPT": MATCH_SCRIPT, "BF_DEV_MOVE_SPAWNS": f"{CARRIER_SPAWNS}>{FLAT_GROUND}",
        "BF_DEV_POS_TRACE": str(run / "pos.txt"), "BF_CALL_RATE": "1",
        "SDL_WINDOW_ACTIVATE_WHEN_SHOWN": "0", "SDL_WINDOW_ACTIVATE_WHEN_RAISED": "0",
    })
    if slow:
        env["BF_DEV_SLOW_FRAMES"] = "33,50"
    args = [str(bin_dir / "bf1943.exe"), f"--game_data_root={game_root}", f"--user_data_root={run / 'user'}",
            f"--log_file={run / 'bf1943.log'}", "--fullscreen=false", "--window_start=background",
            "--native_x_renderer=true", "--bf_engine_d3d_path=true", "--mnk_mode=false",
            "--bf_master_volume=0", "--bf_share_pipelines=false", "--bf_pipelines_url=http://127.0.0.1:9/no-upload",
            "--bf_report_endpoint=http://127.0.0.1:9/no-report", "--bf_update_feed=http://127.0.0.1:9/no-feed"]
    # The game starts at the rate hosted unless a bf_tick_rate is given among the cvars.
    if not any(c.startswith("bf_tick_rate=") for c in cvars):
        args.append(f"--bf_tick_rate={rate}")
    args += [f"--{c}" for c in cvars]
    (run / "args.txt").write_text(" ".join(args), encoding="ascii")
    start = subprocess.STARTUPINFO()
    start.dwFlags, start.wShowWindow = subprocess.STARTF_USESHOWWINDOW, 7  # SW_SHOWMINNOACTIVE
    with open(run / "stdout.txt", "w") as out:
        subprocess.Popen(args, cwd=bin_dir, env=env, stdout=out, stderr=subprocess.STDOUT, startupinfo=start)
    end = time.time() + seconds
    while time.time() < end:
        time.sleep(2)
        if not own_pids(bin_dir):
            print(f"  the game of {run.name} ended early")
            break
    for pid in own_pids(bin_dir):
        subprocess.run(["taskkill", "/PID", str(pid)], capture_output=True)
    time.sleep(8)
    for pid in own_pids(bin_dir):
        subprocess.run(["taskkill", "/F", "/PID", str(pid)], capture_output=True)


TIMER = re.compile(r"BF timer ([0-9A-F]{8}): mode (\d+) frames (\d+) in ([\d.]+) s, frame times sum ([\d.]+) s, ticks \+(\d+)")


def analyse(run: Path) -> dict:
    """The measures of one finished run (see the module's help)."""
    res: dict = {"run": run.name}
    # The log (the logger may add a number to its name).
    text = "".join(p.read_text(encoding="utf-8", errors="replace") for p in sorted(run.glob("bf1943.log*")))
    if text:
        res["switched"] = "yes" if "switched between matches" in text else "no"
    timers: dict[str, list[tuple[int, int, float]]] = {}
    if text:
        for m in TIMER.finditer(text):
            timers.setdefault(m[1], []).append((int(m[3]), int(m[6]), float(m[4]), float(m[5])))
    # The game timer is the one with the most ticks; its windows after the first minute (the match, not the loading).
    # Its ticks are the ticks due (+48), not those run: a late frame's dropped ticks still count, so the walking speed
    # is the measure of a slow game. It steps more than once a frame, each step adding the frame's time: frames a
    # second are its steps over the time they add up to.
    if timers:
        rows = max(timers.values(), key=lambda r: sum(row[1] for row in r))[12:]
        if rows:
            real = sum(row[2] for row in rows)
            res["due/s"] = sum(row[1] for row in rows) / real
            res["fps"] = sum(row[0] for row in rows) / max(sum(row[3] for row in rows), 1e-9)
    pos = []
    if (run / "pos.txt").exists():
        for line in (run / "pos.txt").read_text().splitlines():
            p = line.split()
            if len(p) == 4:
                pos.append(tuple(float(v) for v in p))
    if len(pos) < 50:
        return res
    # Ground speed and height a tenth of a second apart.
    samples = []
    i = 0
    for j in range(len(pos)):
        while pos[j][0] - pos[i][0] > 0.1:
            i += 1
        if j > i and pos[j][0] - pos[i][0] > 0.05:
            dt = pos[j][0] - pos[i][0]
            samples.append((pos[j][0], ((pos[j][1] - pos[i][1]) ** 2 + (pos[j][3] - pos[i][3]) ** 2) ** 0.5 / dt, pos[j][2]))
    # Walks: runs of over 1 s above 2 m/s; the middle half of each.
    walks, cur = [], []
    for t, v, _ in samples:
        if v > 0.8 and v < 12.0:
            cur.append((t, v))
        else:
            if cur and cur[-1][0] - cur[0][0] > 1.0:
                walks.append(cur)
            cur = []
    speeds = []
    for w in walks:
        t0, t1 = w[0][0], w[-1][0]
        speeds += [v for t, v in w if t0 + (t1 - t0) * 0.25 <= t <= t0 + (t1 - t0) * 0.75]
    if speeds:
        res["walk m/s"] = statistics.median(speeds)
        res["walks"] = len(walks)
    # Standing jumps: a height that is the highest within 0.8 s either side and over 0.15 m above the lowest of the 0.8 s
    # before (a spawn's move of hundreds of metres left out); its time in the air, above that low by over 5 cm.
    jumps, last = [], -9.0
    ys = [(p[0], p[2]) for p in pos]
    lo_i = hi_i = 0
    for i, (t, y) in enumerate(ys):
        while ys[lo_i][0] < t - 0.8:
            lo_i += 1
        while hi_i < len(ys) - 1 and ys[hi_i + 1][0] <= t + 0.8:
            hi_i += 1
        if t - last < 1.0:
            continue
        window = [yy for _, yy in ys[lo_i:hi_i + 1]]
        base = min(yy for _, yy in ys[lo_i:i + 1])
        if y == max(window) and 0.15 < y - base < 5.0:
            above = [tt for tt, yy in ys[lo_i:hi_i + 1] if yy > base + 0.05]
            jumps.append((y - base, above[-1] - above[0] if above else 0.0))
            last = t
    if jumps:
        res["jump m"] = statistics.median(j for j, _ in jumps)
        res["air s"] = statistics.median(a for _, a in jumps)
        res["jumps"] = len(jumps)
    return res


def table(results: list[dict]) -> str:
    cols = ["run", "due/s", "fps", "walk m/s", "walks", "jump m", "air s", "jumps", "switched"]
    rows = [[f"{r[c]:.3f}" if isinstance(r.get(c), float) else str(r.get(c, "-")) for c in cols] for r in results]
    width = [max(len(c), *(len(row[i]) for row in rows)) for i, c in enumerate(cols)]
    line = lambda cells: "  ".join(c.rjust(w) for c, w in zip(cells, width))
    return "\n".join([line(cols)] + [line(r) for r in rows])


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--build", type=Path, help="the bf-dev build folder (bf1943.exe and its DLLs)")
    ap.add_argument("--runs-dir", type=Path, help="the folder for the runs, holding the shared game.lock")
    ap.add_argument("--profile", type=Path, help="a user folder to copy for each run (its bf1943-settings.txt)")
    ap.add_argument("--game-root", type=Path, help="the game's data (default: <runs-dir>/../bf/assets)")
    ap.add_argument("--version", default="0.4.8.8", help="the build's version, written to the settings")
    ap.add_argument("--seconds", type=float, default=150)
    ap.add_argument("--run", action="append", default=[], help="<name>:<rate>[:slow][:<cvar>=<value>...]")
    ap.add_argument("--analyse", nargs="*", type=Path, help="measure these finished run folders and stop")
    a = ap.parse_args()
    if a.analyse:
        print(table([analyse(r) for r in a.analyse]))
        return 0
    if not (a.build and a.runs_dir and a.profile and a.run):
        ap.error("--build, --runs-dir, --profile and at least one --run are needed")
    # Whole paths: the game starts in its own folder (relative ones pointed nowhere and it stayed on the menus).
    a.build, a.runs_dir, a.profile = a.build.resolve(), a.runs_dir.resolve(), a.profile.resolve()
    if a.game_root:
        a.game_root = a.game_root.resolve()
    game_root = a.game_root or (a.runs_dir.parent / "bf" / "assets")
    lock, results = a.runs_dir / "game.lock", []
    for spec in a.run:
        name, rate, *rest = spec.split(":")
        slow = "slow" in rest
        cvars = [r for r in rest if "=" in r]
        run = a.runs_dir / name
        if run.exists():
            print(f"{name}: the folder exists, skipped")
            continue
        bin_dir = prepare(run, a.build, a.profile, int(rate), a.version)
        if not take_slot(lock, name):
            print(f"{name}: the slot stayed busy ({lock.read_text(encoding='ascii').strip()})")
            return 1
        try:
            print(f"{name}: {rate} ticks{' slow frames' if slow else ''} {' '.join(cvars)}", flush=True)
            play(run, bin_dir, game_root, int(rate), slow, cvars, a.seconds)
        finally:
            if name in lock.read_text(encoding="ascii"):
                lock.write_text("free\n", encoding="ascii")
        results.append(analyse(run))
    print(table(results))
    return 0


if __name__ == "__main__":
    sys.exit(main())
