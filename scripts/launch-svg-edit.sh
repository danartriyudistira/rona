#!/bin/bash
# macOS counterpart of scripts/launch-svg-edit.ps1: serves the external SVG-Edit build
# (MIT, kept outside the Rona repository) and opens it in the default browser.
#
# Usage: scripts/launch-svg-edit.sh [port]
set -uo pipefail

PORT="${1:-18400}"
LOG_DIR="$HOME/Library/Application Support/Rona"
DIST="${RONA_SVG_EDITOR_DIR:-}"
if [ -z "$DIST" ] || [ ! -f "$DIST/index.html" ]; then
    DIST=""
    for candidate in \
        "$LOG_DIR/svg-editor/svgedit/dist/editor" \
        "$LOG_DIR/Rona/svg-editor/svgedit/dist/editor" \
        "$(cd "$(dirname "$0")/.." && pwd)/vendor/svg-editor/svgedit/dist/editor"; do
        if [ -f "$candidate/index.html" ]; then DIST="$candidate"; break; fi
    done
fi
if [ -z "$DIST" ]; then
    echo "SVG-Edit build not found. Build SVG-Edit (npm ci; npm run build) under:" >&2
    echo "  $LOG_DIR/svg-editor/svgedit" >&2
    echo "or set RONA_SVG_EDITOR_DIR to the dist/editor folder." >&2
    exit 1
fi

PYTHON=""
for candidate in "$(command -v python3 2>/dev/null || true)" /usr/bin/python3 /opt/homebrew/bin/python3 /usr/local/bin/python3; do
    if [ -n "$candidate" ] && [ -x "$candidate" ]; then PYTHON="$candidate"; break; fi
done
if [ -z "$PYTHON" ]; then echo "python3 not found" >&2; exit 1; fi

if ! curl -s -o /dev/null --max-time 1 "http://127.0.0.1:$PORT/index.html"; then
    nohup "$PYTHON" -m http.server "$PORT" --directory "$DIST" >/dev/null 2>&1 &
    sleep 0.7
fi
open "http://127.0.0.1:$PORT/index.html"
echo "SVG-Edit running at http://127.0.0.1:$PORT/index.html"
