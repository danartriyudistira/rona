#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "nodes/core/node_graph.h"
#include "nodes/modules/audio/instrument/bassline_generator/bassline_generator.h"
#include "nodes/modules/audio/instrument/drum_player/drum_player.h"
#include "nodes/modules/audio/sequencer/drum_sequencer.h"
#include "nodes/modules/audio/shared/infinite_modules.h"
#include "nodes/modules/audio/shared/instrument_dsp.h"
#include "nodes/modules/audio/shared/syntetika_modules.h"
#include "nodes/modules/midi/midi_clip_data.h"
#include "nodes/modules/midi/midi_fx.h"
#include "nodes/modules/midi/midi_sequencer.h"
#include "nodes/runtime/live_audio_telemetry.h"

namespace rona::render {

struct AudioNodeState {
    AudioNodeState() = default;
    AudioNodeState(AudioNodeState&&) noexcept = default;
    AudioNodeState& operator=(AudioNodeState&&) noexcept = default;

    std::string boundType;
    double phase = 0.0;
    float filter = 0.0f;
    float filterRight = 0.0f;
    float envelope = 0.0f;
    double envelopeTime = 0.0;
    int lastTrigger = -1;
    uint32_t rng = 0x12345678u;
    int midiPitch = -1;
    double midiPhase = 0.0;
    float midiEnv = 0.0f;
    float midiVelocity = 0.8f;
    bool clockStarted = false;
    float visualPulse = 0.0f;

    std::unique_ptr<core::MidiSequencerEngine> sequencer;
    std::unique_ptr<core::DrumSequencerEngine> drumSequencer;
    std::unique_ptr<core::EuclideanSequencerEngine> euclideanSequencer;
    std::unique_ptr<core::M185SequencerEngine> m185Sequencer;
    std::unique_ptr<core::BasslineGeneratorEngine> bassline;
    std::unique_ptr<core::PolySynthEngine> polySynth;
    std::unique_ptr<core::DrumSynthEngine> drumSynth;
    std::unique_ptr<core::DrumPlayerEngine> drumPlayer;
    std::unique_ptr<core::KarplusStrongEngine> karplusStrong;
    std::unique_ptr<core::ModelDSynthEngine> modelDSynth;
    std::unique_ptr<core::LiveGranulatorEngine> granulator;
    std::unique_ptr<core::StutterEngine> stutter;
    std::unique_ptr<core::FreeverbEngine> freeverb;
    std::unique_ptr<core::MultitapDelayEngine> multitapDelay;
    std::unique_ptr<core::PumperEngine> pumper;
    std::unique_ptr<core::MetallicResonatorEngine> metallic;
    std::unique_ptr<core::WavetableSynthEngine> wavetable;
    std::unique_ptr<core::TransientShaperEngine> transientShaper;
    std::unique_ptr<core::AudioAnalyzeEngine> audioAnalyze;
    std::unique_ptr<core::BouncingBallsEngine> bouncingBalls;
    std::unique_ptr<core::ChorderEngine> chorder;
    std::unique_ptr<core::ArpeggiatorEngine> arpeggiator;
    std::unique_ptr<core::NoteEchoEngine> noteEcho;

    std::array<core::SampleMidiEvent, 128> midiBlockEvents{};
    size_t midiBlockEventCount = 0;
    size_t midiEventCursor = 0;
    float seqModOut = 0.0f;
    uint64_t hwMidiCursor = 0;
    bool hwMidiCursorInit = false;

