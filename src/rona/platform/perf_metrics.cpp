#include "rona/platform/perf_metrics.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace rona::perf {
namespace {

int64_t nowNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

bool envSet(const char* name) {
    const char* value = std::getenv(name);
    return value != nullptr && value[0] != '\0' && std::strcmp(value, "0") != 0;
}

Stat buildStat(const double* values, size_t n, uint64_t totalCount, double lastMs, double maxMs) {
    Stat stat;
    stat.count = totalCount;
    stat.lastMs = lastMs;
    stat.maxMs = maxMs;
    if (n == 0) return stat;
    std::vector<double> sorted(values, values + n);
    std::sort(sorted.begin(), sorted.end());
    double sum = 0.0;
    for (double v : sorted) sum += v;
    stat.avgMs = sum / static_cast<double>(n);
    const size_t p50 = std::min(n - 1, static_cast<size_t>(std::floor(0.50 * static_cast<double>(n - 1))));
    const size_t p95 = std::min(n - 1, static_cast<size_t>(std::floor(0.95 * static_cast<double>(n - 1))));
    stat.p50Ms = sorted[p50];
    stat.p95Ms = sorted[p95];
    return stat;
}

} // namespace

const char* metricName(Metric metric) {
    switch (metric) {
        case Metric::VideoFrameInterval: return "video_frame";
        case Metric::VideoComposition: return "video_comp";
        case Metric::VideoPreview: return "video_prev";
        case Metric::VideoNodeRender: return "video_node";
        case Metric::VideoTextureUpload: return "video_upload";
        case Metric::AudioEngineBlock: return "audio_engine";
        case Metric::AudioNodeBlock: return "audio_node";
        case Metric::AudioWakeLate: return "audio_wake";
        case Metric::UiTick: return "ui_tick";
        case Metric::Count: break;
    }
    return "unknown";
}

PerfMetrics& PerfMetrics::instance() {
    static PerfMetrics instance;
    return instance;
}

PerfMetrics::PerfMetrics() {
    enabled_ = envSet("RONA_PERF") || envSet("RONA_PERF_LOG") || envSet("RONA_PERF_HUD");
    logEnabled_ = envSet("RONA_PERF") || envSet("RONA_PERF_LOG");
    hudEnabled_ = envSet("RONA_PERF_HUD");
    for (MetricBucket& bucket : metrics_) {
        for (auto& slot : bucket.ring) slot.store(0.0, std::memory_order_relaxed);
    }
}

void PerfMetrics::record(Metric metric, double ms) {
    if (!enabled_) return;
    const size_t index = static_cast<size_t>(metric);
    if (index >= metrics_.size()) return;
    MetricBucket& bucket = metrics_[index];
    const uint64_t seq = bucket.count.fetch_add(1, std::memory_order_relaxed);
    bucket.ring[seq % kRingSize].store(ms, std::memory_order_relaxed);
    bucket.lastMs.store(ms, std::memory_order_relaxed);
    double previous = bucket.maxMs.load(std::memory_order_relaxed);
    while (ms > previous &&
           !bucket.maxMs.compare_exchange_weak(previous, ms, std::memory_order_relaxed)) {
    }
}

void PerfMetrics::recordNode(const char* type, double ms) {
    if (!enabled_ || !type || !type[0]) return;
    const std::string_view key(type);
    std::lock_guard<std::mutex> lock(nodeMutex_);
    NodeBucket* bucket = nullptr;
    for (NodeBucket& candidate : nodes_) {
        if (candidate.name == key) {
            bucket = &candidate;
            break;
        }
    }
    if (!bucket) {
        if (nodes_.size() >= kMaxNodeTypes) return;
        nodes_.emplace_back();
        bucket = &nodes_.back();
        bucket->name.assign(key);
    }
    bucket->ring[bucket->count % kNodeRingSize] = ms;
    ++bucket->count;
    bucket->lastMs = ms;
    bucket->maxMs = std::max(bucket->maxMs, ms);
}

void PerfMetrics::addFrameDrop(uint64_t count) {
    if (!enabled_) return;
    frameDrops_.fetch_add(count, std::memory_order_relaxed);
}

void PerfMetrics::addAudioXrun(uint64_t count) {
    if (!enabled_) return;
    audioXruns_.fetch_add(count, std::memory_order_relaxed);
}

void PerfMetrics::updateAudioLevels(float peak, float rms) {
    if (!enabled_) return;
    audioPeak_.store(peak, std::memory_order_relaxed);
    audioRms_.store(rms, std::memory_order_relaxed);
}

void PerfMetrics::setAudioDeadlineMs(double ms) {
    audioDeadlineMs_.store(ms, std::memory_order_relaxed);
}

