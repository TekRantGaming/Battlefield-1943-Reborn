#!/usr/bin/env bash
# The ROG Ally's rendering check (RELEASES.md item 10, since 0.4.8.10): a 5 minute match hosted from the game itself
# as the owner plays Daybreak there (his settings file without its account, name and stats lines; Wake Island,
# Daybreak, 23 bots), against the test backend (server/plasma.py) on the Ally. The bench free camera pans at deck
# height (NOFREECAM=1: first person; the free camera gives no input, so the server's idle kick ends the match at 5
# minutes) and one frame in EVERY is dumped from 80 s, so band_scan.py can look for the black band (horizon-0486: dark
# screen-aligned slabs over the sky on AMD). Its own cache (XDG_CACHE_HOME) and folders
# in ~/bf-linux-test/runs/<name>; TekRantGaming's ~/.cache/bf1943-reborn is never used. No input tools (xdotool,
# ydotool): the match starts itself (--bf_dev_auto_host) and the game is ended by signal. Muted.
#
#   render_check.sh start <name>   the run in a systemd user unit (bfr-<name>; ssh may close meanwhile)
#   render_check.sh chain <list>   each line "<name> [VAR=value ...]" one after the other, scanned for the band;
#                                  results in ~/bf-linux-test/runs/chain-<list name>.txt (run it in a unit too:
#                                  systemd-run --user --unit=bfr-chain --collect bash render_check.sh chain <list>)
#   render_check.sh run <name>     the run itself (what the unit runs)
# env: BIN (a bf-dev Linux build: bf1943, its .so files, data/, server/plasma.py; default ~/bf-linux-test/render),
#      GAME (default ~/Downloads/bf1943-game), SETTINGS (default ~/Downloads/user/bf1943-settings.txt), SECS (300),
#      EVERY (15), NOFREECAM, TURN (with NOFREECAM: BF_BENCH_TURN <at s>,<strength>,<swing s>, the right stick swung:
#      input; on the Ally the idle kick still ended the match at about 5m25s in play, src1/src2 of 5 Dec, so keep SECS
#      at 320 or less or band_scan.py flags the dark "kicked" menu), ICD (a Vulkan ICD json: the llvmpipe reference), RADVDEBUG, and the renderer's A/B
#      switches NANCLIP (NXR_NAN_CLIP), FPRESERVE (NXR_FLOAT_PRESERVE), ICLAMP (NXR_INDEX_CLAMP), ADDRMASK
#      (NXR_ADDR_MASK), BLENDFIN (BF_BLEND_FINITE), ABNAN (NXR_AB_NAN_CLIP).
#      NXRENV: more renderer test switches, NAME=value joined by colons (e.g. NXR_SSGI_NAN_TEST=2:NXR_POISON=1).
#      XARGS: more of the game's command line, split at spaces (the settings file takes only its listed keys), e.g.
#      the llvmpipe reference: XARGS=--native_x_renderer_pipeline_storage=false (llvmpipe keeps every prepared
#      pipeline's machine code in RAM: with the shipped set the Ally's 11 GB ran out at the menus, 5 Dec).
#      PM: the Custom Match the game hosts, as settings keys without "private_match_", comma separated (default: his
#      file's: Wake Island, Daybreak), e.g. PM=map=1,event=1 (maps 0 Wake Island, 1 Guadalcanal, 2 Iwo Jima, 3 Coral
#      Sea with mode=1; event 0 Classic with his weather, 1 Night Ops, 2 Daybreak). A map also sets rotation_order
#      (the match plays the rotation's order, "0" in his file: Wake Island whatever the map) and rotation=0.
# Then: python3 -I tools/bench/pipeline_gate.py runs/<name>/user/bf1943.log, and
#       python3 -I tools/bench/band_scan.py runs/<name>/dump --sheet runs/<name>/band.png
# Uses ~/bf-linux-test/ally.lock as the other Ally tests do: refuses unless it is empty, "free" or "$LOCK" (render).
set -u
T=$HOME/bf-linux-test
BIN=${BIN:-$T/render}
LOCK=${LOCK:-render}
VARS="SECS EVERY NOFREECAM TURN ICD RADVDEBUG NANCLIP FPRESERVE ICLAMP ADDRMASK BLENDFIN ABNAN BIN GAME SETTINGS XARGS PM NXRENV"
cmd=${1:-}; NAME=${2:?name or list}

