#!/usr/bin/env bash
# macOS/Linux live + micro benchmark orchestrator (counterpart of scripts/benchmark.ps1).
# Default project is the bundled showcase/benchmark project Rona Demo V020.
#
# Usage:
#   scripts/benchmark-macos.sh [--exe PATH] [--micro-exe PATH]
#       [--project FILE.rona] [--duration SECS] [--layers 0-3] [--out-dir DIR]
#       [--skip-micro] [--skip-live] [--keep-cache]
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
EXE=""
MICRO_EXE=""
DEFAULT_PROJECT=""
for candidate in \
    "$ROOT/library/projects/Rona Demo V020.rona" \
    "$ROOT/build-release/bin/64bit/resources/projects/Rona Demo V020.rona" \
    "$ROOT/build/bin/64bit/resources/projects/Rona Demo V020.rona"; do
    if [ -f "$candidate" ]; then DEFAULT_PROJECT="$candidate"; break; fi
done
PROJECT="${DEFAULT_PROJECT:-$ROOT/library/projects/Rona Demo V020.rona}"
DURATION=12
LAYERS="0-3"
OUT_DIR="$ROOT/artifacts/benchmarks"
SKIP_MICRO=0
SKIP_LIVE=0
KEEP_CACHE=0
TIMEOUT=60

while [ $# -gt 0 ]; do
    case "$1" in
        --exe) EXE="$2"; shift 2 ;;
        --micro-exe) MICRO_EXE="$2"; shift 2 ;;
        --project) PROJECT="$2"; shift 2 ;;
        --duration) DURATION="$2"; shift 2 ;;
        --layers) LAYERS="$2"; shift 2 ;;
        --out-dir) OUT_DIR="$2"; shift 2 ;;
        --skip-micro) SKIP_MICRO=1; shift ;;
        --skip-live) SKIP_LIVE=1; shift ;;
        --keep-cache) KEEP_CACHE=1; shift ;;
        -h|--help) sed -n '2,9p' "$0"; exit 0 ;;
        *) echo "benchmark: unknown argument $1" >&2; exit 2 ;;
    esac
done

