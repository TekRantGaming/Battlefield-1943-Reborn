#!/usr/bin/env bash
# The Battlefield 1943 Reborn AppImage from the WSL Linux build (bf_linux_build.sh), King Kong's way
# (F:\KK-native-renderer\wt\v2.1.0\tools\build_appimage.sh): the AppDir, its AppRun (runs from a copy in the cache),
# the C++ runtime for older systems, the missing library check, appimagetool.
#
#   bash bf_appimage.sh <version> [Release|RelWithDebInfo] [output folder]
#
# The file name has no version (BF1943-Reborn-linux-x86_64.AppImage): Steam shortcuts keep working after an update.
set -euo pipefail
VERSION="${1:?usage: bf_appimage.sh <version, e.g. 0.1.33-preview> [config] [output folder]}"
CONFIG="${2:-Release}"
BASE="${BF_LINUX_ROOT:-$HOME/bf-linux}"
OUT_DIR="${3:-$BASE/dist}"
WT="${BF_LINUX_SOURCE:-${BF_LINUX_MAIN:-/mnt/f/1943 Reborn/Recomp/BF-1942-MP-Decomp}}"  # the main tree (from v0.2.0 the Linux work is merged)
LICENCES="${BF_LICENCES:-/mnt/f/1943 Reborn/Recomp/BF-1942-MP-Decomp/runs/release/0.1.33-preview/BF1943-Reborn-0.1.33-preview-windows-x64/licences}"
ONLINE_HOST="${BF_ONLINE_HOST:?set BF_ONLINE_HOST to the main backend address (the official one, or 127.0.0.1 for a local test)}"
P=linux-amd64-release
[ "$CONFIG" = RelWithDebInfo ] && P=linux-amd64-relwithdebinfo
B="$BASE/src/bf/out/build/$P"
SDK="$BASE/sdk"
A="$BASE/AppDir-$P"
TOOL="${BF_APPIMAGETOOL:-/root/kk-linux-beta/work/appimagetool-1.9.1-x86_64.AppImage}"  # King Kong's pinned copy

echo "== AppDir ($B)"
rm -rf "$A"
mkdir -p "$A/usr/bin" "$A/usr/lib"
cp "$B/bf1943" "$A/usr/bin/"
# SDK v0.11+ (the port, 27 Nov 2026): one library per SDK module (librexkernel.so, librexxam.so, librexapp.so,
# librexgpu-xenos-bfnative.so...; "rd" after the name in a RelWithDebInfo build) and SDL 3's, all built beside the
# program (the SDK inside the game's build). The game opens some of them only by name, from its settings (the audio,
# GPU, input and window drivers), so every one goes in. Tracy's client never does: a build that links it is refused
# (build it with REXGLUE_ENABLE_TRACY off, build_linux.sh's default).
if readelf -d "$B/bf1943" "$B"/librex*.so 2>/dev/null | grep -q 'libTracyClient'; then
  echo "error: the build links Tracy (libTracyClient): build it with -DREXGLUE_ENABLE_TRACY=OFF" >&2; exit 1
fi
n=0
for f in "$B"/librex*.so "$B"/libSDL3*.so*; do
  [ -e "$f" ] || continue
  cp -a "$f" "$A/usr/bin/" && n=$((n + 1))
done
for need in librexkernel librexapp librexgpu-xenos-bfnative libSDL3; do
  ls "$A/usr/bin/" | grep -q "^$need" || { echo "error: no $need library in $B (an SDK v0.11 build?)" >&2; exit 1; }
done
echo "  $n SDK and SDL libraries"
for d in data fonts glyphs; do cp -a "$B/$d" "$A/usr/bin/"; done
# NVIDIA's DLSS runtime for Linux (NVIDIA's DLSS SDK, NativeXRenderer D810): NGX loads it from the program's folder.
# AMD FSR 3.1 is linked into the program (built from AMD's source, D809): nothing of AMD's to copy.
# Only while the game offers the temporal upscalers (bf/src/game_menu.cpp kTemporalUpscalers; false since 18 Dec 2026 for
# 0.4.8.12, the work kept for a later hotfix): otherwise nothing would load it.
if grep -q '^inline constexpr bool kTemporalUpscalers = true;' "$BASE/src/bf/src/game_menu.cpp"; then
  for so in "$B"/libnvidia-ngx-dlss.so.*; do [ -e "$so" ] && cp -aL "$so" "$A/usr/bin/"; done
else
  echo "  temporal upscalers not offered (kTemporalUpscalers false): no DLSS runtime"
fi
[ -d "$LICENCES" ] && cp -a "$LICENCES" "$A/usr/bin/licences" || echo "warning: no licences folder at $LICENCES"
# The port's own licence from the source tree (25 Nov 2026): GPL 3 only, its section 7 permission, the earlier MIT notice.
mkdir -p "$A/usr/bin/licences"
for f in LICENSE LICENSE-EXCEPTION.md LICENSE-MIT-EARLIER.md; do [ -f "$WT/$f" ] && cp "$WT/$f" "$A/usr/bin/licences/"; done
# Runtime settings, as the Windows download's bf1943.toml: the official main backend.
printf '# Battlefield 1943 Reborn: runtime settings. Your own settings are in user/bf1943-settings.txt beside the AppImage.\nbf_online_host = "%s"\n' \
  "$ONLINE_HOST" > "$A/usr/bin/bf1943.toml"
