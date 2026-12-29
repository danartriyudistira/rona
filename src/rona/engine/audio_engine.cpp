#include "rona/engine/audio_engine.h"
#include "rona/domain/timeline.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <numbers>
#include <thread>
#include <unordered_map>
#include <unordered_set>

#include "rona/domain/audio_idle.h"
#include "rona/domain/transport_clock.h"
#include "media/audio_peaks.h"
#include "media/audio_pcm.h"
#include "media/audio_stretch.h"
#include "media/audio_cache.h"
#include "media/audio_fft.h"
#include "media/audio_spectrum.h"
#include "media/audio_warp.h"
#include "rona/platform/preferences.h"
#include "rona/platform/asio_backend.h"
#include "rona/platform/perf_metrics.h"
#include "rona/engine/native_audio.h"
#include "rona/engine/media_source.h"

#if defined(RONA_HAVE_OBS)
#include <obs.h>
#include <util/platform.h>

#include "rona/platform/paths.h"

#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#include <timeapi.h>
#endif
#endif

namespace rona::render {
namespace {

double nowSecondsImpl() {
    using clock = std::chrono::steady_clock;
    return std::chrono::duration<double>(clock::now().time_since_epoch()).count();
}

#if defined(RONA_HAVE_OBS)

constexpr int kSampleRate = 48000;
constexpr int kChannels = 2;
constexpr int kBlockFrames = 512; ///< ~10.7 ms

uint64_t voiceKeyOf(const AudioClipSpec& spec) {
    return spec.voiceId != 0 ? spec.voiceId : spec.clipId;
}

/// One stretched clip. Every member is touched only by the audio thread.
struct Voice {
    uint64_t clipId = 0;
    uint64_t generation = 0;
    int64_t seekSerial = 0;
    std::string path;
    uint64_t nativeClipId = 0;
    const media::AudioCache* nativeCache = nullptr; ///< which cache the reader points at
    bool warpActive = false;                        ///< reader is a rendered warp cache
    uint64_t warpKey = 0;                           ///< cache identity when warpActive
    std::shared_ptr<const media::PcmReader> pcm;
    std::unique_ptr<media::StretchVoice> stretch;

    core::TransportClock clock;
    double blockStart = 0.0; ///< media position of the block about to be rendered
    float volume = 1.0f;
    float pan = 0.0f;

    double lastProduced = 0.0; ///< monotonic seconds of the last audible block
    double delayRemaining = 0.0; ///< per-trigger silence before the voice clock starts
    bool endedReported = false; ///< latched once the clock reaches the end
    float lastPeak = 0.0f;
    bool primed = false;
    int inputDirection = 0; ///< last spec.direction applied to the clock
    media::FftAnalyzer fft{kSampleRate};
    // Audio-thread only: block-ramped final gain (volume * master * pan) so clip/layer
    // sliders do not produce 30 Hz zipper steps.
    float rampGainL = 1.0f;
    float rampGainR = 1.0f;
    bool rampInit = false;
};

class Engine {
    friend class rona::render::AudioEngine;
public:
    bool start() {
        if (running_.load()) return true;
        bus_ = obs_source_create_private("rona_audio_bus", "Rona Audio", nullptr);
        if (!bus_) {
            std::fprintf(stderr, "rona-audio: could not create the bus source\n");
            return false;
        }
        // Monitoring is created on the calling thread's COM apartment (WASAPI needs it),
        // so the engine is started from the Qt main thread.
        // RONA_MONITOR_DEVICE=<substring> still overrides the saved preference for tests.
        bool deviceSelected = false;
        if (const char* want = std::getenv("RONA_MONITOR_DEVICE")) {
            struct Match {
                const char* want;
                const char* picked;
            } match{want, nullptr};
            obs_enum_audio_monitoring_devices(
                [](void* data, const char* name, const char* id) -> bool {
                    auto* m = static_cast<Match*>(data);
                    if (name && std::strstr(name, m->want) && id) {
                        m->picked = name;
                        obs_set_audio_monitoring_device(name, id);
                        return false;
                    }
                    return true;
                },
                &match);
            deviceSelected = match.picked != nullptr;
            std::fprintf(stderr, "rona-audio monitor device: %s\n",
                         match.picked ? match.picked : "not found, using default");
        }

        if (!deviceSelected) {
            const AudioPreferences& audio = Preferences::instance().audio;
            if (!audio.monitorDeviceId.empty()) {
                struct Match {
                    const std::string* id;
                    const char* picked;
                } match{&audio.monitorDeviceId, nullptr};
                obs_enum_audio_monitoring_devices(
                    [](void* data, const char* name, const char* id) -> bool {
                        auto* m = static_cast<Match*>(data);
                        if (id && m->id->compare(id) == 0 && name) {
                            m->picked = name;
                            obs_set_audio_monitoring_device(name, id);
                            return false;
                        }
                        return true;
                    },
                    &match);
                std::fprintf(stderr, "rona-audio saved monitor device: %s\n",
                             match.picked ? match.picked : "not found, using default");
            }
        }
        obs_source_set_monitoring_enabled(bus_, true);
        obs_source_set_volume(bus_, 1.0f);
        {
            const char* monitorName = nullptr;
            const char* monitorId = nullptr;
            obs_get_audio_monitoring_device(&monitorName, &monitorId);
            if (monitorName) monitorDevice_ = monitorName;
        }
        // Field diagnostic: monitoring needs an audio output device. When this prints 0
        // the engine is running but nothing can be heard.
        std::fprintf(stderr, "rona-audio bus ready monitoring=%d\n",
                     obs_audio_monitoring_available() ? 1 : 0);

        // The native backend is opt-in. If the driver/device cannot be opened, retain the
        // existing OBS monitoring path instead of making startup or playback fail.
        bool asioRequested = Preferences::instance().audio.backend == "asio";
        if (const char* backend = std::getenv("RONA_AUDIO_BACKEND"))
            asioRequested = std::strcmp(backend, "asio") == 0;
        if (asioRequested) {
            const AudioPreferences& audio = Preferences::instance().audio;
            std::string device = audio.asioDeviceName;
            if (const char* requested = std::getenv("RONA_ASIO_DEVICE"); requested && *requested)
                device = requested;
            if (device.empty()) {
                const auto available = platform::AsioBackend::devices();
                if (!available.empty()) device = available.front().name;
            }
            const double rate = audio.asioSampleRate > 0 ? audio.asioSampleRate : kSampleRate;
            const int frames = audio.asioBufferFrames > 0 ? audio.asioBufferFrames : kBlockFrames;
            std::vector<int> selectedOutputs = audio.asioOutputChannels;
            if (!device.empty() && asio_.open(device, rate, frames, &Engine::asioRenderThunk, this,
                                              selectedOutputs, audio.asioInputChannels) &&
                asio_.start()) {
                asioRead_.store(0, std::memory_order_release);
                asioWrite_.store(0, std::memory_order_release);
                asioDropped_.store(0, std::memory_order_release);
                asioUnderruns_.store(0, std::memory_order_release);
                asioReadPhase_ = 0.0;
                asioActive_.store(true, std::memory_order_release);
                std::fprintf(stderr, "rona-audio: ASIO active device=%s rate=%.0f buffer=%d outputs=%d\n",
                             device.c_str(), asio_.sampleRate(), asio_.bufferFrames(),
                             asio_.outputChannels());
            } else {
                asio_.close();
                std::fprintf(stderr, "rona-audio: ASIO unavailable; using OBS/WASAPI fallback\n");
            }
        }

        refreshMixBlockConfig();
        running_.store(true);
        if (const char* dump = std::getenv("RONA_AUDIO_DUMP"))
            if (*dump) dump_ = std::fopen(dump, "wb");
        thread_ = std::thread([this] { threadMain(); });
        decoder_ = std::thread([this] { decodeThreadMain(); });
        return true;
    }

    void shutdown() {
        asioActive_.store(false, std::memory_order_release);
        asio_.stop();
        asio_.close();
        running_.store(false);
        if (thread_.joinable()) thread_.join();
        if (dump_) {
            std::fclose(dump_);
            dump_ = nullptr;
        }
        {
            std::lock_guard<std::mutex> lock(decodeMutex_);
            decodingRunning_ = false;
        }
        decodeCv_.notify_all();
        if (decoder_.joinable()) decoder_.join();
        if (bus_) {
            obs_source_release(bus_);
            bus_ = nullptr;
        }
        voices_.clear();
        clearCache();
    }

    bool running() const { return running_.load(); }
    bool submitNodeGraphAudio(const float* left, const float* right, int frames) {
        if (!asioActive_.load(std::memory_order_acquire) || !left || !right || frames <= 0)
            return false;
        constexpr uint64_t kQueue = kNodeGraphQueueFrames;
        std::lock_guard<std::mutex> lock(nodeGraphMutex_);
        if (static_cast<uint64_t>(frames) > kQueue) return false;
        uint64_t read = nodeGraphRead_;
        const uint64_t write = nodeGraphWrite_;
        const uint64_t used = write - read;
        if (used + static_cast<uint64_t>(frames) > kQueue) {
            read = write + static_cast<uint64_t>(frames) - kQueue;
            nodeGraphRead_ = read;
            nodeGraphDropped_.fetch_add(1, std::memory_order_relaxed);
        }
        for (int i = 0; i < frames; ++i) {
            const size_t slot = static_cast<size_t>((write + static_cast<uint64_t>(i)) % kQueue);
            nodeGraphQueueL_[slot] = left[i];
            nodeGraphQueueR_[slot] = right[i];
        }
        nodeGraphWrite_ = write + static_cast<uint64_t>(frames);
        nodeGraphPending_.store(true, std::memory_order_release);
        return true;
    }
    bool registerNodeGraphAudio(NodeGraphAudioProducer* producer) {
        if (!producer || !producer->render || !running_.load(std::memory_order_acquire)) return false;
        std::lock_guard<std::mutex> lock(nodeProducerMutex_);
        for (auto& slot : nodeProducers_) {
            if (slot.load(std::memory_order_acquire) == nullptr) {
                slot.store(producer, std::memory_order_release);
                return true;
            }
        }
        return false;
    }

