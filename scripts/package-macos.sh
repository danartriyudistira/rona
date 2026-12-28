#!/bin/bash
# Builds Rona and assembles a self-contained dist/Rona.app bundle:
#   Contents/MacOS/rona        the executable (+ resources/ beside it)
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
QT_DIR="${RONA_QT_DIR:-$(ls -d "$ROOT"/vendor/qt/*/macos 2>/dev/null | sort -V | tail -1 || true)}"
MACDEPLOYQT="$QT_DIR/bin/macdeployqt"

"$ROOT/scripts/build-macos.sh" "$CONFIG"

APP="$ROOT/dist/Rona.app"
rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Frameworks" "$APP/Contents/PlugIns" "$APP/Contents/Resources"

cp "$ROOT/installer/macos/Rona.Info.plist" "$APP/Contents/Info.plist"
PLIST_VERSION="$(sed -n 's/^project(rona VERSION \([0-9][0-9.]*\).*/\1/p' "$ROOT/CMakeLists.txt" | head -1)"
if [ -n "$PLIST_VERSION" ]; then
    /usr/libexec/PlistBuddy -c "Set :CFBundleShortVersionString $PLIST_VERSION" "$APP/Contents/Info.plist"
    /usr/libexec/PlistBuddy -c "Set :CFBundleVersion $PLIST_VERSION" "$APP/Contents/Info.plist"
fi
cp "$BUILD/bin/rona" "$APP/Contents/MacOS/rona"
cp -R "$BUILD/bin/resources" "$APP/Contents/Resources/resources"
if [ -f "$ROOT/library/projects/Rona Demo V020.rona" ]; then
    mkdir -p "$APP/Contents/Resources/resources/projects"
    cp "$ROOT/library/projects/Rona Demo V020.rona" \
        "$APP/Contents/Resources/resources/projects/Rona Demo V020.rona"
fi
# Default/demo asset folder (audio, video, image, gltf, web) installed inside the app
# bundle as resources/demo and also shipped at the release root as media/demo.
if [ -d "$ROOT/media/demo" ]; then
    mkdir -p "$APP/Contents/Resources/resources/demo"
    ditto --norsrc --noextattr --noacl "$ROOT/media/demo" \
        "$APP/Contents/Resources/resources/demo"
fi

# Node editor helpers: live SVG-Edit bridge launcher (Python stdlib server + host page).
mkdir -p "$APP/Contents/Resources/scripts" "$APP/Contents/Resources/tools"
cp "$ROOT/scripts/launch-svg-live.sh" "$ROOT/scripts/launch-svg-edit.sh" "$APP/Contents/Resources/scripts/"
chmod +x "$APP/Contents/Resources/scripts/"*.sh
cp "$ROOT/tools/svg_live_server.py" "$ROOT/tools/svg_live_host.html" "$APP/Contents/Resources/tools/"

# OBS runtime staged by the build: frameworks + plugin bundles. Copy the framework
# bundles with ditto so their Versions/Current symlinks survive (cp/CMake dereference
# them, which leaves a malformed bundle that codesign rejects).
if [ -d "$ROOT/vendor/obs/Frameworks" ]; then
    ditto "$ROOT/vendor/obs/Frameworks" "$APP/Contents/Frameworks"
elif [ -d "$BUILD/Frameworks" ]; then
    cp -R "$BUILD/Frameworks/." "$APP/Contents/Frameworks/"
fi
if [ -d "$BUILD/PlugIns" ]; then
    cp -R "$BUILD/PlugIns/." "$APP/Contents/PlugIns/"
fi

# App icon from resources/branding/icon.png (256x256 source; upscale-free iconset).
ICONSET="$BUILD/Rona.iconset"
rm -rf "$ICONSET"; mkdir -p "$ICONSET"
SRC_ICON="$ROOT/resources/branding/icon.png"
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

# Qt frameworks, platform plugin (cocoa) and image format plugins. Qt 6.11's
# macdeployqt logs benign "Could not parse otool output" lines for non-Mach-O resources;
# keep the log for real failures and keep normal output clean.
if [ -x "$MACDEPLOYQT" ]; then
    if ! "$MACDEPLOYQT" "$APP" -always-overwrite -no-strip >/dev/null 2>"$BUILD/macdeployqt.log"; then
        cat "$BUILD/macdeployqt.log" >&2 || true
        exit 1
    fi
else
    echo "warning: macdeployqt not found; bundle will reference vendor/qt" >&2
fi

# Optional ffmpeg CLI for proxy/PCM decode: copied when present in vendor/ffmpeg-macos/.
if [ -x "$ROOT/vendor/ffmpeg-macos/ffmpeg" ]; then
    cp "$ROOT/vendor/ffmpeg-macos/ffmpeg" "$APP/Contents/MacOS/ffmpeg"
fi

