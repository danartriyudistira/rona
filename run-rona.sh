#!/bin/bash
# macOS dev launcher: keeps proxies, audio cache and logs inside ./cache.
ROOT="$(cd "$(dirname "$0")" && pwd)"
EXE="$ROOT/build/bin/rona"
if [ ! -x "$EXE" ]; then
    echo "Rona belum dibuild. Jalankan dulu: scripts/build-macos.sh"
    exit 1
fi
export RONA_CACHE_DIR="${RONA_CACHE_DIR:-$ROOT/cache}"
exec "$EXE" "$@"
