#include "nodes/modules/audio/instrument/bassline_generator/bassline_generator.h"

#include <algorithm>
#include <cmath>

namespace rona::core {
namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 2.0f * kPi;

uint32_t blHash(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;
    return x != 0 ? x : 0x9E3779B9u;
}

float blRand(uint32_t seed, uint32_t salt) {
    return static_cast<float>(blHash(seed ^ (salt * 0x9E3779B9u + 0x85EBCA6Bu)) & 0xFFFFFFu) /
           16777215.0f;
}

uint16_t blScaleMask(SequencerScale scale) {
    switch (scale) {
    case SequencerScale::Chromatic: return 0x0FFFu;
    case SequencerScale::Major:
        return (1u << 0) | (1u << 2) | (1u << 4) | (1u << 5) | (1u << 7) | (1u << 9) |
               (1u << 11);
    case SequencerScale::Minor:
        return (1u << 0) | (1u << 2) | (1u << 3) | (1u << 5) | (1u << 7) | (1u << 8) |
               (1u << 10);
    case SequencerScale::Dorian:
        return (1u << 0) | (1u << 2) | (1u << 3) | (1u << 5) | (1u << 7) | (1u << 9) |
               (1u << 10);
    case SequencerScale::Phrygian:
        return (1u << 0) | (1u << 1) | (1u << 3) | (1u << 5) | (1u << 7) | (1u << 8) |
               (1u << 10);
    case SequencerScale::PentatonicMinor:
        return (1u << 0) | (1u << 3) | (1u << 5) | (1u << 7) | (1u << 10);
    case SequencerScale::Blues:
        return (1u << 0) | (1u << 3) | (1u << 5) | (1u << 6) | (1u << 7) | (1u << 10);
    case SequencerScale::Pelog:
        return (1u << 0) | (1u << 1) | (1u << 3) | (1u << 6) | (1u << 7) | (1u << 8) |
               (1u << 9);
    case SequencerScale::Slendro:
        return (1u << 0) | (1u << 2) | (1u << 5) | (1u << 7) | (1u << 10);
    case SequencerScale::PelogBem:
        return (1u << 0) | (1u << 1) | (1u << 3) | (1u << 6) | (1u << 7) | (1u << 8);
    case SequencerScale::PelogBarang:
        return (1u << 1) | (1u << 3) | (1u << 6) | (1u << 7) | (1u << 8) | (1u << 9);
    case SequencerScale::Custom:
        return (1u << 0) | (1u << 2) | (1u << 3) | (1u << 5) | (1u << 7) | (1u << 8) |
               (1u << 10);
    }
    return 0x0AB5u;
}

std::vector<int> scaleDegrees(SequencerScale scale, uint16_t customMask) {
    const uint16_t mask = (scale == SequencerScale::Custom && (customMask & 0x0FFFu) != 0)
                              ? static_cast<uint16_t>(customMask & 0x0FFFu)
                              : blScaleMask(scale);
    std::vector<int> out;
    for (int i = 0; i < 12; ++i) {
        if (mask & (1u << i)) out.push_back(i);
    }
    if (out.size() < 5) out = {0, 2, 3, 5, 7, 8, 10};
    return out;
}

int pitchAtDegree(int basePitch, const std::vector<int>& degrees, int degree) {
    if (degrees.empty()) return basePitch;
    const int n = static_cast<int>(degrees.size());
    int oct = degree / n;
    int idx = degree % n;
    if (idx < 0) {
        idx += n;
        --oct;
    }
    int pitch = basePitch + oct * 12 + degrees[static_cast<size_t>(idx)];
    return std::clamp(pitch, 12, 84);
}

float midiHz(int note) {
    return 440.0f * std::exp2(static_cast<float>(note - 69) / 12.0f);
}

struct GenreProfile {
    BasslineGenre genre = BasslineGenre::TechHouse;
    const char* id = "tech_house";
    const char* name = "Tech House";
    float kickHz = 40.0f;
    float bassRatio = 1.65f;
    std::array<float, 16> pulse{};
    std::array<uint8_t, 16> kick{};
    float gateSteps = 0.72f;
    float octaveJump = 0.22f;
    float sidechain = 0.58f;
    float duckRecovery = 0.32f;
    float wobbleCycles = 0.0f;
    float wobbleDepth = 0.0f;
    float postDrive = 0.15f;
    float cutoffBase = 520.0f;
    float resoBase = 0.34f;
    float driveBase = 0.28f;
    float subBase = 0.25f;
    float midBase = 0.62f;
    float decayBase = 0.28f;
    float sustain = 0.38f;
    float releaseBase = 0.12f;
    float filterEnv = 0.58f;
    float detune = 6.0f;
    SynthWave osc1 = SynthWave::Saw;
    SynthWave osc2 = SynthWave::Saw;
};

const std::array<GenreProfile, 8>& genreProfiles() {
    static const std::array<GenreProfile, 8> kProfiles = [] {
        std::array<GenreProfile, 8> p{};

        // 1. Tech House: deep 40 Hz kick, bass above it with syncopated bounce.
        p[0] = GenreProfile{
            BasslineGenre::TechHouse, "tech_house", "Tech House", 40.0f, 1.65f,
            {0.40f, 0.0f, 0.0f, 0.80f, 0.0f, 0.0f, 0.90f, 0.0f,
             0.0f, 0.0f, 0.80f, 0.0f, 0.70f, 0.0f, 0.85f, 0.0f},
            {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0},
            0.72f, 0.22f, 0.58f, 0.32f, 0.0f, 0.0f, 0.15f,
            520.0f, 0.34f, 0.28f, 0.25f, 0.62f, 0.28f, 0.38f, 0.12f, 0.58f, 6.0f,
            SynthWave::Saw, SynthWave::Saw};

        // 2. Techno: 55 Hz kick + rumble; bass thin/mid-focused, strong duck.
        p[1] = GenreProfile{
            BasslineGenre::Techno, "techno", "Techno / Peak Time", 55.0f, 1.75f,
            {0.35f, 0.0f, 0.90f, 0.25f, 0.42f, 0.0f, 0.85f, 0.0f,
             0.35f, 0.0f, 0.90f, 0.25f, 0.42f, 0.0f, 0.85f, 0.0f},
            {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0},
            0.68f, 0.30f, 0.72f, 0.30f, 0.0f, 0.0f, 0.22f,
            430.0f, 0.42f, 0.34f, 0.12f, 0.64f, 0.24f, 0.32f, 0.11f, 0.68f, 9.0f,
            SynthWave::Saw, SynthWave::Square};

        // 3. Melodic Techno: rolling 16th ostinato over a kick-dominated low end.
        p[2] = GenreProfile{
            BasslineGenre::MelodicTechno, "melodic_techno", "Melodic Techno / House", 48.0f,
            1.55f,
            {0.92f, 0.55f, 0.78f, 0.55f, 0.92f, 0.55f, 0.78f, 0.55f,
             0.92f, 0.55f, 0.78f, 0.55f, 0.92f, 0.55f, 0.78f, 0.55f},
            {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0},
            0.78f, 0.48f, 0.62f, 0.34f, 0.0f, 0.0f, 0.12f,
            620.0f, 0.38f, 0.26f, 0.22f, 0.66f, 0.22f, 0.45f, 0.14f, 0.60f, 8.0f,
            SynthWave::Saw, SynthWave::Saw};

        // 4. Dubstep / Bass: half-time, huge sustained sub + distorted wobble growl.
        p[3] = GenreProfile{
            BasslineGenre::Dubstep, "dubstep", "Dubstep / Bass", 45.0f, 1.15f,
            {0.95f, 0.0f, 0.0f, 0.35f, 0.0f, 0.0f, 0.92f, 0.0f,
             0.0f, 0.0f, 0.88f, 0.0f, 0.0f, 0.0f, 0.45f, 0.0f},
            {1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0},
            2.20f, 0.18f, 0.30f, 0.36f, 2.0f, 0.65f, 0.45f,
            320.0f, 0.48f, 0.45f, 0.78f, 0.55f, 0.30f, 0.62f, 0.18f, 0.82f, 12.0f,
            SynthWave::Saw, SynthWave::Square};

        // 5. Drum & Bass: tight two-step kick, octave-split sub + mid bass around it.
        p[4] = GenreProfile{
            BasslineGenre::DrumAndBass, "drum_and_bass", "Drum & Bass", 55.0f, 1.25f,
            {0.85f, 0.0f, 0.35f, 0.70f, 0.0f, 0.0f, 0.58f, 0.0f,
             0.30f, 0.0f, 0.90f, 0.0f, 0.0f, 0.45f, 0.66f, 0.0f},
            {1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0},
            0.95f, 0.42f, 0.55f, 0.24f, 0.15f, 0.16f, 0.30f,
            560.0f, 0.42f, 0.36f, 0.82f, 0.58f, 0.20f, 0.32f, 0.10f, 0.72f, 11.0f,
            SynthWave::Saw, SynthWave::Square};

        // 6. Trance / Psytrance: short half-beat kick leaves room for offbeat bass.
        p[5] = GenreProfile{
            BasslineGenre::Trance, "trance", "Trance / Psytrance", 55.0f, 1.50f,
            {0.0f, 0.0f, 0.98f, 0.18f, 0.0f, 0.0f, 0.98f, 0.18f,
             0.0f, 0.0f, 0.98f, 0.18f, 0.0f, 0.0f, 0.98f, 0.28f},
            {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0},
            0.85f, 0.10f, 0.52f, 0.28f, 0.0f, 0.0f, 0.22f,
            820.0f, 0.40f, 0.32f, 0.45f, 0.66f, 0.20f, 0.36f, 0.10f, 0.74f, 7.0f,
            SynthWave::Saw, SynthWave::Saw};

        // 7. Afro House: short kick, syncopated sustained bass with soft ducking.
        p[6] = GenreProfile{
            BasslineGenre::AfroHouse, "afro_house", "Afro House", 42.0f, 1.50f,
            {0.55f, 0.0f, 0.45f, 0.72f, 0.0f, 0.0f, 0.88f, 0.0f,
             0.50f, 0.0f, 0.45f, 0.70f, 0.0f, 0.0f, 0.88f, 0.0f},
            {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0},
            1.10f, 0.34f, 0.36f, 0.26f, 0.0f, 0.0f, 0.16f,
            480.0f, 0.34f, 0.28f, 0.42f, 0.60f, 0.34f, 0.52f, 0.15f, 0.55f, 6.0f,
            SynthWave::Saw, SynthWave::Saw};

        // 8. Hard Dance / Hardcore: kick owns lows, distorted mid/high bass.
        p[7] = GenreProfile{
            BasslineGenre::HardDance, "hard_dance", "Hard Dance / Hardcore", 60.0f, 1.70f,
            {0.35f, 0.0f, 0.92f, 0.25f, 0.35f, 0.0f, 0.92f, 0.25f,
             0.35f, 0.0f, 0.92f, 0.25f, 0.35f, 0.0f, 0.92f, 0.25f},
            {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0},
            0.70f, 0.25f, 0.58f, 0.26f, 0.0f, 0.0f, 0.65f,
            1400.0f, 0.46f, 0.58f, 0.16f, 0.72f, 0.18f, 0.30f, 0.09f, 0.82f, 14.0f,
            SynthWave::Saw, SynthWave::Square};

        return p;
    }();
    return kProfiles;
}

const GenreProfile& profileFor(BasslineGenre genre) {
    const auto& all = genreProfiles();
    for (const GenreProfile& p : all) {
        if (p.genre == genre) return p;
    }
    return all[0];
}

float paramNum(const json& p, const char* key, float fallback) {
    if (!p.is_object()) return fallback;
    const auto it = p.find(key);
    return (it != p.end() && it->is_number()) ? it->get<float>() : fallback;
}

std::string paramText(const json& p, const char* key, const char* fallback) {
    if (!p.is_object()) return fallback;
    const auto it = p.find(key);
    return (it != p.end() && it->is_string()) ? it->get<std::string>() : std::string(fallback);
}

int chooseBasePitch(int root, float targetHz) {
    int best = 36;
    float bestScore = 1e9f;
    const float target = std::max(10.0f, targetHz);
    for (int oct = 1; oct <= 5; ++oct) {
        const int p = std::clamp(root + oct * 12, 12, 72);
        const float score = std::fabs(std::log2(midiHz(p) / target));
        if (score < bestScore) {
            bestScore = score;
            best = p;
        }
    }
    return best;
}

} // namespace

