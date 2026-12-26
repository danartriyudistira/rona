#include "rona/engine/layer_synth_engine.h"

#include <cstdio>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <unordered_map>

#include "nodes/modules/audio/instrument/drum_player/drum_player.h"
#include "nodes/modules/audio/shared/infinite_modules.h"
#include "nodes/modules/audio/shared/instrument_dsp.h"
#include "nodes/modules/audio/shared/syntetika_modules.h"
#include "nodes/modules/midi/midi_macro.h"
#include "media/audio_fft.h"
#include "rona/platform/midi_input.h"
#include "rona/platform/midi_output.h"

namespace rona::render {
namespace {

uint64_t fnv1aJson(const core::json& j) {
    uint64_t h = 14695981039346656037ULL;
    if (j.is_null() || (j.is_object() && j.empty())) return h;
    const std::string dumped = j.dump();
    for (unsigned char c : dumped) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    return h == 0 ? 1ULL : h;
}

struct AuditionEvent {
    size_t layerIndex = 0;
    uint8_t pitch = 60;
    uint8_t velocity = 100;
    bool noteOn = true;
    bool recordable = false;
};

struct SeekBeatEvent {
    size_t layerIndex = 0;
    double beat = 0.0;
};

struct ScheduledExternalMidi {
    double beat = 0.0;
    uint8_t bytes[3] = {0, 0, 0};
    uint8_t length = 3;
    uint8_t order = 1; ///< 0 = NoteOff, 1 = NoteOn (ordering at identical beats)
};

struct LayerFxRuntime {
    std::string boundKind;
    uint64_t lastParamsHash = 0;
    std::unique_ptr<core::FreeverbEngine> reverb;
    std::unique_ptr<core::MultitapDelayEngine> delay;
    std::unique_ptr<core::PumperEngine> pumper;
    std::unique_ptr<core::StutterEngine> stutter;
    std::unique_ptr<core::LiveGranulatorEngine> granulator;
    std::unique_ptr<core::TransientShaperEngine> transient;
};

constexpr size_t kMaxLayerVoices = 128;
constexpr size_t kVoiceBankSize = 64;

size_t trackVoiceIndex(const LayerTrackSpec& tr) {
    if (tr.voiceIndex != static_cast<size_t>(-1)) return tr.voiceIndex;
    return tr.layerIndex;
}

struct LayerVoiceRuntime {
    std::string boundKind;
    uint64_t lastParamsHash = 0;

    // Built-in instruments. First-use engines are allocated on the UI thread in setTracks
    // and handed over through these atomics, so trigger/render on the audio thread never
    // allocates a synth instance.
    std::unique_ptr<core::DrumPlayerEngine> drumPlayer;
    std::unique_ptr<core::DrumSynthEngine> drumSynth;
    std::unique_ptr<core::ModelDSynthEngine> modelD;
    std::unique_ptr<core::WavetableSynthEngine> wavetable;
    std::unique_ptr<core::PolySynthEngine> polySynth;
    std::unique_ptr<core::KarplusStrongEngine> karplus;
    std::unique_ptr<core::MetallicResonatorEngine> metallic;
    std::atomic<core::DrumPlayerEngine*> preDrumPlayer{nullptr};
    std::atomic<core::DrumSynthEngine*> preDrumSynth{nullptr};
    std::atomic<core::ModelDSynthEngine*> preModelD{nullptr};
    std::atomic<core::WavetableSynthEngine*> preWavetable{nullptr};
    std::atomic<core::PolySynthEngine*> prePolySynth{nullptr};
    std::atomic<core::KarplusStrongEngine*> preKarplus{nullptr};
    std::atomic<core::MetallicResonatorEngine*> preMetallic{nullptr};

    std::vector<LayerFxRuntime> fxChain;

    // Clip sequencer state (persistent across clips on this layer)
    uint64_t currentClipId = 0;
    uint64_t currentGeneration = 0;
    uint64_t currentMidiRevision = 0;
    uint64_t lastAutomationToken = 0; ///< nonzero while a clip Synth Macro envelope drove config
    bool hadMidiClip = false;
    double clipBeatPos = 0.0;
    bool wasPlaying = false;
    std::array<uint8_t, 128> clipHeldNotes{};
    int silentBlocks = 100;
    // Audio-thread only: block-ramped layer/master/pan gain (smooths slider zipper noise).
    float rampGainL = 1.0f;
    float rampGainR = 1.0f;
    bool rampInit = false;

    // Negative-offset External MIDI Out lookahead cursor (per layer).
    bool externalMidiLookaheadValid = false;
    uint64_t externalMidiClipId = 0;
    uint64_t externalMidiClipGeneration = 0;
    uint64_t externalMidiClipRevision = 0;
    double externalMidiSentBeat = 0.0;
    double externalMidiLoopBeats = 0.0;
    double externalMidiOffsetMs = 0.0;
    double externalMidiBpm = 0.0;
    int externalMidiOutChannel = -1;

