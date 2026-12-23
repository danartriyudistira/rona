#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace rona::perf {

/// Lightweight, opt-in performance telemetry shared by the UI, OBS video and audio threads.
/// Disabled unless RONA_PERF / RONA_PERF_LOG / RONA_PERF_HUD is set; every recording call
/// short-circuits on a cached boolean so the default path stays effectively free.
enum class Metric : size_t {
    VideoFrameInterval = 0,
    VideoComposition,
    VideoPreview,
    VideoNodeRender,
    VideoTextureUpload,
    AudioEngineBlock,
    AudioNodeBlock,
    AudioWakeLate,
    UiTick,
    Count
};

const char* metricName(Metric metric);

struct Stat {
    uint64_t count = 0;
    double lastMs = 0.0;
    double avgMs = 0.0;
    double p50Ms = 0.0;
    double p95Ms = 0.0;
    double maxMs = 0.0;
};

struct NodeStat {
    std::string name;
    Stat stat;
};

struct Snapshot {
    std::array<Stat, static_cast<size_t>(Metric::Count)> metrics{};
    std::vector<NodeStat> nodes;
    uint64_t frameDrops = 0;
    uint64_t audioXruns = 0;
    float audioPeak = 0.0f;
    float audioRms = 0.0f;
    double audioDeadlineMs = 0.0;
    double audioLatencyMs = 0.0;
};

class PerfMetrics {
public:
    static PerfMetrics& instance();

    bool enabled() const { return enabled_; }
    bool hudEnabled() const { return hudEnabled_; }
    bool logEnabled() const { return logEnabled_; }

    void record(Metric metric, double ms);
    void recordNode(const char* type, double ms);
    void addFrameDrop(uint64_t count = 1);
    void addAudioXrun(uint64_t count = 1);
    void updateAudioLevels(float peak, float rms);
    void setAudioDeadlineMs(double ms);
    void setAudioLatencyMs(double ms);

    Snapshot snapshot() const;
    void reset();

    /// Prints one line to `out` at most once per `intervalSec` of caller-supplied monotonic time.
    void logIfDue(std::FILE* out, double nowSec, double intervalSec = 1.0);
    std::string hudLine(const Snapshot& snapshot) const;

private:
    PerfMetrics();

    static constexpr size_t kRingSize = 256;
    static constexpr size_t kNodeRingSize = 128;
    static constexpr size_t kMaxNodeTypes = 64;

    struct MetricBucket {
        std::atomic<uint64_t> count{0};
        std::atomic<double> lastMs{0.0};
        std::atomic<double> maxMs{0.0};
        std::array<std::atomic<double>, kRingSize> ring{};
    };

    struct NodeBucket {
        std::string name;
        std::array<double, kNodeRingSize> ring{};
        uint64_t count = 0;
        double lastMs = 0.0;
        double maxMs = 0.0;
    };

    bool enabled_ = false;
    bool hudEnabled_ = false;
    bool logEnabled_ = false;
    std::array<MetricBucket, static_cast<size_t>(Metric::Count)> metrics_{};
    mutable std::mutex nodeMutex_;
    std::vector<NodeBucket> nodes_;
    std::atomic<uint64_t> frameDrops_{0};
    std::atomic<uint64_t> audioXruns_{0};
    std::atomic<float> audioPeak_{0.0f};
    std::atomic<float> audioRms_{0.0f};
    std::atomic<double> audioDeadlineMs_{0.0};
    std::atomic<double> audioLatencyMs_{0.0};
    double lastLogTime_ = -1.0;
};

inline PerfMetrics& perf() {
    return PerfMetrics::instance();
}

/// RAII helper for scoped timing of a single metric.
class ScopedTimer {
public:
    explicit ScopedTimer(Metric metric);
    ~ScopedTimer();

    ScopedTimer(const ScopedTimer&) = delete;
    ScopedTimer& operator=(const ScopedTimer&) = delete;

private:
    Metric metric_;
    bool active_ = false;
    int64_t startNs_ = 0;
};

/// RAII helper for one node render, recording per-node statistics and the existing
/// RONA_NODES_DEBUG slow-node log.
class NodeScopedTimer {
public:
    NodeScopedTimer(const char* type, bool recordPerf, bool debugLog);
    ~NodeScopedTimer();

    NodeScopedTimer(const NodeScopedTimer&) = delete;
    NodeScopedTimer& operator=(const NodeScopedTimer&) = delete;

private:
    const char* type_ = nullptr;
    bool perf_ = false;
    bool debug_ = false;
    int64_t startNs_ = 0;
};

} // namespace rona::perf