BasslineGenre parseBasslineGenre(const std::string& text) {
    if (text == "techno" || text == "Techno") return BasslineGenre::Techno;
    if (text == "melodic_techno" || text == "melodic-techno")
        return BasslineGenre::MelodicTechno;
    if (text == "dubstep" || text == "Dubstep") return BasslineGenre::Dubstep;
    if (text == "drum_and_bass" || text == "drum-and-bass" || text == "dnb")
        return BasslineGenre::DrumAndBass;
    if (text == "trance" || text == "psytrance") return BasslineGenre::Trance;
    if (text == "afro_house" || text == "afro-house") return BasslineGenre::AfroHouse;
    if (text == "hard_dance" || text == "hard-dance" || text == "hardcore")
        return BasslineGenre::HardDance;
    return BasslineGenre::TechHouse;
}

const char* basslineGenreId(BasslineGenre genre) {
    switch (genre) {
    case BasslineGenre::TechHouse: return "tech_house";
    case BasslineGenre::Techno: return "techno";
    case BasslineGenre::MelodicTechno: return "melodic_techno";
    case BasslineGenre::Dubstep: return "dubstep";
    case BasslineGenre::DrumAndBass: return "drum_and_bass";
    case BasslineGenre::Trance: return "trance";
    case BasslineGenre::AfroHouse: return "afro_house";
    case BasslineGenre::HardDance: return "hard_dance";
    }
    return "tech_house";
}

