#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "rona/domain/audio_edit.h"
#include "rona/engine/layer_synth_engine.h"
#include "rona/platform/asio_backend.h"
#include "syntetika/core/transport_scheduler.h"

namespace rona::render {

/// One clip the audio engine has to play through the time-stretcher.
///
/// The transport owns the playhead: `position` is the media time observed by the UI at
/// `observedAt`. The engine extrapolates from there, so audio keeps running between UI
/// ticks, and corrects itself when the next observation arrives.
struct AudioClipSpec {
    uint64_t clipId = 0;
    /// Unique key for this lane voice. 0 means the clip has a single voice keyed by clipId;
    /// split ClipGraphs with multiple media.audio nodes set clipId << 32 | nodeId.
    uint64_t voiceId = 0;
    uint64_t generation = 0;
    /// Monotonic seek token: changing it seeks the existing voice in place (timeline
    /// scrub/seek) without treating the clip as a new trigger or reopening the decoder.
    int64_t seekSerial = 0;
    std::string path;        ///< media file; decoded lazily to a 48 kHz stereo cache
    /// When non-zero, audio comes from that clip's own media source (AudioCache) instead
    /// of a decoded file cache, so no FFmpeg subprocess is involved.
    uint64_t nativeClipId = 0;
    /// True when `path` is already a raw interleaved stereo float32 48 kHz PCM file
    /// (cooked audio sidecar): memory-map it directly instead of spawning FFmpeg.
    bool directPcm = false;
    double position = 0.0;   ///< media seconds at `observedAt`
    double observedAt = 0.0; ///< AudioEngine::nowSeconds() when `position` was read
    /// Optional lane start delay: keep the voice silent for this many wall seconds after
    /// each new trigger before starting the clock (ClipGraph media.audio offset_seconds).
    double startDelaySeconds = 0.0;
    double in = 0.0;
    double out = 0.0;
    float rate = 1.0f;       ///< media seconds per wall second, magnitude only
    int direction = 1;       ///< +1 forward, -1 reverse
    float pitch = 1.0f;      ///< pitch multiplier, 1 = locked
    float volume = 1.0f;
    float pan = 0.0f;        ///< -1 left .. +1 right
    int avOffsetMs = 0;      ///< positive delays audio relative to the video
    int clockMode = 0;       ///< core::ClockMode numeric value
    int layerIndex = -1;     ///< owning layer index when routed through Layer Audio FX
    bool routeToLayerFx = false; ///< true when this clip's audio should pass through Layer Audio FX
    int directOutputPair = -1; ///< optional ASIO stereo pair; -1 keeps the master/bus path
    /// Audio-editor shape evaluated in the audio thread. Beat positions are clip-local over
    /// the played window [in, out] mapped to clipLengthBeats (0 -> 120 BPM fallback).
    core::AudioAdsr adsr;
    std::vector<core::AudioEnvelopePoint> volumeEnvelope;
    std::vector<core::AudioEnvelopePoint> panEnvelope;
    double clipLengthBeats = 0.0;
    /// Warp playback: the engine builds a background warp cache (source markers mapped
    /// onto the project tempo) and plays that cache through the normal voice path.
    bool warpEnabled = false;
    std::string warpMode = "stretch";
    std::vector<core::AudioWarpMarker> warpMarkers;
    double warpPlayStart = 0.0;
    double warpPlayEnd = 0.0;
    double warpBeats = 0.0;
    double projectBpm = 120.0;
    float warpPitch = 1.0f;
    /// Timeline provider-owned placement offset is applied inside AudioEngine::setScene().
    /// `timelineSourceStart` is the un-offset source start (for warp remapping) and
    /// `timelineSourceDuration` clamps the resulting position to the media duration.
    double timelineSourceStart = -1.0;
    double timelineSourceDuration = 0.0;
    /// Placement identity used to resolve the active/retired provider lane state; 0 for
    /// Session clips and preview-only voices.
    uint64_t timelinePlacementId = 0;
};

struct AudioClipStatus {
    bool decoded = false; ///< PCM cache ready
    bool pending = false; ///< decode queued or running
    bool playing = false; ///< producing samples for this clip
    bool ended = false;   ///< the clock reached the end point (once/autopilot trigger)
    uint64_t generation = 0;
    float peak = 0.0f;
    std::array<float, 3> fft{0.0f, 0.0f, 0.0f}; ///< Low/Mid/High 0..1 levels
};

/// What libobs is doing with the audio the engine pushes.
struct BusDiagnostics {
    uint64_t pushedNs = 0; ///< timestamp of the last block we handed to libobs
    uint64_t sourceNs = 0; ///< timestamp libobs currently reports for the bus source
    bool pending = false;  ///< true when libobs is not consuming our blocks
    /// Device libobs sends monitoring audio to (empty when unknown).
    std::string device;
};

/// The engine's view of a clip's playhead: the master clock the video follows.
struct Playhead {
    double seconds = 0.0; ///< engine reader timeline position (warp cache timeline when warped)
    double sourceSeconds = 0.0; ///< source-media position mapped by warp markers (for video sync)
    double velocity = 0.0; ///< signed media seconds per wall second (0 = frozen)
    bool valid = false;   ///< false when the engine has no voice for this clip
};

/// A producer rendered synchronously on the AudioEngine mixer thread. The callback must not
/// block or allocate; it adds its stereo output into the supplied mix buffers. `masterBeat`
/// is the sample-accurate master transport beat at the first sample of the block, `masterBpm`
/// is the current transport tempo and `transportPaused` freezes transport-driven producers.
using NodeGraphAudioRenderFn = void (*)(void* user, float* mixLeft, float* mixRight, int frames,
                                        double masterBeat, double masterBpm,
                                        bool transportPaused);

struct NodeGraphAudioProducer {
    void* user = nullptr;
    NodeGraphAudioRenderFn render = nullptr;
};

/// Optional, lazy audio path for clips that need time-stretching with locked pitch.
///
/// One background thread mixes every stretched clip and pushes the result into a single
/// private libobs audio source, so OBS keeps owning the output device and monitoring.
/// Voices (decoder handle + Bungee stretcher + playhead) exist only while a clip is
/// actually stretched and are destroyed as soon as the clip stops being in the scene.
class AudioEngine {
public:
    static AudioEngine& instance();

