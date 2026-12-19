#!/bin/bash
# Installs and builds the external SVG-Edit v7 editor used by Rona's live SVG bridge on
# macOS (same role as the manual build under %LOCALAPPDATA%\Rona\svg-editor\svgedit on
# Windows). Kept outside the repository because it is a separate MIT project with its own
# node_modules and build output.
#
# Usage: scripts/setup-svg-editor-macos.sh [--force]
set -euo pipefail

FORCE=0
[ "${1:-}" = "--force" ] && FORCE=1

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BASE="$HOME/Library/Application Support/Rona/svg-editor"
SRC="$BASE/svgedit"
DIST="$SRC/dist/editor"

if [ -f "$DIST/Editor.js" ] && [ "$FORCE" != "1" ]; then
    echo "SVG-Edit already built: $DIST (use --force to rebuild)"
    exit 0
fi
if ! command -v git >/dev/null || ! command -v npm >/dev/null; then
    echo "git and npm are required (install Node.js, e.g. from nodejs.org or Homebrew)" >&2
    exit 1
fi

mkdir -p "$BASE"
if [ "$FORCE" = "1" ]; then rm -rf "$SRC"; fi
if [ ! -d "$SRC/.git" ]; then
    git clone --depth 1 https://github.com/SVG-Edit/svgedit.git "$SRC"
fi
cd "$SRC"
if [ "$FORCE" = "1" ] || [ ! -d node_modules ]; then
    npm ci
fi
npm run build
if [ ! -f "$DIST/Editor.js" ]; then
    echo "SVG-Edit build finished without dist/editor/Editor.js" >&2
    exit 1
fi
echo "SVG-Edit ready: $DIST"
echo "Rona finds it automatically; override with RONA_SVG_EDITOR_DIR if installed elsewhere."