const char* basslineGenreName(BasslineGenre genre) { return profileFor(genre).name; }

BasslineConfig basslineConfigFromJson(const nlohmann::json& params) {
    BasslineConfig cfg;
    cfg.genre = parseBasslineGenre(paramText(params, "genre", "tech_house"));
    cfg.kick_hz = std::clamp(paramNum(params, "kick_hz", 0.0f), 0.0f, 120.0f);
    cfg.root_note = std::clamp(
        static_cast<int>(std::lround(paramNum(params, "root_note", 0.0f))), 0, 11);
    cfg.scale = parseSequencerScale(paramText(params, "scale", "minor"));
    cfg.custom_scale_mask = static_cast<uint16_t>(std::clamp(
        static_cast<int>(std::lround(paramNum(params, "custom_scale_mask", 2733.0f))), 0, 4095));
    cfg.bars = std::clamp(static_cast<int>(std::lround(paramNum(params, "bars", 1.0f))), 1, 4);
    cfg.density = std::clamp(paramNum(params, "density", 0.5f), 0.0f, 1.0f);
    cfg.variation = std::clamp(paramNum(params, "variation", 0.25f), 0.0f, 1.0f);
    cfg.octave_jump = std::clamp(paramNum(params, "octave_jump", 0.45f), 0.0f, 1.0f);
    cfg.swing = std::clamp(paramNum(params, "swing", 0.0f), 0.0f, 0.5f);
    cfg.gate = std::clamp(paramNum(params, "gate", 1.0f), 0.25f, 1.75f);
    cfg.sidechain = std::clamp(paramNum(params, "sidechain", 0.55f), 0.0f, 1.0f);
    cfg.tone = std::clamp(paramNum(params, "tone", 0.5f), 0.0f, 1.0f);
    cfg.drive = std::clamp(paramNum(params, "drive", 0.35f), 0.0f, 1.0f);
    cfg.resonance = std::clamp(paramNum(params, "resonance", 0.35f), 0.0f, 0.95f);
    cfg.sub_level = std::clamp(paramNum(params, "sub_level", 0.5f), 0.0f, 1.0f);
    cfg.mid_level = std::clamp(paramNum(params, "mid_level", 0.5f), 0.0f, 1.0f);
    cfg.decay = std::clamp(paramNum(params, "decay", 0.30f), 0.04f, 1.2f);
    cfg.release = std::clamp(paramNum(params, "release", 0.18f), 0.01f, 1.0f);
    cfg.gain = std::clamp(paramNum(params, "gain", 0.65f), 0.0f, 1.5f);
    cfg.seed = static_cast<uint32_t>(
        std::max(1.0f, std::round(paramNum(params, "seed", 1.0f))));
    cfg.midi_channel = static_cast<uint8_t>(std::clamp(
        static_cast<int>(std::lround(paramNum(params, "channel", 1.0f))) - 1, 0, 15));
    return cfg;
}

