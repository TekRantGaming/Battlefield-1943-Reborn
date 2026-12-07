#!/usr/bin/env python3
"""Test rounds with nobody at the controls (developer builds: BF_DEV_TOOLS).

The game hosts its own match with bots (an unlisted online Custom Match, or --lan), the bot pilot plays the player's
soldier (bots.cpp PilotTick, dev_pad.cpp), the rotation plays every map to its end, and the run stops after the last
round. Then a summary per round: the map, the client's ticks a second, and the run's rubber banding and crashes.

  python3 tools/pilot_rounds.py --build bf/out/build/mac-arm64-dev --game <game folder> --settings <settings file>
      [--rate 30] [--start-rate 60] [--maps all] [--minutes 3] [--tickets 0] [--bots 23] [--lan] [--out runs/pilot]

--start-rate other than --rate starts the game at that rate and switches it live before hosting (tick_rate.cpp
ChangeTickRate). --settings: a muted player settings file (the run's copy says this version ran last, so no What's
new pop-up). Hosted matches only: the pilot never plays on a public server.
"""
import argparse
import json
import os
import re
import shutil
import signal
import subprocess
import sys
import time
from pathlib import Path


RESTARTED = re.compile(r"BF restart: started again \(PID (\d+)")


def pid_alive(pid):
    if os.name == "nt":
        out = subprocess.run(["tasklist", "/FI", f"PID eq {pid}", "/NH"], capture_output=True, text=True).stdout
        return str(pid) in out
    try:
        os.kill(pid, 0)
        return True
    except OSError:
        return False


class Game:
    """The game, followed when it starts itself again (a backend switch that never signed in, an update): the program
    before logs "BF restart: started again (PID n)", and the new one writes the same log (the old one is
    bf1943.previous.log by then)."""

    def __init__(self, proc, log):
        self.proc, self.pid, self.log, self.restarts = proc, proc.pid, log, 0

    def running(self):
        if self.pid == self.proc.pid and self.proc.poll() is None:
            return True
        if self.pid != self.proc.pid and pid_alive(self.pid):
            return True
        for f in (self.log.with_name("bf1943.previous.log"), self.log):
            pids = RESTARTED.findall(f.read_text(errors="replace")) if f.exists() else []
            if pids and int(pids[-1]) != self.pid and int(pids[-1]) != self.proc.pid and pid_alive(int(pids[-1])):
                self.pid, self.restarts = int(pids[-1]), self.restarts + 1
                print(f"  the game started itself again (PID {self.pid}): followed", flush=True)
                return True
        return False

    def stop(self):
        if self.pid == self.proc.pid:
            if self.proc.poll() is None:
                self.proc.terminate()
                try:
                    self.proc.wait(20)
                except subprocess.TimeoutExpired:
                    self.proc.kill()
        elif pid_alive(self.pid):
            if os.name == "nt":
                subprocess.run(["taskkill", "/PID", str(self.pid), "/F"], capture_output=True)
            else:
                os.kill(self.pid, signal.SIGTERM)
                for _ in range(40):
                    if not pid_alive(self.pid):
                        break
                    time.sleep(0.5)
                else:
                    os.kill(self.pid, signal.SIGKILL)

    def code(self):
        return self.proc.returncode if self.pid == self.proc.pid else 0  # a followed game: stopped by us


WALK_WINDOWS = 20  # 5 s each: --walk ends the run once it has these (the first line is the stick's start)


