Battlefield 1943 Reborn Server {version} for Docker
github.com/TekRantGaming/Battlefield-1943-Reborn

A fan project: not made, endorsed or supported by Electronic Arts or DICE. No game files are included.

The image holds the Linux server package on Ubuntu 24.04. It runs as a user of its own (1000:1000).
You need your own Battlefield 1943 (Xbox 360) package. It is installed once, into the data volume.

START

  docker load -i BF1943-Reborn-Server-{version}-docker.tar.gz
  docker run --rm 1943-reborn-server cat /usr/local/lib/bf1943-docker/compose.yaml > compose.yaml

Put your game into ./game and a password for the manager's page into ./web_password.txt. Then:

  docker compose up -d
  docker compose logs -f

The page is http://<this machine>:18280/. Without Compose:

  docker run -d --name bf1943-reborn-server --restart unless-stopped --stop-timeout 60 \
    -v bf1943-data:/data -v "$PWD/game:/import:ro" -e BF_GAME_PACKAGE=/import \
    -e BF_WEB_PASSWORD='choose one' -p 18280:18280/tcp -p 18300:18300/udp 1943-reborn-server

/data holds server.json, the game, the logs, bans, stats and updates. Keep that volume. Each server has its own UDP
port, the same number inside and outside. Publish one port for each server: 18300, 18301 and so on.

YOUR OWN server.json

  docker cp server.json bf1943-reborn-server:/data/server.json
  docker exec bf1943-reborn-server bf1943-server check
  docker restart -t 60 bf1943-reborn-server

The examples are in the image too:

  docker exec bf1943-reborn-server cat /opt/bf1943-reborn-server/examples/every-mode.json > server.json

COMMANDS

  docker exec bf1943-reborn-server bf1943-server status
  docker exec bf1943-reborn-server bf1943-server settings
  docker exec bf1943-reborn-server bf1943-server broadcast --text "Restart in 5 minutes"
  docker exec bf1943-reborn-server bf1943-server install /import

SETTINGS FROM THE ENVIRONMENT, at every start

  BF_WEB_PASSWORD or BF_WEB_PASSWORD_FILE    the page's password. Without one the page is inside the container only
  BF_WEB_REMOTE, BF_UPNP, BF_AUTO_UPDATE, BF_LAN_ONLY, BF_SHARED_BOT_DATA    1 or 0
  BF_PUBLIC_ADDRESS, BF_REGION
  BF_SERVER_NAME                             the first server's name, at the very first start only
  PUID, PGID                                 the user and group that own the data

LAN only needs --network host in place of the -p ports. Behind Docker's own network the players would get an address
that they cannot reach.

