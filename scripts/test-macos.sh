#!/bin/bash
# Builds and runs the Catch2 unit tests on macOS: ./scripts/test-macos.sh [Debug|Release]
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
CONFIG="${1:-Debug}"
BUILD="${RONA_BUILD_DIR:-$ROOT/build}"
# Keep in sync with build-macos.sh / package-macos.sh: always pick the highest Qt version
# (vendor/qt/6.11.1), never an older tree such as a leftover 6.8.3.
QT_DIR="${RONA_QT_DIR:-$(ls -d "$ROOT"/vendor/qt/*/macos 2>/dev/null | sort -V | tail -1 || true)}"
NINJA="${RONA_NINJA:-$(command -v ninja || echo "$HOME/.local/venvs/rona-tools/bin/ninja")}"
if [ ! -x "$NINJA" ]; then
    GEN_ARGS=(-G "Unix Makefiles")
else
    GEN_ARGS=(-G Ninja "-DCMAKE_MAKE_PROGRAM=$NINJA")
fi

CMAKE_ARGS=(-S "$ROOT" -B "$BUILD" "${GEN_ARGS[@]}" "-DCMAKE_BUILD_TYPE=$CONFIG")
if [ -n "$QT_DIR" ] && [ -d "$QT_DIR/lib" ]; then
    CMAKE_ARGS+=("-DCMAKE_PREFIX_PATH=$QT_DIR")
fi

cmake "${CMAKE_ARGS[@]}"
cmake --build "$BUILD" --target rona-tests
"$BUILD/bin/rona-tests" ${RONA_TEST_ARGS:-}
