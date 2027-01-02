#include "nodes/modules/midi/midi_sequencer.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace rona::core {
namespace {

uint32_t hash32(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;
    return x != 0 ? x : 0x9E3779B9u;
}

float hash01(uint32_t seed, uint32_t salt) {
    const uint32_t h = hash32(seed ^ (salt * 0x9E3779B9u + 0x85EBCA6Bu));
    return static_cast<float>(h >> 8) * (1.0f / 16777216.0f);
}

float lerpF(float a, float b, float t) {
    const float lo = std::min(a, b);
    const float hi = std::max(a, b);
    return std::clamp(lo + (hi - lo) * std::clamp(t, 0.0f, 1.0f), lo, hi);
}

uint16_t scaleMaskFor(SequencerScale scale, uint16_t customMask) {
    switch (scale) {
    case SequencerScale::Chromatic:
        return 0x0FFFu; // all 12 semitones
    case SequencerScale::Major:
        // 0, 2, 4, 5, 7, 9, 11
        return (1u << 0) | (1u << 2) | (1u << 4) | (1u << 5) | (1u << 7) | (1u << 9) | (1u << 11);
    case SequencerScale::Minor:
        // 0, 2, 3, 5, 7, 8, 10
        return (1u << 0) | (1u << 2) | (1u << 3) | (1u << 5) | (1u << 7) | (1u << 8) | (1u << 10);
    case SequencerScale::Dorian:
        // 0, 2, 3, 5, 7, 9, 10
        return (1u << 0) | (1u << 2) | (1u << 3) | (1u << 5) | (1u << 7) | (1u << 9) | (1u << 10);
    case SequencerScale::Phrygian:
        // 0, 1, 3, 5, 7, 8, 10
        return (1u << 0) | (1u << 1) | (1u << 3) | (1u << 5) | (1u << 7) | (1u << 8) | (1u << 10);
    case SequencerScale::PentatonicMinor:
        // 0, 3, 5, 7, 10
        return (1u << 0) | (1u << 3) | (1u << 5) | (1u << 7) | (1u << 10);
    case SequencerScale::Blues:
        // 0, 3, 5, 6, 7, 10
        return (1u << 0) | (1u << 3) | (1u << 5) | (1u << 6) | (1u << 7) | (1u << 10);
    case SequencerScale::Pelog:
        // Javanese Pelog 7-tone (audited from PAN Gamelan Studio, 12-TET realization):
        // 0,1,3,6,7,8,9 (notes 1..7; measured ~0,143,296,568,675,796,947 cents).
        return (1u << 0) | (1u << 1) | (1u << 3) | (1u << 6) | (1u << 7) | (1u << 8) |
               (1u << 9);
    case SequencerScale::Slendro:
        // Javanese Slendro 5-tone (notes 1,2,3,5,6; 12-TET): 0,2,5,7,10
        return (1u << 0) | (1u << 2) | (1u << 5) | (1u << 7) | (1u << 10);
    case SequencerScale::PelogBem:
        // Pelog Bem (pathet without 7): notes 1..6 -> 0,1,3,6,7,8
        return (1u << 0) | (1u << 1) | (1u << 3) | (1u << 6) | (1u << 7) | (1u << 8);
    case SequencerScale::PelogBarang:
        // Pelog Barang (7 replaces 1): notes 2..7 -> 1,3,6,7,8,9
        return (1u << 1) | (1u << 3) | (1u << 6) | (1u << 7) | (1u << 8) | (1u << 9);
    case SequencerScale::Custom:
        return (customMask & 0x0FFFu) != 0 ? (customMask & 0x0FFFu) : 0x0001u;
    }
    return 0x0FFFu;
}

float jsonFloat(const nlohmann::json& p, const char* key, float fallback) {
    if (!p.is_object()) return fallback;
    const auto it = p.find(key);
    return (it != p.end() && it->is_number()) ? it->get<float>() : fallback;
}

bool jsonBool(const nlohmann::json& p, const char* key, bool fallback) {
    if (!p.is_object()) return fallback;
    const auto it = p.find(key);
    return (it != p.end() && it->is_boolean()) ? it->get<bool>() : fallback;
}

std::string jsonStr(const nlohmann::json& p, const char* key, const char* fallback) {
    if (!p.is_object()) return fallback;
    const auto it = p.find(key);
    return (it != p.end() && it->is_string()) ? it->get<std::string>() : std::string(fallback);
}

/// 2D Spatial rhythm skeleton: combines Euclidean spacing from `padX` (density) with
/// syncopated turnaround fills from `padY`.
bool spatialTrigger2D(uint32_t step, uint32_t totalSteps, float padX, float padY,
                      SequencerMode mode, uint32_t seed) {
    if (totalSteps == 0) return false;
    const float density = std::clamp(padX, 0.0f, 1.0f);
    const float fill = std::clamp(padY, 0.0f, 1.0f);
    if (density <= 0.01f && fill <= 0.01f) return false;

    const uint32_t targetPulses = std::clamp<uint32_t>(
        static_cast<uint32_t>(std::lround(density * static_cast<float>(totalSteps))),
        density > 0.02f ? 1u : 0u, totalSteps);

    // Bresenham Euclidean pulse check
    const bool euclideanHit =
        targetPulses > 0 && (((step * targetPulses) % totalSteps) < targetPulses);

    // Metric weight: downbeats (0, 4, 8, 12) strongest, off-beats (2, 6, 10, 14) medium,
    // 16th-note subdivisions (odd steps) driven by fill (padY).
    const bool isDownbeat = (step % 4 == 0);
    const bool isBackbeat = (step % 4 == 2);
    const bool isTurnaround = (step + 4 >= totalSteps);

    if (mode == SequencerMode::Drum) {
        if (isDownbeat && density >= 0.12f) return true;
        if (isBackbeat && (density >= 0.35f || fill >= 0.30f)) return true;
        if (euclideanHit) return true;
        const float fillThresh = isTurnaround ? (1.0f - fill * 0.90f) : (1.0f - fill * 0.65f);
        return hash01(seed, step + 101u) >= fillThresh;
    }
    if (mode == SequencerMode::Bassline) {
        if (step == 0 && density >= 0.10f) return true;
        if (euclideanHit) return true;
        return fill > 0.25f && hash01(seed, step + 211u) < (fill * 0.70f);
    }
    if (mode == SequencerMode::Melody) {
        // Melody leaves breathing room (rests) unless padY pushes arpeggio density high.
        if (euclideanHit && hash01(seed, step + 307u) < (0.55f + fill * 0.45f)) return true;
        return fill > 0.45f && isTurnaround && hash01(seed, step + 353u) < fill;
    }
    // Experimental: polymetric generative pulses
    if (euclideanHit) return true;
    return hash01(seed, step + 409u) < (density * 0.45f + fill * 0.55f);
}

} // namespace

