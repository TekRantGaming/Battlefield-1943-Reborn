#!/usr/bin/env python3
"""Bot rounds on a headless server alone, faster than real time (developer builds: BF_DEV_TOOLS).

A dedicated server (--server, no window, nobody joins) plays the rotation with its bots playing alone
(bf_bots_play_alone), the bots' trace on, at up to --speed times real time (BF_SIM_SPEED, sim_clock.h: the game's own
clock that much faster, each tick still one step of the game; the bots and the round's time limit count game time;
--speed max: as fast as the machine can, a number keeps the processor's use down). --seed:
the bots' random choices from it; tools/trace_diff.py compares two runs (docs/BOT-TRACE.md). After the last
round: the server's ticks a second and tick work, and tools/bot_trace.py on the trace.

  python3 tools/sim_rounds.py --build bf/out/build/mac-arm64-dev --game <game folder> [--speed 4|max] [--maps wake]
      [--minutes 20] [--tickets 0] [--bots 24] [--rate 60] [--seed N] [--out runs/sim]

Several can run at once (each its own --out and --port).
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

LEVELS = {"wake": "Levels/Wake_island_s", "guadalcanal": "Levels/Guadal_Canal", "iwo": "Levels/Iwo_Jima_s",
          "coral": "Levels/Coral_sea"}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--build", required=True)
    ap.add_argument("--game", required=True)
    ap.add_argument("--speed", default="4", help="at most that many times real time (1: real time); max: as fast as "
                    "the machine can")
    ap.add_argument("--maps", default="wake", help="wake,guadalcanal,iwo in the order to play")
    ap.add_argument("--minutes", type=int, default=20, help="each round's time limit, game minutes")
    ap.add_argument("--tickets", type=int, default=0)
    ap.add_argument("--bots", type=int, default=24)
    ap.add_argument("--rate", type=int, default=60)
    ap.add_argument("--port", type=int, default=18310, help="the server's GameManager port")
    ap.add_argument("--trace", type=float, default=15.0, help="the trace's snapshot every that many game seconds")
    ap.add_argument("--ray-cost", type=float, default=None,
                    help="ms charged a bot ray against its budgets (0: as measured; default 0, 0.03 with --seed)")
    ap.add_argument("--seed", type=int, default=None, help="the bots' random choices from this (BF_BOT_SEED): the same "
                    "seed, the same match? tools/trace_diff.py on two runs' bot_trace.jsonl")
    ap.add_argument("--out", default="runs/sim")
    a, extra = ap.parse_known_args()  # anything else goes to the server as is (e.g. --job_wait_floor_ms=1)
    if a.speed != "max" and float(a.speed) < 1:
        ap.error("--speed: 1 or more, or max")
    pace = 2.0 if a.speed == "max" else float(a.speed)  # the slowest a run is expected to go (the time it is given)

    build = Path(a.build).resolve()
    exe = build / ("bf1943.exe" if os.name == "nt" else "bf1943")
    out = Path(a.out).resolve()
    shutil.rmtree(out, ignore_errors=True)
    (out / "user").mkdir(parents=True)
    maps = a.maps.split(",")
    log = out / "server.log"
    args = [str(exe), f"--game_data_root={Path(a.game).resolve()}", f"--user_data_root={out / 'user'}",
            f"--log_file={log}", "--fullscreen=false", "--window_start=hidden", "--server",
            f"--cl=-dedicated -level {LEVELS[maps[0]]}", f"--bf_map_rotation={a.maps}", "--bf_round_end_delay=5",
            f"--bf_tick_rate={a.rate}", "--bf_gm_max_players=24", f"--bf_bots={a.bots}", "--bf_lan_backend=true",
            "--bf_gm_backend=127.0.0.1:18250", f"--bf_gm_listen=127.0.0.1:{a.port}", "--bf_gm_listed=false",
            "--bf_gm_upnp=false", f"--bf_match_tickets={a.tickets}", f"--bf_match_time_limit={a.minutes}",
            "--bf_bots_play_alone=true", "--bf_bots_tick_budget=0", "--job_wait_floor_ms=20", f"--cache_root={build / 'bench-cache'}"] + extra
    # --ray-cost: each bot ray charged a fixed cost against the bots' time budgets (bots.cpp BF_BOT_RAY_COST_MS), so a
    # run does not depend on how fast the processor happens to be clocked (0.02 ms a ray at 4x, 0.04 idle at 1x).
    if a.ray_cost is None:
        a.ray_cost = 0.03 if a.seed is not None else 0.0  # a seeded run: no budget that hangs on the processor's clock
    env = dict(os.environ, BF_SIM_SPEED=str(a.speed), BF_BOT_TRACE=str(a.trace), BF_BOT_RAY_COST_MS=str(a.ray_cost))
    if a.seed is not None:
        env["BF_BOT_SEED"] = str(a.seed)
    print(f"sim rounds: {a.maps} at {'as fast as it can' if a.speed == 'max' else f'up to {a.speed}x'} real time ({a.minutes} game min a round, {a.bots} bots); {out}", flush=True)
    started = time.time()
    proc = subprocess.Popen(args, env=env, cwd=build, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    deadline = started + 300 + len(maps) * (a.minutes * 60 / pace + 120)
    ends = 0
    try:
        while proc.poll() is None and time.time() < deadline:
            time.sleep(2)
            text = log.read_text(errors="replace") if log.exists() else ""
            n = text.count("BF rotation: the round is over")
            if n != ends:
                ends = n
                print(f"  round {ends} of {len(maps)} over after {time.time() - started:.0f} s", flush=True)
            if ends >= len(maps):
                break
    finally:
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(20)
            except subprocess.TimeoutExpired:
                proc.kill()
    text = log.read_text(errors="replace") if log.exists() else ""
    rates = [float(x) for x in re.findall(r"BF server ticks: ([\d.]+) a second", text)]
    work = [float(x) for x in re.findall(r"the tick's work ([\d.]+) ms average", text)]
    if rates:
        rates.sort(), work.sort()
        print(f"\n{ends} of {len(maps)} round(s) in {time.time() - started:.0f} s; ticks a second: median "
              f"{rates[len(rates) // 2]:.0f} ({rates[len(rates) // 2] / a.rate:.1f}x real time), tick work median "
              f"{work[len(work) // 2]:.2f} ms")
    for line in re.findall(r".*(?:BF server hang|SIGSEGV|SIGBUS|crash).*", text)[:5]:
        print("  " + line)
    trace = out / "user" / "bot_trace.jsonl"
    if trace.exists():
        subprocess.run([sys.executable, str(Path(__file__).with_name("bot_trace.py")), str(trace), "--png", str(out / "heat")])
    return 0 if ends >= len(maps) else 1


if __name__ == "__main__":
    sys.exit(main())
