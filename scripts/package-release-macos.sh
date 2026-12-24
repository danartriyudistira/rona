#!/bin/bash
# Builds a clean, self-contained macOS release archive:
#   dist/Rona-v<version>-macos-arm64.zip (+ .sha256)
# containing Rona.app, documentation, licenses, demo project and library examples.
#
# Usage: scripts/package-release-macos.sh [version]     (default: CMake project version)
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
VERSION="${1:-$(sed -n 's/^project(rona VERSION \([0-9][0-9.]*\).*/\1/p' "$ROOT/CMakeLists.txt" | head -1)}"
if [ -z "$VERSION" ]; then VERSION="0.1.0"; fi

OUT="$ROOT/dist"
STAGE_NAME="Rona-v${VERSION}-macos-arm64"
STAGE="$OUT/$STAGE_NAME"
ZIP="$OUT/$STAGE_NAME.zip"
SHA="$ZIP.sha256"

# Always rebuild/package dist/Rona.app from the Release build tree.
RONA_BUILD_DIR="${RONA_BUILD_DIR:-$ROOT/build-Release}" "$ROOT/scripts/package-macos.sh" Release

APP="$ROOT/dist/Rona.app"
if [ ! -x "$APP/Contents/MacOS/rona" ]; then
    echo "error: packaged app not found at $APP" >&2
    exit 1
fi
if [ ! -x "$APP/Contents/MacOS/ffmpeg" ]; then
    echo "error: bundled ffmpeg missing from $APP" >&2
    exit 1
fi

# A release build must embed the current commit (splash update check compares it).
HEAD_COMMIT="$(git -C "$ROOT" rev-parse --short HEAD 2>/dev/null || true)"
if [ -n "$HEAD_COMMIT" ] && [ -f "$ROOT/build-Release/build.ninja" ]; then
    BAKED="$(sed -n 's/.*RONA_GIT_COMMIT=\\?"\([0-9a-f]*\)\\?".*/\1/p' "$ROOT/build-Release/build.ninja" | head -1)"
    if [ -n "$BAKED" ] && [ "$BAKED" != "unknown" ] && [ "$BAKED" != "$HEAD_COMMIT" ]; then
        echo "error: Release build embeds commit $BAKED but HEAD is $HEAD_COMMIT. Rebuild before packaging." >&2
        exit 1
    fi
fi

rm -rf "$STAGE" "$ZIP" "$SHA"
mkdir -p "$STAGE"

# App bundle.
ditto "$APP" "$STAGE/Rona.app"

# Documentation, licenses and notices.
for file in LICENSE THIRD_PARTY_NOTICES.md README.md; do
    if [ ! -f "$ROOT/$file" ]; then
        echo "error: missing release file: $ROOT/$file" >&2
        exit 1
    fi
    cp "$ROOT/$file" "$STAGE/$file"
done
mkdir -p "$STAGE/licenses" "$STAGE/docs"
cp -R "$ROOT/licenses/." "$STAGE/licenses/"
for doc in user-guide.md release-checklist.md macos-port.md; do
    [ -f "$ROOT/docs/$doc" ] && cp "$ROOT/docs/$doc" "$STAGE/docs/$doc"
done

# Demo project from the tracked HEAD so local edits never leak into the archive.
if git -C "$ROOT" cat-file -e "HEAD:Project/Rona Demo.rona" 2>/dev/null; then
    mkdir -p "$STAGE/Project"
    git -C "$ROOT" show "HEAD:Project/Rona Demo.rona" > "$STAGE/Project/Rona Demo.rona"
fi

# Library examples and media folder, without Finder metadata.
for dir in library media; do
    if [ -d "$ROOT/$dir" ]; then
        ditto --norsrc --noextattr --noacl "$ROOT/$dir" "$STAGE/$dir"
        find "$STAGE/$dir" -name '.DS_Store' -delete
    fi
done

# Archive with symlinks and permissions intact.
ditto -c -k --keepParent --norsrc --noextattr --noacl "$STAGE" "$ZIP"
rm -rf "$STAGE"

( cd "$OUT" && shasum -a 256 "$(basename "$ZIP")" > "$(basename "$SHA")" )

echo "Packaged $ZIP"
echo "SHA-256: $(cut -d' ' -f1 "$SHA")"