SequencerMode parseSequencerMode(const std::string& text) {
    if (text == "bassline" || text == "Bassline") return SequencerMode::Bassline;
    if (text == "melody" || text == "Melody") return SequencerMode::Melody;
    if (text == "experimental" || text == "Experimental") return SequencerMode::Experimental;
    return SequencerMode::Drum;
}

const char* sequencerModeName(SequencerMode mode) {
    switch (mode) {
    case SequencerMode::Drum: return "drum";
    case SequencerMode::Bassline: return "bassline";
    case SequencerMode::Melody: return "melody";
    case SequencerMode::Experimental: return "experimental";
    }
    return "drum";
}

SequencerScale parseSequencerScale(const std::string& text) {
    // Normalize to lowercase alphanumerics so "Pelog Bem", "pelog-bem", "PelogBem", and
    // "pelog_bem" all resolve to the same scale token.
    std::string key;
    key.reserve(text.size());
    for (unsigned char ch : text) {
        if (ch == ' ' || ch == '_' || ch == '-') continue;
        key.push_back(static_cast<char>(std::tolower(ch)));
    }
    if (key == "chromatic") return SequencerScale::Chromatic;
    if (key == "major") return SequencerScale::Major;
    if (key == "minor") return SequencerScale::Minor;
    if (key == "dorian") return SequencerScale::Dorian;
    if (key == "phrygian") return SequencerScale::Phrygian;
    if (key == "pentatonic" || key == "pentatonicminor") return SequencerScale::PentatonicMinor;
    if (key == "blues") return SequencerScale::Blues;
    if (key == "pelog") return SequencerScale::Pelog;
    if (key == "slendro") return SequencerScale::Slendro;
    if (key == "pelogbem") return SequencerScale::PelogBem;
    if (key == "pelogbarang") return SequencerScale::PelogBarang;
    if (key == "custom") return SequencerScale::Custom;
    return SequencerScale::Minor;
}

const char* sequencerScaleName(SequencerScale scale) {
    switch (scale) {
    case SequencerScale::Chromatic: return "chromatic";
    case SequencerScale::Major: return "major";
    case SequencerScale::Minor: return "minor";
    case SequencerScale::Dorian: return "dorian";
    case SequencerScale::Phrygian: return "phrygian";
    case SequencerScale::PentatonicMinor: return "pentatonic";
    case SequencerScale::Blues: return "blues";
    case SequencerScale::Pelog: return "pelog";
    case SequencerScale::Slendro: return "slendro";
    case SequencerScale::PelogBem: return "pelog_bem";
    case SequencerScale::PelogBarang: return "pelog_barang";
    case SequencerScale::Custom: return "custom";
    }
    return "minor";
}

