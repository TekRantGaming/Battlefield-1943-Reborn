#!/bin/sh
# 1943 Reborn server container: healthy while the server manager answers its own command line (bf1943-server status).
# Run as the owner of /data, so the check never leaves a file there that the manager could not write.
DATA="${BF_SERVER_DATA:-/data}"
if [ "$(id -u)" = 0 ]; then
  exec setpriv --reuid="$(stat -c %u "$DATA")" --regid="$(stat -c %g "$DATA")" --clear-groups -- \
    /usr/local/bin/bf1943-server status
fi
exec /usr/local/bin/bf1943-server status