void BasslineGeneratorEngine::configure(const BasslineConfig& config) {
    config_ = config;
    config_.root_note = std::clamp(config_.root_note, 0, 11);
    config_.bars = std::clamp(config_.bars, 1, 4);
    config_.density = std::clamp(config_.density, 0.0f, 1.0f);
    config_.variation = std::clamp(config_.variation, 0.0f, 1.0f);
    config_.octave_jump = std::clamp(config_.octave_jump, 0.0f, 1.0f);
    config_.swing = std::clamp(config_.swing, 0.0f, 0.5f);
    config_.gate = std::clamp(config_.gate, 0.25f, 1.75f);
    config_.sidechain = std::clamp(config_.sidechain, 0.0f, 1.0f);
    config_.tone = std::clamp(config_.tone, 0.0f, 1.0f);
    config_.drive = std::clamp(config_.drive, 0.0f, 1.0f);
    config_.resonance = std::clamp(config_.resonance, 0.0f, 0.95f);
    config_.sub_level = std::clamp(config_.sub_level, 0.0f, 1.0f);
    config_.mid_level = std::clamp(config_.mid_level, 0.0f, 1.0f);
    config_.decay = std::clamp(config_.decay, 0.04f, 1.2f);
    config_.release = std::clamp(config_.release, 0.01f, 1.0f);
    config_.gain = std::clamp(config_.gain, 0.0f, 1.5f);
    config_.seed = std::max(1u, config_.seed);

    const GenreProfile& profile = profileFor(config_.genre);
    loopBeats_ = static_cast<double>(config_.bars) * 4.0;
    kickHz_ = config_.kick_hz > 0.0f ? config_.kick_hz : profile.kickHz;
    kickMask_ = profile.kick;
    if (config_.sidechain <= 0.55f) {
        duckAmount_ = profile.sidechain * (config_.sidechain / 0.55f);
    } else {
        const float t = (config_.sidechain - 0.55f) / 0.45f;
        duckAmount_ = profile.sidechain + (1.0f - profile.sidechain) * t;
    }
    duckAmount_ = std::clamp(duckAmount_, 0.0f, 1.0f);
    duckRecovery_ = std::max(0.08f, profile.duckRecovery);
    wobbleCycles_ = profile.wobbleCycles;
    wobbleDepth_ = profile.wobbleDepth;
    postDrive_ = profile.postDrive;
    basePitch_ = chooseBasePitch(config_.root_note, kickHz_ * profile.bassRatio);

    voice_.allNotesOff();
    configureVoice();
    buildPattern();
    lastEnvelope_ = 0.0f;
}

