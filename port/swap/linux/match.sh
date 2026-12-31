#!/usr/bin/env bash
# Swap harness, Linux (task T-0010): one match with the Linux bf-swap build of port/swap/linux/build.sh, all inside
# WSL. `swap.py run --platform linux` writes FOLDER/match.env and starts this script:
#
#   bash port/swap/linux/match.sh FOLDER
#
# What runs, as tools/run_dedicated_test.ps1 does on Windows: our backend (server/plasma.py), the GameManager host
# (server/gmhost.py), the Linux dedicated server with bots and one Linux client that joins with the developer pad
# and the scenario's match script. The client draws with Mesa's software Vulkan (lavapipe) into a hidden Xvfb
# screen, so no window shows on the desktop, and its sound goes to ALSA's null device (nothing is played).
#
# Everything runs in a mount namespace of its own whose /tmp is an empty tmpfs: the X server's lock and socket go
# there and vanish with it, and the desktop's own display (WSLg) is out of reach. Every file is written under FOLDER
# or under local/linux/runs (see "No crash dumps" below for the one thing WSL would write elsewhere). The processes
# use loopback addresses of their own (127.0.0.21 to 127.0.0.24), since WSL shares 127.0.0.1 with Windows, where
# other test games may run. Linux moves game ports below 1024 up by 30000, so the dedicated server's game socket is
# 31003, and the host listens on 18300 as real servers do.
#
# More settings of match.env (task T-0164), all optional. Without them a run is the match above from bf-swap, as
# before:
#
#   BUILD_DIR        the build folder in the image (BF_BUILD_DIR of build.sh), bf-swap by default.
#   FORM             match (the default) or menus. menus: the client alone, from the title to the main menu by the
#                    developer pad (BF_DEV_PAD, 20:start/0.5,24:start/0.5,28:start/0.5 by default), without our menu
#                    (--bf_launcher=false), as tools/run_game.ps1 runs a test. No backend, host or server; LEVEL,
#                    BOTS and SERVER_ARGS are not read.
#
# This script writes no run.json: swap.py and other callers write their own.
set -euo pipefail
FOLDER="${1:?usage: match.sh FOLDER}"

# shellcheck disable=SC1091
. "$FOLDER/match.env"
LOCAL="${BF_LOCAL:-$(python3 -I -B -c 'import sys; sys.path.insert(0, sys.argv[1]); import bflib; print(bflib.local_dir())' "$(dirname "${BASH_SOURCE[0]}")/../../../scripts")}"
# The build lives in the ext4 file of build.sh, mounted read only here, in this script's namespace only.
MNT="$LOCAL/linux/mnt"
IMG="$LOCAL/linux/work.ext4"
BUILD_DIR="${BUILD_DIR:-bf-swap}"
FORM="${FORM:-match}"
case "$BUILD_DIR" in
  ''|.*|*[!A-Za-z0-9._-]*) echo "BUILD_DIR is not a folder name: '$BUILD_DIR'" >&2; exit 2 ;;
esac
case "$FORM" in
  match|menus) ;;
  *) echo "FORM must be match or menus, not '$FORM'" >&2; exit 2 ;;
esac

if [ -z "${BF_MATCH_INSIDE:-}" ]; then
  # No crash dumps: WSL pipes a core dump to the Windows temp folder of the user (wsl-crashes, up to several GB, and
  # it keeps 10, so a new one pushes out an old one). A core limit of exactly 1 byte makes Linux skip a piped dump.
  # It holds for this script and what it starts only.
  prlimit --pid $$ --core=1:1
  # One match at a time in WSL, in both forms: the addresses below are fixed. The descriptor is inherited by the
  # namespace and by what the match starts, so the lock lasts until all of it has ended (docs/game-tests.md).
  exec 9>>/tmp/bf1943-game-test.lock
  flock -w 14400 9 || { echo "game slot: another Linux match kept running; not started" >&2; exit 1; }
  # No build of this image while the match reads it: build.sh takes the same lock alone (see there).
  exec 8>>"/tmp/bf1943-image-$(readlink -f "$IMG" | md5sum | cut -c1-16).lock"
  flock -s -w 14400 8 || { echo "image: a build kept $IMG; not started" >&2; exit 1; }
  exec env BF_MATCH_INSIDE=1 unshare --mount --propagation private -- bash -c \
    'mount -t tmpfs -o size=64m,mode=1777 bf-match-tmp /tmp && mount -o loop,ro "$0" "$1" && exec bash "$2" "$3"' \
    "$IMG" "$MNT" "${BASH_SOURCE[0]}" "$FOLDER"