SequencerConfig sequencerConfigFromJson(const nlohmann::json& params) {
    SequencerConfig cfg;
    cfg.mode = parseSequencerMode(jsonStr(params, "mode", "drum"));
    cfg.scale = parseSequencerScale(jsonStr(params, "scale", "minor"));
    cfg.root_note = std::clamp(static_cast<int>(std::lround(jsonFloat(params, "root_note", 0.0f))), 0, 11);
    cfg.seed = static_cast<uint32_t>(std::max(1.0f, std::round(jsonFloat(params, "seed", 1.0f))));
    cfg.midi_channel = static_cast<uint8_t>(
        std::clamp(static_cast<int>(std::lround(jsonFloat(params, "channel", 1.0f))) - 1, 0, 15));
    cfg.midi_cc = static_cast<uint8_t>(
        std::clamp(static_cast<int>(std::lround(jsonFloat(params, "midi_cc", 74.0f))), 0, 127));

    cfg.steps = static_cast<uint32_t>(
        std::clamp(static_cast<int>(std::lround(jsonFloat(params, "steps", 16.0f))), 1, 32));
    cfg.pitch_steps = static_cast<uint32_t>(
        std::clamp(static_cast<int>(std::lround(jsonFloat(params, "pitch_steps",
                                                          static_cast<float>(cfg.steps)))),
                   1, 32));
    cfg.mod_steps = static_cast<uint32_t>(
        std::clamp(static_cast<int>(std::lround(jsonFloat(params, "mod_steps",
                                                          static_cast<float>(cfg.steps)))),
                   1, 32));
    cfg.rotation = std::clamp(static_cast<int32_t>(std::lround(jsonFloat(params, "rotation", 0.0f))), 0, 31);

    cfg.pad_x = std::clamp(jsonFloat(params, "pad_x", 0.55f), 0.0f, 1.0f);
    cfg.pad_y = std::clamp(jsonFloat(params, "pad_y", 0.35f), 0.0f, 1.0f);
    cfg.probability = std::clamp(jsonFloat(params, "probability", 0.85f), 0.0f, 1.0f);
    cfg.max_ratchet = static_cast<uint8_t>(
        std::clamp(static_cast<int>(std::lround(jsonFloat(params, "ratchet", 2.0f))), 1, 8));
    cfg.swing = std::clamp(jsonFloat(params, "swing", 0.0f), 0.0f, 0.75f);

    const float defaultMinPitch = (cfg.mode == SequencerMode::Bassline) ? 36.0f
                                  : (cfg.mode == SequencerMode::Melody) ? 60.0f
                                                                        : 36.0f;
    const float defaultMaxPitch = (cfg.mode == SequencerMode::Bassline) ? 55.0f
                                  : (cfg.mode == SequencerMode::Melody) ? 84.0f
                                                                        : 72.0f;
    cfg.pitch_min = static_cast<int16_t>(
        std::clamp(static_cast<int>(std::lround(jsonFloat(params, "pitch_min", defaultMinPitch))), 0, 127));
    cfg.pitch_max = static_cast<int16_t>(
        std::clamp(static_cast<int>(std::lround(jsonFloat(params, "pitch_max", defaultMaxPitch))), 0, 127));
    if (cfg.pitch_min > cfg.pitch_max) std::swap(cfg.pitch_min, cfg.pitch_max);

    cfg.vel_min = std::clamp(jsonFloat(params, "vel_min", 0.45f), 0.0f, 1.0f);
    cfg.vel_max = std::clamp(jsonFloat(params, "vel_max", 0.95f), 0.0f, 1.0f);
    if (cfg.vel_min > cfg.vel_max) std::swap(cfg.vel_min, cfg.vel_max);

    cfg.gate_min = std::clamp(jsonFloat(params, "gate_min", 0.25f), 0.05f, 1.0f);
    cfg.gate_max = std::clamp(jsonFloat(params, "gate_max", 0.80f), 0.05f, 1.0f);
    if (cfg.gate_min > cfg.gate_max) std::swap(cfg.gate_min, cfg.gate_max);

    const int32_t microSpread =
        std::clamp(static_cast<int32_t>(std::lround(jsonFloat(params, "micro_timing", 12.0f))), 0, 240);
    cfg.micro_min = -microSpread;
    cfg.micro_max = microSpread;

    cfg.lock_rhythm = jsonBool(params, "lock_rhythm", false);
    cfg.lock_pitch = jsonBool(params, "lock_pitch", false);
    cfg.lock_mod = jsonBool(params, "lock_mod", false);
    cfg.bipolar_mod = jsonBool(params, "bipolar_mod", false);
    return cfg;
}