void PerfMetrics::setAudioLatencyMs(double ms) {
    audioLatencyMs_.store(ms, std::memory_order_relaxed);
}

Snapshot PerfMetrics::snapshot() const {
    Snapshot out;
    if (!enabled_) return out;
    for (size_t i = 0; i < metrics_.size(); ++i) {
        const MetricBucket& bucket = metrics_[i];
        const uint64_t count = bucket.count.load(std::memory_order_relaxed);
        double ring[kRingSize];
        const size_t n = static_cast<size_t>(std::min<uint64_t>(count, kRingSize));
        for (size_t k = 0; k < n; ++k) {
            ring[k] = bucket.ring[k].load(std::memory_order_relaxed);
        }
        out.metrics[i] =
            buildStat(ring, n, count, bucket.lastMs.load(std::memory_order_relaxed),
                      bucket.maxMs.load(std::memory_order_relaxed));
    }
    {
        std::lock_guard<std::mutex> lock(nodeMutex_);
        out.nodes.reserve(nodes_.size());
        for (const NodeBucket& bucket : nodes_) {
            const size_t n = static_cast<size_t>(std::min<uint64_t>(bucket.count, kNodeRingSize));
            NodeStat stat;
            stat.name = bucket.name;
            stat.stat = buildStat(bucket.ring.data(), n, bucket.count, bucket.lastMs, bucket.maxMs);
            out.nodes.push_back(std::move(stat));
        }
    }
    std::sort(out.nodes.begin(), out.nodes.end(),
              [](const NodeStat& a, const NodeStat& b) { return a.stat.p95Ms > b.stat.p95Ms; });
    out.frameDrops = frameDrops_.load(std::memory_order_relaxed);
    out.audioXruns = audioXruns_.load(std::memory_order_relaxed);
    out.audioPeak = audioPeak_.load(std::memory_order_relaxed);
    out.audioRms = audioRms_.load(std::memory_order_relaxed);
    out.audioDeadlineMs = audioDeadlineMs_.load(std::memory_order_relaxed);
    out.audioLatencyMs = audioLatencyMs_.load(std::memory_order_relaxed);
    return out;
}

void PerfMetrics::reset() {
    if (!enabled_) return;
    for (MetricBucket& bucket : metrics_) {
        bucket.count.store(0, std::memory_order_relaxed);
        bucket.lastMs.store(0.0, std::memory_order_relaxed);
        bucket.maxMs.store(0.0, std::memory_order_relaxed);
        for (auto& slot : bucket.ring) slot.store(0.0, std::memory_order_relaxed);
    }
    {
        std::lock_guard<std::mutex> lock(nodeMutex_);
        nodes_.clear();
    }
    frameDrops_.store(0, std::memory_order_relaxed);
    audioXruns_.store(0, std::memory_order_relaxed);
    audioPeak_.store(0.0f, std::memory_order_relaxed);
    audioRms_.store(0.0f, std::memory_order_relaxed);
    audioDeadlineMs_.store(0.0, std::memory_order_relaxed);
    audioLatencyMs_.store(0.0, std::memory_order_relaxed);
}