case $cmd in
start)
  L=$T/ally.lock
  if [ -s "$L" ] && ! grep -qxE "free|$LOCK" <(tr -d '[:space:]' < "$L"); then echo "Ally busy: ally.lock says $(cat "$L")"; exit 2; fi
  if pgrep -x bf1943 >/dev/null; then echo "a bf1943 is running: not starting"; exit 1; fi
  pid=$(pgrep -u "$(id -u)" -x plasmashell | head -1)
  [ -n "$pid" ] || { echo "no plasmashell: is the Ally in desktop mode?"; exit 1; }
  ENVS=()
  while IFS= read -r kv; do ENVS+=(--setenv="$kv"); done < <(tr '\0' '\n' < /proc/$pid/environ | grep -E '^(WAYLAND_DISPLAY|DISPLAY|XDG_RUNTIME_DIR|XDG_SESSION_TYPE|XDG_CURRENT_DESKTOP|DBUS_SESSION_BUS_ADDRESS|XAUTHORITY|XDG_DATA_DIRS|PULSE_SERVER)=')
  for v in $VARS; do [ -n "${!v:-}" ] && ENVS+=(--setenv="$v=${!v}"); done
  systemctl --user reset-failed "bfr-$NAME" 2>/dev/null
  systemd-run --user --quiet --unit="bfr-$NAME" -p ExitType=cgroup "${ENVS[@]}" bash "$(readlink -f "$0")" run "$NAME"
  echo "started bfr-$NAME"
  ;;
chain)
  OUT=$T/runs/chain-$(basename "$NAME" .txt).txt
  SCAN=$(dirname "$(readlink -f "$0")")/band_scan.py; [ -f "$SCAN" ] || SCAN=$BIN/band_scan.py
  while read -r name envs; do
    [ -z "$name" ] && continue
    case "$name" in \#*) continue;; esac
    for _ in $(seq 1 120); do pgrep -x bf1943 >/dev/null || break; sleep 5; done
    echo "$(date +%T) start $name $envs" >> "$OUT"
    rm -f "$T/runs/$name/run.txt"  # a run.txt of an earlier run of that name reads as done at once (16 Dec 2026)
    env $envs bash "$(readlink -f "$0")" start "$name" >> "$OUT" 2>&1 || { echo "$(date +%T) $name did not start" >> "$OUT"; continue; }
    for _ in $(seq 1 720); do grep -q "frames; done" "$T/runs/$name/run.txt" 2>/dev/null && break; sleep 5; done
    sleep 10
    python3 -I "$SCAN" "$T/runs/$name/dump" --sheet "$T/runs/$name/band.png" | tail -1 >> "$OUT"
    grep -a -o "A/B switches:.*\|finite number checks are off.*\|was not finite.*" "$T/runs/$name/user/bf1943.log" | sort | uniq -c | head -5 >> "$OUT"
    grep -a -o "in play: [^;]*\|bad positions: [^;]*" "$T/runs/$name/user/bf1943.log" | tail -2 >> "$OUT"
  done < "$NAME"
  echo "$(date +%T) chain done" >> "$OUT"
  ;;