    std::unique_ptr<media::FftAnalyzer> fft;
};

void resetLayerVoice(LayerVoiceRuntime& voice) {
    if (voice.drumPlayer) voice.drumPlayer->allNotesOff();
    if (voice.drumSynth) voice.drumSynth->allNotesOff();
    if (voice.modelD) voice.modelD->allNotesOff();
    if (voice.wavetable) voice.wavetable->allNotesOff();
    if (voice.polySynth) voice.polySynth->allNotesOff();
    if (voice.karplus) voice.karplus->allNotesOff();
    if (voice.metallic) voice.metallic->allNotesOff();
    voice.currentClipId = 0;
    voice.currentGeneration = 0;
    voice.currentMidiRevision = 0;
    voice.lastAutomationToken = 0;
    voice.hadMidiClip = false;
    voice.wasPlaying = false;
    voice.clipBeatPos = 0.0;
    voice.clipHeldNotes.fill(0);
    voice.silentBlocks = 100;
    voice.externalMidiLookaheadValid = false;
    voice.rampInit = false;
    if (voice.fft) voice.fft->reset();
}

struct PreparedInstrumentConfigs {
    core::DrumPlayerConfig drumPlayer{};
    core::DrumSynthConfig drumSynth{};
    core::ModelDSynthConfig modelD{};
    core::WavetableSynthConfig wavetable{};
    core::PolySynthConfig polySynth{};
    core::KarplusStrongConfig karplus{};
    core::MetallicResonatorConfig metallic{};
};

struct PreparedFxConfigs {
    core::FreeverbConfig reverb{};
    core::MultitapDelayConfig delay{};
    core::PumperConfig pumper{};
    core::StutterConfig stutter{};
    core::LiveGranulatorConfig granulator{};
    core::TransientShaperConfig transient{};
};

struct EvaluatedMacroValues {
    std::array<float, 5> real{};
    std::array<bool, 5> set{};
};

/// True when the active MIDI clip carries at least one non-empty Synth Macro envelope that
/// maps onto a macro supported by the track's built-in instrument.
bool trackHasMacroAutomation(const LayerTrackSpec& tr) {
    if (!tr.midiClip || tr.midiClip->synth_macro_envelopes.empty()) return false;
    if (!core::midiMacroBindings(tr.instrument.kind)) return false;
    for (const core::MidiMacroEnvelope& env : tr.midiClip->synth_macro_envelopes) {
        if (env.keyframes.empty()) continue;
        if (core::midiMacroSlotIndex(tr.instrument.kind, env.key) >= 0) return true;
    }
    return false;
}

/// Evaluates all per-clip macro envelopes at a clip-local beat into real macro values.
void evaluateMacroAutomation(const LayerTrackSpec& tr, double beat,
                             EvaluatedMacroValues& out) {
    out = EvaluatedMacroValues{};
    if (!tr.midiClip) return;
    const core::MidiMacroBindingTable* bindings =
        core::midiMacroBindings(tr.instrument.kind);
    if (!bindings) return;
    for (const core::MidiMacroEnvelope& env : tr.midiClip->synth_macro_envelopes) {
        if (env.keyframes.empty()) continue;
        const int slot = core::midiMacroSlotIndex(tr.instrument.kind, env.key);
        if (slot < 0 || slot >= static_cast<int>(out.set.size())) continue;
        out.real[static_cast<size_t>(slot)] =
            core::midiMacroNormToReal((*bindings)[static_cast<size_t>(slot)],
                                      core::midiMacroEnvelopeValue(env, beat));
        out.set[static_cast<size_t>(slot)] = true;
    }
}

/// Copies the UI-prepared base config for the track's instrument kind, overlays the
/// evaluated macro values and pushes it into the engine. Configs are POD except DrumPlayer,
/// whose scalar macro setter avoids copying pad strings on the audio thread.
void applyMacroAutomationConfig(LayerVoiceRuntime& voice, const LayerTrackSpec& tr,
                                const PreparedInstrumentConfigs& base,
                                const EvaluatedMacroValues& v) {
    const std::string& kind = tr.instrument.kind;
    if (kind == "poly_synth" && voice.polySynth) {
        core::PolySynthConfig cfg = base.polySynth;
        if (v.set[0]) cfg.cutoff = std::clamp(v.real[0], 60.0f, 12000.0f);
        if (v.set[1]) cfg.resonance = std::clamp(v.real[1], 0.0f, 0.95f);
        if (v.set[2]) cfg.env_mod = std::clamp(v.real[2], 0.0f, 1.0f);
        if (v.set[3]) cfg.release = std::clamp(v.real[3], 0.005f, 4.0f);
        if (v.set[4]) cfg.drive = std::clamp(v.real[4], 0.0f, 1.0f);
        voice.polySynth->configure(cfg);
    } else if (kind == "model_d" && voice.modelD) {
        core::ModelDSynthConfig cfg = base.modelD;
        if (v.set[0]) cfg.cutoff = std::clamp(v.real[0], 40.0f, 12000.0f);
        if (v.set[1]) cfg.resonance = std::clamp(v.real[1], 0.0f, 0.95f);
        if (v.set[2]) cfg.filter_env = std::clamp(v.real[2], 0.0f, 1.0f);
        if (v.set[3]) cfg.release = std::clamp(v.real[3], 0.005f, 4.0f);
        if (v.set[4]) cfg.filter_drive = std::clamp(v.real[4], 0.0f, 1.0f);
        voice.modelD->configure(cfg);
    } else if (kind == "wavetable" && voice.wavetable) {
        core::WavetableSynthConfig cfg = base.wavetable;
        if (v.set[0]) cfg.wave_pos = std::clamp(v.real[0], 0.0f, 1.0f);
        if (v.set[1]) cfg.cutoff = std::clamp(v.real[1], 40.0f, 12000.0f);
        if (v.set[2]) cfg.resonance = std::clamp(v.real[2], 0.0f, 0.95f);
        if (v.set[3]) cfg.warp = std::clamp(v.real[3], -1.0f, 1.0f);
        if (v.set[4]) cfg.release = std::clamp(v.real[4], 0.005f, 4.0f);
        voice.wavetable->configure(cfg);
    } else if (kind == "karplus_strong" && voice.karplus) {
        core::KarplusStrongConfig cfg = base.karplus;
        if (v.set[0]) cfg.feedback = std::clamp(v.real[0], 0.80f, 0.9999f);
        if (v.set[1]) cfg.filter = std::clamp(v.real[1], 0.05f, 3.0f);
        if (v.set[2]) cfg.exciter_freq = std::clamp(v.real[2], 20.0f, 1000.0f);
        if (v.set[3]) cfg.excitation = std::clamp(v.real[3], 0.0f, 0.25f);
        if (v.set[4]) cfg.pitch_tone = std::clamp(v.real[4], -2.0f, 2.0f);
        voice.karplus->configure(cfg);
    } else if (kind == "metallic" && voice.metallic) {
        core::MetallicResonatorConfig cfg = base.metallic;
        if (v.set[0]) cfg.decay = std::clamp(v.real[0], 0.1f, 6.0f);
        if (v.set[1]) cfg.inharmonicity = std::clamp(v.real[1], 0.0f, 1.0f);
        if (v.set[2]) cfg.strike_hardness = std::clamp(v.real[2], 0.0f, 1.0f);
        if (v.set[3]) cfg.damping = std::clamp(v.real[3], 0.0f, 1.0f);
        if (v.set[4]) cfg.detune = std::clamp(v.real[4], 0.0f, 1.0f);
        voice.metallic->configure(cfg);
    } else if (kind == "drum_synth" && voice.drumSynth) {
        core::DrumSynthConfig cfg = base.drumSynth;
        if (v.set[0]) cfg.tune = std::clamp(v.real[0], -12.0f, 12.0f);
        if (v.set[1]) cfg.kick_punch = std::clamp(v.real[1], 0.0f, 1.0f);
        if (v.set[2]) cfg.snare_snap = std::clamp(v.real[2], 0.0f, 1.0f);
        if (v.set[3]) cfg.decay = std::clamp(v.real[3], 0.2f, 2.5f);
        if (v.set[4]) cfg.drive = std::clamp(v.real[4], 0.0f, 1.0f);
        voice.drumSynth->configure(cfg);
    } else if (kind == "drum_player" && voice.drumPlayer) {
        const core::DrumPlayerConfig& cfg = base.drumPlayer;
        const float speed = v.set[0] ? v.real[0] : cfg.speed;
        const int widen =
            v.set[1] ? static_cast<int>(std::lround(v.real[1])) : cfg.widen;
        const float start = v.set[2] ? v.real[2] : cfg.start_offset;
        const int seed =
            v.set[3] ? static_cast<int>(std::lround(v.real[3])) : cfg.kit_seed;
        const float vol = v.set[4] ? v.real[4] : cfg.volume;
        voice.drumPlayer->setMacroValues(speed, widen, start, seed, vol);
    }
}

/// Restores the shared layer instrument's base config when an automated clip stops/clears
/// its envelopes (otherwise the last automated macro value would remain stuck).
void configureBuiltInBaseConfig(LayerVoiceRuntime& voice, const LayerTrackSpec& tr,
                                const PreparedInstrumentConfigs& base) {
    const std::string& kind = tr.instrument.kind;
    if (kind == "poly_synth" && voice.polySynth)
        voice.polySynth->configure(base.polySynth);
    else if (kind == "model_d" && voice.modelD)
        voice.modelD->configure(base.modelD);
    else if (kind == "wavetable" && voice.wavetable)
        voice.wavetable->configure(base.wavetable);
    else if (kind == "karplus_strong" && voice.karplus)
        voice.karplus->configure(base.karplus);
    else if (kind == "metallic" && voice.metallic)
        voice.metallic->configure(base.metallic);
    else if (kind == "drum_synth" && voice.drumSynth)
        voice.drumSynth->configure(base.drumSynth);
    else if (kind == "drum_player" && voice.drumPlayer)
        voice.drumPlayer->configure(base.drumPlayer);
}

struct PublishedTracks {
    std::vector<LayerTrackSpec> tracks;
    std::array<bool, kMaxLayerVoices> usedVoices{};
    CompositionAudioFxChain masterFx;
    /// True when tracks/fx exist; false for a cleanup-only snapshot after the last
    /// track disappears, so the engine can flush held notes once without a UI/audio
    /// race on the `needsRender` flag.
    bool hasRenderableContent = false;
    mutable std::atomic<bool> cleanupPending{false};
    mutable std::atomic<bool> resetAllVoices{false};
    double bpm = 120.0;
    // Parsed on the UI/publisher thread in setTracks so renderBlock never parses JSON on
    // the audio thread when a slider changes a synth/FX parameter.
    std::vector<PreparedInstrumentConfigs> preparedInstruments;
    std::vector<std::vector<PreparedFxConfigs>> preparedFx;
    std::vector<PreparedFxConfigs> preparedMasterFx;
};

const PreparedFxConfigs& preparedFxFor(const core::LayerAudioFxSpec& spec,
                                       PreparedFxConfigs& scratch) {
    if (spec.kind == "reverb") scratch.reverb = core::freeverbConfigFromJson(spec.params);
    else if (spec.kind == "multitap_delay") scratch.delay = core::multitapDelayConfigFromJson(spec.params);
    else if (spec.kind == "pumper") scratch.pumper = core::pumperConfigFromJson(spec.params);
    else if (spec.kind == "stutter") scratch.stutter = core::stutterConfigFromJson(spec.params);
    else if (spec.kind == "granulator") scratch.granulator = core::liveGranulatorConfigFromJson(spec.params);
    else if (spec.kind == "transient_shaper") scratch.transient = core::transientShaperConfigFromJson(spec.params);
    return scratch;
}

} // namespace

struct LayerSynthEngine::Impl {
    int sampleRate = 48000;
    int maxBlock = 512;

    std::mutex publishMutex;
    std::shared_ptr<const PublishedTracks> publishedOwner;
    std::atomic<const PublishedTracks*> publishedRaw{nullptr};
    std::atomic<bool> needsRender{false};
    std::vector<std::pair<std::shared_ptr<const PublishedTracks>, uint64_t>> retiredPublished;
    std::atomic<uint64_t> renderBlockCount{0};
    std::array<uint32_t, kMaxLayerVoices> uiPrewarmedKinds{};

    static uint32_t instrumentKindBit(const std::string& kind) {
        if (kind == "drum_player") return 1u << 0;
        if (kind == "drum_synth") return 1u << 1;
        if (kind == "model_d") return 1u << 2;
        if (kind == "wavetable") return 1u << 3;
        if (kind == "poly_synth") return 1u << 4;
        if (kind == "karplus_strong") return 1u << 5;
        if (kind == "metallic") return 1u << 6;
        return 0u;
    }

    /// UI-thread prewarm: allocate each requested built-in instrument before its track
    /// snapshot is published, then hand it to the audio thread through the per-voice atomic.
    void prewarmBuiltInInstrumentsLocked(const std::vector<LayerTrackSpec>& tracks) {
        for (const LayerTrackSpec& tr : tracks) {
            const size_t voiceIndex = trackVoiceIndex(tr);
            if (voiceIndex >= voices.size()) continue;
            const uint32_t bit = instrumentKindBit(tr.instrument.kind);
            if (bit == 0 || (uiPrewarmedKinds[voiceIndex] & bit) != 0) continue;
            LayerVoiceRuntime& v = voices[voiceIndex];
            if (tr.instrument.kind == "drum_player")
                v.preDrumPlayer.store(new core::DrumPlayerEngine(), std::memory_order_release);
            else if (tr.instrument.kind == "drum_synth")
                v.preDrumSynth.store(new core::DrumSynthEngine(), std::memory_order_release);
            else if (tr.instrument.kind == "model_d")
                v.preModelD.store(new core::ModelDSynthEngine(), std::memory_order_release);
            else if (tr.instrument.kind == "wavetable")
                v.preWavetable.store(new core::WavetableSynthEngine(), std::memory_order_release);
            else if (tr.instrument.kind == "poly_synth")
                v.prePolySynth.store(new core::PolySynthEngine(), std::memory_order_release);
            else if (tr.instrument.kind == "karplus_strong")
                v.preKarplus.store(new core::KarplusStrongEngine(), std::memory_order_release);
            else if (tr.instrument.kind == "metallic")
                v.preMetallic.store(new core::MetallicResonatorEngine(), std::memory_order_release);
            uiPrewarmedKinds[voiceIndex] |= bit;
        }
    }

    // UI-thread VST cache keyed by slotKey + "|" + pluginPath. Failed loads are cached
    // too (with their error message) so a bad plug-in is not retried 60x/s by the UI tick.
    std::mutex uiVstMutex;
    std::unordered_map<std::string, std::shared_ptr<VstPluginInstance>> uiVstCache;
    std::unordered_map<std::string, std::string> uiVstFailures;

    // Lock-free audition ring (UI -> Audio thread)
    static constexpr size_t kAudRingSize = 128;
    std::array<AuditionEvent, kAudRingSize> audRing{};
    std::atomic<uint32_t> audWrite{0};
    std::atomic<uint32_t> audRead{0};

    // Lock-free seek ring (UI Beat Ruler scrub -> Audio thread)
    static constexpr size_t kSeekRingSize = 32;
    std::array<SeekBeatEvent, kSeekRingSize> seekRing{};
    std::atomic<uint32_t> seekWrite{0};
    std::atomic<uint32_t> seekRead{0};

    // Lock-free recorded live MIDI ring (Audio thread -> UI Overdub recorder)
    static constexpr size_t kRecRingSize = 256;
    std::array<RecordedLayerMidiEvent, kRecRingSize> recRing{};
    std::atomic<uint32_t> recWrite{0};
    std::atomic<uint32_t> recRead{0};