int16_t quantizePitchToScale(float pitchNormalized, int16_t minNote, int16_t maxNote,
                             int rootNote, SequencerScale scale, uint16_t customMask) {
    const int lo = std::clamp<int>(std::min(minNote, maxNote), 0, 127);
    const int hi = std::clamp<int>(std::max(minNote, maxNote), 0, 127);
    const float t = std::clamp(pitchNormalized, 0.0f, 1.0f);
    const int target = static_cast<int>(std::lround(lo + (hi - lo) * t));
    const uint16_t mask = scaleMaskFor(scale, customMask);
    const int root = ((rootNote % 12) + 12) % 12;

    // Collect all valid scale notes in [lo, hi]; if none exist in that narrow window, search
    // outward to find the nearest valid note in [0, 127].
    int bestNote = target;
    int bestDist = 1000;
    for (int candidate = lo; candidate <= hi; ++candidate) {
        const int degree = ((candidate - root) % 12 + 12) % 12;
        if ((mask & (1u << degree)) != 0) {
            const int dist = std::abs(candidate - target);
            if (dist < bestDist) {
                bestDist = dist;
                bestNote = candidate;
            }
        }
    }
    if (bestDist < 1000) return static_cast<int16_t>(bestNote);

    for (int delta = 0; delta <= 12; ++delta) {
        for (int dir : {-1, 1}) {
            const int candidate = std::clamp(target + dir * delta, 0, 127);
            const int degree = ((candidate - root) % 12 + 12) % 12;
            if ((mask & (1u << degree)) != 0) return static_cast<int16_t>(candidate);
        }
    }
    return static_cast<int16_t>( std::clamp(target, 0, 127));
}

MidiSequencerEngine::MidiSequencerEngine() {
    regenerateLanes(true);
    initialized_ = true;
}

void MidiSequencerEngine::configure(const SequencerConfig& config) {
    if (!initialized_) {
        config_ = config;
        regenerateLanes(true);
        initialized_ = true;
        return;
    }

    const bool modeChanged = (config.mode != config_.mode);
    const bool patternParamsChanged =
        modeChanged || (config.seed != config_.seed) ||
        (config.scale != config_.scale) || (config.root_note != config_.root_note) ||
        (config.custom_scale_mask != config_.custom_scale_mask) ||
        (std::fabs(config.pad_x - config_.pad_x) > 1e-4f) ||
        (std::fabs(config.pad_y - config_.pad_y) > 1e-4f) ||
        (config.max_ratchet != config_.max_ratchet) ||
        (config.pitch_min != config_.pitch_min) || (config.pitch_max != config_.pitch_max) ||
        (std::fabs(config.vel_min - config_.vel_min) > 1e-4f) ||
        (std::fabs(config.vel_max - config_.vel_max) > 1e-4f) ||
        (std::fabs(config.gate_min - config_.gate_min) > 1e-4f) ||
        (std::fabs(config.gate_max - config_.gate_max) > 1e-4f) ||
        (config.micro_min != config_.micro_min) || (config.micro_max != config_.micro_max) ||
        (config.steps != config_.steps) || (config.pitch_steps != config_.pitch_steps) ||
        (config.mod_steps != config_.mod_steps);

    // Save current snapshot for the previous mode before switching.
    mode_snapshots_[static_cast<size_t>(config_.mode) & 3u] = current_;
    config_ = config;

    if (patternParamsChanged) {
        regenerateLanes(false);
    }
}

