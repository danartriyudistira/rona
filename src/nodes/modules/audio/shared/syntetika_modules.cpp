#include "nodes/modules/audio/shared/syntetika_modules.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace rona::core {
namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;

uint32_t hashU32(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;
    return x;
}

float hash01(uint32_t seed, uint32_t salt) {
    return static_cast<float>(hashU32(seed ^ (salt * 0x9E3779B9u)) & 0x00FFFFFFu) /
           static_cast<float>(0x01000000u);
}

float paramNum(const json& params, const char* key, float fallback) {
    if (!params.is_object()) return fallback;
    const auto it = params.find(key);
    if (it == params.end() || !it->is_number()) return fallback;
    return it->get<float>();
}

bool paramBool(const json& params, const char* key, bool fallback) {
    if (!params.is_object()) return fallback;
    const auto it = params.find(key);
    if (it == params.end()) return fallback;
    if (it->is_boolean()) return it->get<bool>();
    if (it->is_number()) return it->get<float>() > 0.5f;
    return fallback;
}

std::string paramStr(const json& params, const char* key, const char* fallback) {
    if (!params.is_object()) return fallback;
    const auto it = params.find(key);
    if (it == params.end() || !it->is_string()) return fallback;
    return it->get<std::string>();
}

float midiPitchToHz(float pitch) {
    return 440.0f * std::pow(2.0f, (pitch - 69.0f) / 12.0f);
}

float polyBlep(double t, double dt) {
    if (dt <= 0.0) return 0.0f;
    if (t < dt) {
        const double u = t / dt;
        return static_cast<float>(u + u - u * u - 1.0);
    }
    if (t > 1.0 - dt) {
        const double u = (t - 1.0) / dt;
        return static_cast<float>(u * u + u + u + 1.0);
    }
    return 0.0f;
}

float renderModelDOsc(SynthWave wave, double phase, double dt) {
    const double p = phase - std::floor(phase);
    switch (wave) {
    case SynthWave::Sine:
        return std::sin(static_cast<float>(p) * kTwoPi);
    case SynthWave::Triangle: {
        const float tri =
            static_cast<float>(p < 0.5 ? (p * 4.0 - 1.0) : (3.0 - p * 4.0));
        return tri;
    }
    case SynthWave::Square: {
        float sq = p < 0.5 ? 1.0f : -1.0f;
        sq += polyBlep(p, dt);
        sq -= polyBlep(std::fmod(p + 0.5, 1.0), dt);
        return sq;
    }
    case SynthWave::Saw:
    default: {
        float saw = static_cast<float>(2.0 * p - 1.0);
        saw -= polyBlep(p, dt);
        return saw;
    }
    }
}

SynthWave parseWave(const std::string& s) {
    if (s == "square") return SynthWave::Square;
    if (s == "triangle") return SynthWave::Triangle;
    if (s == "sine") return SynthWave::Sine;
    return SynthWave::Saw;
}

} // namespace

// ============================================================================
// 1A. EuclideanSequencerEngine
// ============================================================================

EuclideanSequencerConfig::EuclideanSequencerConfig() {
    // Matches defaultStates[0] in Syntetika-Studio EuclideanSequencer.cpp lines 591-595
    static constexpr int kDefaultState0[4][3] = {
        {4, 4, 0},
        {12, 2, 3},
        {8, 4, 1},
        {10, 2, 2},
    };
    for (int i = 0; i < kNumEuclideanRings; ++i) {
        rings[static_cast<size_t>(i)].steps = kDefaultState0[i][0];
        rings[static_cast<size_t>(i)].onsets = kDefaultState0[i][1];
        rings[static_cast<size_t>(i)].rotation = kDefaultState0[i][2];
        rings[static_cast<size_t>(i)].offset = 0.0f;
        rings[static_cast<size_t>(i)].pitch = i; // Maps directly to DrumPlayer pads 0..3
    }
}

EuclideanSequencerEngine::EuclideanSequencerEngine() { rebuildRings(); }

std::string EuclideanSequencerEngine::getEuclideanRhythm(int pulses, int steps, int rotation) {
    // Exact port of EuclideanSequencerRing::GetEuclideanRhythm (Syntetika-Studio lines 955-1009)
    const int safeSteps = std::clamp(steps, 0, kEuclideanMaxSteps);
    const int safePulses = std::clamp(pulses, 0, safeSteps);
    std::vector<char> rhythm(static_cast<size_t>(safeSteps), '0');
    if (safePulses == 0 || safeSteps == 0) {
        return std::string(rhythm.begin(), rhythm.end());
    }

    int bucket = 0;
    bool hasPulse = false;
    for (int i = 0; i < safeSteps; ++i) {
        bucket += safePulses;
        if (bucket >= safeSteps) {
            bucket -= safeSteps;
            rhythm[static_cast<size_t>(i)] = '1';
            hasPulse = true;
        }
    }

    while (hasPulse && rhythm[0] != '1') {
        std::rotate(rhythm.begin(), rhythm.begin() + 1, rhythm.end());
    }

    if (rotation >= 0) {
        for (int i = 0; i < rotation; ++i) {
            std::rotate(rhythm.begin(), rhythm.begin() + 1, rhythm.end());
        }
    } else {
        for (int i = 0; i < -rotation; ++i) {
            std::rotate(rhythm.rbegin(), rhythm.rbegin() + 1, rhythm.rend());
        }
    }
    return std::string(rhythm.begin(), rhythm.end());
}

void EuclideanSequencerEngine::applyInitialState(int state) {
    // Matches EuclideanSequencerRing::InitialState(int state) in Syntetika-Studio lines 587-622
    static constexpr int kDefaultStates[4][4][3] = {
        {{4, 4, 0}, {12, 2, 3}, {8, 4, 1}, {10, 2, 2}},
        {{16, 4, 1}, {8, 6, 0}, {16, 2, 3}, {8, 2, 5}},
        {{16, 6, 0}, {16, 7, 3}, {8, 4, 1}, {10, 2, 2}},
        {{20, 4, 0}, {11, 3, 2}, {16, 2, -2}, {17, 2, -1}},
    };
    const int s = std::clamp(state, 0, 3);
    config_.preset_state = s;
    for (int r = 0; r < kNumEuclideanRings; ++r) {
        config_.rings[static_cast<size_t>(r)].steps = kDefaultStates[s][r][0];
        config_.rings[static_cast<size_t>(r)].onsets = kDefaultStates[s][r][1];
        config_.rings[static_cast<size_t>(r)].rotation = kDefaultStates[s][r][2];
    }
    rebuildRings();
}

void EuclideanSequencerEngine::randomize(uint32_t seed) {
    for (int r = 0; r < kNumEuclideanRings; ++r) {
        const uint32_t s = seed * 1013u + static_cast<uint32_t>(r * 271);
        const int steps = 4 + static_cast<int>(hash01(s, 1u) * 20.0f);
        const int maxOnsets = std::max(1, std::min(12, steps));
        const int onsets = 1 + static_cast<int>(hash01(s, 2u) * static_cast<float>(maxOnsets));
        const int rot = static_cast<int>(hash01(s, 3u) * static_cast<float>(std::min(8, steps)));
        config_.rings[static_cast<size_t>(r)].steps = steps;
        config_.rings[static_cast<size_t>(r)].onsets = onsets;
        config_.rings[static_cast<size_t>(r)].rotation = rot;
    }
    rebuildRings();
}

void EuclideanSequencerEngine::rebuildRings() {
    for (int r = 0; r < kNumEuclideanRings; ++r) {
        ring_steps_[static_cast<size_t>(r)].fill(0.0f);
        const EuclideanRingConfig& rc = config_.rings[static_cast<size_t>(r)];
        const int len = std::clamp(rc.steps, 0, kEuclideanMaxSteps);
        const int ons = std::clamp(rc.onsets, 0, len);
        if (len == 0 || ons == 0) continue;
        const std::string euclid = getEuclideanRhythm(ons, len, rc.rotation);
        for (int i = 0; i < len && i < static_cast<int>(euclid.size()); ++i) {
            ring_steps_[static_cast<size_t>(r)][static_cast<size_t>(i)] =
                (euclid[static_cast<size_t>(i)] == '1') ? 0.85f : 0.0f;
        }
    }
}

void EuclideanSequencerEngine::configure(const EuclideanSequencerConfig& cfg) {
    config_ = cfg;
    rebuildRings();
}

float EuclideanSequencerEngine::ringStepValue(int ringIdx, int stepIdx) const {
    if (ringIdx < 0 || ringIdx >= kNumEuclideanRings || stepIdx < 0 ||
        stepIdx >= kEuclideanMaxSteps) {
        return 0.0f;
    }
    return ring_steps_[static_cast<size_t>(ringIdx)][static_cast<size_t>(stepIdx)];
}

