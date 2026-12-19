#!/bin/bash
# Builds Rona and assembles a self-contained dist/Rona.app bundle:
#   Contents/MacOS/rona        the executable (+ assets/ and shaders/ beside it)
#   Contents/Frameworks        OBS frameworks (libobs, libobs-metal, FFmpeg) + deployed Qt frameworks
#   Contents/PlugIns           OBS plugin bundles + Qt platform plugins
#   Contents/Resources         Rona.icns
#
# Usage: scripts/package-macos.sh [Debug|Release]     (default Release)
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
CONFIG="${1:-Release}"
BUILD="${RONA_BUILD_DIR:-$ROOT/build-$CONFIG}"
export RONA_BUILD_DIR="$BUILD"
QT_DIR="${RONA_QT_DIR:-$(ls -d "$ROOT"/vendor/qt/*/macos 2>/dev/null | head -1 || true)}"
MACDEPLOYQT="$QT_DIR/bin/macdeployqt"

"$ROOT/scripts/build-macos.sh" "$CONFIG"

APP="$ROOT/dist/Rona.app"
rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Frameworks" "$APP/Contents/PlugIns" "$APP/Contents/Resources"

cp "$ROOT/installer/macos/Rona.Info.plist" "$APP/Contents/Info.plist"
cp "$BUILD/bin/rona" "$APP/Contents/MacOS/rona"
cp -R "$BUILD/bin/assets" "$APP/Contents/MacOS/assets"
cp -R "$BUILD/bin/shaders" "$APP/Contents/MacOS/shaders"

# Node editor helpers: live SVG-Edit bridge launcher (Python stdlib server + host page).
mkdir -p "$APP/Contents/Resources/scripts" "$APP/Contents/Resources/tools"
cp "$ROOT/scripts/launch-svg-live.sh" "$ROOT/scripts/launch-svg-edit.sh" "$APP/Contents/Resources/scripts/"
chmod +x "$APP/Contents/Resources/scripts/"*.sh
cp "$ROOT/tools/svg_live_server.py" "$ROOT/tools/svg_live_host.html" "$APP/Contents/Resources/tools/"

# OBS runtime staged by the build: frameworks + plugin bundles.
if [ -d "$BUILD/Frameworks" ]; then
    cp -R "$BUILD/Frameworks/." "$APP/Contents/Frameworks/"
fi
if [ -d "$BUILD/PlugIns" ]; then
    cp -R "$BUILD/PlugIns/." "$APP/Contents/PlugIns/"
fi

# App icon from assets/icon.png (256x256 source; upscale-free iconset).
ICONSET="$BUILD/Rona.iconset"
rm -rf "$ICONSET"; mkdir -p "$ICONSET"
SRC_ICON="$ROOT/assets/icon.png"
if [ -f "$SRC_ICON" ]; then
    for size in 16 32 128 256; do
        sips -z "$size" "$size" "$SRC_ICON" --out "$ICONSET/icon_${size}x${size}.png" >/dev/null
    done
    cp "$ICONSET/icon_32x32.png" "$ICONSET/icon_16x16@2x.png"
    cp "$ICONSET/icon_64x64.png" "$ICONSET/icon_32x32@2x.png" 2>/dev/null || \
        sips -z 64 64 "$SRC_ICON" --out "$ICONSET/icon_32x32@2x.png" >/dev/null
    sips -z 256 256 "$SRC_ICON" --out "$ICONSET/icon_128x128@2x.png" >/dev/null
    cp "$ICONSET/icon_256x256.png" "$ICONSET/icon_256x256@2x.png"
    iconutil -c icns "$ICONSET" -o "$APP/Contents/Resources/Rona.icns" 2>/dev/null || true
fi

# Qt frameworks, platform plugin (cocoa) and image format plugins.
if [ -x "$MACDEPLOYQT" ]; then
    "$MACDEPLOYQT" "$APP" -always-overwrite -no-strip >/dev/null
else
    echo "warning: macdeployqt not found; bundle will reference vendor/qt" >&2
fi

# Optional ffmpeg CLI for proxy/PCM decode: copied when present in vendor/ffmpeg-macos/.
if [ -x "$ROOT/vendor/ffmpeg-macos/ffmpeg" ]; then
    cp "$ROOT/vendor/ffmpeg-macos/ffmpeg" "$APP/Contents/MacOS/ffmpeg"
fi

codesign --force --deep --sign - "$APP" >/dev/null 2>&1 || true
echo "Packaged $APP"