    /// Shared monotonic clock, in seconds, for `AudioClipSpec::observedAt`.
    static double nowSeconds();

    /// Creates the libobs bus source and starts the mix thread. Safe to call twice.
    bool start();
    void shutdown();
    bool running() const;
    bool switchBackend(const std::string& backend);
    /// Mixes an audio Node Graph block into the same ASIO/Composition Master path.
    /// OBS remains the fallback sink when ASIO is not active.
    bool submitNodeGraphAudio(const float* left, const float* right, int frames);
    /// Registers a Node Graph audio producer to be rendered synchronously by the mixer
    /// thread (one audio callback, no per-source audio thread). Unregister waits for the
    /// audio thread to pass a block boundary so the producer can be destroyed safely.
    bool registerNodeGraphAudio(NodeGraphAudioProducer* producer);
    void unregisterNodeGraphAudio(NodeGraphAudioProducer* producer);
    void setMasterOutputPair(int pair);
    bool asioActive() const;
    std::vector<platform::AsioChannelInfo> asioOutputChannels() const;
    std::vector<platform::AsioChannelInfo> asioInputChannels() const;
    double asioSampleRate() const;
    int asioBufferFrames() const;
    int masterOutputPair() const;
    uint64_t asioUnderruns() const;
    uint64_t asioDroppedBlocks() const;
    uint64_t asioQueueFrames() const;
    /// Current mixer render block (64/128/256/512 frames; follows the ASIO device buffer
    /// when ASIO is active, otherwise 512).
    int mixBlockFrames() const;
    /// Estimated output latency in ms (ASIO: device buffer + target queue + mixer block;
    /// OBS/WASAPI: mixer block only, before the OS device buffer).
    double estimatedOutputLatencyMs() const;
    uint64_t nodeGraphQueueFrames() const;
    uint64_t nodeGraphDroppedBlocks() const;

    /// Routes OBS monitoring to a specific output device. Empty/invalid ids are ignored.
    /// OBS resets every active monitor when the device changes, so this may click briefly.
    bool setMonitoringDevice(const std::string& name, const std::string& id);
    /// Short sine through the engine bus, for the Preferences "Test" button.
    void playTestTone();

    /// Enables the audible transport metronome click on the 48 kHz audio bus.
    void setMetronomeEnabled(bool enabled);
    bool metronomeEnabled() const;
    /// Master transport tempo (also drives the audible metronome click phase).
    void setMetronomeBpm(double bpm);
    /// Sample-accurate master transport beat published once per audio block.
    double transportBeat() const;
    /// Freezes/unfreezes the master transport beat (global Transport Pause).
    void setTransportPaused(bool paused);
    /// Hard-resets the master transport beat (metronome, node-graph AV, DAW layers and UI
    /// clock) on the next audio block so every phase restarts together.
    void resyncTransport(double beat = 0.0);
    /// G2.3: replaces the pending transport boundary queue consumed by the audio thread.
    /// The audio block callback collects due events with sample offsets before mixing and
    /// publishes them through a lock-free ring for the controller/UI executor.
    void replaceTransportEvents(const std::vector<syntetika::core::TransportEvent>& events);
    /// Drains boundaries fired by the audio scheduler since the last call (UI thread).
    size_t takeDueTransportEvents(std::vector<syntetika::core::DueTransportEvent>& out);
    /// Telemetry (G2.6): last / max boundary sample offset inside its audio block in ms,
    /// plus fired/dropped counters. `takeMax...` resets the maximum.
    double lastTransportEventOffsetMs() const;
    double takeMaxTransportEventOffsetMs();
    uint64_t transportEventsFired() const;
    uint64_t transportEventsDropped() const;
    /// Sets the metronome / visual FFT response gain in normalized UI units (0..2).
    void setFftGain(float gain);
    float fftGain() const;

