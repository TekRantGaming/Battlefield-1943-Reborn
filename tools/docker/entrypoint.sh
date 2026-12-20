#!/bin/sh
# 1943 Reborn server container: process 1's child (tini starts it). Gives the /data volume to the server's user, writes
# the container's settings into server.json (docker_setup.py), installs the game from BF_GAME_PACKAGE once if asked,
# then becomes the server manager (bf1943-server run --no-browser) as that user. The manager stops its servers on
# SIGTERM (docker stop): give it the time (stop_grace_period: 60s in compose.yaml).
#
#   (no arguments) or run ...      the manager, as the server's user
#   status, install <path>, ...    any other bf1943-server command, as the server's user
#   sh, bash, or another program   that program as it is (debugging)
#
# PUID / PGID (default 1000): the user and group the servers run as, and own /data. Started with --user, the container
# runs as that user instead and leaves /data's owner alone.
set -eu
LIB=/usr/local/lib/bf1943-docker
DATA="${BF_SERVER_DATA:-/data}"
PUID="${PUID:-1000}"
PGID="${PGID:-1000}"

if [ "$#" -eq 0 ]; then set -- run --no-browser; fi
if [ "$1" = bf1943-server ]; then shift; [ "$#" -gt 0 ] || set -- run --no-browser; fi
# A word that is no program here is one of the manager's commands (bf1943-server --help lists them).
case "$1" in
  -*) ;;
  *) if command -v "$1" >/dev/null 2>&1; then exec "$@"; fi ;;
esac

# As root: the volume to the server's user (all of it the first time, or when a host folder mounted there belongs to
# someone else), then every later step as that user.
if [ "$(id -u)" = 0 ]; then
  mkdir -p "$DATA"
  if [ "$(stat -c %u "$DATA")" != "$PUID" ] || [ "$(stat -c %g "$DATA")" != "$PGID" ]; then
    echo "bf1943-docker: giving $DATA to user $PUID:$PGID"
    chown -R "$PUID:$PGID" "$DATA"
  fi
  AS="setpriv --reuid=$PUID --regid=$PGID --clear-groups --"
else
  AS=""
fi

if [ "$1" = run ]; then
  # BF_WEB_PASSWORD goes into server.json as a hash; it is not left in the environment the servers inherit.
  $AS python3 -I "$LIB/docker_setup.py"
  unset BF_WEB_PASSWORD
  if [ -n "${BF_GAME_PACKAGE:-}" ] && [ ! -f "$DATA/game/default.xex" ]; then
    # Once the manager answers: the game's files from the host's own copy (a folder or a package file mounted into
    # the container, read only is enough). Started apart (a double fork), so tini, not the manager, collects it.
    ( (
      i=0
      while [ "$i" -lt 150 ] && ! $AS bf1943-server status >/dev/null 2>&1; do sleep 2; i=$((i + 1)); done
      if [ ! -f "$DATA/game/default.xex" ]; then
        echo "bf1943-docker: installing the game from $BF_GAME_PACKAGE (once; it stays in $DATA/game)"
        $AS bf1943-server install "$BF_GAME_PACKAGE" && $AS bf1943-server start >/dev/null 2>&1 || true
      fi
    ) & )
  fi
fi

exec $AS /usr/local/bin/bf1943-server "$@"