    template <typename T>
    static T& ensure(std::unique_ptr<T>& ptr) {
        if (!ptr) ptr = std::make_unique<T>();
        return *ptr;
    }
};

struct MidiPreviewNote {
    int pitch = 60;
    double start = 0.0;
    double length = 0.25;
    float velocity = 0.8f;
};

enum class WaveKind : uint8_t { Sine = 0, Saw = 1, Square = 2 };

enum class AudioOpKind : uint8_t {
    MidiClip,
    Sequencer,
    DrumSequencer,
    EuclideanSequencer,
    M185Sequencer,
    Bassline,
    Synth,
    DrumSynth,
    DrumPlayer,
    KarplusStrong,
    ModelD,
    Granulator,
    Stutter,
    Reverb,
    MultitapDelay,
    Pumper,
    Metallic,
    Wavetable,
    TransientShaper,
    AudioAnalyze,
    Lfo,
    Envelope,
    Oscillator,
    AudioNoise,
    Filter,
    Gain,
    AudioOutput
};

struct PreparedAudioOp {
    size_t index = 0;
    AudioOpKind kind = AudioOpKind::Lfo;
    WaveKind wave = WaveKind::Sine;
    float p0 = 0.0f;
    float p1 = 0.0f;
    float p2 = 0.0f;
    float p3 = 0.0f;
    int inPort = -1;
    int modPortA = -1;
    int modPortB = -1;
    int modPortC = -1;
};

enum class MidiStageKind : uint8_t {
    MidiIn,
    Sequencer,
    DrumSequencer,
    EuclideanSequencer,
    M185Sequencer,
    Bassline,
    BouncingBalls,
    Chorder,
    Arpeggiator,
    NoteEcho
};

struct PreparedMidiStage {
    size_t index = 0;
    MidiStageKind kind = MidiStageKind::Sequencer;
    int inPort = -1;
    float swing = 0.0f;
    uint8_t midiInSource = 0; ///< 0=clip_and_hw, 1=clip, 2=hardware
    int midiInChannel = 0;    ///< 0=Omni, 1..16
    int midiInTranspose = 0;
    float midiInVelGain = 1.0f;
};

struct PreparedMidiRoute {
    size_t destination = 0;
    size_t source = 0;
    std::string device;
    int channel = 0;
    double offsetSec = 0.0;
    double clipLoopBeats = 4.0;
    bool sourceIsMidiClip = false;
};

struct PreparedClockRoute {
    size_t nodeIndex = 0;
    std::string device;
};

struct ScheduledOutMidi {
    double beat = 0.0;
    size_t routeIdx = 0;
    uint8_t bytes[3] = {0, 0, 0};
    uint8_t length = 0;
};

/// Pre-compiled audio/MIDI execution plan and reusable scratch buffers built ONCE per
/// `graphVersion` change so `renderAudioBlock()` performs zero JSON lookups, zero engine
/// re-configurations, and zero heap allocations on the 48 kHz real-time thread.

struct PreparedAudioPlan {
    uint64_t version = 0;
    bool hasAudioOutput = false;
    bool midiDawEnabled = true; ///< plan rebuilt when the MIDI DAW foundation toggle changes
    std::vector<std::vector<MidiPreviewNote>> midiNotes;
    std::vector<PreparedMidiRoute> routes;
    std::vector<PreparedClockRoute> clockRoutes;
    std::vector<PreparedMidiStage> midiStages;
    std::vector<PreparedAudioOp> ops;

    // Reusable per-block scratch buffers (capacity preserved across blocks).
    std::vector<float> values;
    std::vector<float> valuesRight;
    std::vector<float> blockPeaks;
    std::vector<ScheduledOutMidi> midiOutEvents;
    std::vector<core::ScheduledMidiEvent> seqScratchIn;
    std::vector<core::ScheduledMidiEvent> seqScratchOut;
};

/// Builds the prepared MIDI/audio plan and configures node engines on the caller's thread
/// (publisher/UI thread). Called before a graph snapshot is handed to the audio thread.
void prepareAudioPlan(const core::CompiledGraph& compiled, uint64_t graphVersion,
                      std::vector<AudioNodeState>& states, PreparedAudioPlan& plan);

/// Renders one 48 kHz audio block for the whole graph: first evaluates MIDI/sequencer stages,
/// then the per-sample audio operator chain, then publishes telemetry.
void renderAudioBlock(const core::CompiledGraph& compiled, uint64_t graphVersion,
                      std::vector<AudioNodeState>& states, PreparedAudioPlan& plan,
                      double startTime, double bpm, double rate, size_t sampleRate,
                      size_t frames, std::vector<float>& left, std::vector<float>& right,
                      LiveAudioTelemetry* telemetry = nullptr,
                      const core::MidiClipData* clipMidi = nullptr,
                      bool includeExternalMidi = true);

} // namespace rona::render
