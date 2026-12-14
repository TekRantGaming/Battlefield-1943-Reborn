#!/usr/bin/env bash
# opt-server (worktree F:\1943 Reborn\Recomp\opt-server\wt): the Linux server, built for Linux in /srv/jammy (own root /root/bf-linux-opts), then the
# AppImage. Run as root in WSL's Ubuntu-24.04:  bash bfos_linux.sh [build|appimage|all]
set -euo pipefail
V="${V:-0.4.8.10-opts}"
J=/srv/jammy
SRC="/mnt/f/1943 Reborn/Recomp/opt-server/wt"
T="$SRC/tools/linux"
TOOL=/root/tools/appimagetool-1.9.1-x86_64.AppImage
WHAT="${1:-all}"
mountpoint -q "$J/proc" || mount -t proc proc "$J/proc"
for d in /dev /dev/pts /sys /mnt/f; do mountpoint -q "$J$d" || { mkdir -p "$J$d"; mount --bind "$d" "$J$d"; }; done
inside() {
  chroot "$J" /usr/bin/env -i HOME=/root PATH=/root/.cargo/bin:/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin \
    DEBIAN_FRONTEND=noninteractive LANG=C.UTF-8 "$@"
}
if [ "$WHAT" = build ] || [ "$WHAT" = all ]; then
  # WeatherSphere's Rust core (pull request 153) is built by cargo inside the game's build.
  inside bash -c '[ -x /root/.cargo/bin/cargo ] || { apt-get install -y -qq curl > /dev/null &&
    curl -sSf https://sh.rustup.rs | sh -s -- -y -q --profile minimal --default-toolchain stable > /dev/null; }
    /root/.cargo/bin/cargo --version'
  cp "$T/build_linux.sh" "$J/root/build_linux_opts.sh"
  inside env CARGO_TARGET_X86_64_UNKNOWN_LINUX_GNU_LINKER=clang-20 CC=clang-20 CXX=clang++-20 BF_VERSION="$V" BF_LINUX_ROOT=/root/bf-linux-opts BF_LINUX_MAIN="$SRC" BF_LINUX_SOURCE="$SRC" BF_JOBS="${BF_JOBS:-10}" \
    nice -n 10 bash /root/build_linux_opts.sh all Release > /root/build-opts.log 2>&1 ||
    { echo "BUILD FAILED"; grep -E "error:|error\[|FAILED|undefined" /root/build-opts.log | head -30; tail -15 /root/build-opts.log; exit 1; }
  tail -4 /root/build-opts.log
fi
if [ "$WHAT" = appimage ] || [ "$WHAT" = all ]; then
  [ -s "$TOOL" ] || { mkdir -p /root/tools && wget -q -O "$TOOL" \
    https://github.com/AppImage/appimagetool/releases/download/1.9.1/appimagetool-x86_64.AppImage && chmod +x "$TOOL"; }
  # build_in_ubuntu2204.sh's appimage step is tied to /root/bf-linux (the main session's root): call
  # build_appimage.sh with this run's own root instead (the same environment that step gives it).
  mkdir -p /root/dist-opts
  BF_ONLINE_HOST="${BF_ONLINE_HOST:-127.0.0.1}" BF_LICENCES="$SRC/bf/licences" BF_LINUX_SOURCE="$SRC" BF_LINUX_MAIN="$SRC" \
    BF_APPIMAGETOOL="$TOOL" BF_LINUX_ROOT="$J/root/bf-linux-opts" \
    BF_APPIMAGE_RUNTIME="${BF_APPIMAGE_RUNTIME:-$HOME/bf-linux/runtime-x86_64}" \
    BF_CXX_LIB_DIR="$J/usr/lib/x86_64-linux-gnu" bash "$T/build_appimage.sh" "$V" Release /root/dist-opts 2>&1 | tail -25
  objdump -d "$J/root/bf-linux-opts/AppDir-linux-amd64-release/usr/bin/librexbase.so" | grep -c 0xc0686611 |
    awk '{ if ($1 > 0) print "fast path check: PROCMAP_QUERY present (" $1 ")"; else { print "FAST PATH CHECK FAILED"; exit 1 } }'
  ls -la /root/dist-opts
fi