void PerfMetrics::logIfDue(std::FILE* out, double nowSec, double intervalSec) {
    if (!logEnabled_ || !out) return;
    if (lastLogTime_ >= 0.0 && nowSec - lastLogTime_ < intervalSec) return;
    lastLogTime_ = nowSec;
    const Snapshot snap = snapshot();
    std::fprintf(out,
                 "rona-perf ui=%.2f/%.2f/%.2f frame=%.2f/%.2f/%.2f fps=%.1f drops=%llu "
                 "comp=%.2f/%.2f/%.2f prev=%.2f/%.2f/%.2f node=%.2f/%.2f/%.2f "
                 "upload=%.2f/%.2f/%.2f audio=%.2f/%.2f/%.2f nodeaudio=%.2f/%.2f/%.2f "
                 "wake=%.2f/%.2f/%.2f xrun=%llu lat=%.1f peak=%.3f rms=%.3f",
                 snap.metrics[(size_t)Metric::UiTick].p50Ms,
                 snap.metrics[(size_t)Metric::UiTick].p95Ms,
                 snap.metrics[(size_t)Metric::UiTick].maxMs,
                 snap.metrics[(size_t)Metric::VideoFrameInterval].p50Ms,
                 snap.metrics[(size_t)Metric::VideoFrameInterval].p95Ms,
                 snap.metrics[(size_t)Metric::VideoFrameInterval].maxMs,
                 snap.metrics[(size_t)Metric::VideoFrameInterval].p50Ms > 0.0
                     ? 1000.0 / snap.metrics[(size_t)Metric::VideoFrameInterval].p50Ms
                     : 0.0,
                 static_cast<unsigned long long>(snap.frameDrops),
                 snap.metrics[(size_t)Metric::VideoComposition].p50Ms,
                 snap.metrics[(size_t)Metric::VideoComposition].p95Ms,
                 snap.metrics[(size_t)Metric::VideoComposition].maxMs,
                 snap.metrics[(size_t)Metric::VideoPreview].p50Ms,
                 snap.metrics[(size_t)Metric::VideoPreview].p95Ms,
                 snap.metrics[(size_t)Metric::VideoPreview].maxMs,
                 snap.metrics[(size_t)Metric::VideoNodeRender].p50Ms,
                 snap.metrics[(size_t)Metric::VideoNodeRender].p95Ms,
                 snap.metrics[(size_t)Metric::VideoNodeRender].maxMs,
                 snap.metrics[(size_t)Metric::VideoTextureUpload].p50Ms,
                 snap.metrics[(size_t)Metric::VideoTextureUpload].p95Ms,
                 snap.metrics[(size_t)Metric::VideoTextureUpload].maxMs,
                 snap.metrics[(size_t)Metric::AudioEngineBlock].p50Ms,
                 snap.metrics[(size_t)Metric::AudioEngineBlock].p95Ms,
                 snap.metrics[(size_t)Metric::AudioEngineBlock].maxMs,
                 snap.metrics[(size_t)Metric::AudioNodeBlock].p50Ms,
                 snap.metrics[(size_t)Metric::AudioNodeBlock].p95Ms,
                 snap.metrics[(size_t)Metric::AudioNodeBlock].maxMs,
                 snap.metrics[(size_t)Metric::AudioWakeLate].p50Ms,
                 snap.metrics[(size_t)Metric::AudioWakeLate].p95Ms,
                 snap.metrics[(size_t)Metric::AudioWakeLate].maxMs,
                 static_cast<unsigned long long>(snap.audioXruns), snap.audioLatencyMs,
                 static_cast<double>(snap.audioPeak),
                 static_cast<double>(snap.audioRms));
    size_t printed = 0;
    for (const NodeStat& node : snap.nodes) {
        if (printed >= 6) break;
        if (node.stat.p95Ms <= 0.05) continue;
        std::fprintf(out, " [%s p50=%.2f p95=%.2f max=%.2f]", node.name.c_str(),
                     node.stat.p50Ms, node.stat.p95Ms, node.stat.maxMs);
        ++printed;
    }
    std::fputc('\n', out);
    std::fflush(out);
}

std::string PerfMetrics::hudLine(const Snapshot& snap) const {
    if (!enabled_) return {};
    char buf[256];
    const Stat& frame = snap.metrics[(size_t)Metric::VideoFrameInterval];
    const double fps = frame.p50Ms > 0.0 ? 1000.0 / frame.p50Ms : 0.0;
    std::snprintf(buf, sizeof(buf),
                  "PERF %.0f fps  comp %.1f  node %.1f  ui %.1f  aud %.1f ms  xrun %llu  lat %.1f ms",
                  fps, snap.metrics[(size_t)Metric::VideoComposition].p95Ms,
                  snap.metrics[(size_t)Metric::VideoNodeRender].p95Ms,
                  snap.metrics[(size_t)Metric::UiTick].p95Ms,
                  snap.metrics[(size_t)Metric::AudioEngineBlock].p95Ms,
                  static_cast<unsigned long long>(snap.audioXruns), snap.audioLatencyMs);
    return std::string(buf);
}

ScopedTimer::ScopedTimer(Metric metric) : metric_(metric) {
    active_ = perf().enabled();
    if (active_) startNs_ = nowNs();
}

ScopedTimer::~ScopedTimer() {
    if (!active_) return;
    const double ms = static_cast<double>(nowNs() - startNs_) / 1.0e6;
    perf().record(metric_, ms);
}

NodeScopedTimer::NodeScopedTimer(const char* type, bool recordPerf, bool debugLog)
    : type_(type), perf_(recordPerf), debug_(debugLog) {
    if (perf_ || debug_) startNs_ = nowNs();
}

NodeScopedTimer::~NodeScopedTimer() {
    if (!perf_ && !debug_) return;
    const double ms = static_cast<double>(nowNs() - startNs_) / 1.0e6;
    if (perf_) perf().recordNode(type_, ms);
    if (debug_ && ms >= 1.5) std::fprintf(stderr, "nodes: %s %.1f ms\n", type_, ms);
}

} // namespace rona::perf