case "$PROJECT" in
    /*) ;;
    *) PROJECT="$ROOT/$PROJECT" ;;
esac
if [ ! -f "$PROJECT" ]; then
    echo "benchmark: project not found: $PROJECT" >&2
    exit 2
fi
if [ -z "$EXE" ]; then
    for candidate in "$ROOT/build-Release/bin/rona" "$ROOT/dist/Rona.app/Contents/MacOS/rona" \
                     "$ROOT/build/bin/rona"; do
        if [ -x "$candidate" ]; then EXE="$candidate"; break; fi
    done
fi
if [ -n "$EXE" ]; then
    case "$EXE" in
        /*) ;;
        *) EXE="$(cd "$(dirname "$EXE")" && pwd)/$(basename "$EXE")" ;;
    esac
fi
if [ -z "$MICRO_EXE" ] && [ -n "$EXE" ]; then
    dir="$(cd "$(dirname "$EXE")" && pwd)"
    for candidate in "$dir/rona-bench" "$ROOT/build-Release/bin/rona-bench" "$ROOT/build/bin/rona-bench"; do
        if [ -x "$candidate" ]; then MICRO_EXE="$candidate"; break; fi
    done
fi
mkdir -p "$OUT_DIR"
STAMP="$(date +%Y%m%d-%H%M%S)"
REPORT="$OUT_DIR/benchmark-$STAMP.json"
MICRO_JSON="$OUT_DIR/micro-$STAMP.json"
TMP="$(mktemp -d "${TMPDIR:-/tmp}/rona-bench.XXXXXX")"
PID=""
cleanup() {
    if [ -n "$PID" ]; then
        kill "$PID" 2>/dev/null || true
        wait "$PID" 2>/dev/null || true
    fi
    if [ "$KEEP_CACHE" = "1" ]; then
        echo "benchmark: kept cache/logs in $TMP"
    else
        rm -rf "$TMP"
    fi
}
trap cleanup EXIT

echo "== RONA benchmark ${STAMP} =="
echo "project: $PROJECT"
echo "exe: ${EXE:-<missing>}"

MICRO=0
if [ -n "$MICRO_EXE" ]; then
    case "$MICRO_EXE" in
        /*) ;;
        *) MICRO_EXE="$(cd "$(dirname "$MICRO_EXE")" && pwd)/$(basename "$MICRO_EXE")" ;;
    esac
fi
if [ "$SKIP_MICRO" = "0" ] && [ -n "$MICRO_EXE" ] && [ -x "$MICRO_EXE" ]; then
    echo "== micro: $MICRO_EXE =="
    "$MICRO_EXE" --json "$MICRO_JSON" | tee "$TMP/micro.log" | grep -E '^BENCH |^MEASURE |^BENCH_DONE' || true
    if [ ! -f "$MICRO_JSON" ]; then
        echo "benchmark: micro benchmark did not write $MICRO_JSON" >&2
        exit 1
    fi
    MICRO=1
else
    echo "== micro: skipped (no rona-bench binary; build target rona-bench) =="
fi

LIVE=0
if [ "$SKIP_LIVE" = "0" ]; then
    if [ -z "$EXE" ] || [ ! -x "$EXE" ]; then
        echo "benchmark: app binary not found: ${EXE:-<empty>}" >&2
        exit 2
    fi
    PORT="$(python3 - <<'PY'
import socket
s = socket.socket(); s.bind(('127.0.0.1', 0)); print(s.getsockname()[1]); s.close()
PY
)"
    mkdir -p "$TMP/cache" "$TMP/settings"
    LOG="$TMP/live.log"
    echo "== live: $EXE ($(basename "$PROJECT")) for ${DURATION}s, port $PORT =="
    if command -v caffeinate >/dev/null 2>&1; then caffeinate -u -t 1 >/dev/null 2>&1 & fi
    ( cd / && exec env RONA_PERF=1 RONA_PERF_LOG=1 RONA_NO_SPLASH=1 \
        RONA_AUTOSAVE_DISABLE=1 RONA_NO_DEFAULT_PROJECT=1 \
        RONA_CACHE_DIR="$TMP/cache" APPDATA="$TMP/settings" RONA_MCP_PORT="$PORT" \
        "$EXE" "$PROJECT" ) > "$LOG" 2>&1 &
    PID=$!
    python3 - "$PORT" "$DURATION" "$LAYERS" "$LOG" "$TMP/driver.json" <<'PY'
import json, os, socket, sys, time
port, duration, layers_spec, log_path, out_path = int(sys.argv[1]), float(sys.argv[2]), sys.argv[3], sys.argv[4], sys.argv[5]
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
deadline = time.time() + 20
while time.time() < deadline:
    try:
        call({"method": "audio.status"}); break
    except OSError:
        time.sleep(0.1)
else:
    print("benchmark: MCP port did not open", file=sys.stderr); sys.exit(1)
opened = False
deadline = time.time() + 30
while time.time() < deadline:
    if os.path.exists(log_path):
        text = open(log_path, encoding="utf-8", errors="ignore").read()
        if "rona: open failed" in text:
            print("benchmark: project open failed", file=sys.stderr); sys.exit(1)
        if "rona: opened " in text:
            opened = True; break
    time.sleep(0.1)
if not opened:
    print("benchmark: project open timeout", file=sys.stderr); sys.exit(1)
time.sleep(0.6)
try:
    call({"method": "video.set_output", "enabled": True})
except Exception:
    pass
time.sleep(0.6)
layers = []
for part in layers_spec.split(","):
    part = part.strip()
    if "-" in part:
        a, b = part.split("-", 1)
        layers.extend(range(int(a), int(b) + 1))
    elif part:
        layers.append(int(part))
v0 = call({"method": "video.status"})
triggered = []
for layer in layers:
    r = call({"method": "composition.trigger", "layer": layer, "column": 0})
    if r.get("triggered"):
        triggered.append("layer%d.col0" % layer)
start = time.time()
peak = 0.0
frames_dropped = 0
while time.time() - start < duration:
    time.sleep(0.5)
    try:
        a = call({"method": "audio.status"})
        peak = max(peak, float(a.get("audioPeak", 0.0)))
        frames_dropped = max(frames_dropped, int(a.get("transportEventsDropped", 0)))
    except OSError:
        break
elapsed = time.time() - start
v1 = call({"method": "video.status"})
try:
    a1 = call({"method": "audio.status"})
except OSError:
    a1 = {}
json.dump({
    "opened": True, "durationRequested": duration, "elapsedSec": elapsed,
    "framesBefore": int(v0.get("frames", 0)), "framesAfter": int(v1.get("frames", 0)),
    "videoActive": bool(v1.get("active", False)),
    "width": int(v1.get("width", 0)), "height": int(v1.get("height", 0)),
    "audioPeak": peak, "audioRunning": bool(a1.get("audioRunning", False)),
    "audioXrun": int(a1.get("xrun", a1.get("audioXruns", 0)) or 0),
    "transportEventsDropped": frames_dropped,
    "triggered": triggered,
}, open(out_path, "w"))
PY
    sleep 0.4
    if kill -0 "$PID" 2>/dev/null; then
        kill -INT "$PID" 2>/dev/null || true
        for _ in $(seq 1 30); do kill -0 "$PID" 2>/dev/null || break; sleep 0.1; done
        kill -0 "$PID" 2>/dev/null && kill "$PID" 2>/dev/null || true
    fi
    wait "$PID" 2>/dev/null || true
    PID=""
    LIVE=1
fi

python3 - "$ROOT" "$PROJECT" "$REPORT" "$MICRO_JSON" "$MICRO" "$TMP/driver.json" "$LIVE" "$TMP/live.log" "$TMP" "$STAMP" <<'PY'
import datetime, json, os, platform, re, subprocess, sys
root, project, report_path, micro_path, micro_flag, driver_path, live_flag, log_path, tmp, stamp = sys.argv[1:]
def sh(cmd):
    try: return subprocess.check_output(cmd, text=True, stderr=subprocess.DEVNULL).strip()
    except Exception: return ""
def median(vals):
    if not vals: return 0.0
    a = sorted(vals); n = len(a)
    return 0.5 * (a[n // 2 - 1] + a[n // 2]) if n % 2 == 0 else a[n // 2]
micro = None
if micro_flag == "1" and os.path.exists(micro_path):
    micro = json.load(open(micro_path))
live = None
evaluation = None
if live_flag == "1":
    driver = json.load(open(driver_path))
    metrics_raw, node_raw = {}, {}
    perf_samples = 0
    log_text = open(log_path, encoding="utf-8", errors="ignore").read() if os.path.exists(log_path) else ""
    for line in log_text.splitlines():
        m = re.match(r"^rona-perf\s+(.*)$", line)
        if m:
            perf_samples += 1
            for tok in m.group(1).split():
                mm = re.match(r"^([A-Za-z0-9_]+)=(.+)$", tok)
                if not mm: continue
                key, val = mm.group(1), mm.group(2)
                metrics_raw.setdefault(key, [])
                tm = re.match(r"^([-0-9.eE+]+)/([-0-9.eE+]+)/([-0-9.eE+]+)$", val)
                if tm:
                    metrics_raw[key].append([float(tm.group(1)), float(tm.group(2)), float(tm.group(3))])
                else:
                    try: metrics_raw[key].append(float(val))
                    except ValueError: pass
        nm = re.search(r"\[([A-Za-z0-9_]+)\s+p50=([0-9.]+)\s+p95=([0-9.]+)\s+max=([0-9.]+)\]", line)
        if nm:
            node_raw.setdefault(nm.group(1), []).append([float(nm.group(2)), float(nm.group(3)), float(nm.group(4))])
    metrics = {}
    for key, items in metrics_raw.items():
        if not items: continue
        if isinstance(items[0], list):
            metrics[key] = {
                "samples": len(items),
                "p50": round(median([x[0] for x in items]), 3),
                "p95": round(median([x[1] for x in items]), 3),
                "max": round(median([x[2] for x in items]), 3),
                "worstP95": round(max(x[1] for x in items), 3),
                "worstMax": round(max(x[2] for x in items), 3),
            }
        else:
            metrics[key] = {
                "samples": len(items),
                "median": round(median(items), 3),
                "max": round(max(items), 3),
            }
    nodes = {}
    for name, items in node_raw.items():
        nodes[name] = {
            "samples": len(items),
            "p50": round(median([x[0] for x in items]), 3),
            "p95": round(median([x[1] for x in items]), 3),
            "max": round(median([x[2] for x in items]), 3),
            "worstP95": round(max(x[1] for x in items), 3),
        }
    frames_delta = max(0, driver["framesAfter"] - driver["framesBefore"])
    elapsed = driver["elapsedSec"] or 1.0
    live = {
        "project": os.path.basename(project),
        "durationSec": driver["durationRequested"],
        "elapsedSec": round(elapsed, 2),
        "framesBefore": driver["framesBefore"],
        "framesAfter": driver["framesAfter"],
        "framesDelta": frames_delta,
        "measuredFps": round(frames_delta / elapsed, 1),
        "videoWidth": driver["width"], "videoHeight": driver["height"],
        "audioPeak": round(driver["audioPeak"], 4),
        "audioRunning": driver["audioRunning"],
        "audioXrun": driver["audioXrun"],
        "transportEventsDropped": driver["transportEventsDropped"],
        "perfSamples": perf_samples,
        "triggered": driver["triggered"],
        "metrics": metrics,
        "nodes": nodes,
        "stderrLog": log_path,
    }
    print("Live benchmark: perfSamples=%d frames=%d->%d (%.1f fps) triggered=%d" % (
        perf_samples, driver["framesBefore"], driver["framesAfter"], live["measuredFps"], len(driver["triggered"])))
    for key in ("ui", "frame", "comp", "prev", "node", "upload", "audio", "nodeaudio", "wake"):
        if key in metrics:
            m = metrics[key]
            print("  %-10s p50=%7.2f ms  p95=%7.2f ms  max=%8.2f ms" % (key, m["p50"], m["p95"], m["max"]))
    if nodes:
        print("  top nodes:")
        for name, m in sorted(nodes.items(), key=lambda kv: kv[1]["p95"], reverse=True)[:8]:
            print("    %-28s p50=%6.2f p95=%6.2f max=%7.2f ms" % (name, m["p50"], m["p95"], m["max"]))
    budgets = {"ui": 5.0, "comp": 8.0, "node": 8.0, "upload": 4.0, "audio": 3.2,
               "nodeaudio": 3.2, "wake": 3.0, "frame": 20.0}
    checks = []
    for key, budget in budgets.items():
        if key not in metrics: continue
        p95 = float(metrics[key]["p95"])
        if p95 <= 0.0001: continue
        status = "PASS" if p95 <= budget else ("WARN" if p95 <= budget * 1.5 else "FAIL")
        checks.append({"metric": key, "p95Ms": round(p95, 2), "budgetMs": budget, "status": status})
    if "xrun" in metrics:
        xr = float(metrics["xrun"].get("max", metrics["xrun"].get("median", 0.0)))
        checks.append({"metric": "xrun", "p95Ms": xr, "budgetMs": 0.0, "status": "PASS" if xr <= 0 else "FAIL"})
    overall = "PASS"
    if any(c["status"] == "FAIL" for c in checks): overall = "FAIL"
    elif any(c["status"] == "WARN" for c in checks): overall = "WARN"
    evaluation = {"overall": overall, "checks": checks}
    print("Evaluation: %s" % overall)
    for c in checks:
        print("  [%s] %-10s p95=%7.2f / budget %5.2f" % (c["status"], c["metric"], c["p95Ms"], c["budgetMs"]))
commit = sh(["git", "-C", root, "rev-parse", "--short", "HEAD"])
host = {
    "cpu": sh(["sysctl", "-n", "machdep.cpu.brand_string"]) if platform.system() == "Darwin" else platform.processor(),
    "cores": os.cpu_count() or 0,
    "threads": os.cpu_count() or 0,
    "ramGb": round((int(sh(["sysctl", "-n", "hw.memsize"])) if sh(["sysctl", "-n", "hw.memsize"]).isdigit() else 0) / (1024 ** 3), 1),
    "gpu": sh(["sysctl", "-n", "hw.model"]),
    "os": platform.platform(),
}
report = {
    "schema": "rona-benchmark/1",
    "generatedAt": datetime.datetime.now(datetime.timezone.utc).isoformat(),
    "gitCommit": commit,
    "host": host,
    "micro": micro,
    "live": live,
    "evaluation": evaluation,
}
json.dump(report, open(report_path, "w"), indent=2)
print("Benchmark JSON: %s" % report_path)
PY