void MidiSequencerEngine::regenerateLanes(bool forceAll) {
    const uint32_t modeSalt = static_cast<uint32_t>(config_.mode) * 0x1F123BB5u;
    const uint32_t baseSeed = hash32(config_.seed ^ modeSalt);
    const uint32_t rhythmSteps = std::clamp<uint32_t>(config_.steps, 1u, kMaxSteps);

    const bool rebuildRhythm = forceAll || !current_.valid || !config_.lock_rhythm;
    const bool rebuildPitch = forceAll || !current_.valid || !config_.lock_pitch;
    const bool rebuildMod = forceAll || !current_.valid || !config_.lock_mod;

    // General MIDI Drum kit map for Drum mode (Kick, Snare, Closed Hat, Open Hat, Clap, Low Tom, Rim, Ride)
    static constexpr int16_t kDrumKitNotes[8] = {36, 38, 42, 46, 39, 45, 37, 51};

    for (uint32_t i = 0; i < kMaxSteps; ++i) {
        if (rebuildRhythm) {
            current_.active[i] =
                spatialTrigger2D(i, rhythmSteps, config_.pad_x, config_.pad_y, config_.mode, baseSeed);
            current_.trigger_roll[i] = hash01(baseSeed, i * 17u + 1u);

            // Ratchet: higher pad_y and turnaround steps increase sub-hit count up to max_ratchet
            uint8_t ratchet = 1;
            if (config_.max_ratchet > 1) {
                const float rRoll = hash01(baseSeed, i * 31u + 2u);
                const float ratchetChance =
                    (config_.mode == SequencerMode::Experimental) ? (0.30f + config_.pad_y * 0.55f)
                    : (config_.mode == SequencerMode::Drum)       ? (0.15f + config_.pad_y * 0.50f)
                                                                  : (config_.pad_y * 0.35f);
                if (rRoll < ratchetChance) {
                    const float depth = hash01(baseSeed, i * 43u + 3u);
                    ratchet = static_cast<uint8_t>(std::clamp<int>(
                        2 + static_cast<int>(std::floor(depth * (config_.max_ratchet - 1))),
                        1, config_.max_ratchet));
                }
            }
            current_.ratchet[i] = ratchet;

            // Velocity: downbeats and accented steps sit near vel_max
            const float vRand = hash01(baseSeed, i * 59u + 4u);
            const bool isAccent = (i % 4 == 0) || (vRand < config_.pad_y * 0.65f);
            const float vMix = isAccent ? lerpF(0.75f, 1.0f, vRand) : vRand;
            current_.velocity[i] = lerpF(config_.vel_min, config_.vel_max, vMix);

            // Gate ratio: Bassline favors punchy short gates or legato ties; Melody favors medium-long
            const float gRand = hash01(baseSeed, i * 71u + 5u);
            float gRatio = lerpF(config_.gate_min, config_.gate_max, gRand);
            if (config_.mode == SequencerMode::Drum) {
                gRatio = std::clamp(gRatio * 0.6f, 0.10f, 0.65f);
            } else if (config_.mode == SequencerMode::Bassline && gRand > 0.78f) {
                gRatio = std::min(0.98f, config_.gate_max); // tie / legato accent
            }
            current_.gate_ratio[i] = gRatio;

            // Micro-timing offset within [micro_min, micro_max]
            const float mRand = hash01(baseSeed, i * 83u + 6u);
            const int32_t mLo = std::min(config_.micro_min, config_.micro_max);
            const int32_t mHi = std::max(config_.micro_min, config_.micro_max);
            current_.micro_offset[i] = (i % 4 == 0 && config_.mode != SequencerMode::Experimental)
                                           ? 0
                                           : static_cast<int32_t>(std::lround(mLo + (mHi - mLo) * mRand));
        }

        if (rebuildPitch) {
            const float pRand = hash01(baseSeed ^ 0xA5A55A5Au, i * 97u + 7u);
            if (config_.mode == SequencerMode::Drum) {
                current_.pitch_norm[i] = pRand;
                // Map metric position + pad_y to drum voice (Kick on downbeats, Snare on backbeats, Hats/Perc between)
                int kitIdx = 2; // Closed Hat
                if (i % 4 == 0) kitIdx = 0; // Kick
                else if (i % 4 == 2) kitIdx = 1; // Snare
                else if (pRand < 0.25f) kitIdx = 3; // Open Hat
                else if (pRand > 0.75f) kitIdx = 4 + (static_cast<int>(i) % 4);
                current_.midi_note[i] = kDrumKitNotes[kitIdx & 7];
            } else if (config_.mode == SequencerMode::Bassline) {
                // Bassline: strong root lock on downbeats, octave jumps when pad_y is high
                const bool rootAnchor = (i % 4 == 0) || (pRand < (0.55f - config_.pad_y * 0.30f));
                float norm = pRand;
                if (rootAnchor) {
                    norm = 0.0f;
                } else if (pRand > 0.80f) {
                    norm = std::min(1.0f, 0.5f + config_.pad_y * 0.5f); // octave leap
                }
                current_.pitch_norm[i] = norm;
                if (rootAnchor) {
                    const int baseOct = (std::min(config_.pitch_min, config_.pitch_max) / 12) * 12;
                    int rootMidi = baseOct + (config_.root_note % 12);
                    if (rootMidi < std::min(config_.pitch_min, config_.pitch_max)) rootMidi += 12;
                    current_.midi_note[i] = static_cast<int16_t>(std::clamp(rootMidi, 0, 127));
                } else {
                    current_.midi_note[i] = quantizePitchToScale(
                        norm, config_.pitch_min, config_.pitch_max, config_.root_note,
                        config_.scale, config_.custom_scale_mask);
                }
            } else if (config_.mode == SequencerMode::Melody) {
                // Melody: smooth phrase arch contour + stepwise motion
                const float phrasePhase =
                    static_cast<float>(i % std::max(1u, config_.pitch_steps)) /
                    static_cast<float>(std::max(1u, config_.pitch_steps));
                const float arch = std::sin(phrasePhase * 3.14159265f);
                const float norm = std::clamp(0.55f * arch + 0.45f * pRand, 0.0f, 1.0f);
                current_.pitch_norm[i] = norm;
                current_.midi_note[i] = quantizePitchToScale(
                    norm, config_.pitch_min, config_.pitch_max, config_.root_note,
                    config_.scale, config_.custom_scale_mask);
            } else {
                // Experimental: full bounded range with scale quantization
                current_.pitch_norm[i] = pRand;
                current_.midi_note[i] = quantizePitchToScale(
                    pRand, config_.pitch_min, config_.pitch_max, config_.root_note,
                    config_.scale, config_.custom_scale_mask);
            }
        } else {
            // Even when pitch is locked, re-quantize if scale or pitch bounds were tightened
            if (config_.mode != SequencerMode::Drum) {
                current_.midi_note[i] = quantizePitchToScale(
                    current_.pitch_norm[i], config_.pitch_min, config_.pitch_max,
                    config_.root_note, config_.scale, config_.custom_scale_mask);
            }
        }

        if (rebuildMod) {
            const float modRand = hash01(baseSeed ^ 0x5A5AA5A5u, i * 113u + 8u);
            // Smooth + stepped hybrid modulation value in [0..1]
            const float accented = std::clamp(modRand * 0.7f + config_.pad_y * 0.3f, 0.0f, 1.0f);
            current_.mod_lane[i] = accented;
        }
    }

    current_.valid = true;
    mode_snapshots_[static_cast<size_t>(config_.mode) & 3u] = current_;
}

