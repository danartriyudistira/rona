#include "nodes/modules/midi/midi_clip_tools.h"

#include "nodes/modules/audio/instrument/bassline_generator/bassline_generator.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>
#include <set>
#include <unordered_set>

namespace rona::core {
namespace {

constexpr double kMinNoteLen = 0.03125; // 1/128 note

struct SplitMixRng {
    uint64_t state = 1;
    explicit SplitMixRng(uint64_t seed) : state(seed ? seed : 0x9E3779B97F4A7C15ULL) {}

    uint64_t nextU64() {
        uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        return z ^ (z >> 31);
    }

    double next01() {
        return static_cast<double>(nextU64() >> 11) * (1.0 / 9007199254740992.0);
    }

    int nextInt(int loInclusive, int hiExclusive) {
        if (hiExclusive <= loInclusive) return loInclusive;
        const uint64_t span = static_cast<uint64_t>(hiExclusive - loInclusive);
        return loInclusive + static_cast<int>(nextU64() % span);
    }
};

int posMod(int a, int m) {
    if (m <= 0) return 0;
    const int r = a % m;
    return r < 0 ? r + m : r;
}

MidiClipNote makeNote(int pitch, double start, double len, double vel, float chance = 1.0f) {
    MidiClipNote n;
    n.pitch = std::clamp(pitch, 0, 127);
    n.start = std::max(0.0, start);
    n.length = std::max(kMinNoteLen, len);
    n.velocity = static_cast<float>(std::clamp(vel, 0.02, 1.0));
    n.chance = std::clamp(chance, 0.0f, 1.0f);
    return n;
}

int fitRegister(int pitch, int lo, int hi) {
    while (pitch < lo) pitch += 12;
    while (pitch > hi) pitch -= 12;
    return std::clamp(pitch, 0, 127);
}

template <typename T>
void partialShuffle(std::vector<T>& items, double amount, SplitMixRng& rng) {
    if (items.size() < 2 || amount <= 0.0) return;
    for (size_t i = items.size() - 1; i > 0; --i) {
        if (rng.next01() <= amount) {
            const size_t j = static_cast<size_t>(rng.nextInt(0, static_cast<int>(i + 1)));
            std::swap(items[i], items[j]);
        }
    }
}

std::vector<bool> bjorklundEuclid(int steps, int pulses, int rotation) {
    steps = std::clamp(steps, 1, 64);
    pulses = std::clamp(pulses, 0, steps);
    std::vector<bool> out(static_cast<size_t>(steps), false);
    if (pulses <= 0) return out;
    for (int i = 0; i < steps; ++i) {
        const bool hit = ((i * pulses) % steps) < pulses;
        const int dst = posMod(i + rotation, steps);
        out[static_cast<size_t>(dst)] = hit;
    }
    return out;
}

double bendCurve(double t, double tension) {
    t = std::clamp(t, 0.0, 1.0);
    if (std::fabs(tension) < 1e-6) return t;
    const double p = std::pow(3.0, -tension);
    return std::pow(t, p);
}

double sCurve(double t, double amount) {
    t = std::clamp(t, 0.0, 1.0);
    const double k = 1.0 + std::clamp(amount, -0.95, 2.0) * 2.0;
    if (t < 0.5) return 0.5 * std::pow(2.0 * t, k);
    return 1.0 - 0.5 * std::pow(2.0 * (1.0 - t), k);
}

struct ScaleSpec {
    const char* name;
    uint16_t mask; // bit i = semitone i in scale
};

constexpr std::array<ScaleSpec, 25> kScales = {{
    {"Major", 0b101010110101u},           // 0,2,4,5,7,9,11
    {"Natural Minor", 0b010110101101u},   // 0,2,3,5,7,8,10
    {"Dorian", 0b011010101101u},          // 0,2,3,5,7,9,10
    {"Phrygian", 0b010110101011u},        // 0,1,3,5,7,8,10
    {"Lydian", 0b101011010101u},          // 0,2,4,6,7,9,11
    {"Mixolydian", 0b011010110101u},      // 0,2,4,5,7,9,10
    {"Harmonic Minor", 0b100110101101u},  // 0,2,3,5,7,8,11
    {"Pentatonic Minor", 0b010010101001u},// 0,3,5,7,10
    // Audited against PAN Gamelan Studio (pangamelanid-bit.github.io/studio.html):
    // laras Slendro (1,2,3,5,6) and laras Pelog (1..7, with Bem/Barang pathet subsets).
    {"Pelog", 0b001111001011u},           // 0,1,3,6,7,8,9 (7-tone: 1,2,3,4,5,6,7)
    {"Slendro", 0b010010100101u},         // 0,2,5,7,10 (1,2,3,5,6)
    // Arabic maqamat adapted to 12-TET (quarter tones rounded to nearest semitone).
    {"Maqam Hijaz", 0b010110110011u},     // 0,1,4,5,7,8,10 (Phrygian dominant)
    {"Maqam Nahawand", 0b100110101101u},  // 0,2,3,5,7,8,11 (harmonic minor)
    {"Maqam Kurd", 0b010110101011u},      // 0,1,3,5,7,8,10 (Phrygian)
    {"Maqam Bayati", 0b010110101101u},    // 0,2,3,5,7,8,10 (natural-minor 12-TET)
    // Persian dastgah (12-TET approximations of koron/sori quarter tones).
    {"Dastgah Shur", 0b010110101011u},    // 0,1,3,5,7,8,10
    {"Dastgah Mahur", 0b101010110101u},   // 0,2,4,5,7,9,11
    {"Dastgah Chahargah", 0b100110110101u}, // 0,2,4,5,7,8,11 (harmonic major)
    // Indian ragas (12-TET aroha/avaroha approximation).
    {"Raga Bhairav", 0b100110110011u},    // 0,1,4,5,7,8,11
    {"Raga Bhairavi", 0b010110101011u},   // 0,1,3,5,7,8,10
    {"Raga Yaman", 0b101011010101u},      // 0,2,4,6,7,9,11 (Lydian)
    {"Raga Bhupali", 0b001010010101u},    // 0,2,4,7,9 (pentatonic major)
    {"Raga Kafi", 0b011010101101u},       // 0,2,3,5,7,9,10 (Dorian)
    {"Raga Kirwani", 0b100110101101u},    // 0,2,3,5,7,8,11 (harmonic minor)
    // Javanese pathet subsets from PAN Gamelan Studio (Panerusan Pelog):
    // Bem = notes 1..6 (no 7); Barang = notes 2..7 (7 replaces 1).
    {"Pelog Bem", 0b000111001011u},       // 0,1,3,6,7,8
    {"Pelog Barang", 0b001111001010u},    // 1,3,6,7,8,9
}};

constexpr std::array<const char*, 12> kKeyNames = {
    "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};

// --- Genre Book (Shared by MidiPartGenerator & DrumPatternGenerator) --------

using Step16 = std::array<double, 16>;

Step16 makePulse(std::initializer_list<std::pair<int, double>> hits) {
    Step16 a{};
    for (const auto& [st, p] : hits) {
        if (st >= 0 && st < 16)
            a[static_cast<size_t>(st)] = std::max(a[static_cast<size_t>(st)], std::clamp(p, 0.0, 1.0));
    }
    return a;
}

Step16 makeGrid(double floorVal, std::initializer_list<std::pair<int, double>> hits) {
    Step16 a{};
    a.fill(std::clamp(floorVal, 0.0, 1.0));
    for (const auto& [st, p] : hits) {
        if (st >= 0 && st < 16)
            a[static_cast<size_t>(st)] = std::max(a[static_cast<size_t>(st)], std::clamp(p, 0.0, 1.0));
    }
    return a;
}

Step16 makeEvery(double p) {
    Step16 a{};
    a.fill(std::clamp(p, 0.0, 1.0));
    return a;
}

struct UnifiedGenreBookEntry {
    const char* id;
    const char* name;
    // Part data
    Step16 bassPulse;
    double bassGate;
    double bassJump;
    std::array<int, 4> progA;
    std::array<int, 4> progB;
    int padVoices;
    bool padSeventh;
    double padGate;
    double padPerBar;
    Step16 melodyRhythm;
    double melodyRest;
    int melodyRange;
    int melodyMotifBars;
    // Drum data
    Step16 kick;
    Step16 snare;
    Step16 ghost;
    Step16 clap;
    Step16 rim;
    Step16 hat;
    Step16 openHat;
    Step16 perc;
    double crash0;
};

const std::vector<UnifiedGenreBookEntry>& genreBook() {
    static const std::vector<UnifiedGenreBookEntry> kBook = {
        {"house", "House",
         makePulse({{0, .25}, {2, .95}, {6, .95}, {10, .95}, {14, .95}}), .22, .20,
         {0, 5, 2, 6}, {0, 3, 5, 4}, 3, false, .95, 1.0,
         makePulse({{0, .30}, {2, .70}, {4, .35}, {6, .70}, {8, .30}, {10, .75}, {12, .35}, {14, .70}}), .35, 7, 1,
         makePulse({{0, 1}, {4, 1}, {8, 1}, {12, 1}, {14, .2}}), makePulse({{4, 1}, {12, 1}}),
         makePulse({{6, .15}, {14, .15}}), makePulse({{4, .9}, {12, .9}}), Step16{},
         makeEvery(.9), makePulse({{2, .75}, {6, .75}, {10, .75}, {14, .75}}), makeEvery(.25), 1.0},

        {"techno", "Techno",
         makeGrid(.50, {{0, 1}, {4, .90}, {8, 1}, {12, .90}}), .18, .12,
         {0, 0, 5, 3}, {0, 0, 1, 5}, 3, false, 1.0, 1.0,
         makeGrid(.30, {{0, .90}, {4, .60}, {8, .85}, {12, .60}}), .55, 5, 1,
         makePulse({{0, 1}, {4, 1}, {8, 1}, {12, 1}, {6, .15}, {14, .15}}), makePulse({{4, .85}, {12, .85}}),
         Step16{}, Step16{}, Step16{},
         makeEvery(.95), makePulse({{2, .35}, {6, .35}, {10, .35}, {14, .35}}), makeEvery(.12), .8},

        {"tech-house", "Tech House",
         makePulse({{0, .40}, {3, .80}, {6, .90}, {10, .80}, {12, .70}, {14, .85}}), .20, .22,
         {0, 5, 3, 4}, {0, 3, 5, 4}, 3, true, .60, 2.0,
         makePulse({{0, .30}, {3, .60}, {6, .70}, {10, .70}, {13, .50}}), .50, 7, 1,
         makePulse({{0, 1}, {4, 1}, {8, 1}, {12, 1}, {3, .2}, {11, .2}}), makePulse({{4, 1}, {12, 1}}),
         makePulse({{6, .15}, {14, .15}}), makePulse({{4, .8}, {12, .8}}), Step16{},
         makeEvery(.85), makePulse({{2, .65}, {6, .65}, {10, .65}, {14, .65}}), makeEvery(.30), .8},

        {"deep-house", "Deep House",
         makePulse({{0, .30}, {2, .85}, {6, .90}, {10, .90}, {12, .40}, {14, .80}}), .30, .18,
         {0, 3, 5, 4}, {0, 5, 2, 6}, 4, true, 1.0, 1.0,
         makePulse({{0, .40}, {2, .50}, {4, .40}, {6, .55}, {8, .40}, {10, .50}, {12, .40}, {14, .55}}), .50, 7, 2,
         makePulse({{0, 1}, {4, 1}, {8, 1}, {12, 1}, {10, .1}}), makePulse({{4, 1}, {12, 1}}),
         makePulse({{14, .2}}), makePulse({{4, .7}, {12, .7}}), Step16{},
         makePulse({{0, .8}, {2, .6}, {4, .8}, {6, .6}, {8, .8}, {10, .6}, {12, .8}, {14, .6}}),
         makePulse({{2, .6}, {6, .6}, {10, .6}, {14, .6}}), makeEvery(.20), .7},

        {"hip-hop", "Hip-Hop",
         makePulse({{0, .95}, {3, .30}, {6, .90}, {10, .85}, {14, .50}}), .55, .12,
         {0, 5, 3, 4}, {0, 3, 4, 5}, 3, true, 1.0, 1.0,
         makePulse({{0, .60}, {3, .35}, {6, .40}, {10, .40}, {14, .30}}), .60, 5, 1,
         makePulse({{0, 1}, {6, .9}, {10, .8}, {3, .3}, {11, .25}, {14, .2}}), makePulse({{4, 1}, {12, 1}}),
         makePulse({{2, .25}, {6, .2}, {10, .25}, {14, .3}}), Step16{}, Step16{},
         makePulse({{0, .9}, {2, .8}, {4, .9}, {6, .8}, {8, .9}, {10, .8}, {12, .9}, {14, .8}}),
         Step16{}, Step16{}, .5},

        {"trap", "Trap",
         makePulse({{0, 1}, {3, .25}, {6, .90}, {10, .85}, {14, .30}}), .80, .05,
         {0, 5, 2, 6}, {0, 1, 5, 4}, 3, true, 1.0, 1.0,
         makePulse({{0, .80}, {4, .30}, {7, .40}, {10, .50}, {14, .35}}), .60, 5, 1,
         makePulse({{0, 1}, {6, .9}, {10, .8}, {3, .35}, {7, .35}, {14, .25}}), makePulse({{4, 1}, {12, 1}}),
         makePulse({{7, .2}, {15, .2}}), Step16{}, Step16{},
         makeEvery(1.0), Step16{}, Step16{}, .8},

        {"drill", "Drill",
         makePulse({{0, 1}, {3, .50}, {6, .90}, {10, .85}, {14, .40}}), .60, .10,
         {0, 1, 5, 4}, {0, 5, 2, 6}, 3, true, 1.0, 1.0,
         makePulse({{0, .70}, {3, .40}, {6, .50}, {10, .50}, {14, .40}}), .55, 5, 1,
         makePulse({{0, 1}, {6, .9}, {10, .8}, {3, .35}, {7, .35}, {14, .25}}), makePulse({{4, 1}, {12, .9}}),
         makePulse({{7, .2}, {15, .2}}), Step16{}, Step16{},
         makeEvery(1.0), Step16{}, Step16{}, .8},

        {"dnb", "Drum & Bass",
         makePulse({{0, .95}, {3, .70}, {6, .40}, {10, .90}, {14, .50}}), .35, .25,
         {0, 5, 3, 4}, {0, 3, 5, 4}, 4, true, 1.0, 1.0,
         makeGrid(.35, {{0, .90}, {3, .60}, {6, .70}, {10, .85}, {14, .60}}), .45, 7, 2,
         makePulse({{0, 1}, {10, .95}, {3, .2}, {6, .3}, {14, .2}}), makePulse({{4, 1}, {12, 1}}),
         makePulse({{6, .2}, {14, .2}}), Step16{}, Step16{},
         makePulse({{0, .8}, {2, .7}, {4, .8}, {6, .7}, {8, .8}, {10, .7}, {12, .8}, {14, .7}}),
         Step16{}, makeEvery(.20), .9},

        {"breakbeat", "Breakbeat",
         makePulse({{0, .90}, {4, .50}, {6, .80}, {10, .80}, {12, .50}, {14, .70}}), .30, .20,
         {0, 3, 5, 4}, {0, 5, 3, 4}, 3, false, .80, 2.0,
         makeGrid(.35, {{0, .80}, {4, .60}, {6, .70}, {10, .80}, {14, .60}}), .50, 7, 1,
         makePulse({{0, 1}, {10, .9}, {3, .3}, {6, .35}, {12, .2}, {15, .15}}), makePulse({{4, 1}, {12, 1}}),
         makePulse({{2, .15}, {7, .25}, {15, .25}}), Step16{}, Step16{},
         makePulse({{0, .85}, {2, .7}, {4, .85}, {6, .7}, {8, .85}, {10, .7}, {12, .85}, {14, .7}}),
         Step16{}, makeEvery(.15), .7},

        {"disco", "Disco",
         makePulse({{0, 1}, {2, .80}, {4, .90}, {6, .80}, {8, .95}, {10, .80}, {12, .90}, {14, .80}}), .22, .35,
         {0, 4, 5, 3}, {0, 3, 5, 4}, 3, true, .35, 2.0,
         makePulse({{0, .70}, {2, .50}, {4, .65}, {6, .50}, {8, .70}, {10, .50}, {12, .65}, {14, .50}}), .30, 7, 1,
         makePulse({{0, 1}, {4, 1}, {8, 1}, {12, 1}}), makePulse({{4, 1}, {12, 1}}),
         Step16{}, makePulse({{4, .8}, {12, .8}}), Step16{},
         makeEvery(.85), makePulse({{2, .85}, {6, .85}, {10, .85}, {14, .85}}),
         makePulse({{2, .5}, {6, .5}, {10, .5}, {14, .5}}), .8},

        {"funk", "Funk",
         makePulse({{0, .90}, {3, .70}, {6, .85}, {8, .75}, {10, .70}, {13, .60}, {15, .50}}), .20, .30,
         {0, 3, 5, 4}, {0, 4, 3, 5}, 3, true, .28, 2.0,
         makeGrid(.40, {{0, .80}, {3, .60}, {6, .70}, {8, .60}, {11, .50}, {14, .60}}), .45, 7, 1,
         makePulse({{0, 1}, {3, .7}, {6, .8}, {8, .9}, {11, .6}, {2, .25}, {7, .3}, {10, .3}, {14, .2}}),
         makePulse({{4, 1}, {12, 1}}), makePulse({{2, .2}, {6, .25}, {10, .25}, {14, .2}}), Step16{}, Step16{},
         makeEvery(.7), makePulse({{2, .15}, {6, .15}, {10, .15}, {14, .15}}),
         makePulse({{2, .3}, {6, .3}, {10, .3}, {14, .3}}), .6},

        {"rock", "Rock",
         makePulse({{0, 1}, {2, .70}, {4, .90}, {6, .70}, {8, 1}, {10, .70}, {12, .90}, {14, .70}}), .40, .15,
         {0, 4, 5, 3}, {0, 3, 5, 4}, 3, false, 1.0, 1.0,
         makeGrid(.35, {{0, .85}, {4, .70}, {8, .80}, {12, .70}}), .55, 7, 2,
         makePulse({{0, 1}, {8, 1}, {6, .3}, {10, .3}, {14, .2}}), makePulse({{4, 1}, {12, 1}}),
         Step16{}, Step16{}, Step16{},
         makePulse({{0, .9}, {2, .8}, {4, .9}, {6, .8}, {8, .9}, {10, .8}, {12, .9}, {14, .8}}),
         Step16{}, Step16{}, .9},

        {"pop", "Pop",
         makePulse({{0, 1}, {4, .90}, {8, .95}, {12, .90}, {14, .50}}), .45, .15,
         {0, 4, 5, 3}, {0, 3, 5, 4}, 4, false, 1.0, 1.0,
         makePulse({{0, .70}, {2, .50}, {4, .60}, {8, .70}, {10, .50}, {12, .60}}), .40, 7, 2,
         makePulse({{0, 1}, {8, 1}, {4, .2}, {12, .2}}), makePulse({{4, 1}, {12, 1}}),
         Step16{}, makePulse({{4, .5}, {12, .5}}), Step16{},
         makePulse({{0, .9}, {2, .8}, {4, .9}, {6, .8}, {8, .9}, {10, .8}, {12, .9}, {14, .8}}),
         makePulse({{2, .4}, {6, .4}, {10, .4}, {14, .4}}),
         makePulse({{2, .3}, {6, .3}, {10, .3}, {14, .3}}), .8},

        {"reggaeton", "Reggaeton",
         makePulse({{0, 1}, {3, .50}, {4, .80}, {8, 1}, {11, .50}, {12, .80}}), .40, .12,
         {0, 5, 3, 4}, {0, 3, 5, 4}, 3, false, .80, 2.0,
         makePulse({{0, .60}, {3, .50}, {6, .50}, {8, .60}, {11, .50}, {14, .50}}), .50, 5, 1,
         makePulse({{0, 1}, {4, .85}, {8, 1}, {12, .85}, {6, .2}, {14, .2}}), makePulse({{4, .7}, {12, .7}}),
         Step16{}, makePulse({{3, .5}, {6, .5}, {11, .5}, {14, .5}}),
         makePulse({{3, .75}, {6, .75}, {11, .75}, {14, .75}}),
         makePulse({{0, .8}, {2, .7}, {4, .8}, {6, .7}, {8, .8}, {10, .7}, {12, .8}, {14, .7}}),
         Step16{}, Step16{}, .7},

        {"latin", "Latin",
         makePulse({{0, .90}, {3, .70}, {6, .80}, {8, .85}, {10, .70}, {14, .60}}), .28, .30,
         {0, 3, 5, 4}, {0, 4, 3, 5}, 3, true, .50, 2.0,
         makeGrid(.35, {{0, .80}, {3, .60}, {6, .60}, {8, .70}, {10, .55}, {14, .60}}), .45, 7, 2,
         makePulse({{0, 1}, {6, .8}, {8, .8}, {11, .6}, {3, .3}, {10, .25}, {14, .2}}),
         makePulse({{4, .5}, {12, .5}}), Step16{}, Step16{},
         makePulse({{0, .5}, {3, .6}, {6, .5}, {10, .6}, {12, .5}}),
         makePulse({{0, .7}, {2, .6}, {4, .7}, {6, .6}, {8, .7}, {10, .6}, {12, .7}, {14, .6}}),
         Step16{}, makePulse({{2, .4}, {5, .5}, {8, .4}, {11, .5}, {14, .4}}), .6},

        {"afrobeat", "Afrobeat",
         makePulse({{0, .90}, {3, .75}, {6, .85}, {8, .90}, {10, .70}, {14, .65}}), .30, .22,
         {0, 3, 5, 4}, {0, 5, 3, 4}, 3, true, .55, 2.0,
         makePulse({{0, .70}, {2, .50}, {3, .55}, {6, .60}, {8, .70}, {10, .50}, {11, .55}, {14, .60}}), .40, 7, 2,
         makePulse({{0, 1}, {4, .9}, {8, 1}, {12, .85}, {3, .3}, {6, .25}, {10, .3}, {14, .2}}),
         makePulse({{4, .6}, {12, .6}}), Step16{}, makePulse({{4, .5}, {12, .5}}),
         makePulse({{2, .4}, {5, .4}, {8, .3}, {11, .4}, {14, .4}}),
         makeEvery(.7), makePulse({{2, .35}, {6, .35}, {10, .35}, {14, .35}}), makeEvery(.35), .7},

        {"amapiano", "Amapiano",
         makePulse({{0, .95}, {3, .70}, {6, .90}, {10, .85}, {12, .70}, {14, .80}}), .35, .18,
         {0, 5, 3, 4}, {0, 5, 2, 6}, 4, true, 1.0, 1.0,
         makePulse({{0, .60}, {3, .50}, {6, .50}, {10, .50}, {12, .40}, {14, .50}}), .50, 7, 2,
         makePulse({{0, 1}, {6, .8}, {8, .9}, {12, .8}, {3, .25}, {10, .3}, {14, .2}}),
         makePulse({{4, .8}, {12, .8}}), Step16{}, makePulse({{4, .5}, {12, .5}}),
         makePulse({{3, .3}, {7, .3}, {11, .3}, {15, .3}}),
         makeEvery(.55), makePulse({{2, .4}, {6, .4}, {10, .4}, {14, .4}}),
         makePulse({{0, .3}, {3, .5}, {6, .4}, {8, .3}, {11, .5}, {14, .4}}), .7},

        {"jazz", "Jazz",
         makePulse({{0, .90}, {4, .85}, {8, .90}, {12, .85}}), .85, .40,
         {1, 4, 0, 5}, {0, 3, 5, 4}, 4, true, 1.0, 1.0,
         makePulse({{0, .70}, {3, .60}, {4, .50}, {7, .50}, {8, .70}, {11, .60}, {12, .50}, {15, .50}}), .50, 9, 2,
         makePulse({{0, .7}, {8, .5}, {6, .2}, {10, .2}}), makePulse({{4, .6}, {12, .6}}),
         makePulse({{2, .2}, {6, .2}, {10, .2}, {14, .2}}), Step16{}, Step16{},
         makePulse({{0, .9}, {2, .7}, {4, .9}, {6, .7}, {8, .9}, {10, .7}, {12, .9}, {14, .7}}),
         Step16{}, Step16{}, .5},

        {"uk-garage", "UK Garage",
         makePulse({{0, 1}, {3, .45}, {6, .85}, {10, .80}, {14, .70}}), .30, .28,
         {0, 5, 3, 4}, {0, 3, 5, 4}, 4, true, .70, 2.0,
         makePulse({{0, .60}, {3, .50}, {6, .60}, {10, .60}, {11, .45}, {14, .50}}), .50, 7, 1,
         makePulse({{0, 1}, {8, .9}, {6, .3}, {14, .2}, {3, .2}}), makePulse({{4, 1}, {12, 1}}),
         makePulse({{6, .2}, {14, .2}}), Step16{}, Step16{},
         makeEvery(.7), makePulse({{2, .35}, {6, .35}, {10, .35}, {14, .35}}), makeEvery(.25), .7},

        {"lo-fi", "Lo-Fi",
         makePulse({{0, .90}, {3, .40}, {6, .85}, {10, .80}, {14, .40}}), .50, .10,
         {0, 3, 5, 4}, {0, 5, 2, 6}, 4, true, 1.0, 1.0,
         makePulse({{0, .50}, {4, .40}, {7, .40}, {10, .45}, {14, .30}}), .60, 7, 2,
         makePulse({{0, 1}, {6, .9}, {10, .8}, {3, .25}, {14, .2}}), makePulse({{4, 1}, {12, 1}}),
         makePulse({{2, .2}, {6, .2}, {10, .2}, {14, .25}}), Step16{}, Step16{},
         makePulse({{0, .7}, {2, .6}, {4, .7}, {6, .6}, {8, .7}, {10, .6}, {12, .7}, {14, .6}}),
         Step16{}, Step16{}, .4},

        {"idm", "IDM",
         makePulse({{0, 1}, {2, .70}, {3, .50}, {6, .90}, {8, .90}, {10, .70}, {11, .50}, {14, .80}}), .14, .25,
         {0, 5, 2, 6}, {0, 0, 5, 3}, 2, false, 1.0, 1.0,
         makePulse({{0, .80}, {1, .50}, {2, .70}, {3, .40}, {4, .80}, {6, .70}, {8, .80}, {10, .70}, {12, .80}, {14, .60}, {15, .40}}), .55, 6, 1,
         makePulse({{0, 1}, {1, .75}, {3, .8}, {6, .9}, {8, .9}, {9, .7}, {11, .8}, {14, .6}, {15, .4}}),
         makePulse({{4, 1}, {12, 1}, {7, .3}, {15, .25}}),
         makePulse({{2, .35}, {6, .3}, {10, .35}, {14, .3}}),
         makePulse({{4, .5}, {12, .5}}),
         makePulse({{3, .45}, {7, .35}, {11, .45}, {15, .35}}),
         makeGrid(.55, {{0, 1}, {2, .8}, {4, .95}, {6, .8}, {8, 1}, {10, .8}, {12, .95}, {14, .8}}),
         makePulse({{2, .35}, {6, .35}, {10, .35}, {14, .35}}),
         makePulse({{3, .5}, {7, .45}, {11, .5}, {15, .45}}), .85},

        // Dense 16th-note world/percussive genres. Both keep every bass/melody/percussion
        // row busy so the Generate rail produces a "padat" groove even at default density.
        {"arabic", "Arabic",
         makeGrid(.72, {{0, 1}, {2, .95}, {4, .95}, {6, .90}, {8, 1}, {10, .95}, {12, .95}, {14, .90}}),
         .13, .34, {0, 1, 4, 5}, {0, 4, 1, 3}, 4, true, .36, 4.0,
         makeGrid(.72, {{0, .95}, {1, .75}, {2, .90}, {3, .75}, {4, .95}, {5, .75}, {6, .90},
                        {7, .75}, {8, .95}, {9, .75}, {10, .90}, {11, .75}, {12, .95},
                        {13, .75}, {14, .90}, {15, .75}}), .12, 9, 1,
         makeGrid(.58, {{0, 1}, {2, .85}, {4, .95}, {6, .80}, {8, 1}, {10, .85}, {12, .95}, {14, .80}}),
         makePulse({{4, 1}, {12, 1}, {2, .45}, {6, .55}, {10, .45}, {14, .55}}),
         makeGrid(.52, {{1, .65}, {3, .65}, {5, .65}, {7, .65}, {9, .65}, {11, .65}, {13, .65},
                        {15, .65}}),
         makePulse({{4, .75}, {12, .75}}),
         makeGrid(.60, {{0, .85}, {2, .75}, {4, .85}, {6, .75}, {8, .85}, {10, .75}, {12, .85},
                        {14, .75}}),
         makeEvery(.96), makePulse({{2, .65}, {6, .65}, {10, .65}, {14, .65}}),
         makeGrid(.82, {{0, .95}, {2, .90}, {4, .95}, {6, .90}, {8, .95}, {10, .90}, {12, .95},
                        {14, .90}}), .85},

        {"bali", "Bali",
         makeGrid(.70, {{0, .95}, {3, .90}, {6, .95}, {8, .95}, {11, .90}, {14, .95}}),
         .12, .42, {0, 3, 5, 2}, {0, 5, 3, 4}, 5, false, .30, 4.0,
         makeGrid(.78, {{0, .95}, {1, .80}, {2, .90}, {3, .80}, {4, .95}, {5, .80}, {6, .90},
                        {7, .80}, {8, .95}, {9, .80}, {10, .90}, {11, .80}, {12, .95},
                        {13, .80}, {14, .90}, {15, .80}}), .10, 10, 1,
         makePulse({{0, 1}, {2, .75}, {4, .95}, {6, .75}, {8, 1}, {10, .75}, {12, .95}, {14, .75}}),
         makePulse({{2, .80}, {4, .90}, {6, .80}, {10, .80}, {12, .90}, {14, .80}}),
         makeGrid(.50, {{1, .65}, {3, .65}, {5, .65}, {7, .65}, {9, .65}, {11, .65}, {13, .65},
                        {15, .65}}),
         makePulse({{4, .55}, {12, .55}}),
         makeEvery(.88), makeEvery(.97),
         makePulse({{2, .45}, {6, .45}, {10, .45}, {14, .45}}),
         makeEvery(.92), .90},

        // Hypnotic east-meets-west fusion: 3+3+2 syncopated groove, long two-bar motif,
        // five-voice extended pad harmony, and busy layered percussion.
        {"psychedelic-jazz-fusion", "Psychedelic Jazz Fusion",
         makeGrid(.62, {{0, .95}, {2, .80}, {3, .90}, {6, .85}, {8, .95}, {10, .80}, {11, .90},
                        {14, .85}}), .20, .38, {0, 4, 1, 5}, {0, 3, 5, 2}, 5, true, .55, 2.0,
         makeGrid(.58, {{0, .90}, {1, .65}, {2, .80}, {3, .70}, {4, .90}, {5, .65}, {6, .80},
                        {7, .70}, {8, .90}, {9, .65}, {10, .80}, {11, .70}, {12, .90},
                        {13, .65}, {14, .80}, {15, .70}}), .22, 11, 2,
         makePulse({{0, 1}, {3, .80}, {6, .85}, {8, .95}, {11, .80}, {14, .85}}),
         makePulse({{4, .90}, {12, .90}, {6, .35}, {14, .35}}),
         makeGrid(.45, {{1, .55}, {3, .55}, {5, .55}, {7, .55}, {9, .55}, {11, .55}, {13, .55},
                        {15, .55}}),
         makePulse({{4, .60}, {12, .60}, {8, .25}}),
         makeGrid(.55, {{0, .80}, {2, .70}, {4, .80}, {6, .70}, {8, .80}, {10, .70}, {12, .80},
                        {14, .70}}),
         makeGrid(.92, {{0, .95}, {2, .90}, {4, .95}, {6, .90}, {8, .95}, {10, .90}, {12, .95},
                        {14, .90}}),
         makePulse({{2, .55}, {6, .55}, {10, .55}, {14, .55}}),
         makeGrid(.78, {{0, .90}, {2, .85}, {4, .90}, {6, .85}, {8, .90}, {10, .85}, {12, .90},
                        {14, .85}}), .75},
    };
    return kBook;
}

const UnifiedGenreBookEntry* findGenre(const std::string& id) {
    if (id.empty()) return nullptr;
    for (const auto& g : genreBook()) {
        if (id == g.id) return &g;
    }
    return nullptr;
}

Step16 blendStep16(const Step16& a, const Step16* b, double mix) {
    if (!b) return a;
    Step16 out{};
    for (size_t i = 0; i < 16; ++i)
        out[i] = a[i] * (1.0 - mix) + (*b)[i] * mix;
    return out;
}

double blendScalar(double a, double b, bool hasB, double mix) {
    return hasB ? (a * (1.0 - mix) + b * mix) : a;
}

int templateSlot(int stepInBar, int stepsPerBar) {
    if (stepsPerBar == 16) return std::clamp(stepInBar, 0, 15);
    return std::clamp(static_cast<int>(std::floor(stepInBar * 16.0 / std::max(1, stepsPerBar))), 0, 15);
}

double scaleDensityProb(double p, double density) {
    if (p <= 0.0) return 0.0;
    if (p >= 1.0) return 1.0;
    const double s = 0.25 + 1.5 * std::clamp(density, 0.0, 1.0);
    return std::clamp(p * s, 0.0, 1.0);
}

// Voice-lead `next` chord tones to the octave closest to `prev` within [lo, hi] (Nota Pad VoiceLead).
std::vector<int> voiceLeadChord(const std::vector<int>& prev, const std::vector<int>& next, int lo, int hi) {
    std::vector<int> out;
    out.reserve(next.size());
    for (int pitch : next) {
        int best = pitch;
        int bestDist = std::numeric_limits<int>::max();
        for (int oct = -2; oct <= 2; ++oct) {
            const int cand = pitch + 12 * oct;
            if (cand < lo || cand > hi) continue;
            int dist = std::numeric_limits<int>::max();
            for (int p : prev) dist = std::min(dist, std::abs(p - cand));
            if (dist < bestDist) {
                bestDist = dist;
                best = cand;
            }
        }
        out.push_back(best);
    }
    std::sort(out.begin(), out.end());
    for (size_t i = 1; i < out.size(); ++i) {
        if (out[i] == out[i - 1]) out[i] += 12;
    }
    for (int guard = 0; guard < 8 && !out.empty() && out.back() > hi; ++guard)
        for (int& p : out) p -= 12;
    for (int guard = 0; guard < 8 && !out.empty() && out.front() < lo; ++guard)
        for (int& p : out) p += 12;
    return out;
}

int snapDegreeToChord(int deg, int chordRoot, int scaleLen) {
    if (scaleLen <= 0) return deg;
    const int targets[3] = {chordRoot, chordRoot + 2, chordRoot + 4};
    int best = deg;
    int bestDist = 999;
    for (int oct = -2; oct <= 2; ++oct) {
        for (int t : targets) {
            const int cand = t + oct * scaleLen;
            const int d = std::abs(cand - deg);
            if (d < bestDist) {
                bestDist = d;
                best = cand;
            }
        }
    }
    return best;
}

std::vector<MidiClipNote> makeMonophonic(std::vector<MidiClipNote> notes) {
    std::sort(notes.begin(), notes.end(), [](const MidiClipNote& a, const MidiClipNote& b) {
        if (std::fabs(a.start - b.start) > 1e-6) return a.start < b.start;
        return a.velocity > b.velocity;
    });
    std::vector<MidiClipNote> out;
    out.reserve(notes.size());
    for (const auto& n : notes) {
        if (!out.empty() && std::fabs(out.back().start - n.start) <= 1e-5) continue;
        if (!out.empty() && out.back().start + out.back().length > n.start) {
            out.back().length = std::max(kMinNoteLen, n.start - out.back().start);
        }
        out.push_back(n);
    }
    return out;
}

double metricWeight(int i, int steps) {
    if (i == 0) return 1.0;
    for (int d = 2; d <= 32; d *= 2) {
        const double slot = static_cast<double>(steps) / d;
        if (slot < 1.0) break;
        if (std::fabs(std::fmod(static_cast<double>(i), slot)) < 1e-9)
            return std::max(0.15, 1.0 - std::log2(static_cast<double>(d)) * 0.17);
    }
    return 0.12;
}

std::vector<std::vector<MidiClipNote>> groupChords(const std::vector<MidiClipNote>& sorted) {
    std::vector<std::vector<MidiClipNote>> chords;
    for (const auto& n : sorted) {
        if (chords.empty() || std::fabs(n.start - chords.back().front().start) > 0.02) {
            chords.push_back({n});
        } else {
            chords.back().push_back(n);
        }
    }
    for (auto& c : chords) {
        std::sort(c.begin(), c.end(),
                  [](const MidiClipNote& a, const MidiClipNote& b) { return a.pitch < b.pitch; });
    }
    return chords;
}

} // namespace

// --- JSON serialization -----------------------------------------------------

void to_json(json& j, const MidiMacroKeyframe& v) {
    j = json{{"beat", v.beat}, {"value", v.value}};
}

void from_json(const json& j, MidiMacroKeyframe& v) {
    v = MidiMacroKeyframe{};
    if (!j.is_object()) return;
    v.beat = j.value("beat", 0.0);
    v.value = std::clamp(j.value("value", 0.5f), 0.0f, 1.0f);
}

void to_json(json& j, const MidiMacroEnvelope& v) {
    j = json{{"key", v.key}, {"keyframes", v.keyframes}};
}

void from_json(const json& j, MidiMacroEnvelope& v) {
    v = MidiMacroEnvelope{};
    if (!j.is_object()) return;
    v.key = j.value("key", std::string());
    if (const auto it = j.find("keyframes"); it != j.end() && it->is_array())
        v.keyframes = it->get<std::vector<MidiMacroKeyframe>>();
}

void to_json(json& j, const MidiClipNote& v) {
    j = json{{"pitch", v.pitch},
             {"start", v.start},
             {"length", v.length},
             {"velocity", v.velocity}};
    if (v.chance < 0.999f) j["chance"] = v.chance;
}

void from_json(const json& j, MidiClipNote& v) {
    v = MidiClipNote{};
    if (!j.is_object()) return;
    v.pitch = std::clamp(j.value("pitch", 60), 0, 127);
    v.start = std::max(0.0, j.value("start", 0.0));
    v.length = std::max(kMinNoteLen, j.value("length", 0.25));
    v.velocity = std::clamp(j.value("velocity", 0.80f), 0.01f, 1.0f);
    v.chance = std::clamp(j.value("chance", 1.0f), 0.0f, 1.0f);
}

void to_json(json& j, const MidiClipData& v) {
    j = json{{"notes", v.notes},
             {"length_beats", v.length_beats},
             {"grid_division", v.grid_division},
             {"scale_enabled", v.scale_enabled},
             {"scale_root", v.scale_root},
             {"scale_mode", v.scale_mode},
             {"fold_scale", v.fold_scale},
             {"view_mode", v.view_mode},
             {"mute_media_audio", v.mute_media_audio}};
    // Additive only: projects without Synth Macro envelopes keep their original JSON shape.
    if (!v.synth_macro_envelopes.empty())
        j["synth_macro_envelopes"] = v.synth_macro_envelopes;
}

void from_json(const json& j, MidiClipData& v) {
    v = MidiClipData{};
    if (!j.is_object()) return;
    if (const auto it = j.find("notes"); it != j.end() && it->is_array())
        v.notes = it->get<std::vector<MidiClipNote>>();
    v.length_beats = std::clamp(j.value("length_beats", 4.0f), 1.0f, 128.0f);
    v.grid_division = std::clamp(j.value("grid_division", 4), 1, 16);
    v.scale_enabled = j.value("scale_enabled", true);
    v.scale_root = posMod(j.value("scale_root", 0), 12);
    v.scale_mode = std::clamp(j.value("scale_mode", 1), 0, midiClipScaleCount() - 1);
    v.fold_scale = j.value("fold_scale", false);
    v.view_mode = std::clamp(j.value("view_mode", 0), 0, 1);
    v.mute_media_audio = j.value("mute_media_audio", false);
    if (const auto it = j.find("synth_macro_envelopes");
        it != j.end() && it->is_array()) {
        v.synth_macro_envelopes =
            it->get<std::vector<MidiMacroEnvelope>>();
        normalizeMidiClipMacroEnvelopes(v);
    }
}

void to_json(json& j, const LayerInstrumentSpec& v) {
    j = json{{"kind", v.kind},
             {"plugin_path", v.plugin_path},
             {"plugin_name", v.plugin_name},
             {"plugin_uid", v.plugin_uid},
             {"params", v.params},
             {"state_b64", v.state_b64},
             {"bypass", v.bypass},
             {"gain", v.gain},
             {"midi_channel", v.midi_channel},
             {"midi_out_enabled", v.midi_out_enabled},
             {"midi_out_device", v.midi_out_device},
             {"midi_out_channel", v.midi_out_channel},
             {"midi_out_offset_ms", v.midi_out_offset_ms}};
}

void from_json(const json& j, LayerInstrumentSpec& v) {
    v = LayerInstrumentSpec{};
    if (!j.is_object()) return;
    v.kind = j.value("kind", std::string("none"));
    v.plugin_path = j.value("plugin_path", std::string());
    v.plugin_name = j.value("plugin_name", std::string());
    v.plugin_uid = j.value("plugin_uid", std::string());
    if (const auto it = j.find("params"); it != j.end() && it->is_object()) v.params = *it;
    v.state_b64 = j.value("state_b64", std::string());
    v.bypass = j.value("bypass", false);
    v.gain = std::clamp(j.value("gain", 1.0f), 0.0f, 2.0f);
    v.midi_channel = std::clamp(j.value("midi_channel", 0), 0, 16);
    v.midi_out_enabled = j.value("midi_out_enabled", false);
    v.midi_out_device = j.value("midi_out_device", std::string());
    v.midi_out_channel = std::clamp(j.value("midi_out_channel", 0), 0, 16);
    v.midi_out_offset_ms = std::clamp(j.value("midi_out_offset_ms", 0.0f), -200.0f, 200.0f);

    // Legacy projects stored the external MIDI output as the layer instrument itself
    // (`kind == "midi_out"`, plugin_path = device). Migrate it to the parallel MIDI Out.
    if (v.kind == "midi_out") {
        const std::string legacyDevice = v.plugin_path;
        const int legacyChannel = j.value("midi_channel", 0);
        v.kind = "none";
        v.midi_out_enabled = true;
        if (v.midi_out_device.empty()) v.midi_out_device = legacyDevice;
        if (legacyChannel >= 1 && legacyChannel <= 16) v.midi_out_channel = legacyChannel;
        v.plugin_path.clear();
        v.plugin_name.clear();
        v.plugin_uid.clear();
        v.state_b64.clear();
        v.midi_channel = 0;
    }
}

void to_json(json& j, const LayerAudioFxSpec& v) {
    j = json{{"kind", v.kind},
             {"plugin_path", v.plugin_path},
             {"plugin_name", v.plugin_name},
             {"plugin_uid", v.plugin_uid},
             {"params", v.params},
             {"state_b64", v.state_b64},
             {"enabled", v.enabled},
             {"mix", v.mix}};
}

void from_json(const json& j, LayerAudioFxSpec& v) {
    v = LayerAudioFxSpec{};
    if (!j.is_object()) return;
    v.kind = j.value("kind", std::string("none"));
    v.plugin_path = j.value("plugin_path", std::string());
    v.plugin_name = j.value("plugin_name", std::string());
    v.plugin_uid = j.value("plugin_uid", std::string());
    if (const auto it = j.find("params"); it != j.end() && it->is_object()) v.params = *it;
    v.state_b64 = j.value("state_b64", std::string());
    v.enabled = j.value("enabled", true);
    v.mix = std::clamp(j.value("mix", 1.0f), 0.0f, 1.0f);
}

// --- Scales & Note Tidying --------------------------------------------------

int midiClipScaleCount() { return static_cast<int>(kScales.size()); }

const char* midiClipKeyName(int root) {
    return kKeyNames[static_cast<size_t>(posMod(root, 12))];
}

const char* midiClipScaleName(int scaleIndex) {
    const int idx = std::clamp(scaleIndex, 0, static_cast<int>(kScales.size()) - 1);
    return kScales[static_cast<size_t>(idx)].name;
}

std::vector<int> midiClipScaleDegrees(int scaleIndex) {
    const int idx = std::clamp(scaleIndex, 0, static_cast<int>(kScales.size()) - 1);
    const uint16_t mask = kScales[static_cast<size_t>(idx)].mask;
    std::vector<int> deg;
    deg.reserve(8);
    for (int s = 0; s < 12; ++s) {
        if (mask & (1u << s)) deg.push_back(s);
    }
    if (deg.empty()) deg.push_back(0);
    return deg;
}

bool isPitchInMidiClipScale(int pitch, int root, int scaleIndex) {
    const int idx = std::clamp(scaleIndex, 0, static_cast<int>(kScales.size()) - 1);
    const int rel = posMod(pitch - root, 12);
    return (kScales[static_cast<size_t>(idx)].mask & (1u << rel)) != 0;
}

int snapPitchToMidiClipScale(int pitch, int root, int scaleIndex) {
    pitch = std::clamp(pitch, 0, 127);
    if (isPitchInMidiClipScale(pitch, root, scaleIndex)) return pitch;
    for (int d = 1; d <= 6; ++d) {
        if (pitch - d >= 0 && isPitchInMidiClipScale(pitch - d, root, scaleIndex)) return pitch - d;
        if (pitch + d <= 127 && isPitchInMidiClipScale(pitch + d, root, scaleIndex)) return pitch + d;
    }
    return pitch;
}

int degreeOfMidiClipPitch(const std::vector<int>& degrees, int root, int pitch) {
    if (degrees.empty()) return 0;
    const int shifted = pitch - posMod(root, 12);
    const int oct = static_cast<int>(std::floor(shifted / 12.0));
    const int rel = posMod(shifted, 12);
    int bestIdx = 0;
    int bestDist = 99;
    for (int i = 0; i < static_cast<int>(degrees.size()); ++i) {
        const int dist = std::abs(degrees[static_cast<size_t>(i)] - rel);
        if (dist < bestDist) {
            bestDist = dist;
            bestIdx = i;
        }
    }
    return oct * static_cast<int>(degrees.size()) + bestIdx;
}

int pitchAtMidiClipDegree(const std::vector<int>& degrees, int root, int degree) {
    if (degrees.empty()) return std::clamp(root, 0, 127);
    const int n = static_cast<int>(degrees.size());
    const int oct = static_cast<int>(std::floor(static_cast<double>(degree) / n));
    const int idx = posMod(degree, n);
    return std::clamp(posMod(root, 12) + oct * 12 + degrees[static_cast<size_t>(idx)], 0, 127);
}

std::vector<MidiClipNote> tidyMidiClipNotes(const std::vector<MidiClipNote>& notes,
                                            double lengthBeats) {
    const double maxLen = std::max(0.25, lengthBeats);
    std::vector<MidiClipNote> out;
    out.reserve(notes.size());
    for (MidiClipNote n : notes) {
        if (n.start >= maxLen - 1e-6) continue;
        if (n.start < 0.0) {
            n.length += n.start;
            n.start = 0.0;
        }
        if (n.length < kMinNoteLen * 0.5) continue;
        n.pitch = std::clamp(n.pitch, 0, 127);
        n.length = std::clamp(n.length, kMinNoteLen, maxLen - n.start);
        n.velocity = std::clamp(n.velocity, 0.02f, 1.0f);
        n.chance = std::clamp(n.chance, 0.0f, 1.0f);
        out.push_back(n);
    }
    std::sort(out.begin(), out.end(), [](const MidiClipNote& a, const MidiClipNote& b) {
        if (std::fabs(a.start - b.start) > 1e-6) return a.start < b.start;
        if (a.pitch != b.pitch) return a.pitch < b.pitch;
        return a.velocity > b.velocity;
    });
    return out;
}

std::vector<MidiClipNote> deoverlapMidiClipNotes(const std::vector<MidiClipNote>& notes,
                                                 double lengthBeats) {
    std::vector<MidiClipNote> sorted = tidyMidiClipNotes(notes, lengthBeats);
    std::array<int, 128> lastIdx;
    lastIdx.fill(-1);
    std::vector<MidiClipNote> out;
    out.reserve(sorted.size());

    for (const MidiClipNote& n : sorted) {
        const int prev = lastIdx[static_cast<size_t>(n.pitch)];
        if (prev >= 0) {
            MidiClipNote& pNote = out[static_cast<size_t>(prev)];
            if (std::fabs(pNote.start - n.start) < 1e-4) {
                if (n.velocity > pNote.velocity) pNote = n;
                continue;
            }
            if (pNote.start + pNote.length > n.start) {
                pNote.length = std::max(kMinNoteLen, n.start - pNote.start);
            }
        }
        lastIdx[static_cast<size_t>(n.pitch)] = static_cast<int>(out.size());
        out.push_back(n);
    }
    return out;
}

// --- 1. Random MIDI Part Generator (Nota Port) ------------------------------

const std::vector<MidiGenreInfo>& midiPartGenres() {
    static const std::vector<MidiGenreInfo> kList = [] {
        std::vector<MidiGenreInfo> v;
        for (const auto& g : genreBook()) v.push_back({g.id, g.name});
        return v;
    }();
    return kList;
}

const std::vector<MidiGenreInfo>& midiBassStyles() {
    static const std::vector<MidiGenreInfo> kList = {
        {"tech_house", "Tech House - Above Kick"},
        {"techno", "Techno - Mid Drive"},
        {"melodic_techno", "Melodic - Rolling 16th"},
        {"dubstep", "Dubstep - Half-Time Growl"},
        {"drum_and_bass", "Drum & Bass - Octave Sub"},
        {"trance", "Trance - Offbeat"},
        {"afro_house", "Afro House - Syncopated"},
        {"hard_dance", "Hard Dance - Distorted"},
    };
    return kList;
}

namespace {

struct ClipScaleToSequencer {
    SequencerScale scale = SequencerScale::Minor;
    uint16_t customMask = 0x0AB5u;
};

ClipScaleToSequencer clipScaleToSequencer(int scaleIndex) {
    switch (posMod(scaleIndex, midiClipScaleCount())) {
    case 0: return {SequencerScale::Major, 0x0AB5u};
    case 1: return {SequencerScale::Minor, 0x0AB5u};
    case 2: return {SequencerScale::Dorian, 0x0AD5u};
    case 3: return {SequencerScale::Phrygian, 0x0AD5u};
    case 4: return {SequencerScale::Custom, 0b101011010101u}; // Lydian
    case 5: return {SequencerScale::Custom, 0b011010110101u}; // Mixolydian
    case 6: return {SequencerScale::Custom, 0b100110101101u}; // Harmonic Minor
    case 7: return {SequencerScale::PentatonicMinor, 0x0AB5u};
    case 8: return {SequencerScale::Pelog, 0x03CBu};     // 0,1,3,6,7,8,9
    case 9: return {SequencerScale::Slendro, 0x04A5u};   // 0,2,5,7,10
    case 10: return {SequencerScale::Custom, 0b010110110011u}; // Maqam Hijaz
    case 11: return {SequencerScale::Custom, 0b100110101101u}; // Maqam Nahawand
    case 12: return {SequencerScale::Custom, 0b010110101011u}; // Maqam Kurd
    case 13: return {SequencerScale::Custom, 0b010110101101u}; // Maqam Bayati
    case 14: return {SequencerScale::Custom, 0b010110101011u}; // Dastgah Shur
    case 15: return {SequencerScale::Custom, 0b101010110101u}; // Dastgah Mahur
    case 16: return {SequencerScale::Custom, 0b100110110101u}; // Dastgah Chahargah
    case 17: return {SequencerScale::Custom, 0b100110110011u}; // Raga Bhairav
    case 18: return {SequencerScale::Custom, 0b010110101011u}; // Raga Bhairavi
    case 19: return {SequencerScale::Custom, 0b101011010101u}; // Raga Yaman
    case 20: return {SequencerScale::Custom, 0b001010010101u}; // Raga Bhupali
    case 21: return {SequencerScale::Custom, 0b011010101101u}; // Raga Kafi
    case 22: return {SequencerScale::Custom, 0b100110101101u}; // Raga Kirwani
    case 23: return {SequencerScale::PelogBem, 0x01CBu};       // 0,1,3,6,7,8
    case 24: return {SequencerScale::PelogBarang, 0x03CAu};    // 1,3,6,7,8,9
    default: return {SequencerScale::Minor, 0x0AB5u};
    }
}

std::vector<MidiClipNote> generateStyledBassline(double lengthBeats,
                                                 const MidiPartGenOptions& options,
                                                 uint32_t seed) {
    if (lengthBeats <= 1e-6) return {};
    BasslineConfig cfg;
    cfg.genre = parseBasslineGenre(options.bass_style);
    cfg.kick_hz = 0.0f;
    cfg.root_note = posMod(options.root, 12);
    const ClipScaleToSequencer scaleMap = clipScaleToSequencer(options.scale_index);
    cfg.scale = scaleMap.scale;
    cfg.custom_scale_mask = scaleMap.customMask;
    cfg.bars = std::clamp(static_cast<int>(std::floor(lengthBeats / 4.0 + 1e-6)), 1, 4);
    cfg.density = std::clamp(options.density, 0.0, 1.0);
    cfg.variation = std::clamp(options.variation, 0.0, 1.0);
    cfg.octave_jump = std::clamp(0.35 + options.variation * 0.55, 0.0, 1.0);
    cfg.seed = std::max(1u, seed);

    BasslineGeneratorEngine engine;
    engine.configure(cfg);
    const double loop = std::max(4.0, engine.loopBeats());
    const int octaveShift = std::clamp(options.octave, -1, 1) * 12;
    std::vector<MidiClipNote> notes;
    for (int pass = 0; pass < 64; ++pass) {
        const double base = static_cast<double>(pass) * loop;
        if (base >= lengthBeats - 1e-9) break;
        for (const BasslineNote& bn : engine.notes()) {
            const double start = base + bn.start;
            if (start >= lengthBeats - 1e-9) continue;
            const double len = std::min(bn.length, lengthBeats - start);
            if (len < kMinNoteLen) continue;
            const int pitch = std::clamp(bn.pitch + octaveShift, 0, 127);
            notes.push_back(makeNote(pitch, start, len, bn.velocity));
        }
    }
    return deoverlapMidiClipNotes(makeMonophonic(tidyMidiClipNotes(notes, lengthBeats)),
                                 lengthBeats);
}

} // namespace

std::vector<MidiClipNote> generateMidiPart(double lengthBeats, int beatsPerBar,
                                           const MidiPartGenOptions& options, uint32_t seed) {
    if (lengthBeats <= 1e-6) return {};

    const UnifiedGenreBookEntry* gA = findGenre(options.genre_a);
    if (!gA) gA = &genreBook().front();
    const UnifiedGenreBookEntry* gB = findGenre(options.genre_b);
    if (gB == gA) gB = nullptr;

    const double mix = std::clamp(options.mix, 0.0, 1.0);
    const double density = std::clamp(options.density, 0.0, 1.0);
    const double variation = std::clamp(options.variation, 0.0, 1.0);
    const int root = posMod(options.root, 12);
    const int octave = std::clamp(options.octave, -1, 1);
    const int bpb = std::max(1, beatsPerBar);
    const int stepsPerBar = std::max(4, bpb * 4);
    const double barBeats = stepsPerBar * 0.25;
    const double stepBeats = barBeats / stepsPerBar;
    const int totalBars = std::max(1, static_cast<int>(std::ceil(lengthBeats / barBeats - 1e-9)));
    const int bars = options.length_bars > 0 ? std::min(totalBars, options.length_bars) : totalBars;
    const double endBeat = std::min(lengthBeats, bars * barBeats);

    std::vector<int> degrees = midiClipScaleDegrees(options.scale_index);
    if (degrees.size() < 5) degrees = midiClipScaleDegrees(1); // fallback to Natural Minor
    const int degLen = static_cast<int>(degrees.size());

    SplitMixRng rng(static_cast<uint64_t>(seed) * 0x9E3779B9u +
                    static_cast<uint64_t>(options.part) * 131u + 17u);
    const auto& prog = (rng.next01() < 0.5)
                           ? ((gB && mix > 0.5) ? gB->progA : gA->progA)
                           : ((gB && mix > 0.5) ? gB->progB : gA->progB);

    std::vector<MidiClipNote> notes;

    if (options.part == MidiPartKind::Bassline) {
        if (!options.bass_style.empty()) {
            return generateStyledBassline(lengthBeats, options, seed);
        }
        constexpr int kBassLo = 21, kBassHi = 55;
        const int basePitch = fitRegister(root + 36 + 12 * octave, kBassLo, kBassHi);
        const int baseDeg = degreeOfMidiClipPitch(degrees, root, basePitch);
        const Step16 pulse = blendStep16(gA->bassPulse, gB ? &gB->bassPulse : nullptr, mix);
        const double gate = blendScalar(gA->bassGate, gB ? gB->bassGate : 0.0, gB != nullptr, mix);
        const double jump = blendScalar(gA->bassJump, gB ? gB->bassJump : 0.0, gB != nullptr, mix);

        for (int bar = 0; bar < bars; ++bar) {
            const double barStart = bar * barBeats;
            if (barStart >= endBeat - 1e-9) break;
            int chordRoot = prog[static_cast<size_t>(bar % 4)] % degLen;
            if (bar >= 4 && variation > 0.0 && rng.next01() < variation * 0.2)
                chordRoot = (chordRoot + (rng.nextInt(0, 2) == 0 ? 2 : 5)) % degLen;

            std::unordered_set<int> usedSteps;
            for (int i = 0; i < stepsPerBar; ++i) {
                const double start = barStart + i * stepBeats;
                if (start >= endBeat - 1e-9) break;
                const double p = pulse[static_cast<size_t>(templateSlot(i, stepsPerBar))];
                const bool hit = (i == 0) ? (p > 0.0 || density > 0.1)
                                          : (rng.next01() < scaleDensityProb(p, density));
                if (!hit) continue;
                usedSteps.insert(i);

                int deg = baseDeg + chordRoot;
                const bool strong = (i % std::max(1, stepsPerBar / 4)) == 0;
                if (!strong && rng.next01() < jump * (0.35 + variation * 0.35)) deg += degLen;
                else if (!strong && rng.next01() < jump * 0.30) deg += 4;

                const int pitch = fitRegister(pitchAtMidiClipDegree(degrees, root, deg), kBassLo, kBassHi);
                const double len = gate * (strong ? 1.15 : 0.90) * (0.85 + rng.next01() * 0.30);
                const double vel = (strong ? 0.92 : 0.70) + (rng.next01() * 2.0 - 1.0) * (0.05 + variation * 0.07);
                notes.push_back(makeNote(pitch, start, len, vel));
            }

            // Auto 4-bar walk-up fill on last beat
            if (variation > 0.0 && bar > 0 && (bar + 1) % 4 == 0 && rng.next01() < variation * 0.75) {
                for (int k = 0; k < 4; ++k) {
                    const int st = stepsPerBar - 4 + k;
                    if (st < 0 || !usedSteps.insert(st).second) continue;
                    const double start = barStart + st * stepBeats;
                    if (start >= endBeat - 1e-9) break;
                    const int deg = baseDeg + chordRoot + (k < 3 ? k : 4);
                    const int pitch = fitRegister(pitchAtMidiClipDegree(degrees, root, deg), kBassLo, kBassHi);
                    notes.push_back(makeNote(pitch, start, gate * 0.8, 0.55 + k * 0.08));
                }
            }
        }
        return deoverlapMidiClipNotes(makeMonophonic(tidyMidiClipNotes(notes, endBeat)), endBeat);
    }

    if (options.part == MidiPartKind::Pad) {
        constexpr int kPadLo = 36, kPadHi = 90;
        const int basePitch = fitRegister(root + 48 + 12 * octave, kPadLo, kPadHi);
        const int baseDeg = degreeOfMidiClipPitch(degrees, root, basePitch);
        const int voices = std::clamp(static_cast<int>(std::lround(blendScalar(
                                          gA->padVoices, gB ? gB->padVoices : 0, gB != nullptr, mix))),
                                      2, 5);
        const bool seventh = gA->padSeventh || (gB && gB->padSeventh);
        const double gate = blendScalar(gA->padGate, gB ? gB->padGate : 0.0, gB != nullptr, mix);
        const double perBar = std::max(1.0, blendScalar(gA->padPerBar, gB ? gB->padPerBar : 1.0, gB != nullptr, mix));
        const double slotBeats = barBeats / perBar;
        const int slots = std::max(1, static_cast<int>(std::ceil(endBeat / slotBeats - 1e-9)));

        std::vector<int> prevChord;
        for (int s = 0; s < slots; ++s) {
            const double start = s * slotBeats;
            if (start >= endBeat - 1e-9) break;
            int chordRoot = prog[static_cast<size_t>(s % 4)] % degLen;
            if (s >= 4 && variation > 0.0 && rng.next01() < variation * 0.25)
                chordRoot = (chordRoot + (rng.nextInt(0, 2) == 0 ? 2 : 5)) % degLen;

            std::vector<int> chord;
            for (int v = 0; v < voices; ++v)
                chord.push_back(pitchAtMidiClipDegree(degrees, root, baseDeg + chordRoot + 2 * v));
            if (seventh)
                chord.push_back(pitchAtMidiClipDegree(degrees, root, baseDeg + chordRoot + 6));
            if (density > 0.78 && rng.next01() < 0.5)
                chord.push_back(pitchAtMidiClipDegree(degrees, root, baseDeg + chordRoot + 8));

            for (int& p : chord) p = fitRegister(p, kPadLo, kPadHi);
            std::sort(chord.begin(), chord.end());
            chord.erase(std::unique(chord.begin(), chord.end()), chord.end());
            if (chord.size() < 2) chord.push_back(fitRegister(chord.front() + 7, kPadLo, kPadHi));

            if (!prevChord.empty()) chord = voiceLeadChord(prevChord, chord, kPadLo, kPadHi);

            double len = std::min(endBeat - start, slotBeats * gate);
            if (slotBeats > 0.3) len = std::min(len, slotBeats - 0.03);
            const double vel = 0.52 + (rng.next01() * 2.0 - 1.0) * (0.05 + variation * 0.04);
            for (size_t v = 0; v < chord.size(); ++v)
                notes.push_back(makeNote(chord[v], start, len, vel + (v == 0 ? 0.07 : 0.0)));
            prevChord = std::move(chord);
        }
        return deoverlapMidiClipNotes(notes, endBeat);
    }

    // Melody: Motif + 4-bar Call/Answer + Chord-Tone Strong Beats
    constexpr int kMelLo = 45, kMelHi = 100;
    const int basePitch = fitRegister(root + 60 + 12 * octave, kMelLo, kMelHi);
    const int baseDeg = degreeOfMidiClipPitch(degrees, root, basePitch);
    const Step16 rhythm = blendStep16(gA->melodyRhythm, gB ? &gB->melodyRhythm : nullptr, mix);
    const double rest = blendScalar(gA->melodyRest, gB ? gB->melodyRest : 0.0, gB != nullptr, mix);
    const int range = std::clamp(static_cast<int>(std::lround(blendScalar(
                                     gA->melodyRange, gB ? gB->melodyRange : 7, gB != nullptr, mix))),
                                 3, 12);
    const int motifBars = std::clamp(static_cast<int>(std::lround(blendScalar(
                                         gA->melodyMotifBars, gB ? gB->melodyMotifBars : 1, gB != nullptr, mix))),
                                     1, 2);
    const int motifSteps = motifBars * stepsPerBar;
    const int shape = rng.nextInt(0, 6);
    int walk = 0;

    struct MotifStep {
        int step = 0;
        int degree = 0;
    };
    std::vector<MotifStep> motif;
    for (int st = 0; st < motifSteps; ++st) {
        const double p = rhythm[static_cast<size_t>(templateSlot(st % stepsPerBar, stepsPerBar))] *
                         (1.0 - rest * 0.45);
        const bool hit = (st == 0) || (rng.next01() < scaleDensityProb(p, density));
        if (!hit) continue;
        const double f = motifSteps <= 1 ? 0.0 : static_cast<double>(st) / (motifSteps - 1);
        int contour = 0;
        switch (shape) {
        case 0: contour = static_cast<int>(std::lround(std::sin(f * 3.14159265) * range)); break; // Arch
        case 1: contour = static_cast<int>(std::lround((1.0 - std::sin(f * 3.14159265)) * range)); break; // Valley
        case 2: contour = static_cast<int>(std::lround(f * range)); break; // Up
        case 3: contour = static_cast<int>(std::lround((1.0 - f) * range)); break; // Down
        case 4: contour = (st < motifSteps / 2) ? 0 : range; break; // Call/Answer
        default:
            walk = std::clamp(walk + rng.nextInt(-2, 3), 0, range);
            contour = walk;
            break;
        }
        const int deg = std::clamp(contour + (rng.next01() < 0.3 ? rng.nextInt(-1, 2) : 0), 0, range);
        motif.push_back({st, deg});
    }
    if (motif.empty()) motif.push_back({0, 0});

    for (int bar = 0; bar < bars; ++bar) {
        const double barStart = bar * barBeats;
        if (barStart >= endBeat - 1e-9) break;
        const int chordRoot = prog[static_cast<size_t>(bar % 4)] % degLen;
        const int motifBar = bar % motifBars;
        const bool answer = variation > 0.0 && ((bar / 4) % 2 == 1);

        for (const MotifStep& m : motif) {
            if (m.step / stepsPerBar != motifBar) continue;
            const int st = m.step % stepsPerBar;
            const double start = barStart + st * stepBeats;
            if (start >= endBeat - 1e-9) continue;
            if (variation > 0.0 && st > 0 && rng.next01() < variation * 0.12) continue;

            int deg = baseDeg + m.degree + (answer ? 2 : 0);
            const bool strong = (st % std::max(1, stepsPerBar / 4)) == 0;
            if (strong) deg = snapDegreeToChord(deg, baseDeg + chordRoot, degLen);
            else if (variation > 0.0 && rng.next01() < variation * 0.2)
                deg += (rng.nextInt(0, 2) == 0 ? 1 : -1);

            const int pitch = fitRegister(pitchAtMidiClipDegree(degrees, root, deg), kMelLo, kMelHi);
            const double len = stepBeats * (strong ? 0.90 : 0.75) * (0.8 + rng.next01() * 0.4);
            const double vel = (strong ? 0.84 : 0.65) + (rng.next01() * 2.0 - 1.0) * (0.05 + variation * 0.06);
            notes.push_back(makeNote(pitch, start, len, vel));
        }
    }
    return deoverlapMidiClipNotes(makeMonophonic(tidyMidiClipNotes(notes, endBeat)), endBeat);
}

// --- 2. Random Drum Pattern Generator (Nota Port) ---------------------------

std::vector<DrumPadVoice> defaultDrumPadVoices(bool zeroBasedPads) {
    static constexpr const char* kNames[16] = {
        "Kick 1", "Clap",     "Closed Hat", "Open Hat", "Kick 2", "Snare",   "Closed Hat 2", "Perc",
        "Tom Lo", "Clap 2",   "Rimshot",    "Crash",    "Tom Hi", "Snare 2", "Shaker",       "Cowbell"};
    static constexpr int kGmNotes[16] = {
        36, 39, 42, 46, 35, 38, 44, 56, 41, 40, 37, 49, 45, 50, 70, 51};
    std::vector<DrumPadVoice> out;
    out.reserve(16);
    for (int i = 0; i < 16; ++i) {
        out.push_back({zeroBasedPads ? i : kGmNotes[i], kNames[i]});
    }
    return out;
}

namespace {

std::string normalizeName(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    bool prevSpace = true;
    for (unsigned char ch : raw) {
        if (std::isalnum(ch)) {
            out.push_back(static_cast<char>(std::tolower(ch)));
            prevSpace = false;
        } else if (!prevSpace) {
            out.push_back(' ');
            prevSpace = true;
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

bool detectDrumRole(const DrumPadVoice& v, DrumVoiceRole& outRole) {
    const std::string n = normalizeName(v.name);
    if (!n.empty()) {
        if ((n.find("open") != std::string::npos &&
             (n.find("hat") != std::string::npos || n.find("hh") != std::string::npos)) ||
            n == "oh" || n == "ho") {
            outRole = DrumVoiceRole::OpenHat;
            return true;
        }
        if (n.find("hat") != std::string::npos || n == "ch" || n == "hh" || n == "hc") {
            outRole = DrumVoiceRole::ClosedHat;
            return true;
        }
        if (n.find("kick") != std::string::npos || n == "bd" || n.find("808") != std::string::npos) {
            outRole = DrumVoiceRole::Kick;
            return true;
        }
        if (n.find("snare") != std::string::npos || n == "sd" || n == "sn") {
            outRole = DrumVoiceRole::Snare;
            return true;
        }
        if (n.find("clap") != std::string::npos || n == "cp" || n.find("snap") != std::string::npos) {
            outRole = DrumVoiceRole::Clap;
            return true;
        }
        if (n.find("crash") != std::string::npos || n.find("cymbal") != std::string::npos) {
            outRole = DrumVoiceRole::Crash;
            return true;
        }
        if (n.find("rim") != std::string::npos || n.find("stick") != std::string::npos) {
            outRole = DrumVoiceRole::Rim;
            return true;
        }
        if (n.find("tom") != std::string::npos) {
            outRole = DrumVoiceRole::Tom;
            return true;
        }
        if (n.find("perc") != std::string::npos || n.find("shaker") != std::string::npos ||
            n.find("cowbell") != std::string::npos || n.find("conga") != std::string::npos ||
            n.find("clave") != std::string::npos || n.find("bell") != std::string::npos) {
            outRole = DrumVoiceRole::Perc;
            return true;
        }
    }
    switch (v.note) {
    case 0:
    case 4:
    case 35:
    case 36: outRole = DrumVoiceRole::Kick; return true;
    case 1:
    case 39: outRole = DrumVoiceRole::Clap; return true;
    case 2:
    case 6:
    case 42:
    case 44: outRole = DrumVoiceRole::ClosedHat; return true;
    case 3:
    case 46: outRole = DrumVoiceRole::OpenHat; return true;
    case 5:
    case 38:
    case 40: outRole = DrumVoiceRole::Snare; return true;
    case 37: outRole = DrumVoiceRole::Rim; return true;
    case 41:
    case 43:
    case 45:
    case 47:
    case 48:
    case 50: outRole = DrumVoiceRole::Tom; return true;
    case 49:
    case 52:
    case 55:
    case 57: outRole = DrumVoiceRole::Crash; return true;
    case 7:
    case 51:
    case 56:
    case 70: outRole = DrumVoiceRole::Perc; return true;
    default: return false;
    }
}

double scaleDrumProb(double p, double density, double weight, bool keepPattern) {
    if (p <= 0.0) return 0.0;
    if (density <= 0.0) {
        if (keepPattern) return p;
        return p >= 1.0 ? 1.0 : 0.0;
    }
    if (p >= 1.0) return 1.0;
    const double s = 0.35 + 1.3 * std::clamp(density, 0.0, 1.0);
    return std::clamp(p * (1.0 + (s - 1.0) * weight), 0.0, 1.0);
}

} // namespace

std::vector<MidiClipNote> generateDrumPattern(const std::vector<DrumPadVoice>& inputVoices,
                                              double lengthBeats, int beatsPerBar,
                                              const DrumPatternGenOptions& options, uint32_t seed) {
    if (lengthBeats <= 1e-6) return {};
    const std::vector<DrumPadVoice> voices =
        inputVoices.empty() ? defaultDrumPadVoices(false) : inputVoices;

    std::map<DrumVoiceRole, DrumPadVoice> roles;
    std::vector<DrumPadVoice> spare;
    for (const auto& v : voices) {
        DrumVoiceRole r{};
        if (detectDrumRole(v, r)) {
            if (!roles.count(r)) roles[r] = v;
        } else {
            spare.push_back(v);
        }
    }
    const DrumVoiceRole kCoreRoles[4] = {
        DrumVoiceRole::Kick, DrumVoiceRole::Snare, DrumVoiceRole::ClosedHat, DrumVoiceRole::Perc};
    for (DrumVoiceRole cr : kCoreRoles) {
        if (!roles.count(cr) && !spare.empty()) {
            roles[cr] = spare.front();
            spare.erase(spare.begin());
        }
    }
    if (roles.empty()) return {};

    const UnifiedGenreBookEntry* gA = findGenre(options.genre_a);
    if (!gA) gA = &genreBook().front();
    const UnifiedGenreBookEntry* gB = findGenre(options.genre_b);
    if (gB == gA) gB = nullptr;

    const double mix = std::clamp(options.mix, 0.0, 1.0);
    const double density = std::clamp(options.density, 0.0, 1.0);
    const double variation = std::clamp(options.variation, 0.0, 1.0);
    SplitMixRng rng(static_cast<uint64_t>(seed) * 0x85EBCA6Bu + 97u);

    const int stepsPerBar = std::max(4, std::max(1, beatsPerBar) * 4);
    const double barBeats = stepsPerBar * 0.25;
    const int bars = std::max(1, static_cast<int>(std::ceil(lengthBeats / barBeats - 1e-9)));

    struct BarPlan {
        std::map<DrumVoiceRole, std::array<bool, 16>> hits;
        std::map<DrumVoiceRole, Step16> probs;
        std::array<bool, 16> ghostHit{};
    };

    auto buildPlan = [&](const UnifiedGenreBookEntry& a, const UnifiedGenreBookEntry* b, double m) {
        BarPlan plan;
        auto addRole = [&](DrumVoiceRole role, const Step16& pa, const Step16* pb, double weight,
                           bool keep) {
            if (!roles.count(role)) return;
            std::array<bool, 16> h{};
            Step16 pr{};
            for (size_t t = 0; t < 16; ++t) {
                const double p = pb ? (pa[t] * (1.0 - m) + (*pb)[t] * m) : pa[t];
                pr[t] = scaleDrumProb(p, density, weight, keep);
                h[t] = rng.next01() < pr[t];
            }
            plan.hits[role] = h;
            plan.probs[role] = pr;
        };
        addRole(DrumVoiceRole::Kick, a.kick, b ? &b->kick : nullptr, 1.0, true);
        addRole(DrumVoiceRole::Snare, a.snare, b ? &b->snare : nullptr, 1.0, true);
        addRole(DrumVoiceRole::Clap, a.clap, b ? &b->clap : nullptr, 1.0, true);
        addRole(DrumVoiceRole::Rim, a.rim, b ? &b->rim : nullptr, 1.0, false);
        addRole(DrumVoiceRole::OpenHat, a.openHat, b ? &b->openHat : nullptr, 1.0, true);
        addRole(DrumVoiceRole::ClosedHat, a.hat, b ? &b->hat : nullptr, 1.0, true);
        addRole(DrumVoiceRole::Perc, a.perc, b ? &b->perc : nullptr, 1.0, false);

        if (roles.count(DrumVoiceRole::Snare)) {
            for (size_t t = 0; t < 16; ++t) {
                const double p = b ? (a.ghost[t] * (1.0 - m) + b->ghost[t] * m) : a.ghost[t];
                plan.ghostHit[t] = rng.next01() < scaleDrumProb(p, density, 1.5, false);
            }
        }
        // Open Hat chokes Closed Hat on the same step
        if (plan.hits.count(DrumVoiceRole::OpenHat) && plan.hits.count(DrumVoiceRole::ClosedHat)) {
            for (size_t t = 0; t < 16; ++t) {
                if (plan.hits[DrumVoiceRole::OpenHat][t])
                    plan.hits[DrumVoiceRole::ClosedHat][t] = false;
            }
        }
        return plan;
    };

    const bool altBars = (gB != nullptr && options.alternate_bars);
    const BarPlan planA = altBars ? buildPlan(*gA, nullptr, 0.0) : buildPlan(*gA, gB, mix);
    const BarPlan planB = altBars ? buildPlan(*gB, nullptr, 0.0) : planA;

    std::map<std::pair<int, int>, MidiClipNote> cells;
    auto putCell = [&](int noteNum, double start, double len, double vel) {
        if (start >= lengthBeats - 1e-9) return;
        len = std::min(len, lengthBeats - start);
        if (len < 0.05) return;
        const int st = static_cast<int>(std::lround(start * 4.0));
        const auto key = std::make_pair(noteNum, st);
        const MidiClipNote candidate = makeNote(noteNum, start, len, vel);
        const auto it = cells.find(key);
        if (it != cells.end() && it->second.velocity >= candidate.velocity) return;
        cells[key] = candidate;
    };

    auto roleVel = [&](DrumVoiceRole r, int t, bool ghost) {
        double v = 0.72;
        switch (r) {
        case DrumVoiceRole::Kick: v = (t % 4 == 0) ? 0.98 : 0.82; break;
        case DrumVoiceRole::Snare: v = 0.95; break;
        case DrumVoiceRole::Clap: v = 0.85; break;
        case DrumVoiceRole::Rim: v = 0.62; break;
        case DrumVoiceRole::ClosedHat: v = (t % 4 == 0) ? 0.80 : 0.55; break;
        case DrumVoiceRole::OpenHat: v = 0.72; break;
        case DrumVoiceRole::Perc: v = (t % 4 == 0) ? 0.56 : 0.43; break;
        case DrumVoiceRole::Tom: v = 0.80; break;
        case DrumVoiceRole::Crash: v = 0.90; break;
        }
        if (ghost) v = 0.30;
        v += (rng.next01() * 2.0 - 1.0) * (0.03 + variation * 0.10);
        return std::clamp(v, 0.18, 1.0);
    };

    auto evalHit = [&](const BarPlan& p, DrumVoiceRole r, int t) {
        const auto hitIt = p.hits.find(r);
        if (hitIt == p.hits.end()) return false;
        bool h = hitIt->second[static_cast<size_t>(t)];
        const double prob = p.probs.at(r)[static_cast<size_t>(t)];
        if (variation <= 0.0 || prob >= 1.0) return h;
        if (h && rng.next01() < variation * 0.30) return false;
        if (!h && rng.next01() < variation * 0.15) return true;
        return h;
    };

    for (int bar = 0; bar < bars; ++bar) {
        const BarPlan& curPlan = (altBars && (bar % 2 == 1)) ? planB : planA;
        for (int i = 0; i < stepsPerBar; ++i) {
            const double start = bar * barBeats + i * 0.25;
            if (start >= lengthBeats - 1e-9) break;
            const int t = templateSlot(i, stepsPerBar);

            const bool openOn = evalHit(curPlan, DrumVoiceRole::OpenHat, t);
            const bool snareOn = evalHit(curPlan, DrumVoiceRole::Snare, t);

            if (evalHit(curPlan, DrumVoiceRole::Kick, t))
                putCell(roles[DrumVoiceRole::Kick].note, start, 0.25, roleVel(DrumVoiceRole::Kick, t, false));
            if (snareOn)
                putCell(roles[DrumVoiceRole::Snare].note, start, 0.25, roleVel(DrumVoiceRole::Snare, t, false));
            else if (curPlan.ghostHit[static_cast<size_t>(t)] &&
                     roles.count(DrumVoiceRole::Snare) &&
                     (variation <= 0.0 || rng.next01() > variation * 0.25))
                putCell(roles[DrumVoiceRole::Snare].note, start, 0.25, roleVel(DrumVoiceRole::Snare, t, true));

            if (evalHit(curPlan, DrumVoiceRole::Clap, t))
                putCell(roles[DrumVoiceRole::Clap].note, start, 0.25, roleVel(DrumVoiceRole::Clap, t, false));
            if (evalHit(curPlan, DrumVoiceRole::Rim, t))
                putCell(roles[DrumVoiceRole::Rim].note, start, 0.25, roleVel(DrumVoiceRole::Rim, t, false));

            if (openOn)
                putCell(roles[DrumVoiceRole::OpenHat].note, start, 0.50, roleVel(DrumVoiceRole::OpenHat, t, false));
            else if (evalHit(curPlan, DrumVoiceRole::ClosedHat, t))
                putCell(roles[DrumVoiceRole::ClosedHat].note, start, 0.25, roleVel(DrumVoiceRole::ClosedHat, t, false));

            if (evalHit(curPlan, DrumVoiceRole::Perc, t))
                putCell(roles[DrumVoiceRole::Perc].note, start, 0.25, roleVel(DrumVoiceRole::Perc, t, false));
        }

        // Crash accent on bar 0 and every 8 bars
        if (density > 1e-6 && roles.count(DrumVoiceRole::Crash) && (bar == 0 || bar % 8 == 0)) {
            const double chance = (bar == 0 ? gA->crash0 : gA->crash0 * 0.7) * density;
            if (rng.next01() < chance)
                putCell(roles[DrumVoiceRole::Crash].note, bar * barBeats, 1.0, 0.90);
        }

        // 4-step crescendo fill every 4th bar
        if (bars >= 2 && (bar + 1) % 4 == 0 && variation > 0.0 && rng.next01() < variation * 0.8) {
            const int fillNote = roles.count(DrumVoiceRole::Tom)
                                     ? roles[DrumVoiceRole::Tom].note
                                     : (roles.count(DrumVoiceRole::Snare) ? roles[DrumVoiceRole::Snare].note : -1);
            if (fillNote >= 0) {
                for (int k = 0; k < 4; ++k) {
                    const int st = stepsPerBar - 4 + k;
                    if (st >= 0)
                        putCell(fillNote, bar * barBeats + st * 0.25, 0.25, 0.50 + k * 0.13);
                }
            }
        }
    }

    std::vector<MidiClipNote> result;
    result.reserve(cells.size());
    for (const auto& kv : cells) result.push_back(kv.second);
    return deoverlapMidiClipNotes(result, lengthBeats);
}

// --- 3. Piano Roll Generative & Transform Tools (Nota Port) -----------------

std::vector<MidiClipNote> applyMidiClipTool(MidiClipToolId tool,
                                            const std::vector<MidiClipNote>& clipNotes,
                                            const std::vector<size_t>& selectedIndices,
                                            const MidiClipToolParams& p,
                                            const MidiClipToolContext& ctx,
                                            MidiClipBlend blend) {
    const double clipLen = std::max(0.25, ctx.length_beats);
    std::vector<MidiClipNote> scoped;
    std::vector<MidiClipNote> untouched;
    const std::unordered_set<size_t> selSet(selectedIndices.begin(), selectedIndices.end());
    const bool hasSel = !selSet.empty();

    for (size_t i = 0; i < clipNotes.size(); ++i) {
        if (!hasSel || selSet.count(i)) scoped.push_back(clipNotes[i]);
        else untouched.push_back(clipNotes[i]);
    }

    const std::vector<MidiClipNote> src = tidyMidiClipNotes(scoped, clipLen);
    const std::vector<int> degrees = midiClipScaleDegrees(ctx.scale_index);
    const bool useScale = p.in_scale && ctx.scale_on;
    auto snap = [&](int pitch) {
        return useScale ? snapPitchToMidiClipScale(pitch, ctx.scale_root, ctx.scale_index)
                        : std::clamp(pitch, 0, 127);
    };

    SplitMixRng rng(static_cast<uint64_t>(ctx.seed) * 0x517CC1B727220A95ULL +
                    static_cast<uint64_t>(tool) * 199ULL + 11ULL);
    const double rate = std::max(0.0625, p.rate);
    const double gate = std::clamp(p.gate, 0.05, 2.0);
    const double amount = std::clamp(p.amount, 0.0, 1.0);

    std::vector<MidiClipNote> produced;

    switch (tool) {
    case MidiClipToolId::GenSeed: {
        // Learns the clip's own vocabulary (intervals, note lengths, onset gaps) and grows a variation
        if (src.size() < 2) {
            produced = src;
            break;
        }
        std::vector<int> intervals;
        std::vector<double> gaps;
        std::vector<double> lengths;
        int minP = 127, maxP = 0;
        for (size_t i = 0; i < src.size(); ++i) {
            lengths.push_back(src[i].length);
            minP = std::min(minP, src[i].pitch);
            maxP = std::max(maxP, src[i].pitch);
            if (i > 0) {
                intervals.push_back(src[i].pitch - src[i - 1].pitch);
                const double g = src[i].start - src[i - 1].start;
                if (g > 1e-5) gaps.push_back(g);
            }
        }
        if (gaps.empty()) gaps.push_back(std::max(0.25, ctx.grid_beats));
        if (intervals.empty()) intervals.push_back(0);

        const int range = std::clamp(p.pulses > 0 ? p.pulses : 12, 2, 24);
        const int center = (minP + maxP) / 2;
        const int lo = std::max(12, center - range);
        const int hi = std::min(115, center + range);
        const double rhythmVar = std::clamp(p.secondary, 0.0, 1.0);
        const double densityMul = std::clamp(gate, 0.35, 2.0);

        int curPitch = src.front().pitch;
        double t = src.front().start;
        size_t step = 0;
        while (t < clipLen - 1e-6 && step < 1024) {
            double vel = src[step % src.size()].velocity;
            vel = std::clamp(vel + (rng.next01() * 2.0 - 1.0) * 0.18, 0.08, 1.0);
            const double len = (rng.next01() < rhythmVar)
                                   ? lengths[static_cast<size_t>(rng.nextInt(0, static_cast<int>(lengths.size())))]
                                   : src[step % src.size()].length;
            produced.push_back(makeNote(snap(curPitch), t, len / densityMul, vel));

            const int iv = (rng.next01() < amount)
                               ? intervals[static_cast<size_t>(rng.nextInt(0, static_cast<int>(intervals.size())))]
                               : intervals[step % intervals.size()];
            curPitch += iv;
            while (curPitch > hi) curPitch -= 12;
            while (curPitch < lo) curPitch += 12;

            const double gap = (rng.next01() < rhythmVar)
                                   ? gaps[static_cast<size_t>(rng.nextInt(0, static_cast<int>(gaps.size())))]
                                   : gaps[step % gaps.size()];
            t += std::max(kMinNoteLen, gap / densityMul);
            ++step;
        }
        break;
    }

    case MidiClipToolId::GenEuclidean: {
        const int steps = std::clamp(p.steps, 1, 32);
        const int pulses = std::clamp(p.pulses, 0, steps);
        const int accents = std::clamp(static_cast<int>(std::lround(p.secondary * pulses)), 0, pulses);
        const auto pat = bjorklundEuclid(steps, pulses, p.rotation);
        const auto accPat = accents > 0 ? bjorklundEuclid(std::max(1, pulses), accents, 0) : std::vector<bool>{};
        const int total = static_cast<int>(std::ceil(clipLen / rate));
        int hitIdx = 0;
        for (int i = 0; i < total; ++i) {
            if (!pat[static_cast<size_t>(posMod(i, steps))]) continue;
            const bool isAcc = !accPat.empty() && accPat[static_cast<size_t>(posMod(hitIdx, static_cast<int>(accPat.size())))];
            produced.push_back(makeNote(p.pitch, i * rate, rate * gate, isAcc ? 1.0 : std::max(0.25, amount)));
            ++hitIdx;
        }
        break;
    }

    case MidiClipToolId::GenStacks: {
        // Grow every note into a diatonic chord voicing (Close, Open, Drop-2, Spread, Power)
        const int voices = std::clamp(p.steps, 1, 5);
        const int voicing = std::clamp(p.mode, 0, 4);
        const double falloff = std::clamp(p.secondary, 0.0, 0.85);
        static constexpr int kSemiStack[6] = {0, 4, 7, 11, 14, 17};

        for (const MidiClipNote& rootNote : src) {
            std::vector<int> stack = {rootNote.pitch};
            const int rootDeg = degreeOfMidiClipPitch(degrees, ctx.scale_root, rootNote.pitch);
            for (int v = 1; v <= voices; ++v) {
                const int sp = useScale ? pitchAtMidiClipDegree(degrees, ctx.scale_root, rootDeg + 2 * v)
                                        : (rootNote.pitch + kSemiStack[std::min(v, 5)]);
                stack.push_back(sp);
            }
            if (voicing == 1) { // Open
                for (size_t i = 1; i < stack.size(); i += 2) stack[i] += 12;
            } else if (voicing == 2 && stack.size() >= 2) { // Drop 2
                stack[stack.size() - 2] -= 12;
            } else if (voicing == 3) { // Spread
                for (size_t i = 0; i < stack.size(); ++i) stack[i] += 12 * static_cast<int>(i);
            } else if (voicing == 4) { // Power (1-5-8)
                stack = {rootNote.pitch, rootNote.pitch + 7, rootNote.pitch + 12};
                if (static_cast<int>(stack.size()) > voices + 1) stack.resize(static_cast<size_t>(voices + 1));
            }
            for (size_t i = 0; i < stack.size(); ++i) {
                const double vMul = 1.0 - falloff * (static_cast<double>(i) / std::max<size_t>(1, stack.size() - 1));
                produced.push_back(makeNote(stack[i], rootNote.start, rootNote.length, rootNote.velocity * vMul));
            }
        }
        break;
    }

    case MidiClipToolId::GenRhythm: {
        const int steps = std::clamp(p.steps, 1, 32);
        const double variation = std::clamp(p.secondary, 0.0, 1.0);
        auto rollHit = [&](int slot) {
            if (amount <= 0.0) return false;
            const double m = metricWeight(slot, steps);
            return rng.next01() < std::min(1.0, amount * 1.35 * std::pow(m, 2.0 - 1.6 * amount));
        };
        std::vector<bool> base(static_cast<size_t>(steps), false);
        for (int i = 0; i < steps; ++i) base[static_cast<size_t>(i)] = rollHit(i);
        if (amount >= 0.2) base[0] = true; // Downbeat guard

        const int total = static_cast<int>(std::ceil(clipLen / rate));
        for (int i = 0; i < total; ++i) {
            const int slot = posMod(i, steps);
            bool hit = base[static_cast<size_t>(slot)];
            if (i >= steps && variation > 0.0 && rng.next01() < variation) hit = rollHit(slot);
            if (!hit) continue;
            const double m = metricWeight(slot, steps);
            const double vel = 0.88 * (1.0 - 0.42 * (1.0 - m));
            produced.push_back(makeNote(p.pitch, i * rate, rate * gate, vel));
        }
        break;
    }

    case MidiClipToolId::TxRecombine: {
        // Modes: 0=Shuffle Pitch, 1=Shuffle Rhythm, 2=Shuffle Both, 3=Rotate Pitch,
        //        4=Reverse Pitch, 5=Mirror Pitch, 6=Reverse Time
        if (src.size() < 2) {
            produced = src;
            break;
        }
        produced = src;
        const int chunk = std::clamp(p.steps, 1, 8);
        const int mode = std::clamp(p.mode, 0, 6);

        auto chunkPitches = [&]() {
            std::vector<std::vector<int>> chunks;
            for (size_t i = 0; i < produced.size(); i += static_cast<size_t>(chunk)) {
                std::vector<int> c;
                for (size_t k = i; k < std::min(produced.size(), i + static_cast<size_t>(chunk)); ++k)
                    c.push_back(produced[k].pitch);
                chunks.push_back(std::move(c));
            }
            return chunks;
        };
        auto chunkSlots = [&]() {
            std::vector<std::vector<std::pair<double, double>>> chunks;
            for (size_t i = 0; i < produced.size(); i += static_cast<size_t>(chunk)) {
                std::vector<std::pair<double, double>> c;
                for (size_t k = i; k < std::min(produced.size(), i + static_cast<size_t>(chunk)); ++k)
                    c.emplace_back(produced[k].start, produced[k].length);
                chunks.push_back(std::move(c));
            }
            return chunks;
        };

        if (mode == 0 || mode == 2) {
            auto pc = chunkPitches();
            partialShuffle(pc, amount, rng);
            size_t idx = 0;
            for (const auto& c : pc)
                for (int pt : c)
                    if (idx < produced.size()) produced[idx++].pitch = pt;
        }
        if (mode == 1 || mode == 2) {
            auto sc = chunkSlots();
            partialShuffle(sc, amount, rng);
            size_t idx = 0;
            for (const auto& c : sc)
                for (const auto& [st, ln] : c)
                    if (idx < produced.size()) {
                        produced[idx].start = st;
                        produced[idx].length = ln;
                        ++idx;
                    }
        }
        if (mode == 3) { // Rotate Pitch
            const int rot = p.rotation != 0 ? p.rotation : 1;
            std::vector<int> pts;
            for (const auto& n : src) pts.push_back(n.pitch);
            for (size_t i = 0; i < produced.size(); ++i)
                produced[i].pitch = pts[static_cast<size_t>(posMod(static_cast<int>(i) + rot, static_cast<int>(pts.size())))];
        } else if (mode == 4) { // Reverse Pitch
            for (size_t i = 0; i < produced.size(); ++i)
                produced[i].pitch = src[src.size() - 1 - i].pitch;
        } else if (mode == 5) { // Mirror Pitch around average, snapped into scale
            double avg = 0.0;
            for (const auto& n : produced) avg += n.pitch;
            avg /= static_cast<double>(produced.size());
            for (auto& n : produced)
                n.pitch = snap(static_cast<int>(std::lround(2.0 * avg - n.pitch)));
        } else if (mode == 6) { // Reverse Time
            double lo = produced.front().start;
            double hi = produced.front().start + produced.front().length;
            for (const auto& n : produced) {
                lo = std::min(lo, n.start);
                hi = std::max(hi, n.start + n.length);
            }
            for (auto& n : produced) n.start = lo + hi - (n.start + n.length);
        }
        break;
    }

    case MidiClipToolId::TxOrnament: {
        // 0=Grace, 1=Trill, 2=Mordent, 3=Turn, 4=Flam, 5=Roll/Ratchet
        const int type = std::clamp(p.mode, 0, 5);
        const int interval = (p.rotation == 0) ? 1 : p.rotation;
        auto auxPitch = [&](int basePitch, int stepDeg) {
            if (!useScale) return std::clamp(basePitch + stepDeg, 0, 127);
            const int d = degreeOfMidiClipPitch(degrees, ctx.scale_root, basePitch);
            return pitchAtMidiClipDegree(degrees, ctx.scale_root, d + stepDeg);
        };
        for (const MidiClipNote& n : src) {
            if (rng.next01() > amount) {
                produced.push_back(n);
                continue;
            }
            const int aux = auxPitch(n.pitch, interval);
            const double len = n.length;
            const double step = std::min(rate, len * 0.5);
            const double auxVel = n.velocity * 0.76;

            if (type == 0) { // Grace
                produced.push_back(makeNote(aux, n.start, step, auxVel));
                produced.push_back(makeNote(n.pitch, n.start + step, len - step, n.velocity));
            } else if (type == 1) { // Trill
                int k = 0;
                for (double t = n.start; t < n.start + len - 1e-6; t += step, ++k)
                    produced.push_back(makeNote((k % 2 == 0) ? n.pitch : aux, t,
                                                std::min(step, n.start + len - t),
                                                (k % 2 == 0) ? n.velocity : auxVel));
            } else if (type == 2) { // Mordent
                produced.push_back(makeNote(n.pitch, n.start, step, n.velocity));
                produced.push_back(makeNote(aux, n.start + step, step, auxVel));
                produced.push_back(makeNote(n.pitch, n.start + step * 2.0, std::max(kMinNoteLen, len - step * 2.0), n.velocity));
            } else if (type == 3) { // Turn
                const int upper = auxPitch(n.pitch, std::abs(interval));
                const int lower = auxPitch(n.pitch, -std::abs(interval));
                const double q = std::min(step, len * 0.25);
                produced.push_back(makeNote(upper, n.start, q, auxVel));
                produced.push_back(makeNote(n.pitch, n.start + q, q, n.velocity));
                produced.push_back(makeNote(lower, n.start + q * 2.0, q, auxVel));
                produced.push_back(makeNote(n.pitch, n.start + q * 3.0, std::max(kMinNoteLen, len - q * 3.0), n.velocity));
            } else if (type == 4) { // Flam
                produced.push_back(makeNote(n.pitch, std::max(0.0, n.start - step * 0.5), step * 0.5, auxVel * 0.65));
                produced.push_back(n);
            } else { // Roll / Ratchet
                for (double t = n.start; t < n.start + len - 1e-6; t += step) {
                    const double frac = (t - n.start) / std::max(1e-6, len);
                    const double v = n.velocity * (1.0 - frac * 0.28);
                    produced.push_back(makeNote(n.pitch, t, std::min(step, n.start + len - t) * 0.88, v));
                }
            }
        }
        break;
    }

    case MidiClipToolId::TxArpeggiate: {
        // Styles: 0=Up, 1=Down, 2=Up-Down, 3=Converge, 4=Diverge, 5=Random, 6=Chord
        const int style = std::clamp(p.mode, 0, 6);
        const int octaves = std::clamp(p.steps, 1, 4);
        const auto chords = groupChords(src);

        for (size_t c = 0; c < chords.size(); ++c) {
            const auto& chord = chords[c];
            const double start = chord.front().start;
            double end = start;
            double avgVel = 0.0;
            for (const auto& n : chord) {
                end = std::max(end, n.start + n.length);
                avgVel += n.velocity;
            }
            avgVel /= static_cast<double>(chord.size());
            if (c + 1 < chords.size()) end = std::min(end, chords[c + 1].front().start);
            if (end - start < rate * 0.5) end = start + rate;

            std::vector<int> up;
            for (int o = 0; o < octaves; ++o)
                for (const auto& n : chord) up.push_back(std::clamp(n.pitch + o * 12, 0, 127));
            std::sort(up.begin(), up.end());
            up.erase(std::unique(up.begin(), up.end()), up.end());
            if (up.empty()) continue;

            std::vector<int> seq = up;
            if (style == 1) {
                std::reverse(seq.begin(), seq.end());
            } else if (style == 2) {
                for (int i = static_cast<int>(up.size()) - 2; i >= 1; --i)
                    seq.push_back(up[static_cast<size_t>(i)]);
            } else if (style == 3 || style == 4) {
                seq.clear();
                for (int lo = 0, hi = static_cast<int>(up.size()) - 1; lo <= hi; ++lo, --hi) {
                    seq.push_back(up[static_cast<size_t>(lo)]);
                    if (lo != hi) seq.push_back(up[static_cast<size_t>(hi)]);
                }
                if (style == 4) std::reverse(seq.begin(), seq.end());
            } else if (style == 5) {
                partialShuffle(seq, 1.0, rng);
            }

            int st = 0;
            for (double t = start; t < end - 1e-6; t += rate, ++st) {
                if (style == 6) {
                    const int cyc = posMod(st, octaves);
                    for (const auto& n : chord)
                        produced.push_back(makeNote(n.pitch + cyc * 12, t, rate * gate, avgVel));
                } else {
                    const int pt = seq[static_cast<size_t>(posMod(st, static_cast<int>(seq.size())))];
                    produced.push_back(makeNote(pt, t, rate * gate, avgVel));
                }
            }
        }
        break;
    }

    case MidiClipToolId::TxConnect: {
        // Fill gaps between top-voice notes with diatonic passing runs
        produced = src;
        const auto chords = groupChords(produced);
        std::vector<size_t> topLine;
        for (const auto& ch : chords) {
            const auto& top = ch.back();
            for (size_t i = 0; i < produced.size(); ++i) {
                if (produced[i].pitch == top.pitch && std::fabs(produced[i].start - top.start) < 1e-6) {
                    topLine.push_back(i);
                    break;
                }
            }
        }
        const int maxSteps = std::clamp(p.steps, 1, 16);
        std::vector<MidiClipNote> runs;
        for (size_t i = 0; i + 1 < topLine.size(); ++i) {
            MidiClipNote& a = produced[topLine[i]];
            const MidiClipNote& b = produced[topLine[i + 1]];
            if (a.pitch == b.pitch) continue;
            const double avail = b.start - (a.start + rate);
            if (avail < rate * 0.99) continue;
            const int steps = std::min(maxSteps, static_cast<int>(std::floor(avail * amount / rate + 1e-6)));
            if (steps <= 0) continue;

            const double runStart = b.start - steps * rate;
            if (a.start + a.length > runStart) a.length = std::max(kMinNoteLen, runStart - a.start);

            for (int k = 0; k < steps; ++k) {
                const double f = static_cast<double>(k + 1) / (steps + 1);
                int pt = 0;
                if (useScale) {
                    const int da = degreeOfMidiClipPitch(degrees, ctx.scale_root, a.pitch);
                    const int db = degreeOfMidiClipPitch(degrees, ctx.scale_root, b.pitch);
                    pt = pitchAtMidiClipDegree(degrees, ctx.scale_root,
                                               static_cast<int>(std::lround(da + (db - da) * f)));
                } else {
                    pt = static_cast<int>(std::lround(a.pitch + (b.pitch - a.pitch) * f));
                }
                if (pt == b.pitch) pt += (a.pitch > b.pitch ? 1 : -1);
                runs.push_back(makeNote(pt, runStart + k * rate, rate * gate, a.velocity * 0.72));
            }
        }
        produced.insert(produced.end(), runs.begin(), runs.end());
        break;
    }

    case MidiClipToolId::TxStrum: {
        const auto chords = groupChords(src);
        const int dir = std::clamp(p.mode, 0, 4);
        const double strumSpan = std::clamp(p.amount * 0.5, 0.0, 0.75);
        const double tension = std::clamp(p.secondary * 2.0 - 1.0, -1.0, 1.0);

        for (size_t c = 0; c < chords.size(); ++c) {
            const auto& chord = chords[c];
            const int n = static_cast<int>(chord.size());
            if (n < 2) {
                produced.insert(produced.end(), chord.begin(), chord.end());
                continue;
            }
            std::vector<int> order(static_cast<size_t>(n));
            std::iota(order.begin(), order.end(), 0);
            if (dir == 1 || (dir == 2 && (c % 2 == 1))) std::reverse(order.begin(), order.end());
            else if (dir == 3) {
                std::sort(order.begin(), order.end(), [n](int a, int b) {
                    return std::fabs(a - (n - 1) * 0.5) < std::fabs(b - (n - 1) * 0.5);
                });
            } else if (dir == 4) {
                partialShuffle(order, 1.0, rng);
            }
            for (int k = 0; k < n; ++k) {
                MidiClipNote note = chord[static_cast<size_t>(order[static_cast<size_t>(k)])];
                const double f = bendCurve(static_cast<double>(k) / (n - 1), tension);
                const double off = strumSpan * f;
                const double end = note.start + note.length;
                note.start += off;
                note.length = std::max(kMinNoteLen, end - note.start);
                produced.push_back(note);
            }
        }
        break;
    }

    case MidiClipToolId::TxQuantize: {
        const double grid = std::max(0.03125, rate);
        const double swing = std::clamp(p.secondary * 2.0 - 1.0, -0.75, 0.75);
        const double humanize = std::clamp((1.0 - p.gate) * 0.12, 0.0, 0.12);

        for (MidiClipNote n : src) {
            const double idx = std::round(n.start / grid);
            double target = idx * grid;
            if (std::fabs(swing) > 1e-5 && posMod(static_cast<int>(idx), 2) == 1)
                target += grid * 0.5 * swing;
            n.start = n.start + (target - n.start) * amount;
            if (humanize > 0.0) {
                n.start += (rng.next01() * 2.0 - 1.0) * humanize;
                n.velocity = static_cast<float>(
                    std::clamp(n.velocity + (rng.next01() * 2.0 - 1.0) * humanize * 1.5, 0.05, 1.0));
            }
            produced.push_back(n);
        }
        break;
    }

    case MidiClipToolId::TxVelocityShaper: {
        // Shapes: 0=Ramp Up, 1=Ramp Down, 2=Sine, 3=Triangle, 4=Random, 5=Downbeat Accent
        const int shape = std::clamp(p.mode, 0, 5);
        const double period = std::max(0.25, rate * 4.0);
        const double rndAmt = std::clamp(p.secondary, 0.0, 1.0);

        for (MidiClipNote n : src) {
            const double cyc = n.start / period;
            const double t = cyc - std::floor(cyc);
            double u = 0.5;
            switch (shape) {
            case 0: u = t; break;
            case 1: u = 1.0 - t; break;
            case 2: u = 0.5 + 0.5 * std::sin(t * 6.283185307179586); break;
            case 3: u = 1.0 - std::fabs(t * 2.0 - 1.0); break;
            case 4: u = rng.next01(); break;
            default: u = (t < 0.05) ? 1.0 : 0.42; break;
            }
            double shaped = std::clamp(0.30 + u * 0.68, 0.05, 1.0);
            if (rndAmt > 0.0)
                shaped = std::clamp(shaped + (rng.next01() * 2.0 - 1.0) * rndAmt * 0.35, 0.05, 1.0);
            n.velocity = static_cast<float>(std::clamp(n.velocity + (shaped - n.velocity) * amount, 0.02, 1.0));
            produced.push_back(n);
        }
        break;
    }
    }

    std::vector<MidiClipNote> combined = std::move(untouched);
    if (blend == MidiClipBlend::Add) {
        combined.insert(combined.end(), src.begin(), src.end());
    }
    combined.insert(combined.end(), produced.begin(), produced.end());
    return deoverlapMidiClipNotes(combined, clipLen);
}

} // namespace rona::core
