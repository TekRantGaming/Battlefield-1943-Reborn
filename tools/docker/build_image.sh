#!/usr/bin/env bash
# The 1943 Reborn server's Docker image, a release download beside the others (since 0.4.8.12, 19 Dec 2026):
#
#   BF1943-Reborn-Server-<version>-docker.tar.gz   "docker load -i" it: image 1943-reborn-server:<version> (+ :latest)
#
# Made from the release's own Linux server archive (tools/linux/build_server.sh), after it, in WSL with Docker
# (Ubuntu-24.04: apt install docker.io docker-buildx). Then hand the file to tools/make_packages.ps1 with the other
# Linux downloads (-LinuxFiles), which copies it into the release folder and sums it.
#
#   bash tools/docker/build_image.sh <BF1943-Reborn-Server-<version>-linux.tar.gz> [options]
#     --sums <SHA256SUMS.txt>   check the archive against a release's sums first (an archive taken from a release)
#     --manifest <attest.json>  the archive's build check manifest (tools/build_manifest.py): its digest must be the
#                               image's
#     --game <folder or file>   also install this copy of the game into a test volume and run a server for 90 s with
#                               bots (LAN only, no network: never the main backend)
#     --out <folder>            where the image file goes (default: beside the archive)
#
# Every run checks that the image's program files (bin, server, python) are the archive's exactly (the main backend's
# build check, server/gmhost.py build_files), then a start with a fresh volume: the manager answers as user 1000, the
# health check passes, docker stop ends it cleanly. A version with -test gets no :latest tag.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
TAR="" SUMS="" MANIFEST="" GAME="" OUT=""
while [ $# -gt 0 ]; do
  case "$1" in
    --sums) SUMS="$2"; shift 2 ;;
    --manifest) MANIFEST="$2"; shift 2 ;;
    --game) GAME="$2"; shift 2 ;;
    --out) OUT="$2"; shift 2 ;;
    -*) echo "unknown option $1" >&2; exit 2 ;;
    *) TAR="$1"; shift ;;
  esac
done
[ -f "$TAR" ] || { echo "usage: build_image.sh <BF1943-Reborn-Server-<version>-linux.tar.gz> [--sums F] [--manifest F] [--game P] [--out D]" >&2; exit 2; }
command -v docker >/dev/null || { echo "no docker here (in WSL Ubuntu-24.04: apt install docker.io docker-buildx)" >&2; exit 1; }
NAME="$(basename "$TAR")"
VERSION="$(sed -n 's/^BF1943-Reborn-Server-\(.*\)-linux\.tar\.gz$/\1/p' <<<"$NAME")"
[ -n "$VERSION" ] || { echo "not a server archive name: $NAME" >&2; exit 1; }
OUT="${OUT:-$(dirname "$TAR")}"
IMAGE="1943-reborn-server"
FILE="$OUT/BF1943-Reborn-Server-$VERSION-docker.tar.gz"
WORK="$(mktemp -d)"
TEST="bf1943-docker-test-$$"
cleanup() {
  docker rm -f "$TEST" >/dev/null 2>&1 || true
  docker volume rm "$TEST" >/dev/null 2>&1 || true
  rm -rf "$WORK"
}
trap cleanup EXIT

echo "== $IMAGE $VERSION from $NAME"
if [ -n "$SUMS" ]; then
  want="$(awk -v n="$NAME" '{ sub(/\r$/, "") } $2 == n || $2 == "*" n {print tolower($1)}' "$SUMS")"
  got="$(sha256sum "$TAR" | cut -d' ' -f1)"
  [ -n "$want" ] || { echo "$SUMS has no line for $NAME" >&2; exit 1; }
  [ "$want" = "$got" ] || { echo "$NAME is not the release's ($got, sums say $want)" >&2; exit 1; }
  echo "   archive matches $(basename "$SUMS") ($got)"
fi

# The build context: this folder's files and the archive, as it is.
cp "$HERE/Dockerfile" "$HERE/entrypoint.sh" "$HERE/docker_setup.py" "$HERE/healthcheck.sh" "$HERE/compose.yaml" \
   "$HERE/README.txt" "$WORK/"
cp "$TAR" "$WORK/server.tar.gz"
REVISION="${BF_REVISION:-$(git -C "$HERE" rev-parse HEAD 2>/dev/null || true)}"
REFS=("$IMAGE:$VERSION")
case "$VERSION" in *-test*) ;; *) REFS+=("$IMAGE:latest") ;; esac
TAGS=()
for r in "${REFS[@]}"; do TAGS+=(-t "$r"); done
DOCKER_BUILDKIT=1 docker build --pull=false --provenance=false --build-arg "VERSION=$VERSION" --build-arg "REVISION=$REVISION" \
  --build-arg "CREATED=$(date -u +%Y-%m-%dT%H:%M:%SZ)" "${TAGS[@]}" "$WORK"