# macOS browser source: obs-browser + CEF + its helper apps from the official OBS dmg
# (scripts/bootstrap-macos.sh stages these in vendor/obs-browser-macos). Rona is built
# against Qt 6.11.1 now, matching the Qt ABI of the official obs-browser binary, so the
# regular macdeployqt runtime is used (including its Qt 6.11 TLS backend plugin).
BROWSER_ROOT="${RONA_BROWSER_ROOT:-$ROOT/vendor/obs-browser-macos}"
if [ -d "$BROWSER_ROOT/PlugIns/obs-browser.plugin" ] &&
   [ -d "$BROWSER_ROOT/Frameworks/Chromium Embedded Framework.framework" ]; then
    ditto "$BROWSER_ROOT/Frameworks/Chromium Embedded Framework.framework" \
        "$APP/Contents/Frameworks/Chromium Embedded Framework.framework"
    ditto "$BROWSER_ROOT/PlugIns/obs-browser.plugin" \
        "$APP/Contents/PlugIns/obs-browser.plugin"

    # Chromium child processes resolve their helpers by the main executable's name.
    for spec in \
        "OBS Helper|rona Helper|helper" \
        "OBS Helper (GPU)|rona Helper (GPU)|helper.gpu" \
        "OBS Helper (Plugin)|rona Helper (Plugin)|helper.plugin" \
        "OBS Helper (Renderer)|rona Helper (Renderer)|helper.renderer"; do
        IFS='|' read -r src dst suffix <<< "$spec"
        if [ -d "$BROWSER_ROOT/Frameworks/helpers/$src.app" ]; then
            rm -rf "$APP/Contents/Frameworks/$dst.app"
            ditto "$BROWSER_ROOT/Frameworks/helpers/$src.app" \
                "$APP/Contents/Frameworks/$dst.app"
            mv "$APP/Contents/Frameworks/$dst.app/Contents/MacOS/$src" \
               "$APP/Contents/Frameworks/$dst.app/Contents/MacOS/$dst"
            plist="$APP/Contents/Frameworks/$dst.app/Contents/Info.plist"
            /usr/libexec/PlistBuddy -c "Set :CFBundleExecutable $dst" "$plist"
            /usr/libexec/PlistBuddy -c "Set :CFBundleName $dst" "$plist"
            /usr/libexec/PlistBuddy -c "Set :CFBundleDisplayName $dst" "$plist"
            /usr/libexec/PlistBuddy -c "Set :CFBundleIdentifier com.rona.vj.$suffix" "$plist"
        fi
    done
else
    echo "warning: obs-browser runtime not found in $BROWSER_ROOT; Website sources disabled" >&2
fi

# Strip Finder metadata/junk that would break or bloat the bundle signature.
find "$APP" -name '.DS_Store' -delete
xattr -cr "$APP" 2>/dev/null || true

# Sign every nested framework/dylib and plugin, then the helper apps (Chromium requires
# JIT entitlements), then finally the app bundle itself. Signing --deep on the main app
# would clobber helper entitlements, so sign each level explicitly. Default is ad-hoc
# signing; set RONA_CODESIGN_IDENTITY="Developer ID Application: ..." for a real release
# signature (hardened runtime + secure timestamp).
SIGN_IDENTITY="${RONA_CODESIGN_IDENTITY:--}"
SIGN_ARGS=(--force --sign "$SIGN_IDENTITY" --timestamp=none)
if [ "$SIGN_IDENTITY" != "-" ]; then
    SIGN_ARGS=(--force --sign "$SIGN_IDENTITY" --options runtime --timestamp)
fi
sign_target() {
    if [ "$SIGN_IDENTITY" = "-" ]; then
        codesign "${SIGN_ARGS[@]}" "$@" >/dev/null 2>&1 || true
    else
        codesign "${SIGN_ARGS[@]}" "$@"
    fi
}
APP_ENT="$ROOT/installer/macos/rona.entitlements"
HELPER_ENT="$ROOT/installer/macos/browser-helper.entitlements"
for dylib in "$APP/Contents/Frameworks/"*.dylib "$APP/Contents/Frameworks/"*.framework; do
    [ -e "$dylib" ] || continue
    sign_target "$dylib"
done
for plug in "$APP/Contents/PlugIns/"*.plugin "$APP/Contents/PlugIns/"*.dylib; do
    [ -e "$plug" ] || continue
    sign_target "$plug"
done
for qplugin in "$APP/Contents/PlugIns/"*/*.dylib; do
    [ -e "$qplugin" ] || continue
    sign_target "$qplugin"
done
for helper in "$APP/Contents/Frameworks/"*" Helper"*.app; do
    [ -d "$helper" ] || continue
    sign_target --entitlements "$HELPER_ENT" "$helper"
done
sign_target --entitlements "$APP_ENT" "$APP"
if ! codesign --verify --deep --strict "$APP" >/dev/null 2>&1; then
    echo "error: code signature verification failed for $APP" >&2
    exit 1
fi
echo "Packaged $APP (identity: $SIGN_IDENTITY)"