void BasslineGeneratorEngine::configureVoice() {
    const GenreProfile& p = profileFor(config_.genre);
    ModelDSynthConfig m;
    m.osc1_wave = p.osc1;
    m.osc2_wave = p.osc2;
    m.osc3_wave = SynthWave::Sine;
    m.osc1_oct = 0;
    m.osc2_oct = 0;
    m.osc3_oct = -1; // octave-split sub layer under the mid bass
    m.osc2_detune = p.detune;
    m.osc3_detune = 0.0f;
    const float mid = std::clamp(p.midBase + (config_.mid_level - 0.5f) * 0.9f, 0.0f, 1.0f);
    const float sub = std::clamp(p.subBase + (config_.sub_level - 0.5f) * 0.9f, 0.0f, 1.0f);
    m.osc1_vol = mid;
    m.osc2_vol = mid * 0.62f;
    m.osc3_vol = sub;
    m.noise_amount = 0.008f;
    m.filter_mode = LadderFilterMode::Lowpass;
    m.cutoff =
        std::clamp(p.cutoffBase * std::exp2((config_.tone - 0.5f) * 3.0f), 40.0f, 9000.0f);
    m.resonance = std::clamp(p.resoBase + (config_.resonance - 0.35f) * 0.6f, 0.0f, 0.95f);
    m.filter_drive = std::clamp(p.driveBase + (config_.drive - 0.35f) * 0.8f, 0.0f, 1.0f);
    m.filter_env = p.filterEnv;
    m.kbd_track = 0.55f;
    m.attack = 0.003f;
    m.decay = std::clamp(config_.decay * (p.decayBase / 0.30f), 0.02f, 1.6f);
    m.sustain = p.sustain;
    m.release = std::clamp(config_.release * (p.releaseBase / 0.18f), 0.01f, 1.2f);
    m.gain = config_.gain;
    voice_.configure(m);
}

