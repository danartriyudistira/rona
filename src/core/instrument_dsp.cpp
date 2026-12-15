#include "core/instrument_dsp.h"

#include <algorithm>
#include <cmath>

namespace rona::core {
namespace {

constexpr float kTwoPi = 6.283185307179586f;

float jsonFloat(const nlohmann::json& p, const char* key, float fallback) {
    if (!p.is_object()) return fallback;
    const auto it = p.find(key);
    return (it != p.end() && it->is_number()) ? it->get<float>() : fallback;
}

std::string jsonStr(const nlohmann::json& p, const char* key, const char* fallback) {
    if (!p.is_object()) return fallback;
    const auto it = p.find(key);
    return (it != p.end() && it->is_string()) ? it->get<std::string>() : std::string(fallback);
}

float softClip(float x, float drive) {
    const float k = 1.0f + std::clamp(drive, 0.0f, 1.0f) * 3.5f;
    const float v = x * k;
    // Fast rational tanh approximation: v / (1 + |v| * 0.6 + v^2 * 0.25)
    return v / (1.0f + std::fabs(v) * 0.55f + v * v * 0.22f);
}

float midiNoteToFreq(int note) {
    return 440.0f * std::pow(2.0f, (static_cast<float>(std::clamp(note, 0, 127)) - 69.0f) / 12.0f);
}

float oscSample(SynthWave wave, double phase1, double phase2) {
    const float p1 = static_cast<float>(phase1 - std::floor(phase1));
    const float p2 = static_cast<float>(phase2 - std::floor(phase2));
    switch (wave) {
    case SynthWave::Saw:
        return (p1 * 2.0f - 1.0f);
    case SynthWave::Square:
        return (p1 < 0.5f ? 1.0f : -1.0f);
    case SynthWave::Sine:
        return std::sin(p1 * kTwoPi);
    case SynthWave::Triangle:
        return 1.0f - 4.0f * std::fabs(p1 - 0.5f);
    case SynthWave::SuperSaw: {
        const float s1 = p1 * 2.0f - 1.0f;
        const float s2 = p2 * 2.0f - 1.0f;
        const float p3 = static_cast<float>((phase1 * 0.993 + phase2 * 1.007) -
                                            std::floor(phase1 * 0.993 + phase2 * 1.007));
        const float s3 = p3 * 2.0f - 1.0f;
        return (s1 + s2 * 0.8f + s3 * 0.7f) * 0.45f;
    }
    case SynthWave::FmBell: {
        // Metallic inharmonic 1 : 2.76 FM ratio (suits Gamelan Pelog/Slendro & bell leads)
        const float mod = std::sin(p2 * kTwoPi * 2.76f) * 1.65f;
        return std::sin(p1 * kTwoPi + mod);
    }
    }
    return p1 * 2.0f - 1.0f;
}

} // namespace

// ============================================================================
// 1. Poly / Acid Synth Engine ("synth")
// ============================================================================

SynthWave parseSynthWave(const std::string& text) {
    if (text == "square") return SynthWave::Square;
    if (text == "sine") return SynthWave::Sine;
    if (text == "triangle") return SynthWave::Triangle;
    if (text == "super_saw") return SynthWave::SuperSaw;
    if (text == "fm_bell") return SynthWave::FmBell;
    return SynthWave::Saw;
}

PolySynthConfig polySynthConfigFromJson(const nlohmann::json& params) {
    PolySynthConfig cfg;
    cfg.wave = parseSynthWave(jsonStr(params, "wave", "saw"));
    cfg.sub_gain = std::clamp(jsonFloat(params, "sub_gain", 0.35f), 0.0f, 1.0f);
    cfg.detune = std::clamp(jsonFloat(params, "detune", 0.18f), 0.0f, 1.0f);
    cfg.cutoff = std::clamp(jsonFloat(params, "cutoff", 2200.0f), 60.0f, 12000.0f);
    cfg.resonance = std::clamp(jsonFloat(params, "resonance", 0.35f), 0.0f, 0.95f);
    cfg.env_mod = std::clamp(jsonFloat(params, "env_mod", 0.55f), 0.0f, 1.0f);
    cfg.attack = std::clamp(jsonFloat(params, "attack", 0.008f), 0.001f, 2.0f);
    cfg.decay = std::clamp(jsonFloat(params, "decay", 0.22f), 0.01f, 2.0f);
    cfg.sustain = std::clamp(jsonFloat(params, "sustain", 0.45f), 0.0f, 1.0f);
    cfg.release = std::clamp(jsonFloat(params, "release", 0.18f), 0.005f, 4.0f);
    cfg.glide = std::clamp(jsonFloat(params, "glide", 0.02f), 0.0f, 0.5f);
    cfg.drive = std::clamp(jsonFloat(params, "drive", 0.20f), 0.0f, 1.0f);
    cfg.gain = std::clamp(jsonFloat(params, "gain", 0.45f), 0.0f, 1.0f);
    return cfg;
}

void PolySynthEngine::triggerEvent(const ScheduledMidiEvent& ev) {
    if (ev.type == ScheduledMidiEvent::Type::ControlChange) {
        if (ev.data1 == 74 || ev.data1 == 1) {
            cc_cutoff_norm_ = static_cast<float>(ev.data2 & 0x7Fu) / 127.0f;
            has_cc_cutoff_ = true;
        }
        return;
    }

    if (ev.type == ScheduledMidiEvent::Type::NoteOff ||
        (ev.type == ScheduledMidiEvent::Type::NoteOn && ev.data2 == 0)) {
        for (Voice& v : voices_) {
            if (!v.active) continue;
            if ((ev.voice_id != 0 && v.voice_id == ev.voice_id) ||
                (ev.voice_id == 0 && v.note == ev.data1)) {
                v.stage = EnvStage::Release;
            }
        }
        return;
    }

    if (ev.type != ScheduledMidiEvent::Type::NoteOn) return;

    // Find a voice: reuse same note or an idle voice, or steal quietest releasing voice
    size_t slot = 0;
    float lowestEnv = 1e9f;
    bool found = false;
    for (size_t i = 0; i < kMaxVoices; ++i) {
        if (!voices_[i].active || voices_[i].note == ev.data1) {
            slot = i;
            found = true;
            break;
        }
        const float score =
            (voices_[i].stage == EnvStage::Release ? 0.0f : 10.0f) + voices_[i].amp_env;
        if (score < lowestEnv) {
            lowestEnv = score;
            slot = i;
        }
    }
    (void)found;

    Voice& v = voices_[slot];
    const float targetFreq = midiNoteToFreq(ev.data1);
    if (!v.active || config_.glide <= 0.001f) {
        v.current_freq = (config_.glide > 0.001f && last_note_freq_ > 20.0f)
                             ? last_note_freq_
                             : targetFreq;
    }
    v.active = true;
    v.voice_id = ev.voice_id;
    v.note = ev.data1;
    v.target_freq = targetFreq;
    v.velocity = std::clamp(static_cast<float>(ev.data2) / 127.0f, 0.05f, 1.0f);
    v.stage = EnvStage::Attack;
    // Keep oscillator phase continuous on legato retrigger to avoid clicks
    last_note_freq_ = targetFreq;
}

void PolySynthEngine::allNotesOff() {
    for (Voice& v : voices_) {
        if (v.active) v.stage = EnvStage::Release;
    }
}

float PolySynthEngine::renderSample(float sampleRate, float cutoffMod, float resoMod,
                                    float envMod) {
    const float sr = std::max(8000.0f, sampleRate);
    const float dt = 1.0f / sr;
    const float attRate = dt / std::max(0.001f, config_.attack);
    const float decRate = dt / std::max(0.005f, config_.decay);
    const float relRate = dt / std::max(0.003f, config_.release);
    const float glideAlpha =
        config_.glide > 0.001f ? std::clamp(dt / config_.glide, 0.0005f, 1.0f) : 1.0f;
    const float detuneRatio = 1.0f + config_.detune * 0.018f;

    float baseCut = config_.cutoff;
    if (has_cc_cutoff_) {
        // Blend CC 74 modulation around base cutoff (0.25x .. 3.0x)
        baseCut *= (0.25f + cc_cutoff_norm_ * 2.25f);
    }
    baseCut *= std::clamp(1.0f + cutoffMod * 0.85f, 0.15f, 4.0f);
    const float qReso = std::clamp(config_.resonance + resoMod * 0.4f, 0.0f, 0.94f);
    const float damp = std::max(0.08f, 2.0f * (1.0f - qReso));
    const float effEnvMod = std::clamp(config_.env_mod + envMod * 0.5f, 0.0f, 1.0f);

    float mix = 0.0f;
    float peakEnv = 0.0f;

    for (Voice& v : voices_) {
        if (!v.active) continue;

        // Envelope state machine
        switch (v.stage) {
        case EnvStage::Attack:
            v.amp_env += attRate;
            v.filt_env += attRate * 1.35f;
            if (v.amp_env >= 1.0f) {
                v.amp_env = 1.0f;
                v.filt_env = std::min(1.0f, v.filt_env);
                v.stage = EnvStage::Decay;
            }
            break;
        case EnvStage::Decay:
            v.amp_env -= (v.amp_env - config_.sustain) * decRate * 3.0f;
            v.filt_env -= v.filt_env * decRate * 3.5f;
            if (std::fabs(v.amp_env - config_.sustain) < 0.005f) {
                v.amp_env = config_.sustain;
                v.stage = EnvStage::Sustain;
            }
            break;
        case EnvStage::Sustain:
            v.amp_env = config_.sustain;
            v.filt_env = std::max(0.0f, v.filt_env - decRate * 0.5f);
            break;
        case EnvStage::Release:
            v.amp_env -= relRate;
            v.filt_env -= relRate * 1.5f;
            if (v.amp_env <= 0.0005f) {
                v.amp_env = 0.0f;
                v.filt_env = 0.0f;
                v.active = false;
                v.stage = EnvStage::Idle;
                continue;
            }
            break;
        case EnvStage::Idle:
            v.active = false;
            continue;
        }

        v.current_freq += (v.target_freq - v.current_freq) * glideAlpha;
        v.phase1 += static_cast<double>(v.current_freq) * dt;
        v.phase1 -= std::floor(v.phase1);
        v.phase2 += static_cast<double>(v.current_freq * detuneRatio) * dt;
        v.phase2 -= std::floor(v.phase2);
        v.sub_phase += static_cast<double>(v.current_freq * 0.5f) * dt;
        v.sub_phase -= std::floor(v.sub_phase);

        float sig = oscSample(config_.wave, v.phase1, v.phase2);
        if (config_.sub_gain > 0.005f) {
            const float sub = (v.sub_phase < 0.5 ? 1.0f : -1.0f) * 0.6f +
                              std::sin(static_cast<float>(v.sub_phase) * kTwoPi) * 0.4f;
            sig = (sig + sub * config_.sub_gain) / (1.0f + config_.sub_gain * 0.6f);
        }

        // Accent velocity (> 0.82) boosts filter envelope sweep (303 acid style)
        const float accentBoost = (v.velocity > 0.82f) ? 1.45f : 1.0f;
        const float voiceCut = std::clamp(
            baseCut + v.filt_env * effEnvMod * accentBoost * 6500.0f, 45.0f, sr * 0.42f);
        const float f = std::clamp(2.0f * std::sin(3.14159265f * voiceCut / sr), 0.005f, 0.88f);

        // Two-step oversampled Chamberlin SVF for stability at high resonance
        for (int s = 0; s < 2; ++s) {
            v.svf_low += f * v.svf_band;
            const float high = sig - v.svf_low - damp * v.svf_band;
            v.svf_band += f * high;
            v.svf_low = std::clamp(v.svf_low, -4.0f, 4.0f);
            v.svf_band = std::clamp(v.svf_band, -4.0f, 4.0f);
        }

        const float envLevel = v.amp_env * v.velocity;
        peakEnv = std::max(peakEnv, envLevel);
        mix += v.svf_low * envLevel;
    }

    last_env_ = peakEnv;
    return softClip(mix, config_.drive) * config_.gain;
}

void PolySynthEngine::renderBlock(float sampleRate, const SampleMidiEvent* events,
                                  size_t eventCount, float* outSamples, size_t frames,
                                  float cutoffMod, float resoMod, float envMod) {
    size_t evCursor = 0;
    for (size_t i = 0; i < frames; ++i) {
        while (evCursor < eventCount && events[evCursor].sample_offset <= i) {
            triggerEvent(events[evCursor].event);
            ++evCursor;
        }
        outSamples[i] = renderSample(sampleRate, cutoffMod, resoMod, envMod);
    }
    while (evCursor < eventCount) {
        triggerEvent(events[evCursor].event);
        ++evCursor;
    }
}

size_t PolySynthEngine::activeVoiceCount() const {
    size_t count = 0;
    for (const Voice& v : voices_) {
        if (v.active) ++count;
    }
    return count;
}

// ============================================================================
// 2. 8-Voice Drum Machine / Synth Engine ("drum_synth")
// ============================================================================

DrumKitKind parseDrumKitKind(const std::string& text) {
    if (text == "punch_909") return DrumKitKind::Punch909;
    if (text == "industrial") return DrumKitKind::Industrial;
    if (text == "gamelan_perc") return DrumKitKind::GamelanPerc;
    return DrumKitKind::Analog808;
}

DrumSynthConfig drumSynthConfigFromJson(const nlohmann::json& params) {
    DrumSynthConfig cfg;
    cfg.kit = parseDrumKitKind(jsonStr(params, "kit", "analog_808"));
    cfg.tune = std::clamp(jsonFloat(params, "tune", 0.0f), -12.0f, 12.0f);
    cfg.kick_punch = std::clamp(jsonFloat(params, "kick_punch", 0.70f), 0.0f, 1.0f);
    cfg.snare_snap = std::clamp(jsonFloat(params, "snare_snap", 0.65f), 0.0f, 1.0f);
    cfg.hat_decay = std::clamp(jsonFloat(params, "hat_decay", 0.35f), 0.05f, 1.0f);
    cfg.decay = std::clamp(jsonFloat(params, "decay", 1.0f), 0.2f, 2.5f);
    cfg.drive = std::clamp(jsonFloat(params, "drive", 0.25f), 0.0f, 1.0f);
    cfg.gain = std::clamp(jsonFloat(params, "gain", 0.65f), 0.0f, 1.0f);
    return cfg;
}

int DrumSynthEngine::padForMidiNote(int note) {
    switch (note) {
    case 35:
    case 36: return 0; // Kick
    case 38:
    case 40: return 1; // Snare
    case 42:
    case 44: return 2; // Closed Hat
    case 46: return 3; // Open Hat
    case 39: return 4; // Clap
    case 41:
    case 43:
    case 45:
    case 47:
    case 48:
    case 50: return 5; // Tom
    case 37:
    case 56: return 6; // Rim / Cowbell / Perc
    case 49:
    case 51:
    case 52:
    case 55:
    case 57: return 7; // Crash / Ride / Cymbal
    default:
        // Fallback so melodic sequences also play all 8 drum pads musically
        return ((note % 8) + 8) % 8;
    }
}

float DrumSynthEngine::nextNoise() {
    rng_ ^= rng_ << 13;
    rng_ ^= rng_ >> 17;
    rng_ ^= rng_ << 5;
    return static_cast<float>(rng_ & 0xFFFFu) * (1.0f / 32768.0f) - 1.0f;
}

void DrumSynthEngine::triggerEvent(const ScheduledMidiEvent& ev) {
    if (ev.type != ScheduledMidiEvent::Type::NoteOn || ev.data2 == 0) return;

    const int padIdx = padForMidiNote(ev.data1);
    if (padIdx < 0 || padIdx >= static_cast<int>(kNumPads)) return;

    // Closed Hat (pad 2) chokes Open Hat (pad 3) just like a real hi-hat stand
    if (padIdx == 2) {
        pads_[3].active = false;
        pads_[3].amp_env = 0.0f;
        pads_[3].noise_env = 0.0f;
    }

    PadVoice& p = pads_[static_cast<size_t>(padIdx)];
    p.active = true;
    p.velocity = std::clamp(static_cast<float>(ev.data2) / 127.0f, 0.05f, 1.0f);
    p.amp_env = 1.0f;
    p.pitch_env = 1.0f;
    p.noise_env = 1.0f;
    p.elapsed = 0.0f;
    if (padIdx == 0 || padIdx == 1 || padIdx == 5 || padIdx == 6) {
        p.phaseA = 0.0;
        p.phaseB = 0.0;
    }
}

void DrumSynthEngine::allNotesOff() {
    for (PadVoice& p : pads_) {
        p.active = false;
        p.amp_env = 0.0f;
        p.noise_env = 0.0f;
    }
}

float DrumSynthEngine::renderSample(float sampleRate, float pitchMod, float decayMod,
                                    float driveMod) {
    const float sr = std::max(8000.0f, sampleRate);
    const float dt = 1.0f / sr;
    const float tuneSemi = std::clamp(config_.tune + pitchMod * 12.0f, -24.0f, 24.0f);
    const float tuneMul = std::pow(2.0f, tuneSemi / 12.0f);
    const float decScale = std::clamp(config_.decay * (1.0f + decayMod * 0.6f), 0.15f, 3.0f);
    const float effDrive =
        std::clamp(config_.drive + driveMod * 0.4f +
                       (config_.kit == DrumKitKind::Industrial ? 0.35f : 0.0f),
                   0.0f, 1.0f);

    static constexpr float kMetalFreqs[6] = {205.3f, 304.4f, 369.6f, 522.7f, 540.0f, 800.0f};
    const float noise = nextNoise();

    float mix = 0.0f;
    float peakEnv = 0.0f;

    for (size_t i = 0; i < kNumPads; ++i) {
        PadVoice& p = pads_[i];
        if (!p.active) continue;
        p.elapsed += dt;

        float sample = 0.0f;
        switch (i) {
        case 0: { // Pad 0: Kick (sub body + pitch sweep + click transient)
            const float bodyHz =
                ((config_.kit == DrumKitKind::Punch909) ? 54.0f
                 : (config_.kit == DrumKitKind::GamelanPerc) ? 65.0f
                                                             : 46.0f) *
                tuneMul;
            const float sweepSpan = (120.0f + config_.kick_punch * 210.0f) * tuneMul;
            const float freq = bodyHz + sweepSpan * p.pitch_env;
            p.phaseA += static_cast<double>(freq) * dt;
            p.phaseA -= std::floor(p.phaseA);
            p.pitch_env *= std::exp(-dt * (38.0f + (1.0f - config_.kick_punch) * 20.0f));
            p.amp_env *= std::exp(-dt / (0.28f * decScale));
            const float click = (p.elapsed < 0.004f) ? (noise * (1.0f - p.elapsed * 250.0f) * 0.45f) : 0.0f;
            sample = (std::sin(static_cast<float>(p.phaseA) * kTwoPi) + click) * p.amp_env * 1.15f;
            break;
        }
        case 1: { // Pad 1: Snare (dual membrane + snappy high-passed noise)
            const float f1 = (180.0f + 95.0f * p.pitch_env) * tuneMul;
            const float f2 = (330.0f + 110.0f * p.pitch_env) * tuneMul;
            p.phaseA += static_cast<double>(f1) * dt;
            p.phaseA -= std::floor(p.phaseA);
            p.phaseB += static_cast<double>(f2) * dt;
            p.phaseB -= std::floor(p.phaseB);
            p.pitch_env *= std::exp(-dt * 55.0f);
            p.amp_env *= std::exp(-dt / (0.11f * decScale));
            p.noise_env *= std::exp(-dt / (0.16f * decScale));
            // Simple high-pass on noise for crisp snare wires
            const float hpNoise = noise - p.bp_state1;
            p.bp_state1 += (noise - p.bp_state1) * 0.25f;
            const float body = (std::sin(static_cast<float>(p.phaseA) * kTwoPi) * 0.65f +
                                std::sin(static_cast<float>(p.phaseB) * kTwoPi) * 0.35f) *
                               p.amp_env;
            sample = body * (1.0f - config_.snare_snap * 0.35f) +
                     hpNoise * p.noise_env * (0.45f + config_.snare_snap * 0.70f);
            break;
        }
        case 2:   // Pad 2: Closed Hat
        case 3: { // Pad 3: Open Hat
            float metalSum = 0.0f;
            for (int m = 0; m < 6; ++m) {
                p.metal_phases[m] += static_cast<double>(kMetalFreqs[m] * tuneMul) * dt;
                p.metal_phases[m] -= std::floor(p.metal_phases[m]);
                metalSum += (p.metal_phases[m] < 0.5 ? 1.0f : -1.0f);
            }
            const float raw = (metalSum * (1.0f / 6.0f)) * 0.65f + noise * 0.35f;
            // High-pass filter at ~5 kHz
            const float hp = raw - p.bp_state1;
            p.bp_state1 += (raw - p.bp_state1) * 0.52f;
            const float hatDur =
                (i == 2) ? (0.042f * (0.5f + config_.hat_decay) * decScale)
                         : (0.28f * (0.4f + config_.hat_decay) * decScale);
            p.amp_env *= std::exp(-dt / std::max(0.01f, hatDur));
            sample = hp * p.amp_env * 0.75f;
            break;
        }
        case 4: { // Pad 4: Clap (3 micro-bursts spaced by 11 ms + reverb tail)
            float env = 0.0f;
            if (p.elapsed < 0.011f) {
                env = 1.0f - (p.elapsed / 0.011f) * 0.7f;
            } else if (p.elapsed < 0.022f) {
                env = 1.0f - ((p.elapsed - 0.011f) / 0.011f) * 0.7f;
            } else if (p.elapsed < 0.033f) {
                env = 1.0f - ((p.elapsed - 0.022f) / 0.011f) * 0.6f;
            } else {
                p.amp_env *= std::exp(-dt / (0.15f * decScale));
                env = p.amp_env * 0.75f;
            }
            if (p.elapsed < 0.033f) p.amp_env = env;
            // Band-pass around 1.2 kHz
            p.bp_state1 += (noise - p.bp_state1) * 0.22f;
            const float bp = p.bp_state1 - p.bp_state2;
            p.bp_state2 += (p.bp_state1 - p.bp_state2) * 0.06f;
            sample = bp * env * 1.35f;
            break;
        }
        case 5: { // Pad 5: Low/Mid Tom or Gamelan Kenong/Kendang
            const float baseHz =
                ((config_.kit == DrumKitKind::GamelanPerc) ? 220.0f : 110.0f) * tuneMul;
            const float freq = baseHz + 85.0f * tuneMul * p.pitch_env;
            p.phaseA += static_cast<double>(freq) * dt;
            p.phaseA -= std::floor(p.phaseA);
            p.phaseB += static_cast<double>(freq * 1.52f) * dt;
            p.phaseB -= std::floor(p.phaseB);
            p.pitch_env *= std::exp(-dt * 28.0f);
            p.amp_env *= std::exp(-dt / (0.22f * decScale));
            const float fm = (config_.kit == DrumKitKind::GamelanPerc)
                                 ? std::sin(static_cast<float>(p.phaseB) * kTwoPi) * 1.4f
                                 : 0.0f;
            sample = std::sin(static_cast<float>(p.phaseA) * kTwoPi + fm) * p.amp_env * 0.95f;
            break;
        }
        case 6: { // Pad 6: Rimshot / Metallic Clave
            const float f1 = 460.0f * tuneMul;
            const float f2 = 1180.0f * tuneMul;
            p.phaseA += static_cast<double>(f1) * dt;
            p.phaseA -= std::floor(p.phaseA);
            p.phaseB += static_cast<double>(f2) * dt;
            p.phaseB -= std::floor(p.phaseB);
            p.amp_env *= std::exp(-dt / (0.038f * decScale));
            sample = (std::sin(static_cast<float>(p.phaseA) * kTwoPi) +
                      std::sin(static_cast<float>(p.phaseB) * kTwoPi) * 0.8f) *
                     p.amp_env * 0.75f;
            break;
        }
        case 7: { // Pad 7: Cymbal / Ride / Gamelan Gong chime
            const float f1 = 520.0f * tuneMul;
            const float f2 = f1 * ((config_.kit == DrumKitKind::GamelanPerc) ? 2.76f : 1.414f);
            p.phaseA += static_cast<double>(f1) * dt;
            p.phaseA -= std::floor(p.phaseA);
            p.phaseB += static_cast<double>(f2) * dt;
            p.phaseB -= std::floor(p.phaseB);
            p.amp_env *= std::exp(-dt / (0.45f * decScale));
            const float ring = std::sin(static_cast<float>(p.phaseA) * kTwoPi) *
                               std::sin(static_cast<float>(p.phaseB) * kTwoPi);
            sample = (ring * 0.7f + noise * 0.25f) * p.amp_env * 0.75f;
            break;
        }
        }

        if (p.amp_env < 0.0008f && p.noise_env < 0.0008f && p.elapsed > 0.04f) {
            p.active = false;
            p.amp_env = 0.0f;
            p.noise_env = 0.0f;
            continue;
        }

        peakEnv = std::max(peakEnv, p.amp_env * p.velocity);
        mix += sample * p.velocity;
    }

    last_env_ = peakEnv;
    return softClip(mix, effDrive) * config_.gain;
}

void DrumSynthEngine::renderBlock(float sampleRate, const SampleMidiEvent* events,
                                  size_t eventCount, float* outSamples, size_t frames,
                                  float pitchMod, float decayMod, float driveMod) {
    size_t evCursor = 0;
    for (size_t i = 0; i < frames; ++i) {
        while (evCursor < eventCount && events[evCursor].sample_offset <= i) {
            triggerEvent(events[evCursor].event);
            ++evCursor;
        }
        outSamples[i] = renderSample(sampleRate, pitchMod, decayMod, driveMod);
    }
    while (evCursor < eventCount) {
        triggerEvent(events[evCursor].event);
        ++evCursor;
    }
}

} // namespace rona::core