void EuclideanSequencerEngine::evaluateTickRange(uint64_t startTick, uint64_t endTick, uint32_t ppq,
                                                 std::vector<ScheduledMidiEvent>& outMidi,
                                                 float& outModLevel) {
    outMidi.clear();
    const uint32_t safePpq = std::max<uint32_t>(24u, ppq);
    if (has_last_tick_ && startTick < last_evaluated_tick_) {
        if (last_evaluated_tick_ - startTick <= 32u) startTick = last_evaluated_tick_;
    }
    has_last_tick_ = true;
    if (endTick > last_evaluated_tick_) last_evaluated_tick_ = endTick;
    if (endTick <= startTick) {
        outModLevel = last_mod_output_;
        return;
    }

    const uint32_t barTicks = safePpq * 4u;

    for (int r = 0; r < kNumEuclideanRings; ++r) {
        const EuclideanRingConfig& rc = config_.rings[static_cast<size_t>(r)];
        const int len = std::clamp(rc.steps, 0, kEuclideanMaxSteps);
        if (len <= 0 || rc.onsets <= 0) continue;

        const double stepTicksF = static_cast<double>(barTicks) / static_cast<double>(len);
        const double offsetTicksF = static_cast<double>(rc.offset) * static_cast<double>(barTicks);
        const int64_t firstIdx = std::max<int64_t>(
            0, static_cast<int64_t>(std::floor((static_cast<double>(startTick) - offsetTicksF) /
                                               stepTicksF)) -
                   1);
        const int64_t lastIdx = static_cast<int64_t>(
            std::ceil((static_cast<double>(endTick) - offsetTicksF) / stepTicksF)) +
            1;

        for (int64_t sIdx = firstIdx; sIdx <= lastIdx; ++sIdx) {
            const double exactTick = static_cast<double>(sIdx) * stepTicksF + offsetTicksF;
            if (exactTick < 0.0) continue;
            const uint64_t triggerTick = static_cast<uint64_t>(std::llround(exactTick));
            if (triggerTick < startTick || triggerTick >= endTick) continue;

            const int stepInRing = static_cast<int>((sIdx % len + len) % len);
            const float val = ringStepValue(r, stepInRing);
            if (val <= 0.01f) continue;

            const uint8_t vel = static_cast<uint8_t>(
                std::clamp<int>(static_cast<int>(std::lround(val * 127.0f)), 1, 127));
            const uint8_t pitch = static_cast<uint8_t>(std::clamp(rc.pitch, 0, 127));

            ScheduledMidiEvent onEv;
            onEv.execute_tick = triggerTick;
            onEv.type = ScheduledMidiEvent::Type::NoteOn;
            onEv.channel = 0;
            onEv.data1 = pitch;
            onEv.data2 = vel;
            onEv.voice_id = static_cast<uint16_t>(r * 64 + stepInRing);
            outMidi.push_back(onEv);

            const uint32_t gateTicks =
                config_.play_short_notes
                    ? (barTicks / 16u)
                    : std::max<uint32_t>(12u, static_cast<uint32_t>(stepTicksF * 0.75));
            ScheduledMidiEvent offEv = onEv;
            offEv.execute_tick = triggerTick + gateTicks;
            offEv.type = ScheduledMidiEvent::Type::NoteOff;
            offEv.data2 = 0;
            outMidi.push_back(offEv);

            last_mod_output_ = std::max(last_mod_output_ * 0.7f, val);
        }
    }

    std::sort(outMidi.begin(), outMidi.end(),
              [](const ScheduledMidiEvent& a, const ScheduledMidiEvent& b) {
                  return a.execute_tick < b.execute_tick;
              });
    outModLevel = last_mod_output_;
}

EuclideanSequencerConfig euclideanSequencerConfigFromJson(const json& params) {
    EuclideanSequencerConfig cfg;
    cfg.play_short_notes = paramBool(params, "short_notes", false);
    cfg.seed = static_cast<uint32_t>(
        std::clamp(static_cast<int>(std::lround(paramNum(params, "seed", 1.0f))), 1, 9999));

    for (int r = 0; r < kNumEuclideanRings; ++r) {
        char kSteps[16]{}, kOnsets[16]{}, kRot[16]{}, kOff[16]{}, kNote[16]{};
        std::snprintf(kSteps, sizeof(kSteps), "steps%d", r);
        std::snprintf(kOnsets, sizeof(kOnsets), "onsets%d", r);
        std::snprintf(kRot, sizeof(kRot), "rotation%d", r);
        std::snprintf(kOff, sizeof(kOff), "offset%d", r);
        std::snprintf(kNote, sizeof(kNote), "note%d", r);

        EuclideanRingConfig& rc = cfg.rings[static_cast<size_t>(r)];
        rc.steps = std::clamp(
            static_cast<int>(std::lround(paramNum(params, kSteps, static_cast<float>(rc.steps)))),
            0, kEuclideanMaxSteps);
        rc.onsets = std::clamp(
            static_cast<int>(std::lround(paramNum(params, kOnsets, static_cast<float>(rc.onsets)))),
            0, rc.steps);
        rc.rotation = std::clamp(
            static_cast<int>(std::lround(paramNum(params, kRot, static_cast<float>(rc.rotation)))),
            -16, 16);
        rc.offset = std::clamp(paramNum(params, kOff, rc.offset), -0.25f, 0.25f);
        rc.pitch = std::clamp(
            static_cast<int>(std::lround(paramNum(params, kNote, static_cast<float>(rc.pitch)))),
            0, 127);
    }
    return cfg;
}

// ============================================================================
// 1B. M185SequencerEngine
// ============================================================================

M185SequencerConfig::M185SequencerConfig() {
    static constexpr int kDefaultNotes[kNumM185Steps] = {48, 51, 55, 58, 60, 58, 55, 51};
    static constexpr int kDefaultPulses[kNumM185Steps] = {2, 2, 3, 1, 2, 2, 3, 1};
    static constexpr M185GateType kDefaultGates[kNumM185Steps] = {
        M185GateType::Hold,   M185GateType::Repeat, M185GateType::Hold, M185GateType::Once,
        M185GateType::Repeat, M185GateType::Once,   M185GateType::Hold, M185GateType::Rest,
    };
    for (int i = 0; i < kNumM185Steps; ++i) {
        steps[static_cast<size_t>(i)].pitch = kDefaultNotes[i];
        steps[static_cast<size_t>(i)].pulse_count = kDefaultPulses[i];
        steps[static_cast<size_t>(i)].gate = kDefaultGates[i];
    }
}

M185SequencerEngine::M185SequencerEngine() {
    applyPreset("acid_303", 1u);
}

int M185SequencerEngine::totalPulses() const {
    int sum = 0;
    for (const M185Step& s : config_.steps) {
        sum += std::clamp(s.pulse_count, 0, 8);
    }
    return std::max(1, sum);
}

void M185SequencerEngine::applyPreset(const std::string& presetName, uint32_t seed) {
    const uint8_t basePitch =
        static_cast<uint8_t>(std::clamp(config_.octave * 12 + config_.root_note, 12, 96));

    for (int i = 0; i < kNumM185Steps; ++i) {
        M185Step& st = config_.steps[static_cast<size_t>(i)];
        const float rPitch = hash01(seed * 193u + static_cast<uint32_t>(i * 29), 1u);
        const float rGate = hash01(seed * 193u + static_cast<uint32_t>(i * 29), 2u);

        if (presetName == "berlin_arp") {
            static constexpr int kPulses[8] = {2, 2, 2, 2, 3, 1, 2, 2};
            st.pulse_count = kPulses[i];
            st.gate = (i % 3 == 0) ? M185GateType::Hold : M185GateType::Repeat;
        } else if (presetName == "gamelan_balungan") {
            static constexpr int kPulses[8] = {2, 2, 4, 2, 2, 2, 1, 1};
            st.pulse_count = kPulses[i];
            st.gate = (i == 2 || i == 6) ? M185GateType::Hold : M185GateType::Once;
        } else if (presetName == "poly_odd") {
            static constexpr int kPulses[8] = {3, 2, 2, 3, 1, 2, 1, 1};
            st.pulse_count = kPulses[i];
            st.gate = (rGate < 0.35f)   ? M185GateType::Hold
                      : (rGate < 0.75f) ? M185GateType::Repeat
                      : (rGate < 0.92f) ? M185GateType::Once
                                        : M185GateType::Rest;
        } else {
            // Default: "acid_303"
            static constexpr int kPulses[8] = {3, 1, 2, 2, 3, 1, 2, 2};
            static constexpr M185GateType kGates[8] = {
                M185GateType::Hold,   M185GateType::Once, M185GateType::Repeat, M185GateType::Hold,
                M185GateType::Repeat, M185GateType::Rest, M185GateType::Hold,   M185GateType::Repeat};
            st.pulse_count = kPulses[i];
            st.gate = kGates[i];
        }

        const SequencerScale effScale =
            (presetName == "gamelan_balungan") ? SequencerScale::Pelog : config_.scale;
        st.pitch = quantizePitchToScale(
            rPitch, basePitch, static_cast<uint8_t>(std::min(120, basePitch + 24)),
            static_cast<uint8_t>(config_.root_note), effScale, 0x0FFFu);
    }
}

void M185SequencerEngine::configure(const M185SequencerConfig& cfg) {
    config_ = cfg;
    if (!config_.has_custom_steps) {
        applyPreset(config_.preset, config_.seed);
    }
}