void BasslineGeneratorEngine::buildPattern() {
    notes_.clear();
    const GenreProfile& p = profileFor(config_.genre);
    const std::vector<int> degrees = scaleDegrees(config_.scale, config_.custom_scale_mask);
    const int degCount = static_cast<int>(degrees.size());
    const uint32_t seed = config_.seed;
    const int bars = config_.bars;

    for (int bar = 0; bar < bars; ++bar) {
        const int chordDeg = (bars > 1 && bar % 4 == 2)
                                 ? 4
                                 : ((bars > 1 && bar % 4 == 3) ? 3 : 0);

        struct PendingNote {
            int step = 0;
            BasslineNote note;
        };
        std::vector<PendingNote> barNotes;
        std::array<bool, 16> used{};
        for (int s = 0; s < 16; ++s) {
            const float weight = p.pulse[static_cast<size_t>(s)];
            if (weight <= 0.001f) continue;
            const uint32_t salt = static_cast<uint32_t>(bar * 131 + s * 7 + 17);
            const float prob =
                std::clamp(weight * (0.38f + config_.density * 1.24f), 0.0f, 1.0f);
            if (blRand(seed, salt) >= prob) continue;
            // Light randomization: only weak steps can drop out with variation.
            if (weight < 0.80f && blRand(seed, salt + 1u) < config_.variation * 0.12f) continue;

            const bool strong = (s % 4 == 0) || weight >= 0.85f;
            int deg = chordDeg;
            if (!strong) {
                const float jumpChance = std::clamp(
                    p.octaveJump * (0.45f + config_.octave_jump * 1.1f), 0.0f, 1.0f);
                const float roll = blRand(seed, salt + 2u);
                if (roll < jumpChance) {
                    deg += degCount; // octave leap
                } else if (roll < jumpChance + 0.16f) {
                    deg += 4; // fifth
                } else if (config_.variation > 0.0f &&
                           blRand(seed, salt + 3u) < config_.variation * 0.14f) {
                    deg += 2; // passing third
                }
            }
            const int pitch = pitchAtDegree(basePitch_, degrees, deg);
            const float lenSteps =
                p.gateSteps * (strong ? 1.08f : 0.90f) *
                (0.88f + blRand(seed, salt + 4u) * 0.24f) * config_.gate;
            double start = static_cast<double>(bar) * 4.0 + static_cast<double>(s) * 0.25;
            if ((s & 1) != 0) start += static_cast<double>(config_.swing) * 0.16;
            const double len = std::max(0.045, static_cast<double>(lenSteps) * 0.25);
            const float vel =
                std::clamp((strong ? 0.93f : 0.74f) +
                               (blRand(seed, salt + 5u) - 0.5f) *
                                   (0.10f + config_.variation * 0.14f),
                           0.15f, 1.0f);
            PendingNote pn;
            pn.step = s;
            pn.note = BasslineNote{start, len, pitch, vel};
            barNotes.push_back(pn);
            used[static_cast<size_t>(s)] = true;
        }

        // 4-bar (or last-bar) pickup fill: diatonic walk into the next bar/loop.
        if (config_.variation > 0.001f && bar == bars - 1 &&
            blRand(seed, static_cast<uint32_t>(9000 + bar)) < config_.variation * 0.75f) {
            const int fillSteps[2] = {14, 15};
            for (int k = 0; k < 2; ++k) {
                const int s = fillSteps[k];
                if (used[static_cast<size_t>(s)]) continue;
                const double start =
                    static_cast<double>(bar) * 4.0 + static_cast<double>(s) * 0.25;
                const int deg = chordDeg + (k == 0 ? 2 : 4);
                PendingNote pn;
                pn.step = s;
                pn.note = BasslineNote{
                    start, 0.12, pitchAtDegree(basePitch_, degrees, deg),
                    static_cast<float>(k == 0 ? 0.62 : 0.74)};
                barNotes.push_back(pn);
                used[static_cast<size_t>(s)] = true;
            }
        }

        if (barNotes.empty()) {
            PendingNote pn;
            pn.step = 0;
            pn.note = BasslineNote{static_cast<double>(bar) * 4.0, 0.2,
                                   pitchAtDegree(basePitch_, degrees, chordDeg), 0.85f};
            barNotes.push_back(pn);
        }
        std::sort(barNotes.begin(), barNotes.end(),
                  [](const PendingNote& a, const PendingNote& b) { return a.step < b.step; });
        for (size_t i = 0; i < barNotes.size(); ++i) {
            BasslineNote note = barNotes[i].note;
            const double loopEnd = loopBeats_;
            double maxLen = loopEnd - note.start - 0.02;
            if (i + 1 < barNotes.size()) {
                maxLen = std::min(maxLen, barNotes[i + 1].note.start - note.start - 0.02);
            }
            note.length = std::clamp(note.length, 0.04, std::max(0.04, maxLen));
            notes_.push_back(note);
        }
    }
}