def course_end(text):
    """The server log's line that ends a course: done, or never started (a course or spots file it could not read)."""
    for line in text.splitlines():
        if "BF pilot test: course done" in line or "BF pilot test: the course is not run" in line or (
                "BF pilot test: the course " in line and " has no steps" in line):
            return line[line.index("BF pilot test:"):]
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--build", required=True, help="the developer build's folder (bf1943 or bf1943.exe in it)")
    ap.add_argument("--game", required=True, help="the game files folder (--game_data_root)")
    ap.add_argument("--settings", required=True, help="a (muted) bf1943-settings.txt to start from")
    ap.add_argument("--rate", type=int, default=30, help="the match's tick rate")
    ap.add_argument("--start-rate", type=int, default=0, help="the game's rate at start (default: --rate)")
    ap.add_argument("--maps", default="all", help="all, or wake,guadalcanal,iwo,coral in the order to play")
    ap.add_argument("--minutes", type=int, default=3, help="each round's time limit")
    ap.add_argument("--tickets", type=int, default=0, help="each team's tickets (0: automatic)")
    ap.add_argument("--bots", type=int, default=23)
    ap.add_argument("--lan", action="store_true", help="host on LAN (the match's own backend)")
    ap.add_argument("--online-host", default="88.198.73.155", help="the main backend")
    ap.add_argument("--version", default="0.4.8.6", help="written as the version that ran last")
    ap.add_argument("--port", type=int, default=18399, help="the pilot's UDP port")
    ap.add_argument("--spectate", type=int, default=0, metavar="PORT",
                    help="the bot spectator instead of the pilot: the player stays on the spawn screen and the camera "
                    "follows a bot with its thoughts upper left (LB/RB: bot, Back: fly free); the bots' thoughts on PORT")
    ap.add_argument("--out", default="runs/pilot", help="where the run's user folder and logs go")
    ap.add_argument("--fps", default="", help="the client's frame rate: 30 to 240 in steps of 30, or unlimited (the "
                    "menu's choices; default: 30 for a --course or --reference, else the settings file's)")
    ap.add_argument("--walk", type=float, default=-1, metavar="S", help="no pilot: the soldier strafes from S s after "
                    "joining (BF_WALK_TEST: speed, steps back and the largest step every 5 s)")
    ap.add_argument("--walk-stick", default="", help="with --walk: lx (strafe, default), ly (forward), rx (turn right: "
                    "the summary's turn rate), ry (BF_WALK_STICK)")
    ap.add_argument("--walk-hold", default="", help="with --walk: buttons held all along, joined by + (BF_WALK_HOLD; "
                    "the left stick's click held does not keep a sprint going: it is a toggle that runs out)")
    ap.add_argument("--walk-press", default="", metavar="BUTTONS/S", help="with --walk: buttons pressed every S seconds "
                    "(a/1.5: a jump each 1.5 s, the summary's jump height; BF_WALK_PRESS)")
    ap.add_argument("--course", help="a test course (tools/pilot_courses/*.course): the pilot runs it on a match with no "
                    "bots and the run ends when it is done; results in <out>/results.jsonl (bot_pilot.cpp)")
    ap.add_argument("--spots", default=str(Path(__file__).with_name("pilot_courses") / "spots.txt"),
                    help="the course's spots file")
    ap.add_argument("--reference", action="store_true", help="a reference run: Reborn's adjustments set back to the "
                    "original game's (tools/pilot_reference_cvars.txt), at 30 ticks and 30 frames a second")
    ap.add_argument("--after-leave", type=float, default=0, metavar="S", help="when the player leaves the server, "
                    "the game kept running S s more (what it does back at the menu, e.g. a backend switch's sign in)")
    ap.add_argument("--trace", type=float, default=15.0, help="the bots' trace: a snapshot every that many seconds "
                    "and every action (0: off); tools/bot_trace.py reads it")
    a = ap.parse_args()

    build = Path(a.build).resolve()
    exe = build / ("bf1943.exe" if os.name == "nt" else "bf1943")
    out = Path(a.out).resolve()
    shutil.rmtree(out, ignore_errors=True)
    (out / "user").mkdir(parents=True)
    settings = Path(a.settings).read_text()
    settings = re.sub(r"(?m)^last_version = .*$", f"last_version = {a.version}", settings)
    if "last_version" not in settings:
        settings += f"\nlast_version = {a.version}\n"
    # Test runs are muted (the menu's music and the startup cards ignore the volumes: their own switches too).
    keys = [("frame_rate", a.fps), ("vsync", "off")] if a.fps else []
    # Nobody at the machine steers the run: its keyboard and mouse are no pad and the pointer is never locked to the
    # window (the SDK's hid.mnk_*), and the game reads its controller as nothing (BF_TEST_NO_HOST_INPUT, below).
    keys += [("cvar.mnk_mode", "false"), ("cvar.mnk_mouse", "false")]
    for key, value in keys + [("cvar.audio_mute", "true"), ("cvar.bf_master_volume", "0"), ("cvar.bf_menu_music", "false"),
                       ("bf_startup_cards", "false"), ("news_muted", "1")]:
        line = f"{key} = {value}"
        settings, n = re.subn(rf"(?m)^{re.escape(key)} = .*$", line, settings)
        if not n:
            settings += f"\n{line}\n"
    if a.reference:  # the original game's behavior (the reference of tools/pilot_reference.py)
        for line in Path(__file__).with_name("pilot_reference_cvars.txt").read_text().splitlines():
            line = line.split("#")[0].strip()
            if " = " in line:
                key = line.split(" = ")[0]
                settings, n = re.subn(rf"(?m)^{re.escape(key)} = .*$", line, settings)
                if not n:
                    settings += f"\n{line}\n"
    (out / "user" / "bf1943-settings.txt").write_text(settings)

    maps = ["wake", "guadalcanal", "iwo", "coral"] if a.maps == "all" else a.maps.split(",")
    if (a.course or a.reference) and not a.fps:  # the courses' baseline is the original game's 30/30
        a.fps = "30"
    if a.reference and (a.rate != 30 or a.fps != "30"):
        print("--reference runs at --rate 30 --fps 30 (the original game's)", file=sys.stderr)
        return 2
    if a.course:  # no bots: the flags keep their first owners, nobody in the way
        a.bots, a.walk = 0, -1
    env = dict(os.environ, BF_AUTO_JOIN="1", BF_DEV_SCRIPTED="1", BF_TEST_NO_HOST_INPUT="1", BF_TEST_HOST=f"{os.environ.get('BF_TEST_HOST_DELAY', '3')},{a.rate},{a.bots}",
               BF_TEST_MAPS=a.maps, BF_TEST_TIME_LIMIT=str(a.minutes), BF_TEST_TICKETS=str(a.tickets))
    if a.spectate:  # no pilot: the spawn screen's first press only (past Loading complete, no soldier)
        env.update(BF_BOT_SPECTATE=str(a.spectate), BF_SPAWN_PRESSES="a")
    elif a.walk >= 0:
        env["BF_WALK_TEST"] = str(a.walk)
        if a.walk_stick:
            env["BF_WALK_STICK"] = a.walk_stick
        if a.walk_hold:
            env["BF_WALK_HOLD"] = a.walk_hold
        if a.walk_press:
            env["BF_WALK_PRESS"] = a.walk_press
    elif a.port:
        env["BF_BOT_PILOT"] = str(a.port)
    results = out / "results.jsonl"
    if a.course:
        env.update(BF_PILOT_COURSE=str(Path(a.course).resolve()), BF_PILOT_SPOTS=str(Path(a.spots).resolve()),
                   BF_PILOT_RESULTS=str(results))
    if a.lan:
        env["BF_TEST_HOST_LAN"] = "1"
    if a.trace > 0:
        env["BF_BOT_TRACE"] = str(a.trace)
    log = out / "user" / "bf1943.log"
    args = [str(exe), f"--user_data_root={out / 'user'}", f"--log_file={log}", f"--game_data_root={Path(a.game).resolve()}",
            "--fullscreen=false", f"--cache_root={build / 'bench-cache'}", "--bf_dev_no_auto_join=true",
            f"--bf_online_host={a.online_host}", f"--bf_tick_rate={a.start_rate or a.rate}",
            # Never held to the screen's refresh: with the display asleep a vsync present waits ~250 ms (a Windows PC
            # whose monitor was off ran the match at 4 frames a second, 1 Dec 2026).
            "--native_x_renderer_present_mode=immediate"]
    print(f"pilot rounds: {len(maps)} map(s) at {a.rate} Hz ({a.minutes} min, {a.bots} bots), the game started at "
          f"{a.start_rate or a.rate} Hz; logs in {out}", flush=True)
    proc = subprocess.Popen(args, env=env, cwd=build, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    game = Game(proc, log)
    server_log = out / "user" / "private_match" / "server.log"
    deadline = time.time() + 600 + len(maps) * (a.minutes * 60 + 150)
    ends, walked, left = 0, False, False
    try:
        while game.running() and time.time() < deadline:
            time.sleep(5)
            text = server_log.read_text(errors="replace") if server_log.exists() else ""
            n = text.count("BF rotation: the round is over")
            if n != ends:
                ends = n
                print(f"  round {ends} of {len(maps)} over", flush=True)
            if ends >= len(maps):
                time.sleep(5)
                break
            if a.course and course_end(text):
                print("  " + course_end(text), flush=True)
                break
            if "left the game" in text:  # the player is gone (dropped, or the client quit): nothing more to play
                print("  the player left the server before the rotation ended", flush=True)
                left = True
                if a.after_leave > 0:
                    print(f"  the game kept running {a.after_leave:.0f} s more (--after-leave)", flush=True)
                    end = time.time() + a.after_leave
                    while game.running() and time.time() < end:
                        time.sleep(1)
                break
            # A walk test is measured, not played out: a round tied at the time limit waits for the next ticket lost
            # (match_rules.cpp), which a soldier turning on the spot among a few bots may not give for many minutes.
            if a.walk >= 0 and log.exists() and log.read_text(errors="replace").count("BF walk test: ") >= WALK_WINDOWS + 1:
                walked = True
                print(f"  the walk test has its {WALK_WINDOWS} windows", flush=True)
                break
    finally:
        game.stop()
    if game.restarts:
        print(f"the game started itself again {game.restarts} time(s)", flush=True)
    summarize(log, server_log, maps, ends, game.code(), out)
    trace = server_log.parent / "user" / "bot_trace.jsonl"
    if trace.exists():
        print(f"\nthe bots' trace: {trace}", flush=True)
        subprocess.run([sys.executable, str(Path(__file__).with_name("bot_trace.py")), str(trace), "--png", str(out / "heat")])
    if a.course:  # each result; 0 when the course finished with no step failed or skipped
        rows = [json.loads(l) for l in results.read_text().splitlines() if l.strip()] if results.exists() else []
        print(f"\ncourse {Path(a.course).name}: {len(rows)} result(s) in {results}")
        for r in rows:
            name = f"{r['step']}.{r['metric']}" if r["metric"] else r["step"]
            print(f"  {r['status']:11} {name:32} {r['value']:9.3f}  {r['note']}")
        done = server_log.exists() and "BF pilot test: course done" in (course_end(server_log.read_text(errors="replace")) or "")
        return 0 if done and not any(r["status"] in ("failed", "skipped") for r in rows) else 1
    return 0 if ends >= len(maps) or walked or (left and a.after_leave > 0) else 1  # a leave asked for (BF_TEST_LEAVE)


def summarize(log, server_log, maps, ends, code, out):
    client = log.read_text(errors="replace") if log.exists() else ""
    server = server_log.read_text(errors="replace") if server_log.exists() else ""
    print(f"\n{ends} of {len(maps)} round(s) played to the end")
    for line in re.findall(r"BF tick rate: \d+ to \d+ ticks a second without a restart.*", client):
        print("  " + line)
    # Each level the client loaded, and its ticks a second in the 30 s lines after it.
    loads = [(m.start(), m.group(1)) for m in re.finditer(r"BF join: the map loaded [\d.]+ s after the join began \(([^)]+)\)", client)]
    loads += [(m.start(), m.group(1)) for m in re.finditer(r"BF scene: loading \(the server list said ([^)]+)\) ended", client)]
    ticks = [(m.start(), float(m.group(1)), m.group(2)) for m in re.finditer(r"BF client ticks: ([\d.]+) a second over 30 s \(tick ([\d.]+) s\)", client)]
    print("client ticks a second by stretch (30 s each):", ", ".join(f"{t:.1f}" for _, t, _ in ticks) or "none")
    fps = [float(f) for f in re.findall(r"BF client ticks: .*; ([\d.]+) frames a second", client)]
    print("client frames a second by stretch:", ", ".join(f"{f:.1f}" for f in fps) or "none")
    walk = [(float(v), int(b), float(j)) for v, b, j in re.findall(
        r"BF walk test: [\d.]+ s: .*\(([\d.]+) m/s\), \d+ moves, (\d+) steps back \(largest [\d.]+ m\), largest step ([\d.]+) m", client)]
    if walk:
        moving = sorted(v for v, _, _ in walk if v > 0.5)
        print(f"walk test: {len(walk)} windows of 5 s; speed median "
              f"{moving[len(moving) // 2] if moving else 0:.2f} m/s (of {len(moving)} moving); steps back "
              f"{sum(b for _, b, _ in walk)}; largest step {max(j for _, _, j in walk):.2f} m")
    turns = sorted(float(t) for t in re.findall(r"BF walk test: [\d.]+ s: .*; turned -?[\d.]+ rad \(([\d.]+) rad/s\)", client))
    turning = [t for t in turns if t > 0.05]
    if turning:
        print(f"turn: median {turning[len(turning) // 2]:.3f} rad/s (of {len(turning)} windows turning)")
    spans = sorted(float(h) for h in re.findall(r"BF walk test: [\d.]+ s: .*; height span ([\d.]+) m", client))
    if spans:  # the first window is the stick's start (and the spawn's settling): left out
        print(f"height span: median {spans[len(spans) // 2]:.2f} m a window (of {len(spans)})")
    for m in re.finditer(r"rubber banding: (\d+) jump\(s\)[^;]*", client):
        print("  " + m.group(0))
    print("server rounds:", ", ".join(re.findall(r"BF rotation: now ([^\n]+)", server)) or "(the first only)")
    pilot = re.findall(r"BF bot pilot: (alive|dead)", server)
    print(f"pilot: {pilot.count('alive')} reports alive, {pilot.count('dead')} dead (every 5 s)")
    crashes = list((log.parent / "crashes").glob("*")) if (log.parent / "crashes").exists() else []
    crashes += list((server_log.parent / "user" / "crashes").glob("*")) if (server_log.parent / "user" / "crashes").exists() else []
    print(f"crashes: {len(crashes)}" + "".join(f"\n  {c}" for c in crashes))
    print(f"exit code: {code}")


if __name__ == "__main__":
    sys.exit(main())
