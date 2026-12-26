#!/bin/bash
# macOS dev launcher — padanan `run-rona.cmd` di Windows.
#
# Double-click di Finder atau jalankan dari Terminal:
#   ./run-rona.command [project.rona]
#
# Script ini selalu menjalankan build pengembangan di
#   build/bin/rona   (atau $RONA_BUILD_DIR/bin/rona)
# BUKAN aplikasi hasil packaging di dist/Rona.app.
# Cache runtime (proxy, audio ter-decode, log) tetap di dalam project: ./cache

set -u

ROOT="$(cd "$(dirname "$0")" && pwd)"
BUILD_DIR="${RONA_BUILD_DIR:-$ROOT/build}"
EXE="$BUILD_DIR/bin/rona"

# Runtime cache stays inside the project folder, same as run-rona.cmd on Windows.
export RONA_CACHE_DIR="$ROOT/cache"

pause_if_interactive() {
    if [ -t 0 ]; then
        printf '\nTekan Enter untuk menutup...'
        read -r _
    fi
}

if [ ! -x "$EXE" ]; then
    echo
    echo "Rona belum dibuild di:"
    echo "  $EXE"
    echo
    echo "Jalankan dulu dari folder project:"
    echo "  ./scripts/build-macos.sh Debug"
    echo
    pause_if_interactive
    exit 1
fi

mkdir -p "$RONA_CACHE_DIR" || exit 1
cd "$ROOT" || exit 1
LOG="$RONA_CACHE_DIR/launch.log"

echo "Menjalankan Rona (development): $EXE"
echo "Cache: $RONA_CACHE_DIR"
echo "Log:   $LOG"

# Start detached like Windows' `start "" "%EXE%"`: the Terminal window may be closed
# without killing the app. stdout/stderr go to cache/launch.log for troubleshooting.
nohup "$EXE" "$@" >"$LOG" 2>&1 &
pid=$!
disown "$pid" 2>/dev/null || true

# If the process exits immediately (missing runtime, crash), keep the terminal open and
# show the tail of the log instead of closing silently.
sleep 1
if ! kill -0 "$pid" 2>/dev/null; then
    echo
    echo "Rona berhenti saat startup. Cuplikan log:"
    tail -n 20 "$LOG" 2>/dev/null || true
    pause_if_interactive
    exit 1
fi

echo "Rona berjalan (PID $pid). Terminal ini boleh ditutup."
exit 0
