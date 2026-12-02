#!/usr/bin/env bash
# BF1943 Reborn.app and its release zip from a macOS build (the mac-arm64-release preset, or RelWithDebInfo), as
# tools/linux/build_appimage.sh makes the AppImage.
#
#   BF_ONLINE_HOST=<main backend> bash tools/macos/build_app.sh <version> [Release|RelWithDebInfo] [output folder]
#
# The zip's name has no version (BF1943-Reborn-macos-arm64.zip), as the AppImage's. The program finds what it loads
# beside it (ExecutableDir, @executable_path), as in a build folder: the libraries are in Contents/MacOS, the rest in
# Contents/Resources (a signature allows only code in MacOS) with a link to each beside the program. The player's own
# folders (game, user) go in ~/Library/Application Support/BF1943 Reborn when it runs from the app (PlayerRoot), so
# the app itself never changes. Signed ad hoc: it runs on the Mac it was made on; another Mac asks to open it (right
# click, Open) until it is signed with a Developer ID and notarised.
set -euo pipefail
VERSION="${1:?usage: build_app.sh <version, e.g. 0.4.9> [Release|RelWithDebInfo] [output folder]}"
CONFIG="${2:-Release}"
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT_DIR="${3:-$ROOT/runs/macos}"
ONLINE_HOST="${BF_ONLINE_HOST:?set BF_ONLINE_HOST to the main backend address (the official one, or 127.0.0.1 for a local test)}"
P=mac-arm64-release
[ "$CONFIG" = RelWithDebInfo ] && P=mac-arm64-relwithdebinfo
B="$ROOT/bf/out/build/$P"
APP="$OUT_DIR/BF1943 Reborn.app"
M="$APP/Contents/MacOS"
[ -x "$B/bf1943" ] || { echo "error: no $B/bf1943: build the $P preset first" >&2; exit 1; }
# Tracy (the SDK's profiler, on by default; it listens on the network) is never in a player's build.
if otool -L "$B/bf1943" "$B"/librex*.dylib | grep -q libTracyClient; then
  echo "error: the build links Tracy (libTracyClient): configure it with -DREXGLUE_ENABLE_TRACY=OFF" >&2; exit 1
fi

echo "== $APP ($B)"
rm -rf "$APP"
mkdir -p "$M" "$APP/Contents/Resources"
cp "$B/bf1943" "$M/"
# SDK v0.11: one library per SDK module ("rd" after the name in a RelWithDebInfo build) and SDL 3's, all built beside
# the program. The game opens some of them only by name, from its settings (the audio, GPU, input and window drivers),
# so every one goes in, as in the AppImage.
n=0
for f in "$B"/librex*.dylib "$B"/libSDL3*.dylib; do
  [ -e "$f" ] || continue
  cp -a "$f" "$M/" && n=$((n + 1))
done
for need in librexkernel librexapp librexgpu-xenos-bfnative libSDL3; do
  ls "$M" | grep -q "^$need" || { echo "error: no $need library in $B (an SDK v0.11 build?)" >&2; exit 1; }
done
echo "  $n SDK and SDL libraries"
# The Vulkan loader, MoltenVK and its ICD file (NativeXRenderer's MacVulkanLoader opens vulkan/lib beside the program).
R="$APP/Contents/Resources"
for d in data fonts glyphs vulkan; do cp -R "$B/$d" "$R/"; done
mkdir -p "$R/licences"
for f in LICENSE LICENSE-EXCEPTION.md LICENSE-MIT-EARLIER.md THIRD_PARTY_NOTICES.md; do
  [ -f "$ROOT/$f" ] && cp "$ROOT/$f" "$R/licences/"
done
# Runtime settings, as the Windows download's bf1943.toml: the official main backend.
printf '# Battlefield 1943 Reborn: runtime settings. Your own settings are in ~/Library/Application Support/BF1943 Reborn/user/bf1943-settings.txt.\nbf_online_host = "%s"\n' \
  "$ONLINE_HOST" > "$R/bf1943.toml"
for f in data fonts glyphs vulkan licences bf1943.toml; do ln -s "../Resources/$f" "$M/$f"; done
cp "$ROOT/bf/data/macos/bf1943-reborn.icns" "$APP/Contents/Resources/"
cat > "$APP/Contents/Info.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleDevelopmentRegion</key><string>en</string>
  <key>CFBundleDisplayName</key><string>Battlefield 1943 Reborn</string>
  <key>CFBundleExecutable</key><string>bf1943</string>
  <key>CFBundleIconFile</key><string>bf1943-reborn</string>
  <key>CFBundleIdentifier</key><string>io.github.tekrantgaming.bf1943-reborn</string>
  <key>CFBundleInfoDictionaryVersion</key><string>6.0</string>
  <key>CFBundleName</key><string>BF1943 Reborn</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleShortVersionString</key><string>$VERSION</string>
  <key>CFBundleVersion</key><string>$VERSION</string>
  <key>LSApplicationCategoryType</key><string>public.app-category.action-games</string>
  <key>LSArchitecturePriority</key><array><string>arm64</string></array>
  <key>LSMinimumSystemVersion</key><string>14.4</string>
  <key>NSHighResolutionCapable</key><true/>
  <key>NSMicrophoneUsageDescription</key><string>Voice chat with the players in your match.</string>
  <key>NSLocalNetworkUsageDescription</key><string>Find and join matches hosted on your local network.</string>
  <key>GCSupportsControllerUserInteraction</key><true/>
</dict>
</plist>
EOF

echo "== No Windows, Linux or game files"
if find "$APP" \( -iname '*.dll' -o -iname '*.exe' -o -iname '*.so' -o -iname 'default.xex' -o -iname '*.bfhd' \) | grep .; then
  echo "error: the files above must not ship" >&2; exit 1
fi

echo "== Signed (ad hoc)"
# The libraries first, then the app (its seal covers them and every other file).
find "$M" -name '*.dylib' -exec codesign --force --sign - --timestamp=none {} \;
codesign --force --sign - --timestamp=none "$APP"
codesign --verify --strict "$APP"

echo "== Zip"
OUT="$OUT_DIR/BF1943-Reborn-macos-arm64.zip"
rm -f "$OUT"
# ditto keeps what the app needs (its symbolic links, permissions and signature); a plain zip can lose them.
(cd "$OUT_DIR" && ditto -c -k --keepParent "BF1943 Reborn.app" "$OUT")
SIZE=$(stat -f %z "$OUT")
SUM=$(shasum -a 256 "$OUT" | cut -d' ' -f1)
echo "$OUT: $SIZE bytes ($(( SIZE / 1048576 )) MiB), SHA-256 $SUM"
echo "$VERSION" > "$OUT_DIR/version.txt"