    void unregisterNodeGraphAudio(NodeGraphAudioProducer* producer) {
        if (!producer) return;
        bool removed = false;
        {
            std::lock_guard<std::mutex> lock(nodeProducerMutex_);
            for (auto& slot : nodeProducers_) {
                if (slot.load(std::memory_order_acquire) == producer) {
                    slot.store(nullptr, std::memory_order_release);
                    removed = true;
                }
            }
        }
        if (!removed || !running_.load(std::memory_order_acquire)) return;
        // Wait until the audio thread completes at least two block boundaries, so any
        // in-flight callback that already loaded the producer pointer has returned.
        const uint64_t startEpoch = audioEpoch_.load(std::memory_order_acquire);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
        while (running_.load(std::memory_order_acquire) &&
               audioEpoch_.load(std::memory_order_acquire) - startEpoch < 2 &&
               std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    bool switchBackend(const std::string& backend) {
        if (!running_.load()) return false;
        if (backend == "obs") {
            asioActive_.store(false, std::memory_order_release);
            asio_.stop();
            asio_.close();
            asioRead_.store(0, std::memory_order_release);
            asioWrite_.store(0, std::memory_order_release);
            asioReadPhase_ = 0.0;
            refreshMixBlockConfig();
            return true;
        }
        if (backend != "asio" || asioActive_.load(std::memory_order_acquire)) return false;
        const AudioPreferences& audio = Preferences::instance().audio;
        std::string device = audio.asioDeviceName;
        if (device.empty()) {
            const auto available = platform::AsioBackend::devices();
            if (!available.empty()) device = available.front().name;
        }
        std::vector<int> selectedOutputs = audio.asioOutputChannels;
        if (device.empty() ||
            !asio_.open(device, audio.asioSampleRate > 0 ? audio.asioSampleRate : kSampleRate,
                        audio.asioBufferFrames > 0 ? audio.asioBufferFrames : kBlockFrames,
                        &Engine::asioRenderThunk, this, selectedOutputs,
                        audio.asioInputChannels) || !asio_.start()) {
            asio_.close();
            return false;
        }
        asioRead_.store(0, std::memory_order_release);
        asioWrite_.store(0, std::memory_order_release);
        asioDropped_.store(0, std::memory_order_release);
        asioUnderruns_.store(0, std::memory_order_release);
        asioReadPhase_ = 0.0;
        asioActive_.store(true, std::memory_order_release);
        refreshMixBlockConfig();
        return true;
    }

    void refreshMixBlockConfig() {
        if (asioActive_.load(std::memory_order_acquire)) {
            const int hwFrames = std::max(1, asio_.bufferFrames());
            mixBlockFrames_.store(std::clamp(hwFrames, 64, kBlockFrames),
                                  std::memory_order_relaxed);
            const int target = std::clamp(hwFrames + std::max(32, hwFrames / 4), 128,
                                          static_cast<int>(kAsioQueueFrames / 2));
            asioTargetFrames_.store(static_cast<uint64_t>(target), std::memory_order_relaxed);
        } else {
            mixBlockFrames_.store(kBlockFrames, std::memory_order_relaxed);
            asioTargetFrames_.store(1024, std::memory_order_relaxed);
        }
        // Test/benchmark override: RONA_AUDIO_BLOCK=64|128|256|512 forces the mixer block
        // size without requiring an ASIO device. Ignored outside the supported range.
        if (const char* forced = std::getenv("RONA_AUDIO_BLOCK")) {
            const int requested = std::atoi(forced);
            if (requested >= 64 && requested <= kBlockFrames)
                mixBlockFrames_.store(requested, std::memory_order_relaxed);
        }
        perf::perf().setAudioLatencyMs(estimatedOutputLatencyMs());
    }

    int mixBlockFrames() const {
        return mixBlockFrames_.load(std::memory_order_relaxed);
    }

    double estimatedOutputLatencyMs() const {
        const int mixFrames =
            std::clamp(mixBlockFrames_.load(std::memory_order_relaxed), 64, kBlockFrames);
        if (!asioActive_.load(std::memory_order_acquire))
            return static_cast<double>(mixFrames) * 1000.0 / kSampleRate;
        const int hwFrames = std::max(1, asio_.bufferFrames());
        const double deviceRate = std::max(1.0, asio_.sampleRate());
        const double deviceMs = static_cast<double>(hwFrames) * 1000.0 / deviceRate;
        const double queueMs =
            static_cast<double>(asioTargetFrames_.load(std::memory_order_relaxed)) * 1000.0 /
            kSampleRate;
        const double mixerMs = static_cast<double>(mixFrames) * 1000.0 / kSampleRate;
        return deviceMs + queueMs + mixerMs;
    }

    void setMasterOutputPair(int pair) {
        masterOutputPair_.store(std::clamp(pair, 0, 31), std::memory_order_release);
    }

    bool setMonitoringDevice(const std::string& name, const std::string& id) {
        if (name.empty() || id.empty()) return false;
        if (!obs_set_audio_monitoring_device(name.c_str(), id.c_str())) return false;
        monitorDevice_ = name;
        return true;
    }

    void playTestTone() {
        testTonePhase_.store(0.0);
        testToneSamples_.store(kSampleRate);
    }

    void setMetronomeEnabled(bool enabled) {
        metronomeEnabled_.store(enabled, std::memory_order_relaxed);
    }

    bool metronomeEnabled() const {
        return metronomeEnabled_.load(std::memory_order_relaxed);
    }

    void setMetronomeBpm(double bpm) {
        metronomeBpm_.store(std::clamp(bpm, 20.0, 300.0), std::memory_order_relaxed);
    }

    void setTransportPaused(bool paused) {
        transportPaused_.store(paused, std::memory_order_relaxed);
    }

    void resyncTransport(double beat) {
        const double target = std::max(0.0, beat);
        pendingTransportResyncBeat_.store(target, std::memory_order_relaxed);
        transportBeatPublished_.store(target, std::memory_order_release);
        pendingTransportResync_.store(true, std::memory_order_release);
    }

    double transportBeat() const {
        return transportBeatPublished_.load(std::memory_order_acquire);
    }

    void setFftGain(float gain) {
        fftGain_.store(std::clamp(gain, 0.0f, 2.0f), std::memory_order_relaxed);
    }

    float fftGain() const { return fftGain_.load(std::memory_order_relaxed); }

    void setScene(std::vector<AudioClipSpec> clips, float master) {
        std::vector<std::string> paths;
        std::vector<std::string> directPaths;
        auto scene = std::make_shared<Scene>();
        scene->clips = std::move(clips);
        scene->master = master;
        paths.reserve(scene->clips.size());
        directPaths.reserve(scene->clips.size());
        std::unordered_set<uint64_t> wanted;
        std::vector<const AudioClipSpec*> warpClips;
        for (const AudioClipSpec& clip : scene->clips) {
            if (clip.path.empty()) continue;
            if (clip.directPcm) directPaths.push_back(clip.path);
            else paths.push_back(clip.path);
            if (warpActiveFor(clip)) {
                wanted.insert(warpKeyOf(clip));
                warpClips.push_back(&clip);
            }
        }
        publishScene(scene);
        // Cooked audio sidecars are raw f32 PCM: map them directly on the caller thread
        // instead of queueing an FFmpeg decode.
        if (!directPaths.empty()) {
            std::lock_guard<std::mutex> lock(decodeMutex_);
            for (const std::string& path : directPaths) {
                if (decoded_.count(path)) continue;
                std::shared_ptr<const media::PcmClip> pcm = media::PcmClip::open(path);
                if (pcm) {
                    decoded_[path] = std::move(pcm);
                    failed_.erase(path);
                    empty_.erase(path);
                } else {
                    ++failed_[path];
                }
            }
        }
        // Update the wanted warp set and prune derived caches / stale requests before
        // queueing new builds, so a marker drag never accumulates old caches.
        {
            std::lock_guard<std::mutex> lock(decodeMutex_);
            warpWanted_ = std::move(wanted);
            for (auto it = warpCaches_.begin(); it != warpCaches_.end();) {
                if (warpWanted_.count(it->first)) ++it;
                else it = warpCaches_.erase(it);
            }
            for (auto it = warpFailed_.begin(); it != warpFailed_.end();) {
                if (warpWanted_.count(it->first)) ++it;
                else it = warpFailed_.erase(it);
            }
            warpQueue_.erase(
                std::remove_if(warpQueue_.begin(), warpQueue_.end(),
                               [this](const WarpRequest& request) {
                                   return !warpWanted_.count(request.key);
                               }),
                warpQueue_.end());
            queuedWarpKeys_.clear();
            for (const WarpRequest& request : warpQueue_) queuedWarpKeys_.insert(request.key);
        }
        // Warm the cache from the caller's thread: a decode or warp render never blocks
        // the mixer.
        for (const std::string& path : paths) requestDecode(path);
        for (const AudioClipSpec* clip : warpClips) requestWarp(*clip);
        publishIntents(*scene);
    }

    bool ownsAudio(uint64_t clipId) const {
        std::lock_guard<std::mutex> lock(statusMutex_);
        const auto it = status_.find(clipId);
        return it != status_.end() && it->second.decoded && it->second.playing;
    }

    bool nativeShouldBeMuted(uint64_t clipId) const {
        // If libobs never consumes the bus (broken monitoring on this machine), muting the
        // native source would leave the user with silence. Fall back to native playback
        // after a grace period instead of guessing.
        if (nowSecondsImpl() - lastConsumed_.load() > 2.0) return false;
        std::lock_guard<std::mutex> lock(statusMutex_);
        const auto it = status_.find(clipId);
        if (it == status_.end()) return false;
        // Mute as soon as the engine intends to own the clip: decoding or decoded. That
        // leaves a short silence instead of a pitch-shifted passage before handover.
        return it->second.decoded || it->second.pending;
    }

    AudioClipStatus status(uint64_t clipId) const {
        std::lock_guard<std::mutex> lock(statusMutex_);
        const auto it = status_.find(clipId);
        return it != status_.end() ? it->second : AudioClipStatus{};
    }

    float peak() const { return peak_.load(); }
    int activeVoices() const { return active_.load(); }
    std::array<float, 3> compositionFft() const {
        return {compFft_[0].load(std::memory_order_relaxed),
                compFft_[1].load(std::memory_order_relaxed),
                compFft_[2].load(std::memory_order_relaxed)};
    }
    std::array<float, 3> clipFft(uint64_t clipId) const {
        std::lock_guard<std::mutex> lock(fftMutex_);
        const auto it = clipFft_.find(clipId);
        return it != clipFft_.end() ? it->second : std::array<float, 3>{0.0f, 0.0f, 0.0f};
    }
    double takeMaxOffsetMs() { return offsetMs_.exchange(0.0); }

    /// Audio-only bus source, so the composition scene can hold it (that is what makes
    /// libobs treat it as an active source and mix it into monitoring).
    void* busSource() const { return bus_; }

    Playhead playhead(uint64_t clipId) const {
        std::lock_guard<std::mutex> lock(playheadMutex_);
        const auto it = playheads_.find(clipId);
        return it != playheads_.end() ? it->second : Playhead{};
    }

    void requestSeek(uint64_t clipId, double seconds) {
        std::lock_guard<std::mutex> lock(seekMutex_);
        seeks_[clipId] = seconds;
        pendingSeeks_.fetch_add(1, std::memory_order_release);
    }

    void requestSeekSource(uint64_t clipId, double sourceSeconds) {
        double target = sourceSeconds;
        {
            std::lock_guard<std::mutex> lock(scenePublishMutex_);
            if (sceneOwner_) {
                for (const AudioClipSpec& spec : sceneOwner_->clips) {
                    if (spec.clipId != clipId) continue;
                    if (warpActiveFor(spec)) {
                        target = core::audioWarpCacheSecondsAtSource(
                            spec.warpMarkers, spec.warpPlayStart, spec.warpPlayEnd,
                            spec.projectBpm, sourceSeconds, 48000.0);
                    }
                    break;
                }
            }
        }
        requestSeek(clipId, target);
    }

    /// What libobs actually does with the audio we push: `pending` true means the mixer
    /// is not consuming our blocks (silence), and `sourceNs` is the timestamp it holds.
    BusDiagnostics busDiagnostics() {
        BusDiagnostics diagnostics;
        diagnostics.pushedNs = pushedTs_.load();
        diagnostics.device = monitorDevice_;
        if (bus_) {
            diagnostics.sourceNs = obs_source_get_audio_timestamp(bus_);
            diagnostics.pending = obs_source_audio_pending(bus_);
        }
        return diagnostics;
    }

    void dropCachedPath(const std::string& path) {
        if (path.empty()) return;
        std::lock_guard<std::mutex> lock(decodeMutex_);
        decoded_.erase(path);
        failed_.erase(path);
        empty_.erase(path);
        peaks_.erase(path);
        peaksWanted_.erase(path);
    }

    void clearCache() {
        std::lock_guard<std::mutex> lock(decodeMutex_);
        decoded_.clear();
        empty_.clear();
        decoding_.clear();
        failed_.clear();
        queue_.clear();
        peaksQueue_.clear();
        peaksWanted_.clear();
        peaks_.clear();
        warpQueue_.clear();
        queuedWarpKeys_.clear();
        warpInFlight_.clear();
        warpWanted_.clear();
        warpFailed_.clear();
        warpCaches_.clear();
    }

    LayerSynthEngine& layerSynth() { return layerSynth_; }
    bool asioActive() const { return asioActive_.load(std::memory_order_acquire); }
    std::vector<platform::AsioChannelInfo> asioOutputChannels() const {
        return asio_.outputChannelInfo();
    }
    std::vector<platform::AsioChannelInfo> asioInputChannels() const {
        return asio_.inputChannelInfo();
    }
    double asioSampleRate() const { return asio_.sampleRate(); }
    int asioBufferFrames() const { return asio_.bufferFrames(); }
    int masterOutputPair() const { return masterOutputPair_.load(std::memory_order_acquire); }
    uint64_t asioUnderruns() const { return asioUnderruns_.load(std::memory_order_relaxed); }
    uint64_t asioDroppedBlocks() const { return asioDropped_.load(std::memory_order_relaxed); }
    uint64_t asioQueueFrames() const {
        return asioWrite_.load(std::memory_order_acquire) -
               asioRead_.load(std::memory_order_acquire);
    }
    uint64_t nodeGraphQueueFrames() const {
        std::lock_guard<std::mutex> lock(nodeGraphMutex_);
        return nodeGraphWrite_ - nodeGraphRead_;
    }
    uint64_t nodeGraphDroppedBlocks() const {
        return nodeGraphDropped_.load(std::memory_order_relaxed);
    }

private:
    struct Scene {
        std::vector<AudioClipSpec> clips;
        float master = 1.0f;
    };

    struct WarpRequest {
        uint64_t key = 0;
        std::string path;
        media::WarpRenderParams params;
    };

    // --- warp cache inputs -------------------------------------------------

    static media::WarpRenderParams warpParamsOf(const AudioClipSpec& spec) {
        media::WarpRenderParams params;
        params.path = spec.path;
        params.markers.reserve(spec.warpMarkers.size());
        for (const core::AudioWarpMarker& marker : spec.warpMarkers)
            params.markers.push_back({marker.source_frame, marker.beat});
        params.playStart = spec.warpPlayStart;
        params.playEnd = spec.warpPlayEnd;
        params.warpBeats = spec.warpBeats;
        params.mode = spec.warpMode;
        params.bpm = spec.projectBpm;
        params.pitch = spec.warpPitch;
        params.outputSampleRate = kSampleRate;
        return params;
    }

    static bool warpActiveFor(const AudioClipSpec& spec) {
        if (!spec.warpEnabled || spec.path.empty() || spec.nativeClipId != 0) return false;
        return media::warpParamsValid(warpParamsOf(spec));
    }

    static uint64_t warpKeyOf(const AudioClipSpec& spec) {
        return media::warpCacheKey(warpParamsOf(spec));
    }

    /// Maps a position in the warped cache timeline back to source-media seconds using
    /// the clip's marker map (used to retime video to the warped audio).
    static double warpSourceSecondsFor(const AudioClipSpec& spec, double cacheSeconds) {
        return core::audioWarpSourceSecondsAt(spec.warpMarkers, spec.warpPlayStart,
                                              spec.warpPlayEnd, spec.projectBpm, cacheSeconds,
                                              48000.0);
    }

    // --- decode / warp cache ----------------------------------------------

    void requestDecode(const std::string& path) {
        {
            std::lock_guard<std::mutex> lock(decodeMutex_);
            if (decoded_.count(path) || empty_.count(path) || decoding_.count(path)) return;
            // Transient failures (ffmpeg missing, decode error) are retried, but not more
            // than once every few seconds, so a bad file cannot spin the decoder.
            const auto failed = failed_.find(path);
            if (failed != failed_.end() && failed->second >= 2) return; // give up, keep native
            decoding_.insert(path);
            queue_.push_back(path);
        }
        decodeCv_.notify_one();
    }

    void requestWarp(const AudioClipSpec& spec) {
        if (!warpActiveFor(spec)) return;
        media::WarpRenderParams params = warpParamsOf(spec);
        const uint64_t key = media::warpCacheKey(params);
        {
            std::lock_guard<std::mutex> lock(decodeMutex_);
            if (warpCaches_.count(key) || queuedWarpKeys_.count(key) ||
                warpInFlight_.count(key))
                return;
            const auto failed = warpFailed_.find(key);
            if (failed != warpFailed_.end() && failed->second >= 2) return;
            WarpRequest request;
            request.key = key;
            request.path = spec.path;
            request.params = std::move(params);
            warpQueue_.push_back(std::move(request));
            queuedWarpKeys_.insert(key);
        }
        requestDecode(spec.path);
        decodeCv_.notify_one();
    }

    std::shared_ptr<const media::PcmClip> lookupPcm(const std::string& path) {
        std::lock_guard<std::mutex> lock(decodeMutex_);
        const auto it = decoded_.find(path);
        return it != decoded_.end() ? it->second : nullptr;
    }

    /// True while the engine still intends to decode this path. Caller holds decodeMutex_.
    bool decodePendingLocked(const std::string& path) const {
        if (decoded_.count(path)) return false;
        if (empty_.count(path)) return false;
        const auto failed = failed_.find(path);
        if (failed != failed_.end() && failed->second >= 2) return false;
        return true;
    }

    /// Status of a warped clip while holding decodeMutex_. `decoded` becomes true once
    /// the warp cache exists; `pending` stays true while source decode or the cache
    /// build is still in flight (native audio must stay muted). A twice-failed build
    /// clears both so OBS native playback can take over instead of leaving silence.
    void warpStatusLocked(const AudioClipSpec& spec, bool& decoded, bool& pending) const {
        if (!decoded) pending = pending || decodePendingLocked(spec.path);
        if (!warpActiveFor(spec)) return;
        if (!decoded_.count(spec.path)) {
            // Source decode status already decides pending/decoded.
            decoded = false;
            return;
        }
        const uint64_t key = warpKeyOf(spec);
        if (warpCaches_.count(key)) {
            decoded = true;
            pending = false;
            return;
        }
        const auto failed = warpFailed_.find(key);
        if (failed != warpFailed_.end() && failed->second >= 2) {
            decoded = false;
            pending = false; // fall back to native playback
            return;
        }
        decoded = false;
        pending = true;
    }

    void decodeThreadMain() {
        const std::string cacheDir = Paths::cacheDir().toStdString();
        std::unique_lock<std::mutex> lock(decodeMutex_);
        while (decodingRunning_) {
            decodeCv_.wait(lock, [this] {
                return !queue_.empty() || !peaksQueue_.empty() || !warpQueue_.empty() ||
                       !decodingRunning_;
            });
            if (!decodingRunning_ && queue_.empty() && peaksQueue_.empty() &&
                warpQueue_.empty())
                break;
            if (!queue_.empty()) {
                const std::string path = queue_.front();
                queue_.pop_front();
                lock.unlock();

                std::string reason;
                const std::string cache = media::decodeAudioCache(path, cacheDir, &reason);
                std::shared_ptr<const media::PcmClip> pcm =
                    cache.empty() ? nullptr : media::PcmClip::open(cache);
                if (std::getenv("RONA_AUDIO_LOG")) {
                    std::fprintf(stderr, "rona-audio decode %.60s -> %s\n", path.c_str(),
                                 pcm ? "ok"
                                     : (reason.empty() ? "could not map the cache"
                                                       : reason.c_str()));
                }

                lock.lock();
                decoding_.erase(path);
                if (pcm) {
                    decoded_[path] = std::move(pcm);
                    failed_.erase(path);
                    empty_.erase(path);
                    if (peaksWanted_.count(path) &&
                        std::find(peaksQueue_.begin(), peaksQueue_.end(), path) ==
                            peaksQueue_.end())
                        peaksQueue_.push_back(path);
                } else if (reason == "no audio track") {
                    // A genuinely silent file: do not retry every tick.
                    empty_.insert(path);
                } else {
                    ++failed_[path];
                }
                continue;
            }

            if (!peaksQueue_.empty()) {
                const std::string path = peaksQueue_.front();
                peaksQueue_.pop_front();
                std::shared_ptr<const media::PcmClip> pcm;
                if (const auto it = decoded_.find(path); it != decoded_.end())
                    pcm = it->second;
                lock.unlock();
                std::shared_ptr<media::AudioPeaks> peaks;
                if (pcm) {
                    media::AudioPeaks built = media::buildAudioPeaks(*pcm);
                    if (built.valid())
                        peaks = std::make_shared<media::AudioPeaks>(std::move(built));
                }
                lock.lock();
                peaks_[path] = std::move(peaks);
                continue;
            }

            // Warp cache build: sources are decoded ahead of warp requests (queue_ has
            // priority above), so the source PCM is normally available here.
            WarpRequest request = std::move(warpQueue_.front());
            warpQueue_.pop_front();
            queuedWarpKeys_.erase(request.key);
            warpInFlight_.insert(request.key);
            std::shared_ptr<const media::PcmClip> source;
            if (const auto it = decoded_.find(request.path); it != decoded_.end())
                source = it->second;
            lock.unlock();

            std::string reason;
            std::shared_ptr<const media::WarpedPcm> built;
            if (source) {
                built = media::renderWarpCache(source, request.params, &reason);
            } else {
                reason = "source not decoded";
            }
            if (std::getenv("RONA_AUDIO_LOG")) {
                std::fprintf(stderr, "rona-audio warp %.52s -> %s\n", request.path.c_str(),
                             built ? "ok" : (reason.empty() ? "failed" : reason.c_str()));
            }

            lock.lock();
            warpInFlight_.erase(request.key);
            if (built) {
                if (warpWanted_.count(request.key)) {
                    warpCaches_[request.key] = std::move(built);
                    warpFailed_.erase(request.key);
                }
            } else if (warpWanted_.count(request.key)) {
                ++warpFailed_[request.key];
            }
        }
    }

    // --- mixing -----------------------------------------------------------

    /// One audible click on the same sample-accurate transport beat as node graph AV
    /// templates. `blockStartBeat` is the master beat at sample 0 of this block. Clicks land
    /// on integer beats 0, 1, 2, 3... with beat 0 (and every 4th) accented, and the next click
    /// is tracked in beat units so a tempo change never shifts or drops a click.
    void renderTransportMetronome(float* mixL, float* mixR, int frames, double blockStartBeat,
                                  double bpm, bool paused) {
        if (!metronomeEnabled_.load(std::memory_order_relaxed)) {
            metronomeSamplesLeft_ = 0;
            metronomeEnabledPrev_ = false;
            return;
        }
        if (paused) {
            metronomeSamplesLeft_ = 0;
            if (!metronomeEnabledPrev_) {
                // Enabled while transport is paused: anchor to the next beat at/after the
                // frozen phase instead of replaying missed clicks on resume.
                const double next = std::ceil(blockStartBeat - 1e-9);
                nextClickBeat_ = next > 0.0 ? next : 0.0;
            }
            metronomeEnabledPrev_ = true;
            return;
        }
        if (!metronomeEnabledPrev_) {
            // Start on the next integer beat at or after the current transport phase.
            const double next = std::ceil(blockStartBeat - 1e-9);
            nextClickBeat_ = next > 0.0 ? next : 0.0;
            metronomeEnabledPrev_ = true;
        }
        const double beatsPerSample = (bpm / 60.0) / kSampleRate;
        const float gain = std::clamp(metronomeGain_.load(std::memory_order_relaxed), 0.0f, 2.0f) *
                           0.12f;
        double beat = blockStartBeat;
        for (int i = 0; i < frames; ++i) {
            while (beat + 1e-12 >= nextClickBeat_) {
                const long long step = static_cast<long long>(std::llround(nextClickBeat_));
                metronomeSamplesLeft_ = static_cast<int>(kSampleRate * 0.045);
                metronomePhase_ = 0.0;
                metronomeAccent_ = (step % 4) == 0;
                nextClickBeat_ += 1.0;
            }
            if (metronomeSamplesLeft_ > 0) {
                const float env = static_cast<float>(metronomeSamplesLeft_) /
                                  static_cast<float>(kSampleRate * 0.045);
                const double hz = metronomeAccent_ ? 1850.0 : 1250.0;
                const float sample = static_cast<float>(std::sin(metronomePhase_) * env * gain);
                metronomePhase_ += 2.0 * std::numbers::pi * hz / kSampleRate;
                --metronomeSamplesLeft_;
                mixL[i] += sample;
                mixR[i] += sample;
            }
            beat += beatsPerSample;
        }
    }

    void collectScheduledTransportEvents(double blockStartBeat, double blockBeats, int frames,
                                         bool paused) {
        syntetika::core::DueTransportEvent due[16];
        size_t count = 0;
        {
            std::unique_lock<std::mutex> lock(transportEventsMutex_, std::try_to_lock);
            if (!lock.owns_lock()) return;
            count = transportScheduler_.collectDueInto(blockStartBeat, blockBeats, frames,
                                                       paused, due, 16);
        }
        if (count == 0) return;
        uint32_t write = dueEventsWrite_.load(std::memory_order_relaxed);
        const uint32_t read = dueEventsRead_.load(std::memory_order_acquire);
        for (size_t i = 0; i < count; ++i) {
            if (write - read >= kDueEventRing) {
                transportEventsDropped_.fetch_add(1, std::memory_order_relaxed);
                continue;
            }
            dueEvents_[write % kDueEventRing] = due[i];
            const double offsetMs =
                static_cast<double>(due[i].offsetSamples) * 1000.0 / static_cast<double>(kSampleRate);
            lastTransportEventOffsetMs_.store(offsetMs, std::memory_order_relaxed);
            double prevMax = maxTransportEventOffsetMs_.load(std::memory_order_relaxed);
            while (offsetMs > prevMax &&
                   !maxTransportEventOffsetMs_.compare_exchange_weak(
                       prevMax, offsetMs, std::memory_order_relaxed)) {
            }
            ++write;
        }
        dueEventsWrite_.store(write, std::memory_order_release);
        transportEventsFired_.fetch_add(count, std::memory_order_relaxed);
    }

    void threadMain() {
#if defined(_WIN32)
        timeBeginPeriod(1);
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
#endif
        std::vector<float> mixL(kBlockFrames);
        std::vector<float> mixR(kBlockFrames);
        std::vector<float> voiceL(kBlockFrames);
        std::vector<float> voiceR(kBlockFrames);
        layerClipFftScratch_.reserve(64);
        // libobs audio timestamps are on the os_gettime_ns() clock; steady_clock has a
        // different epoch, and a mismatch makes OBS discard every block (silence).
        uint64_t timestamp = os_gettime_ns();

        auto next = std::chrono::steady_clock::now();
        while (running_.load()) {
            // Follows the ASIO device buffer (64/128/256/512) so the mixer and low-latency
            // device callback run on the same block cadence; 512 frames otherwise.
            const int frames = std::clamp(mixBlockFrames_.load(std::memory_order_relaxed), 64,
                                          kBlockFrames);
            const double blockDeadlineMs =
                static_cast<double>(frames) * 1000.0 / kSampleRate;
            perf::perf().setAudioDeadlineMs(blockDeadlineMs);
            perf::perf().setAudioLatencyMs(estimatedOutputLatencyMs());
            const bool perfOn = perf::perf().enabled();
            std::chrono::steady_clock::time_point blockStart{};
            if (perfOn) blockStart = std::chrono::steady_clock::now();
            const double transportBpm =
                std::clamp(metronomeBpm_.load(std::memory_order_relaxed), 20.0, 300.0);
            const bool transportPaused =
                transportPaused_.load(std::memory_order_relaxed);
            if (pendingTransportResync_.exchange(false, std::memory_order_acq_rel)) {
                // Hard transport resync: restart the master beat together with the
                // metronome click grid; node-graph producers and DAW layers receive this
                // same blockStartBeat below so every subsystem restarts on one sample.
                transportBeat_ = std::max(0.0, pendingTransportResyncBeat_.load(
                                                    std::memory_order_relaxed));
                transportBeatPublished_.store(transportBeat_, std::memory_order_release);
                metronomeSamplesLeft_ = 0;
                metronomeEnabledPrev_ = false;
                metronomePhase_ = 0.0;
                nextClickBeat_ = 0.0;
            }
            const double blockStartBeat = transportBeat_;
            // G2.3: execute due transport boundaries before mixing this block. The events are
            // stamped with their sample offset inside the block and drained by the Session
            // controller/UI executor on its next tick.
            collectScheduledTransportEvents(
                blockStartBeat,
                static_cast<double>(frames) * (transportBpm / 60.0) / static_cast<double>(kSampleRate),
                frames, transportPaused);

            const Scene* scene = sceneRaw_.load(std::memory_order_acquire);
            // Idle fast path: nothing for the engine to mix (no engine clips, node-graph
            // producers, metronome, test tone or ASIO queue). Skip the per-block clears,
            // mixing, FFT and obs_source_output_audio; libobs simply outputs silence on the
            // bus. Keep the bus-health timestamp fresh if it has ever consumed audio so the
            // native-playback fallback does not trip after a long idle period.
            core::AudioIdleInputs idleInputs;
            idleInputs.sceneHasClips = scene && !scene->clips.empty();
            idleInputs.layerSynthNeedsRender = layerSynth_.needsRender();
            idleInputs.asioActive = asioActive_.load(std::memory_order_acquire);
            idleInputs.metronomeEnabled = metronomeEnabled_.load(std::memory_order_relaxed);
            idleInputs.testTonePending = testToneSamples_.load(std::memory_order_relaxed) != 0;
            idleInputs.nodeGraphPending = nodeGraphPending_.load(std::memory_order_acquire);
            for (const auto& slot : nodeProducers_) {
                if (slot.load(std::memory_order_acquire)) {
                    idleInputs.anyNodeProducer = true;
                    break;
                }
            }
            const bool engineIdle = core::shouldSkipAudioBlock(idleInputs);
            if (engineIdle) {
                // Let visual spectrum analyzers decay to the floor while the engine is idle.
                media::SpectrumTap::instance().pushSilence(frames);
                if (lastConsumed_.load(std::memory_order_relaxed) > 0.0)
                    lastConsumed_.store(nowSecondsImpl(), std::memory_order_relaxed);
                // G5.3: the master beat must keep moving even while the mix is skipped;
                // otherwise a quantised launch/trigger queued from an idle transport would
                // wait forever for a boundary that never arrives.
                if (!transportPaused) {
                    transportBeat_ =
                        blockStartBeat +
                        static_cast<double>(frames) * (transportBpm / 60.0) / kSampleRate;
                }
                transportBeatPublished_.store(transportBeat_, std::memory_order_release);
            } else {
            if (scene) {
                renderScene(*scene, mixL.data(), mixR.data(), frames, voiceL.data(),
                            voiceR.data(), blockStartBeat, transportPaused);
            } else {
                std::fill(mixL.begin(), mixL.begin() + frames, 0.0f);
                std::fill(mixR.begin(), mixR.begin() + frames, 0.0f);
                directActive_.fill(false);
                for (size_t pair = 0; pair < kMaxDirectOutputPairs; ++pair) {
                    std::fill_n(directL_[pair].begin(), frames, 0.0f);
                    std::fill_n(directR_[pair].begin(), frames, 0.0f);
                }
            }

            renderTransportMetronome(mixL.data(), mixR.data(), frames, blockStartBeat,
                                     transportBpm, transportPaused);
            renderNodeGraphProducers(mixL.data(), mixR.data(), frames, blockStartBeat,
                                     transportBpm, transportPaused);
            consumeNodeGraphAudio(mixL.data(), mixR.data(), frames);
            if (!transportPaused) {
                transportBeat_ =
                    blockStartBeat +
                    static_cast<double>(frames) * (transportBpm / 60.0) / kSampleRate;
            }
            transportBeatPublished_.store(transportBeat_, std::memory_order_release);

            // Preference "Test" tone: one second of 440 Hz added after the normal mix so it
            // is audible even when no clip is playing.
            int toneFrames = testToneSamples_.load(std::memory_order_relaxed);
            if (toneFrames > 0) {
                const int toneCount = std::min(toneFrames, frames);
                double phase = testTonePhase_.load(std::memory_order_relaxed);
                const double step = 440.0 / static_cast<double>(kSampleRate);
                for (int i = 0; i < toneCount; ++i) {
                    const float sample =
                        0.16f * static_cast<float>(std::sin(phase * 6.283185307179586));
                    mixL[static_cast<size_t>(i)] += sample;
                    mixR[static_cast<size_t>(i)] += sample;
                    phase += step;
                    if (phase >= 1.0) phase -= 1.0;
                }
                testTonePhase_.store(phase, std::memory_order_relaxed);
                testToneSamples_.fetch_sub(toneCount, std::memory_order_relaxed);
            }

            media::SpectrumTap::instance().pushStereoPlanar(mixL.data(), mixR.data(), frames);
            pushAudio(mixL.data(), mixR.data(), frames, timestamp,
                      &directL_, &directR_, kMaxDirectOutputPairs);
            if (perfOn) {
                const double ms = std::chrono::duration<double, std::milli>(
                                      std::chrono::steady_clock::now() - blockStart)
                                      .count();
                perf::perf().record(perf::Metric::AudioEngineBlock, ms);
                if (ms > blockDeadlineMs) perf::perf().addAudioXrun();
                float peak = 0.0f;
                double sum = 0.0;
                for (int i = 0; i < frames; ++i) {
                    peak = std::max(peak, std::max(std::fabs(mixL[static_cast<size_t>(i)]),
                                                   std::fabs(mixR[static_cast<size_t>(i)])));
                    sum += static_cast<double>(mixL[static_cast<size_t>(i)]) *
                               mixL[static_cast<size_t>(i)] +
                           static_cast<double>(mixR[static_cast<size_t>(i)]) *
                               mixR[static_cast<size_t>(i)];
                }
                perf::perf().updateAudioLevels(
                    peak, static_cast<float>(std::sqrt(sum / (2.0 * frames))));
            }
            }

            timestamp += static_cast<uint64_t>(frames) * 1000000000ull / kSampleRate;
            next += std::chrono::microseconds(static_cast<long long>(frames) *
                                              1000000ll / kSampleRate);
            audioEpoch_.fetch_add(1, std::memory_order_release);
            const auto now = std::chrono::steady_clock::now();
            if (next < now - std::chrono::milliseconds(200)) next = now; // never spiral
            std::this_thread::sleep_until(next);
            // Scheduling lateness: if the UI/OS starves this thread past the block
            // deadline, the block render itself may still be fast (no xrun) while the
            // device audibly drops. Record how late we woke past `next`.
            const double wakeLateMs =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - next)
                    .count();
            perf::perf().record(perf::Metric::AudioWakeLate, std::max(0.0, wakeLateMs));
        }
#if defined(_WIN32)
        timeEndPeriod(1);
#endif
    }

    void publishScene(std::shared_ptr<const Scene> scene) {
        const uint64_t epoch = audioEpoch_.load(std::memory_order_relaxed);
        std::lock_guard<std::mutex> lock(scenePublishMutex_);
        if (sceneOwner_) {
            retiredScenes_.emplace_back(std::move(sceneOwner_), epoch);
        }
        sceneOwner_ = std::move(scene);
        sceneRaw_.store(sceneOwner_.get(), std::memory_order_release);
        const uint64_t nowEpoch = audioEpoch_.load(std::memory_order_relaxed);
        const bool running = running_.load(std::memory_order_acquire);
        auto& retired = retiredScenes_;
        retired.erase(
            std::remove_if(retired.begin(), retired.end(),
                           [&](const auto& entry) {
                               return !running || nowEpoch - entry.second >= 2;
                           }),
            retired.end());
    }

    void renderScene(const Scene& scene, float* mixL, float* mixR, int frames, float* voiceL,
                     float* voiceR, double masterBeat, bool transportPaused) {
        std::fill(mixL, mixL + frames, 0.0f);
        std::fill(mixR, mixR + frames, 0.0f);
        for (size_t pair = 0; pair < kMaxDirectOutputPairs; ++pair) {
            std::fill_n(directL_[pair].data(), frames, 0.0f);
            std::fill_n(directR_[pair].data(), frames, 0.0f);
            directActive_[pair] = false;
        }
        std::array<LayerAudioOutputStem, kMaxDirectOutputPairs> directStems{};
        for (size_t pair = 0; pair < kMaxDirectOutputPairs; ++pair) {
            directStems[pair] = {static_cast<int>(pair), directL_[pair].data(),
                                 directR_[pair].data(), false};
        }

        const double blockSeconds =
            static_cast<double>(frames) / static_cast<double>(kSampleRate);
        const double now = nowSecondsImpl();
        std::array<uint64_t, 256> seenIds{};
        size_t seenCount = 0;
        auto seenContains = [&](uint64_t id) {
            for (size_t i = 0; i < seenCount; ++i)
                if (seenIds[i] == id) return true;
            return false;
        };
        int active = 0;
        size_t usedStems = 0;
        std::array<LayerMediaStem, kMaxFxStemLayers> mediaStems{};
        std::array<int, 64> layerToStemSlot;
        layerToStemSlot.fill(-1);

        for (const AudioClipSpec& spec : scene.clips) {
            if (spec.path.empty() && spec.nativeClipId == 0) continue;
            if (seenCount < seenIds.size()) seenIds[seenCount++] = voiceKeyOf(spec);
            Voice* voice = ensureVoice(spec);
            if (!voice) continue;

            updateClock(*voice, spec, blockSeconds);

            // Lane start delay (media.audio offset_seconds): hold both the clock and the
            // voice silent until the delay elapses, so the lane enters at its offset while
            // the video/clip transport has already been running.
            if (voice->delayRemaining > 0.0) {
                if (voice->clock.rate > 0.0)
                    voice->delayRemaining =
                        std::max(0.0, voice->delayRemaining - blockSeconds);
                voice->lastProduced = 0.0;
                voice->lastPeak = 0.0;
                voice->fft.decay(0.75f);
                continue;
            }

            // A paused/frozen playhead must be silent: at rate 0 the granular stretcher
            // would repeat one grain forever, which sounds like a continuous tone.
            if (voice->clock.velocity() == 0.0) {
                voice->lastProduced = 0.0;
                voice->fft.decay(0.75f);
                continue;
            }

            const int produced =
                voice->stretch->render(voiceL, voiceR, frames);
            if (produced <= 0) {
                voice->fft.decay(0.75f);
                continue;
            }

            const float baseGain = voice->volume * scene.master;
            const float basePan = std::clamp(voice->pan, -1.0f, 1.0f);
            const bool hasShape = !spec.adsr.isIdentity() || !spec.volumeEnvelope.empty() ||
                                  !spec.panEnvelope.empty();
            if (!hasShape) {
                const float targetL =
                    baseGain * (basePan > 0.0f ? 1.0f - basePan : 1.0f);
                const float targetR =
                    baseGain * (basePan < 0.0f ? 1.0f + basePan : 1.0f);
                if (!voice->rampInit) {
                    voice->rampGainL = targetL;
                    voice->rampGainR = targetR;
                    voice->rampInit = true;
                }
                const float stepL =
                    (targetL - voice->rampGainL) / static_cast<float>(produced);
                const float stepR =
                    (targetR - voice->rampGainR) / static_cast<float>(produced);
                float curL = voice->rampGainL;
                float curR = voice->rampGainR;
                for (int i = 0; i < produced; ++i) {
                    voiceL[i] *= curL;
                    voiceR[i] *= curR;
                    curL += stepL;
                    curR += stepR;
                }
                voice->rampGainL = targetL;
                voice->rampGainR = targetR;
            } else {
                // Clip-local beat domain for ADSR / volume / pan envelopes. The clock
                // position is the block start; each sample advances by velocity / 48 kHz
                // and wraps inside the trim range for Loop.
                const double span = voice->clock.out - voice->clock.in;
                const double lenBeats = spec.clipLengthBeats > 0.0
                                            ? spec.clipLengthBeats
                                            : std::max(0.25, span * 2.0);
                const double velocity = voice->clock.velocity();
                // The clock has already advanced by this block; the stretched audio
                // belongs to [blockStart, blockStart + velocity * blockSeconds). After a
                // wrap the stretcher is re-seeked to the new position, so the block
                // starts there instead.
                const double blockStart = voice->blockStart;
                for (int i = 0; i < produced; ++i) {
                    double pos = blockStart +
                                 velocity * (static_cast<double>(i) / kSampleRate);
                    if (span > 0.0) {
                        if (voice->clock.mode == core::ClockMode::Loop) {
                            pos = voice->clock.in +
                                  std::fmod(pos - voice->clock.in, span);
                            if (pos < voice->clock.in) pos += span;
                        } else {
                            pos = std::clamp(pos, voice->clock.in, voice->clock.out);
                        }
                    }
                    double u = span > 0.0
                                   ? (velocity < 0.0 ? (voice->clock.out - pos) / span
                                                     : (pos - voice->clock.in) / span)
                                   : 0.0;
                    u = std::clamp(u, 0.0, 1.0);
                    const double beat = u * lenBeats;
                    const float adsrGain =
                        static_cast<float>(spec.adsr.gainAt(beat, lenBeats));
                    const float envVol = std::clamp(
                        core::audioEnvelopeValue(spec.volumeEnvelope, beat, 1.0f), 0.0f, 2.0f);
                    const float envPan = core::audioEnvelopeValue(spec.panEnvelope, beat, 0.0f);
                    const float gain = baseGain * adsrGain * envVol;
                    const float pan = std::clamp(basePan + envPan, -1.0f, 1.0f);
                    voiceL[i] *= gain * (pan > 0.0f ? 1.0f - pan : 1.0f);
                    voiceR[i] *= gain * (pan < 0.0f ? 1.0f + pan : 1.0f);
                }
            }

            if (spec.routeToLayerFx && spec.layerIndex >= 0 && spec.layerIndex < 64) {
                int slot = layerToStemSlot[static_cast<size_t>(spec.layerIndex)];
                if (slot < 0 && usedStems < kMaxFxStemLayers) {
                    slot = static_cast<int>(usedStems++);
                    layerToStemSlot[static_cast<size_t>(spec.layerIndex)] = slot;
                    std::fill_n(fxStemL_[static_cast<size_t>(slot)].data(), frames, 0.0f);
                    std::fill_n(fxStemR_[static_cast<size_t>(slot)].data(), frames, 0.0f);
                    mediaStems[static_cast<size_t>(slot)].layerIndex =
                        static_cast<size_t>(spec.layerIndex);
                    mediaStems[static_cast<size_t>(slot)].left =
                        fxStemL_[static_cast<size_t>(slot)].data();
                    mediaStems[static_cast<size_t>(slot)].right =
                        fxStemR_[static_cast<size_t>(slot)].data();
                }
                if (slot >= 0) {
                    float* dstL = fxStemL_[static_cast<size_t>(slot)].data();
                    float* dstR = fxStemR_[static_cast<size_t>(slot)].data();
                    for (int i = 0; i < frames; ++i) {
                        dstL[i] += voiceL[i];
                        dstR[i] += voiceR[i];
                    }
                } else {
                    for (int i = 0; i < frames; ++i) {
                        mixL[i] += voiceL[i];
                        mixR[i] += voiceR[i];
                    }
                }
            } else if (spec.directOutputPair >= 0 &&
                       static_cast<size_t>(spec.directOutputPair) < kMaxDirectOutputPairs) {
                float* dstL = directL_[static_cast<size_t>(spec.directOutputPair)].data();
                float* dstR = directR_[static_cast<size_t>(spec.directOutputPair)].data();
                directStems[static_cast<size_t>(spec.directOutputPair)].active = true;
                for (int i = 0; i < frames; ++i) {
                    dstL[i] += voiceL[i];
                    dstR[i] += voiceR[i];
                }
            } else {
                for (int i = 0; i < frames; ++i) {
                    mixL[i] += voiceL[i];
                    mixR[i] += voiceR[i];
                }
            }
            voice->lastProduced = now;
            voice->fft.pushStereoPlanar(voiceL, voiceR, produced, 1.0f);
            float peak = 0.0f;
            for (int i = 0; i < produced; ++i)
                peak = std::max(peak, std::max(std::fabs(voiceL[i]), std::fabs(voiceR[i])));
            voice->lastPeak = peak;
            ++active;
        }

        consumeSceneSeeks(scene);
        // Voices for clips that left the scene are destroyed here, on the audio thread,
        // so no stretcher or decoder state can outlive the clip.
        for (auto it = voices_.begin(); it != voices_.end();) {
            if (!seenContains(it->first))
                it = voices_.erase(it);
            else
                ++it;
        }
        publishPlayheads(scene);

        // Mix DAW Layer Instruments (Built-in Synths/Drums & VST Instruments + Layer Audio FX).
        layerClipFftScratch_.clear();
        active += layerSynth_.renderBlock(
            mixL, mixR, frames, scene.master, layerClipFftScratch_,
            usedStems > 0 ? mediaStems.data() : nullptr, usedStems, directStems.data(),
            directStems.size(), masterBeat, transportPaused);
        for (size_t pair = 0; pair < kMaxDirectOutputPairs; ++pair)
            directActive_[pair] = directStems[pair].active;

        float peak = 0.0f;
        for (int i = 0; i < frames; ++i) {
            mixL[i] = std::clamp(mixL[i], -1.0f, 1.0f);
            mixR[i] = std::clamp(mixR[i], -1.0f, 1.0f);
            peak = std::max(peak, std::max(std::fabs(mixL[i]), std::fabs(mixR[i])));
        }
        // Raw bus FFT (0..1); the UI applies the shared FFT GAIN to every FFT source
        // (composition bus, clip engine/probe and external input) so the control is
        // consistent across all three modulation modes.
        compFftAnalyzer_.pushStereoPlanar(mixL, mixR, frames, 1.0f);
        const auto compBands = compFftAnalyzer_.bands();
        for (int b = 0; b < 3; ++b)
            compFft_[b].store(compBands[b], std::memory_order_relaxed);
        {
            nextClipFftScratch_.clear();
            nextClipFftScratch_.reserve(voices_.size() + layerClipFftScratch_.size());
            for (const auto& [voiceKey, voice] : voices_) {
                const auto bands = voice->fft.bands();
                auto& dst = nextClipFftScratch_[voice->clipId];
                dst[0] = std::max(dst[0], bands[0]);
                dst[1] = std::max(dst[1], bands[1]);
                dst[2] = std::max(dst[2], bands[2]);
            }
            for (const auto& [clipId, bands] : layerClipFftScratch_) {
                auto& dst = nextClipFftScratch_[clipId];
                dst[0] = std::max(dst[0], bands[0]);
                dst[1] = std::max(dst[1], bands[1]);
                dst[2] = std::max(dst[2], bands[2]);
            }
            // Non-blocking publish: a UI clipFft() read never stalls the mixer; if the
            // lock is busy the previous FFT frame stays valid for one more block.
            std::unique_lock<std::mutex> lock(fftMutex_, std::try_to_lock);
            if (lock.owns_lock()) clipFft_.swap(nextClipFftScratch_);
        }
        peak_.store(peak);
        active_.store(active);

        if (now - lastStatus_ >= 0.033) {
            lastStatus_ = now;
            publishStatus(scene, now);
        }
    }

    Voice* ensureVoice(const AudioClipSpec& spec) {
        const uint64_t key = voiceKeyOf(spec);
        auto it = voices_.find(key);
        const bool warp = warpActiveFor(spec);
        if (warp) {
            const uint64_t warpCacheKey = warpKeyOf(spec);
            // Steady-state fast path: reuse the existing voice without touching
            // decodeMutex_ or copying the warp cache shared_ptr every block.
            if (it != voices_.end()) {
                Voice* existing = it->second.get();
                if (existing->warpActive && existing->warpKey == warpCacheKey &&
                    existing->path == spec.path)
                    return existing;
            }
            std::shared_ptr<const media::WarpedPcm> cache;
            {
                std::lock_guard<std::mutex> lock(decodeMutex_);
                if (const auto found = warpCaches_.find(warpCacheKey); found != warpCaches_.end())
                    cache = found->second;
            }
            if (!cache) {
                requestWarp(spec);
                // Keep the previous cache audible while the new one renders (live marker
                // edits); otherwise wait for the background build.
                if (it != voices_.end() && it->second->warpActive &&
                    it->second->path == spec.path)
                    return it->second.get();
                return nullptr;
            }
            if (it != voices_.end()) {
                Voice* existing = it->second.get();
                if (existing->warpActive && existing->warpKey == warpCacheKey &&
                    existing->path == spec.path)
                    return existing;
                if (existing->warpActive && existing->path == spec.path) {
                    // Same clip, new warp cache: swap the reader in place and keep the
                    // clock position so a marker edit does not restart playback.
                    const bool sameTake = existing->generation == spec.generation;
                    const double dur = cache->seconds();
                    const double pos = sameTake
                                           ? std::clamp(existing->clock.position, 0.0, dur)
                                           : std::clamp(spec.position, 0.0, dur);
                    existing->pcm = cache;
                    existing->warpKey = warpCacheKey;
                    existing->generation = spec.generation;
                    existing->stretch = std::make_unique<media::StretchVoice>(cache);
                    existing->clock.setRange(0.0, dur);
                    existing->clock.seek(pos);
                    existing->clock.ended = false;
                    existing->endedReported = false;
                    existing->stretch->setRate(existing->clock.velocity());
                    existing->stretch->setPitch(spec.pitch);
                    existing->stretch->seek(existing->clock.position);
                    existing->primed = true;
                    existing->blockStart = existing->clock.position;
                    return existing;
                }
                voices_.erase(it);
                it = voices_.end();
            }
            auto voice = std::make_unique<Voice>();
            voice->clipId = spec.clipId;
            voice->path = spec.path;
            voice->nativeClipId = 0;
            voice->nativeCache = nullptr;
            voice->warpActive = true;
            voice->warpKey = warpCacheKey;
            voice->pcm = cache;
            voice->stretch = std::make_unique<media::StretchVoice>(cache);
            Voice* raw = voice.get();
            voices_[key] = std::move(voice);
            return raw;
        }

        std::shared_ptr<media::AudioCache> native;
        if (spec.nativeClipId != 0) native = nativeAudio(spec.nativeClipId);
        if (it != voices_.end()) {
            if (it->second->warpActive) {
                voices_.erase(it);
                it = voices_.end();
            } else {
                // A replaced source publishes a new cache: the voice must be rebuilt, or the
                // clip would keep playing the audio of the file it used to hold.
                const bool sameSource =
                    it->second->path == spec.path &&
                    (spec.nativeClipId == 0
                         ? it->second->nativeClipId == 0
                         : it->second->nativeClipId == spec.nativeClipId &&
                               it->second->nativeCache == native.get());
                if (sameSource) return it->second.get();
                voices_.erase(it); // media changed: rebuild from scratch
            }
        }

        std::shared_ptr<const media::PcmReader> pcm;
        if (!spec.path.empty()) {
            pcm = lookupPcm(spec.path);
            if (!pcm) {
                if (!spec.directPcm) requestDecode(spec.path);
                return nullptr;
            }
        } else if (spec.nativeClipId != 0) {
            // Audio straight from the clip's own media source: no file cache, no subprocess.
            if (!native || native->durationSeconds() <= 0.0) return nullptr;
            pcm = std::make_shared<media::NativePcmReader>(native);
        }
        if (!pcm || pcm->frames() <= 0) return nullptr;

        auto voice = std::make_unique<Voice>();
        voice->clipId = spec.clipId;
        voice->path = spec.path;
        voice->nativeClipId = spec.nativeClipId;
        voice->nativeCache = native.get();
        voice->pcm = pcm;
        voice->stretch = std::make_unique<media::StretchVoice>(pcm);
        Voice* raw = voice.get();
        voices_[key] = std::move(voice);
        return raw;
    }

    /// Advances one voice's clock. The engine owns the playhead: the UI only sends an
    /// initial position (trigger) or an explicit seek, never a running observation, so
    /// nothing has to chase OBS' frame-quantised media time.
    void updateClock(Voice& voice, const AudioClipSpec& spec, double blockSeconds) {
        const float rate = std::max(0.0f, spec.rate);
        const int direction = spec.direction < 0 ? -1 : 1;

        voice.clock.rate = rate;
        voice.volume = std::max(0.0f, spec.volume);
        voice.pan = spec.pan;
        const auto clockMode =
            static_cast<core::ClockMode>(std::clamp(spec.clockMode, 0, 4));
        // Only seed the clock direction when the spec direction or clock mode changes:
        // Bounce flips direction at its own boundaries and must not be reset every block.
        if (voice.inputDirection != direction || voice.clock.mode != clockMode) {
            voice.inputDirection = direction;
            voice.clock.direction = direction;
            voice.clock.mode = clockMode;
        }

        const double mediaSeconds = voice.pcm ? voice.pcm->seconds() : 0.0;
        double in = 0.0;
        double out = mediaSeconds;
        if (!voice.warpActive) {
            in = std::clamp(spec.in, 0.0, std::max(0.0, mediaSeconds));
            const double maxOut = std::max(in, mediaSeconds);
            // Clamp a trim Out that points past the audio file (e.g. a separate audio lane
            // shorter than the video's legacy trim Out) so looping wraps at the real end.
            out = spec.out > in ? std::min(spec.out, maxOut) : maxOut;
        }
        voice.clock.setRange(in, out);

        double seekTo = 0.0;
        const bool seekRequested = peekSeek(voice.clipId, seekTo);
        const bool newTrigger = !voice.primed || voice.generation != spec.generation;
        const bool serialSeek = voice.seekSerial != spec.seekSerial;
        if (newTrigger || seekRequested || serialSeek) {
            const double target = seekRequested ? seekTo : spec.position;
            voice.generation = spec.generation;
            voice.seekSerial = spec.seekSerial;
            voice.clock.seek(target);
            if (newTrigger) {
                voice.inputDirection = direction;
                voice.clock.direction = direction;
            }
            voice.endedReported = false;
            if (newTrigger)
                voice.delayRemaining = std::max(0.0, spec.startDelaySeconds);
            voice.stretch->setRate(voice.clock.velocity());
            voice.stretch->setPitch(spec.pitch);
            voice.stretch->seek(target);
            voice.primed = true;
            voice.blockStart = voice.clock.position;
            return;
        }
        if (voice.delayRemaining > 0.0) {
            // Delay block: hold the playhead so playback begins at the lane's start position.
            voice.stretch->setRate(voice.clock.velocity());
            voice.stretch->setPitch(spec.pitch);
            voice.blockStart = voice.clock.position;
            return;
        }

        voice.stretch->setRate(voice.clock.velocity());
        voice.stretch->setPitch(spec.pitch);

        // Free-run. A wrap (loop / bounce / end) is the only discontinuity that needs the
        // stretcher to re-seat.
        voice.blockStart = voice.clock.position;
        if (voice.clock.advance(blockSeconds)) {
            voice.stretch->seek(voice.clock.position);
            voice.blockStart = voice.clock.position;
            // A loop/end wrap invalidates a previous "ended" latch only when it actually
            // restarts; a wrap that stops the clock latches it below.
            if (!voice.clock.ended) voice.endedReported = false;
        }
        if (voice.clock.ended) voice.endedReported = true;
    }

    bool peekSeek(uint64_t clipId, double& seconds) {
        if (pendingSeeks_.load(std::memory_order_acquire) == 0) return false;
        std::lock_guard<std::mutex> lock(seekMutex_);
        const auto it = seeks_.find(clipId);
        if (it == seeks_.end()) {
            pendingSeeks_.store(static_cast<int>(seeks_.size()), std::memory_order_release);
            return false;
        }
        seconds = it->second;
        return true;
    }

    /// Applies one seek request to every lane voice of the clip, then clears it.
    void consumeSceneSeeks(const Scene& scene) {
        if (pendingSeeks_.load(std::memory_order_acquire) == 0) return;
        std::lock_guard<std::mutex> lock(seekMutex_);
        for (const AudioClipSpec& spec : scene.clips) seeks_.erase(spec.clipId);
        pendingSeeks_.store(static_cast<int>(seeks_.size()), std::memory_order_release);
    }

    void publishPlayheads(const Scene& scene) {
        playheadScratch_.clear();
        playheadScratch_.reserve(voices_.size());
        transportScratch_.clear();
        transportScratch_.reserve(voices_.size());
        auto& next = playheadScratch_;
        auto publishTransport = [&](const AudioClipSpec& spec, const Playhead& head,
                                    bool warp) {
            MediaTransport tr;
            tr.valid = true;
            tr.timelineSeconds = head.seconds;
            tr.sourceSeconds = head.sourceSeconds;
            tr.beat = warp ? (spec.warpPlayStart + head.seconds * spec.projectBpm / 60.0)
                           : 0.0;
            tr.velocity = head.velocity;
            tr.playing = head.velocity != 0.0;
            tr.generation = spec.generation;
            transportScratch_[voiceKeyOf(spec)] = tr;
        };
        auto addHead = [&](const AudioClipSpec& spec) {
            if (next.find(spec.clipId) != next.end()) return;
            const auto voiceIt = voices_.find(voiceKeyOf(spec));
            if (voiceIt == voices_.end()) return;
            const Voice* voice = voiceIt->second.get();
            Playhead head;
            head.seconds = voice->clock.position;
            head.velocity = voice->clock.velocity();
            head.valid = true;
            const bool warp = voice->warpActive && warpActiveFor(spec);
            if (warp)
                head.sourceSeconds = warpSourceSecondsFor(spec, head.seconds);
            else
                head.sourceSeconds = head.seconds;
            next[spec.clipId] = head;
            publishTransport(spec, head, warp);
        };
        // First spec for each clip is the primary lane; it owns the clip playhead that
        // drives video sync.
        for (const AudioClipSpec& spec : scene.clips) addHead(spec);
        // A clip whose audio cache is not ready yet still owns the playhead: holding it
        // at the start point (velocity 0 for warped clips) keeps the video from running
        // ahead and then jumping backwards when the first audio block arrives.
        for (const AudioClipSpec& spec : scene.clips) {
            const bool warp = warpActiveFor(spec);
            if (next.find(spec.clipId) != next.end()) {
                // Primary playhead exists (possibly from another lane); still publish the
                // transport state for this audio lane if it has a voice.
                const auto voiceIt = voices_.find(voiceKeyOf(spec));
                if (voiceIt != voices_.end()) {
                    auto existing = next.find(spec.clipId);
                    if (existing != next.end() && voiceKeyOf(spec) != spec.clipId) {
                        Playhead head;
                        head.seconds = voiceIt->second->clock.position;
                        head.sourceSeconds = warp ? warpSourceSecondsFor(spec, head.seconds)
                                                  : head.seconds;
                        head.velocity = voiceIt->second->clock.velocity();
                        head.valid = true;
                        publishTransport(spec, head, warp);
                    }
                }
                continue;
            }
            if (spec.nativeClipId == 0 && !warp) continue;
            Playhead head;
            head.seconds = spec.position;
            head.sourceSeconds =
                warp ? warpSourceSecondsFor(spec, head.seconds) : head.seconds;
            head.velocity = 0.0;
            head.valid = true;
            next[spec.clipId] = head;
            publishTransport(spec, head, warp);
        }
        {
            // Never block the audio thread behind a UI reader: skip this block's playhead
            // publication if the mutex is busy (next block retries ~10 ms later).
            std::unique_lock<std::mutex> lock(playheadMutex_, std::try_to_lock);
            if (!lock.owns_lock()) return;
            playheads_.swap(next);
        }
        // Hand the same playheads to the media sources straight from the audio thread.
        // Routing them through the UI timer adds a second of jitter in the worst case,
        // and any tick that sees a stale value skips a video frame. The native media
        // source reads source-media seconds so warped video follows the warped audio map.
        secondsScratch_.clear();
        secondsScratch_.reserve(next.size());
        for (const auto& [clipId, head] : next)
            if (head.valid) secondsScratch_[clipId] = head.sourceSeconds;
        replaceExternalPlayheads(secondsScratch_);
        replaceMediaTransports(transportScratch_);
    }

    void pushAudio(const float* left, const float* right, int frames, uint64_t timestamp,
                   const std::array<std::array<float, kBlockFrames>, 32>* directL = nullptr,
                   const std::array<std::array<float, kBlockFrames>, 32>* directR = nullptr,
                   size_t directCount = 0) {
        if (dump_) {
            // Diagnostic capture of exactly what the engine hands to OBS.
            dumpScratch_.resize(static_cast<size_t>(frames) * 2);
            for (int i = 0; i < frames; ++i) {
                dumpScratch_[static_cast<size_t>(i) * 2] = left[i];
                dumpScratch_[static_cast<size_t>(i) * 2 + 1] = right[i];
            }
            std::fwrite(dumpScratch_.data(), sizeof(float),
                        dumpScratch_.size(), dump_);
        }
        if (asioActive_.load(std::memory_order_acquire)) {
            enqueueAsio(left, right, frames, directL, directR, directCount);
            return;
        }
        if (!bus_) return;
        obs_source_audio audio{};
        audio.data[0] = reinterpret_cast<const uint8_t*>(left);
        audio.data[1] = reinterpret_cast<const uint8_t*>(right);
        audio.frames = static_cast<uint32_t>(frames);
        audio.speakers = SPEAKERS_STEREO;
        audio.format = AUDIO_FORMAT_FLOAT_PLANAR;
        audio.samples_per_sec = kSampleRate;
        audio.timestamp = timestamp;
        pushedTs_.store(timestamp);
        obs_source_output_audio(bus_, &audio);
        // A consumed block has audio_pending cleared; that is the only signal libobs gives
        // that our audio actually entered the mixer.
        if (!obs_source_audio_pending(bus_)) lastConsumed_.store(nowSecondsImpl());
    }

    void renderNodeGraphProducers(float* left, float* right, int frames, double masterBeat,
                                  double masterBpm, bool transportPaused) {
        if (!left || !right || frames <= 0) return;
        for (auto& slot : nodeProducers_) {
            NodeGraphAudioProducer* producer = slot.load(std::memory_order_acquire);
            if (producer && producer->render)
                producer->render(producer->user, left, right, frames, masterBeat, masterBpm,
                                 transportPaused);
        }
    }

    void consumeNodeGraphAudio(float* left, float* right, int frames) {
        if (!left || !right || frames <= 0) return;
        // In the normal path node graphs render through registered producers, so this
        // fallback queue is empty. Skip the mutex entirely instead of locking every block.
        if (!nodeGraphPending_.load(std::memory_order_acquire)) return;
        std::lock_guard<std::mutex> lock(nodeGraphMutex_);
        const uint64_t available = nodeGraphWrite_ - nodeGraphRead_;
        const int copied = static_cast<int>(std::min<uint64_t>(available, frames));
        for (int i = 0; i < copied; ++i) {
            const size_t slot = static_cast<size_t>((nodeGraphRead_ + static_cast<uint64_t>(i)) %
                                                     kNodeGraphQueueFrames);
            left[i] += nodeGraphQueueL_[slot];
            right[i] += nodeGraphQueueR_[slot];
        }
        nodeGraphRead_ += static_cast<uint64_t>(copied);
        if (nodeGraphRead_ == nodeGraphWrite_)
            nodeGraphPending_.store(false, std::memory_order_release);
    }

    static void asioRenderThunk(void* user, float* const* outputs, int channels,
                                int frames) noexcept {
        if (user) static_cast<Engine*>(user)->renderAsio(outputs, channels, frames);
    }

    void renderAsio(float* const* outputs, int channels, int frames) noexcept {
        if (channels <= 0 || frames <= 0) return;
        const uint64_t read = asioRead_.load(std::memory_order_relaxed);
        const uint64_t write = asioWrite_.load(std::memory_order_acquire);
        const uint64_t available = write - read;
        const double deviceRate = asio_.sampleRate() > 0.0 ? asio_.sampleRate() : kSampleRate;
        const double nominalStep = static_cast<double>(kSampleRate) / deviceRate;
        // Compensate the small independent-clock drift between the mixer thread and ASIO/WDM.
        // Without this, a queue that is initially healthy slowly fills and drops blocks even
        // though the ASIO callback itself never underruns.
        const uint64_t targetFrames =
            std::clamp<uint64_t>(asioTargetFrames_.load(std::memory_order_relaxed), 128,
                                 kAsioQueueFrames / 2);
        const double queueTarget = static_cast<double>(targetFrames);
        const double fillError = (static_cast<double>(available) - queueTarget) / queueTarget;
        const double clockCorrection = std::clamp(fillError * 0.002, -0.003, 0.003);
        const double sourceStep = nominalStep * (1.0 + clockCorrection);
        const double endPosition = asioReadPhase_ + static_cast<double>(frames) * sourceStep;
        const uint64_t required = static_cast<uint64_t>(std::ceil(endPosition)) + 1;
        if (available < required)
            asioUnderruns_.fetch_add(1, std::memory_order_relaxed);
        for (int i = 0; i < frames; ++i) {
            const double position = asioReadPhase_ + static_cast<double>(i) * sourceStep;
            const uint64_t offset = static_cast<uint64_t>(position);
            const float fraction = static_cast<float>(position - static_cast<double>(offset));
            const bool valid = offset + 1 < available;
            const size_t a = static_cast<size_t>((read + offset) % kAsioQueueFrames);
            const size_t b = static_cast<size_t>((read + offset + 1) % kAsioQueueFrames);
            for (int channel = 0; channel < channels; ++channel) {
                if (!outputs[channel]) continue;
                if (!valid || channel >= static_cast<int>(asioQueue_.size())) {
                    outputs[channel][i] = 0.0f;
                } else {
                    outputs[channel][i] = asioQueue_[channel][a] * (1.0f - fraction) +
                                           asioQueue_[channel][b] * fraction;
                }
            }
        }
        const uint64_t consumed = static_cast<uint64_t>(std::floor(endPosition));
        asioReadPhase_ = endPosition - static_cast<double>(consumed);
        asioRead_.store(read + consumed, std::memory_order_release);
    }

    void enqueueAsio(const float* left, const float* right, int frames,
                     const std::array<std::array<float, kBlockFrames>, 32>* directL,
                     const std::array<std::array<float, kBlockFrames>, 32>* directR,
                     size_t directCount) noexcept {
        if (!left || !right || frames <= 0) return;
        const uint64_t read = asioRead_.load(std::memory_order_acquire);
        const uint64_t write = asioWrite_.load(std::memory_order_relaxed);
        if (static_cast<uint64_t>(frames) > kAsioQueueFrames ||
            write + static_cast<uint64_t>(frames) - read > kAsioQueueFrames) {
            asioDropped_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        for (int i = 0; i < frames; ++i) {
            const size_t slot = static_cast<size_t>((write + static_cast<uint64_t>(i)) %
                                                     kAsioQueueFrames);
            const size_t master = static_cast<size_t>(
                masterOutputPair_.load(std::memory_order_acquire) * 2);
            if (master + 1 < asioQueue_.size()) {
                asioQueue_[master][slot] = left[i];
                asioQueue_[master + 1][slot] = right[i];
            }
            for (size_t pair = 0; pair < std::min(directCount, kMaxDirectOutputPairs); ++pair) {
                // Queue slots 0/1 are the master slot. A direct pair that is not active must
                // be explicitly cleared, otherwise old stem samples remain audible after a
                // layer is routed back to Master.
                if (pair == 0) {
                    if (directL && directR && directActive_[pair]) {
                        asioQueue_[0][slot] = (*directL)[pair][static_cast<size_t>(i)];
                        asioQueue_[1][slot] = (*directR)[pair][static_cast<size_t>(i)];
                    }
                } else if (directL && directR && directActive_[pair]) {
                    asioQueue_[pair * 2][slot] = (*directL)[pair][static_cast<size_t>(i)];
                    asioQueue_[pair * 2 + 1][slot] = (*directR)[pair][static_cast<size_t>(i)];
                } else {
                    asioQueue_[pair * 2][slot] = 0.0f;
                    asioQueue_[pair * 2 + 1][slot] = 0.0f;
                }
            }
        }
        asioWrite_.store(write + static_cast<uint64_t>(frames), std::memory_order_release);
    }

    void publishStatus(const Scene& scene, double now) {
        auto& next = statusScratch_;
        next.clear();
        next.reserve(scene.clips.size());
        for (const AudioClipSpec& spec : scene.clips) {
            const auto it = voices_.find(voiceKeyOf(spec));
            AudioClipStatus status;
            if (it != voices_.end()) {
                status.decoded = it->second->pcm != nullptr;
                status.playing =
                    it->second->lastProduced > 0.0 && now - it->second->lastProduced < 0.5;
                status.ended = it->second->endedReported;
                status.peak = it->second->lastPeak;
                status.fft = it->second->fft.bands();
            } else if (!spec.path.empty()) {
                std::lock_guard<std::mutex> lock(decodeMutex_);
                bool decoded = decoded_.count(spec.path) > 0;
                bool pending = spec.path.empty() || decodePendingLocked(spec.path);
                warpStatusLocked(spec, decoded, pending);
                status.decoded = decoded;
                status.pending = pending;
            } else {
                // Native clip: the source decodes into its own cache; wait for a voice.
                status.pending = true;
            }
            status.generation = spec.generation;
            auto [pos, inserted] = next.emplace(spec.clipId, status);
            if (!inserted) {
                AudioClipStatus& dst = pos->second;
                dst.decoded = dst.decoded && status.decoded;
                dst.pending = dst.pending || status.pending;
                dst.playing = dst.playing || status.playing;
                dst.ended = dst.ended && status.ended;
                dst.peak = std::max(dst.peak, status.peak);
                for (int b = 0; b < 3; ++b) dst.fft[b] = std::max(dst.fft[b], status.fft[b]);
                dst.generation = std::max(dst.generation, status.generation);
            }
        }
        std::unique_lock<std::mutex> lock(statusMutex_, std::try_to_lock);
        if (lock.owns_lock()) status_.swap(next);
    }

    /// Publishes, right when the UI asks for a stretch, whether each clip is still
    /// decoding. Without this the native source keeps playing until the first status
    /// tick and a pitch-shifted passage leaks through.
    void publishIntents(const Scene& scene) {
        std::unordered_map<uint64_t, AudioClipStatus> intents;
        {
            std::lock_guard<std::mutex> lock(decodeMutex_);
            for (const AudioClipSpec& spec : scene.clips) {
                AudioClipStatus status;
                status.generation = spec.generation;
                bool decoded = !spec.path.empty() && decoded_.count(spec.path) > 0;
                bool pending = spec.path.empty() || decodePendingLocked(spec.path);
                warpStatusLocked(spec, decoded, pending);
                status.decoded = decoded;
                status.pending = pending;
                auto [pos, inserted] = intents.emplace(spec.clipId, status);
                if (!inserted) {
                    AudioClipStatus& dst = pos->second;
                    dst.decoded = dst.decoded && status.decoded;
                    dst.pending = dst.pending || status.pending;
                    dst.generation = std::max(dst.generation, status.generation);
                }
            }
        }
        // `intents` is already fully built outside the lock; only map lookups and the swap
        // happen under statusMutex_, so the audio thread's publishStatus() never waits on
        // allocations while a slider is being dragged.
        std::lock_guard<std::mutex> lock(statusMutex_);
        for (auto& [clipId, status] : intents) {
            const auto existing = status_.find(clipId);
            if (existing != status_.end()) {
                // `ended` and `playing` are owned by the audio thread; never downgrade them
                // here or a finished clip would look like it is still running.
                status.playing = existing->second.playing;
                status.ended = existing->second.ended;
                status.peak = existing->second.peak;
            }
        }
        status_.swap(intents);
    }

    // --- state ------------------------------------------------------------

    std::thread thread_;
    std::thread decoder_;
    std::atomic<bool> running_{false};
    obs_source_t* bus_ = nullptr;

    std::mutex scenePublishMutex_;
    std::shared_ptr<const Scene> sceneOwner_;
    std::atomic<const Scene*> sceneRaw_{nullptr};
    std::vector<std::pair<std::shared_ptr<const Scene>, uint64_t>> retiredScenes_;

    std::unordered_map<uint64_t, std::unique_ptr<Voice>> voices_;
    double lastStatus_ = 0.0;

    mutable std::mutex playheadMutex_;
    std::unordered_map<uint64_t, Playhead> playheads_;
    mutable std::mutex seekMutex_;
    std::unordered_map<uint64_t, double> seeks_;
    std::atomic<int> pendingSeeks_{0};

    mutable std::mutex statusMutex_;
    std::unordered_map<uint64_t, AudioClipStatus> status_;

    std::atomic<float> peak_{0.0f};
    std::atomic<int> active_{0};
    media::FftAnalyzer compFftAnalyzer_{kSampleRate};
    std::array<std::atomic<float>, 3> compFft_{0.0f, 0.0f, 0.0f};
    mutable std::mutex fftMutex_;
    std::unordered_map<uint64_t, std::array<float, 3>> clipFft_;
    std::unordered_map<uint64_t, std::array<float, 3>> nextClipFftScratch_;
    std::unordered_map<uint64_t, const AudioClipSpec*> specScratch_;
    std::unordered_map<uint64_t, Playhead> playheadScratch_;
    std::unordered_map<uint64_t, MediaTransport> transportScratch_;
    std::unordered_map<uint64_t, double> secondsScratch_;
    std::unordered_map<uint64_t, AudioClipStatus> statusScratch_;
    std::atomic<double> offsetMs_{0.0};
    std::atomic<uint64_t> pushedTs_{0};
    mutable std::atomic<double> lastConsumed_{0.0};
    std::string monitorDevice_;
    platform::AsioBackend asio_;
    std::atomic<bool> asioActive_{false};
    static constexpr size_t kMaxDirectOutputPairs = 32;
    // Eight 512-frame blocks used excessive latency on the i5 reference machine. Four
    // blocks leave scheduling headroom while keeping live performance latency bounded.
    static constexpr uint64_t kAsioQueueFrames = 4096;
    std::array<std::array<float, kAsioQueueFrames>, kMaxDirectOutputPairs * 2> asioQueue_{};
    std::array<std::array<float, kBlockFrames>, kMaxDirectOutputPairs> directL_{};
    std::array<std::array<float, kBlockFrames>, kMaxDirectOutputPairs> directR_{};
    std::array<bool, kMaxDirectOutputPairs> directActive_{};
    std::atomic<int> masterOutputPair_{0};
    std::atomic<uint64_t> asioRead_{0};
    std::atomic<uint64_t> asioWrite_{0};
    std::atomic<uint64_t> asioDropped_{0};
    std::atomic<uint64_t> asioUnderruns_{0};
    std::atomic<int> mixBlockFrames_{kBlockFrames};
    std::atomic<uint64_t> asioTargetFrames_{1024};
    double asioReadPhase_ = 0.0; ///< ASIO callback thread only; fractional 48k→device-rate position
    static constexpr size_t kMaxNodeGraphProducers = 64;
    std::array<std::atomic<NodeGraphAudioProducer*>, kMaxNodeGraphProducers> nodeProducers_{};
    std::mutex nodeProducerMutex_;
    std::atomic<uint64_t> audioEpoch_{0};
    static constexpr uint64_t kNodeGraphQueueFrames = 65536;
    std::array<float, kNodeGraphQueueFrames> nodeGraphQueueL_{};
    std::array<float, kNodeGraphQueueFrames> nodeGraphQueueR_{};
    mutable std::mutex nodeGraphMutex_;
    uint64_t nodeGraphRead_ = 0;
    uint64_t nodeGraphWrite_ = 0;
    std::atomic<bool> nodeGraphPending_{false};
    std::atomic<uint64_t> nodeGraphDropped_{0};
    std::atomic<int> testToneSamples_{0};
    std::atomic<double> testTonePhase_{0.0};
    std::atomic<bool> metronomeEnabled_{false};
    std::atomic<double> metronomeBpm_{120.0};
    std::atomic<float> metronomeGain_{1.0f};
    std::atomic<float> fftGain_{1.0f};
    std::atomic<bool> transportPaused_{false};
    std::atomic<double> transportBeatPublished_{0.0};
    std::atomic<double> pendingTransportResyncBeat_{-1.0};
    std::atomic<bool> pendingTransportResync_{false};
    // G2.3 transport boundary scheduler: UI publishes the queue, the audio thread collects
    // due events with sample offsets (try-lock, no allocation) and publishes them via a
    // single-producer/single-consumer ring drained by the UI/controller executor.
    mutable std::mutex transportEventsMutex_;
    syntetika::core::TransportScheduler transportScheduler_;
    static constexpr uint32_t kDueEventRing = 256;
    std::array<syntetika::core::DueTransportEvent, kDueEventRing> dueEvents_{};
    std::atomic<uint32_t> dueEventsWrite_{0};
    std::atomic<uint32_t> dueEventsRead_{0};
    std::atomic<double> lastTransportEventOffsetMs_{0.0};
    std::atomic<double> maxTransportEventOffsetMs_{0.0};
    std::atomic<uint64_t> transportEventsFired_{0};
    std::atomic<uint64_t> transportEventsDropped_{0};
    double transportBeat_ = 0.0; ///< audio thread only: continuous master beat phase
    double metronomePhase_ = 0.0;
    double nextClickBeat_ = 0.0; ///< audio thread only: next integer beat due to click
    int metronomeSamplesLeft_ = 0;
    bool metronomeAccent_ = false;
    bool metronomeEnabledPrev_ = false;

    std::FILE* dump_ = nullptr;          ///< RONA_AUDIO_DUMP: raw f32le stereo capture
    std::vector<float> dumpScratch_;

    static constexpr size_t kMaxFxStemLayers = 16;
    std::array<std::array<float, kBlockFrames>, kMaxFxStemLayers> fxStemL_{};
    std::array<std::array<float, kBlockFrames>, kMaxFxStemLayers> fxStemR_{};
    LayerSynthEngine layerSynth_{kSampleRate, kBlockFrames};
    std::vector<std::pair<uint64_t, std::array<float, 3>>> layerClipFftScratch_;

    mutable std::mutex decodeMutex_;
    std::condition_variable decodeCv_;
    std::deque<std::string> queue_;
    std::unordered_set<std::string> decoding_;
    std::unordered_set<std::string> empty_;
    std::unordered_map<std::string, int> failed_; ///< failed decode attempts, capped at 2
    std::unordered_map<std::string, std::shared_ptr<const media::PcmClip>> decoded_;
    std::deque<std::string> peaksQueue_;
    std::unordered_set<std::string> peaksWanted_;
    std::unordered_map<std::string, std::shared_ptr<const media::AudioPeaks>> peaks_;
    std::deque<WarpRequest> warpQueue_;
    std::unordered_set<uint64_t> queuedWarpKeys_;
    std::unordered_set<uint64_t> warpInFlight_;
    std::unordered_set<uint64_t> warpWanted_;
    std::unordered_map<uint64_t, std::shared_ptr<const media::WarpedPcm>> warpCaches_;
    std::unordered_map<uint64_t, int> warpFailed_;
    bool decodingRunning_ = true;
};

Engine& engine() {
    static Engine instance;
    return instance;
}

#endif // RONA_HAVE_OBS

} // namespace

AudioEngine& AudioEngine::instance() {
    static AudioEngine engineInstance;
    return engineInstance;
}

double AudioEngine::nowSeconds() { return nowSecondsImpl(); }

AudioEngine::~AudioEngine() = default;

bool AudioEngine::start() {
#if defined(RONA_HAVE_OBS)
    return engine().start();
#else
    return false;
#endif
}

void AudioEngine::shutdown() {
#if defined(RONA_HAVE_OBS)
    engine().shutdown();
#endif
}

bool AudioEngine::running() const {
#if defined(RONA_HAVE_OBS)
    return engine().running();
#else
    return false;
#endif
}

bool AudioEngine::switchBackend(const std::string& backend) {
#if defined(RONA_HAVE_OBS)
    return engine().switchBackend(backend);
#else
    (void)backend;
    return false;
#endif
}

bool AudioEngine::submitNodeGraphAudio(const float* left, const float* right, int frames) {
#if defined(RONA_HAVE_OBS)
    return engine().submitNodeGraphAudio(left, right, frames);
#else
    (void)left;
    (void)right;
    (void)frames;
    return false;
#endif
}

bool AudioEngine::registerNodeGraphAudio(NodeGraphAudioProducer* producer) {
#if defined(RONA_HAVE_OBS)
    return engine().registerNodeGraphAudio(producer);
#else
    (void)producer;
    return false;
#endif
}

void AudioEngine::unregisterNodeGraphAudio(NodeGraphAudioProducer* producer) {
#if defined(RONA_HAVE_OBS)
    engine().unregisterNodeGraphAudio(producer);
#else
    (void)producer;
#endif
}

void AudioEngine::setMasterOutputPair(int pair) {
#if defined(RONA_HAVE_OBS)
    engine().setMasterOutputPair(pair);
#else
    (void)pair;
#endif
}

bool AudioEngine::asioActive() const {
#if defined(RONA_HAVE_OBS)
    return engine().asioActive();
#else
    return false;
#endif
}

std::vector<platform::AsioChannelInfo> AudioEngine::asioOutputChannels() const {
#if defined(RONA_HAVE_OBS)
    return engine().asioOutputChannels();
#else
    return {};
#endif
}

std::vector<platform::AsioChannelInfo> AudioEngine::asioInputChannels() const {
#if defined(RONA_HAVE_OBS)
    return engine().asioInputChannels();
#else
    return {};
#endif
}

double AudioEngine::asioSampleRate() const {
#if defined(RONA_HAVE_OBS)
    return engine().asioSampleRate();
#else
    return 0.0;
#endif
}

int AudioEngine::asioBufferFrames() const {
#if defined(RONA_HAVE_OBS)
    return engine().asioBufferFrames();
#else
    return 0;
#endif
}

int AudioEngine::mixBlockFrames() const {
#if defined(RONA_HAVE_OBS)
    return engine().mixBlockFrames();
#else
    return 512;
#endif
}

double AudioEngine::estimatedOutputLatencyMs() const {
#if defined(RONA_HAVE_OBS)
    return engine().estimatedOutputLatencyMs();
#else
    return 512.0 * 1000.0 / 48000.0;
#endif
}

int AudioEngine::masterOutputPair() const {
#if defined(RONA_HAVE_OBS)
    return engine().masterOutputPair();
#else
    return 0;
#endif
}

uint64_t AudioEngine::asioUnderruns() const {
#if defined(RONA_HAVE_OBS)
    return engine().asioUnderruns();
#else
    return 0;
#endif
}

uint64_t AudioEngine::asioDroppedBlocks() const {
#if defined(RONA_HAVE_OBS)
    return engine().asioDroppedBlocks();
#else
    return 0;
#endif
}

uint64_t AudioEngine::asioQueueFrames() const {
#if defined(RONA_HAVE_OBS)
    return engine().asioQueueFrames();
#else
    return 0;
#endif
}

uint64_t AudioEngine::nodeGraphQueueFrames() const {
#if defined(RONA_HAVE_OBS)
    return engine().nodeGraphQueueFrames();
#else
    return 0;
#endif
}

uint64_t AudioEngine::nodeGraphDroppedBlocks() const {
#if defined(RONA_HAVE_OBS)
    return engine().nodeGraphDroppedBlocks();
#else
    return 0;
#endif
}

bool AudioEngine::setMonitoringDevice(const std::string& name, const std::string& id) {
#if defined(RONA_HAVE_OBS)
    return engine().setMonitoringDevice(name, id);
#else
    (void)name;
    (void)id;
    return false;
#endif
}

void AudioEngine::playTestTone() {
#if defined(RONA_HAVE_OBS)
    engine().playTestTone();
#endif
}

void AudioEngine::setMetronomeEnabled(bool enabled) {
#if defined(RONA_HAVE_OBS)
    engine().setMetronomeEnabled(enabled);
#else
    (void)enabled;
#endif
}

void AudioEngine::setMetronomeBpm(double bpm) {
#if defined(RONA_HAVE_OBS)
    engine().setMetronomeBpm(bpm);
#else
    (void)bpm;
#endif
}

double AudioEngine::transportBeat() const {
#if defined(RONA_HAVE_OBS)
    return engine().transportBeat();
#else
    return 0.0;
#endif
}

void AudioEngine::setTransportPaused(bool paused) {
#if defined(RONA_HAVE_OBS)
    engine().setTransportPaused(paused);
#else
    (void)paused;
#endif
}

void AudioEngine::resyncTransport(double beat) {
#if defined(RONA_HAVE_OBS)
    engine().resyncTransport(beat);
#else
    (void)beat;
#endif
}

void AudioEngine::replaceTransportEvents(
    const std::vector<syntetika::core::TransportEvent>& events) {
#if defined(RONA_HAVE_OBS)
    Engine& e = engine();
    std::lock_guard<std::mutex> lock(e.transportEventsMutex_);
    e.transportScheduler_.clear();
    for (const syntetika::core::TransportEvent& event : events)
        e.transportScheduler_.schedule(event.kind, event.atBeat, event.layerId, event.target,
                                      event.placementId, event.clipId, event.placementLayerId,
                                      event.tick);
#else
    (void)events;
#endif
}

size_t AudioEngine::takeDueTransportEvents(
    std::vector<syntetika::core::DueTransportEvent>& out) {
    out.clear();
#if defined(RONA_HAVE_OBS)
    Engine& e = engine();
    const uint32_t write = e.dueEventsWrite_.load(std::memory_order_acquire);
    uint32_t read = e.dueEventsRead_.load(std::memory_order_relaxed);
    while (read != write) {
        out.push_back(e.dueEvents_[read % Engine::kDueEventRing]);
        ++read;
    }
    e.dueEventsRead_.store(read, std::memory_order_release);
#endif
    return out.size();
}

double AudioEngine::lastTransportEventOffsetMs() const {
#if defined(RONA_HAVE_OBS)
    return engine().lastTransportEventOffsetMs_.load(std::memory_order_relaxed);
#else
    return 0.0;
#endif
}

double AudioEngine::takeMaxTransportEventOffsetMs() {
#if defined(RONA_HAVE_OBS)
    return engine().maxTransportEventOffsetMs_.exchange(0.0, std::memory_order_relaxed);
#else
    return 0.0;
#endif
}

uint64_t AudioEngine::transportEventsFired() const {
#if defined(RONA_HAVE_OBS)
    return engine().transportEventsFired_.load(std::memory_order_relaxed);
#else
    return 0;
#endif
}

uint64_t AudioEngine::transportEventsDropped() const {
#if defined(RONA_HAVE_OBS)
    return engine().transportEventsDropped_.load(std::memory_order_relaxed);
#else
    return 0;
#endif
}

bool AudioEngine::metronomeEnabled() const {
#if defined(RONA_HAVE_OBS)
    return engine().metronomeEnabled();
#else
    return false;
#endif
}

void AudioEngine::setFftGain(float gain) {
#if defined(RONA_HAVE_OBS)
    engine().setFftGain(gain);
#else
    (void)gain;
#endif
}

float AudioEngine::fftGain() const {
#if defined(RONA_HAVE_OBS)
    return engine().fftGain();
#else
    return 1.0f;
#endif
}

void AudioEngine::setScene(std::vector<AudioClipSpec> clips, float master) {
    {
        std::lock_guard<std::mutex> lock(timelineStateMutex_);
        timelineSceneDirty_ = false;
        const double bpm = timelineBpm_ > 1.0 ? timelineBpm_ : 120.0;
        for (AudioClipSpec& spec : clips) {
            if (spec.timelinePlacementId == 0) continue;
            const auto it = timelineClipStates_.find(spec.timelinePlacementId);
            if (it == timelineClipStates_.end() || it->second.clipId != spec.clipId) continue;
            const TimelineClipState& state = it->second;
            spec.seekSerial = state.seekSerial;
            if (state.placementLoop)
                spec.clockMode = static_cast<int>(syntetika::core::ClockMode::Loop);
            if (state.clipStartTick <= 0) continue;
            const double offsetSeconds =
                core::timelineTicksToSeconds(state.clipStartTick, bpm);
            if (offsetSeconds <= 0.0) continue;
            if (spec.directPcm) {
                spec.position += offsetSeconds;
            } else if (spec.warpEnabled && spec.timelineSourceStart >= 0.0 &&
                       spec.warpMarkers.size() >= 2) {
                double sourceStart = spec.timelineSourceStart + offsetSeconds;
                if (spec.timelineSourceDuration > 0.0) {
                    sourceStart = std::clamp(sourceStart, 0.0, spec.timelineSourceDuration);
                } else {
                    sourceStart = std::max(0.0, sourceStart);
                }
                const double cacheStart = core::audioWarpCacheSecondsAtSource(
                    spec.warpMarkers, spec.warpPlayStart, spec.warpPlayEnd, spec.projectBpm,
                    sourceStart, 48000.0);
                spec.position = spec.out > 0.0 ? std::clamp(cacheStart, 0.0, spec.out)
                                               : std::max(0.0, cacheStart);
            } else {
                const double maxPos =
                    spec.out > 0.0 ? spec.out : std::max(spec.in, spec.timelineSourceDuration);
                spec.position = std::clamp(spec.position + offsetSeconds, spec.in,
                                           std::max(spec.in, maxPos));
            }
        }
    }
#if defined(RONA_HAVE_OBS)
    engine().setScene(std::move(clips), master);
#else
    (void)clips;
    (void)master;
#endif
}

void AudioEngine::setTimelineClipState(uint64_t placementId, uint64_t clipId,
                                       int64_t clipStartTick, bool placementLoop,
                                       int64_t seekSerial, bool active) {
    if (placementId == 0 || clipId == 0) return;
    std::lock_guard<std::mutex> lock(timelineStateMutex_);
    if (!active) {
        const auto it = timelineClipStates_.find(placementId);
        if (it != timelineClipStates_.end() && it->second.clipId == clipId) {
            // Retain the placement timing for a Studio program snapshot; live layers
            // clear placement_id before the next scene is built.
            it->second.active = false;
        }
        return;
    }
    TimelineClipState& state = timelineClipStates_[placementId];
    if (state.active && state.clipId == clipId &&
        state.clipStartTick == clipStartTick && state.placementLoop == placementLoop &&
        state.seekSerial == seekSerial)
        return;
    state = TimelineClipState{clipId, clipStartTick, placementLoop, seekSerial, true};
    timelineSceneDirty_ = true;
}

void AudioEngine::setTimelineTempo(double bpm) {
    if (!(bpm > 0.0) || !std::isfinite(bpm)) return;
    std::lock_guard<std::mutex> lock(timelineStateMutex_);
    if (std::fabs(timelineBpm_ - bpm) <= 1e-9) return;
    timelineBpm_ = bpm;
    if (!timelineClipStates_.empty()) timelineSceneDirty_ = true;
}

bool AudioEngine::takeTimelineSceneDirty() {
    std::lock_guard<std::mutex> lock(timelineStateMutex_);
    const bool dirty = timelineSceneDirty_;
    timelineSceneDirty_ = false;
    return dirty;
}

void AudioEngine::clearTimelineClipStates() {
    std::lock_guard<std::mutex> lock(timelineStateMutex_);
    timelineClipStates_.clear();
    timelineSceneDirty_ = false;
}

bool AudioEngine::ownsAudio(uint64_t clipId) const {
#if defined(RONA_HAVE_OBS)
    return engine().ownsAudio(clipId);
#else
    (void)clipId;
    return false;
#endif
}

bool AudioEngine::nativeShouldBeMuted(uint64_t clipId) const {
#if defined(RONA_HAVE_OBS)
    return engine().nativeShouldBeMuted(clipId);
#else
    (void)clipId;
    return false;
#endif
}

AudioClipStatus AudioEngine::status(uint64_t clipId) const {
#if defined(RONA_HAVE_OBS)
    return engine().status(clipId);
#else
    (void)clipId;
    return {};
#endif
}

BusDiagnostics AudioEngine::busDiagnostics() const {
#if defined(RONA_HAVE_OBS)
    return engine().busDiagnostics();
#else
    return {};
#endif
}

Playhead AudioEngine::playhead(uint64_t clipId) const {
#if defined(RONA_HAVE_OBS)
    return engine().playhead(clipId);
#else
    (void)clipId;
    return {};
#endif
}

void AudioEngine::requestSeek(uint64_t clipId, double seconds) {
#if defined(RONA_HAVE_OBS)
    engine().requestSeek(clipId, seconds);
#else
    (void)clipId;
    (void)seconds;
#endif
}

void AudioEngine::requestSeekSource(uint64_t clipId, double sourceSeconds) {
#if defined(RONA_HAVE_OBS)
    engine().requestSeekSource(clipId, sourceSeconds);
#else
    (void)clipId;
    (void)sourceSeconds;
#endif
}

void* AudioEngine::busSource() const {
#if defined(RONA_HAVE_OBS)
    return engine().busSource();
#else
    return nullptr;
#endif
}

float AudioEngine::peak() const {
#if defined(RONA_HAVE_OBS)
    return engine().peak();
#else
    return 0.0f;
#endif
}

int AudioEngine::activeVoices() const {
#if defined(RONA_HAVE_OBS)
    return engine().activeVoices();
#else
    return 0;
#endif
}

std::array<float, 3> AudioEngine::compositionFft() const {
#if defined(RONA_HAVE_OBS)
    return engine().compositionFft();
#else
    return {0.0f, 0.0f, 0.0f};
#endif
}

std::array<float, 3> AudioEngine::clipFft(uint64_t clipId) const {
#if defined(RONA_HAVE_OBS)
    return engine().clipFft(clipId);
#else
    (void)clipId;
    return {0.0f, 0.0f, 0.0f};
#endif
}

double AudioEngine::takeMaxOffsetMs() {
#if defined(RONA_HAVE_OBS)
    return engine().takeMaxOffsetMs();
#else
    return 0.0;
#endif
}

std::vector<float> AudioEngine::waveformPeaks(const std::string& path, int buckets) {
    if (path.empty() || buckets <= 0) return {};
#if defined(RONA_HAVE_OBS)
    auto& e = engine();
    std::shared_ptr<const media::AudioPeaks> peaks;
    {
        std::lock_guard<std::mutex> lock(e.decodeMutex_);
        const auto found = e.peaks_.find(path);
        if (found != e.peaks_.end()) {
            peaks = found->second;
        } else {
            if (!e.empty_.count(path)) {
                const auto failIt = e.failed_.find(path);
                if (failIt == e.failed_.end() || failIt->second < 2) {
                    e.peaksWanted_.insert(path);
                    if (e.decoded_.count(path)) {
                        if (std::find(e.peaksQueue_.begin(), e.peaksQueue_.end(), path) ==
                            e.peaksQueue_.end())
                            e.peaksQueue_.push_back(path);
                    } else if (!e.decoding_.count(path) &&
                               std::find(e.queue_.begin(), e.queue_.end(), path) ==
                                   e.queue_.end()) {
                        e.queue_.push_back(path);
                        e.decoding_.insert(path);
                    }
                    e.decodeCv_.notify_one();
                }
            }
            return {};
        }
    }
    if (!peaks || !peaks->valid()) return {};
    const int64_t blocks = peaks->blockCount();
    std::vector<float> out(static_cast<size_t>(buckets), 0.0f);
    for (int b = 0; b < buckets; ++b) {
        const int64_t b0 = blocks * b / buckets;
        int64_t b1 = blocks * (b + 1) / buckets;
        if (b1 <= b0) b1 = std::min(blocks, b0 + 1);
        float amp = 0.0f;
        for (int64_t i = b0; i < b1; ++i) {
            amp = std::max(
                amp, std::max(std::fabs(peaks->min_values[static_cast<size_t>(i)]),
                              std::fabs(peaks->max_values[static_cast<size_t>(i)])));
        }
        out[static_cast<size_t>(b)] = std::clamp(amp, 0.0f, 1.0f);
    }
    return out;
#else
    return {};
#endif
}

void AudioEngine::clearCache() {
#if defined(RONA_HAVE_OBS)
    engine().clearCache();
#endif
}

void AudioEngine::dropCachedPath(const std::string& path) {
#if defined(RONA_HAVE_OBS)
    engine().dropCachedPath(path);
#else
    (void)path;
#endif
}

void AudioEngine::setLayerTracks(std::vector<LayerTrackSpec> tracks, double bpm,
                                 CompositionAudioFxChain masterFx) {
#if defined(RONA_HAVE_OBS)
    engine().layerSynth().setTracks(std::move(tracks), bpm, std::move(masterFx));
#else
    (void)tracks;
    (void)bpm;
    (void)masterFx;
#endif
}

void AudioEngine::syncLayerMasterBeat(double masterBeat, bool hardResync) {
#if defined(RONA_HAVE_OBS)
    engine().layerSynth().syncMasterBeat(masterBeat, hardResync);
#else
    (void)masterBeat;
    (void)hardResync;
#endif
}

void AudioEngine::seekLayerClipBeat(size_t layerIndex, double beat) {
#if defined(RONA_HAVE_OBS)
    engine().layerSynth().seekLayerClipBeat(layerIndex, beat);
#else
    (void)layerIndex;
    (void)beat;
#endif
}

void AudioEngine::triggerAuditionNote(size_t layerIndex, int pitch, float velocity, bool noteOn,
                                      bool recordable) {
#if defined(RONA_HAVE_OBS)
    engine().layerSynth().triggerAuditionNote(layerIndex, pitch, velocity, noteOn, recordable);
#else
    (void)layerIndex;
    (void)pitch;
    (void)velocity;
    (void)noteOn;
    (void)recordable;
#endif
}

size_t AudioEngine::drainRecordedLayerMidi(RecordedLayerMidiEvent* outEvents, size_t maxEvents) {
#if defined(RONA_HAVE_OBS)
    return engine().layerSynth().drainRecordedMidi(outEvents, maxEvents);
#else
    (void)outEvents;
    (void)maxEvents;
    return 0;
#endif
}

double AudioEngine::layerClipBeat(size_t layerIndex) const {
#if defined(RONA_HAVE_OBS)
    return engine().layerSynth().layerClipBeat(layerIndex);
#else
    (void)layerIndex;
    return 0.0;
#endif
}

std::shared_ptr<VstPluginInstance> AudioEngine::acquireUiVstPlugin(
    const std::string& slotKey, const std::string& pluginPath, const std::string& initialStateB64,
    std::string* outError, bool forceReload) {
#if defined(RONA_HAVE_OBS)
    return engine().layerSynth().acquireUiVstPlugin(slotKey, pluginPath, initialStateB64,
                                                    outError, forceReload);
#else
    (void)slotKey;
    (void)pluginPath;
    (void)initialStateB64;
    (void)outError;
    (void)forceReload;
    return nullptr;
#endif
}

} // namespace rona::render