void BasslineGeneratorEngine::evaluateTickRange(uint64_t startTick, uint64_t endTick,
                                                uint32_t ppq,
                                                std::vector<ScheduledMidiEvent>& out,
                                                float& modOut) const {
    if (loopBeats_ <= 1e-6 || ppq == 0 || notes_.empty() || endTick <= startTick) return;
    const double startBeat = static_cast<double>(startTick) / static_cast<double>(ppq);
    const double endBeat = static_cast<double>(endTick) / static_cast<double>(ppq);
    const long long firstPass = static_cast<long long>(std::floor(startBeat / loopBeats_)) - 1;
    const long long lastPass = static_cast<long long>(std::floor(endBeat / loopBeats_)) + 1;
    const size_t startCount = out.size();
    for (long long pass = firstPass; pass <= lastPass; ++pass) {
        const double baseBeat = static_cast<double>(pass) * loopBeats_;
        for (const BasslineNote& note : notes_) {
            const long long onTick =
                static_cast<long long>(std::llround((baseBeat + note.start) * ppq));
            const long long offTick = static_cast<long long>(
                std::llround((baseBeat + note.start + note.length) * ppq));
            if (onTick >= static_cast<long long>(startTick) &&
                onTick < static_cast<long long>(endTick) && onTick >= 0) {
                ScheduledMidiEvent ev;
                ev.execute_tick = static_cast<uint64_t>(onTick);
                ev.type = ScheduledMidiEvent::Type::NoteOn;
                ev.channel = static_cast<uint8_t>(config_.midi_channel & 0x0Fu);
                ev.data1 = static_cast<uint8_t>(std::clamp(note.pitch, 0, 127));
                ev.data2 = static_cast<uint8_t>(std::clamp(
                    static_cast<int>(std::lround(note.velocity * 127.0f)), 1, 127));
                out.push_back(ev);
                modOut = std::max(modOut, note.velocity);
            }
            if (offTick >= static_cast<long long>(startTick) &&
                offTick < static_cast<long long>(endTick) && offTick >= 0) {
                ScheduledMidiEvent ev;
                ev.execute_tick = static_cast<uint64_t>(offTick);
                ev.type = ScheduledMidiEvent::Type::NoteOff;
                ev.channel = static_cast<uint8_t>(config_.midi_channel & 0x0Fu);
                ev.data1 = static_cast<uint8_t>(std::clamp(note.pitch, 0, 127));
                ev.data2 = 0;
                out.push_back(ev);
            }
        }
    }
    if (out.size() > startCount + 1) {
        std::stable_sort(out.begin() + static_cast<std::ptrdiff_t>(startCount), out.end(),
                         [](const ScheduledMidiEvent& a, const ScheduledMidiEvent& b) {
                             if (a.execute_tick != b.execute_tick)
                                 return a.execute_tick < b.execute_tick;
                             const int aOrder =
                                 a.type == ScheduledMidiEvent::Type::NoteOff ? 0 : 1;
                             const int bOrder =
                                 b.type == ScheduledMidiEvent::Type::NoteOff ? 0 : 1;
                             return aOrder < bOrder;
                         });
    }
}