    /// Replaces the set of stretches clips. Called from the UI thread every tick.
    void setScene(std::vector<AudioClipSpec> clips, float master);

    /// Timeline ClipLane providers own placement transport actions. They publish the
    /// active placement's clip offset, loop mode and seek serial per layer; setScene()
    /// applies those values to matching AudioClipSpecs so the host does not read
    /// placement bookkeeping from LayerRuntime.
    void setTimelineClipState(uint64_t placementId, uint64_t clipId, int64_t clipStartTick,
                              bool placementLoop, int64_t seekSerial, bool active);
    /// Current project BPM used to convert provider clipStartTick values into placement
    /// seconds; changing it while Timeline states exist republishes the scene.
    void setTimelineTempo(double bpm);
    /// True when provider state changed since the last setScene(); host republishes its
    /// base specs (e.g. after an in-place Timeline seek) so existing voices seek.
    bool takeTimelineSceneDirty();
    void clearTimelineClipStates();

    /// True when the engine has taken this clip's audio over, so the native source has to
    /// stay muted (otherwise the two paths would double up).
    bool ownsAudio(uint64_t clipId) const;

    /// True while the native source must stay silent because the stretcher is about to
    /// own the clip: decoding counts, so a rate change never leaks a pitch-shifted
    /// passage before the stretched audio is ready.
    bool nativeShouldBeMuted(uint64_t clipId) const;

    AudioClipStatus status(uint64_t clipId) const;
    /// Whether libobs consumes the bus audio (diagnostics for "no sound" reports).
    BusDiagnostics busDiagnostics() const;
    /// The OBS source the engine pushes audio into, or nullptr before start().
    void* busSource() const;

    /// Master playhead for a clip the engine owns. The UI seeks the video source to this.
    Playhead playhead(uint64_t clipId) const;

    /// Moves the engine's clock for a clip (scrub, cue jump, restart, trim change).
    /// Thread-safe; applied by the audio thread on its next block.
    void requestSeek(uint64_t clipId, double seconds);
    /// Seeks using source-media seconds (UI trim/scrub clock). Warped clips convert through
    /// the marker map to their warp-cache timeline before reaching the audio clock.
    void requestSeekSource(uint64_t clipId, double sourceSeconds);
    float peak() const;
    int activeVoices() const;
    std::array<float, 3> compositionFft() const;
    std::array<float, 3> clipFft(uint64_t clipId) const;

    /// Largest offset seen since the last call, in milliseconds, between the transport
    /// observation and the engine playhead. It is a measurement (OBS reports media time in
    /// frame steps), not a correction: the engine free-runs instead of yanking the read head.
    double takeMaxOffsetMs();

    /// Non-blocking waveform overview for an audio file (normalized 0..1 amplitude per
    /// bucket). Queues background decoding/peak building on first request and returns an
    /// empty vector until the data is ready. Used by Timeline clip overlays.
    std::vector<float> waveformPeaks(const std::string& path, int buckets);

    /// Drops decoded PCM. Called when the project changes so stale media cannot linger.
    void clearCache();
    /// Drops one cached decoded/direct PCM entry (e.g. a cooked audio sidecar about to be
    /// replaced by Recook) so the old memory map can be released on Windows.
    void dropCachedPath(const std::string& path);

    /// DAW Layer/Track synthesizer & VST instrument/FX host mixed directly into this 48 kHz bus.
    void setLayerTracks(std::vector<LayerTrackSpec> tracks, double bpm,
                        CompositionAudioFxChain masterFx = {});
    void syncLayerMasterBeat(double masterBeat, bool hardResync = false);
    void seekLayerClipBeat(size_t layerIndex, double beat);
    void triggerAuditionNote(size_t layerIndex, int pitch, float velocity, bool noteOn,
                             bool recordable = false);
    size_t drainRecordedLayerMidi(RecordedLayerMidiEvent* outEvents, size_t maxEvents);
    double layerClipBeat(size_t layerIndex) const;
    std::shared_ptr<VstPluginInstance> acquireUiVstPlugin(const std::string& slotKey,
                                                          const std::string& pluginPath,
                                                          const std::string& initialStateB64,
                                                          std::string* outError = nullptr,
                                                          bool forceReload = false);

private:
    AudioEngine() = default;
    ~AudioEngine();
    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    struct TimelineClipState {
        uint64_t clipId = 0;
        int64_t clipStartTick = 0;
        bool placementLoop = false;
        int64_t seekSerial = 0;
        bool active = false;
    };
    mutable std::mutex timelineStateMutex_;
    std::unordered_map<uint64_t, TimelineClipState> timelineClipStates_;
    double timelineBpm_ = 120.0;
    bool timelineSceneDirty_ = false;
};

} // namespace rona::render