int M185SequencerEngine::activeStageIndex(double beat) const {
    const int stepsPerBar = stepsPerStandardMeasure(config_.interval);
    const int tot = totalPulses();
    const int pulsePos =
        static_cast<int>(std::floor(std::max(0.0, beat) * (stepsPerBar / 4.0))) % tot;
    int rem = pulsePos;
    for (int i = 0; i < kNumM185Steps; ++i) {
        const int pc = std::clamp(config_.steps[static_cast<size_t>(i)].pulse_count, 0, 8);
        if (rem < pc) return i;
        rem -= pc;
    }
    return 0;
}

void M185SequencerEngine::evaluateTickRange(uint64_t startTick, uint64_t endTick, uint32_t ppq,
                                            std::vector<ScheduledMidiEvent>& outMidi,
                                            int& outStageIdx, float& outModLevel) {
    outMidi.clear();
    const uint32_t safePpq = std::max<uint32_t>(24u, ppq);
    if (has_last_tick_ && startTick < last_evaluated_tick_) {
        if (last_evaluated_tick_ - startTick <= 32u) startTick = last_evaluated_tick_;
    }
    has_last_tick_ = true;
    if (endTick > last_evaluated_tick_) last_evaluated_tick_ = endTick;
    if (endTick <= startTick) {
        outStageIdx = 0;
        outModLevel = last_mod_output_;
        return;
    }

    const int stepsPerBar = stepsPerStandardMeasure(config_.interval);
    const uint32_t barTicks = safePpq * 4u;
    const uint32_t pulseTicks =
        std::max<uint32_t>(1u, barTicks / static_cast<uint32_t>(stepsPerBar));
    const int totPulses = totalPulses();

    const uint64_t firstPulse = (startTick > pulseTicks) ? ((startTick - pulseTicks) / pulseTicks) : 0u;
    const uint64_t lastPulse = (endTick / pulseTicks) + 1u;

    for (uint64_t pGlobal = firstPulse; pGlobal <= lastPulse; ++pGlobal) {
        const uint64_t onTick = pGlobal * pulseTicks;
        if (onTick < startTick || onTick >= endTick) continue;

        const int cyclePulse = static_cast<int>(pGlobal % static_cast<uint64_t>(totPulses));
        int rem = cyclePulse;
        int stageIdx = 0;
        int stagePulseIdx = 0;
        for (int i = 0; i < kNumM185Steps; ++i) {
            const int pc = std::clamp(config_.steps[static_cast<size_t>(i)].pulse_count, 0, 8);
            if (rem < pc) {
                stageIdx = i;
                stagePulseIdx = rem;
                break;
            }
            rem -= pc;
        }
        outStageIdx = stageIdx;
        const M185Step& st = config_.steps[static_cast<size_t>(stageIdx)];
        if (st.pulse_count <= 0 || st.gate == M185GateType::Rest) continue;

        // Matches M185Sequencer::StepBy gate modes (Syntetika-Studio lines 156-179)
        const bool playNote =
            (stagePulseIdx == 0 &&
             (st.gate == M185GateType::Once || st.gate == M185GateType::Hold)) ||
            st.gate == M185GateType::Repeat;
        if (!playNote) continue;

        const uint32_t durPulses =
            (st.gate == M185GateType::Hold) ? static_cast<uint32_t>(st.pulse_count) : 1u;
        const uint32_t gateTicks =
            std::max<uint32_t>(8u, (durPulses * pulseTicks * 82u) / 100u);

        ScheduledMidiEvent onEv;
        onEv.execute_tick = onTick;
        onEv.type = ScheduledMidiEvent::Type::NoteOn;
        onEv.channel = 0;
        onEv.data1 = static_cast<uint8_t>(std::clamp(st.pitch, 0, 127));
        onEv.data2 = (stagePulseIdx == 0) ? 112 : 90;
        onEv.voice_id = static_cast<uint16_t>(stageIdx * 16 + stagePulseIdx);
        outMidi.push_back(onEv);

        ScheduledMidiEvent offEv = onEv;
        offEv.execute_tick = onTick + gateTicks;
        offEv.type = ScheduledMidiEvent::Type::NoteOff;
        offEv.data2 = 0;
        outMidi.push_back(offEv);

        last_mod_output_ =
            std::clamp(static_cast<float>(st.pitch - 36) / 48.0f, 0.1f, 1.0f);
    }

    std::sort(outMidi.begin(), outMidi.end(),
              [](const ScheduledMidiEvent& a, const ScheduledMidiEvent& b) {
                  return a.execute_tick < b.execute_tick;
              });
    outModLevel = last_mod_output_;
}

M185SequencerConfig m185SequencerConfigFromJson(const json& params, const json& nodeData) {
    M185SequencerConfig cfg;
    cfg.interval = drumStepIntervalFromString(paramStr(params, "interval", "16n"));
    cfg.preset = paramStr(params, "preset", "acid_303");
    cfg.scale = parseSequencerScale(paramStr(params, "scale", "minor"));
    cfg.root_note =
        std::clamp(static_cast<int>(std::lround(paramNum(params, "root_note", 0.0f))), 0, 11);
    cfg.octave =
        std::clamp(static_cast<int>(std::lround(paramNum(params, "octave", 3.0f))), 1, 6);
    cfg.seed = static_cast<uint32_t>(
        std::clamp(static_cast<int>(std::lround(paramNum(params, "seed", 1.0f))), 1, 9999));

    if (nodeData.is_object() && nodeData.contains("m185_steps") &&
        nodeData["m185_steps"].is_array() && cfg.preset == "custom") {
        cfg.has_custom_steps = true;
        const auto& arr = nodeData["m185_steps"];
        for (size_t i = 0; i < arr.size() && i < static_cast<size_t>(kNumM185Steps); ++i) {
            if (!arr[i].is_object()) continue;
            cfg.steps[i].pitch = std::clamp(
                static_cast<int>(std::lround(paramNum(arr[i], "pitch", 48.0f))), 0, 127);
            cfg.steps[i].pulse_count = std::clamp(
                static_cast<int>(std::lround(paramNum(arr[i], "pulses", 2.0f))), 0, 8);
            const int g = std::clamp(
                static_cast<int>(std::lround(paramNum(arr[i], "gate", 0.0f))), 0, 3);
            cfg.steps[i].gate = static_cast<M185GateType>(g);
        }
    }
    return cfg;
}

// ============================================================================
// 2A. KarplusStrongEngine (ported from Syntetika-Studio/Source/KarplusStrongVoice.cpp)
// ============================================================================

KarplusStrongEngine::KarplusStrongEngine() = default;

void KarplusStrongEngine::triggerEvent(const ScheduledMidiEvent& ev) {
    if (ev.type == ScheduledMidiEvent::Type::NoteOn && ev.data2 > 0) {
        size_t chosen = 0;
        double oldestMs = -1.0;
        bool foundIdle = false;
        for (size_t i = 0; i < kMaxVoices; ++i) {
            if (!voices_[i].active) {
                chosen = i;
                foundIdle = true;
                break;
            }
            if (voices_[i].elapsed_ms > oldestMs) {
                oldestMs = voices_[i].elapsed_ms;
                chosen = i;
            }
        }
        Voice& v = voices_[chosen];
        v.active = true;
        v.gate = true;
        v.note = ev.data1;
        v.velocity = std::clamp(static_cast<float>(ev.data2) / 127.0f, 0.05f, 1.0f);
        v.elapsed_ms = 0.0;
        v.stop_elapsed_ms = 0.0;
        v.osc_phase = kPi * 0.5f; // FPI / 2 from KarplusStrongVoice.cpp line 217
        if (foundIdle) {
            v.buffer.fill(0.0f);
            v.filtered_sample = 0.0f;
            v.write_pos = 0;
        }
    } else if (ev.type == ScheduledMidiEvent::Type::NoteOff ||
               (ev.type == ScheduledMidiEvent::Type::NoteOn && ev.data2 == 0)) {
        for (Voice& v : voices_) {
            if (v.active && v.gate && v.note == ev.data1) {
                v.gate = false;
                v.stop_elapsed_ms = 0.0;
            }
        }
    }
}

void KarplusStrongEngine::allNotesOff() {
    for (Voice& v : voices_) {
        v.active = false;
        v.gate = false;
        v.buffer.fill(0.0f);
        v.filtered_sample = 0.0f;
    }
    last_env_ = 0.0f;
}

