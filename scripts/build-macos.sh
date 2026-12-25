#!/bin/bash
# macOS build: ./scripts/build-macos.sh [Debug|Release] [--no-obs]
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
CONFIG="${1:-Release}"
NO_OBS=0
for arg in "$@"; do [ "$arg" = "--no-obs" ] && NO_OBS=1; done

BUILD="${RONA_BUILD_DIR:-$ROOT/build}"
QT_DIR="${RONA_QT_DIR:-$(ls -d "$ROOT"/vendor/qt/*/macos 2>/dev/null | sort -V | tail -1 || true)}"
NINJA="${RONA_NINJA:-$(command -v ninja || echo "$HOME/.local/venvs/rona-tools/bin/ninja")}"
if [ ! -x "$NINJA" ]; then
    # aqtinstall pulls ninja into the tools venv; fall back to Makefiles when absent.
    GEN_ARGS=(-G "Unix Makefiles")
else
    GEN_ARGS=(-G Ninja "-DCMAKE_MAKE_PROGRAM=$NINJA")
fi

CMAKE_ARGS=(-S "$ROOT" -B "$BUILD" "${GEN_ARGS[@]}" "-DCMAKE_BUILD_TYPE=$CONFIG")
if [ -n "$QT_DIR" ] && [ -d "$QT_DIR/lib" ]; then
    CMAKE_ARGS+=("-DCMAKE_PREFIX_PATH=$QT_DIR")
else
    echo "warning: vendor/qt not found; run scripts/bootstrap-macos.sh first" >&2
fi
if [ "$NO_OBS" = "1" ]; then CMAKE_ARGS+=(-DRONA_WITH_OBS=OFF); fi

cmake "${CMAKE_ARGS[@]}"
cmake --build "$BUILD" --target rona

# Optional ffmpeg CLI beside the binary (proxy builder + audio PCM decode cache).
FFMPEG_CLI="$ROOT/vendor/ffmpeg-macos/ffmpeg"
if [ -x "$FFMPEG_CLI" ] && [ -d "$BUILD/bin" ]; then
    cp -f "$FFMPEG_CLI" "$BUILD/bin/ffmpeg"
    chmod +x "$BUILD/bin/ffmpeg"
fi
