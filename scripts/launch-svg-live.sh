#!/bin/bash
# macOS counterpart of scripts/launch-svg-live.ps1: serves the external SVG-Edit build
# plus the Rona live bridge (tools/svg_live_server.py) and opens the live editor in the
# default browser. Rona spawns this from the "Edit SVG" node button.
#
# Usage: scripts/launch-svg-live.sh --file /path/node-1.svg [--port 18400]
#                                    [--background chessboard] [--no-browser]
set -uo pipefail

PORT=18400
FILE=""
BACKGROUND=""
NO_BROWSER=0
while [ $# -gt 0 ]; do
    case "$1" in
        --file) FILE="${2:-}"; shift 2 ;;
        --file=*) FILE="${1#*=}"; shift ;;
        --port) PORT="${2:-18400}"; shift 2 ;;
        --port=*) PORT="${1#*=}"; shift ;;
        --background) BACKGROUND="${2:-}"; shift 2 ;;
        --background=*) BACKGROUND="${1#*=}"; shift ;;
        --no-browser) NO_BROWSER=1; shift ;;
        *) shift ;;
    esac
done
if [ -z "$FILE" ]; then
    echo "usage: $0 --file <svg> [--port 18400] [--background <name>] [--no-browser]" >&2
    exit 2
fi

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BRIDGE="$ROOT/tools/svg_live_server.py"
LOG_DIR="$HOME/Library/Application Support/Rona"
mkdir -p "$LOG_DIR"
LOG="$LOG_DIR/svg-live-launch.log"

note() {
    echo "$(date '+%H:%M:%S') $*" >> "$LOG"
}

fail() {
    note "$*"
    osascript -e "display dialog \"$*\" buttons {\"OK\"} default button 1 with icon caution" >/dev/null 2>&1 || true
    exit 1
}

# SVG-Edit MIT build lives outside the repository (same convention as Windows'
# %LOCALAPPDATA%\Rona\svg-editor\svgedit). RONA_SVG_EDITOR_DIR overrides the location.
DIST="${RONA_SVG_EDITOR_DIR:-}"
if [ -z "$DIST" ] || [ ! -f "$DIST/Editor.js" ]; then
    DIST=""
    for candidate in \
        "$LOG_DIR/svg-editor/svgedit/dist/editor" \
        "$LOG_DIR/Rona/svg-editor/svgedit/dist/editor" \
        "$ROOT/vendor/svg-editor/svgedit/dist/editor"; do
        if [ -f "$candidate/Editor.js" ]; then DIST="$candidate"; break; fi
    done
fi
if [ -z "$DIST" ]; then
    fail "SVG-Edit build not found. Install it under ~/Library/Application Support/Rona/svg-editor/svgedit or set RONA_SVG_EDITOR_DIR."
fi

# Resolve python3; Homebrew/uv installs may not be on the GUI session PATH.
PYTHON=""
for candidate in "$(command -v python3 2>/dev/null || true)" /usr/bin/python3 /opt/homebrew/bin/python3 /usr/local/bin/python3 "$HOME/.local/bin/python3"; do
    if [ -n "$candidate" ] && [ -x "$candidate" ]; then PYTHON="$candidate"; break; fi
done
if [ -z "$PYTHON" ]; then
    fail "python3 not found."
fi

# Stop stale live SVG bridges from earlier Rona sessions so the fresh host page is served
# (the bridge now serves tools/svg_live_host.html directly, without caching).
pkill -f "svg_live_server.py" >/dev/null 2>&1 || true
sleep 0.25

nohup "$PYTHON" "$BRIDGE" --root "$DIST" --port "$PORT" --file "$FILE" >> "$LOG" 2>&1 &
SERVER_PID=$!

READY=0
for _ in $(seq 1 40); do
    if ! kill -0 "$SERVER_PID" >/dev/null 2>&1; then
        fail "RONA live SVG bridge exited before opening port $PORT (see $LOG)."
    fi
    if curl -s -o /dev/null --max-time 1 "http://127.0.0.1:$PORT/rona-live.html"; then
        READY=1
        break
    fi
    sleep 0.15
done
if [ "$READY" != "1" ]; then
    fail "RONA live SVG bridge did not listen on port $PORT."
fi

ENCODED="$("$PYTHON" -c 'import sys,urllib.parse; print(urllib.parse.quote(sys.argv[1]))' "$FILE")"
URL="http://127.0.0.1:$PORT/rona-live.html?file=$ENCODED"
if [ -n "$BACKGROUND" ]; then
    ENCODED_BG="$("$PYTHON" -c 'import sys,urllib.parse; print(urllib.parse.quote(sys.argv[1]))' "$BACKGROUND")"
    URL="$URL&bkgd=$ENCODED_BG"
fi
note "opening $URL"
if [ "$NO_BROWSER" != "1" ]; then
    open "$URL"
fi