float KarplusStrongEngine::renderSample(float sampleRate, float audioIn, float feedbackMod,
                                        float filterMod) {
    const float sr = std::max(8000.0f, sampleRate);
    const double dtMs = 1000.0 / static_cast<double>(sr);
    const float effFeedback =
        std::clamp(config_.feedback + feedbackMod * 0.02f, 0.70f, 0.9995f);
    const float effFilter = std::clamp(config_.filter * (1.0f + filterMod * 0.5f), 0.02f, 4.0f);
    const float oscPhaseInc = (config_.exciter_freq * kTwoPi) / sr;

    float mix = 0.0f;
    float peakAbs = 0.0f;

    for (Voice& v : voices_) {
        if (!v.active) continue;
        v.elapsed_ms += dtMs;
        if (!v.gate) v.stop_elapsed_ms += dtMs;

        // 400 ms mute ramp after NoteOff (matches KarplusStrongVoice::Stop line 229)
        const float muteRamp =
            v.gate ? 1.0f : static_cast<float>(std::clamp(1.0 - v.stop_elapsed_ms / 400.0, 0.0, 1.0));
        if (muteRamp <= 0.0001f || v.elapsed_ms > 6000.0) {
            v.active = false;
            continue;
        }

        // Matches KarplusStrongVoice::DoParameterUpdate (lines 201-208):
        // Inverting the feedback halves the resonant frequency, so +12 semitones corrects it!
        float pitch = static_cast<float>(v.note);
        if (config_.invert) pitch += 12.0f;
        const float freq = std::clamp(midiPitchToHz(pitch), 20.0f, sr * 0.45f);
        const float filterRate =
            effFilter * std::pow(freq / 300.0f, std::exp2(config_.pitch_tone));
        const float filterLerp = std::clamp(std::exp2(-filterRate), 0.0f, 1.0f);

        // Exciter 2-stage envelope (attack -> decay, no sustain)
        const double attMs = std::max(0.5, static_cast<double>(config_.exciter_attack_ms));
        const double decMs = std::max(1.0, static_cast<double>(config_.exciter_decay_ms));
        float envVal = 0.0f;
        if (v.elapsed_ms < attMs) {
            envVal = static_cast<float>(v.elapsed_ms / attMs);
        } else if (v.elapsed_ms < attMs + decMs) {
            envVal = static_cast<float>(1.0 - (v.elapsed_ms - attMs) / decMs);
        }
        envVal *= (v.velocity * v.velocity);

        // Exciter waveform + noise mix (lines 100-120 of KarplusStrongVoice.cpp)
        v.osc_phase += oscPhaseInc;
        if (v.osc_phase > kTwoPi) v.osc_phase -= kTwoPi;
        const float oscSample =
            (config_.source_type == KarplusSourceType::Saw)
                ? (v.osc_phase / kPi - 1.0f)
                : std::sin(v.osc_phase);

        rng_ ^= rng_ << 13;
        rng_ ^= rng_ >> 17;
        rng_ ^= rng_ << 5;
        const float noiseSample =
            static_cast<float>(static_cast<int32_t>(rng_)) / 2147483648.0f;

        float pitchBlend = std::clamp((pitch - 40.0f) / 60.0f, 0.0f, 1.0f);
        pitchBlend *= pitchBlend;

        float sample = 0.0f;
        switch (config_.source_type) {
        case KarplusSourceType::Sin:
        case KarplusSourceType::Saw:
            sample = oscSample * (envVal + config_.excitation);
            break;
        case KarplusSourceType::Noise:
            sample = noiseSample * (envVal + config_.excitation);
            break;
        case KarplusSourceType::Input:
            sample = audioIn * (envVal + config_.excitation + 0.35f);
            break;
        case KarplusSourceType::Mix:
        default:
            sample = (noiseSample * pitchBlend + oscSample * (1.0f - pitchBlend)) *
                     (envVal + config_.excitation);
            break;
        }

        // Interpolated delay lookup (lines 122-145 of KarplusStrongVoice.cpp)
        const float samplesAgo = std::clamp(sr / freq, 2.0f, static_cast<float>(kDelayBufferSize - 2));
        const int delayPos = static_cast<int>(samplesAgo);
        const float frac = samplesAgo - static_cast<float>(delayPos);
        const int mask = static_cast<int>(kDelayBufferSize - 1);
        const int idx0 = (v.write_pos - delayPos + static_cast<int>(kDelayBufferSize)) & mask;
        const int idx1 = (v.write_pos - (delayPos + 1) + static_cast<int>(kDelayBufferSize)) & mask;
        const float feedbackSample =
            (1.0f - frac) * v.buffer[static_cast<size_t>(idx0)] +
            frac * v.buffer[static_cast<size_t>(idx1)];

        v.filtered_sample =
            feedbackSample + (v.filtered_sample - feedbackSample) * filterLerp;
        float feedback = v.filtered_sample * std::sqrt(effFeedback) * muteRamp;
        if (config_.invert) feedback = -feedback;

        const float sampleForBuffer = std::clamp(sample + feedback, -4.0f, 4.0f);
        v.buffer[static_cast<size_t>(v.write_pos)] = sampleForBuffer;
        v.write_pos = (v.write_pos + 1) & mask;

        mix += sampleForBuffer;
        peakAbs = std::max(peakAbs, std::fabs(sampleForBuffer));
    }

    last_env_ = std::clamp(peakAbs, 0.0f, 1.0f);
    return std::tanh(mix * 0.65f) * config_.gain;
}

KarplusStrongConfig karplusStrongConfigFromJson(const json& params) {
    KarplusStrongConfig cfg;
    const std::string src = paramStr(params, "source_type", "mix");
    if (src == "sin") cfg.source_type = KarplusSourceType::Sin;
    else if (src == "noise") cfg.source_type = KarplusSourceType::Noise;
    else if (src == "saw") cfg.source_type = KarplusSourceType::Saw;
    else if (src == "input") cfg.source_type = KarplusSourceType::Input;
    else cfg.source_type = KarplusSourceType::Mix;

    cfg.filter = std::clamp(paramNum(params, "filter", 1.0f), 0.05f, 3.0f);
    cfg.feedback = std::clamp(paramNum(params, "feedback", 0.985f), 0.80f, 0.9995f);
    cfg.invert = paramBool(params, "invert", false);
    cfg.exciter_freq = std::clamp(paramNum(params, "exciter_freq", 140.0f), 20.0f, 1000.0f);
    cfg.exciter_attack_ms = std::clamp(paramNum(params, "exciter_attack", 2.0f), 0.5f, 50.0f);
    cfg.exciter_decay_ms = std::clamp(paramNum(params, "exciter_decay", 6.0f), 1.0f, 100.0f);
    cfg.excitation = std::clamp(paramNum(params, "excitation", 0.0f), 0.0f, 0.25f);
    cfg.pitch_tone = std::clamp(paramNum(params, "pitch_tone", 0.0f), -2.0f, 2.0f);
    cfg.gain = std::clamp(paramNum(params, "gain", 0.75f), 0.0f, 1.5f);
    return cfg;
}

// ============================================================================
// 2B. MoogLadderFilter & ModelDSynthEngine
// ============================================================================

void MoogLadderFilter::clear() { stage_.fill(0.0f); }

void MoogLadderFilter::setParams(float cutoffHz, float resonance, float drive, float sampleRate,
                                 LadderFilterMode mode) {
    sample_rate_ = std::max(8000.0f, sampleRate);
    cutoff_ = std::clamp(cutoffHz, 20.0f, sample_rate_ * 0.45f);
    resonance_ = std::clamp(resonance, 0.0f, 0.98f);
    drive_ = std::clamp(drive, 0.0f, 1.0f);
    mode_ = mode;

    // Exact coefficients from Syntetika-Studio/Source/LadderFilter.cpp lines 34-37
    const float fc = std::clamp(cutoff_ / sample_rate_, 0.0f, 0.49f);
    const float wc = 2.0f * kPi * fc;
    g_ = 1.0f - std::exp(-wc);
    g_correct_ = 1.0f / (1.0f - resonance_ * 0.95f + 0.05f);
}

float MoogLadderFilter::process(float in) {
    // Exact 4-pole non-linear ladder from Syntetika-Studio/Source/LadderFilter.cpp lines 40-67
    const float fb = 4.0f * resonance_ * stage_[3];
    float u = std::tanh((in - fb) * (1.0f + drive_ * 4.0f));

    for (int i = 0; i < 4; ++i) {
        u = stage_[static_cast<size_t>(i)] +
            g_ * (std::tanh(u) - stage_[static_cast<size_t>(i)]);
        stage_[static_cast<size_t>(i)] = u;
    }

    float output = stage_[3];
    if (mode_ == LadderFilterMode::Bandpass) {
        output = (stage_[1] - stage_[3]) * 2.0f;
    } else if (mode_ == LadderFilterMode::Highpass) {
        output = std::tanh(in - fb) - stage_[3];
    }
    return std::tanh(output * g_correct_);
}

float ModelDSynthEngine::nextPinkNoise() {
    // Exact Paul Kellet 4-stage pink noise from ModelDVoice::UpdatePinkNoise (lines 29-35)
    rng_ ^= rng_ << 13;
    rng_ ^= rng_ >> 17;
    rng_ ^= rng_ << 5;
    const float white = static_cast<float>(static_cast<int32_t>(rng_)) / 2147483648.0f;
    pink_state_[0] = 0.99886f * pink_state_[0] + white * 0.0555179f;
    pink_state_[1] = 0.99332f * pink_state_[1] + white * 0.0750759f;
    pink_state_[2] = 0.96900f * pink_state_[2] + white * 0.1538520f;
    pink_state_[3] = 0.86650f * pink_state_[3] + white * 0.3104856f;
    const float pink =
        (pink_state_[0] + pink_state_[1] + pink_state_[2] + pink_state_[3] + white * 0.536524f) *
        0.11f;
    return std::clamp(pink, -1.0f, 1.0f);
}