StepSignal MidiSequencerEngine::stepAt(uint32_t stepIndex) const {
    const uint32_t rLen = std::clamp<uint32_t>(config_.steps, 1u, kMaxSteps);
    const uint32_t pLen = (config_.mode == SequencerMode::Experimental)
                              ? std::clamp<uint32_t>(config_.pitch_steps, 1u, kMaxSteps)
                              : rLen;
    const uint32_t mLen = (config_.mode == SequencerMode::Experimental)
                              ? std::clamp<uint32_t>(config_.mod_steps, 1u, kMaxSteps)
                              : rLen;

    const uint32_t rot = static_cast<uint32_t>(std::max(0, config_.rotation));
    const uint32_t rIdx = (stepIndex + rot) % rLen;
    const uint32_t pIdx = (stepIndex + rot) % pLen;
    const uint32_t mIdx = (stepIndex + rot) % mLen;

    StepSignal sig;
    sig.active = current_.active[rIdx];
    sig.trigger = sig.active && (config_.probability >= 0.999f ||
                                 current_.trigger_roll[rIdx] <= config_.probability);
    sig.ratchet_count = std::clamp<uint8_t>(current_.ratchet[rIdx], 1u, config_.max_ratchet);
    sig.pitch_normalized = current_.pitch_norm[pIdx];
    sig.midi_note = current_.midi_note[pIdx];
    sig.velocity = current_.velocity[rIdx];
    sig.gate_ticks = static_cast<uint32_t>(
        std::max(6.0f, std::round(current_.gate_ratio[rIdx] * 240.0f)));
    sig.micro_offset_ticks = current_.micro_offset[rIdx];
    const float rawMod = current_.mod_lane[mIdx];
    sig.mod_value = config_.bipolar_mod ? (rawMod * 2.0f - 1.0f) : rawMod;
    return sig;
}

void MidiSequencerEngine::enqueuePendingEvent(const ScheduledMidiEvent& ev) {
    if (pending_count_ >= kMaxPendingEvents) {
        // Drop oldest non-NoteOff if full; never drop NoteOff
        for (size_t i = 0; i < pending_count_; ++i) {
            if (pending_[i].type != ScheduledMidiEvent::Type::NoteOff) {
                for (size_t j = i; j + 1 < pending_count_; ++j) pending_[j] = pending_[j + 1];
                --pending_count_;
                break;
            }
        }
        if (pending_count_ >= kMaxPendingEvents) return;
    }
    // Insert sorted by execute_tick (NoteOff before NoteOn at identical tick)
    size_t pos = pending_count_;
    while (pos > 0) {
        const ScheduledMidiEvent& prev = pending_[pos - 1];
        const bool before = (ev.execute_tick < prev.execute_tick) ||
                            (ev.execute_tick == prev.execute_tick &&
                             ev.type == ScheduledMidiEvent::Type::NoteOff &&
                             prev.type != ScheduledMidiEvent::Type::NoteOff);
        if (!before) break;
        pending_[pos] = prev;
        --pos;
    }
    pending_[pos] = ev;
    ++pending_count_;
}

void MidiSequencerEngine::registerVoiceOn(uint32_t voiceId, uint8_t channel, uint8_t note,
                                          uint64_t offTick, uint64_t nowTick) {
    // If the same (channel, note) is already active, emit an immediate NoteOff for the old
    // voice_id before starting the new voice so downstream synths never stack stuck notes.
    for (ActiveVoice& v : voices_) {
        if (v.active && v.channel == channel && v.note == note) {
            ScheduledMidiEvent cutoff;
            cutoff.execute_tick = nowTick;
            cutoff.type = ScheduledMidiEvent::Type::NoteOff;
            cutoff.channel = v.channel;
            cutoff.data1 = v.note;
            cutoff.data2 = 0;
            cutoff.voice_id = v.voice_id;
            enqueuePendingEvent(cutoff);
            v.active = false;
        }
    }

    size_t slot = 0;
    uint64_t earliestOff = UINT64_MAX;
    bool foundFree = false;
    for (size_t i = 0; i < kMaxActiveVoices; ++i) {
        if (!voices_[i].active) {
            slot = i;
            foundFree = true;
            break;
        }
        if (voices_[i].off_tick < earliestOff) {
            earliestOff = voices_[i].off_tick;
            slot = i;
        }
    }
    if (!foundFree && voices_[slot].active) {
        ScheduledMidiEvent stolenOff;
        stolenOff.execute_tick = nowTick;
        stolenOff.type = ScheduledMidiEvent::Type::NoteOff;
        stolenOff.channel = voices_[slot].channel;
        stolenOff.data1 = voices_[slot].note;
        stolenOff.data2 = 0;
        stolenOff.voice_id = voices_[slot].voice_id;
        enqueuePendingEvent(stolenOff);
    }

    voices_[slot] = ActiveVoice{true, voiceId, channel, note, offTick};

    ScheduledMidiEvent noteOff;
    noteOff.execute_tick = offTick;
    noteOff.type = ScheduledMidiEvent::Type::NoteOff;
    noteOff.channel = channel;
    noteOff.data1 = note;
    noteOff.data2 = 0;
    noteOff.voice_id = voiceId;
    enqueuePendingEvent(noteOff);
}

