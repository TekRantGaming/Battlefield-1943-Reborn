# The server in Docker

> The packaging scripts that this page names (`make_packages.ps1`, `build_server.sh`) are at the tag `v0.4.8.14`.

From 0.4.8.12 every release has a Docker image of the community server beside the other downloads:
`BF1943-Reborn-Server-<version>-docker.tar.gz`. It is the release's Linux server archive
(`BF1943-Reborn-Server-<version>-linux.tar.gz`) unpacked unchanged on Ubuntu 24.04, with a small start script around
it. Everything in [SERVER.md](SERVER.md) applies to it: the same manager, page, commands, settings and updates.

**No game files are in the image.** You install your own copy of Battlefield 1943 for Xbox 360 once, into the data
volume, as with every other server package.

## Start it

Needs Docker on a 64 bit x86 Linux machine (or Docker Desktop with WSL 2 on Windows), with Docker Compose for the
steps below.

```
docker load -i BF1943-Reborn-Server-<version>-docker.tar.gz
docker run --rm 1943-reborn-server cat /usr/local/lib/bf1943-docker/compose.yaml > compose.yaml
```

1. Put your copy of the game in a folder called `game` beside `compose.yaml`: the unpacked game folder, or the
   package file itself (the single file in `5841097E\000D0000` on your console's storage). For a package file, set
   `BF_GAME_PACKAGE` in `compose.yaml` to `/import/<its file name>`.
2. Write a password for the manager's page into `web_password.txt` beside `compose.yaml` (one line).
3. `docker compose up -d`. The first start installs the game into the data volume (a minute or two), then starts the
   server. `docker compose logs -f` shows what it does.
4. Open `http://<this machine>:18280/` and sign in with that password: name your servers, pick the region, maps and
   the rest as in [SERVER.md](SERVER.md#set-it-up).

Without Compose:

```
docker run -d --name bf1943 --restart unless-stopped --stop-timeout 60 \
  -v bf1943-data:/data -v "$PWD/game:/import:ro" -e BF_GAME_PACKAGE=/import \
  -e BF_WEB_PASSWORD='choose one' -p 18280:18280/tcp -p 18300:18300/udp 1943-reborn-server
```

## Ports

- **UDP 18300 and up**, one per game server: publish each with the same number inside and outside the container
  (`18300:18300/udp`, `18301:18301/udp`...), because the server tells the main backend its own port. Open them in the
  firewall and forward them on your router, as for any server.
- **TCP 18280**, the manager's page. It answers from outside the container only when a page password is set (otherwise
  it stays inside, and the command line below still works).
- **TCP 18290**, the public stats page, only when you turn it on.

The container cannot reach your router's UPnP from Docker's own network, so UPnP is off in it: forward the ports by
hand.

## LAN only mode

LAN only mode (your servers on this machine's own backend instead of the main one: LAN parties, players joining by
Direct connect) needs the host's network: `network_mode: host` in `compose.yaml` (take out its `ports:`) or
`--network host`, with `BF_LAN_ONLY: "1"`. That backend tells each player the address the player reached it on, and
behind Docker's own network that is the container's private address, which no player can reach. With the host's
network, UPnP works again (`BF_UPNP: "1"`) and so do the TCP ports 18241, 18246 and 18250 the own backend uses.

## Commands

The Linux package's command line works inside the running container:

```
docker exec bf1943-reborn-server bf1943-server status
docker exec bf1943-reborn-server bf1943-server broadcast --text "Restart in 5 minutes"
docker exec bf1943-reborn-server bf1943-server restart 1
docker exec bf1943-reborn-server bf1943-server install /import
```

`docker stop` (and `docker compose down`) stops the servers cleanly: give it up to 60 seconds
(`stop_grace_period: 60s`, `--stop-timeout 60`).

## Settings from the environment

The page changes everything, and the settings are kept in `/data/server.json`. These variables, when set, win at each
start of the container:

| Variable | What it does |
|---|---|
| `BF_WEB_PASSWORD_FILE` or `BF_WEB_PASSWORD` | The page's password (a Docker secret file is better than a plain variable). Kept only as a salted hash, as the page's own Password setting does. With one, the page answers from outside the container. |
| `BF_WEB_REMOTE` | `0` keeps the page inside the container even with a password. |
| `BF_GAME_PACKAGE` | The game to install on the first start: a folder or a package file inside the container (mount it read only). Not needed once `/data/game` has it. |
| `BF_SERVER_NAME` | The first server's name, on the very first start only. |
| `BF_REGION` | The region players see: `us-east`, `us-central`, `us-west`, `ca`, `br`, `eu-central`, `gb`, `de`, `fr`, `nl`, `pl`, `se`, `au`, `sg`, `jp` and the others the page lists. |
| `BF_PUBLIC_ADDRESS` | The public address, when the machine cannot tell it. |
| `BF_AUTO_UPDATE` | `0`: no updates inside the container (see below). |
| `BF_LAN_ONLY`, `BF_UPNP`, `BF_SHARED_BOT_DATA` | `1` or `0`, as on the page. |
| `PUID`, `PGID` | The user and group the servers run as and that own `/data` (1000 and 1000). |

## Updates

The manager updates itself from GitHub's latest release as every server package does: the new Linux server archive
goes into `/data/program`, checked against the release's `SHA256SUMS.txt`, and every later start of the container hands
over to it while it is newer than the image. So a container keeps up with the servers' version gate by itself, and
your settings, bans and stats stay in the volume.

To move to a new image instead, `docker load` the new release's file and `docker compose up -d`: the same volume, and
the image takes over again (an older update in `/data/program` is then ignored). With `BF_AUTO_UPDATE: "0"` only new
images update the server: load each one as soon as it is out, because players on the new version cannot join an older
server.

## What is in the image

- `/opt/bf1943-reborn-server`: the release's Linux server archive, file for file. The main backend lists a community
  server only when its program files (`bin`, `server`, `python`) are those of an official package, so nothing there is
  changed; the image's build checks their digest against the archive's.
- `/usr/local/lib/bf1943-docker`: the start script (`entrypoint.sh`), the settings step (`docker_setup.py`), the health
  check, `compose.yaml` and a short `README.txt`.
- Ubuntu 24.04 with Python 3, the CA certificates and `tini` (process 1). The servers run as user 1000, never as root;
  the program folder belongs to root and cannot be written.
- `/data` (a volume): `server.json`, the installed game, logs, bans, stats, updates.
- Labels: the version, the source and the licence (`GPL-3.0-only`). x86_64 (`linux/amd64`) only, as the server program.

Health: `docker ps` shows `healthy` while the manager answers `bf1943-server status`.

## For developers: how the image is built and released

The files are in `tools/docker/`: `Dockerfile`, `entrypoint.sh`, `docker_setup.py`, `healthcheck.sh`, `compose.yaml`,
`README.txt` and `build_image.sh`. They keep Unix line ends in every checkout (`.gitattributes`).

At a release, after `tools/linux/build_server.sh` has made the Linux server archive, in WSL (Ubuntu 24.04 with
`apt install docker.io docker-buildx docker-compose-v2`):

```
bash tools/docker/build_image.sh <dist>/BF1943-Reborn-Server-<version>-linux.tar.gz \
  --manifest <the archive's build check manifest, tools/build_manifest.py> --game <a copy of the game>
```

It builds `1943-reborn-server:<version>` (and `:latest`, never for a `-test` version) from that archive, then:

1. checks that the image's program files have the archive's digest (and the manifest's, with `--manifest`);
2. starts it on a fresh volume with no network at all (LAN only, never the main backend): the manager answers as user
   1000, the container's settings reach `server.json`;
3. with `--game`: installs the game from that copy and waits for the server's ticks (`BF server ticks` in its log);
4. waits for the health check, then `docker stop`, which must end with exit code 0;
5. saves `BF1943-Reborn-Server-<version>-docker.tar.gz` beside the archive (`docker save | gzip`).

Then the file goes to `tools\make_packages.ps1` with the other Linux downloads (`-LinuxFiles`), which copies it into
the release folder and lists it in `SHA256SUMS.txt`. `make_packages.ps1` refuses a release with a Linux server archive
and no Docker image (`-NoDocker` only when the owner says a release goes without one). With an archive taken from a
published release instead, `--sums <that release's SHA256SUMS.txt>` checks it first.

Traps:

- The image's name must never end with `-linux.tar.gz`: a running Linux manager updates from the release file named
  `BF1943-Reborn-Server-*-linux.tar.gz` (`manager.py asset_name`).
- Nothing may be added to `bin`, `server` or `python` in the image, or its servers fail the main backend's build check
  and are not listed. Container things go in `/usr/local/lib/bf1943-docker`.
- The base image is pinned by digest in the `Dockerfile`. Move the pin for security updates (the comment there says
  how) and build again; the program files, and so the build check, do not change.
- The program is copied in from a build stage: renaming or changing the owner of the unpacked folder in the final image
  stores all of it twice (223 MB instead of 133 MB for 0.4.8.12).
- In WSL the distro stops when nothing from Windows is attached to it, and its containers with it: a long test keeps a
  `wsl.exe -d Ubuntu-24.04 -- sleep` running.

Tested for 0.4.8.12: the build check digest equals the release manifest's; install from a game folder, Wake Island at
60 ticks; health check, clean stop; restart of a stopped container brings its server back; the Compose steps above;
the released Windows game joined the container's server (host network, LAN only) and reached the deploy screen;
UDP to the game port through Docker's published port (bridge network) answered from the same address and port.
Not tested: a container registered with the main backend (only official test servers may register there), so
listing through the bridge network rests on the same port path the UDP test shows.