# The C++ runtime from GCC 13 (GLIBCXX_3.4.32), for systems with an older one; AppRun uses it only then.
# BF_CXX_LIB_DIR: where to take it from (15 Nov 2026: a build made in an Ubuntu 22.04 root takes that root's GCC 13
# runtime, built for glibc 2.35; the host's own needs the glibc it was built with, 2.38 on Ubuntu 24.04).
for lib in libstdc++.so.6 libgcc_s.so.1; do
  if [ -n "${BF_CXX_LIB_DIR:-}" ]; then cp -L "$BF_CXX_LIB_DIR/$lib" "$A/usr/lib/"; else cp -L "$(g++ -print-file-name=$lib)" "$A/usr/lib/"; fi
done
cp "$WT/bf/data/linux/bf1943-reborn.png" "$A/bf1943-reborn.png"
cp "$A/bf1943-reborn.png" "$A/.DirIcon"
# RecompLauncher's file at the AppDir's top (/recomplauncher.json inside the AppImage), as in the Windows download.
cp "$WT/recomplauncher.json" "$A/recomplauncher.json"
cat > "$A/bf1943-reborn.desktop" <<'EOF'
[Desktop Entry]
Type=Application
Name=Battlefield 1943 Reborn
Comment=Battlefield 1943 (Xbox 360) on PC, online play restored. Bring your own copy of the game.
Exec=bf1943
Icon=bf1943-reborn
Categories=Game;
Terminal=false
EOF
cat > "$A/AppRun" <<'EOF'
#!/bin/sh
HERE="$(dirname "$(readlink -f "$0")")"
# Run from a copy outside the AppImage's mount (King Kong's AppRun): the mount is served by a helper that ends at the
# first signal, and Steam signals every process of a game at once when it stops it, so the game, still quitting,
# lost its own code (SIGBUS). The copy is made once per AppImage file (its size and time) under
# ~/.cache/bf1943-reborn/appimage; older copies are removed. BF_APPIMAGE_COPY=0 runs from the mount.
if [ -n "$APPIMAGE" ] && [ "${BF_APPIMAGE_COPY:-1}" != 0 ]; then
  ID="$(stat -c '%s-%Y' "$APPIMAGE" 2>/dev/null)"
  BASE="${XDG_CACHE_HOME:-$HOME/.cache}/bf1943-reborn/appimage"
  if [ -n "$ID" ] && [ ! -f "$BASE/$ID/.complete" ]; then
    for old in "$BASE"/*; do [ "$old" = "$BASE/$ID" ] || rm -rf "$old"; done
    PART="$BASE/.part-$$"
    rm -rf "$BASE/$ID"
    if mkdir -p "$PART" && cp -a "$HERE/." "$PART/" && touch "$PART/.complete"; then
      mv -T "$PART" "$BASE/$ID" 2>/dev/null || rm -rf "$PART"
    else
      rm -rf "$PART"
    fi
  fi
  [ -n "$ID" ] && [ -f "$BASE/$ID/.complete" ] && HERE="$BASE/$ID"
fi
LIBS="$HERE/usr/bin"
# The bundled C++ runtime only when the system's is older than the game needs; a newer system copy stays for the
# graphics drivers.
SYS_CXX="$(ldconfig -p 2>/dev/null | awk '/libstdc\+\+\.so\.6 .*x86-64/ {print $NF; exit}')"
if [ -z "$SYS_CXX" ] || ! grep -q GLIBCXX_3.4.32 "$SYS_CXX" 2>/dev/null; then LIBS="$LIBS:$HERE/usr/lib"; fi
export LD_LIBRARY_PATH="$LIBS${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
# X11 (XWayland) where there is one, unless the player chose: our Vulkan renderer's swap chain fails on a Wayland surface
# the SDK's presenter has used (VK_ERROR_OUT_OF_HOST_MEMORY on the ROG Ally), and Steam's Game Mode runs games
# through XWayland anyway. Without X11 the game still runs on Wayland, drawn by the SDK's renderer.
[ -n "$DISPLAY" ] && [ -z "$SDL_VIDEO_DRIVER" ] && export SDL_VIDEO_DRIVER=x11
exec "$HERE/usr/bin/bf1943" "$@"
EOF
chmod +x "$A/AppRun"

echo "== Missing libraries"
for f in "$A/usr/bin/bf1943" "$A"/usr/bin/*.so*; do
  LD_LIBRARY_PATH="$A/usr/bin:$A/usr/lib" ldd "$f" 2>/dev/null | grep "not found" | sed "s|^|$(basename "$f"): |"
done || true
echo "== No Windows or game files"
if find "$A" \( -iname '*.dll' -o -iname '*.exe' -o -iname 'default.xex' -o -iname '*.bfhd' \) | grep .; then
  echo "error: the files above must not ship" >&2; exit 1
fi

echo "== AppImage"
mkdir -p "$OUT_DIR"
OUT="$OUT_DIR/BF1943-Reborn-linux-x86_64.AppImage"
RT="$BASE/runtime-x86_64"
if [ ! -s "$RT" ] && [ -x "$TOOL" ]; then off="$("$TOOL" --appimage-offset)" && head -c "$off" "$TOOL" > "$RT"; fi
ARCH=x86_64 "$TOOL" --appimage-extract-and-run ${RT:+--runtime-file "$RT"} "$A" "$OUT" > "$BASE/appimagetool.log" 2>&1 ||
  { tail -20 "$BASE/appimagetool.log"; exit 1; }
SIZE=$(stat -c %s "$OUT")
SUM=$(sha256sum "$OUT" | cut -d' ' -f1)
echo "$OUT: $SIZE bytes ($(( SIZE / 1048576 )) MiB), SHA-256 $SUM"
echo "$VERSION" > "$OUT_DIR/version.txt"