    // Master BeatClock synchronization anchor
    std::atomic<double> pendingMasterBeat{-1.0};
    std::atomic<bool> pendingHardResync{false};
    double engineMasterBeat = 0.0;
    bool engineMasterInit = false;

    // Lock-free UI playhead feedback per layer (up to 64 layers)
    static constexpr size_t kMaxPlayheadLayers = 64;
    std::array<std::atomic<double>, kMaxPlayheadLayers> uiLayerBeat{};

    // Audio-thread owned state. Fixed-size array: atomics make voices non-movable, and a
    // fixed pool is exactly what we want on the real-time path anyway.
    std::array<LayerVoiceRuntime, kMaxLayerVoices> voices;
    std::vector<LayerFxRuntime> masterFxChain;
    uint64_t hwMidiCursor = 0;
    bool hwCursorInit = false;

    std::vector<float> trackL;
    std::vector<float> trackR;
    std::vector<float> fxOutL;
    std::vector<float> fxOutR;
    std::vector<core::SampleMidiEvent> sampleMidiScratch;
    std::vector<VstMidiNoteEvent> vstMidiScratch;
    std::vector<ScheduledExternalMidi> externalMidiScratch;

    Impl(int sr, int mb)
        : sampleRate(sr > 8000 ? sr : 48000),
          maxBlock(std::clamp(mb, 64, 4096)),
          trackL(static_cast<size_t>(maxBlock), 0.0f),
          trackR(static_cast<size_t>(maxBlock), 0.0f),
          fxOutL(static_cast<size_t>(maxBlock), 0.0f),
          fxOutR(static_cast<size_t>(maxBlock), 0.0f) {
        sampleMidiScratch.reserve(1024);
        vstMidiScratch.reserve(1024);
        externalMidiScratch.reserve(1024);
        // Preallocate the voice pool off the audio thread: renderBlock() never resizes the
        // voice pool, lazily allocates an FFT, or grows the per-voice FX vector in steady use.
        for (LayerVoiceRuntime& voice : voices) {
            voice.fft = std::make_unique<media::FftAnalyzer>(sampleRate);
            voice.fxChain.reserve(8);
        }
        masterFxChain.reserve(8);
        for (auto& b : uiLayerBeat) b.store(0.0, std::memory_order_relaxed);
    }

    ~Impl() {
        // Release prewarmed engines that were never consumed by the audio thread.
        for (LayerVoiceRuntime& v : voices) {
            delete v.preDrumPlayer.exchange(nullptr, std::memory_order_acquire);
            delete v.preDrumSynth.exchange(nullptr, std::memory_order_acquire);
            delete v.preModelD.exchange(nullptr, std::memory_order_acquire);
            delete v.preWavetable.exchange(nullptr, std::memory_order_acquire);
            delete v.prePolySynth.exchange(nullptr, std::memory_order_acquire);
            delete v.preKarplus.exchange(nullptr, std::memory_order_acquire);
            delete v.preMetallic.exchange(nullptr, std::memory_order_acquire);
        }
    }

    static void dispatchBuiltInMidi(LayerVoiceRuntime& v, const std::string& kind,
                                    const core::ScheduledMidiEvent& ev) {
        if (kind == "drum_player" && v.drumPlayer) v.drumPlayer->triggerEvent(ev);
        else if (kind == "drum_synth" && v.drumSynth) v.drumSynth->triggerEvent(ev);
        else if (kind == "model_d" && v.modelD) v.modelD->triggerEvent(ev);
        else if (kind == "wavetable" && v.wavetable) v.wavetable->triggerEvent(ev);
        else if (kind == "poly_synth" && v.polySynth) v.polySynth->triggerEvent(ev);
        else if (kind == "karplus_strong" && v.karplus) v.karplus->triggerEvent(ev);
        else if (kind == "metallic" && v.metallic) v.metallic->triggerEvent(ev);
    }

    static void ensureBuiltInInstrument(LayerVoiceRuntime& v,
                                        const core::LayerInstrumentSpec& spec,
                                        uint64_t paramsHash,
                                        const PreparedInstrumentConfigs& cfg) {
        if (v.boundKind != spec.kind) {
            // Silence the previously active engine but keep the instances alive: engine
            // objects are prewarmed from the UI thread and never allocated/freed on the
            // audio thread on a kind switch.
            if (v.drumPlayer) v.drumPlayer->allNotesOff();
            if (v.drumSynth) v.drumSynth->allNotesOff();
            if (v.modelD) v.modelD->allNotesOff();
            if (v.wavetable) v.wavetable->allNotesOff();
            if (v.polySynth) v.polySynth->allNotesOff();
            if (v.karplus) v.karplus->allNotesOff();
            if (v.metallic) v.metallic->allNotesOff();
            v.boundKind = spec.kind;
            v.lastParamsHash = 0;
        }
        if (spec.kind == "none" || spec.kind == "vst" || spec.kind == "node" ||
            spec.kind == "midi_out") {
            return;
        }
        const bool needConfigure = (v.lastParamsHash != paramsHash);

        if (spec.kind == "drum_player") {
            if (!v.drumPlayer) {
                if (auto* pre = v.preDrumPlayer.exchange(nullptr, std::memory_order_acquire))
                    v.drumPlayer.reset(pre);
                else
                    v.drumPlayer = std::make_unique<core::DrumPlayerEngine>();
                v.drumPlayer->configure(cfg.drumPlayer);
                v.lastParamsHash = paramsHash;
            } else if (needConfigure) {
                v.drumPlayer->configure(cfg.drumPlayer);
                v.lastParamsHash = paramsHash;
            }
        } else if (spec.kind == "drum_synth") {
            if (!v.drumSynth || needConfigure) {
                if (!v.drumSynth) {
                    if (auto* pre = v.preDrumSynth.exchange(nullptr, std::memory_order_acquire))
                        v.drumSynth.reset(pre);
                    else
                        v.drumSynth = std::make_unique<core::DrumSynthEngine>();
                }
                v.drumSynth->configure(cfg.drumSynth);
                v.lastParamsHash = paramsHash;
            }
        } else if (spec.kind == "model_d") {
            if (!v.modelD || needConfigure) {
                if (!v.modelD) {
                    if (auto* pre = v.preModelD.exchange(nullptr, std::memory_order_acquire))
                        v.modelD.reset(pre);
                    else
                        v.modelD = std::make_unique<core::ModelDSynthEngine>();
                }
                v.modelD->configure(cfg.modelD);
                v.lastParamsHash = paramsHash;
            }
        } else if (spec.kind == "wavetable") {
            if (!v.wavetable || needConfigure) {
                if (!v.wavetable) {
                    if (auto* pre = v.preWavetable.exchange(nullptr, std::memory_order_acquire))
                        v.wavetable.reset(pre);
                    else
                        v.wavetable = std::make_unique<core::WavetableSynthEngine>();
                }
                v.wavetable->configure(cfg.wavetable);
                v.lastParamsHash = paramsHash;
            }
        } else if (spec.kind == "poly_synth") {
            if (!v.polySynth || needConfigure) {
                if (!v.polySynth) {
                    if (auto* pre = v.prePolySynth.exchange(nullptr, std::memory_order_acquire))
                        v.polySynth.reset(pre);
                    else
                        v.polySynth = std::make_unique<core::PolySynthEngine>();
                }
                v.polySynth->configure(cfg.polySynth);
                v.lastParamsHash = paramsHash;
            }
        } else if (spec.kind == "karplus_strong") {
            if (!v.karplus || needConfigure) {
                if (!v.karplus) {
                    if (auto* pre = v.preKarplus.exchange(nullptr, std::memory_order_acquire))
                        v.karplus.reset(pre);
                    else
                        v.karplus = std::make_unique<core::KarplusStrongEngine>();
                }
                v.karplus->configure(cfg.karplus);
                v.lastParamsHash = paramsHash;
            }
        } else if (spec.kind == "metallic") {
            if (!v.metallic || needConfigure) {
                if (!v.metallic) {
                    if (auto* pre = v.preMetallic.exchange(nullptr, std::memory_order_acquire))
                        v.metallic.reset(pre);
                    else
                        v.metallic = std::make_unique<core::MetallicResonatorEngine>();
                }
                v.metallic->configure(cfg.metallic);
                v.lastParamsHash = paramsHash;
            }
        }
    }