void MidiSequencerEngine::scheduleStepEvents(const ClockContext& clock, uint32_t stepIdx,
                                             uint64_t stepTick, uint32_t stepDurationTicks) {
    const StepSignal sig = stepAt(stepIdx);
    current_mod_value_ = sig.mod_value;

    // Schedule throttled MIDI CC for the modulation lane
    const float unipolarMod = config_.bipolar_mod ? (sig.mod_value * 0.5f + 0.5f) : sig.mod_value;
    const uint8_t ccVal = static_cast<uint8_t>(
        std::clamp(static_cast<int>(std::lround(unipolarMod * 127.0f)), 0, 127));
    if (stepTick >= last_cc_tick_ + config_.cc_throttle_ticks &&
        std::abs(static_cast<int>(ccVal) - static_cast<int>(last_cc_value_)) >= 1) {
        ScheduledMidiEvent ccEv;
        ccEv.execute_tick = stepTick;
        ccEv.type = ScheduledMidiEvent::Type::ControlChange;
        ccEv.channel = config_.midi_channel;
        ccEv.data1 = config_.midi_cc;
        ccEv.data2 = ccVal;
        ccEv.voice_id = 0;
        enqueuePendingEvent(ccEv);
        last_cc_tick_ = stepTick;
        last_cc_value_ = ccVal;
    }

    if (!sig.trigger) return;

    // Swing delays odd 16th steps; micro-timing shifts within bounded range
    const int64_t swingOffset =
        (stepIdx & 1u)
            ? static_cast<int64_t>(std::llround(clock.swing_amount * stepDurationTicks * 0.5f))
            : 0;
    const int64_t totalOffset = swingOffset + static_cast<int64_t>(sig.micro_offset_ticks);
    const uint64_t baseOnTick =
        (totalOffset < 0 && static_cast<uint64_t>(-totalOffset) > stepTick)
            ? stepTick
            : static_cast<uint64_t>(static_cast<int64_t>(stepTick) + totalOffset);

    const uint8_t ratchets = std::clamp<uint8_t>(sig.ratchet_count, 1u, 8u);
    const uint32_t subStepTicks = std::max<uint32_t>(8u, stepDurationTicks / ratchets);
    const uint32_t fullGateTicks = static_cast<uint32_t>(
        std::clamp<uint64_t>((static_cast<uint64_t>(sig.gate_ticks) * stepDurationTicks) / 240u,
                             4u, stepDurationTicks * 2u));

    for (uint8_t r = 0; r < ratchets; ++r) {
        const uint64_t onTick = baseOnTick + static_cast<uint64_t>(r) * subStepTicks;
        const uint32_t gateTicks = (ratchets > 1)
                                       ? std::max<uint32_t>(4u, (subStepTicks * 3u) / 4u)
                                       : fullGateTicks;
        const uint64_t offTick = onTick + gateTicks;
        const uint32_t voiceId = next_voice_id_++;

        // Slight velocity taper on ratchet sub-hits so rolls sound musical
        const float subVel = sig.velocity * (r == 0 ? 1.0f : std::max(0.45f, 1.0f - r * 0.08f));
        const uint8_t velByte = static_cast<uint8_t>(
            std::clamp(static_cast<int>(std::lround(subVel * 127.0f)), 1, 127));
        const uint8_t noteByte = static_cast<uint8_t>(std::clamp<int16_t>(sig.midi_note, 0, 127));

        registerVoiceOn(voiceId, config_.midi_channel, noteByte, offTick, onTick);

        ScheduledMidiEvent noteOn;
        noteOn.execute_tick = onTick;
        noteOn.type = ScheduledMidiEvent::Type::NoteOn;
        noteOn.channel = config_.midi_channel;
        noteOn.data1 = noteByte;
        noteOn.data2 = velByte;
        noteOn.voice_id = voiceId;
        enqueuePendingEvent(noteOn);
    }
}

