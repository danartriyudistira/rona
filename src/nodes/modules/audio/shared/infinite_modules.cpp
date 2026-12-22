#include "nodes/modules/audio/shared/infinite_modules.h"

#include <algorithm>
#include <cmath>

namespace rona::core {
namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;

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

float midiNoteToHz(float note) {
    return 440.0f * std::pow(2.0f, (note - 69.0f) / 12.0f);
}

} // namespace

// ============================================================================
// 1. MetallicResonatorEngine (Modal Percussion / Gamelan / Bell Resonator)
// ============================================================================

void MetallicResonatorEngine::triggerEvent(const ScheduledMidiEvent& ev) {
    if (ev.type != ScheduledMidiEvent::Type::NoteOn || ev.data2 == 0) return;

    size_t chosen = 0;
    double oldest = -1.0;
    for (size_t i = 0; i < kMaxVoices; ++i) {
        if (!voices_[i].active) {
            chosen = i;
            break;
        }
        if (voices_[i].elapsed_s > oldest) {
            oldest = voices_[i].elapsed_s;
            chosen = i;
        }
    }

    Voice& v = voices_[chosen];
    if (!v.active) {
        v.phases.fill(0.0);
    }
    v.active = true;
    v.note = ev.data1;
    v.velocity = std::clamp(static_cast<float>(ev.data2) / 127.0f, 0.05f, 1.0f);
    v.elapsed_s = 0.0;
    v.envs.fill(1.0f);
}

void MetallicResonatorEngine::allNotesOff() {
    for (Voice& v : voices_) {
        v.active = false;
        v.envs.fill(0.0f);
    }
    last_env_ = 0.0f;
}

float MetallicResonatorEngine::renderSample(float sampleRate, float decayMod, float hardnessMod,
                                            float inharmMod) {
    const float sr = std::max(8000.0f, sampleRate);
    const float dt = 1.0f / sr;

    // Modal frequency ratios for physical metallic & bronze percussion
    // (Gamelan Bonang/Gong, Tibetan Singing Bowl, Tubular Bell, Kalimba Tine, Steel Plate)
    static constexpr float kModalRatios[5][kNumPartials] = {
        // GamelanBronze (Javanese/Balinese bronze kettle/bar modes + ombak shimmer)
        {1.000f, 1.516f, 2.008f, 2.762f, 3.414f, 4.185f, 5.210f, 6.450f},
        // TibetanBowl (warm singing bowl modal harmonics)
        {1.000f, 2.710f, 5.150f, 8.430f, 1.996f, 3.012f, 4.120f, 6.280f},
        // TubularBell (church / orchestral chime modes)
        {1.000f, 1.498f, 2.000f, 2.502f, 2.996f, 3.840f, 4.920f, 6.180f},
        // KalimbaTine (clamped cantilever beam overtones: 1, 6.27, 17.55 blended with harmonic body)
        {1.000f, 2.002f, 3.010f, 4.250f, 6.267f, 7.800f, 9.450f, 12.10f},
        // SteelPlate (2D Chladni circular/rectangular plate modes)
        {1.000f, 1.382f, 1.875f, 2.318f, 2.912f, 3.654f, 4.412f, 5.380f},
    };
    static constexpr float kModalGains[kNumPartials] = {
        1.00f, 0.72f, 0.56f, 0.42f, 0.30f, 0.22f, 0.15f, 0.10f};

    const int matIdx = std::clamp(static_cast<int>(config_.material), 0, 4);
    const float effDecay = std::clamp(config_.decay * (1.0f + decayMod * 0.6f), 0.08f, 8.0f);
    const float effHardness = std::clamp(config_.strike_hardness + hardnessMod * 0.4f, 0.0f, 1.0f);
    const float effInharm = std::clamp(config_.inharmonicity + inharmMod * 0.4f, 0.0f, 1.0f);

    float mix = 0.0f;
    float peakEnv = 0.0f;

    for (Voice& v : voices_) {
        if (!v.active) continue;
        v.elapsed_s += dt;
        // 1.5 ms de-click mallet attack ramp
        const float attackRamp = std::min(1.0f, static_cast<float>(v.elapsed_s) * 680.0f);
        const float baseFreq = midiNoteToHz(static_cast<float>(v.note));

        float voiceSum = 0.0f;
        bool anyPartialAlive = false;

        for (size_t p = 0; p < kNumPartials; ++p) {
            float env = v.envs[p];
            if (env < 0.0005f) continue;
            anyPartialAlive = true;

            // Blend between pure harmonic (p + 1) and physical modal ratio based on inharmonicity
            const float harmonicRatio = static_cast<float>(p + 1);
            const float modalRatio = kModalRatios[matIdx][p];
            float ratio = harmonicRatio + (modalRatio - harmonicRatio) * effInharm;

            // Add subtle Balinese "ombak" (paired detuned shimmer) on odd partials
            if ((p & 1u) != 0u && config_.detune > 0.001f) {
                ratio *= (1.0f + config_.detune * 0.014f);
            }

            const float freq = baseFreq * ratio;
            if (freq < sr * 0.46f) {
                v.phases[p] += static_cast<double>(freq) * dt;
                v.phases[p] -= std::floor(v.phases[p]);

                // Higher partials are excited more strongly by harder mallet strikes
                const float hardnessWeight =
                    (p == 0) ? 1.0f
                             : std::pow(0.35f + 0.65f * effHardness,
                                        static_cast<float>(p) * 0.35f);
                voiceSum += std::sin(static_cast<float>(v.phases[p]) * kTwoPi) *
                            kModalGains[p] * hardnessWeight * env;
            }

            // Higher partials decay faster according to damping parameter
            const float partialDecayTime =
                effDecay / (1.0f + static_cast<float>(p) * (0.4f + config_.damping * 1.8f));
            v.envs[p] = env * std::exp(-dt / std::max(0.012f, partialDecayTime));
        }

        if (!anyPartialAlive) {
            v.active = false;
            continue;
        }

        const float level = v.envs[0] * v.velocity;
        peakEnv = std::max(peakEnv, level);
        mix += voiceSum * attackRamp * v.velocity * 0.48f;
    }

    last_env_ = peakEnv;
    return std::tanh(mix) * config_.gain;
}