    static void ensureBuiltInFx(LayerFxRuntime& fx, const core::LayerAudioFxSpec& spec,
                                uint64_t paramsHash, const PreparedFxConfigs& cfg) {
        if (fx.boundKind != spec.kind) {
            fx = LayerFxRuntime{};
            fx.boundKind = spec.kind;
        }
        const bool changed = (fx.lastParamsHash != paramsHash);
        if (spec.kind == "reverb") {
            if (!fx.reverb || changed) {
                if (!fx.reverb) fx.reverb = std::make_unique<core::FreeverbEngine>();
                fx.reverb->configure(cfg.reverb);
                fx.lastParamsHash = paramsHash;
            }
        } else if (spec.kind == "multitap_delay") {
            if (!fx.delay || changed) {
                if (!fx.delay) fx.delay = std::make_unique<core::MultitapDelayEngine>();
                fx.delay->configure(cfg.delay);
                fx.lastParamsHash = paramsHash;
            }
        } else if (spec.kind == "pumper") {
            if (!fx.pumper || changed) {
                if (!fx.pumper) fx.pumper = std::make_unique<core::PumperEngine>();
                fx.pumper->configure(cfg.pumper);
                fx.lastParamsHash = paramsHash;
            }
        } else if (spec.kind == "stutter") {
            if (!fx.stutter || changed) {
                if (!fx.stutter) fx.stutter = std::make_unique<core::StutterEngine>();
                fx.stutter->configure(cfg.stutter);
                fx.lastParamsHash = paramsHash;
            }
        } else if (spec.kind == "granulator") {
            if (!fx.granulator || changed) {
                if (!fx.granulator) fx.granulator = std::make_unique<core::LiveGranulatorEngine>();
                fx.granulator->configure(cfg.granulator);
                fx.lastParamsHash = paramsHash;
            }
        } else if (spec.kind == "transient_shaper") {
            if (!fx.transient || changed) {
                if (!fx.transient) fx.transient = std::make_unique<core::TransientShaperEngine>();
                fx.transient->configure(cfg.transient);
                fx.lastParamsHash = paramsHash;
            }
        }
    }
};

LayerSynthEngine::LayerSynthEngine(int sampleRate, int maxBlockFrames)
    : impl_(std::make_unique<Impl>(sampleRate, maxBlockFrames)) {}

LayerSynthEngine::~LayerSynthEngine() = default;

void LayerSynthEngine::setTracks(std::vector<LayerTrackSpec> tracks, double bpm,
                                 CompositionAudioFxChain masterFx) {
    for (LayerTrackSpec& tr : tracks) {
        if (tr.instrumentParamsHash == 0) tr.instrumentParamsHash = fnv1aJson(tr.instrument.params);
        if (tr.fxParamsHashes.size() != tr.audioFx.size()) {
            tr.fxParamsHashes.resize(tr.audioFx.size());
            for (size_t f = 0; f < tr.audioFx.size(); ++f) {
                tr.fxParamsHashes[f] = fnv1aJson(tr.audioFx[f].params);
            }
        }
    }
    // Master FX parameter edits must take effect immediately even when the chain length is
    // unchanged, so always fingerprint the published chain.
    masterFx.fxParamsHashes.resize(masterFx.audioFx.size());
    for (size_t f = 0; f < masterFx.audioFx.size(); ++f) {
        masterFx.fxParamsHashes[f] = fnv1aJson(masterFx.audioFx[f].params);
    }
    auto next = std::make_shared<PublishedTracks>();
    next->tracks = std::move(tracks);
    for (const LayerTrackSpec& tr : next->tracks) {
        const size_t voiceIndex = trackVoiceIndex(tr);
        if (voiceIndex < next->usedVoices.size()) next->usedVoices[voiceIndex] = true;
    }
    next->masterFx = std::move(masterFx);
    next->bpm = bpm > 1.0 ? bpm : 120.0;
    // Parse instrument/FX configs on this (UI/publisher) thread. The audio thread only
    // copies the already-built POD configs into the engines when parameters change.
    next->preparedInstruments.resize(next->tracks.size());
    next->preparedFx.resize(next->tracks.size());
    for (size_t t = 0; t < next->tracks.size(); ++t) {
        const LayerTrackSpec& tr = next->tracks[t];
        const core::LayerInstrumentSpec& spec = tr.instrument;
        PreparedInstrumentConfigs& pi = next->preparedInstruments[t];
        if (spec.kind == "drum_player")
            pi.drumPlayer = core::drumPlayerConfigFromJson(spec.params, core::json::object());
        else if (spec.kind == "drum_synth")
            pi.drumSynth = core::drumSynthConfigFromJson(spec.params);
        else if (spec.kind == "model_d")
            pi.modelD = core::modelDSynthConfigFromJson(spec.params);
        else if (spec.kind == "wavetable")
            pi.wavetable = core::wavetableSynthConfigFromJson(spec.params);
        else if (spec.kind == "poly_synth")
            pi.polySynth = core::polySynthConfigFromJson(spec.params);
        else if (spec.kind == "karplus_strong")
            pi.karplus = core::karplusStrongConfigFromJson(spec.params);
        else if (spec.kind == "metallic")
            pi.metallic = core::metallicResonatorConfigFromJson(spec.params);
        auto& pfx = next->preparedFx[t];
        pfx.resize(tr.audioFx.size());
        for (size_t f = 0; f < tr.audioFx.size(); ++f)
            preparedFxFor(tr.audioFx[f], pfx[f]);
    }
    next->preparedMasterFx.resize(next->masterFx.audioFx.size());
    for (size_t f = 0; f < next->masterFx.audioFx.size(); ++f)
        preparedFxFor(next->masterFx.audioFx[f], next->preparedMasterFx[f]);
    const bool masterFxActive =
        std::any_of(next->masterFx.audioFx.begin(), next->masterFx.audioFx.end(),
                    [](const core::LayerAudioFxSpec& fx) { return fx.active(); });
    next->hasRenderableContent = !next->tracks.empty() || masterFxActive;
    const uint64_t nowBlock = impl_->renderBlockCount.load(std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(impl_->publishMutex);
    impl_->prewarmBuiltInInstrumentsLocked(next->tracks);
    if (impl_->publishedOwner) {
        impl_->retiredPublished.emplace_back(std::move(impl_->publishedOwner), nowBlock);
    }
    const bool hadPublishedTracks =
        impl_->publishedOwner && !impl_->publishedOwner->tracks.empty();
    const bool oldCleanupPending =
        impl_->publishedOwner &&
        impl_->publishedOwner->cleanupPending.load(std::memory_order_acquire);
    next->cleanupPending.store(
        !next->hasRenderableContent && (hadPublishedTracks || oldCleanupPending),
        std::memory_order_release);
    next->resetAllVoices.store(oldCleanupPending && next->hasRenderableContent,
                               std::memory_order_release);
    const bool needRender =
        next->hasRenderableContent || next->cleanupPending.load(std::memory_order_relaxed);
    impl_->publishedOwner = std::move(next);
    impl_->publishedRaw.store(impl_->publishedOwner.get(), std::memory_order_release);
    impl_->needsRender.store(needRender, std::memory_order_release);
    auto& retired = impl_->retiredPublished;
    retired.erase(
        std::remove_if(retired.begin(), retired.end(),
                       [&](const auto& entry) { return nowBlock - entry.second >= 2; }),
        retired.end());
}

void LayerSynthEngine::syncMasterBeat(double masterBeat, bool hardResync) {
    impl_->pendingMasterBeat.store(masterBeat, std::memory_order_relaxed);
    if (hardResync) {
        impl_->pendingHardResync.store(true, std::memory_order_release);
    }
}

void LayerSynthEngine::seekLayerClipBeat(size_t layerIndex, double beat) {
    const uint32_t w = impl_->seekWrite.load(std::memory_order_relaxed);
    const uint32_t r = impl_->seekRead.load(std::memory_order_acquire);
    if (w - r >= Impl::kSeekRingSize - 1) return;
    SeekBeatEvent& slot = impl_->seekRing[w % Impl::kSeekRingSize];
    slot.layerIndex = layerIndex;
    slot.beat = std::max(0.0, beat);
    impl_->seekWrite.store(w + 1, std::memory_order_release);
}

void LayerSynthEngine::triggerAuditionNote(size_t layerIndex, int pitch, float velocity,
                                           bool noteOn, bool recordable) {
    const uint32_t w = impl_->audWrite.load(std::memory_order_relaxed);
    const uint32_t r = impl_->audRead.load(std::memory_order_acquire);
    if (w - r >= Impl::kAudRingSize - 1) return;
    AuditionEvent& slot = impl_->audRing[w % Impl::kAudRingSize];
    slot.layerIndex = layerIndex;
    slot.pitch = static_cast<uint8_t>(std::clamp(pitch, 0, 127));
    slot.velocity = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(velocity * 127.0f)), 1, 127));
    slot.noteOn = noteOn;
    slot.recordable = recordable;
    impl_->audWrite.store(w + 1, std::memory_order_release);
}

size_t LayerSynthEngine::drainRecordedMidi(RecordedLayerMidiEvent* outEvents, size_t maxEvents) {
    if (!outEvents || maxEvents == 0) return 0;
    size_t count = 0;
    while (count < maxEvents) {
        const uint32_t r = impl_->recRead.load(std::memory_order_relaxed);
        const uint32_t w = impl_->recWrite.load(std::memory_order_acquire);
        if (r == w) break;
        outEvents[count++] = impl_->recRing[r % Impl::kRecRingSize];
        impl_->recRead.store(r + 1, std::memory_order_release);
    }
    return count;
}

double LayerSynthEngine::layerClipBeat(size_t layerIndex) const {
    if (layerIndex >= Impl::kMaxPlayheadLayers) return 0.0;
    return impl_->uiLayerBeat[layerIndex].load(std::memory_order_relaxed);
}

std::shared_ptr<VstPluginInstance> LayerSynthEngine::acquireUiVstPlugin(
    const std::string& slotKey, const std::string& pluginPath, const std::string& initialStateB64,
    std::string* outError, bool forceReload) {
    if (pluginPath.empty()) return nullptr;
    const std::string cacheKey = slotKey + "|" + pluginPath;
    const std::string slotPrefix = slotKey + "|";
    std::lock_guard<std::mutex> lock(impl_->uiVstMutex);
    if (forceReload) {
        for (auto cit = impl_->uiVstCache.begin(); cit != impl_->uiVstCache.end();) {
            if (cit->first.rfind(slotPrefix, 0) == 0) cit = impl_->uiVstCache.erase(cit);
            else ++cit;
        }
        for (auto fit = impl_->uiVstFailures.begin(); fit != impl_->uiVstFailures.end();) {
            if (fit->first.rfind(slotPrefix, 0) == 0) fit = impl_->uiVstFailures.erase(fit);
            else ++fit;
        }
    }
    if (const auto it = impl_->uiVstCache.find(cacheKey); it != impl_->uiVstCache.end())
        return it->second;
    if (const auto fit = impl_->uiVstFailures.find(cacheKey);
        fit != impl_->uiVstFailures.end()) {
        if (outError) *outError = fit->second;
        return nullptr;
    }

    std::string error;
    const std::string* initial = initialStateB64.empty() ? nullptr : &initialStateB64;
    auto loaded = VstPluginInstance::load(pluginPath, static_cast<double>(impl_->sampleRate),
                                          impl_->maxBlock, &error, initial);
    if (!loaded || !loaded->valid()) {
        if (error.empty()) error = "Unknown VST load error";
        impl_->uiVstFailures[cacheKey] = error;
        if (outError) *outError = error;
        std::fprintf(stderr, "rona-vst: load failed slot=%s path=%s error=%s\n",
                     slotKey.c_str(), pluginPath.c_str(), error.c_str());
        return nullptr;
    }
    // Success: drop stale entries for this slot (old plugin path or older failures).
    for (auto cit = impl_->uiVstCache.begin(); cit != impl_->uiVstCache.end();) {
        if (cit->first.rfind(slotPrefix, 0) == 0) cit = impl_->uiVstCache.erase(cit);
        else ++cit;
    }
    for (auto fit = impl_->uiVstFailures.begin(); fit != impl_->uiVstFailures.end();) {
        if (fit->first.rfind(slotPrefix, 0) == 0) fit = impl_->uiVstFailures.erase(fit);
        else ++fit;
    }
    impl_->uiVstCache[cacheKey] = loaded;
    return loaded;
}

