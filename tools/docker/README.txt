1943 Reborn server in Docker (github.com/TekRantGaming/Battlefield-1943-Reborn, docs/DOCKER.md)

The image is the release's Linux server archive, unchanged, on Ubuntu 24.04, run as a user of its own (1000:1000).
No game file is in it: you install your own copy of the game once, into the data volume.

  docker load -i BF1943-Reborn-Server-<version>-docker.tar.gz
  docker run --rm 1943-reborn-server cat /usr/local/lib/bf1943-docker/compose.yaml > compose.yaml
  (put your game in ./game and a page password in ./web_password.txt, as compose.yaml says)
  docker compose up -d
  docker compose logs -f

Or without Compose:

  docker run -d --name bf1943 --restart unless-stopped --stop-timeout 60 \
    -v bf1943-data:/data -v "$PWD/game:/import:ro" -e BF_GAME_PACKAGE=/import \
    -e BF_WEB_PASSWORD='choose one' -p 18280:18280/tcp -p 18300:18300/udp 1943-reborn-server

Commands inside the running container (the same as the Linux package's):

  docker exec bf1943 bf1943-server status
  docker exec bf1943 bf1943-server broadcast --text "Restart in 5 minutes"
  docker exec bf1943 bf1943-server install /import

/data holds server.json, the game's files, logs, bans, stats and updates: keep that volume. Each game server listens
on its own UDP port (18300 and on), the same number inside and outside the container: publish one port per server.
The manager page (TCP 18280) is reachable from outside only with a password (BF_WEB_PASSWORD or BF_WEB_PASSWORD_FILE).
LAN only mode (players sign in to this machine's own backend, not the main one) needs --network host instead of the
-p ports: behind Docker's own network that backend would hand players the container's private address.
Settings from the environment (every start): BF_WEB_PASSWORD(_FILE), BF_WEB_REMOTE, BF_UPNP, BF_AUTO_UPDATE,
BF_LAN_ONLY, BF_SHARED_BOT_DATA, BF_PUBLIC_ADDRESS, BF_REGION; BF_SERVER_NAME on the first start only; PUID/PGID.

Updates: the manager updates itself into /data/program as every package does (BF_AUTO_UPDATE=0 turns that off). A
newer image, loaded and started on the same volume, takes over from there.