MetallicResonatorConfig metallicResonatorConfigFromJson(const json& params) {
    MetallicResonatorConfig cfg;
    const std::string mat = paramStr(params, "material", "gamelan_bronze");
    if (mat == "tibetan_bowl") cfg.material = MetallicMaterial::TibetanBowl;
    else if (mat == "tubular_bell") cfg.material = MetallicMaterial::TubularBell;
    else if (mat == "kalimba_tine") cfg.material = MetallicMaterial::KalimbaTine;
    else if (mat == "steel_plate") cfg.material = MetallicMaterial::SteelPlate;
    else cfg.material = MetallicMaterial::GamelanBronze;

    cfg.inharmonicity = std::clamp(paramNum(params, "inharmonicity", 0.45f), 0.0f, 1.0f);
    cfg.strike_hardness = std::clamp(paramNum(params, "strike_hardness", 0.65f), 0.0f, 1.0f);
    cfg.decay = std::clamp(paramNum(params, "decay", 1.6f), 0.1f, 6.0f);
    cfg.damping = std::clamp(paramNum(params, "damping", 0.35f), 0.0f, 1.0f);
    cfg.detune = std::clamp(paramNum(params, "detune", 0.18f), 0.0f, 1.0f);
    cfg.gain = std::clamp(paramNum(params, "gain", 0.75f), 0.0f, 1.5f);
    return cfg;
}

// ============================================================================
// 2. WavetableSynthEngine (Morphing Wavetable Synthesizer)
// ============================================================================

