#!/usr/bin/env bash
# G7 smoke playback: loads the small deterministic fixture, launches quantised column 0,
# runs for >=15s (override with RONA_SMOKE_PLAYBACK_SECS), collects MCP telemetry and
# prints a JSON verdict. Exit code 0 = pass.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN="${RONA_BIN:-$ROOT/build/bin/rona}"
FIXTURE="${RONA_SMOKE_FIXTURE:-$ROOT/tests/fixtures/smoke-playback.rona}"
SECS="${RONA_SMOKE_PLAYBACK_SECS:-15}"
PORT="${RONA_MCP_PORT:-17899}"
CACHE="$(mktemp -d "${TMPDIR:-/tmp}/rona-smoke-playback.XXXXXX")"
LOG="$CACHE/smoke-playback.log"
cleanup() {
  if [ -n "${PID:-}" ]; then
    kill "$PID" 2>/dev/null || true
    wait "$PID" 2>/dev/null || true
  fi
  sleep 0.2
  rm -rf "$CACHE"
}
trap cleanup EXIT
if [ ! -x "$BIN" ]; then echo "smoke-playback: missing binary $BIN" >&2; exit 2; fi
(cd / && exec env APPDATA="$CACHE/appdata" RONA_CACHE_DIR="$CACHE" RONA_MCP_PORT="$PORT" \
  RONA_BOUNDARY_DEBUG=1 "$BIN" "$FIXTURE" > "$LOG" 2>&1) &
PID=$!
python3 - "$PORT" "$SECS" "$CACHE" <<'PY'
import json, os, socket, sys, time
port, secs, cache = int(sys.argv[1]), float(sys.argv[2]), sys.argv[3]
def call(obj):
    s = socket.create_connection(("127.0.0.1", port), 5)
    s.sendall((json.dumps(obj) + "\n").encode())
    data = b""
    while not data.endswith(b"\n"):
        chunk = s.recv(65536)
        if not chunk: break
        data += chunk
    s.close()
    return json.loads(data)
deadline = time.time() + 15
while time.time() < deadline:
    try:
        call({"method": "audio.status"})
        break
    except OSError:
        time.sleep(0.1)
else:
    print(json.dumps({"ok": False, "error": "MCP port did not open"}))
    sys.exit(1)
time.sleep(0.8)  # let the fixture finish loading
# Video frame telemetry comes from the Spout (Windows) / Syphon (macOS) output; enable it
# explicitly with an isolated APPDATA so the smoke does not depend on user preferences.
call({"method": "video.set_output", "enabled": True, "name": "Rona Smoke"})
call({"method": "composition.launch_column", "column": 0})
start = time.time()
v0 = call({"method": "video.status"})
peak = 0.0
fired = dropped = 0
last_offset = 0.0
audio_running = False
while time.time() - start < secs:
    time.sleep(0.5)
    a = call({"method": "audio.status"})
    peak = max(peak, float(a.get("audioPeak", 0.0)))
    fired = max(fired, int(a.get("transportEventsFired", 0)))
    dropped = max(dropped, int(a.get("transportEventsDropped", 0)))
    last_offset = max(last_offset, float(a.get("lastTransportEventOffsetMs", 0.0)))
    audio_running = audio_running or bool(a.get("audioRunning"))
v1 = call({"method": "video.status"})
frames = int(v1.get("frames", 0)) - int(v0.get("frames", 0))
crash = os.path.join(cache, "logs", "crash.log")
bad_crash = False
if os.path.exists(crash):
    text = open(crash, encoding="utf-8", errors="ignore").read()
    bad_crash = ("signal" in text) or ("fatal" in text) or ("exception" in text.lower())
ok = (frames > 0) and (peak > 0.0005) and (fired >= 1) and (dropped == 0) and \
     (not bad_crash) and audio_running and (last_offset < 11.0)
print(json.dumps({
    "ok": ok, "duration_s": round(secs, 2), "video_frames": frames,
    "audio_peak": round(peak, 4), "audio_running": audio_running,
    "transport_events_fired": fired, "transport_events_dropped": dropped,
    "last_boundary_offset_ms": round(last_offset, 2), "crash": bad_crash,
}))
sys.exit(0 if ok else 1)
PY
