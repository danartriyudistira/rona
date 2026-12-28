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

echo "== [1/8] build rona + rona-tests =="
cmake --build "$BUILD_DIR" --target rona rona-tests

echo "== [2/8] unit tests =="
"$BUILD_DIR/bin/rona-tests"

echo "== [3/8] ctest (framework boundaries) =="
ctest --test-dir "$BUILD_DIR" --output-on-failure

echo "== [4/8] OBS native smoke =="
smoke_log="$TMP/smoke.log"
(cd / && RONA_SMOKE=1 "$BIN" > "$smoke_log" 2>&1)
grep -q "rona: obs=1" "$smoke_log"
grep -q "camera=1 audio_in=1" "$smoke_log"
grep "rona: obs=" "$smoke_log"

echo "== [5/8] theme smoke =="
theme_log="$TMP/theme.log"
RONA_THEME_SMOKE=1 "$BIN" > "$theme_log" 2>&1
grep -q "rona: theme smoke ok=1" "$theme_log"
grep "rona: theme smoke" "$theme_log"

echo "== [6/8] cook visual + audio smoke =="
cook_log="$TMP/cook.log"
RONA_COOK_SMOKE=1 "$BIN" > "$cook_log" 2>&1
grep -q "rona: cook smoke ok=1" "$cook_log"
grep "rona: cook smoke" "$cook_log"
audio_log="$TMP/cook-audio.log"
RONA_COOK_AUDIO_SMOKE=1 "$BIN" > "$audio_log" 2>&1
grep -q "rona: cook audio smoke ok=1" "$audio_log"
grep "rona: cook audio smoke" "$audio_log"

echo "== [7/8] smoke playback =="
RONA_BIN="$BIN" RONA_SMOKE_PLAYBACK_SECS="${RONA_SMOKE_PLAYBACK_SECS:-10}" \
    "$ROOT/scripts/smoke-playback.sh"

echo "== [8/8] in-app updater smoke (download -> SHA-256 -> extract -> codesign) =="
update_log="$TMP/update.log"
RONA_UPDATE_SMOKE=1 "$BIN" > "$update_log" 2>&1
grep -q "rona: update smoke ok=1" "$update_log"
grep "rona: update smoke" "$update_log"

echo "== local CI PASS =="