fi
BIN="$MNT/$BUILD_DIR"
SERVER_PY="$LOCAL/reborn/server"
GAME_ROOT="$LOCAL/reborn/input/pkg"
RUN="$LOCAL/linux/runs/$RUN_NAME"
[ -x "$BIN/bf1943" ] || { echo "no build at $BIN: port/swap/linux/build.sh first" >&2; exit 1; }
[ ! -e "$RUN" ] || { echo "run folder exists: $RUN" >&2; exit 1; }
mkdir -p "$RUN/client/user"
[ "$FORM" = menus ] || mkdir -p "$RUN/server/user"
export HOME="$RUN" TMPDIR=/tmp
unset WAYLAND_DISPLAY PULSE_SERVER
T0=$(date +%s)
step() { echo "== [$(( $(date +%s) - T0 )) s] $*" | tee -a "$FOLDER/match.log"; }

BACKEND=127.0.0.21 GATEWAY=127.0.0.22 SERVER_ADDR=127.0.0.23 CLIENT_ADDR=127.0.0.24
PIDS=()
finish() {
  step "stopping"
  # KILL at once: on TERM, or when the X server goes away, the game ends with a segmentation fault (seen with every
  # swap off too), which makes a crash dump. The counter files are written every 10 s, so nothing is needed at exit.
  for p in "${PIDS[@]}"; do kill -KILL "$p" 2>/dev/null || true; done
  sleep 3
  cp -f "$RUN/client/bf1943.log" "$FOLDER/client.log" 2>/dev/null || true
  cp -f "$RUN/server/server.log" "$FOLDER/server.log" 2>/dev/null || true
  cp -f "$RUN"/*.log "$FOLDER/" 2>/dev/null || true
}
trap finish EXIT

# The settings every test run of Reborn gets (tools/run_game.ps1): nothing reaches the internet, nothing opens.
export BF_DEV_SCRIPTED=1 BF_DEV_NO_OPEN=1 BF_LOOPBACK_ONLY=1 BF_NET_TRACE=1 SDL_WINDOW_ACTIVATE_WHEN_SHOWN=0
# Sound: the SDK builds SDL without its dummy and disk drivers (sdk/src-bf/thirdparty/CMakeLists.txt), and a client
# whose audio fails to start stops with a guest read of 0x3C right after it (run of 22 Nov 2026). So SDL uses ALSA,
# whose default device is the null one through the .asoundrc of this run's home folder.
echo 'pcm.!default { type null }' > "$RUN/.asoundrc"
export SDL_AUDIO_DRIVER=alsa SDL_VIDEODRIVER=x11 VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json
export VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.json
export LD_LIBRARY_PATH="$BIN:$MNT/sdk/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export BF_SWAP_DIR="$FOLDER" BF_COVERAGE_DIR="$FOLDER" BF_SWAP_FLUSH=10 BF_COVERAGE_FLUSH=10
COMMON=(--game_data_root="$GAME_ROOT" --bf_update_feed=http://127.0.0.1:9/no-feed --fullscreen=false
        --window_start=background --bf_share_pipelines=false --bf_pipelines_url=http://127.0.0.1:9/no-upload
        --bf_report_endpoint=http://127.0.0.1:9/no-report)

step "X server :77 (hidden, this namespace only)"
Xvfb :77 -screen 0 1280x720x24 -nolisten tcp > "$RUN/xvfb.out" 2>&1 &
PIDS+=($!)
export DISPLAY=:77
sleep 2

SERVER_PID=""
if [ "$FORM" = match ]; then
  step "backend $BACKEND and host $GATEWAY:18300"
  python3 -I "$SERVER_PY/plasma.py" --seconds $(( MATCH_SECONDS + 120 )) --log "$RUN/plasma.log" --host "$BACKEND" \
    --theater-host "$BACKEND" > "$RUN/plasma.out" 2>&1 &
  PIDS+=($!)
  python3 -I "$SERVER_PY/gmhost.py" --backend "$BACKEND:18250" --listen "$GATEWAY:18300" \
    --game-server "$SERVER_ADDR:31003" --name "Local test server" --log "$RUN/gmhost.log" > "$RUN/gmhost.out" 2>&1 &
  PIDS+=($!)
  sleep 1

  step "dedicated server $SERVER_ADDR ($LEVEL, $BOTS bots)"
  # shellcheck disable=SC2086
  (cd "$BIN" && BF_LOOPBACK_ADDR="$SERVER_ADDR" BF_DEV_PAD="" exec ./bf1943 \
    "${COMMON[@]}" --user_data_root="$RUN/server/user" --log_file="$RUN/server/server.log" --server \
    --cl="-dedicated -level $LEVEL" --bf_bots="$BOTS" $SERVER_ARGS) > "$RUN/server/stdout.txt" 2> "$RUN/server/stderr.txt" &
  SERVER_PID=$!
  PIDS+=($SERVER_PID)
  for _ in $(seq 1 25); do
    sleep 1
    kill -0 "$SERVER_PID" 2>/dev/null || { step "the server exited by itself"; exit 1; }
  done

  step "client $CLIENT_ADDR for $MATCH_SECONDS s"
  # Our menu stays on (no --bf_launcher=false), as `swap.py run` asks of run_dedicated_test.ps1 with -Launcher on
  # Windows: BF_AUTO_JOIN joins from that menu (game_menu.cpp), and without it the client never joins.
  # BF_CLIENT_WRAP (match.env): a command put before the client, for a debugger run (for example
  # "gdb -batch -x FILE --args"). Empty in a normal run.
  # shellcheck disable=SC2086
  (cd "$BIN" && BF_LOOPBACK_ADDR="$CLIENT_ADDR" BF_DEV_PAD="${BF_DEV_PAD:-}" exec ${BF_CLIENT_WRAP:-} \
    ./bf1943 "${COMMON[@]}" --user_data_root="$RUN/client/user" --log_file="$RUN/client/bf1943.log" \
    --mnk_mode=false --bf_online_host="$BACKEND" ${GAME_ARGS:-}) > "$RUN/client/stdout.txt" 2> "$RUN/client/stderr.txt" &
else
  step "client $CLIENT_ADDR alone, the menus, for $MATCH_SECONDS s"
  # As tools/run_game.ps1 runs a test: the game at once without our menu (--bf_launcher=false), no backend.
  # shellcheck disable=SC2086
  (cd "$BIN" && BF_LOOPBACK_ADDR="$CLIENT_ADDR" \
    BF_DEV_PAD="${BF_DEV_PAD:-20:start/0.5,24:start/0.5,28:start/0.5}" exec ${BF_CLIENT_WRAP:-} \
    ./bf1943 "${COMMON[@]}" --user_data_root="$RUN/client/user" --log_file="$RUN/client/bf1943.log" \
    --mnk_mode=false --bf_launcher=false ${GAME_ARGS:-}) > "$RUN/client/stdout.txt" 2> "$RUN/client/stderr.txt" &
fi
CLIENT_PID=$!
PIDS+=($CLIENT_PID)
END=$(( $(date +%s) + MATCH_SECONDS ))
while [ "$(date +%s)" -lt "$END" ]; do
  sleep 5
  if ! kill -0 "$CLIENT_PID" 2>/dev/null; then
    step "the client exited by itself"
    wait "$CLIENT_PID" || true
    break
  fi
  if [ -n "$SERVER_PID" ] && ! kill -0 "$SERVER_PID" 2>/dev/null; then
    step "the server exited by itself"
    break
  fi
done
# The counters are written every 10 s: one more write before the stop.
sleep 12
if [ "$FORM" = match ]; then step "match over"; else step "menus over"; fi
