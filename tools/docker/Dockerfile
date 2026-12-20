# 1943 Reborn community server, as a container image (first shipped with 0.4.8.12, 19 Dec 2026).
#
# The image is the release's own Linux server archive, BF1943-Reborn-Server-<version>-linux.tar.gz, unpacked
# unchanged into /opt/bf1943-reborn-server. The main backend lists a community server only when its program files
# (bin, server, python) are those of an official package (server/gmhost.py build_files, tools/build_manifest.py), so
# nothing in those folders is added, removed or edited here: everything container specific lives in
# /usr/local/lib/bf1943-docker. tools/docker/build_image.sh checks the digest of the image's files against the archive's.
#
# No game file is in the image: the host brings their own copy of the game and installs it once into the /data volume
# (BF_GAME_PACKAGE, or "bf1943-server install" in the container). Build with tools/docker/build_image.sh, which checks
# the archive against the release's SHA256SUMS.txt first; docs/DOCKER.md says how to run it.

# Ubuntu 24.04 (glibc 2.39, Python 3.12): the server program needs glibc 2.35 or newer and Python 3.9 or newer.
# Pinned by digest so a release's image is rebuilt from the same base. A newer base (security updates): docker pull
# ubuntu:24.04, docker image inspect -f "{{index .RepoDigests 0}}" ubuntu:24.04, that digest here, then build again.
ARG BASE=ubuntu:24.04@sha256:b70dd3c4c01054b2d52f59986b17a9b070612a0a8eee1bc8a8dde885bd120e18

# The release archive, unpacked by ADD (the build context's server.tar.gz is the release file itself), in a stage of its
# own: the final image takes the folder in one layer (renaming it or changing its owner there would store it twice).
FROM ${BASE} AS program
ARG VERSION
ADD server.tar.gz /stage/
RUN mv /stage/BF1943-Reborn-Server-${VERSION}-linux /stage/bf1943-reborn-server \
 && test "$(cat /stage/bf1943-reborn-server/version.txt)" = "${VERSION}" \
 && chmod -R u+rwX,go+rX,go-w /stage/bf1943-reborn-server

FROM ${BASE}
ARG VERSION
ARG REVISION=""
ARG CREATED=""

# python3: the server manager, the game host and the LAN backend (server/*.py). ca-certificates: the update feed and
# the shared bot data over HTTPS. tini: process 1, which passes signals on and reaps what the servers leave behind.
RUN apt-get update \
 && apt-get install -y --no-install-recommends python3 ca-certificates tini \
 && rm -rf /var/lib/apt/lists/* \
 && (userdel --remove ubuntu 2>/dev/null || true) \
 && groupadd --gid 1000 bf1943 \
 && useradd --uid 1000 --gid 1000 --home-dir /home/bf1943 --create-home --shell /usr/sbin/nologin bf1943 \
 && mkdir -p /data && chown 1000:1000 /data \
 && ln -s /opt/bf1943-reborn-server/bf1943-server /usr/local/bin/bf1943-server

# Owned by root and not writable by the server's user: the manager then installs updates into /data/program
# (manager.py update_target) and hands over to them at each start while they are newer than the image (newer_program).
COPY --from=program --chown=0:0 /stage/bf1943-reborn-server /opt/bf1943-reborn-server

COPY --chmod=755 entrypoint.sh healthcheck.sh /usr/local/lib/bf1943-docker/
COPY --chmod=644 docker_setup.py compose.yaml README.txt /usr/local/lib/bf1943-docker/

# BF_SERVER_DATA: server.json, the game's files, logs, bans, stats and updates, all in the one volume.
# PYTHONDONTWRITEBYTECODE: no __pycache__ attempts in the read-only program folder.
ENV BF_SERVER_DATA=/data \
    BF_SERVER_NO_BROWSER=1 \
    PYTHONDONTWRITEBYTECODE=1 \
    PYTHONUNBUFFERED=1 \
    HOME=/home/bf1943 \
    LANG=C.UTF-8

VOLUME ["/data"]
WORKDIR /data

# 18280/tcp: the manager's page (reachable from outside the container only with a password, BF_WEB_PASSWORD).
# 18300/udp and on: one port per game server, the same number inside and outside the container.
# 18241, 18246, 18250/tcp: this host's own backend, only in LAN only mode. 18290/tcp: the public stats page, when on.
EXPOSE 18280/tcp 18300/udp

# The manager stops its servers on SIGTERM (manager.py: signal handlers); a busy server needs some seconds.
STOPSIGNAL SIGTERM
HEALTHCHECK --interval=60s --timeout=20s --start-period=120s --retries=3 \
    CMD ["/usr/local/lib/bf1943-docker/healthcheck.sh"]

ENTRYPOINT ["/usr/bin/tini", "--", "/usr/local/lib/bf1943-docker/entrypoint.sh"]
CMD ["run", "--no-browser"]

LABEL org.opencontainers.image.title="1943 Reborn Server" \
      org.opencontainers.image.description="Community dedicated server for 1943 Reborn (game files not included: bring your own copy)" \
      org.opencontainers.image.version="${VERSION}" \
      org.opencontainers.image.revision="${REVISION}" \
      org.opencontainers.image.created="${CREATED}" \
      org.opencontainers.image.source="https://github.com/TekRantGaming/Battlefield-1943-Reborn" \
      org.opencontainers.image.url="https://github.com/TekRantGaming/Battlefield-1943-Reborn/releases/tag/v${VERSION}" \
      org.opencontainers.image.vendor="TekRantGaming" \
      org.opencontainers.image.licenses="GPL-3.0-only"
