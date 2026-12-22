#include "nodes/runtime/audio_runtime.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#include <QString>

#include "nodes/modules/audio/instrument/bassline_generator/bassline_runtime.h"
#include "nodes/modules/utility/utility_control.h"
#include "rona/platform/midi_input.h"
#include "rona/platform/midi_output.h"

namespace rona::render {

using core::CompiledGraph;
using core::NodeGraph;
using core::NodeTypeSpec;

namespace {

constexpr float clamp(float v, float low, float high) {
    return std::max(low, std::min(high, v));
}

float paramFloat(const core::json& params, const char* key, float fallback) {
    const auto it = params.find(key);
    return it != params.end() && it->is_number() ? it->get<float>() : fallback;
}

QString paramString(const core::json& params, const char* key, const char* fallback) {
    const auto it = params.find(key);
    return it != params.end() && it->is_string() ? QString::fromStdString(it->get<std::string>())
                                                 : QString::fromUtf8(fallback);
}

WaveKind parseWaveKind(const core::json& params, const char* key) {
    const QString kind = paramString(params, key, "sine");
    if (kind == QStringLiteral("square")) return WaveKind::Square;
    if (kind == QStringLiteral("saw")) return WaveKind::Saw;
    return WaveKind::Sine;
}

float waveformKind(WaveKind kind, double phase) {
    const double wrapped = phase - std::floor(phase);
    if (kind == WaveKind::Square) return wrapped < 0.5 ? 1.0f : -1.0f;
    if (kind == WaveKind::Saw) return static_cast<float>(wrapped * 2.0 - 1.0);
    return static_cast<float>(std::sin(wrapped * 2.0 * 3.14159265358979));
}

} // namespace

struct AudioBlock {
    float left = 0.0f;
    float right = 0.0f;
};

void prepareAudioPlan(const CompiledGraph& compiled, uint64_t graphVersion,
                      std::vector<AudioNodeState>& states, PreparedAudioPlan& plan) {
    const NodeGraph& graph = compiled.graph;
    const size_t n = graph.nodes.size();
    if (states.size() != n) states.resize(n);

    plan.version = graphVersion;
    plan.hasAudioOutput = false;
    plan.midiNotes.assign(n, {});
    plan.routes.clear();
    plan.clockRoutes.clear();
    plan.midiStages.clear();
    plan.ops.clear();
    plan.ops.reserve(compiled.order.size());

    auto resolveInputIdx = [&](size_t index, const char* port) -> int {
        const auto nodeIt = compiled.inputs.find(index);
        if (nodeIt == compiled.inputs.end()) return -1;
        const auto cableIt = nodeIt->second.find(port);
        if (cableIt == nodeIt->second.end()) return -1;
        return static_cast<int>(cableIt->second);
    };

    auto isBlockSequencer = [&](int portIdx) -> bool {
        if (portIdx < 0 || static_cast<size_t>(portIdx) >= n) return false;
        const std::string& t = graph.nodes[static_cast<size_t>(portIdx)].type;
        return t == "midi_in" || t == "midi_layer" || t == "sequencer" ||
               t == "drum_sequencer" || t == "euclidean_sequencer" || t == "m185_sequencer" ||
               t == "bassline_generator" || t == "bouncing_balls" || t == "chorder" ||
               t == "arpeggiator" || t == "note_echo";
    };

    std::set<std::string> seenClockDevices;
    for (size_t index = 0; index < n; ++index) {
        const core::NodeGraphNode& node = graph.nodes[index];
        if (states[index].boundType != node.type) {
            states[index] = AudioNodeState{};
            states[index].boundType = node.type;
        }
        if (core::compiledNodeBypassed(compiled, index)) continue;
        if (node.type == "audio_output") {
            plan.hasAudioOutput = true;
        } else if (node.type == "midi_clip" && node.data.is_object()) {
            const auto it = node.data.find("notes");
            if (it != node.data.end() && it->is_array()) {
                for (const core::json& item : *it) {
                    if (!item.is_object()) continue;
                    MidiPreviewNote note;
                    note.pitch = item.value("pitch", 60);
                    note.start = item.value("start", 0.0);
                    note.length = item.value("length", 0.25);
                    note.velocity = item.value("velocity", 0.8f);
                    plan.midiNotes[index].push_back(note);
                }
            }
        } else if (node.type == "midi_out") {
            const int srcIdx = resolveInputIdx(index, "notes");
            if (srcIdx >= 0 && static_cast<size_t>(srcIdx) < n) {
                PreparedMidiRoute route;
                route.destination = index;
                route.source = static_cast<size_t>(srcIdx);
                route.device = node.data.is_object()
                                   ? node.data.value("device", std::string())
                                   : std::string();
                route.channel =
                    std::clamp(static_cast<int>(std::lround(paramFloat(node.params, "channel", 1.0f))),
                               1, 16) -
                    1;
                route.offsetSec =
                    static_cast<double>(paramFloat(node.params, "offset_ms", 0.0f)) / 1000.0;
                const core::NodeGraphNode& srcNode = graph.nodes[route.source];
                route.sourceIsMidiClip = (srcNode.type == "midi_clip");
                if (route.sourceIsMidiClip) {
                    route.clipLoopBeats = std::clamp(
                        static_cast<double>(paramFloat(srcNode.params, "length_beats", 4.0f)), 0.25,
                        64.0);
                }
                plan.routes.push_back(std::move(route));
            }
        } else if (node.type == "midi_clock_out") {
            const std::string device =
                node.data.is_object() ? node.data.value("device", std::string()) : std::string();
            if (!device.empty() && seenClockDevices.insert(device).second) {
                plan.clockRoutes.push_back(PreparedClockRoute{index, device});
            }
        }
    }

    // Configure topological MIDI stages & Audio DSP operators once for this `graphVersion`.
    for (size_t index : compiled.order) {
        if (index >= n) continue;
        if (core::compiledNodeBypassed(compiled, index)) continue;
        const core::NodeGraphNode& node = graph.nodes[index];
        const NodeTypeSpec* spec = core::findNodeType(node.type);
        if (!spec || spec->domain != core::NodeDomain::Audio) continue;
        const core::json& params = node.params;
        AudioNodeState& state = states[index];

        if (node.type == "midi_in" || node.type == "midi_layer") {
            const QString srcMode = paramString(params, "source", "clip_and_hw");
            PreparedMidiStage ms;
            ms.index = index;
            ms.kind = MidiStageKind::MidiIn;
            // `MIDI Layer` always reads the DAW MIDI Clip editor data attached to this clip.
            ms.midiInSource = (node.type == "midi_layer") ? 1
                              : (srcMode == QStringLiteral("clip"))       ? 1
                              : (srcMode == QStringLiteral("hardware")) ? 2
                                                                        : 0;
            ms.midiInChannel =
                std::clamp(static_cast<int>(std::lround(paramFloat(params, "channel", 0.0f))), 0, 16);
            ms.midiInTranspose =
                std::clamp(static_cast<int>(std::lround(paramFloat(params, "transpose", 0.0f))), -24, 24);
            ms.midiInVelGain = clamp(paramFloat(params, "vel_gain", 1.0f), 0.1f, 2.0f);
            plan.midiStages.push_back(ms);
        } else if (node.type == "sequencer") {
            core::SequencerConfig seqCfg = core::sequencerConfigFromJson(params);
            AudioNodeState::ensure(state.sequencer).configure(seqCfg);
            plan.midiStages.push_back(
                PreparedMidiStage{index, MidiStageKind::Sequencer, -1, seqCfg.swing});
        } else if (node.type == "drum_sequencer") {
            AudioNodeState::ensure(state.drumSequencer)
                .configure(core::drumSequencerConfigFromJson(params, node.data));
            plan.midiStages.push_back(
                PreparedMidiStage{index, MidiStageKind::DrumSequencer, -1, 0.0f});
        } else if (node.type == "euclidean_sequencer") {
            AudioNodeState::ensure(state.euclideanSequencer)
                .configure(core::euclideanSequencerConfigFromJson(params));
            plan.midiStages.push_back(
                PreparedMidiStage{index, MidiStageKind::EuclideanSequencer, -1, 0.0f});
        } else if (node.type == "m185_sequencer") {
            AudioNodeState::ensure(state.m185Sequencer)
                .configure(core::m185SequencerConfigFromJson(params, node.data));
            plan.midiStages.push_back(
                PreparedMidiStage{index, MidiStageKind::M185Sequencer, -1, 0.0f});
        } else if (node.type == "bassline_generator") {
            nodes::configureBasslineRuntime(params, index, state, plan);
        } else if (node.type == "bouncing_balls") {
            AudioNodeState::ensure(state.bouncingBalls)
                .configure(core::bouncingBallsConfigFromJson(params));
            plan.midiStages.push_back(
                PreparedMidiStage{index, MidiStageKind::BouncingBalls, -1, 0.0f});
        } else if (node.type == "chorder") {
            AudioNodeState::ensure(state.chorder).configure(core::chorderConfigFromJson(params));
            plan.midiStages.push_back(PreparedMidiStage{
                index, MidiStageKind::Chorder, resolveInputIdx(index, "in"), 0.0f});
        } else if (node.type == "arpeggiator") {
            AudioNodeState::ensure(state.arpeggiator)
                .configure(core::arpeggiatorConfigFromJson(params));
            plan.midiStages.push_back(PreparedMidiStage{
                index, MidiStageKind::Arpeggiator, resolveInputIdx(index, "in"), 0.0f});
        } else if (node.type == "note_echo") {
            AudioNodeState::ensure(state.noteEcho).configure(core::noteEchoConfigFromJson(params));
            plan.midiStages.push_back(PreparedMidiStage{
                index, MidiStageKind::NoteEcho, resolveInputIdx(index, "in"), 0.0f});
        }

        PreparedAudioOp op;
        op.index = index;
        if (node.type == "midi_clip") {
            op.kind = AudioOpKind::MidiClip;
            op.wave = parseWaveKind(params, "wave");
            op.p0 = std::clamp(paramFloat(params, "length_beats", 4.0f), 0.25f, 64.0f);
            op.p1 = paramFloat(params, "gain", 0.35f);
        } else if (node.type == "sequencer") {
            op.kind = AudioOpKind::Sequencer;
            op.wave = (paramString(params, "mode", "drum") == QStringLiteral("bassline"))
                          ? WaveKind::Saw
                          : WaveKind::Sine;
            op.p0 = paramFloat(params, "gain", 0.35f);
        } else if (node.type == "midi_in" || node.type == "midi_layer" ||
                   node.type == "drum_sequencer" || node.type == "bouncing_balls" ||
                   node.type == "chorder" || node.type == "arpeggiator" ||
                   node.type == "note_echo") {
            op.kind = AudioOpKind::DrumSequencer;
        } else if (node.type == "euclidean_sequencer") {
            op.kind = AudioOpKind::EuclideanSequencer;
        } else if (node.type == "m185_sequencer") {
            op.kind = AudioOpKind::M185Sequencer;
        } else if (node.type == "bassline_generator") {
            nodes::prepareBasslineAudioOp(index, resolveInputIdx(index, "tone_mod"),
                                          resolveInputIdx(index, "reso_mod"),
                                          resolveInputIdx(index, "drive_mod"), op);
        } else if (node.type == "synth") {
            op.kind = AudioOpKind::Synth;
            AudioNodeState::ensure(state.polySynth).configure(core::polySynthConfigFromJson(params));
            op.inPort = resolveInputIdx(index, "in");
            op.p3 = isBlockSequencer(op.inPort) ? 1.0f : 0.0f;
            op.modPortA = resolveInputIdx(index, "cutoff");
            op.modPortB = resolveInputIdx(index, "reso");
            op.modPortC = resolveInputIdx(index, "env_mod");
        } else if (node.type == "drum_synth") {
            op.kind = AudioOpKind::DrumSynth;
            AudioNodeState::ensure(state.drumSynth).configure(core::drumSynthConfigFromJson(params));
            op.inPort = resolveInputIdx(index, "in");
            op.p3 = isBlockSequencer(op.inPort) ? 1.0f : 0.0f;
            op.modPortA = resolveInputIdx(index, "pitch_mod");
            op.modPortB = resolveInputIdx(index, "decay_mod");
            op.modPortC = resolveInputIdx(index, "drive_mod");
        } else if (node.type == "drum_player") {
            op.kind = AudioOpKind::DrumPlayer;
            AudioNodeState::ensure(state.drumPlayer)
                .configure(core::drumPlayerConfigFromJson(params, node.data));
            op.inPort = resolveInputIdx(index, "in");
            op.p3 = isBlockSequencer(op.inPort) ? 1.0f : 0.0f;
            op.modPortA = resolveInputIdx(index, "speed_mod");
            op.modPortB = resolveInputIdx(index, "pan_mod");
            op.modPortC = resolveInputIdx(index, "start_mod");
        } else if (node.type == "karplus_strong") {
            op.kind = AudioOpKind::KarplusStrong;
            AudioNodeState::ensure(state.karplusStrong)
                .configure(core::karplusStrongConfigFromJson(params));
            op.inPort = resolveInputIdx(index, "in");
            op.p3 = isBlockSequencer(op.inPort) ? 1.0f : 0.0f;
            op.modPortA = resolveInputIdx(index, "audio_in");
            op.modPortB = resolveInputIdx(index, "feedback_mod");
            op.modPortC = resolveInputIdx(index, "filter_mod");
        } else if (node.type == "model_d") {
            op.kind = AudioOpKind::ModelD;
            AudioNodeState::ensure(state.modelDSynth)
                .configure(core::modelDSynthConfigFromJson(params));
            op.inPort = resolveInputIdx(index, "in");
            op.p3 = isBlockSequencer(op.inPort) ? 1.0f : 0.0f;
            op.modPortA = resolveInputIdx(index, "cutoff");
            op.modPortB = resolveInputIdx(index, "reso");
            op.modPortC = resolveInputIdx(index, "drive");
        } else if (node.type == "granulator") {
            op.kind = AudioOpKind::Granulator;
            AudioNodeState::ensure(state.granulator)
                .configure(core::liveGranulatorConfigFromJson(params));
            op.inPort = resolveInputIdx(index, "in");
            op.modPortA = resolveInputIdx(index, "speed_mod");
            op.modPortB = resolveInputIdx(index, "length_mod");
            op.modPortC = resolveInputIdx(index, "pos_mod");
        } else if (node.type == "stutter") {
            op.kind = AudioOpKind::Stutter;
            AudioNodeState::ensure(state.stutter).configure(core::stutterConfigFromJson(params));
            op.inPort = resolveInputIdx(index, "in");
            op.modPortA = resolveInputIdx(index, "trigger");
            op.modPortB = resolveInputIdx(index, "speed_mod");
        } else if (node.type == "reverb") {
            op.kind = AudioOpKind::Reverb;
            AudioNodeState::ensure(state.freeverb).configure(core::freeverbConfigFromJson(params));
            op.inPort = resolveInputIdx(index, "in");
            op.modPortA = resolveInputIdx(index, "room_mod");
            op.modPortB = resolveInputIdx(index, "wet_mod");
        } else if (node.type == "multitap_delay") {
            op.kind = AudioOpKind::MultitapDelay;
            AudioNodeState::ensure(state.multitapDelay)
                .configure(core::multitapDelayConfigFromJson(params));
            op.inPort = resolveInputIdx(index, "in");
            op.modPortA = resolveInputIdx(index, "time_mod");
            op.modPortB = resolveInputIdx(index, "feedback_mod");
        } else if (node.type == "pumper") {
            op.kind = AudioOpKind::Pumper;
            AudioNodeState::ensure(state.pumper).configure(core::pumperConfigFromJson(params));
            op.inPort = resolveInputIdx(index, "in");
            op.modPortA = resolveInputIdx(index, "amount_mod");
        } else if (node.type == "metallic") {
            op.kind = AudioOpKind::Metallic;
            AudioNodeState::ensure(state.metallic)
                .configure(core::metallicResonatorConfigFromJson(params));
            op.inPort = resolveInputIdx(index, "in");
            op.p3 = isBlockSequencer(op.inPort) ? 1.0f : 0.0f;
            op.modPortA = resolveInputIdx(index, "decay_mod");
            op.modPortB = resolveInputIdx(index, "hardness_mod");
            op.modPortC = resolveInputIdx(index, "inharm_mod");
        } else if (node.type == "wavetable") {
            op.kind = AudioOpKind::Wavetable;
            AudioNodeState::ensure(state.wavetable)
                .configure(core::wavetableSynthConfigFromJson(params));
            op.inPort = resolveInputIdx(index, "in");
            op.p3 = isBlockSequencer(op.inPort) ? 1.0f : 0.0f;
            op.modPortA = resolveInputIdx(index, "pos_mod");
            op.modPortB = resolveInputIdx(index, "warp_mod");
            op.modPortC = resolveInputIdx(index, "cutoff_mod");
        } else if (node.type == "transient_shaper") {
            op.kind = AudioOpKind::TransientShaper;
            AudioNodeState::ensure(state.transientShaper)
                .configure(core::transientShaperConfigFromJson(params));
            op.inPort = resolveInputIdx(index, "in");
            op.modPortA = resolveInputIdx(index, "attack_mod");
            op.modPortB = resolveInputIdx(index, "sustain_mod");
        } else if (node.type == "audio_analyze") {
            op.kind = AudioOpKind::AudioAnalyze;
            AudioNodeState::ensure(state.audioAnalyze)
                .configure(core::audioAnalyzeConfigFromJson(params));
            op.inPort = resolveInputIdx(index, "in");
        } else if (node.type == "lfo") {
            op.kind = AudioOpKind::Lfo;
            op.wave = parseWaveKind(params, "wave");
            op.p0 = paramFloat(params, "rate", 0.5f);
            op.p1 = paramFloat(params, "depth", 1.0f);
        } else if (node.type == "envelope") {
            op.kind = AudioOpKind::Envelope;
            op.p0 = std::max(0.125f, paramFloat(params, "beats", 1.0f));
            op.p1 = std::max(0.001f, paramFloat(params, "attack", 0.01f));
            op.p2 = std::max(0.001f, paramFloat(params, "decay", 0.18f));
            op.p3 = clamp(paramFloat(params, "sustain", 0.65f), 0.0f, 1.0f);
        } else if (node.type == "oscillator") {
            op.kind = AudioOpKind::Oscillator;
            op.wave = parseWaveKind(params, "wave");
            op.p0 = paramFloat(params, "freq", 220.0f);
            op.p1 = paramFloat(params, "gain", 0.4f);
            op.modPortA = resolveInputIdx(index, "freq");
            op.modPortB = resolveInputIdx(index, "gain");
        } else if (node.type == "audio_noise") {
            op.kind = AudioOpKind::AudioNoise;
            op.p0 = paramFloat(params, "gain", 0.15f);
        } else if (node.type == "filter") {
            op.kind = AudioOpKind::Filter;
            op.p0 = paramFloat(params, "cutoff", 1400.0f);
            op.inPort = resolveInputIdx(index, "in");
            op.modPortA = resolveInputIdx(index, "cutoff");
        } else if (node.type == "gain") {
            op.kind = AudioOpKind::Gain;
            op.p0 = paramFloat(params, "gain", 1.0f);
            op.inPort = resolveInputIdx(index, "in");
            op.modPortA = resolveInputIdx(index, "gain");
        } else if (node.type == "audio_output") {
            op.kind = AudioOpKind::AudioOutput;
            op.p0 = paramFloat(params, "gain", 1.0f);
            op.p1 = paramFloat(params, "pan", 0.0f);
            op.inPort = resolveInputIdx(index, "in");
            op.modPortA = resolveInputIdx(index, "gain");
            op.modPortB = resolveInputIdx(index, "pan");
        } else {
            continue;
        }
        plan.ops.push_back(op);
    }
}

void renderAudioBlock(const CompiledGraph& compiled, uint64_t graphVersion,
                      std::vector<AudioNodeState>& states, PreparedAudioPlan& plan,
                      double startTime, double bpm, double rate, size_t sampleRate,
                      std::vector<float>& left, std::vector<float>& right,
                      LiveAudioTelemetry* telemetry,
                      const core::MidiClipData* clipMidi) {
    const NodeGraph& graph = compiled.graph;
    const size_t numNodes = graph.nodes.size();
    if (plan.version != graphVersion || states.size() != numNodes) {
        prepareAudioPlan(compiled, graphVersion, states, plan);
    }

    plan.values.assign(numNodes, 0.0f);
    plan.valuesRight.assign(numNodes, 0.0f);
    plan.blockPeaks.assign(numNodes, 0.0f);
    std::vector<float>& values = plan.values;
    std::vector<float>& valuesRight = plan.valuesRight;
    std::vector<float>& blockPeaks = plan.blockPeaks;

    // 1. Evaluate all MIDI sequencers, MIDI FX chains, and external MIDI destinations once per block.
    const double endBeat =
        (startTime + static_cast<double>(left.size()) * rate / static_cast<double>(sampleRate)) *
        bpm / 60.0;
    if (bpm > 0.0 && rate > 0.0 && !left.empty()) {
        const double beatsPerSecond = bpm * rate / 60.0;
        const double startBeat = startTime * bpm / 60.0;
        constexpr uint32_t kPpq = 960u;
        const uint64_t startTick =
            static_cast<uint64_t>(std::max<long long>(0, std::llround(startBeat * kPpq)));
        const uint64_t endTick =
            static_cast<uint64_t>(std::max<long long>(0, std::llround(endBeat * kPpq)));
        const double tickSpan =
            static_cast<double>(std::max<uint64_t>(1u, endTick - startTick));

        plan.midiOutEvents.clear();

        auto recordBlockEvents = [&](size_t index, AudioNodeState& state,
                                     const core::ScheduledMidiEvent* evPtr, size_t evCount,
                                     bool drumNoteOnOnly) {
            state.midiBlockEventCount = 0;
            state.midiEventCursor = 0;
            for (size_t e = 0; e < evCount; ++e) {
                const core::ScheduledMidiEvent& sev = evPtr[e];
                if (state.midiBlockEventCount < state.midiBlockEvents.size()) {
                    const double rel =
                        (sev.execute_tick > startTick)
                            ? static_cast<double>(sev.execute_tick - startTick) / tickSpan
                            : 0.0;
                    const uint32_t sampleOff = static_cast<uint32_t>(std::clamp<int>(
                        static_cast<int>(std::lround(rel * static_cast<double>(left.size()))), 0,
                        static_cast<int>(left.size()) - 1));
                    state.midiBlockEvents[state.midiBlockEventCount++] =
                        core::SampleMidiEvent{sampleOff, sev};
                }
                if (sev.type == core::ScheduledMidiEvent::Type::NoteOn && sev.data2 > 0) {
                    state.midiPitch = sev.data1;
                    state.midiVelocity = static_cast<float>(sev.data2) / 127.0f;
                    state.midiEnv = 0.01f;
                    state.visualPulse = std::max(state.visualPulse, state.midiVelocity);
                } else if (!drumNoteOnOnly &&
                           sev.type == core::ScheduledMidiEvent::Type::NoteOff &&
                           state.midiPitch == static_cast<int>(sev.data1)) {
                    state.midiPitch = -1;
                }
                for (size_t rIdx = 0; rIdx < plan.routes.size(); ++rIdx) {
                    const PreparedMidiRoute& route = plan.routes[rIdx];
                    if (route.source != index || route.device.empty()) continue;
                    ScheduledOutMidi outEv;
                    outEv.beat =
                        static_cast<double>(sev.execute_tick) / static_cast<double>(kPpq);
                    outEv.routeIdx = rIdx;
                    const uint8_t ch = sev.channel & 0x0Fu;
                    if (sev.type == core::ScheduledMidiEvent::Type::NoteOn)
                        outEv.bytes[0] = static_cast<uint8_t>(0x90u | ch);
                    else if (drumNoteOnOnly)
                        outEv.bytes[0] = static_cast<uint8_t>(0x90u | ch);
                    else if (sev.type == core::ScheduledMidiEvent::Type::NoteOff)
                        outEv.bytes[0] = static_cast<uint8_t>(0x80u | ch);
                    else if (sev.type == core::ScheduledMidiEvent::Type::ControlChange)
                        outEv.bytes[0] = static_cast<uint8_t>(0xB0u | ch);
                    else
                        continue;
                    outEv.bytes[1] = sev.data1 & 0x7Fu;
                    outEv.bytes[2] = sev.data2 & 0x7Fu;
                    outEv.length = 3;
                    plan.midiOutEvents.push_back(outEv);
                }
            }
        };

        // Evaluate all sequencers & MIDI FX chains in topological `compiled.order`.
        for (const PreparedMidiStage& stage : plan.midiStages) {
            AudioNodeState& state = states[stage.index];
            state.visualPulse *= 0.86f;
            plan.seqScratchOut.clear();

            switch (stage.kind) {
            case MidiStageKind::MidiIn: {
                // 1. Read from DAW `MIDI Clip` panel notes (`clipMidi`) across [startBeat, endBeat)
                if ((stage.midiInSource == 0 || stage.midiInSource == 1) && clipMidi &&
                    !clipMidi->notes.empty()) {
                    const double loop = std::max(0.25, static_cast<double>(clipMidi->length_beats));
                    const long long firstPass =
                        static_cast<long long>(std::floor(startBeat / loop)) - 1;
                    const long long lastPass =
                        static_cast<long long>(std::floor(endBeat / loop)) + 1;
                    for (long long pass = firstPass; pass <= lastPass; ++pass) {
                        const double base = static_cast<double>(pass) * loop;
                        for (size_t ni = 0; ni < clipMidi->notes.size(); ++ni) {
                            const core::MidiClipNote& n = clipMidi->notes[ni];
                            if (n.start < 0.0 || n.start >= loop) continue;
                            if (!core::midiClipNotePassesChance(n.chance, pass, ni, n.pitch))
                                continue;
                            const double onBeat = base + n.start;
                            const double offBeat = onBeat + std::max(0.01, n.length);
                            const int pt = std::clamp(n.pitch + stage.midiInTranspose, 0, 127);
                            if (onBeat >= startBeat && onBeat < endBeat) {
                                core::ScheduledMidiEvent sev;
                                sev.execute_tick = static_cast<uint64_t>(
                                    std::max<long long>(0, std::llround(onBeat * kPpq)));
                                sev.type = core::ScheduledMidiEvent::Type::NoteOn;
                                sev.data1 = static_cast<uint8_t>(pt);
                                sev.data2 = static_cast<uint8_t>(std::clamp(
                                    static_cast<int>(std::lround(n.velocity * stage.midiInVelGain * 127.0f)),
                                    1, 127));
                                plan.seqScratchOut.push_back(sev);
                            }
                            if (offBeat >= startBeat && offBeat < endBeat) {
                                core::ScheduledMidiEvent sev;
                                sev.execute_tick = static_cast<uint64_t>(
                                    std::max<long long>(0, std::llround(offBeat * kPpq)));
                                sev.type = core::ScheduledMidiEvent::Type::NoteOff;
                                sev.data1 = static_cast<uint8_t>(pt);
                                sev.data2 = 0;
                                plan.seqScratchOut.push_back(sev);
                            }
                        }
                    }
                }
                // 2. Read from WinMM Hardware MIDI Input
                if (stage.midiInSource == 0 || stage.midiInSource == 2) {
                    if (!state.hwMidiCursorInit) {
                        state.hwMidiCursor = MidiInput::instance().currentCursor();
                        state.hwMidiCursorInit = true;
                    }
                    std::array<HardwareMidiMessage, 64> hw{};
                    const size_t hwN = MidiInput::instance().readMessages(
                        state.hwMidiCursor, hw.data(), hw.size());
                    for (size_t h = 0; h < hwN; ++h) {
                        const int ch = (hw[h].status & 0x0Fu) + 1;
                        if (stage.midiInChannel > 0 && stage.midiInChannel != ch) continue;
                        const uint8_t high = hw[h].status & 0xF0u;
                        const int pt = std::clamp(static_cast<int>(hw[h].data1) + stage.midiInTranspose, 0, 127);
                        if (high == 0x90u && hw[h].data2 > 0) {
                            core::ScheduledMidiEvent sev;
                            sev.execute_tick = startTick;
                            sev.type = core::ScheduledMidiEvent::Type::NoteOn;
                            sev.channel = static_cast<uint8_t>(ch - 1);
                            sev.data1 = static_cast<uint8_t>(pt);
                            sev.data2 = static_cast<uint8_t>(std::clamp(
                                static_cast<int>(std::lround(hw[h].data2 * stage.midiInVelGain)), 1, 127));
                            plan.seqScratchOut.push_back(sev);
                        } else if (high == 0x80u || (high == 0x90u && hw[h].data2 == 0)) {
                            core::ScheduledMidiEvent sev;
                            sev.execute_tick = startTick;
                            sev.type = core::ScheduledMidiEvent::Type::NoteOff;
                            sev.channel = static_cast<uint8_t>(ch - 1);
                            sev.data1 = static_cast<uint8_t>(pt);
                            sev.data2 = 0;
                            plan.seqScratchOut.push_back(sev);
                        }
                    }
                }
                if (!plan.seqScratchOut.empty()) {
                    std::sort(plan.seqScratchOut.begin(), plan.seqScratchOut.end(),
                              [](const core::ScheduledMidiEvent& a, const core::ScheduledMidiEvent& b) {
                                  return a.execute_tick < b.execute_tick;
                              });
                }
                state.seqModOut = (state.midiPitch >= 0)
                                      ? std::clamp(state.midiPitch / 127.0f, 0.0f, 1.0f)
                                      : 0.0f;
                recordBlockEvents(stage.index, state, plan.seqScratchOut.data(),
                                  plan.seqScratchOut.size(), false);
                break;
            }
            case MidiStageKind::Sequencer: {
                if (!state.sequencer) break;
                core::ClockContext clockCtx;
                clockCtx.bpm = bpm;
                clockCtx.ppq = kPpq;
                clockCtx.current_tick = startTick;
                clockCtx.step_index = static_cast<uint32_t>(startTick / (kPpq / 4u));
                clockCtx.bar_phase = static_cast<float>(std::fmod(startBeat / 4.0, 1.0));
                clockCtx.is_playing = true;
                clockCtx.swing_amount = stage.swing;

                std::array<core::ScheduledMidiEvent, 128> seqEvents{};
                core::ModulationPacket modPacket{};
                const size_t evCount = state.sequencer->evaluateTickRange(
                    clockCtx, startTick, endTick, seqEvents.data(), seqEvents.size(), &modPacket);
                state.seqModOut = modPacket.value;
                recordBlockEvents(stage.index, state, seqEvents.data(), evCount, false);
                break;
            }
            case MidiStageKind::DrumSequencer: {
                if (!state.drumSequencer) break;
                int curStep = 0;
                float modOut = 0.0f;
                state.drumSequencer->evaluateTickRange(startTick, endTick, kPpq,
                                                       plan.seqScratchOut, curStep, modOut);
                state.seqModOut = modOut;
                recordBlockEvents(stage.index, state, plan.seqScratchOut.data(),
                                  plan.seqScratchOut.size(), true);
                break;
            }
            case MidiStageKind::EuclideanSequencer: {
                if (!state.euclideanSequencer) break;
                float modOut = 0.0f;
                state.euclideanSequencer->evaluateTickRange(startTick, endTick, kPpq,
                                                            plan.seqScratchOut, modOut);
                state.seqModOut = modOut;
                recordBlockEvents(stage.index, state, plan.seqScratchOut.data(),
                                  plan.seqScratchOut.size(), false);
                break;
            }
            case MidiStageKind::M185Sequencer: {
                if (!state.m185Sequencer) break;
                int stageIdx = 0;
                float modOut = 0.0f;
                state.m185Sequencer->evaluateTickRange(startTick, endTick, kPpq,
                                                       plan.seqScratchOut, stageIdx, modOut);
                state.seqModOut = modOut;
                recordBlockEvents(stage.index, state, plan.seqScratchOut.data(),
                                  plan.seqScratchOut.size(), false);
                break;
            }
            case MidiStageKind::Bassline: {
                if (!state.bassline) break;
                nodes::evaluateBasslineMidiStage(state, plan.seqScratchOut, startTick, endTick,
                                                 kPpq);
                recordBlockEvents(stage.index, state, plan.seqScratchOut.data(),
                                  plan.seqScratchOut.size(), false);
                break;
            }
            case MidiStageKind::BouncingBalls: {
                if (!state.bouncingBalls) break;
                float modOut = 0.0f;
                state.bouncingBalls->evaluateTickRange(startTick, endTick, kPpq,
                                                       plan.seqScratchOut, modOut);
                state.seqModOut = modOut;
                recordBlockEvents(stage.index, state, plan.seqScratchOut.data(),
                                  plan.seqScratchOut.size(), false);
                break;
            }
            case MidiStageKind::Chorder:
            case MidiStageKind::Arpeggiator:
            case MidiStageKind::NoteEcho: {
                plan.seqScratchIn.clear();
                if (stage.inPort >= 0 && static_cast<size_t>(stage.inPort) < states.size()) {
                    const AudioNodeState& srcState = states[static_cast<size_t>(stage.inPort)];
                    for (size_t e = 0; e < srcState.midiBlockEventCount; ++e) {
                        plan.seqScratchIn.push_back(srcState.midiBlockEvents[e].event);
                    }
                }
                if (stage.kind == MidiStageKind::Chorder && state.chorder) {
                    state.chorder->processBlock(startTick, endTick, plan.seqScratchIn,
                                                plan.seqScratchOut);
                } else if (stage.kind == MidiStageKind::Arpeggiator && state.arpeggiator) {
                    float modOut = 0.0f;
                    state.arpeggiator->processBlock(startTick, endTick, kPpq, plan.seqScratchIn,
                                                    plan.seqScratchOut, modOut);
                    state.seqModOut = modOut;
                } else if (stage.kind == MidiStageKind::NoteEcho && state.noteEcho) {
                    state.noteEcho->processBlock(startTick, endTick, kPpq, plan.seqScratchIn,
                                                 plan.seqScratchOut);
                }
                recordBlockEvents(stage.index, state, plan.seqScratchOut.data(),
                                  plan.seqScratchOut.size(), false);
                break;
            }
            }
        }

        // Schedule external MIDI Out events from `midi_clip` nodes.
        for (size_t rIdx = 0; rIdx < plan.routes.size(); ++rIdx) {
            const PreparedMidiRoute& route = plan.routes[rIdx];
            if (!route.sourceIsMidiClip || route.device.empty() || route.source >= numNodes)
                continue;
            const double loop = route.clipLoopBeats;
            const int channel = route.channel;

            auto addEvent = [&](double evBeat, int pitch, int velocity, bool on) {
                if (evBeat < startBeat || evBeat >= endBeat) return;
                ScheduledOutMidi ev;
                ev.beat = evBeat;
                ev.routeIdx = rIdx;
                ev.bytes[0] = static_cast<uint8_t>((on ? 0x90 : 0x80) | channel);
                ev.bytes[1] = static_cast<uint8_t>(std::clamp(pitch, 0, 127));
                ev.bytes[2] = static_cast<uint8_t>(on ? std::clamp(velocity, 1, 127) : 0);
                ev.length = 3;
                plan.midiOutEvents.push_back(ev);
            };

            const long long firstPass =
                static_cast<long long>(std::floor(startBeat / loop)) - 1;
            const long long lastPass =
                static_cast<long long>(std::floor(endBeat / loop)) + 1;
            for (long long pass = firstPass; pass <= lastPass; ++pass) {
                const double base = static_cast<double>(pass) * loop;
                for (const MidiPreviewNote& note : plan.midiNotes[route.source]) {
                    if (note.start < 0.0 || note.start >= loop) continue;
                    const double onBeat = base + note.start;
                    const double offBeat = onBeat + std::max(0.01, note.length);
                    addEvent(onBeat, note.pitch,
                             static_cast<int>(std::lround(note.velocity * 127.0)), true);
                    addEvent(offBeat, note.pitch, 0, false);
                }
            }
        }

        if (!plan.midiOutEvents.empty()) {
            std::sort(plan.midiOutEvents.begin(), plan.midiOutEvents.end(),
                      [](const ScheduledOutMidi& a, const ScheduledOutMidi& b) {
                          return a.beat < b.beat;
                      });
            for (const ScheduledOutMidi& event : plan.midiOutEvents) {
                const PreparedMidiRoute& route = plan.routes[event.routeIdx];
                const double delay = (event.beat - startBeat) / beatsPerSecond + route.offsetSec;
                MidiOutput::instance().send(route.device, event.bytes, event.length,
                                            std::max(0.0, delay));
            }
        }

        for (const PreparedClockRoute& cr : plan.clockRoutes) {
            AudioNodeState& state = states[cr.nodeIndex];
            if (!state.clockStarted) {
                const uint8_t start = 0xFA;
                MidiOutput::instance().send(cr.device, &start, 1, 0.0);
                state.clockStarted = true;
            }
            const long long firstPulse =
                static_cast<long long>(std::ceil(startBeat * 24.0));
            const long long lastPulse =
                static_cast<long long>(std::floor((endBeat - 1e-9) * 24.0));
            for (long long pulse = firstPulse; pulse <= lastPulse; ++pulse) {
                const double delay =
                    (static_cast<double>(pulse) / 24.0 - startBeat) / beatsPerSecond;
                const uint8_t tick = 0xF8;
                MidiOutput::instance().send(cr.device, &tick, 1, std::max(0.0, delay));
            }
        }
    }

    if (!plan.hasAudioOutput) {
        std::fill(left.begin(), left.end(), 0.0f);
        std::fill(right.begin(), right.end(), 0.0f);
        if (telemetry) {
            const size_t cap = std::min(numNodes, LiveAudioTelemetry::kMaxNodes);
            for (size_t idx = 0; idx < cap; ++idx) {
                const AudioNodeState& st = states[idx];
                telemetry->nodeMod[idx].store(std::max(st.seqModOut, st.visualPulse),
                                              std::memory_order_relaxed);
            }
            telemetry->masterPeak.store(0.0f, std::memory_order_relaxed);
            telemetry->masterRms.store(0.0f, std::memory_order_relaxed);
            telemetry->version.store(graphVersion, std::memory_order_relaxed);
        }
        return;
    }

    // Reset per-block MIDI event cursors on all synth consumers before the sample loop.
    for (const PreparedAudioOp& op : plan.ops) {
        states[op.index].midiEventCursor = 0;
    }

    double time = startTime;
    const float srFloat = static_cast<float>(sampleRate);
    const float dt = 1.0f / srFloat;
    const double invSampleRate = 1.0 / static_cast<double>(sampleRate);
    const float maxCutoff = srFloat * 0.45f;
    const double beatStep = (rate * invSampleRate) * (bpm / 60.0);
    double curBeat = startTime * bpm / 60.0;

    float masterPeak = 0.0f;
    double masterSumSq = 0.0;

    for (size_t i = 0; i < left.size(); ++i) {
        const float beat = static_cast<float>(curBeat);
        AudioBlock mix;

        for (const PreparedAudioOp& op : plan.ops) {
            const size_t index = op.index;
            AudioNodeState& state = states[index];

            switch (op.kind) {
            case AudioOpKind::MidiClip: {
                const double lengthBeats = static_cast<double>(op.p0);
                const double localBeat =
                    beat - std::floor(beat / lengthBeats) * lengthBeats;
                int active = -1;
                int bestPitch = -1;
                const auto& clipNotes = plan.midiNotes[index];
                for (size_t n = 0; n < clipNotes.size(); ++n) {
                    const MidiPreviewNote& note = clipNotes[n];
                    if (localBeat >= note.start && localBeat < note.start + note.length &&
                        note.pitch >= bestPitch) {
                        active = static_cast<int>(n);
                        bestPitch = note.pitch;
                    }
                }
                if (active >= 0) {
                    const MidiPreviewNote& note = clipNotes[static_cast<size_t>(active)];
                    if (state.midiPitch != note.pitch) {
                        state.midiPitch = note.pitch;
                        state.midiPhase = 0.0;
                        state.midiEnv = 0.0f;
                    }
                    const double freq =
                        440.0 * std::pow(2.0, (note.pitch - 69) / 12.0);
                    state.midiPhase += freq * invSampleRate;
                    state.midiPhase -= std::floor(state.midiPhase);
                    state.midiEnv = std::min(1.0f, state.midiEnv + dt * 80.0f);
                    values[index] =
                        waveformKind(op.wave, state.midiPhase) *
                        op.p1 * note.velocity * state.midiEnv;
                } else {
                    state.midiPitch = -1;
                    state.midiEnv = std::max(0.0f, state.midiEnv - dt * 25.0f);
                    values[index] = 0.0f;
                }
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::Sequencer: {
                if (state.midiPitch >= 0) {
                    const double freq =
                        440.0 * std::pow(2.0, (state.midiPitch - 69) / 12.0);
                    state.midiPhase += freq * invSampleRate;
                    state.midiPhase -= std::floor(state.midiPhase);
                    state.midiEnv = std::min(1.0f, state.midiEnv + dt * 120.0f);
                    values[index] = waveformKind(op.wave, state.midiPhase) *
                                    op.p0 * state.midiVelocity * state.midiEnv;
                } else {
                    state.midiEnv = std::max(0.0f, state.midiEnv - dt * 28.0f);
                    if (state.midiEnv > 0.001f) {
                        values[index] = waveformKind(op.wave, state.midiPhase) *
                                        op.p0 * state.midiVelocity * state.midiEnv;
                    } else {
                        values[index] = state.seqModOut;
                    }
                }
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::DrumSequencer:
            case AudioOpKind::EuclideanSequencer:
            case AudioOpKind::M185Sequencer: {
                values[index] = state.seqModOut;
                valuesRight[index] = state.seqModOut;
                break;
            }
            case AudioOpKind::Bassline: {
                values[index] = nodes::renderBasslineSample(state, op, values, srFloat, beat, i);
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::Synth: {
                core::PolySynthEngine& eng = *state.polySynth;
                if (op.inPort >= 0 && static_cast<size_t>(op.inPort) < states.size()) {
                    const AudioNodeState& srcState = states[static_cast<size_t>(op.inPort)];
                    if (op.p3 > 0.5f) {
                        while (state.midiEventCursor < srcState.midiBlockEventCount &&
                               srcState.midiBlockEvents[state.midiEventCursor].sample_offset <= i) {
                            eng.triggerEvent(srcState.midiBlockEvents[state.midiEventCursor].event);
                            ++state.midiEventCursor;
                        }
                    } else if (srcState.midiPitch != state.midiPitch) {
                        if (state.midiPitch >= 0) {
                            core::ScheduledMidiEvent offEv;
                            offEv.type = core::ScheduledMidiEvent::Type::NoteOff;
                            offEv.data1 = static_cast<uint8_t>(state.midiPitch);
                            eng.triggerEvent(offEv);
                        }
                        if (srcState.midiPitch >= 0) {
                            core::ScheduledMidiEvent onEv;
                            onEv.type = core::ScheduledMidiEvent::Type::NoteOn;
                            onEv.data1 = static_cast<uint8_t>(srcState.midiPitch);
                            onEv.data2 = static_cast<uint8_t>(
                                std::clamp(static_cast<int>(srcState.midiVelocity * 127.0f), 1, 127));
                            eng.triggerEvent(onEv);
                        }
                        state.midiPitch = srcState.midiPitch;
                    }
                }
                const float cutMod =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                const float resMod =
                    op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                const float envMod =
                    op.modPortC >= 0 ? values[static_cast<size_t>(op.modPortC)] : 0.0f;
                values[index] = eng.renderSample(srFloat, cutMod, resMod, envMod);
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::DrumSynth: {
                core::DrumSynthEngine& eng = *state.drumSynth;
                if (op.inPort >= 0 && static_cast<size_t>(op.inPort) < states.size()) {
                    const AudioNodeState& srcState = states[static_cast<size_t>(op.inPort)];
                    if (op.p3 > 0.5f) {
                        while (state.midiEventCursor < srcState.midiBlockEventCount &&
                               srcState.midiBlockEvents[state.midiEventCursor].sample_offset <= i) {
                            eng.triggerEvent(srcState.midiBlockEvents[state.midiEventCursor].event);
                            ++state.midiEventCursor;
                        }
                    } else if (srcState.midiPitch != state.midiPitch) {
                        if (srcState.midiPitch >= 0) {
                            core::ScheduledMidiEvent onEv;
                            onEv.type = core::ScheduledMidiEvent::Type::NoteOn;
                            onEv.data1 = static_cast<uint8_t>(srcState.midiPitch);
                            onEv.data2 = static_cast<uint8_t>(
                                std::clamp(static_cast<int>(srcState.midiVelocity * 127.0f), 1, 127));
                            eng.triggerEvent(onEv);
                        }
                        state.midiPitch = srcState.midiPitch;
                    }
                }
                const float pitchMod =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                const float decayMod =
                    op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                const float driveMod =
                    op.modPortC >= 0 ? values[static_cast<size_t>(op.modPortC)] : 0.0f;
                values[index] = eng.renderSample(srFloat, pitchMod, decayMod, driveMod);
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::DrumPlayer: {
                core::DrumPlayerEngine& eng = *state.drumPlayer;
                if (op.inPort >= 0 && static_cast<size_t>(op.inPort) < states.size()) {
                    const AudioNodeState& srcState = states[static_cast<size_t>(op.inPort)];
                    if (op.p3 > 0.5f) {
                        while (state.midiEventCursor < srcState.midiBlockEventCount &&
                               srcState.midiBlockEvents[state.midiEventCursor].sample_offset <= i) {
                            eng.triggerEvent(srcState.midiBlockEvents[state.midiEventCursor].event);
                            ++state.midiEventCursor;
                        }
                    } else if (srcState.midiPitch != state.midiPitch) {
                        if (srcState.midiPitch >= 0) {
                            core::ScheduledMidiEvent onEv;
                            onEv.type = core::ScheduledMidiEvent::Type::NoteOn;
                            onEv.data1 = static_cast<uint8_t>(srcState.midiPitch);
                            onEv.data2 = static_cast<uint8_t>(
                                std::clamp(static_cast<int>(srcState.midiVelocity * 127.0f), 1, 127));
                            eng.triggerEvent(onEv);
                        }
                        state.midiPitch = srcState.midiPitch;
                    }
                }
                const float speedMod =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                const float panMod =
                    op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                const float startMod =
                    op.modPortC >= 0 ? values[static_cast<size_t>(op.modPortC)] : 0.0f;
                float outL = 0.0f;
                float outR = 0.0f;
                eng.renderStereoSample(srFloat, outL, outR, speedMod, panMod, startMod);
                values[index] = outL;
                valuesRight[index] = outR;
                break;
            }
            case AudioOpKind::KarplusStrong: {
                core::KarplusStrongEngine& eng = *state.karplusStrong;
                if (op.inPort >= 0 && static_cast<size_t>(op.inPort) < states.size()) {
                    const AudioNodeState& srcState = states[static_cast<size_t>(op.inPort)];
                    if (op.p3 > 0.5f) {
                        while (state.midiEventCursor < srcState.midiBlockEventCount &&
                               srcState.midiBlockEvents[state.midiEventCursor].sample_offset <= i) {
                            eng.triggerEvent(srcState.midiBlockEvents[state.midiEventCursor].event);
                            ++state.midiEventCursor;
                        }
                    } else if (srcState.midiPitch != state.midiPitch) {
                        if (state.midiPitch >= 0) {
                            core::ScheduledMidiEvent offEv;
                            offEv.type = core::ScheduledMidiEvent::Type::NoteOff;
                            offEv.data1 = static_cast<uint8_t>(state.midiPitch);
                            eng.triggerEvent(offEv);
                        }
                        if (srcState.midiPitch >= 0) {
                            core::ScheduledMidiEvent onEv;
                            onEv.type = core::ScheduledMidiEvent::Type::NoteOn;
                            onEv.data1 = static_cast<uint8_t>(srcState.midiPitch);
                            onEv.data2 = static_cast<uint8_t>(
                                std::clamp(static_cast<int>(srcState.midiVelocity * 127.0f), 1, 127));
                            eng.triggerEvent(onEv);
                        }
                        state.midiPitch = srcState.midiPitch;
                    }
                }
                const float audioIn =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                const float fbMod =
                    op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                const float filtMod =
                    op.modPortC >= 0 ? values[static_cast<size_t>(op.modPortC)] : 0.0f;
                values[index] = eng.renderSample(srFloat, audioIn, fbMod, filtMod);
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::ModelD: {
                core::ModelDSynthEngine& eng = *state.modelDSynth;
                if (op.inPort >= 0 && static_cast<size_t>(op.inPort) < states.size()) {
                    const AudioNodeState& srcState = states[static_cast<size_t>(op.inPort)];
                    if (op.p3 > 0.5f) {
                        while (state.midiEventCursor < srcState.midiBlockEventCount &&
                               srcState.midiBlockEvents[state.midiEventCursor].sample_offset <= i) {
                            eng.triggerEvent(srcState.midiBlockEvents[state.midiEventCursor].event);
                            ++state.midiEventCursor;
                        }
                    } else if (srcState.midiPitch != state.midiPitch) {
                        if (state.midiPitch >= 0) {
                            core::ScheduledMidiEvent offEv;
                            offEv.type = core::ScheduledMidiEvent::Type::NoteOff;
                            offEv.data1 = static_cast<uint8_t>(state.midiPitch);
                            eng.triggerEvent(offEv);
                        }
                        if (srcState.midiPitch >= 0) {
                            core::ScheduledMidiEvent onEv;
                            onEv.type = core::ScheduledMidiEvent::Type::NoteOn;
                            onEv.data1 = static_cast<uint8_t>(srcState.midiPitch);
                            onEv.data2 = static_cast<uint8_t>(
                                std::clamp(static_cast<int>(srcState.midiVelocity * 127.0f), 1, 127));
                            eng.triggerEvent(onEv);
                        }
                        state.midiPitch = srcState.midiPitch;
                    }
                }
                const float cutMod =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                const float resMod =
                    op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                const float driveMod =
                    op.modPortC >= 0 ? values[static_cast<size_t>(op.modPortC)] : 0.0f;
                values[index] = eng.renderSample(srFloat, cutMod, resMod, driveMod);
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::Granulator: {
                const float inL = op.inPort >= 0 ? values[static_cast<size_t>(op.inPort)] : 0.0f;
                const float inR = op.inPort >= 0 ? valuesRight[static_cast<size_t>(op.inPort)] : inL;
                const float speedMod =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                const float lenMod =
                    op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                const float posMod =
                    op.modPortC >= 0 ? values[static_cast<size_t>(op.modPortC)] : 0.0f;
                float outL = 0.0f, outR = 0.0f;
                state.granulator->processStereoSample(srFloat, inL, inR, outL, outR, speedMod,
                                                      lenMod, posMod);
                values[index] = outL;
                valuesRight[index] = outR;
                break;
            }
            case AudioOpKind::Stutter: {
                const float inL = op.inPort >= 0 ? values[static_cast<size_t>(op.inPort)] : 0.0f;
                const float inR = op.inPort >= 0 ? valuesRight[static_cast<size_t>(op.inPort)] : inL;
                const float trigMod =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                const float speedMod =
                    op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                float outL = 0.0f, outR = 0.0f;
                state.stutter->processStereoSample(srFloat, bpm, beat, inL, inR, outL, outR,
                                                   trigMod, speedMod);
                values[index] = outL;
                valuesRight[index] = outR;
                break;
            }
            case AudioOpKind::Reverb: {
                const float inL = op.inPort >= 0 ? values[static_cast<size_t>(op.inPort)] : 0.0f;
                const float inR = op.inPort >= 0 ? valuesRight[static_cast<size_t>(op.inPort)] : inL;
                const float roomMod =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                const float wetMod =
                    op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                float outL = 0.0f, outR = 0.0f;
                state.freeverb->processStereoSample(inL, inR, outL, outR, roomMod, wetMod);
                values[index] = outL;
                valuesRight[index] = outR;
                break;
            }
            case AudioOpKind::MultitapDelay: {
                const float inL = op.inPort >= 0 ? values[static_cast<size_t>(op.inPort)] : 0.0f;
                const float inR = op.inPort >= 0 ? valuesRight[static_cast<size_t>(op.inPort)] : inL;
                const float timeMod =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                const float fbMod =
                    op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                float outL = 0.0f, outR = 0.0f;
                state.multitapDelay->processStereoSample(srFloat, bpm, inL, inR, outL, outR,
                                                         timeMod, fbMod);
                values[index] = outL;
                valuesRight[index] = outR;
                break;
            }
            case AudioOpKind::Pumper: {
                const float inL = op.inPort >= 0 ? values[static_cast<size_t>(op.inPort)] : 0.0f;
                const float inR = op.inPort >= 0 ? valuesRight[static_cast<size_t>(op.inPort)] : inL;
                const float amtMod =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                float outL = 0.0f, outR = 0.0f;
                state.pumper->processStereoSample(beat, inL, inR, outL, outR, amtMod);
                values[index] = outL;
                valuesRight[index] = outR;
                break;
            }
            case AudioOpKind::Metallic: {
                core::MetallicResonatorEngine& eng = *state.metallic;
                if (op.inPort >= 0 && static_cast<size_t>(op.inPort) < states.size()) {
                    const AudioNodeState& srcState = states[static_cast<size_t>(op.inPort)];
                    if (op.p3 > 0.5f) {
                        while (state.midiEventCursor < srcState.midiBlockEventCount &&
                               srcState.midiBlockEvents[state.midiEventCursor].sample_offset <= i) {
                            eng.triggerEvent(srcState.midiBlockEvents[state.midiEventCursor].event);
                            ++state.midiEventCursor;
                        }
                    } else if (srcState.midiPitch != state.midiPitch) {
                        if (srcState.midiPitch >= 0) {
                            core::ScheduledMidiEvent onEv;
                            onEv.type = core::ScheduledMidiEvent::Type::NoteOn;
                            onEv.data1 = static_cast<uint8_t>(srcState.midiPitch);
                            onEv.data2 = static_cast<uint8_t>(
                                std::clamp(static_cast<int>(srcState.midiVelocity * 127.0f), 1, 127));
                            eng.triggerEvent(onEv);
                        }
                        state.midiPitch = srcState.midiPitch;
                    }
                }
                const float decMod =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                const float hardMod =
                    op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                const float inhMod =
                    op.modPortC >= 0 ? values[static_cast<size_t>(op.modPortC)] : 0.0f;
                values[index] = eng.renderSample(srFloat, decMod, hardMod, inhMod);
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::Wavetable: {
                core::WavetableSynthEngine& eng = *state.wavetable;
                if (op.inPort >= 0 && static_cast<size_t>(op.inPort) < states.size()) {
                    const AudioNodeState& srcState = states[static_cast<size_t>(op.inPort)];
                    if (op.p3 > 0.5f) {
                        while (state.midiEventCursor < srcState.midiBlockEventCount &&
                               srcState.midiBlockEvents[state.midiEventCursor].sample_offset <= i) {
                            eng.triggerEvent(srcState.midiBlockEvents[state.midiEventCursor].event);
                            ++state.midiEventCursor;
                        }
                    } else if (srcState.midiPitch != state.midiPitch) {
                        if (state.midiPitch >= 0) {
                            core::ScheduledMidiEvent offEv;
                            offEv.type = core::ScheduledMidiEvent::Type::NoteOff;
                            offEv.data1 = static_cast<uint8_t>(state.midiPitch);
                            eng.triggerEvent(offEv);
                        }
                        if (srcState.midiPitch >= 0) {
                            core::ScheduledMidiEvent onEv;
                            onEv.type = core::ScheduledMidiEvent::Type::NoteOn;
                            onEv.data1 = static_cast<uint8_t>(srcState.midiPitch);
                            onEv.data2 = static_cast<uint8_t>(
                                std::clamp(static_cast<int>(srcState.midiVelocity * 127.0f), 1, 127));
                            eng.triggerEvent(onEv);
                        }
                        state.midiPitch = srcState.midiPitch;
                    }
                }
                const float posMod =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                const float warpMod =
                    op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                const float cutMod =
                    op.modPortC >= 0 ? values[static_cast<size_t>(op.modPortC)] : 0.0f;
                values[index] = eng.renderSample(srFloat, posMod, warpMod, cutMod);
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::TransientShaper: {
                const float inL = op.inPort >= 0 ? values[static_cast<size_t>(op.inPort)] : 0.0f;
                const float inR = op.inPort >= 0 ? valuesRight[static_cast<size_t>(op.inPort)] : inL;
                const float attMod =
                    op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                const float susMod =
                    op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                float outL = 0.0f, outR = 0.0f;
                state.transientShaper->processStereoSample(srFloat, inL, inR, outL, outR, attMod,
                                                           susMod);
                values[index] = outL;
                valuesRight[index] = outR;
                break;
            }
            case AudioOpKind::AudioAnalyze: {
                const float inL = op.inPort >= 0 ? values[static_cast<size_t>(op.inPort)] : 0.0f;
                const float inR = op.inPort >= 0 ? valuesRight[static_cast<size_t>(op.inPort)] : inL;
                values[index] = state.audioAnalyze->processSample(srFloat, inL, inR);
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::Lfo: {
                state.phase += static_cast<double>(op.p0) * invSampleRate;
                state.phase -= std::floor(state.phase);
                values[index] = waveformKind(op.wave, state.phase) * op.p1;
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::Envelope: {
                const double interval = static_cast<double>(op.p0);
                const int trigger = static_cast<int>(std::floor(beat / interval));
                if (trigger != state.lastTrigger) {
                    state.lastTrigger = trigger;
                    state.envelopeTime = 0.0;
                }
                state.envelopeTime += dt;
                const float attack = op.p1;
                const float decay = op.p2;
                const float sustain = op.p3;
                const double t = state.envelopeTime;
                if (t < attack)
                    state.envelope = static_cast<float>(t / attack);
                else if (t < attack + decay) {
                    const float u = static_cast<float>((t - attack) / decay);
                    state.envelope = 1.0f + (sustain - 1.0f) * u;
                } else {
                    state.envelope = sustain;
                }
                values[index] = state.envelope;
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::Oscillator: {
                float freq = op.p0;
                const float freqMod = op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                freq *= clamp(1.0f + freqMod, 0.05f, 8.0f);
                freq = clamp(freq, 10.0f, 12000.0f);
                float gain = op.p1;
                const float gainMod = op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 1.0f;
                gain *= clamp(gainMod, 0.0f, 1.0f);
                state.phase += static_cast<double>(freq) * invSampleRate;
                state.phase -= std::floor(state.phase);
                values[index] = waveformKind(op.wave, state.phase) * gain;
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::AudioNoise: {
                state.rng ^= state.rng << 13;
                state.rng ^= state.rng >> 17;
                state.rng ^= state.rng << 5;
                const float n = static_cast<float>(state.rng & 0xFFFF) / 32768.0f - 1.0f;
                values[index] = n * op.p0;
                valuesRight[index] = values[index];
                break;
            }
            case AudioOpKind::Filter: {
                const float inputL = op.inPort >= 0 ? values[static_cast<size_t>(op.inPort)] : 0.0f;
                const float inputR = op.inPort >= 0 ? valuesRight[static_cast<size_t>(op.inPort)] : 0.0f;
                float cutoff = op.p0;
                const float cutMod = op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
                cutoff *= clamp(1.0f + cutMod, 0.05f, 8.0f);
                cutoff = clamp(cutoff, 20.0f, maxCutoff);
                const float alpha = 1.0f - std::exp(-2.0f * 3.14159265f * cutoff * dt);
                state.filter += (inputL - state.filter) * alpha;
                state.filterRight += (inputR - state.filterRight) * alpha;
                values[index] = state.filter;
                valuesRight[index] = state.filterRight;
                break;
            }
            case AudioOpKind::Gain: {
                const float inputL = op.inPort >= 0 ? values[static_cast<size_t>(op.inPort)] : 0.0f;
                const float inputR = op.inPort >= 0 ? valuesRight[static_cast<size_t>(op.inPort)] : 0.0f;
                const float gainMod = op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 1.0f;
                const float gain = op.p0 * clamp(gainMod, 0.0f, 1.0f);
                values[index] = inputL * gain;
                valuesRight[index] = inputR * gain;
                break;
            }
            case AudioOpKind::AudioOutput: {
                const float inputL = op.inPort >= 0 ? values[static_cast<size_t>(op.inPort)] : 0.0f;
                const float inputR = op.inPort >= 0 ? valuesRight[static_cast<size_t>(op.inPort)] : inputL;
                const float gainMod = op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 1.0f;
                const float panMod = op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
                const float gain = op.p0 * clamp(gainMod, 0.0f, 1.0f);
                const float pan = clamp(op.p1 + panMod, -1.0f, 1.0f);
                const float valueL = inputL * gain;
                const float valueR = inputR * gain;
                mix.left += valueL * (pan > 0.0f ? 1.0f - pan : 1.0f);
                mix.right += valueR * (pan < 0.0f ? 1.0f + pan : 1.0f);
                values[index] = valueL;
                valuesRight[index] = valueR;
                break;
            }
            }

            const float absPeak = std::max(std::fabs(values[index]), std::fabs(valuesRight[index]));
            if (absPeak > blockPeaks[index]) blockPeaks[index] = absPeak;
        }

        const float outL = std::clamp(mix.left, -1.0f, 1.0f);
        const float outR = std::clamp(mix.right, -1.0f, 1.0f);
        left[i] = outL;
        right[i] = outR;
        const float mAbs = std::max(std::fabs(outL), std::fabs(outR));
        if (mAbs > masterPeak) masterPeak = mAbs;
        masterSumSq += 0.5 * (static_cast<double>(outL) * outL + static_cast<double>(outR) * outR);

        time += rate * invSampleRate;
        curBeat += beatStep;
    }

    // Publish lock-free telemetry snapshot once per 1024-sample block (~47 Hz) for zero-cost
    // visual reactivity on the OBS video thread.
    if (telemetry) {
        const size_t stride =
            std::max<size_t>(1, left.size() / LiveAudioTelemetry::kWaveSamples);
        for (size_t w = 0; w < LiveAudioTelemetry::kWaveSamples; ++w) {
            const size_t si = std::min(w * stride, left.size() - 1);
            telemetry->waveLeft[w].store(left[si], std::memory_order_relaxed);
            telemetry->waveRight[w].store(right[si], std::memory_order_relaxed);
        }
        const float rms = left.empty()
                              ? 0.0f
                              : static_cast<float>(std::sqrt(masterSumSq / left.size()));
        telemetry->masterPeak.store(masterPeak, std::memory_order_relaxed);
        telemetry->masterRms.store(rms, std::memory_order_relaxed);

        for (const PreparedAudioOp& op : plan.ops) {
            const size_t idx = op.index;
            if (idx >= LiveAudioTelemetry::kMaxNodes) continue;
            AudioNodeState& st = states[idx];
            st.visualPulse = std::max(blockPeaks[idx], st.visualPulse * 0.85f);
            float modVal = st.visualPulse;
            switch (op.kind) {
            case AudioOpKind::Lfo:
            case AudioOpKind::Envelope:
            case AudioOpKind::AudioAnalyze:
                modVal = values[idx];
                break;
            case AudioOpKind::Sequencer:
            case AudioOpKind::DrumSequencer:
            case AudioOpKind::EuclideanSequencer:
            case AudioOpKind::M185Sequencer:
                modVal = std::clamp(std::max(st.seqModOut, st.visualPulse), 0.0f, 1.0f);
                break;
            case AudioOpKind::Bassline:
                modVal = nodes::basslineTelemetry(st, st.visualPulse);
                break;
            case AudioOpKind::Synth:
                modVal = st.polySynth ? st.polySynth->lastEnvelope() : st.visualPulse;
                break;
            case AudioOpKind::DrumSynth:
                modVal = st.drumSynth ? st.drumSynth->lastEnvelope() : st.visualPulse;
                break;
            case AudioOpKind::DrumPlayer:
                modVal = st.drumPlayer ? st.drumPlayer->lastEnvelope() : st.visualPulse;
                break;
            case AudioOpKind::KarplusStrong:
                modVal = st.karplusStrong ? st.karplusStrong->lastEnvelope() : st.visualPulse;
                break;
            case AudioOpKind::ModelD:
                modVal = st.modelDSynth ? st.modelDSynth->lastEnvelope() : st.visualPulse;
                break;
            case AudioOpKind::Granulator:
                modVal = st.granulator ? st.granulator->lastEnvelope() : st.visualPulse;
                break;
            case AudioOpKind::Stutter:
                modVal = st.stutter ? std::max(st.stutter->lastEnvelope(), st.visualPulse)
                                    : st.visualPulse;
                break;
            case AudioOpKind::Pumper:
                modVal = st.pumper ? st.pumper->evaluateAtBeat(endBeat) : st.visualPulse;
                break;
            case AudioOpKind::Metallic:
                modVal = st.metallic ? st.metallic->lastEnvelope() : st.visualPulse;
                break;
            case AudioOpKind::Wavetable:
                modVal = st.wavetable ? st.wavetable->lastEnvelope() : st.visualPulse;
                break;
            default:
                modVal = std::clamp(st.visualPulse, 0.0f, 1.0f);
                break;
            }
            telemetry->nodeMod[idx].store(modVal, std::memory_order_relaxed);
        }
        telemetry->version.store(graphVersion, std::memory_order_relaxed);
    }
}

} // namespace rona::render