void BasslineGeneratorEngine::triggerEvent(const ScheduledMidiEvent& ev) {
    voice_.triggerEvent(ev);
}

void BasslineGeneratorEngine::allNotesOff() {
    voice_.allNotesOff();
    lastEnvelope_ = 0.0f;
}

float BasslineGeneratorEngine::duckGainAtBeat(double beat) const {
    if (duckAmount_ <= 0.0001f || loopBeats_ <= 1e-6) return 1.0f;
    double local = std::fmod(beat, loopBeats_);
    if (local < 0.0) local += loopBeats_;
    double bestDt = 1e9;
    for (int s = 0; s < 16; ++s) {
        if (!kickMask_[static_cast<size_t>(s)]) continue;
        double dt = local - static_cast<double>(s) * 0.25;
        if (dt < 0.0) dt += loopBeats_;
        if (dt < bestDt) bestDt = dt;
    }
    if (bestDt > 1e8) return 1.0f;
    const float tau = std::max(0.03f, duckRecovery_ / 3.0f);
    if (bestDt > static_cast<double>(tau) * 6.0) return 1.0f;
    const float env = static_cast<float>(std::exp(-bestDt / static_cast<double>(tau)));
    return std::clamp(1.0f - duckAmount_ * env, 0.0f, 1.0f);
}

float BasslineGeneratorEngine::basePitchHz() const { return midiHz(basePitch_); }

float BasslineGeneratorEngine::renderSample(float sampleRate, float beat, float toneMod,
                                            float resoMod, float driveMod) {
    const float wobble =
        wobbleCycles_ > 0.0001f
            ? std::sin(beat * kTwoPi * wobbleCycles_) * wobbleDepth_
            : 0.0f;
    float sample = voice_.renderSample(sampleRate, toneMod + wobble, resoMod, driveMod);
    if (postDrive_ > 0.001f) {
        const float g = 1.0f + postDrive_ * 2.2f;
        sample = std::tanh(sample * g) / std::tanh(g);
    }
    const float duck = duckGainAtBeat(static_cast<double>(beat));
    sample *= duck;
    lastEnvelope_ = std::clamp(voice_.lastEnvelope() * duck, 0.0f, 1.0f);
    return std::clamp(sample, -1.0f, 1.0f);
}

} // namespace rona::core