size_t MidiSequencerEngine::evaluateTickRange(const ClockContext& clock, uint64_t startTick,
                                              uint64_t endTick, ScheduledMidiEvent* outEvents,
                                              size_t maxEvents, ModulationPacket* outMod) {
    if (!clock.is_playing) {
        const size_t flushed = flushActiveNotes(startTick, outEvents, maxEvents);
        if (outMod) {
            outMod->param_hash = config_.seed;
            outMod->value = current_mod_value_;
            outMod->midi_cc = config_.midi_cc;
            outMod->midi_channel = config_.midi_channel;
        }
        return flushed;
    }

    // If transport jumped backwards significantly (loop or restart), flush active notes.
    // A tiny difference (<= 32 ticks) is just float-to-tick rounding at audio block boundaries:
    // advance startTick to last_evaluated_tick_ so ticks stay strictly contiguous with zero
    // duplicate triggers or false resets.
    if (has_last_tick_ && startTick < last_evaluated_tick_) {
        if (last_evaluated_tick_ - startTick <= 32u) {
            startTick = last_evaluated_tick_;
        } else {
            pending_count_ = 0;
            for (ActiveVoice& v : voices_) {
                if (!v.active) continue;
                ScheduledMidiEvent offEv;
                offEv.execute_tick = startTick;
                offEv.type = ScheduledMidiEvent::Type::NoteOff;
                offEv.channel = v.channel;
                offEv.data1 = v.note;
                offEv.data2 = 0;
                offEv.voice_id = v.voice_id;
                enqueuePendingEvent(offEv);
                v.active = false;
            }
            last_cc_tick_ = 0;
        }
    }
    has_last_tick_ = true;
    if (endTick > last_evaluated_tick_) {
        last_evaluated_tick_ = endTick;
    }

    // 16th-note step = PPQ / 4 ticks (at 960 PPQ -> 240 ticks per step)
    const uint32_t ppq = std::max<uint32_t>(24u, clock.ppq);
    const uint32_t stepTicks = std::max<uint32_t>(6u, ppq / 4u);

    if (endTick > startTick) {
        const uint64_t firstStep = (startTick + stepTicks - 1u) / stepTicks;
        const uint64_t lastStepExclusive = (endTick + stepTicks - 1u) / stepTicks;
        for (uint64_t s = firstStep; s < lastStepExclusive; ++s) {
            const uint64_t stepTick = s * stepTicks;
            if (stepTick >= startTick && stepTick < endTick) {
                scheduleStepEvents(clock, static_cast<uint32_t>(s), stepTick, stepTicks);
            }
        }
    }

    // Drain all pending events whose execute_tick <= endTick
    size_t written = 0;
    size_t remaining = 0;
    for (size_t i = 0; i < pending_count_; ++i) {
        const ScheduledMidiEvent& ev = pending_[i];
        if (ev.execute_tick <= endTick && written < maxEvents) {
            if (outEvents) outEvents[written] = ev;
            ++written;
            if (ev.type == ScheduledMidiEvent::Type::NoteOff) {
                for (ActiveVoice& v : voices_) {
                    if (v.active && v.voice_id == ev.voice_id) {
                        v.active = false;
                        break;
                    }
                }
            }
        } else {
            pending_[remaining++] = ev;
        }
    }
    pending_count_ = remaining;

    if (outMod) {
        const uint32_t curStep = static_cast<uint32_t>((startTick / stepTicks));
        current_mod_value_ = stepAt(curStep).mod_value;
        outMod->param_hash = config_.seed;
        outMod->value = current_mod_value_;
        outMod->midi_cc = config_.midi_cc;
        outMod->midi_channel = config_.midi_channel;
    }
    return written;
}

size_t MidiSequencerEngine::flushActiveNotes(uint64_t currentTick, ScheduledMidiEvent* outEvents,
                                             size_t maxEvents) {
    size_t written = 0;
    for (ActiveVoice& v : voices_) {
        if (!v.active) continue;
        if (outEvents && written < maxEvents) {
            ScheduledMidiEvent offEv;
            offEv.execute_tick = currentTick;
            offEv.type = ScheduledMidiEvent::Type::NoteOff;
            offEv.channel = v.channel;
            offEv.data1 = v.note;
            offEv.data2 = 0;
            offEv.voice_id = v.voice_id;
            outEvents[written] = offEv;
        }
        if (written < maxEvents) ++written;
        v.active = false;
    }
    // Remove queued NoteOff/NoteOn events since all active voices have been flushed
    pending_count_ = 0;
    return written;
}

size_t MidiSequencerEngine::activeVoiceCount() const {
    size_t count = 0;
    for (const ActiveVoice& v : voices_) {
        if (v.active) ++count;
    }
    return count;
}

float MidiSequencerEngine::evaluateModulationAtBeat(double beat) const {
    const double positiveBeat = beat >= 0.0 ? beat : (beat - std::floor(beat));
    const uint32_t stepIdx = static_cast<uint32_t>(std::floor(positiveBeat * 4.0));
    const float frac = static_cast<float>(positiveBeat * 4.0 - std::floor(positiveBeat * 4.0));
    const float a = stepAt(stepIdx).mod_value;
    const float b = stepAt(stepIdx + 1u).mod_value;
    // Smooth 25% slew at the end of each step so visual parameter modulation stays fluid
    const float slew = std::clamp((frac - 0.75f) * 4.0f, 0.0f, 1.0f);
    return a + (b - a) * slew;
}

} // namespace rona::core
