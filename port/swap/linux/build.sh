#!/usr/bin/env bash
# Swap harness, Linux (task T-0010): the private copy of Reborn (local/reborn) built in WSL with our functions linked
# in, the Linux form of `swap.py build`. Run it in WSL (wsl -d Ubuntu-24.04, clang 20, lld 20, CMake, Ninja):
#
#   wsl -d Ubuntu-24.04 --exec bash "<checkout, as WSL names it>/port/swap/linux/build.sh" sdk|game|all
#
# First, on Windows: python -I port/swap/swap.py prepare --platform linux [--set pass]. That writes the ELF objects,
# the glue and the cmake fragment build/swap/linux/swap.cmake with WSL paths.
#
# Other build folders (task T-0164). `game` builds the folder bf-swap with the swap fragment and no other cache
# option, as before. A caller may name another folder and give more cache options:
#
#   BF_BUILD_DIR      the build folder in the image (letters, digits, dot, dash, underscore), bf-swap by default
#   BF_CMAKE_ARGS     more cache options, split at spaces, given at every configure of that folder
#   BF_SWAP_FRAGMENT  the cmake fragment, build/swap/linux/swap.cmake of the checkout by default
#
# A cache option stays in a folder's cache once given, so options of another build go to another folder, never to
# bf-swap.
#
# Where: every file this writes is under local/linux of the main checkout (BF_LOCAL). A build on /mnt/f itself is
# far too slow (the SDK configure alone ran over 30 minutes without ending), and Reborn's own
# tools/linux/build_linux.sh builds in ~/bf-linux, which belongs to TekRantGaming's Reborn work. So the build runs in
# an ext4 file system kept in one file, local/linux/work.ext4, mounted at local/linux/mnt inside a mount namespace of
# this script only: nothing else on the system sees the mount, and it goes when the script ends. The sources are
# copied into it as build_linux.sh copies them (rsync, times kept, so a second build recompiles only what changed).
# Logs: local/linux/*.log.
#
# Nothing is fetched: FETCHCONTENT_FULLY_DISCONNECTED, and the two fetched sources of the first Windows configure
# (local/reborn-deps) are given as source folders. The copy's DiligentCore is patched already and its CMakeLists
# skips the patch step (scripts/coverage/setup.py).
set -euo pipefail
WHAT="${1:-all}"
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CHECKOUT="$(cd "$HERE/../../.." && pwd)"
LOCAL="${BF_LOCAL:-$(python3 -I -B -c 'import sys; sys.path.insert(0, sys.argv[1]); import bflib; print(bflib.local_dir())' "$CHECKOUT/scripts")}"
OUT="$LOCAL/linux"
IMG="$OUT/work.ext4"
MNT="$OUT/mnt"

# One build of an image at a time, and no match while it builds: both mount the one ext4 file system, and two
# mounts that write would break it (docs/swap-linux.md). The lock is a file in WSL's /tmp named by the image's
# path. match.sh takes it shared, a build takes it alone. Its descriptor goes on into the namespace with exec.
image_lock() { echo "/tmp/bf1943-image-$(readlink -f "$1" | md5sum | cut -c1-16).lock"; }

if [ -z "${BF_BUILD_INSIDE:-}" ]; then
  mkdir -p "$MNT"
  # The file must be sparse, so that only what the build writes takes room on F:. A file made larger from WSL
  # (truncate on /mnt/f) is not sparse on NTFS and takes its whole size at once, so swap.py linux-image makes it on
  # Windows (fsutil sparse setflag, then fsutil file seteof).
  [ -f "$IMG" ] || { echo "no $IMG: run python -I port/swap/swap.py linux-image on Windows first" >&2; exit 1; }
  exec 8>>"$(image_lock "$IMG")"
  flock -w 14400 8 || { echo "image: another build or match kept $IMG; not started" >&2; exit 1; }
  if ! dumpe2fs -h "$IMG" > /dev/null 2>&1; then
    mkfs.ext4 -q -F -E lazy_itable_init=1,lazy_journal_init=1,nodiscard "$IMG"
  fi
  exec env BF_BUILD_INSIDE=1 unshare --mount --propagation private -- bash -c \
    'mount -o loop "$0" "$1" && exec bash "$2" "$3"' "$IMG" "$MNT" "${BASH_SOURCE[0]}" "$WHAT"
fi

COPY="$LOCAL/reborn"
DEPS="$LOCAL/reborn-deps/bf-dev"
SRC="$MNT/src"
FRAG="${BF_SWAP_FRAGMENT:-$CHECKOUT/build/swap/linux/swap.cmake}"
BUILD_DIR="${BF_BUILD_DIR:-bf-swap}"
read -r -a EXTRA <<< "${BF_CMAKE_ARGS:-}"
case "$BUILD_DIR" in
  ''|.*|*[!A-Za-z0-9._-]*) echo "BF_BUILD_DIR is not a folder name: '$BUILD_DIR'" >&2; exit 2 ;;
esac
# The logs of bf-swap keep their names. Another folder's logs carry its name.
GAME_LOG=game
[ "$BUILD_DIR" = bf-swap ] || GAME_LOG="game-$BUILD_DIR"
JOBS="${BF_JOBS:-12}"
mkdir -p "$MNT/home" "$MNT/tmp" "$SRC/bf" "$SRC/sdk"
export HOME="$MNT/home" TMPDIR="$MNT/tmp"
T0=$(date +%s)
step() { echo "== [$(( $(date +%s) - T0 )) s] $*"; }

[ -f "$COPY/bf/CMakeLists.txt" ] || { echo "no copy at $COPY: run scripts/coverage/setup.py on Windows first" >&2; exit 1; }