void ModelDSynthEngine::triggerEvent(const ScheduledMidiEvent& ev) {
    if (ev.type == ScheduledMidiEvent::Type::NoteOn && ev.data2 > 0) {
        size_t chosen = 0;
        float lowestEnv = 2.0f;
        for (size_t i = 0; i < kMaxVoices; ++i) {
            if (!voices_[i].active) {
                chosen = i;
                break;
            }
            if (voices_[i].amp_env < lowestEnv) {
                lowestEnv = voices_[i].amp_env;
                chosen = i;
            }
        }
        Voice& v = voices_[chosen];
        if (!v.active) {
            v.filter.clear();
        }
        v.active = true;
        v.gate = true;
        v.note = ev.data1;
        v.velocity = std::clamp(static_cast<float>(ev.data2) / 127.0f, 0.05f, 1.0f);
        v.amp_stage = 1;
        v.filt_stage = 1;
    } else if (ev.type == ScheduledMidiEvent::Type::NoteOff ||
               (ev.type == ScheduledMidiEvent::Type::NoteOn && ev.data2 == 0)) {
        for (Voice& v : voices_) {
            if (v.active && v.gate && v.note == ev.data1) {
                v.gate = false;
                v.amp_stage = 4;
                v.filt_stage = 4;
            }
        }
    }
}

void ModelDSynthEngine::allNotesOff() {
    for (Voice& v : voices_) {
        v.active = false;
        v.gate = false;
        v.amp_env = 0.0f;
        v.filt_env = 0.0f;
        v.filter.clear();
    }
    last_env_ = 0.0f;
}

float ModelDSynthEngine::renderSample(float sampleRate, float cutoffMod, float resoMod,
                                      float driveMod) {
    const float sr = std::max(8000.0f, sampleRate);
    const float dt = 1.0f / sr;
    const float attRate = dt / std::max(0.001f, config_.attack);
    const float decRate = dt / std::max(0.005f, config_.decay);
    const float relRate = dt / std::max(0.005f, config_.release);
    const float pink = (config_.noise_amount > 0.001f) ? nextPinkNoise() : 0.0f;

    float mix = 0.0f;
    float peakEnv = 0.0f;

    for (Voice& v : voices_) {
        if (!v.active) continue;

        // Amp ADSR
        if (v.amp_stage == 1) {
            v.amp_env += attRate;
            if (v.amp_env >= 1.0f) {
                v.amp_env = 1.0f;
                v.amp_stage = 2;
            }
        } else if (v.amp_stage == 2) {
            v.amp_env -= decRate * (1.0f - config_.sustain);
            if (v.amp_env <= config_.sustain) {
                v.amp_env = config_.sustain;
                v.amp_stage = 3;
            }
        } else if (v.amp_stage == 4) {
            v.amp_env -= relRate;
            if (v.amp_env <= 0.0005f) {
                v.amp_env = 0.0f;
                v.active = false;
                v.amp_stage = 0;
                continue;
            }
        }

        // Filter ADSR
        if (v.filt_stage == 1) {
            v.filt_env += attRate;
            if (v.filt_env >= 1.0f) {
                v.filt_env = 1.0f;
                v.filt_stage = 2;
            }
        } else if (v.filt_stage == 2) {
            v.filt_env -= decRate * (1.0f - config_.sustain * 0.5f);
            if (v.filt_env <= config_.sustain * 0.5f) {
                v.filt_env = config_.sustain * 0.5f;
                v.filt_stage = 3;
            }
        } else if (v.filt_stage == 4) {
            v.filt_env = std::max(0.0f, v.filt_env - relRate);
        }

        const float baseFreq = midiPitchToHz(static_cast<float>(v.note));
        const float f1 = baseFreq * std::exp2(static_cast<float>(config_.osc1_oct));
        const float f2 = baseFreq * std::exp2(static_cast<float>(config_.osc2_oct) +
                                              config_.osc2_detune * (1.0f / 1200.0f));
        const float f3 = baseFreq * std::exp2(static_cast<float>(config_.osc3_oct) +
                                              config_.osc3_detune * (1.0f / 1200.0f));

        const double invSr = 1.0 / static_cast<double>(sr);
        const double dt1 = static_cast<double>(f1) * invSr;
        const double dt2 = static_cast<double>(f2) * invSr;
        const double dt3 = static_cast<double>(f3) * invSr;
        v.phase1 += dt1;
        v.phase1 -= std::floor(v.phase1);
        v.phase2 += dt2;
        v.phase2 -= std::floor(v.phase2);
        v.phase3 += dt3;
        v.phase3 -= std::floor(v.phase3);

        float sample = renderModelDOsc(config_.osc1_wave, v.phase1, dt1) * config_.osc1_vol +
                       renderModelDOsc(config_.osc2_wave, v.phase2, dt2) * config_.osc2_vol +
                       renderModelDOsc(config_.osc3_wave, v.phase3, dt3) * config_.osc3_vol +
                       pink * config_.noise_amount * 0.3f;

        // Filter cutoff modulation (combined into single exp2 instead of 3x std::pow)
        const float kbdOffset = (static_cast<float>(v.note) - 60.0f) * config_.kbd_track * 5.0f;
        const float envSemi = v.filt_env * config_.filter_env * 48.0f;
        const float filterFreq =
            config_.cutoff *
            std::exp2(cutoffMod * 2.0f + (kbdOffset + envSemi) * (1.0f / 12.0f));

        const float effReso = std::clamp(config_.resonance + resoMod * 0.35f, 0.0f, 0.96f);
        const float effDrive = std::clamp(config_.filter_drive + driveMod * 0.4f, 0.0f, 1.0f);

        v.filter.setParams(filterFreq, effReso, effDrive, sr, config_.filter_mode);
        const float filtered = v.filter.process(sample * 0.45f);

        const float voiceLevel = v.amp_env * v.velocity;
        peakEnv = std::max(peakEnv, voiceLevel);
        mix += filtered * voiceLevel;
    }

    last_env_ = peakEnv;
    return std::tanh(mix) * config_.gain;
}

ModelDSynthConfig modelDSynthConfigFromJson(const json& params) {
    ModelDSynthConfig cfg;
    cfg.osc1_wave = parseWave(paramStr(params, "osc1_wave", "saw"));
    cfg.osc2_wave = parseWave(paramStr(params, "osc2_wave", "saw"));
    cfg.osc3_wave = parseWave(paramStr(params, "osc3_wave", "square"));
    cfg.osc1_oct = std::clamp(static_cast<int>(std::lround(paramNum(params, "osc1_oct", 0.0f))), -2, 2);
    cfg.osc2_oct = std::clamp(static_cast<int>(std::lround(paramNum(params, "osc2_oct", 0.0f))), -2, 2);
    cfg.osc3_oct = std::clamp(static_cast<int>(std::lround(paramNum(params, "osc3_oct", -1.0f))), -2, 2);
    cfg.osc2_detune = std::clamp(paramNum(params, "osc2_detune", 7.0f), -50.0f, 50.0f);
    cfg.osc3_detune = std::clamp(paramNum(params, "osc3_detune", -9.0f), -50.0f, 50.0f);
    cfg.osc1_vol = std::clamp(paramNum(params, "osc1_vol", 0.85f), 0.0f, 1.0f);
    cfg.osc2_vol = std::clamp(paramNum(params, "osc2_vol", 0.65f), 0.0f, 1.0f);
    cfg.osc3_vol = std::clamp(paramNum(params, "osc3_vol", 0.55f), 0.0f, 1.0f);
    cfg.noise_amount = std::clamp(paramNum(params, "noise", 0.04f), 0.0f, 1.0f);

    const std::string fMode = paramStr(params, "filter_mode", "lowpass");
    if (fMode == "bandpass") cfg.filter_mode = LadderFilterMode::Bandpass;
    else if (fMode == "highpass") cfg.filter_mode = LadderFilterMode::Highpass;
    else cfg.filter_mode = LadderFilterMode::Lowpass;

    cfg.cutoff = std::clamp(paramNum(params, "cutoff", 1600.0f), 20.0f, 12000.0f);
    cfg.resonance = std::clamp(paramNum(params, "resonance", 0.35f), 0.0f, 0.96f);
    cfg.filter_drive = std::clamp(paramNum(params, "filter_drive", 0.25f), 0.0f, 1.0f);
    cfg.filter_env = std::clamp(paramNum(params, "filter_env", 0.60f), 0.0f, 1.0f);
    cfg.kbd_track = std::clamp(paramNum(params, "kbd_track", 0.40f), 0.0f, 1.0f);
    cfg.attack = std::clamp(paramNum(params, "attack", 0.005f), 0.001f, 2.0f);
    cfg.decay = std::clamp(paramNum(params, "decay", 0.24f), 0.01f, 2.0f);
    cfg.sustain = std::clamp(paramNum(params, "sustain", 0.50f), 0.0f, 1.0f);
    cfg.release = std::clamp(paramNum(params, "release", 0.20f), 0.005f, 4.0f);
    cfg.gain = std::clamp(paramNum(params, "gain", 0.65f), 0.0f, 1.5f);
    return cfg;
}

