#!/usr/bin/env bash
# Local macOS CI gate (mirror of scripts/ci-macos-workflow.yml when GitHub Actions cannot
# be updated from this machine). Runs build + unit tests + CTest + all headless smokes.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="${RONA_BUILD_DIR:-$ROOT/build}"
BIN="$BUILD_DIR/bin/rona"
TMP="$(mktemp -d "${TMPDIR:-/tmp}/rona-ci-local.XXXXXX")"
trap 'rm -rf "$TMP"' EXIT
export RONA_CACHE_DIR="$TMP/cache"
export APPDATA="$TMP/appdata"
mkdir -p "$RONA_CACHE_DIR" "$APPDATA"

echo "== [1/9] build rona + rona-tests =="
cmake --build "$BUILD_DIR" --target rona rona-tests

echo "== [2/9] unit tests =="
"$BUILD_DIR/bin/rona-tests"

echo "== [3/9] ctest (framework boundaries) =="
ctest --test-dir "$BUILD_DIR" --output-on-failure

echo "== [4/9] OBS native smoke =="
smoke_log="$TMP/smoke.log"
(cd / && RONA_SMOKE=1 "$BIN" > "$smoke_log" 2>&1)
grep -q "rona: obs=1" "$smoke_log"
grep -q "camera=1 audio_in=1" "$smoke_log"
grep "rona: obs=" "$smoke_log"

echo "== [5/9] theme smoke =="
theme_log="$TMP/theme.log"
RONA_THEME_SMOKE=1 "$BIN" > "$theme_log" 2>&1
grep -q "rona: theme smoke ok=1" "$theme_log"
grep "rona: theme smoke" "$theme_log"

echo "== [6/9] cook visual + audio smoke =="
cook_log="$TMP/cook.log"
RONA_COOK_SMOKE=1 "$BIN" > "$cook_log" 2>&1
grep -q "rona: cook smoke ok=1" "$cook_log"
grep "rona: cook smoke" "$cook_log"
audio_log="$TMP/cook-audio.log"
RONA_COOK_AUDIO_SMOKE=1 "$BIN" > "$audio_log" 2>&1
grep -q "rona: cook audio smoke ok=1" "$audio_log"
grep "rona: cook audio smoke" "$audio_log"

echo "== [7/9] smoke playback =="
RONA_BIN="$BIN" RONA_SMOKE_PLAYBACK_SECS="${RONA_SMOKE_PLAYBACK_SECS:-10}" \
    "$ROOT/scripts/smoke-playback.sh"

echo "== [8/9] in-app updater smoke (download -> SHA-256 -> extract -> codesign) =="
update_log="$TMP/update.log"
RONA_UPDATE_SMOKE=1 "$BIN" > "$update_log" 2>&1
grep -q "rona: update smoke ok=1" "$update_log"
grep "rona: update smoke" "$update_log"

echo "== [9/9] add-on manager smoke (local archive -> SHA-256 -> extract -> uninstall) =="
addon_root="$TMP/addon-src"
mkdir -p "$addon_root/P0RT4L.app/Contents/MacOS"
printf '#!/bin/sh\nexit 0\n' > "$addon_root/P0RT4L.app/Contents/MacOS/P0RT4L"
chmod +x "$addon_root/P0RT4L.app/Contents/MacOS/P0RT4L"
addon_zip="$TMP/P0RT4L-3.1-macOS.zip"
(cd "$addon_root" && /usr/bin/ditto -c -k --keepParent P0RT4L.app "$addon_zip")
addon_sha="$(shasum -a 256 "$addon_zip" | awk '{print $1}')"
addon_size="$(stat -f%z "$addon_zip")"
cat > "$TMP/addons-catalog.json" <<EOF
{
  "schemaVersion": 1,
  "updatedAt": "2026-12-30",
  "addons": [
    {
      "id": "p0rt4l",
      "name": "P0RT4L",
      "version": "3.1",
      "author": "swtdr34mz",
      "kind": "addon-archive",
      "description": "CI fixture add-on",
      "homepage": "https://github.com/swtdr34mz-afk/P0RT4L",
      "license": "MPL-2.0",
      "assets": {
        "macos": {
          "file": "P0RT4L-3.1-macOS.zip",
          "url": "file://$addon_zip",
          "size": $addon_size,
          "sha256": "$addon_sha"
        }
      }
    }
  ]
}
EOF
addon_log="$TMP/addon.log"
RONA_ADDONS_CATALOG="$TMP/addons-catalog.json" RONA_ADDON_SMOKE=1 "$BIN" > "$addon_log" 2>&1
grep -q "rona: addon smoke ok=1" "$addon_log"
grep "rona: addon smoke ok=" "$addon_log"

echo "== local CI PASS =="