# The build check: the image's program files are the archive's (and the manifest's, when given).
mkdir "$WORK/unpacked"
tar -C "$WORK/unpacked" -xzf "$TAR"
DIGEST_PY='import sys; sys.path.insert(0, sys.argv[1] + "/server"); import gmhost; f = gmhost.build_files(sys.argv[1]); print(len(f), gmhost.build_digest(f))'
archive="$(python3 -I -c "$DIGEST_PY" "$WORK/unpacked/BF1943-Reborn-Server-$VERSION-linux")"
image="$(docker run --rm --entrypoint python3 "$IMAGE:$VERSION" -I -c "$DIGEST_PY" /opt/bf1943-reborn-server)"
[ "$archive" = "$image" ] || { echo "the image's program files differ from the archive's: $image, archive $archive" >&2; exit 1; }
echo "   build check digest: image = archive ($image files/digest)"
if [ -n "$MANIFEST" ]; then
  want="$(python3 -I -c 'import json, sys; print(json.load(open(sys.argv[1]))["digest"])' "$MANIFEST")"
  [ "${image#* }" = "$want" ] || { echo "the image's digest ${image#* } is not the manifest's $want" >&2; exit 1; }
  echo "   build check digest matches $(basename "$MANIFEST")"
fi

# A start on a fresh volume, with no network at all (never the main backend, no update feed).
echo "== start test"
docker volume create "$TEST" >/dev/null
GAME_ARGS=()
if [ -n "$GAME" ]; then GAME_ARGS=(-v "$(readlink -f "$GAME"):/import:ro" -e BF_GAME_PACKAGE=/import); fi
docker run -d --name "$TEST" --network none -v "$TEST:/data" -e BF_LAN_ONLY=1 -e BF_AUTO_UPDATE=0 \
  -e BF_SHARED_BOT_DATA=0 -e BF_BACKEND=127.0.0.1 -e BF_WEB_PASSWORD=build-test-only "${GAME_ARGS[@]}" \
  "$IMAGE:$VERSION" >/dev/null
for i in $(seq 1 60); do
  docker exec "$TEST" bf1943-server status >/dev/null 2>&1 && break
  sleep 2
done
docker exec "$TEST" bf1943-server status
user="$(docker exec "$TEST" sh -c 'stat -c %u:%g /data/server.json; ps -o user= -C python3 | sort -u | tr "\n" " "' 2>/dev/null || true)"
echo "   server.json owner and the manager's user: $user"
docker exec "$TEST" sh -c 'grep -q "\"upnp\": false" /data/server.json && grep -q "\"web_remote\": true" /data/server.json' ||
  { echo "the container's settings did not reach server.json" >&2; docker logs "$TEST" | tail -20; exit 1; }
if [ -n "$GAME" ]; then
  echo "   waiting for the game's install and a running server (up to 10 minutes)"
  for i in $(seq 1 120); do
    docker exec "$TEST" sh -c 'grep -qs "server ticks" /data/logs/server1/server.log' && break
    sleep 5
  done
  docker exec "$TEST" bf1943-server status
  docker exec "$TEST" sh -c 'ls /data/logs/server1/; grep -hs "server ticks\|BF bots: [0-9]* bots" /data/logs/server1/server.log | tail -4'
  docker exec "$TEST" sh -c 'grep -qs "server ticks" /data/logs/server1/server.log' || { echo "no server ticked" >&2; exit 1; }
fi
for i in $(seq 1 45); do
  [ "$(docker inspect -f '{{.State.Health.Status}}' "$TEST")" = healthy ] && break
  sleep 2
done
[ "$(docker inspect -f '{{.State.Health.Status}}' "$TEST")" = healthy ] || { echo "the health check did not pass" >&2; exit 1; }
echo "   health check: healthy"
start=$(date +%s)
docker stop -t 60 "$TEST" >/dev/null
code="$(docker inspect -f '{{.State.ExitCode}}' "$TEST")"
echo "   docker stop: exit code $code after $(( $(date +%s) - start )) s"
docker logs "$TEST" 2>&1 | tail -5
[ "$code" = 0 ] || { echo "the container did not stop cleanly (exit code $code)" >&2; exit 1; }

echo "== $FILE"
mkdir -p "$OUT"
docker save "${REFS[@]}" | gzip -9n > "$FILE.part"
mv "$FILE.part" "$FILE"
ls -l "$FILE"
sha256sum "$FILE"
