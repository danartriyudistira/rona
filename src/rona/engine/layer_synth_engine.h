#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "nodes/modules/midi/midi_clip_data.h"
#include "rona/platform/vst_host.h"

namespace rona::render {

struct LayerTrackSpec {
    size_t layerIndex = 0;
    /// Voice-pool slot used by LayerSynthEngine. Defaults to layerIndex; clip-level
    /// instrument tracks use a second slot so they coexist with the layer instrument.
    size_t voiceIndex = static_cast<size_t>(-1);
    /// True for a clip-owned instrument (MIDI routing and clipId come from the clip).
    bool clipInstrument = false;
    core::LayerInstrumentSpec instrument;
    uint64_t instrumentParamsHash = 0; ///< precomputed on UI thread so 48 kHz audio thread avoids JSON tree diff
    std::shared_ptr<VstPluginInstance> vstInstrument; ///< pre-loaded on UI thread when kind == "vst"

    std::vector<core::LayerAudioFxSpec> audioFx;
    std::vector<uint64_t> fxParamsHashes; ///< aligned with `audioFx`
    std::vector<std::shared_ptr<VstPluginInstance>> vstAudioFx; ///< aligned with `audioFx`

    uint64_t activeClipId = 0;
    uint64_t clipGeneration = 0;
    uint64_t midiClipRevision = 0;
    std::shared_ptr<const core::MidiClipData> midiClip;

    bool playing = true;
    float volume = 1.0f; ///< includes Layer M, Layer A, Crossfader, Solo/Bypass, Audio Bus gain
    float pan = 0.0f;    ///< includes Layer Pan + Clip Pan + Audio Bus Pan
    bool receiveHardwareMidi = false;
    bool publishPlayhead = true; ///< false when a sibling clip-instrument track owns the playhead
    int directOutputPair = -1; ///< optional ASIO stereo pair; -1 accumulates into master
};

/// Composition-level (master) Audio FX chain. Processes the summed master mix after all
/// layer instruments, layer audio FX and media voices have been accumulated.
struct CompositionAudioFxChain {
    std::vector<core::LayerAudioFxSpec> audioFx;
    std::vector<uint64_t> fxParamsHashes; ///< aligned with `audioFx`
    std::vector<std::shared_ptr<VstPluginInstance>> vstAudioFx; ///< aligned with `audioFx`
};

struct LayerAudioOutputStem {
    int pair = -1;
    float* left = nullptr;
    float* right = nullptr;
    bool active = false;
};

/// Sample-timestamped live MIDI event captured on the 48 kHz audio thread for DAW Clip Overdub.
struct RecordedLayerMidiEvent {
    size_t layerIndex = 0;
    uint8_t pitch = 60;
    uint8_t velocity = 100;
    bool noteOn = true;
    double clipBeatPos = 0.0; ///< continuous beat position on `layerIndex` when the event arrived
};

/// Optional per-layer external stereo audio stem (from Video / Audio file clips on that layer)
/// fed into `LayerSynthEngine` so `Layer Audio FX` processes BOTH Layer Instruments AND Video/Audio media!
struct LayerMediaStem {
    size_t layerIndex = 0;
    const float* left = nullptr;
    const float* right = nullptr;
};

/// Real-time 48 kHz DAW Layer/Track synthesizer & VST host mixer.
/// Owned and driven inside `AudioEngine` (`rona_audio_bus`), so 1 Layer = 1 persistent Instrument
/// shared across any number of MIDI Clips and Hybrid Audio/Video clips on that layer.
class LayerSynthEngine {
public:
    explicit LayerSynthEngine(int sampleRate = 48000, int maxBlockFrames = 512);
    ~LayerSynthEngine();

    /// Publishes the current layer tracks and optional composition master Audio FX chain from
    /// the UI thread (non-blocking pointer swap).
    void setTracks(std::vector<LayerTrackSpec> tracks, double bpm,
                   CompositionAudioFxChain masterFx = {});

    /// Synchronizes the 48 kHz master beat anchor with the UI `BeatClock` (e.g. on TAP / Resync).
    void syncMasterBeat(double masterBeat, bool hardResync = false);

    /// Scrubs / jumps a specific layer's MIDI Clip playhead beat (releasing held notes cleanly).
    void seekLayerClipBeat(size_t layerIndex, double beat);

    /// Triggers an immediate audition note on `layerIndex` (piano roll key click / pad test / computer MIDI keyboard).
    void triggerAuditionNote(size_t layerIndex, int pitch, float velocity, bool noteOn,
                             bool recordable = false);

    /// Drains sample-timestamped live hardware & computer-keyboard MIDI events for DAW Overdub recording.
    size_t drainRecordedMidi(RecordedLayerMidiEvent* outEvents, size_t maxEvents);

    /// Current beat playhead [0..length_beats) of `layerIndex`'s active MIDI clip (for UI playhead).
    double layerClipBeat(size_t layerIndex) const;

    /// Acquires or loads a cached VST plugin instance on the UI thread for `(slotKey, pluginPath)`.
    /// `forceReload` clears cached success/failure for the slot (used when the user picks a
    /// plugin again). `outError` receives the loader error when loading fails.
    std::shared_ptr<VstPluginInstance> acquireUiVstPlugin(const std::string& slotKey,
                                                          const std::string& pluginPath,
                                                          const std::string& initialStateB64,
                                                          std::string* outError = nullptr,
                                                          bool forceReload = false);

    /// True when any Layer Instrument, Layer Audio FX or Composition Audio FX is published
    /// and therefore the mixer must call renderBlock() every block. The AudioEngine idle
    /// fast path uses this so DAW MIDI clips/instruments are never skipped as "silent".
    bool needsRender() const;

    /// Renders all active Layer Instruments + Layer Audio FX for `frames` samples at 48 kHz
    /// and accumulates into `ioMixL` / `ioMixR` (applying `masterGain`).
    /// Also publishes per-clip FFT energy for active MIDI clips into `outClipPeaks`.
    int renderBlock(float* ioMixL, float* ioMixR, int frames, float masterGain,
                    std::vector<std::pair<uint64_t, std::array<float, 3>>>& outClipFft,
                    const LayerMediaStem* mediaStems = nullptr, size_t mediaStemCount = 0,
                    LayerAudioOutputStem* directStems = nullptr, size_t directStemCount = 0,
                    double masterBeat = -1.0, bool transportPaused = false);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace rona::render