// ============================================================================
// 2C. LiveGranulatorEngine (ported from Syntetika-Studio/Source/Granulator.cpp)
// ============================================================================

LiveGranulatorEngine::LiveGranulatorEngine()
    : buf_left_(kBufferFrames, 0.0f), buf_right_(kBufferFrames, 0.0f) {}

float LiveGranulatorEngine::nextSignedRand() {
    rng_ ^= rng_ << 13;
    rng_ ^= rng_ >> 17;
    rng_ ^= rng_ << 5;
    return static_cast<float>(static_cast<int32_t>(rng_)) / 2147483648.0f;
}

void LiveGranulatorEngine::spawnGrain(double sampleRate, float effLengthMs, float effSpeed,
                                      float effPosRandMs) {
    // Matches Granulator::SpawnGrain in Syntetika-Studio/Source/Granulator.cpp lines 79-110
    const double invSrMs = 1000.0 / sampleRate;
    double offset = static_cast<double>(write_pos_);
    float speedMult = 1.0f + nextSignedRand() * config_.speed_randomize;
    float vol = 1.0f;

    if (config_.octaves) {
        const uint32_t r5 = (rng_ >> 8) % 5u;
        if (r5 == 2u) {
            speedMult *= 1.5f;
            vol = 0.5f;
        } else if (r5 == 3u || r5 == 4u) {
            speedMult *= 0.75f;
        }
    }

    const float maxSpeed = std::max(1.0f, std::fabs(effSpeed * speedMult));
    const double lookbackMs = effLengthMs * maxSpeed + effPosRandMs + 8.0;
    const double lookbackSamples = lookbackMs / invSrMs;
    const double randPosSamples = (nextSignedRand() * 0.5f - 0.5f) * (effPosRandMs / invSrMs);

    offset -= (lookbackSamples - randPosSamples);
    while (offset < 0.0) offset += static_cast<double>(kBufferFrames);
    while (offset >= static_cast<double>(kBufferFrames)) offset -= static_cast<double>(kBufferFrames);

    Grain& g = grains_[next_grain_idx_];
    next_grain_idx_ = (next_grain_idx_ + 1) % kMaxGrains;
    g.active = true;
    g.pos = offset;
    g.speed_mult = speedMult;
    g.start_time_ms = elapsed_ms_;
    g.end_time_ms = elapsed_ms_ + effLengthMs;
    g.inv_duration_ms = 1.0 / std::max(1.0, static_cast<double>(effLengthMs));
    g.vol = vol;
    g.stereo_pan = nextSignedRand() * config_.width;
}

void LiveGranulatorEngine::processStereoSample(float sampleRate, float inL, float inR, float& outL,
                                               float& outR, float speedMod, float lengthMod,
                                               float posMod) {
    const double sr = std::max(8000.0, static_cast<double>(sampleRate));
    const double invSrMs = 1000.0 / sr;

    // If no external audio is connected, feed a warm chord drone into the rolling buffer so
    // Live Granulator can also work standalone as a granular cloud synth!
    float srcL = inL;
    float srcR = inR;
    if (std::fabs(inL) < 1e-6f && std::fabs(inR) < 1e-6f) {
        fallback_osc_phase_ += 110.0 / sr;
        if (fallback_osc_phase_ >= 1.0) fallback_osc_phase_ -= 1.0;
        const float p1 = static_cast<float>(fallback_osc_phase_) * kTwoPi;
        const float chord = (std::sin(p1) * 0.45f + std::sin(p1 * 1.4983f) * 0.30f +
                             std::sin(p1 * 2.0f) * 0.25f) *
                            0.25f;
        srcL = chord;
        srcR = chord;
    }

    if (!config_.freeze) {
        buf_left_[write_pos_] = srcL;
        buf_right_[write_pos_] = srcR;
        write_pos_ = (write_pos_ + 1) % kBufferFrames;
    }

    const float effLengthMs =
        std::clamp(config_.grain_length_ms * (1.0f + lengthMod * 0.5f), 10.0f, 400.0f);
    const float effSpeed = std::clamp(config_.speed + speedMod * 0.5f, -2.0f, 3.0f);
    const float effPosRandMs =
        std::clamp(config_.pos_randomize_ms * (1.0f + std::fabs(posMod)), 0.0f, 500.0f);
    const float overlap = std::clamp(config_.grain_overlap, 1.0f, 16.0f);

    if (elapsed_ms_ + invSrMs >= next_spawn_ms_) {
        const double baseMs = (next_spawn_ms_ < elapsed_ms_ - 500.0) ? elapsed_ms_ : next_spawn_ms_;
        spawnGrain(sr, effLengthMs, effSpeed, effPosRandMs);
        const float spacingJitter =
            1.0f + nextSignedRand() * (config_.spacing_randomize * 0.5f);
        next_spawn_ms_ = baseMs + (effLengthMs / overlap) * std::max(0.15f, spacingJitter);
    }

    float wetL = 0.0f;
    float wetR = 0.0f;
    const int bufSize = static_cast<int>(kBufferFrames);

    for (Grain& g : grains_) {
        if (!g.active) continue;
        if (elapsed_ms_ < g.start_time_ms || elapsed_ms_ > g.end_time_ms) {
            g.active = false;
            continue;
        }
        g.pos += static_cast<double>(g.speed_mult * effSpeed);
        while (g.pos < 0.0) g.pos += static_cast<double>(bufSize);
        while (g.pos >= static_cast<double>(bufSize)) g.pos -= static_cast<double>(bufSize);

        // Exact Hann window from Grain::GetWindow (Granulator.cpp line 142)
        const double phase = (elapsed_ms_ - g.start_time_ms) * g.inv_duration_ms;
        const float window =
            static_cast<float>(0.5 + 0.5 * std::cos(phase * static_cast<double>(kTwoPi) -
                                                    static_cast<double>(kPi)));

        const int pos0 = static_cast<int>(g.pos) % bufSize;
        const int pos1 = (pos0 + 1) % bufSize;
        const float frac = static_cast<float>(g.pos - std::floor(g.pos));
        const float sL = (1.0f - frac) * buf_left_[static_cast<size_t>(pos0)] +
                         frac * buf_left_[static_cast<size_t>(pos1)];
        const float sR = (1.0f - frac) * buf_right_[static_cast<size_t>(pos0)] +
                         frac * buf_right_[static_cast<size_t>(pos1)];

        wetL += sL * window * g.vol * (1.0f + g.stereo_pan);
        wetR += sR * window * g.vol * (1.0f - g.stereo_pan);
    }

    // Overlap gain normalization & 10 Hz DC-blocking highpass (Granulator.cpp lines 73-75)
    if (overlap > 4.0f) {
        const float norm = 1.0f - ((overlap - 4.0f) / 12.0f) * 0.45f;
        wetL *= norm;
        wetR *= norm;
    }
    hp_left_ += (wetL - hp_left_) * 0.002f;
    hp_right_ += (wetR - hp_right_) * 0.002f;
    wetL -= hp_left_;
    wetR -= hp_right_;

    elapsed_ms_ += invSrMs;
    const float mix = std::clamp(config_.dry_wet, 0.0f, 1.0f);
    outL = std::clamp(srcL * (1.0f - mix) + wetL * mix, -1.5f, 1.5f);
    outR = std::clamp(srcR * (1.0f - mix) + wetR * mix, -1.5f, 1.5f);
    last_env_ = std::clamp(std::max(std::fabs(wetL), std::fabs(wetR)), 0.0f, 1.0f);
}

LiveGranulatorConfig liveGranulatorConfigFromJson(const json& params) {
    LiveGranulatorConfig cfg;
    cfg.grain_length_ms = std::clamp(paramNum(params, "grain_length", 65.0f), 10.0f, 400.0f);
    cfg.grain_overlap = std::clamp(paramNum(params, "overlap", 8.0f), 1.0f, 16.0f);
    cfg.speed = std::clamp(paramNum(params, "speed", 1.0f), -2.0f, 3.0f);
    cfg.pos_randomize_ms = std::clamp(paramNum(params, "pos_rnd", 25.0f), 0.0f, 500.0f);
    cfg.speed_randomize = std::clamp(paramNum(params, "speed_rnd", 0.04f), 0.0f, 1.0f);
    cfg.spacing_randomize = std::clamp(paramNum(params, "spacing_rnd", 0.35f), 0.0f, 1.0f);
    cfg.octaves = paramBool(params, "octaves", false);
    cfg.width = std::clamp(paramNum(params, "width", 0.85f), 0.0f, 1.0f);
    cfg.freeze = paramBool(params, "freeze", false);
    cfg.dry_wet = std::clamp(paramNum(params, "wet", 0.75f), 0.0f, 1.0f);
    return cfg;
}

// ============================================================================
// 3A. StutterEngine (ported from Syntetika-Studio/Source/Stutter.cpp)
// ============================================================================