sync_sources() {
  step "sources into $SRC"
  rsync -rlpDt --delete --exclude /out --exclude /generated --exclude /third_party --exclude /assets \
    --exclude /CMakeUserPresets.json "$COPY/bf/" "$SRC/bf/"
  rsync -rlpDt --delete "$COPY/bf/generated/" "$SRC/bf/generated/"
  rsync -rlpDt --delete "$COPY/bf/assets/" "$SRC/bf/assets/"
  rsync -rlpDt --delete --exclude .git "$COPY/bf/third_party/" "$SRC/bf/third_party/"
  rsync -rlpDt --delete --exclude /out "$COPY/sdk/src-bf/" "$SRC/sdk/src-bf/"
}

# SDK 0.11 and later (Reborn 0.4.8.7 is on 0.12): the game's CMakeLists adds the SDK copy with add_subdirectory
# (REXSDK_DIR, by default ../sdk/src-bf, which is $SRC/sdk/src-bf here) and builds its libraries beside the program.
# Then there is no SDK to build or install on its own, as in Reborn's tools/linux/build_linux.sh (task T-0234).
sdk_in_game() { grep -q 'add_subdirectory("${REXSDK_DIR}"' "$COPY/bf/CMakeLists.txt"; }

build_sdk() {
  local S="$SRC/sdk/src-bf" B="$MNT/sdk-build"
  if sdk_in_game; then
    step "SDK: built with the game (REXSDK_DIR)"
    return 0
  fi
  step "SDK configure ($B)"
  if [ ! -f "$B/CMakeCache.txt" ]; then
    (cd "$S" && cmake --preset linux-amd64 -B "$B" -DCMAKE_C_COMPILER=clang-20 -DCMAKE_CXX_COMPILER=clang++-20 \
       -DCMAKE_INSTALL_PREFIX="$MNT/sdk" -DREXGLUE_USE_VULKAN=ON -DREXGLUE_BUILD_TESTS=OFF \
       -DBF_NATIVE_RENDERER_DIR="$SRC/bf/native-renderer" -DFETCHCONTENT_FULLY_DISCONNECTED=ON \
       -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF) > "$OUT/sdk-configure.log" 2>&1 ||
      { tail -40 "$OUT/sdk-configure.log"; exit 1; }
  fi
  step "SDK build ($JOBS jobs)"
  cmake --build "$B" --config Release -j "$JOBS" > "$OUT/sdk-build.log" 2>&1 ||
    { grep -E "error:|FAILED" "$OUT/sdk-build.log" | head -40; exit 1; }
  cmake --install "$B" --config Release > "$OUT/sdk-install.log" 2>&1 || { tail -20 "$OUT/sdk-install.log"; exit 1; }
  ls "$MNT/sdk/lib" | grep -E "\.so" || true
}

build_game() {
  local B="$MNT/$BUILD_DIR" CLOG="$OUT/$GAME_LOG-configure.log" BLOG="$OUT/$GAME_LOG-build.log"
  [ -f "$FRAG" ] || { echo "no fragment $FRAG: run swap.py prepare --platform linux on Windows first" >&2; exit 1; }
  step "game configure ($B, fragment $FRAG${EXTRA[*]:+, ${EXTRA[*]}})"
  local SDK_ARGS=(-DCMAKE_PREFIX_PATH="$MNT/sdk" -Drexglue_DIR="$MNT/sdk/lib/cmake/rexglue")
  if sdk_in_game; then SDK_ARGS=(); fi
  if [ ! -f "$B/CMakeCache.txt" ]; then
    (cd "$SRC/bf" && cmake --preset linux-amd64-relwithdebinfo -B "$B" -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF \
       ${SDK_ARGS[@]+"${SDK_ARGS[@]}"} -DBF_DEV_TOOLS=ON \
       -DFETCHCONTENT_FULLY_DISCONNECTED=ON "-DFETCHCONTENT_SOURCE_DIR_ABSEIL-CPP=$DEPS/abseil-cpp-src" \
       "-DFETCHCONTENT_SOURCE_DIR_DLSS-HEADERS=$DEPS/dlss-headers-src" -DBF_SWAP_CMAKE="$FRAG" "${EXTRA[@]}") \
       > "$CLOG" 2>&1 || { tail -40 "$CLOG"; exit 1; }
  else
    # The fragment may name other objects now (another prepare): configure again with it.
    cmake "$B" -DBF_SWAP_CMAKE="$FRAG" "${EXTRA[@]}" >> "$CLOG" 2>&1 || { tail -20 "$CLOG"; exit 1; }
  fi
  step "game build ($JOBS jobs)"
  cmake --build "$B" -j "$JOBS" > "$BLOG" 2>&1 ||
    { grep -E "error:|FAILED|undefined reference|undefined symbol" "$BLOG" | head -60; exit 1; }
  # SDK 0.10: the game's CMakeLists stages only the Windows plugin files (rexgpu-bfnative.dll), and the game loads
  # its GPU plugin from its own folder, so the Linux one is copied from the installed SDK, as Reborn's
  # tools/linux/build_appimage.sh did. SDK 0.11 and later build every library beside the program.
  if sdk_in_game; then
    ls -la "$B/bf1943" "$B"/librex*.so
  else
    cp -f "$MNT/sdk/lib/librexgpu-bfnative.so" "$B/"
    ls -la "$B/bf1943" "$B"/librexgpu-*.so
  fi
}

case "$WHAT" in
  sdk) sync_sources; build_sdk ;;
  game) sync_sources; build_game ;;
  all) sync_sources; build_sdk; build_game ;;
  *) echo "usage: build.sh sdk|game|all" >&2; exit 2 ;;
esac
step "done"