bool LayerSynthEngine::needsRender() const {
    if (!impl_ || !impl_->needsRender.load(std::memory_order_acquire)) return false;
    const PublishedTracks* snap = impl_->publishedRaw.load(std::memory_order_acquire);
    if (!snap) return false;
    if (snap->hasRenderableContent) return true;
    return snap->cleanupPending.load(std::memory_order_acquire);
}

int LayerSynthEngine::renderBlock(
    float* ioMixL, float* ioMixR, int frames, float masterGain,
    std::vector<std::pair<uint64_t, std::array<float, 3>>>& outClipFft,
    const LayerMediaStem* mediaStems, size_t mediaStemCount,
    LayerAudioOutputStem* directStems, size_t directStemCount, double masterBeat,
    bool transportPaused) {
    Impl& d = *impl_;
    if (!ioMixL || !ioMixR || frames <= 0) return 0;
    const int nFrames = std::min(frames, d.maxBlock);
    struct BlockEpochGuard {
        std::atomic<uint64_t>& counter;
        ~BlockEpochGuard() { counter.fetch_add(1, std::memory_order_release); }
    } blockEpoch{d.renderBlockCount};

    const PublishedTracks* snap = d.publishedRaw.load(std::memory_order_acquire);
    if (!snap) return 0;
    bool hasActiveMasterFx = false;
    for (const auto& fx : snap->masterFx.audioFx) {
        if (fx.active()) {
            hasActiveMasterFx = true;
            break;
        }
    }
    if (snap->resetAllVoices.exchange(false, std::memory_order_acq_rel)) {
        for (LayerVoiceRuntime& voice : d.voices) {
            resetLayerVoice(voice);
            voice.rampInit = false;
        }
    }
    // Release notes on voices whose track disappeared (e.g. clip instrument detached).
    // Runs before the early-exit so removing the last track still cleans up held notes.
    for (size_t vi = 0; vi < d.voices.size(); ++vi) {
        if (snap->usedVoices[vi]) continue;
        LayerVoiceRuntime& stale = d.voices[vi];
        if (stale.silentBlocks > 32 && !stale.wasPlaying) continue;
        resetLayerVoice(stale);
    }
    if (snap->tracks.empty() && !hasActiveMasterFx) {
        snap->cleanupPending.store(false, std::memory_order_release);
        return 0;
    }

    if (!d.hwCursorInit) {
        d.hwMidiCursor = MidiInput::instance().currentCursor();
        d.hwCursorInit = true;
    }
    std::array<HardwareMidiMessage, 64> hwMsgs{};
    const size_t hwCount =
        MidiInput::instance().readMessages(d.hwMidiCursor, hwMsgs.data(), hwMsgs.size());

    std::array<AuditionEvent, 64> audEvents{};
    size_t audCount = 0;
    while (audCount < audEvents.size()) {
        const uint32_t r = d.audRead.load(std::memory_order_relaxed);
        const uint32_t w = d.audWrite.load(std::memory_order_acquire);
        if (r == w) break;
        audEvents[audCount++] = d.audRing[r % Impl::kAudRingSize];
        d.audRead.store(r + 1, std::memory_order_release);
    }

    std::array<SeekBeatEvent, 16> seekEvents{};
    size_t seekCount = 0;
    while (seekCount < seekEvents.size()) {
        const uint32_t r = d.seekRead.load(std::memory_order_relaxed);
        const uint32_t w = d.seekWrite.load(std::memory_order_acquire);
        if (r == w) break;
        seekEvents[seekCount++] = d.seekRing[r % Impl::kSeekRingSize];
        d.seekRead.store(r + 1, std::memory_order_release);
    }

    const double bpm = snap->bpm;
    const double srDouble = static_cast<double>(d.sampleRate);
    const float srFloat = static_cast<float>(d.sampleRate);
    const double beatsPerFrame = (bpm / 60.0) / srDouble;
    const double blockBeats = beatsPerFrame * nFrames;

    // Sample-accurate 48 kHz master beat. The AudioEngine passes its authoritative
    // transport beat for every block so DAW layers, metronome clicks and node-graph AV
    // templates share one sample-aligned phase; the pending UI beat remains as a fallback
    // for callers that do not supply masterBeat.
    const bool hardResync = d.pendingHardResync.exchange(false, std::memory_order_acq_rel);
    const double uiMaster = d.pendingMasterBeat.load(std::memory_order_relaxed);
    if (masterBeat >= 0.0) {
        d.engineMasterBeat = masterBeat;
        d.engineMasterInit = true;
    } else if (!d.engineMasterInit && uiMaster >= 0.0) {
        d.engineMasterBeat = uiMaster;
        d.engineMasterInit = true;
    } else if (hardResync && uiMaster >= 0.0) {
        d.engineMasterBeat = uiMaster;
    }

    auto pushRecordedEvent = [&](size_t layerIdx, int rawPitch, int vel7, bool noteOn, double beatPos) {
        const uint32_t w = d.recWrite.load(std::memory_order_relaxed);
        const uint32_t r = d.recRead.load(std::memory_order_acquire);
        if (w - r >= Impl::kRecRingSize - 1) return;
        RecordedLayerMidiEvent& slot = d.recRing[w % Impl::kRecRingSize];
        slot.layerIndex = layerIdx;
        slot.pitch = static_cast<uint8_t>(std::clamp(rawPitch, 0, 127));
        slot.velocity = static_cast<uint8_t>(std::clamp(vel7, 0, 127));
        slot.noteOn = noteOn && vel7 > 0;
        slot.clipBeatPos = beatPos;
        d.recWrite.store(w + 1, std::memory_order_release);
    };

    int activeTracks = 0;

    for (size_t trackIndex = 0; trackIndex < snap->tracks.size(); ++trackIndex) {
        const LayerTrackSpec& tr = snap->tracks[trackIndex];
        const size_t voiceIndex = trackVoiceIndex(tr);
        if (voiceIndex >= d.voices.size()) continue;
        const bool trackPlaying = tr.playing && !transportPaused;
        // Automated tracks must stay awake even while temporarily silent: a later keyframe
        // can raise cutoff/volume/drive again without any new MIDI note event to wake them.
        const bool clipMacroAutomationActive =
            trackPlaying && tr.activeClipId != 0 && tr.midiClip && trackHasMacroAutomation(tr);
        LayerVoiceRuntime& voice = d.voices[voiceIndex];
        Impl::ensureBuiltInInstrument(voice, tr.instrument, tr.instrumentParamsHash,
                                       snap->preparedInstruments[trackIndex]);

        const LayerMediaStem* mediaStem = nullptr;
        if (!tr.clipInstrument) {
            for (size_t ms = 0; ms < mediaStemCount; ++ms) {
                if (mediaStems[ms].layerIndex == tr.layerIndex && mediaStems[ms].left &&
                    mediaStems[ms].right) {
                    mediaStem = &mediaStems[ms];
                    break;
                }
            }
        }
        bool hasActiveFx = false;
        for (const auto& fx : tr.audioFx) {
            if (fx.active()) {
                hasActiveFx = true;
                break;
            }
        }

        const bool hasInst =
            tr.instrument.active() && tr.instrument.kind != "node" &&
            tr.instrument.kind != "midi_out" &&
            (tr.instrument.kind != "vst" || (tr.vstInstrument && tr.vstInstrument->valid()));
        const bool hasExternalMidiOut = tr.instrument.midi_out_enabled;
        const bool nodeInstrument = tr.instrument.kind == "node" && !tr.instrument.bypass;
        const bool hasActiveFxMedia =
            hasActiveFx && (mediaStem != nullptr || voice.silentBlocks <= 32);
        if (!hasInst && !hasExternalMidiOut && !nodeInstrument && !hasActiveFxMedia) {
            voice.clipHeldNotes.fill(0);
            voice.wasPlaying = false;
            voice.currentClipId = tr.activeClipId;
            voice.currentGeneration = tr.clipGeneration;
            continue;
        }

        d.sampleMidiScratch.clear();
        d.vstMidiScratch.clear();

        auto sortScratchEvents = [&]() {
            if (d.sampleMidiScratch.empty()) return;
            std::stable_sort(d.sampleMidiScratch.begin(), d.sampleMidiScratch.end(),
                             [](const core::SampleMidiEvent& a, const core::SampleMidiEvent& b) {
                                 if (a.sample_offset != b.sample_offset)
                                     return a.sample_offset < b.sample_offset;
                                 // Process NoteOff before NoteOn at identical sample offset
                                 return a.event.type == core::ScheduledMidiEvent::Type::NoteOff &&
                                        b.event.type == core::ScheduledMidiEvent::Type::NoteOn;
                             });
            std::stable_sort(d.vstMidiScratch.begin(), d.vstMidiScratch.end(),
                             [](const VstMidiNoteEvent& a, const VstMidiNoteEvent& b) {
                                 if (a.sampleOffset != b.sampleOffset)
                                     return a.sampleOffset < b.sampleOffset;
                                 return (a.status & 0xF0u) == 0x80u && (b.status & 0xF0u) == 0x90u;
                             });
        };

        auto pushMidiEvent = [&](uint32_t sampleOff, bool noteOn, int pitch, int vel7) {
            pitch = std::clamp(pitch, 0, 127);
            vel7 = std::clamp(vel7, 0, 127);
            sampleOff = std::min<uint32_t>(sampleOff, static_cast<uint32_t>(nFrames - 1));

            core::ScheduledMidiEvent sev;
            sev.type = (noteOn && vel7 > 0) ? core::ScheduledMidiEvent::Type::NoteOn
                                            : core::ScheduledMidiEvent::Type::NoteOff;
            sev.data1 = static_cast<uint8_t>(pitch);
            sev.data2 = static_cast<uint8_t>(noteOn ? vel7 : 0);
            d.sampleMidiScratch.push_back(core::SampleMidiEvent{sampleOff, sev});

            VstMidiNoteEvent vev;
            const int clipViewModeForVst =
                tr.midiClip ? tr.midiClip->view_mode : 0;
            const int vstChannel =
                (tr.instrument.midi_channel >= 1 && tr.instrument.midi_channel <= 16)
                    ? (tr.instrument.midi_channel - 1)
                    : (clipViewModeForVst == 1 ? 9 : 0);
            vev.sampleOffset = sampleOff;
            vev.status = static_cast<uint8_t>(
                ((noteOn && vel7 > 0) ? 0x90u : 0x80u) | static_cast<uint8_t>(vstChannel & 0x0F));
            vev.data1 = static_cast<uint8_t>(pitch);
            vev.data2 = static_cast<uint8_t>(noteOn ? vel7 : 0);
            d.vstMidiScratch.push_back(vev);
        };

        const int clipViewMode = tr.midiClip ? tr.midiClip->view_mode : 0;
        const double loopLen =
            tr.midiClip ? std::max(0.25, static_cast<double>(tr.midiClip->length_beats)) : 4.0;
        const std::string pitchMapKind =
            (hasExternalMidiOut &&
             (tr.instrument.kind == "none" || tr.instrument.kind == "node"))
                ? std::string("midi_out")
                : tr.instrument.kind;

        // Check explicit Beat Ruler scrub / seek requests for this layer
        bool hasSeek = false;
        double seekBeatTarget = 0.0;
        for (size_t s = 0; s < seekCount; ++s) {
            if (seekEvents[s].layerIndex == tr.layerIndex) {
                hasSeek = true;
                seekBeatTarget = seekEvents[s].beat;
            }
        }

        // 1. Seamless Multi-Clip Handover + Pause/Stop + TAP Resync + Beat Ruler Scrub Flush:
        const bool clipChanged =
            (tr.activeClipId != voice.currentClipId || tr.clipGeneration != voice.currentGeneration);
        const bool pausedOrEjected =
            (voice.wasPlaying && !trackPlaying) ||
            (tr.activeClipId == 0 && voice.currentClipId != 0);
        const bool midiDetached =
            voice.hadMidiClip &&
            (!tr.midiClip || tr.midiClipRevision != voice.currentMidiRevision);
        if (clipChanged || pausedOrEjected || hardResync || hasSeek || midiDetached) {
            for (int p = 0; p < 128; ++p) {
                if (voice.clipHeldNotes[static_cast<size_t>(p)]) {
                    pushMidiEvent(0, false, p, 0);
                    voice.clipHeldNotes[static_cast<size_t>(p)] = 0;
                }
            }
            if (clipChanged) {
                voice.currentClipId = tr.activeClipId;
                voice.currentGeneration = tr.clipGeneration;
                if (trackPlaying && tr.activeClipId != 0) {
                    // Phase-lock every clip onto the sample-accurate master beat grid so
                    // clips, metronome and node-graph AV share one phase (no private reset
                    // of the layer master clock on the first clip).
                    voice.clipBeatPos = std::fmod(std::max(0.0, d.engineMasterBeat), loopLen);
                } else {
                    voice.clipBeatPos = 0.0;
                }
            }
            if (hardResync && trackPlaying && tr.activeClipId != 0) {
                voice.clipBeatPos = std::fmod(std::max(0.0, d.engineMasterBeat), loopLen);
            }
            if (hasSeek) {
                voice.clipBeatPos = std::fmod(std::max(0.0, seekBeatTarget), loopLen);
                if (tr.publishPlayhead && tr.layerIndex < Impl::kMaxPlayheadLayers) {
                    d.uiLayerBeat[tr.layerIndex].store(voice.clipBeatPos, std::memory_order_relaxed);
                }
            }
        }
        voice.wasPlaying = trackPlaying && (tr.activeClipId != 0);
        voice.hadMidiClip = tr.midiClip != nullptr;
        voice.currentMidiRevision = tr.midiClip ? tr.midiClipRevision : 0;

        // 2. Schedule sample-accurate notes from the active Clip's `MidiClipData`
        const double blockStartBeat = voice.clipBeatPos;
        if (trackPlaying && tr.activeClipId != 0 && tr.midiClip && !tr.midiClip->notes.empty()) {
            const double b0 = blockStartBeat;
            const double b1 = blockStartBeat + blockBeats;

            const long long firstPass = static_cast<long long>(std::floor(b0 / loopLen)) - 1;
            const long long lastPass = static_cast<long long>(std::floor(b1 / loopLen)) + 1;

            for (long long pass = firstPass; pass <= lastPass; ++pass) {
                const double base = static_cast<double>(pass) * loopLen;
                for (size_t ni = 0; ni < tr.midiClip->notes.size(); ++ni) {
                    const core::MidiClipNote& n = tr.midiClip->notes[ni];
                    if (n.start < 0.0 || n.start >= loopLen) continue;
                    if (!core::midiClipNotePassesChance(n.chance, pass, ni, n.pitch)) continue;

                    const double onBeat = base + n.start;
                    const double offBeat = onBeat + std::max(0.01, n.length);
                    const int mappedPitch = core::mapMidiClipPitchForInstrument(
                        n.pitch, clipViewMode, pitchMapKind);

                    if (onBeat >= b0 && onBeat < b1) {
                        const uint32_t off = static_cast<uint32_t>(
                            std::clamp<int>(static_cast<int>(std::lround((onBeat - b0) / beatsPerFrame)),
                                            0, nFrames - 1));
                        const int v7 = std::clamp(static_cast<int>(std::lround(n.velocity * 127.0f)), 1, 127);
                        pushMidiEvent(off, true, mappedPitch, v7);
                    }
                    if (offBeat >= b0 && offBeat < b1) {
                        const uint32_t off = static_cast<uint32_t>(
                            std::clamp<int>(static_cast<int>(std::lround((offBeat - b0) / beatsPerFrame)),
                                            0, nFrames - 1));
                        pushMidiEvent(off, false, mappedPitch, 0);
                    }
                }
            }
            voice.clipBeatPos = b1;
            if (tr.publishPlayhead && tr.layerIndex < Impl::kMaxPlayheadLayers) {
                d.uiLayerBeat[tr.layerIndex].store(std::fmod(b1, loopLen), std::memory_order_relaxed);
            }
        } else if (trackPlaying) {
            voice.clipBeatPos += blockBeats;
            if (tr.publishPlayhead && tr.layerIndex < Impl::kMaxPlayheadLayers) {
                d.uiLayerBeat[tr.layerIndex].store(std::fmod(voice.clipBeatPos, loopLen),
                                                   std::memory_order_relaxed);
            }
        }

        // Update `clipHeldNotes` in exact chronological + NoteOff-before-NoteOn order so
        // same-tick retriggers and loop wrap-arounds never leave stale 0s in `clipHeldNotes`!
        if (!d.sampleMidiScratch.empty()) {
            sortScratchEvents();
            for (const core::SampleMidiEvent& ev : d.sampleMidiScratch) {
                const size_t p = static_cast<size_t>(ev.event.data1 & 0x7Fu);
                voice.clipHeldNotes[p] =
                    (ev.event.type == core::ScheduledMidiEvent::Type::NoteOn) ? 1 : 0;
            }
        }

        const size_t clipEventCount = d.sampleMidiScratch.size();

        // 3. Drain UI Audition & Computer MIDI Keyboard Events targeting this layer
        for (size_t a = 0; a < audCount; ++a) {
            const AuditionEvent& ae = audEvents[a];
            if (ae.layerIndex != tr.layerIndex) continue;
            const int mappedPitch = core::mapMidiClipPitchForInstrument(
                ae.pitch, clipViewMode, pitchMapKind);
            pushMidiEvent(0, ae.noteOn, mappedPitch, ae.velocity);
            if (ae.recordable) {
                pushRecordedEvent(tr.layerIndex, ae.pitch, ae.velocity, ae.noteOn, blockStartBeat);
            }
        }

        // 4. Route Live WinMM Hardware MIDI Input when this layer is selected/armed
        if (tr.receiveHardwareMidi && hwCount > 0) {
            for (size_t h = 0; h < hwCount; ++h) {
                const HardwareMidiMessage& hm = hwMsgs[h];
                const int msgChan = (hm.status & 0x0Fu) + 1;
                if (tr.instrument.midi_channel > 0 && tr.instrument.midi_channel != msgChan)
                    continue;
                const uint8_t high = hm.status & 0xF0u;
                if (high == 0x90u) {
                    const bool isOn = (hm.data2 > 0);
                    const int mappedPitch = core::mapMidiClipPitchForInstrument(
                        hm.data1, clipViewMode, pitchMapKind);
                    pushMidiEvent(0, isOn, mappedPitch, hm.data2);
                    pushRecordedEvent(tr.layerIndex, hm.data1, hm.data2, isOn, blockStartBeat);
                } else if (high == 0x80u) {
                    const int mappedPitch = core::mapMidiClipPitchForInstrument(
                        hm.data1, clipViewMode, pitchMapKind);
                    pushMidiEvent(0, false, mappedPitch, 0);
                    pushRecordedEvent(tr.layerIndex, hm.data1, 0, false, blockStartBeat);
                }
            }
        }

        if (!d.sampleMidiScratch.empty()) {
            if (d.sampleMidiScratch.size() != clipEventCount) {
                sortScratchEvents();
            }
            voice.silentBlocks = 0;
        }

        // Parallel External WinMM Hardware / Loopback MIDI Output (works alongside any
        // sound instrument: VST, built-in synth, or Node Instrument).
        if (hasExternalMidiOut) {
            const int explicitChannel = tr.instrument.midi_out_channel;
            const int outCh = (explicitChannel >= 1 && explicitChannel <= 16)
                                  ? (explicitChannel - 1)
                                  : ((clipViewMode == 1) ? 9 : 0); // Ch 10 default for Drum Grid!
            const float offsetMs = std::clamp(tr.instrument.midi_out_offset_ms, -200.0f, 200.0f);
            const double offsetSec = static_cast<double>(offsetMs) / 1000.0;
            std::string devName = tr.instrument.midi_out_device;
            if (devName.empty() || devName == "default") {
                const auto devs = MidiOutput::instance().devices();
                if (!devs.empty()) devName = devs.front();
            }
            auto sendAllNotesOff = [&]() {
                if (devName.empty()) return;
                const uint8_t cc[3] = {static_cast<uint8_t>(0xB0u | (outCh & 0x0Fu)), 123, 0};
                MidiOutput::instance().send(devName, cc, 3, 0.0);
            };

            if (offsetSec < -0.0005) {
                // Negative offset must send notes *before* the audio block that contains them
                // is rendered. Render a look-ahead window of clip notes so delivery can be
                // scheduled at (noteBeat - blockStartBeat) + offsetSec without ever clamping
                // most events to zero.
                const bool clipReset = clipChanged || pausedOrEjected || hardResync || hasSeek;
                const bool cursorReset =
                    clipReset || !voice.externalMidiLookaheadValid ||
                    voice.externalMidiClipId != tr.activeClipId ||
                    voice.externalMidiClipGeneration != tr.clipGeneration ||
                    voice.externalMidiClipRevision != tr.midiClipRevision ||
                    std::fabs(voice.externalMidiLoopBeats - loopLen) > 1e-4 ||
                    std::fabs(voice.externalMidiOffsetMs - static_cast<double>(offsetMs)) > 0.01 ||
                    std::fabs(voice.externalMidiBpm - bpm) > 1e-4 ||
                    voice.externalMidiOutChannel != outCh;
                if (cursorReset && voice.externalMidiLookaheadValid) sendAllNotesOff();

                const bool canPlay = trackPlaying && tr.activeClipId != 0 && tr.midiClip &&
                                     !tr.midiClip->notes.empty();
                if (!canPlay) {
                    if (voice.externalMidiLookaheadValid) sendAllNotesOff();
                    voice.externalMidiLookaheadValid = false;
                } else if (!devName.empty()) {
                    if (cursorReset) voice.externalMidiSentBeat = blockStartBeat;
                    const double beatsPerSecond = beatsPerFrame * srDouble;
                    const double advanceBeats =
                        beatsPerSecond > 1e-6 ? (-offsetSec) * beatsPerSecond : 0.0;
                    const double windowStart = voice.externalMidiSentBeat;
                    const double windowEnd = blockStartBeat + blockBeats + advanceBeats;
                    if (windowEnd > windowStart && beatsPerSecond > 1e-6) {
                        d.externalMidiScratch.clear();
                        const long long firstPass =
                            static_cast<long long>(std::floor(windowStart / loopLen)) - 1;
                        const long long lastPass =
                            static_cast<long long>(std::floor(windowEnd / loopLen)) + 1;
                        auto pushExternal = [&](double beat, int pitch, int velocity, bool on) {
                            ScheduledExternalMidi ev;
                            ev.beat = beat;
                            ev.bytes[0] = static_cast<uint8_t>((on ? 0x90u : 0x80u) |
                                                               (outCh & 0x0Fu));
                            ev.bytes[1] = static_cast<uint8_t>(std::clamp(pitch, 0, 127));
                            ev.bytes[2] = static_cast<uint8_t>(
                                on ? std::clamp(velocity, 1, 127) : 0);
                            ev.length = 3;
                            ev.order = on ? 1 : 0;
                            d.externalMidiScratch.push_back(ev);
                        };
                        for (long long pass = firstPass; pass <= lastPass; ++pass) {
                            const double base = static_cast<double>(pass) * loopLen;
                            for (size_t ni = 0; ni < tr.midiClip->notes.size(); ++ni) {
                                const core::MidiClipNote& n = tr.midiClip->notes[ni];
                                if (n.start < 0.0 || n.start >= loopLen) continue;
                                if (!core::midiClipNotePassesChance(n.chance, pass, ni, n.pitch))
                                    continue;
                                const double onBeat = base + n.start;
                                const double offBeat = onBeat + std::max(0.01, n.length);
                                const int mappedPitch = core::mapMidiClipPitchForInstrument(
                                    n.pitch, clipViewMode, pitchMapKind);
                                const int v7 = std::clamp(
                                    static_cast<int>(std::lround(n.velocity * 127.0f)), 1, 127);
                                if (onBeat >= windowStart && onBeat < windowEnd)
                                    pushExternal(onBeat, mappedPitch, v7, true);
                                if (offBeat >= windowStart && offBeat < windowEnd)
                                    pushExternal(offBeat, mappedPitch, 0, false);
                            }
                        }
                        std::stable_sort(
                            d.externalMidiScratch.begin(), d.externalMidiScratch.end(),
                            [](const ScheduledExternalMidi& a, const ScheduledExternalMidi& b) {
                                if (std::fabs(a.beat - b.beat) > 1e-9) return a.beat < b.beat;
                                if (a.order != b.order) return a.order < b.order;
                                return a.bytes[1] < b.bytes[1];
                            });
                        for (const ScheduledExternalMidi& ev : d.externalMidiScratch) {
                            const double delaySec =
                                std::max(0.0, (ev.beat - blockStartBeat) / beatsPerSecond +
                                                  offsetSec);
                            MidiOutput::instance().send(devName, ev.bytes, ev.length, delaySec);
                        }
                        voice.externalMidiSentBeat = windowEnd;
                    }
                    voice.externalMidiLookaheadValid = true;
                    voice.externalMidiClipId = tr.activeClipId;
                    voice.externalMidiClipGeneration = tr.clipGeneration;
                    voice.externalMidiClipRevision = tr.midiClipRevision;
                    voice.externalMidiLoopBeats = loopLen;
                    voice.externalMidiOffsetMs = static_cast<double>(offsetMs);
                    voice.externalMidiBpm = bpm;
                    voice.externalMidiOutChannel = outCh;
                }
            } else {
                if (voice.externalMidiLookaheadValid) {
                    sendAllNotesOff();
                    voice.externalMidiLookaheadValid = false;
                }
                if (!devName.empty()) {
                    for (const VstMidiNoteEvent& me : d.vstMidiScratch) {
                        const uint8_t bytes[3] = {
                            static_cast<uint8_t>((me.status & 0xF0u) | (outCh & 0x0Fu)),
                            static_cast<uint8_t>(me.data1 & 0x7Fu),
                            static_cast<uint8_t>(me.data2 & 0x7Fu)};
                        const double delaySec = std::max(
                            0.0, static_cast<double>(me.sampleOffset) / srDouble + offsetSec);
                        MidiOutput::instance().send(devName, bytes, 3, delaySec);
                    }
                }
            }
        }

        if (!hasInst && mediaStem == nullptr) {
            // Node Instrument / External-MIDI-only layer: no local synth block to accumulate
            // here (Node Graph audio is mixed by its own Node source; MIDI Out already sent).
            continue;
        }

        // Auto-sleep CPU check for built-in instruments when completely idle (and no media stem)
        if (mediaStem == nullptr && tr.instrument.kind != "vst" &&
            d.sampleMidiScratch.empty() && voice.silentBlocks > 32 &&
            !clipMacroAutomationActive) {
            if (voice.fft) voice.fft->decay(0.75f);
            continue;
        }

        const float instTrim = std::max(0.0f, tr.instrument.gain);

        // 5. Synthesize Instrument Block (+ mix in any Video/Audio file stem routed to this Layer's Audio FX!)
        if (!hasInst) {
            if (mediaStem) {
                std::memcpy(d.trackL.data(), mediaStem->left, static_cast<size_t>(nFrames) * sizeof(float));
                std::memcpy(d.trackR.data(), mediaStem->right, static_cast<size_t>(nFrames) * sizeof(float));
            } else {
                std::fill_n(d.trackL.data(), nFrames, 0.0f);
                std::fill_n(d.trackR.data(), nFrames, 0.0f);
            }
        } else if (tr.instrument.kind == "vst" && tr.vstInstrument) {
            tr.vstInstrument->processAudio(nullptr, nullptr, d.trackL.data(), d.trackR.data(),
                                           nFrames, d.vstMidiScratch.data(),
                                           d.vstMidiScratch.size(), bpm, blockStartBeat,
                                           trackPlaying);
            for (int i = 0; i < nFrames; ++i) {
                const size_t idx = static_cast<size_t>(i);
                d.trackL[idx] = d.trackL[idx] * instTrim + (mediaStem ? mediaStem->left[idx] : 0.0f);
                d.trackR[idx] = d.trackR[idx] * instTrim + (mediaStem ? mediaStem->right[idx] : 0.0f);
            }
        } else {
            // Per-clip Synth Macro envelopes: re-evaluate at ~1.5 ms sub-blocks so cutoff/
            // resonance/etc. sweep smoothly and each clip can sound different on the same
            // shared layer instrument. When automation stops, restore the base layer config.
            const bool autoActive = clipMacroAutomationActive;
            const uint64_t autoToken = autoActive ? tr.midiClipRevision : 0;
            if (!autoActive && voice.lastAutomationToken != 0) {
                configureBuiltInBaseConfig(voice, tr,
                                           snap->preparedInstruments[trackIndex]);
            }
            voice.lastAutomationToken = autoToken;
            const PreparedInstrumentConfigs& baseMacroCfg =
                snap->preparedInstruments[trackIndex];
            EvaluatedMacroValues macroValues{};
            auto applyMacroAtSample = [&](int sampleIndex) {
                if (!autoActive) return;
                const double beat = std::fmod(
                    std::max(0.0, blockStartBeat +
                                      static_cast<double>(sampleIndex) * beatsPerFrame),
                    loopLen);
                evaluateMacroAutomation(tr, beat, macroValues);
                applyMacroAutomationConfig(voice, tr, baseMacroCfg, macroValues);
            };
            constexpr int kMacroAutomationSubBlock = 32;
            applyMacroAtSample(0);
            size_t evCursor = 0;
            for (int i = 0; i < nFrames; ++i) {
                if (autoActive && i > 0 && (i % kMacroAutomationSubBlock) == 0)
                    applyMacroAtSample(i);
                while (evCursor < d.sampleMidiScratch.size() &&
                       d.sampleMidiScratch[evCursor].sample_offset <= static_cast<uint32_t>(i)) {
                    Impl::dispatchBuiltInMidi(voice, tr.instrument.kind,
                                              d.sampleMidiScratch[evCursor].event);
                    ++evCursor;
                }
                float sL = 0.0f, sR = 0.0f;
                if (tr.instrument.kind == "drum_player" && voice.drumPlayer) {
                    voice.drumPlayer->renderStereoSample(srFloat, sL, sR);
                } else if (tr.instrument.kind == "drum_synth" && voice.drumSynth) {
                    sL = sR = voice.drumSynth->renderSample(srFloat);
                } else if (tr.instrument.kind == "model_d" && voice.modelD) {
                    sL = sR = voice.modelD->renderSample(srFloat);
                } else if (tr.instrument.kind == "wavetable" && voice.wavetable) {
                    sL = sR = voice.wavetable->renderSample(srFloat);
                } else if (tr.instrument.kind == "poly_synth" && voice.polySynth) {
                    sL = sR = voice.polySynth->renderSample(srFloat);
                } else if (tr.instrument.kind == "karplus_strong" && voice.karplus) {
                    sL = sR = voice.karplus->renderSample(srFloat);
                } else if (tr.instrument.kind == "metallic" && voice.metallic) {
                    sL = sR = voice.metallic->renderSample(srFloat);
                }
                const size_t idx = static_cast<size_t>(i);
                d.trackL[idx] = sL * instTrim + (mediaStem ? mediaStem->left[idx] : 0.0f);
                d.trackR[idx] = sR * instTrim + (mediaStem ? mediaStem->right[idx] : 0.0f);
            }
        }
        if (mediaStem) voice.silentBlocks = 0;

        // 6. Optional Layer Audio FX Chain (Built-in DSP or VST FX)
        if (voice.fxChain.size() != tr.audioFx.size()) voice.fxChain.resize(tr.audioFx.size());
        for (size_t f = 0; f < tr.audioFx.size(); ++f) {
            const core::LayerAudioFxSpec& fxSpec = tr.audioFx[f];
            if (!fxSpec.active()) continue;
            if (fxSpec.kind == "vst" || !fxSpec.plugin_path.empty()) {
                if (f < tr.vstAudioFx.size() && tr.vstAudioFx[f] && tr.vstAudioFx[f]->valid()) {
                    tr.vstAudioFx[f]->processAudio(d.trackL.data(), d.trackR.data(),
                                                   d.fxOutL.data(), d.fxOutR.data(), nFrames,
                                                   nullptr, 0, bpm, blockStartBeat, trackPlaying);
                    const float m = std::clamp(fxSpec.mix, 0.0f, 1.0f);
                    for (int i = 0; i < nFrames; ++i) {
                        const size_t idx = static_cast<size_t>(i);
                        d.trackL[idx] = d.trackL[idx] * (1.0f - m) + d.fxOutL[idx] * m;
                        d.trackR[idx] = d.trackR[idx] * (1.0f - m) + d.fxOutR[idx] * m;
                    }
                }
            } else {
                LayerFxRuntime& fxRt = voice.fxChain[f];
                const uint64_t fxHash = f < tr.fxParamsHashes.size() ? tr.fxParamsHashes[f] : 0;
                Impl::ensureBuiltInFx(fxRt, fxSpec, fxHash,
                                       snap->preparedFx[trackIndex][f]);
                for (int i = 0; i < nFrames; ++i) {
                    const size_t idx = static_cast<size_t>(i);
                    const float curBeat = static_cast<float>(blockStartBeat + i * beatsPerFrame);
                    float oL = d.trackL[idx], oR = d.trackR[idx];
                    if (fxSpec.kind == "reverb" && fxRt.reverb)
                        fxRt.reverb->processStereoSample(d.trackL[idx], d.trackR[idx], oL, oR);
                    else if (fxSpec.kind == "multitap_delay" && fxRt.delay)
                        fxRt.delay->processStereoSample(srFloat, bpm, d.trackL[idx], d.trackR[idx], oL, oR);
                    else if (fxSpec.kind == "pumper" && fxRt.pumper)
                        fxRt.pumper->processStereoSample(curBeat, d.trackL[idx], d.trackR[idx], oL, oR);
                    else if (fxSpec.kind == "stutter" && fxRt.stutter)
                        fxRt.stutter->processStereoSample(srFloat, bpm, curBeat, d.trackL[idx], d.trackR[idx], oL, oR);
                    else if (fxSpec.kind == "granulator" && fxRt.granulator)
                        fxRt.granulator->processStereoSample(srFloat, d.trackL[idx], d.trackR[idx], oL, oR);
                    else if (fxSpec.kind == "transient_shaper" && fxRt.transient)
                        fxRt.transient->processStereoSample(srFloat, d.trackL[idx], d.trackR[idx], oL, oR);
                    const float m = std::clamp(fxSpec.mix, 0.0f, 1.0f);
                    d.trackL[idx] = d.trackL[idx] * (1.0f - m) + oL * m;
                    d.trackR[idx] = d.trackR[idx] * (1.0f - m) + oR * m;
                }
            }
        }

        // 7. Apply Layer Gain, Pan, Master, and Accumulate + FFT (`instTrim` was applied pre-FX)
        const float totalGain = std::max(0.0f, tr.volume * masterGain);
        const float pan = std::clamp(tr.pan, -1.0f, 1.0f);
        const float targetGL = totalGain * (pan > 0.0f ? 1.0f - pan : 1.0f);
        const float targetGR = totalGain * (pan < 0.0f ? 1.0f + pan : 1.0f);
        if (!voice.rampInit) {
            voice.rampGainL = targetGL;
            voice.rampGainR = targetGR;
            voice.rampInit = true;
        }
        const float stepL = (targetGL - voice.rampGainL) / static_cast<float>(nFrames);
        const float stepR = (targetGR - voice.rampGainR) / static_cast<float>(nFrames);
        float curL = voice.rampGainL;
        float curR = voice.rampGainR;

        float trackPeak = 0.0f;
        for (int i = 0; i < nFrames; ++i) {
            const size_t idx = static_cast<size_t>(i);
            const float sL = d.trackL[idx];
            const float sR = d.trackR[idx];
            const float gL = curL;
            const float gR = curR;
            curL += stepL;
            curR += stepR;
            trackPeak = std::max(trackPeak, std::max(std::fabs(sL), std::fabs(sR)));
            if (tr.directOutputPair >= 0 &&
                static_cast<size_t>(tr.directOutputPair) < directStemCount && directStems &&
                directStems[tr.directOutputPair].left && directStems[tr.directOutputPair].right) {
                directStems[tr.directOutputPair].left[idx] += sL * gL;
                directStems[tr.directOutputPair].right[idx] += sR * gR;
                directStems[tr.directOutputPair].active = true;
            } else {
                ioMixL[idx] += sL * gL;
                ioMixR[idx] += sR * gR;
            }
        }
        voice.rampGainL = targetGL;
        voice.rampGainR = targetGR;

        if (trackPeak < 1e-5f) {
            ++voice.silentBlocks;
        } else {
            voice.silentBlocks = 0;
            ++activeTracks;
        }

        if (tr.activeClipId != 0 && trackPeak > 1e-6f) {
            if (!voice.fft) voice.fft = std::make_unique<media::FftAnalyzer>(d.sampleRate);
            voice.fft->pushStereoPlanar(d.trackL.data(), d.trackR.data(), nFrames, totalGain);
            outClipFft.emplace_back(tr.activeClipId, voice.fft->bands());
        } else if (voice.fft) {
            // Keep the analyzer's release envelope moving toward zero while the track is
            // silent so the next note does not inherit a stale peak.
            voice.fft->decay(0.75f);
        }
    }

    // 8. Composition Master Audio FX Chain (processes the summed master mix).
    if (!snap->masterFx.audioFx.empty()) {
        const double masterStartBeat = d.engineMasterBeat;
        if (d.masterFxChain.size() != snap->masterFx.audioFx.size()) {
            d.masterFxChain.resize(snap->masterFx.audioFx.size());
        }
        for (size_t f = 0; f < snap->masterFx.audioFx.size(); ++f) {
            const core::LayerAudioFxSpec& fxSpec = snap->masterFx.audioFx[f];
            if (!fxSpec.active()) continue;
            if (fxSpec.kind == "vst" || !fxSpec.plugin_path.empty()) {
                if (f < snap->masterFx.vstAudioFx.size() && snap->masterFx.vstAudioFx[f] &&
                    snap->masterFx.vstAudioFx[f]->valid()) {
                    snap->masterFx.vstAudioFx[f]->processAudio(
                        ioMixL, ioMixR, d.fxOutL.data(), d.fxOutR.data(), nFrames, nullptr, 0,
                        bpm, masterStartBeat, true);
                    const float m = std::clamp(fxSpec.mix, 0.0f, 1.0f);
                    for (int i = 0; i < nFrames; ++i) {
                        const size_t idx = static_cast<size_t>(i);
                        ioMixL[idx] = ioMixL[idx] * (1.0f - m) + d.fxOutL[idx] * m;
                        ioMixR[idx] = ioMixR[idx] * (1.0f - m) + d.fxOutR[idx] * m;
                    }
                }
            } else {
                LayerFxRuntime& fxRt = d.masterFxChain[f];
                const uint64_t fxHash =
                    f < snap->masterFx.fxParamsHashes.size() ? snap->masterFx.fxParamsHashes[f] : 0;
                Impl::ensureBuiltInFx(fxRt, fxSpec, fxHash, snap->preparedMasterFx[f]);
                for (int i = 0; i < nFrames; ++i) {
                    const size_t idx = static_cast<size_t>(i);
                    const float curBeat = static_cast<float>(masterStartBeat + i * beatsPerFrame);
                    float oL = ioMixL[idx], oR = ioMixR[idx];
                    if (fxSpec.kind == "reverb" && fxRt.reverb)
                        fxRt.reverb->processStereoSample(ioMixL[idx], ioMixR[idx], oL, oR);
                    else if (fxSpec.kind == "multitap_delay" && fxRt.delay)
                        fxRt.delay->processStereoSample(srFloat, bpm, ioMixL[idx], ioMixR[idx], oL, oR);
                    else if (fxSpec.kind == "pumper" && fxRt.pumper)
                        fxRt.pumper->processStereoSample(curBeat, ioMixL[idx], ioMixR[idx], oL, oR);
                    else if (fxSpec.kind == "stutter" && fxRt.stutter)
                        fxRt.stutter->processStereoSample(srFloat, bpm, curBeat, ioMixL[idx],
                                                          ioMixR[idx], oL, oR);
                    else if (fxSpec.kind == "granulator" && fxRt.granulator)
                        fxRt.granulator->processStereoSample(srFloat, ioMixL[idx], ioMixR[idx], oL, oR);
                    else if (fxSpec.kind == "transient_shaper" && fxRt.transient)
                        fxRt.transient->processStereoSample(srFloat, ioMixL[idx], ioMixR[idx], oL, oR);
                    const float m = std::clamp(fxSpec.mix, 0.0f, 1.0f);
                    ioMixL[idx] = ioMixL[idx] * (1.0f - m) + oL * m;
                    ioMixR[idx] = ioMixR[idx] * (1.0f - m) + oR * m;
                }
            }
        }
    }

    if (masterBeat < 0.0) d.engineMasterBeat += blockBeats;
    return activeTracks;
}

} // namespace rona::render