StutterEngine::StutterEngine()
    : record_left_(kBufferFrames, 0.0f),
      record_right_(kBufferFrames, 0.0f),
      stutter_left_(kBufferFrames, 0.0f),
      stutter_right_(kBufferFrames, 0.0f) {}

float StutterEngine::readStutterWithWraparound(int pos, int stutterLen,
                                               const std::vector<float>& buf) const {
    // Matches Stutter::GetStutterSampleWithWraparoundBlend (Stutter.cpp lines 116-134)
    const int safeCap = std::clamp(capture_length_, 1, static_cast<int>(kBufferFrames) - 1);
    const int safePos = std::clamp(pos, 0, safeCap);
    if (stutterLen > kWraparoundBlendSamples * 2 &&
        pos > stutterLen - kWraparoundBlendSamples) {
        const float a =
            static_cast<float>(stutterLen - pos) / static_cast<float>(kWraparoundBlendSamples);
        const int blendPos = std::clamp(pos - stutterLen + safeCap, 0, safeCap);
        return buf[static_cast<size_t>(safePos)] * a +
               buf[static_cast<size_t>(blendPos)] * (1.0f - a);
    }
    return buf[static_cast<size_t>(safePos)];
}

void StutterEngine::processStereoSample(float sampleRate, double bpm, double beat, float inL,
                                        float inR, float& outL, float& outR, float triggerMod,
                                        float speedMod) {
    const float sr = std::max(8000.0f, sampleRate);
    const float dt = 1.0f / sr;
    record_left_[write_pos_] = inL;
    record_right_[write_pos_] = inR;
    write_pos_ = (write_pos_ + 1) % kBufferFrames;

    // Beat-synced auto-stutter check on 8th-note boundaries
    const int beatStep = static_cast<int>(std::floor(std::max(0.0, beat) * 2.0));
    if (beatStep != last_beat_step_) {
        last_beat_step_ = beatStep;
        if (config_.auto_stutter && config_.auto_chance > 0.01f) {
            const float r = hash01(static_cast<uint32_t>(beatStep * 97 + 13), 1u);
            auto_active_ = (r < config_.auto_chance);
        } else {
            auto_active_ = false;
        }
    }

    const bool wantStutter = config_.engage || auto_active_ || (triggerMod > 0.35f);
    if (wantStutter && !stuttering_) {
        // Capture the most recent 1.0 second from record_buffer into stutter_buffer (DoCapture)
        capture_length_ = std::min<int>(static_cast<int>(sr), static_cast<int>(kBufferFrames) - 1);
        for (int i = 0; i <= capture_length_; ++i) {
            const size_t srcIdx =
                (write_pos_ + kBufferFrames - static_cast<size_t>(capture_length_ - i)) %
                kBufferFrames;
            stutter_left_[static_cast<size_t>(i)] = record_left_[srcIdx];
            stutter_right_[static_cast<size_t>(i)] = record_right_[srcIdx];
        }
        stutter_pos_ = 0.0;
        stutter_elapsed_s_ = 0.0;
        stuttering_ = true;
    } else if (!wantStutter && stuttering_) {
        stuttering_ = false;
    }

    // 5 ms blend ramp (STUTTER_START_BLEND_MS = 5 ms in Stutter.h)
    const float blendTarget = stuttering_ ? config_.wet : 0.0f;
    const float rampStep = dt / 0.005f;
    if (blend_ < blendTarget) blend_ = std::min(blendTarget, blend_ + rampStep);
    else if (blend_ > blendTarget) blend_ = std::max(blendTarget, blend_ - rampStep);

    if (blend_ <= 0.0001f) {
        outL = inL;
        outR = inR;
        return;
    }

    const double safeBpm = std::max(20.0, bpm);
    const int stepsPerBar = stepsPerStandardMeasure(config_.interval);
    const double intervalSec = (240.0 / safeBpm) / static_cast<double>(stepsPerBar);
    const int stutterLen = std::clamp(
        config_.free_mode ? static_cast<int>(config_.free_ms * 0.001f * sr)
                          : static_cast<int>(intervalSec * sr),
        64, std::max(64, capture_length_));

    double offset = stutter_pos_;
    while (offset >= static_cast<double>(stutterLen)) offset -= static_cast<double>(stutterLen);
    while (offset < 0.0) offset += static_cast<double>(stutterLen);

    const int pos0 = static_cast<int>(offset);
    const int pos1 = (pos0 + 1) % stutterLen;
    const float a = static_cast<float>(offset - static_cast<double>(pos0));

    const float sL0 = readStutterWithWraparound(pos0, stutterLen, stutter_left_);
    const float sL1 = readStutterWithWraparound(pos1, stutterLen, stutter_left_);
    const float sR0 = readStutterWithWraparound(pos0, stutterLen, stutter_right_);
    const float sR1 = readStutterWithWraparound(pos1, stutterLen, stutter_right_);

    float stutL = (1.0f - a) * sL0 + a * sL1;
    float stutR = (1.0f - a) * sR0 + a * sR1;

    if (config_.fade_stutter) {
        const float normPos = static_cast<float>(offset) / static_cast<float>(stutterLen);
        const float fade = std::max(0.0f, 1.0f - normPos * normPos);
        stutL *= fade;
        stutR *= fade;
    }

    outL = stutL * blend_ + inL * (1.0f - blend_);
    outR = stutR * blend_ + inR * (1.0f - blend_);

    stutter_elapsed_s_ += dt;
    const float speedT = static_cast<float>(std::clamp(stutter_elapsed_s_ / 0.25, 0.0, 1.0));
    const float curSpeed =
        (config_.speed_start + (config_.speed_end - config_.speed_start) * speedT) +
        speedMod * 0.5f;
    stutter_pos_ += static_cast<double>(curSpeed);
    while (stutter_pos_ >= static_cast<double>(stutterLen))
        stutter_pos_ -= static_cast<double>(stutterLen);
    while (stutter_pos_ < 0.0) stutter_pos_ += static_cast<double>(stutterLen);
}

StutterConfig stutterConfigFromJson(const json& params) {
    StutterConfig cfg;
    const std::string iv = paramStr(params, "interval", "16n");
    cfg.free_mode = (iv == "free");
    cfg.interval = drumStepIntervalFromString(cfg.free_mode ? "16n" : iv);
    cfg.free_ms = std::clamp(paramNum(params, "free_ms", 75.0f), 10.0f, 500.0f);
    cfg.engage = paramBool(params, "engage", false);
    cfg.auto_stutter = paramBool(params, "auto_stutter", true);
    cfg.auto_chance = std::clamp(paramNum(params, "chance", 0.35f), 0.0f, 1.0f);
    cfg.speed_start = std::clamp(paramNum(params, "speed_start", 1.0f), -2.0f, 2.0f);
    cfg.speed_end = std::clamp(paramNum(params, "speed_end", 1.0f), -2.0f, 2.0f);
    cfg.fade_stutter = paramBool(params, "fade", false);
    cfg.wet = std::clamp(paramNum(params, "wet", 1.0f), 0.0f, 1.0f);
    return cfg;
}

// ============================================================================
// 3B. FreeverbEngine (ported from Syntetika-Studio/Source/FreeverbEffect.cpp)
// ============================================================================

FreeverbEngine::FreeverbEngine() {
    // Standard Freeverb comb & allpass tunings (44.1/48 kHz) with 23-sample stereo spread
    static constexpr int kCombTuning[kNumCombs] = {1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617};
    static constexpr int kAllpassTuning[kNumAllpasses] = {556, 441, 341, 225};
    static constexpr int kStereoSpread = 23;

    for (int i = 0; i < kNumCombs; ++i) {
        combs_l_[static_cast<size_t>(i)].buffer.assign(
            static_cast<size_t>(kCombTuning[i]), 0.0f);
        combs_r_[static_cast<size_t>(i)].buffer.assign(
            static_cast<size_t>(kCombTuning[i] + kStereoSpread), 0.0f);
    }
    for (int i = 0; i < kNumAllpasses; ++i) {
        allpass_l_[static_cast<size_t>(i)].buffer.assign(
            static_cast<size_t>(kAllpassTuning[i]), 0.0f);
        allpass_r_[static_cast<size_t>(i)].buffer.assign(
            static_cast<size_t>(kAllpassTuning[i] + kStereoSpread), 0.0f);
    }
}

void FreeverbEngine::configure(const FreeverbConfig& cfg) { config_ = cfg; }