run)
  GAME=${GAME:-$HOME/Downloads/bf1943-game}; SETTINGS=${SETTINGS:-$HOME/Downloads/user/bf1943-settings.txt}
  SECS=${SECS:-300}; EVERY=${EVERY:-15}
  RUN=$T/runs/$NAME
  rm -rf "$RUN"; mkdir -p "$RUN/user" "$RUN/dump" "$RUN/cache"
  exec > "$RUN/run.txt" 2>&1
  echo "run $NAME $(date +%T): hosted match (PM=${PM:-his file}), ${SECS} s, one frame in $EVERY; build $BIN"
  grep -vE '^(account_code|account_name|player_id|player_name|player_name_chosen|stat\.|install_defaults|setup_browse_dir) ' \
    "$SETTINGS" | sed -e 's/^private_match_lan = .*/private_match_lan = 0/' \
    -e 's/^private_match_listed = .*/private_match_listed = 0/' -e 's/^private_match_upnp = .*/private_match_upnp = 0/' \
    > "$RUN/user/bf1943-settings.txt"
  # The map plays by the rotation's order (a map index a character); one map: that order is the map itself.
  PMX=${PM:-}
  case ",$PMX" in *,map=*) case ",$PMX" in *,rotation_order=*) ;; *) m=${PMX#*map=}; PMX="$PMX,rotation_order=${m%%,*},rotation=0";; esac;; esac
  for kv in $(echo "$PMX" | tr ',' ' '); do
    k=${kv%%=*}; v=${kv#*=}
    if grep -q "^private_match_$k = " "$RUN/user/bf1943-settings.txt"; then
      sed -i "s/^private_match_$k = .*/private_match_$k = $v/" "$RUN/user/bf1943-settings.txt"
    else echo "private_match_$k = $v" >> "$RUN/user/bf1943-settings.txt"; fi
  done
  [ -n "${PM:-}" ] && echo "match: $(grep -E '^private_match_(map|mode|event|bots|rotation|rotation_order) ' "$RUN/user/bf1943-settings.txt" | tr '
' ' ')"
  FC="45,pan,30"; [ -n "${NOFREECAM:-}" ] && FC=""
  # ICD: the Vulkan loader takes only that driver (an expansion before exec is no assignment, so it is exported here).
  [ -n "${ICD:-}" ] && export VK_DRIVER_FILES="$ICD"
  # NXRENV: more of the renderer's test switches for the game, NAME=value separated by colons (renderer-stability, 16 Dec
  # 2026: NXR_SSGI_NAN_TEST=2:NXR_NIGHT_LIGHTS_INF_TEST=2, the before of an A/B in one build).
  for kv in $(echo "${NXRENV:-}" | tr ':' ' '); do export "$kv"; echo "env $kv"; done
  python3 -I -u "$BIN/server/plasma.py" --seconds $((SECS + 150)) --log "$RUN/plasma.log" --host 127.0.0.1 \
    --theater-host 127.0.0.1 > "$RUN/plasma.out" 2>&1 &
  PL=$!
  sleep 2
  (cd "$RUN" && XDG_CACHE_HOME="$RUN/cache" SDL_AUDIO_DRIVER=dummy BF_AUTO_JOIN=1 BF_DEV_SCRIPTED=1 BF_DEV_NO_OPEN=1 \
    BF_LOOPBACK_ONLY=1 BF_BENCH_FREECAM="$FC" BF_BENCH_PAN_HEIGHT=1.7 BF_BENCH_TURN="${TURN:-}" NXR_FRAME_DUMP="$RUN/dump,80,1500,4,$EVERY" \
    NXR_NAN_CLIP="${NANCLIP:-}" NXR_AB_NAN_CLIP="${ABNAN:-}" NXR_FLOAT_PRESERVE="${FPRESERVE:-}" \
    NXR_INDEX_CLAMP="${ICLAMP:-}" NXR_ADDR_MASK="${ADDRMASK:-}" BF_BLEND_FINITE="${BLENDFIN:-}" \
    RADV_DEBUG="${RADVDEBUG:-}" \
    exec "$BIN/bf1943" --game_data_root="$GAME" --user_data_root="$RUN/user" --log_file="$RUN/user/bf1943.log" \
    --bf_update_feed=http://127.0.0.1:9/no-feed --bf_engine_d3d_path=true --native_x_renderer=true \
    --bf_online_host=127.0.0.1 --bf_master_volume=0 --bf_voice_volume=0 --bf_achievement_sound=false \
    --bf_discord_status=false --bf_share_pipelines=false --bf_pipelines_url=http://127.0.0.1:9/no-upload \
    --bf_report_endpoint=http://127.0.0.1:9/no-report --bf_dev_auto_host=true ${XARGS:-} > "$RUN/stdout.txt" 2>&1) &
  sleep "$SECS"
  echo "stopping $(date +%T)"
  # The game and the match server it started (both bf1943 with this run's folder): TERM, then KILL after 12 s.
  for p in $(pgrep -x bf1943); do grep -q "$RUN" /proc/$p/cmdline 2>/dev/null && kill -TERM "$p"; done
  for _ in $(seq 1 24); do
    left=0; for p in $(pgrep -x bf1943); do grep -q "$RUN" /proc/$p/cmdline 2>/dev/null && left=1; done
    [ $left = 0 ] && break; sleep 0.5
  done
  for p in $(pgrep -x bf1943); do grep -q "$RUN" /proc/$p/cmdline 2>/dev/null && kill -KILL "$p"; done
  kill $PL 2>/dev/null
  wait 2>/dev/null
  echo "dumped $(ls "$RUN/dump" | wc -l) frames; done $(date +%T)"
  ;;
*) echo "usage: render_check.sh start|chain|run <name or list>"; exit 1 ;;
esac