float WavetableSynthEngine::sampleWavetable(WavetableBankKind bank, double phase, float framePos,
                                            float warp) {
    double p = phase - std::floor(phase);
    // Apply phase warp (asymmetrical phase bending)
    if (std::fabs(warp) > 0.001f) {
        const double w = std::clamp(static_cast<double>(warp), -0.92, 0.92);
        const double pivot = 0.5 - w * 0.42;
        if (p < pivot) {
            p = 0.5 * (p / std::max(0.04, pivot));
        } else {
            p = 0.5 + 0.5 * ((p - pivot) / std::max(0.04, 1.0 - pivot));
        }
    }

    const float theta = static_cast<float>(p) * kTwoPi;
    const float pos = std::clamp(framePos, 0.0f, 1.0f);

    switch (bank) {
    case WavetableBankKind::BasicShapes: {
        // Morph smoothly across Sine -> Triangle -> Saw -> Pulse
        const float s0 = std::sin(theta);
        const float s1 = static_cast<float>(p < 0.5 ? (p * 4.0 - 1.0) : (3.0 - p * 4.0));
        const float s2 = static_cast<float>(2.0 * p - 1.0);
        const float s3 = std::tanh(std::sin(theta) * 4.5f);
        if (pos < 0.333f) {
            const float u = pos * 3.0f;
            return s0 + (s1 - s0) * u;
        }
        if (pos < 0.666f) {
            const float u = (pos - 0.333f) * 3.0f;
            return s1 + (s2 - s1) * u;
        }
        const float u = (pos - 0.666f) * 3.0f;
        return s2 + (s3 - s2) * u;
    }
    case WavetableBankKind::FormantVocal: {
        // Vocal formant sweep (1st..6th formant resonance under window)
        const float window = 0.5f - 0.5f * std::cos(theta);
        const float formantMult = 2.0f + pos * 7.0f;
        return std::sin(theta * formantMult) * window + std::sin(theta) * 0.35f;
    }
    case WavetableBankKind::PwmPulse: {
        const float duty = 0.08f + pos * 0.84f;
        const float raw = (static_cast<float>(p) < duty) ? 0.85f : -0.85f;
        return std::tanh(raw + std::sin(theta) * 0.25f);
    }
    case WavetableBankKind::FmMetallic: {
        const float index = 0.4f + pos * 5.2f;
        return std::sin(theta + index * std::sin(theta * 3.0f));
    }
    case WavetableBankKind::HarmonicOrgan: {
        // Additive drawbar morph
        return (std::sin(theta) * 0.50f +
                std::sin(theta * 2.0f) * (0.25f + 0.25f * (1.0f - pos)) +
                std::sin(theta * 3.0f) * (0.35f * pos) +
                std::sin(theta * 4.0f) * (0.25f * pos) +
                std::sin(theta * 6.0f) * (0.18f * pos * pos));
    }
    case WavetableBankKind::DigitalGrit:
    default: {
        const float foldGain = 1.0f + pos * 4.5f;
        return std::sin(std::sin(theta) * foldGain * kPi * 0.5f);
    }
    }
}