void FreeverbEngine::processStereoSample(float inL, float inR, float& outL, float& outR,
                                         float roomMod, float wetMod) {
    const float room = std::clamp(config_.room_size + roomMod * 0.25f, 0.1f, 1.0f);
    const float feedback = config_.freeze ? 1.0f : (room * 0.28f + 0.70f);
    const float damp1 = config_.freeze ? 0.0f : (std::clamp(config_.damp, 0.0f, 100.0f) * 0.004f);
    const float damp2 = 1.0f - damp1;
    const float inputGain = config_.freeze ? 0.0f : 0.015f;
    const float monoIn = (inL + inR) * inputGain;

    float accL = 0.0f;
    float accR = 0.0f;
    for (int i = 0; i < kNumCombs; ++i) {
        accL += combs_l_[static_cast<size_t>(i)].process(monoIn, feedback, damp1, damp2);
        accR += combs_r_[static_cast<size_t>(i)].process(monoIn, feedback, damp1, damp2);
    }
    for (int i = 0; i < kNumAllpasses; ++i) {
        accL = allpass_l_[static_cast<size_t>(i)].process(accL);
        accR = allpass_r_[static_cast<size_t>(i)].process(accR);
    }

    const float effWet = std::clamp(config_.wet + wetMod * 0.4f, 0.0f, 1.0f) * 3.0f;
    const float widthNorm = std::clamp(config_.width, 0.0f, 100.0f) * 0.01f;
    const float wet1 = effWet * (widthNorm * 0.5f + 0.5f);
    const float wet2 = effWet * ((1.0f - widthNorm) * 0.5f);

    outL = std::clamp(accL * wet1 + accR * wet2 + inL * config_.dry, -1.5f, 1.5f);
    outR = std::clamp(accR * wet1 + accL * wet2 + inR * config_.dry, -1.5f, 1.5f);
}

FreeverbConfig freeverbConfigFromJson(const json& params) {
    FreeverbConfig cfg;
    cfg.room_size = std::clamp(paramNum(params, "room_size", 0.75f), 0.1f, 1.0f);
    cfg.damp = std::clamp(paramNum(params, "damp", 40.0f), 0.0f, 100.0f);
    cfg.width = std::clamp(paramNum(params, "width", 85.0f), 0.0f, 100.0f);
    cfg.wet = std::clamp(paramNum(params, "wet", 0.35f), 0.0f, 1.0f);
    cfg.dry = std::clamp(paramNum(params, "dry", 0.85f), 0.0f, 1.0f);
    cfg.freeze = paramBool(params, "freeze", false);
    return cfg;
}

// ============================================================================
// 3C. MultitapDelayEngine (ported from Syntetika-Studio/Source/MultitapDelay.cpp)
// ============================================================================

MultitapDelayEngine::MultitapDelayEngine()
    : buf_left_(kMaxDelayFrames, 0.0f), buf_right_(kMaxDelayFrames, 0.0f) {}

void MultitapDelayEngine::processStereoSample(float sampleRate, double bpm, float inL, float inR,
                                              float& outL, float& outR, float timeMod,
                                              float feedbackMod) {
    const float sr = std::max(8000.0f, sampleRate);
    const double safeBpm = std::max(20.0, bpm);
    const int stepsPerBar = stepsPerStandardMeasure(config_.interval);
    const float baseMs = config_.bpm_sync
                             ? static_cast<float>((240000.0 / safeBpm) / stepsPerBar)
                             : config_.delay_ms;
    const float modMs = std::clamp(baseMs * (1.0f + timeMod * 0.25f), 10.0f, 3500.0f);
    const int baseSamples = std::clamp(static_cast<int>(modMs * 0.001f * sr), 32,
                                       static_cast<int>(kMaxDelayFrames) / 4 - 1);

    const int taps = std::clamp(config_.num_taps, 1, 4);
    float wetL = 0.0f;
    float wetR = 0.0f;
    float lastTapL = 0.0f;
    float lastTapR = 0.0f;

    static constexpr float kTapGains[4] = {1.0f, 0.78f, 0.58f, 0.42f};
    static constexpr float kTapPanDirs[4] = {-1.0f, 1.0f, -0.65f, 0.65f};

    for (int t = 0; t < taps; ++t) {
        const size_t delaySamples = static_cast<size_t>((t + 1) * baseSamples);
        const size_t readIdx = (write_pos_ + kMaxDelayFrames - delaySamples) % kMaxDelayFrames;
        const float tapL = buf_left_[readIdx] * kTapGains[t];
        const float tapR = buf_right_[readIdx] * kTapGains[t];
        const float tapMono = (tapL + tapR) * 0.5f;
        const float pan = kTapPanDirs[t] * config_.spread;
        const float panL = std::clamp(1.0f - std::max(0.0f, pan), 0.0f, 1.0f);
        const float panR = std::clamp(1.0f + std::min(0.0f, pan), 0.0f, 1.0f);

        wetL += (tapL * (1.0f - config_.spread) + tapMono * panL * config_.spread);
        wetR += (tapR * (1.0f - config_.spread) + tapMono * panR * config_.spread);
        if (t == taps - 1 || t == 0) {
            lastTapL += tapL * 0.5f;
            lastTapR += tapR * 0.5f;
        }
    }

    const float alpha =
        1.0f - std::exp(-kTwoPi * std::clamp(config_.damp_hz, 300.0f, sr * 0.45f) / sr);
    lp_left_ += (lastTapL - lp_left_) * alpha;
    lp_right_ += (lastTapR - lp_right_) * alpha;

    const float effFb = std::clamp(config_.feedback + feedbackMod * 0.25f, 0.0f, 0.93f);
    buf_left_[write_pos_] = std::clamp(inL + lp_right_ * effFb, -2.0f, 2.0f);
    buf_right_[write_pos_] = std::clamp(inR + lp_left_ * effFb, -2.0f, 2.0f);
    write_pos_ = (write_pos_ + 1) % kMaxDelayFrames;

    outL = std::clamp(inL * config_.dry + wetL * config_.wet, -1.5f, 1.5f);
    outR = std::clamp(inR * config_.dry + wetR * config_.wet, -1.5f, 1.5f);
}

MultitapDelayConfig multitapDelayConfigFromJson(const json& params) {
    MultitapDelayConfig cfg;
    cfg.bpm_sync = paramStr(params, "sync_mode", "bpm_sync") == "bpm_sync";
    cfg.interval = drumStepIntervalFromString(paramStr(params, "interval", "8n"));
    cfg.delay_ms = std::clamp(paramNum(params, "delay_ms", 375.0f), 20.0f, 2000.0f);
    cfg.num_taps = std::clamp(static_cast<int>(std::lround(paramNum(params, "taps", 4.0f))), 1, 4);
    cfg.feedback = std::clamp(paramNum(params, "feedback", 0.48f), 0.0f, 0.93f);
    cfg.damp_hz = std::clamp(paramNum(params, "damp_hz", 4200.0f), 400.0f, 12000.0f);
    cfg.spread = std::clamp(paramNum(params, "spread", 0.75f), 0.0f, 1.0f);
    cfg.wet = std::clamp(paramNum(params, "wet", 0.45f), 0.0f, 1.0f);
    cfg.dry = std::clamp(paramNum(params, "dry", 0.90f), 0.0f, 1.0f);
    return cfg;
}

// ============================================================================
// 3D. PumperEngine (ported from Syntetika-Studio/Source/Pumper.cpp)
// ============================================================================

float PumperEngine::evaluateAtBeat(double beat, float amountMod) const {
    // Matches Pumper::GetIntervalPos and 2-stage curved ADSR in Syntetika-Studio/Source/Pumper.cpp
    const int countInBar = stepsPerStandardMeasure(config_.interval);
    const double phase = std::fmod(std::max(0.0, beat) * (countInBar / 4.0), 1.0);
    const float effAmount = std::clamp(config_.amount + amountMod * 0.5f, 0.0f, 1.0f);
    const float duckTarget = 1.0f - effAmount;
    const float att = std::clamp(config_.attack, 0.005f, 0.45f);
    const float len = std::clamp(config_.length, 0.05f, 0.95f);

    if (phase < att) {
        const float u = static_cast<float>(phase) / att;
        return 1.0f + (duckTarget - 1.0f) * u;
    }
    if (phase < att + len) {
        float u = (static_cast<float>(phase) - att) / len;
        if (config_.curve < 0.0f) {
            u = std::pow(u, 1.0f - config_.curve * 2.0f);
        } else if (config_.curve > 0.0f) {
            u = 1.0f - std::pow(1.0f - u, 1.0f + config_.curve * 2.0f);
        }
        return duckTarget + (1.0f - duckTarget) * u;
    }
    return 1.0f;
}

void PumperEngine::processStereoSample(double beat, float inL, float inR, float& outL, float& outR,
                                       float amountMod) {
    const float target = evaluateAtBeat(beat, amountMod);
    // Exact 1-pole smoothing from Pumper.cpp line 98: float value = mLastValue * .99f + adsrValue * .01f;
    last_value_ = last_value_ * 0.99f + target * 0.01f;
    outL = inL * last_value_;
    outR = inR * last_value_;
}

PumperConfig pumperConfigFromJson(const json& params) {
    PumperConfig cfg;
    cfg.interval = drumStepIntervalFromString(paramStr(params, "interval", "4n"));
    cfg.amount = std::clamp(paramNum(params, "amount", 0.80f), 0.0f, 1.0f);
    cfg.length = std::clamp(paramNum(params, "length", 0.45f), 0.05f, 0.95f);
    cfg.attack = std::clamp(paramNum(params, "attack", 0.05f), 0.005f, 0.45f);
    cfg.curve = std::clamp(paramNum(params, "curve", -0.45f), -1.0f, 1.0f);
    return cfg;
}

} // namespace rona::core