void WavetableSynthEngine::triggerEvent(const ScheduledMidiEvent& ev) {
    if (ev.type == ScheduledMidiEvent::Type::NoteOn && ev.data2 > 0) {
        size_t chosen = 0;
        float lowest = 2.0f;
        for (size_t i = 0; i < kMaxVoices; ++i) {
            if (!voices_[i].active) {
                chosen = i;
                break;
            }
            if (voices_[i].amp_env < lowest) {
                lowest = voices_[i].amp_env;
                chosen = i;
            }
        }
        Voice& v = voices_[chosen];
        if (!v.active) {
            v.unison_phases = {0.0, 0.25, 0.50, 0.75};
            v.svf_low = 0.0f;
            v.svf_band = 0.0f;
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

void WavetableSynthEngine::allNotesOff() {
    for (Voice& v : voices_) {
        v.active = false;
        v.gate = false;
        v.amp_env = 0.0f;
    }
    last_env_ = 0.0f;
}

float WavetableSynthEngine::renderSample(float sampleRate, float posMod, float warpMod,
                                         float cutoffMod) {
    const float sr = std::max(8000.0f, sampleRate);
    const float dt = 1.0f / sr;
    const float attRate = dt / std::max(0.001f, config_.attack);
    const float decRate = dt / std::max(0.005f, config_.decay);
    const float relRate = dt / std::max(0.005f, config_.release);

    const float effPos = std::clamp(config_.wave_pos + posMod * 0.5f, 0.0f, 1.0f);
    const float effWarp = std::clamp(config_.warp + warpMod * 0.5f, -0.95f, 0.95f);
    const int uniCount = std::clamp(config_.unison, 1, 4);
    static constexpr float kUniDetune[4] = {0.0f, -0.0085f, 0.0085f, -0.0155f};

    float mix = 0.0f;
    float peakEnv = 0.0f;

    for (Voice& v : voices_) {
        if (!v.active) continue;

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
                continue;
            }
        }

        if (v.filt_stage == 1) {
            v.filt_env += attRate;
            if (v.filt_env >= 1.0f) {
                v.filt_env = 1.0f;
                v.filt_stage = 2;
            }
        } else if (v.filt_stage == 2) {
            v.filt_env -= decRate * (1.0f - config_.sustain * 0.4f);
            if (v.filt_env <= config_.sustain * 0.4f) {
                v.filt_env = config_.sustain * 0.4f;
                v.filt_stage = 3;
            }
        } else if (v.filt_stage == 4) {
            v.filt_env = std::max(0.0f, v.filt_env - relRate);
        }

        const float baseFreq = midiNoteToHz(static_cast<float>(v.note));
        float oscSum = 0.0f;
        for (int u = 0; u < uniCount; ++u) {
            const float f = baseFreq * (1.0f + kUniDetune[u] * config_.detune);
            v.unison_phases[static_cast<size_t>(u)] += static_cast<double>(f) * dt;
            v.unison_phases[static_cast<size_t>(u)] -=
                std::floor(v.unison_phases[static_cast<size_t>(u)]);
            oscSum += sampleWavetable(config_.table, v.unison_phases[static_cast<size_t>(u)],
                                      effPos, effWarp);
        }
        oscSum /= std::sqrt(static_cast<float>(uniCount));

        // 2-pole oversampled State-Variable Filter
        const float cutHz = std::clamp(
            config_.cutoff * std::exp2((v.filt_env * config_.env_mod * 3.0f) + cutoffMod * 2.0f),
            40.0f, sr * 0.44f);
        const float fCoeff = 2.0f * std::sin(kPi * std::min(0.24f, cutHz / (sr * 2.0f)));
        const float damp = std::clamp(2.0f * (1.0f - config_.resonance * 0.92f), 0.1f, 2.0f);
        for (int step = 0; step < 2; ++step) {
            v.svf_low += fCoeff * v.svf_band;
            const float high = oscSum - v.svf_low - damp * v.svf_band;
            v.svf_band += fCoeff * high;
            v.svf_low = std::clamp(v.svf_low, -4.0f, 4.0f);
            v.svf_band = std::clamp(v.svf_band, -4.0f, 4.0f);
        }

        const float level = v.amp_env * v.velocity;
        peakEnv = std::max(peakEnv, level);
        mix += v.svf_low * level;
    }

    last_env_ = peakEnv;
    return std::tanh(mix * 0.8f) * config_.gain;
}

WavetableSynthConfig wavetableSynthConfigFromJson(const json& params) {
    WavetableSynthConfig cfg;
    const std::string tbl = paramStr(params, "table", "basic_shapes");
    if (tbl == "formant_vocal") cfg.table = WavetableBankKind::FormantVocal;
    else if (tbl == "pwm_pulse") cfg.table = WavetableBankKind::PwmPulse;
    else if (tbl == "fm_metallic") cfg.table = WavetableBankKind::FmMetallic;
    else if (tbl == "harmonic_organ") cfg.table = WavetableBankKind::HarmonicOrgan;
    else if (tbl == "digital_grit") cfg.table = WavetableBankKind::DigitalGrit;
    else cfg.table = WavetableBankKind::BasicShapes;

    cfg.wave_pos = std::clamp(paramNum(params, "wave_pos", 0.35f), 0.0f, 1.0f);
    cfg.warp = std::clamp(paramNum(params, "warp", 0.0f), -1.0f, 1.0f);
    cfg.unison = std::clamp(static_cast<int>(std::lround(paramNum(params, "unison", 2.0f))), 1, 4);
    cfg.detune = std::clamp(paramNum(params, "detune", 0.22f), 0.0f, 1.0f);
    cfg.cutoff = std::clamp(paramNum(params, "cutoff", 2800.0f), 40.0f, 12000.0f);
    cfg.resonance = std::clamp(paramNum(params, "resonance", 0.30f), 0.0f, 0.95f);
    cfg.env_mod = std::clamp(paramNum(params, "env_mod", 0.50f), 0.0f, 1.0f);
    cfg.attack = std::clamp(paramNum(params, "attack", 0.008f), 0.001f, 2.0f);
    cfg.decay = std::clamp(paramNum(params, "decay", 0.25f), 0.01f, 2.0f);
    cfg.sustain = std::clamp(paramNum(params, "sustain", 0.55f), 0.0f, 1.0f);
    cfg.release = std::clamp(paramNum(params, "release", 0.22f), 0.005f, 4.0f);
    cfg.gain = std::clamp(paramNum(params, "gain", 0.65f), 0.0f, 1.5f);
    return cfg;
}

// ============================================================================
// 3. TransientShaperEngine (ported from Infinite/src/audio/dsp/TransientShaperKernel.cpp)
// ============================================================================

void TransientShaperEngine::processStereoSample(float sampleRate, float inL, float inR, float& outL,
                                                float& outR, float attackMod, float sustainMod) {
    const float sr = std::max(8000.0f, sampleRate);
    const float dt = 1.0f / sr;
    const float speed = std::clamp(config_.speed, 0.2f, 3.0f);
    const float absIn = std::max(std::fabs(inL), std::fabs(inR));

    // Fast envelope (~1.2 ms attack, ~35 ms release)
    const float fastAtt = 1.0f - std::exp(-dt / (0.0012f / speed));
    const float fastRel = 1.0f - std::exp(-dt / (0.035f / speed));
    fast_env_ += (absIn - fast_env_) * ((absIn > fast_env_) ? fastAtt : fastRel);

    // Slow envelope (~22 ms attack, ~45 ms release) -> difference (fast - slow) isolates attack transient!
    const float slowAtt = 1.0f - std::exp(-dt / (0.022f / speed));
    const float slowRel = 1.0f - std::exp(-dt / (0.045f / speed));
    slow_env_ += (absIn - slow_env_) * ((absIn > slow_env_) ? slowAtt : slowRel);

    // Tail envelope (~8 ms attack, ~240 ms release) -> difference (tail - fast) isolates sustain tail!
    const float tailAtt = 1.0f - std::exp(-dt / (0.008f / speed));
    const float tailRel = 1.0f - std::exp(-dt / (0.240f / speed));
    tail_env_ += (absIn - tail_env_) * ((absIn > tail_env_) ? tailAtt : tailRel);

    const float denom = std::max(0.005f, fast_env_ + slow_env_ + 0.005f);
    const float transientSignal = std::clamp((fast_env_ - slow_env_) / denom, 0.0f, 1.0f);
    const float sustainSignal =
        std::clamp((tail_env_ - fast_env_) / std::max(0.005f, tail_env_ + 0.005f), 0.0f, 1.0f);

    const float effAtt = std::clamp(config_.attack + attackMod * 0.5f, -1.0f, 1.0f);
    const float effSus = std::clamp(config_.sustain + sustainMod * 0.5f, -1.0f, 1.0f);

    const float dbChange = (transientSignal * effAtt * 15.0f) + (sustainSignal * effSus * 15.0f);
    const float targetGain = std::exp2(dbChange * 0.16609640f); // 10^(dB / 20)
    smooth_gain_ += (targetGain - smooth_gain_) * 0.08f;

    float procL = inL * smooth_gain_ * config_.gain;
    float procR = inR * smooth_gain_ * config_.gain;
    if (config_.clip_guard) {
        procL = std::tanh(procL);
        procR = std::tanh(procR);
    }

    outL = procL;
    outR = procR;
    last_transient_ = std::clamp(transientSignal * 1.6f, 0.0f, 1.0f);
}

TransientShaperConfig transientShaperConfigFromJson(const json& params) {
    TransientShaperConfig cfg;
    cfg.attack = std::clamp(paramNum(params, "attack", 0.45f), -1.0f, 1.0f);
    cfg.sustain = std::clamp(paramNum(params, "sustain", 0.15f), -1.0f, 1.0f);
    cfg.speed = std::clamp(paramNum(params, "speed", 1.0f), 0.2f, 3.0f);
    cfg.clip_guard = paramBool(params, "clip_guard", true);
    cfg.gain = std::clamp(paramNum(params, "gain", 1.0f), 0.0f, 2.0f);
    return cfg;
}

// ============================================================================
// 4. AudioAnalyzeEngine (In-Graph Audio-to-Float Band & Onset Extractor)
// ============================================================================

float AudioAnalyzeEngine::processSample(float sampleRate, float inL, float inR) {
    const float sr = std::max(8000.0f, sampleRate);
    const float mono = (inL + inR) * 0.5f;

    // 3-band crossover: Sub/Bass (< 160 Hz), Mid (160..2400 Hz), High (> 2400 Hz)
    const float aSub = 1.0f - std::exp(-kTwoPi * 160.0f / sr);
    const float aMid = 1.0f - std::exp(-kTwoPi * 2400.0f / sr);
    lp_sub_ += (mono - lp_sub_) * aSub;
    lp_mid_ += (mono - lp_mid_) * aMid;

    const float subSig = std::fabs(lp_sub_);
    const float midSig = std::fabs(lp_mid_ - lp_sub_);
    const float highSig = std::fabs(mono - lp_mid_);
    const float fullSig = std::fabs(mono);

    const float releaseAlpha =
        1.0f - std::clamp(config_.smoothing, 0.0f, 0.98f) * 0.9985f - 0.001f;
    auto trackBand = [&](float& env, float input, float scale) {
        const float scaled = std::min(1.0f, input * config_.sensitivity * scale);
        if (scaled > env) env += (scaled - env) * 0.15f;
        else env += (scaled - env) * releaseAlpha;
    };

    trackBand(sub_env_, subSig, 2.2f);
    trackBand(mid_env_, midSig, 2.6f);
    trackBand(high_env_, highSig, 3.4f);
    trackBand(rms_env_, fullSig, 1.8f);

    // Onset transient detector
    fast_abs_ += (fullSig - fast_abs_) * 0.08f;
    slow_abs_ += (fullSig - slow_abs_) * 0.003f;
    const float onsetDiff = std::max(0.0f, fast_abs_ - slow_abs_ * 1.15f);
    trackBand(onset_env_, onsetDiff, 4.5f);

    switch (config_.mode) {
    case AnalyzeOutputMode::SubBass:
        return sub_env_;
    case AnalyzeOutputMode::Mid:
        return mid_env_;
    case AnalyzeOutputMode::High:
        return high_env_;
    case AnalyzeOutputMode::FullRms:
        return rms_env_;
    case AnalyzeOutputMode::Onset:
    default:
        return onset_env_;
    }
}

AudioAnalyzeConfig audioAnalyzeConfigFromJson(const json& params) {
    AudioAnalyzeConfig cfg;
    const std::string m = paramStr(params, "band", "onset");
    if (m == "sub_bass") cfg.mode = AnalyzeOutputMode::SubBass;
    else if (m == "mid") cfg.mode = AnalyzeOutputMode::Mid;
    else if (m == "high") cfg.mode = AnalyzeOutputMode::High;
    else if (m == "rms") cfg.mode = AnalyzeOutputMode::FullRms;
    else cfg.mode = AnalyzeOutputMode::Onset;

    cfg.sensitivity = std::clamp(paramNum(params, "sensitivity", 1.6f), 0.2f, 4.0f);
    cfg.smoothing = std::clamp(paramNum(params, "smoothing", 0.65f), 0.0f, 0.98f);
    return cfg;
}

} // namespace rona::core
