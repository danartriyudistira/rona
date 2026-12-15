#include "core/drum_sequencer.h"

#include <algorithm>
#include <cmath>

namespace rona::core {
namespace {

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

std::string paramStr(const json& params, const char* key, const char* fallback) {
    if (!params.is_object()) return fallback;
    const auto it = params.find(key);
    if (it == params.end() || !it->is_string()) return fallback;
    return it->get<std::string>();
}

} // namespace

float stepVelocityLevel(StepVelocityType type) {
    // Matches gStepVelocityLevels in Syntetika-Studio/Source/SynthGlobals.cpp (lines 99-101)
    switch (type) {
    case StepVelocityType::Ghost:
        return 0.4f;
    case StepVelocityType::Normal:
        return 0.8f;
    case StepVelocityType::Accent:
        return 1.0f;
    }
    return 0.8f;
}

DrumStepInterval drumStepIntervalFromString(const std::string& s) {
    if (s == "4n") return DrumStepInterval::Interval_4n;
    if (s == "4nt") return DrumStepInterval::Interval_4nt;
    if (s == "8n") return DrumStepInterval::Interval_8n;
    if (s == "8nt") return DrumStepInterval::Interval_8nt;
    if (s == "16n") return DrumStepInterval::Interval_16n;
    if (s == "16nt") return DrumStepInterval::Interval_16nt;
    if (s == "32n") return DrumStepInterval::Interval_32n;
    if (s == "32nt") return DrumStepInterval::Interval_32nt;
    if (s == "64n") return DrumStepInterval::Interval_64n;
    return DrumStepInterval::Interval_16n;
}

const char* drumStepIntervalToString(DrumStepInterval interval) {
    switch (interval) {
    case DrumStepInterval::Interval_4n:
        return "4n";
    case DrumStepInterval::Interval_4nt:
        return "4nt";
    case DrumStepInterval::Interval_8n:
        return "8n";
    case DrumStepInterval::Interval_8nt:
        return "8nt";
    case DrumStepInterval::Interval_16n:
        return "16n";
    case DrumStepInterval::Interval_16nt:
        return "16nt";
    case DrumStepInterval::Interval_32n:
        return "32n";
    case DrumStepInterval::Interval_32nt:
        return "32nt";
    case DrumStepInterval::Interval_64n:
        return "64n";
    }
    return "16n";
}

int stepsPerStandardMeasure(DrumStepInterval interval) {
    switch (interval) {
    case DrumStepInterval::Interval_4n:
        return 4;
    case DrumStepInterval::Interval_4nt:
        return 6;
    case DrumStepInterval::Interval_8n:
        return 8;
    case DrumStepInterval::Interval_8nt:
        return 12;
    case DrumStepInterval::Interval_16n:
        return 16;
    case DrumStepInterval::Interval_16nt:
        return 24;
    case DrumStepInterval::Interval_32n:
        return 32;
    case DrumStepInterval::Interval_32nt:
        return 48;
    case DrumStepInterval::Interval_64n:
        return 64;
    }
    return 16;
}

DrumSequencerConfig::DrumSequencerConfig() {
    for (int r = 0; r < kNumStepSeqRows; ++r) {
        row_pitches[static_cast<size_t>(r)] = r;
        row_offsets[static_cast<size_t>(r)] = 0.0f;
        grid[static_cast<size_t>(r)].fill(0.0f);
        meta_step_masks[static_cast<size_t>(r)].fill(0xFFu);
    }
}

DrumSequencerEngine::DrumSequencerEngine() {
    applyPresetPattern("syntetika_808", 1u);
}

const char* DrumSequencerEngine::rowName(int row) {
    // Matches the 16 pad directories in assets/drums/drums.json
    static constexpr const char* kRowNames[kNumStepSeqRows] = {
        "0 Kick A",  "1 Clap A",  "2 HatCl A", "3 HatOp A",
        "4 Kick B",  "5 Snare A", "6 HatCl B", "7 Perc A",
        "8 Kick C",  "9 Clap B",  "10 HatCl C","11 HatOp B",
        "12 Kick D", "13 Snare B","14 HatCl D","15 Perc B",
    };
    if (row < 0 || row >= kNumStepSeqRows) return "Pad";
    return kRowNames[row];
}

int DrumSequencerEngine::numSteps() const {
    const int perBar = stepsPerStandardMeasure(config_.step_interval);
    const int measures = std::clamp(config_.num_measures, 1, 4);
    return std::clamp(perBar * measures, 1, kMetaStepMax);
}

int DrumSequencerEngine::getStepVelocity127(int step, int row) const {
    return static_cast<int>(std::lround(std::clamp(getCell(step, row), 0.0f, 1.0f) * 127.0f));
}

void DrumSequencerEngine::setStepVelocity127(int step, int row, int velocity127) {
    setCell(step, row, std::clamp(static_cast<float>(velocity127) / 127.0f, 0.0f, 1.0f));
}

float DrumSequencerEngine::getCell(int col, int row) const {
    if (row < 0 || row >= kNumStepSeqRows || col < 0 || col >= kMetaStepMax) return 0.0f;
    return config_.grid[static_cast<size_t>(row)][static_cast<size_t>(col)];
}

void DrumSequencerEngine::setCell(int col, int row, float val01) {
    if (row < 0 || row >= kNumStepSeqRows || col < 0 || col >= kMetaStepMax) return;
    config_.grid[static_cast<size_t>(row)][static_cast<size_t>(col)] =
        std::clamp(val01, 0.0f, 1.0f);
    config_.has_custom_grid = true;
}

uint8_t DrumSequencerEngine::getMetaStepMask(int col, int row) const {
    if (row < 0 || row >= kNumStepSeqRows || col < 0 || col >= kMetaStepMax) return 0xFFu;
    return config_.meta_step_masks[static_cast<size_t>(row)][static_cast<size_t>(col)];
}

void DrumSequencerEngine::setMetaStepMask(int col, int row, uint8_t mask) {
    if (row < 0 || row >= kNumStepSeqRows || col < 0 || col >= kMetaStepMax) return;
    config_.meta_step_masks[static_cast<size_t>(row)][static_cast<size_t>(col)] = mask;
    config_.has_custom_grid = true;
}

void DrumSequencerEngine::toggleMetaStepBit(int col, int row, int metaStepBit) {
    if (metaStepBit < 0 || metaStepBit >= kMetaStepLoop) return;
    const uint8_t cur = getMetaStepMask(col, row);
    setMetaStepMask(col, row, static_cast<uint8_t>(cur ^ (1u << metaStepBit)));
}

bool DrumSequencerEngine::isMetaStepActive(int measureIndex, int col, int row) const {
    if (row < 0 || row >= numRows() || col < 0 || col >= kMetaStepMax) return false;
    const int metaStep = ((measureIndex % kMetaStepLoop) + kMetaStepLoop) % kMetaStepLoop;
    const uint8_t mask =
        config_.meta_step_masks[static_cast<size_t>(row)][static_cast<size_t>(col)];
    return (mask & (1u << metaStep)) != 0;
}

int DrumSequencerEngine::rowPitch(int row) const {
    if (row < 0 || row >= kNumStepSeqRows) return 0;
    return config_.row_pitches[static_cast<size_t>(row)];
}

void DrumSequencerEngine::setRowPitch(int row, int pitch) {
    if (row < 0 || row >= kNumStepSeqRows) return;
    config_.row_pitches[static_cast<size_t>(row)] = std::clamp(pitch, 0, 127);
}

float DrumSequencerEngine::rowOffset(int row) const {
    if (row < 0 || row >= kNumStepSeqRows) return 0.0f;
    return config_.row_offsets[static_cast<size_t>(row)];
}

void DrumSequencerEngine::setRowOffset(int row, float offset) {
    if (row < 0 || row >= kNumStepSeqRows) return;
    config_.row_offsets[static_cast<size_t>(row)] = std::clamp(offset, -1.0f, 1.0f);
}

void DrumSequencerEngine::randomizeRow(int row, uint32_t seedSalt) {
    if (row < 0 || row >= kNumStepSeqRows) return;
    const int cols = numSteps();
    const uint32_t baseSeed = config_.seed * 2654435761u + static_cast<uint32_t>(row * 1013) + seedSalt;

    // Matches Syntetika-Studio StepSequencer::RandomizeRow (lines 799-811):
    // For each col, if rand < r_amt, value = (rand < r_den) ? rand(0..1) : 0
    for (int col = 0; col < cols; ++col) {
        const float rAmt = hash01(baseSeed, static_cast<uint32_t>(col * 3 + 1));
        if (rAmt < config_.randomization_amount) {
            float value = 0.0f;
            const float rDen = hash01(baseSeed, static_cast<uint32_t>(col * 3 + 2));
            if (rDen < config_.randomization_density) {
                const float rVal = hash01(baseSeed, static_cast<uint32_t>(col * 3 + 3));
                value = 0.35f + rVal * 0.65f;
            }
            config_.grid[static_cast<size_t>(row)][static_cast<size_t>(col)] = value;
        }
    }
    config_.has_custom_grid = true;
}

void DrumSequencerEngine::randomizeAll(uint32_t seedSalt) {
    const int rows = numRows();
    for (int r = 0; r < rows; ++r) {
        randomizeRow(r, seedSalt + static_cast<uint32_t>(r * 37));
    }
    // Anchor downbeat kicks (matches drumseq_randomize.py lines 19-21)
    const int cols = numSteps();
    for (int step = 0; step < cols; step += 4) {
        const int kickRow = (hashU32(config_.seed + static_cast<uint32_t>(step) + seedSalt) & 1u)
                                ? 0
                                : std::min(4, rows - 1);
        config_.grid[static_cast<size_t>(kickRow)][static_cast<size_t>(step)] = 1.0f;
    }
    config_.has_custom_grid = true;
}

void DrumSequencerEngine::shiftSteps(int shiftDelta) {
    const int cols = numSteps();
    if (cols <= 1 || shiftDelta == 0) return;
    const int shift = ((shiftDelta % cols) + cols) % cols;
    if (shift == 0) return;

    // Matches Syntetika-Studio StepSequencer::ButtonClicked shift left/right (lines 871-884)
    for (int r = 0; r < kNumStepSeqRows; ++r) {
        std::array<float, kMetaStepMax> oldRow = config_.grid[static_cast<size_t>(r)];
        std::array<uint8_t, kMetaStepMax> oldMask =
            config_.meta_step_masks[static_cast<size_t>(r)];
        for (int c = 0; c < cols; ++c) {
            const int srcCol = (c - shift + cols) % cols;
            config_.grid[static_cast<size_t>(r)][static_cast<size_t>(c)] =
                oldRow[static_cast<size_t>(srcCol)];
            config_.meta_step_masks[static_cast<size_t>(r)][static_cast<size_t>(c)] =
                oldMask[static_cast<size_t>(srcCol)];
        }
    }
    config_.has_custom_grid = true;
}

void DrumSequencerEngine::clear() {
    for (int r = 0; r < kNumStepSeqRows; ++r) {
        config_.grid[static_cast<size_t>(r)].fill(0.0f);
        config_.meta_step_masks[static_cast<size_t>(r)].fill(0xFFu);
    }
    config_.has_custom_grid = true;
}

void DrumSequencerEngine::applyPresetPattern(const std::string& style, uint32_t seed) {
    for (int r = 0; r < kNumStepSeqRows; ++r) {
        config_.grid[static_cast<size_t>(r)].fill(0.0f);
        config_.meta_step_masks[static_cast<size_t>(r)].fill(0xFFu);
    }

    const int cols = numSteps();
    const float ghost = stepVelocityLevel(StepVelocityType::Ghost);
    const float norm = stepVelocityLevel(StepVelocityType::Normal);
    const float acc = stepVelocityLevel(StepVelocityType::Accent);

    // Helper for Infinite DrumPatterns.h notation ('X'=Accent, 'x'=Normal, 'o'=Ghost, '.'=Rest)
    // mapped to our 8 DrumPlayer 808kit rows:
    // 0: Kick A, 1: Clap A, 2: HatCl A, 3: HatOp A, 4: Kick B/Tom, 5: Snare A, 6: HatCl B, 7: Perc/Bell
    auto applyInfiniteLanes = [&](const char* kickA, const char* snare, const char* hatCl,
                                  const char* hatOp, const char* clap, const char* kickB,
                                  const char* hatB, const char* perc) {
        const char* rowPatterns[8] = {kickA, clap, hatCl, hatOp, kickB, snare, hatB, perc};
        for (int r = 0; r < 8; ++r) {
            const char* pat = rowPatterns[r];
            if (!pat) continue;
            int patLen = 0;
            while (pat[patLen] != '\0') ++patLen;
            if (patLen <= 0) continue;
            for (int c = 0; c < cols; ++c) {
                const char ch = pat[c % patLen];
                float v = 0.0f;
                if (ch == 'X') v = acc;
                else if (ch == 'x') v = norm;
                else if (ch == 'o') v = ghost;
                config_.grid[static_cast<size_t>(r)][static_cast<size_t>(c)] = v;
            }
        }
    };

    const bool isPartB = (config_.groove_part == "part_b");
    const bool isPartC = (config_.groove_part == "part_c");

    if (style == "rock_pop") {
        if (isPartB) {
            applyInfiniteLanes("X.......X.......", nullptr, "x.x.x.x.x.x.x.x.", nullptr,
                               "....X.......X...", nullptr, nullptr, nullptr);
        } else if (isPartC) {
            applyInfiniteLanes("X.....x.X.x.....", "....X.......X.XX", "XoxXXoxXXoxX....",
                               "X...............", "....X.......X...", "..............x.",
                               "...............x", "X.x.X.x.X.x.X.x.");
        } else {
            applyInfiniteLanes("X.....x.X.......", "....X.......X...", "XoxoXoxoXoxoXoxo",
                               nullptr, nullptr, nullptr, nullptr, nullptr);
        }
    } else if (style == "funk_breaks") {
        if (isPartB) {
            applyInfiniteLanes("X..x......x.....", "....X..o....X...", "x.x.x.x.x.x.x.x.",
                               nullptr, nullptr, "..o...o...o...o.", nullptr, "X..x..X...x.x...");
        } else if (isPartC) {
            applyInfiniteLanes("X.x...x...x..x..", "....X..o.o..X.XX", "XxxoXxxoXxxo....",
                               "X.......X.......", "....X.......X...", "............x.x.",
                               "..............xx", "X..x..X...x.X...");
        } else {
            applyInfiniteLanes("X.x.......x..x..", "....X..o.o..X..o", "XxxoXxxoXxxoXxxo",
                               "..............x.", nullptr, nullptr, nullptr, "..x...x...x...x.");
        }
    } else if (style == "hip_hop") {
        if (isPartB) {
            applyInfiniteLanes("X..x......x.....", nullptr, "x.x.x.x.x.x.x.x.", nullptr,
                               "....X.......X...", ".......o.....o..", nullptr, nullptr);
        } else if (isPartC) {
            applyInfiniteLanes("X..x..X...x..x..", "....X.......X.xX", "X.x.X.xxx.x.X.xx",
                               "..x.......x.....", "....X.......X...", "......x.......x.",
                               nullptr, "X...x...X...x...");
        } else {
            applyInfiniteLanes("X..x......x..x..", "....X.......X..o", "X.x.x.x.X.x.x.x.",
                               "......x.........", "....X.......X...", nullptr, nullptr, nullptr);
        }
    } else if (style == "electronic") {
        if (isPartB) {
            applyInfiniteLanes("X...X...X...X...", nullptr, "..x...x...x...x.", "..X...X...X...X.",
                               "....X.......X...", nullptr, "x.o.x.o.x.o.x.o.", nullptr);
        } else if (isPartC) {
            applyInfiniteLanes("X...X...X...X.x.", "....X.......X.XX", "xoxoxoxoxoxoxoxo",
                               "..X...X...X...X.", "....X.......X...", "..o...o...o...o.",
                               "x.x.x.x.x.x.XXXX", "X..x..X...x.x...");
        } else {
            applyInfiniteLanes("X...X...X...X...", "....X.......X...", "x.x.x.x.x.x.x.x.",
                               "..X...X...X...X.", "....X.......X...", nullptr, nullptr,
                               "..o...o...o...o.");
        }
    } else if (style == "latin_caribbean") {
        // Dembow / Reggaeton + Son Clave 3-2
        if (isPartB) {
            applyInfiniteLanes("X.......X.......", nullptr, "x.x.x.x.x.x.x.x.", nullptr,
                               "X..x..X...x.x...", "..o.o.....o.o...", nullptr, "X..x..X...x.x...");
        } else if (isPartC) {
            applyInfiniteLanes("X...X...X...X...", "...X..X....X..XX", "x.x.x.x.x.x.xxxx",
                               "X.......X.......", "...X..X....X..X.", "..x...x...x...x.",
                               nullptr, "X..x..X...x.x...");
        } else {
            applyInfiniteLanes("X...X...X...X...", "...X..X....X..X.", "x.x.x.x.x.x.x.x.",
                               nullptr, nullptr, "..o...o...o...o.", nullptr, "X..x..X...x.x...");
        }
    } else if (style == "brazil") {
        // Bossa Nova / Samba partido-alto
        if (isPartB) {
            applyInfiniteLanes("X..xX..xX..xX..x", nullptr, "x.x.x.x.x.x.x.x.", nullptr,
                               "X..x..x...x.x...", "X..xX..xX..xX..x", nullptr, nullptr);
        } else if (isPartC) {
            applyInfiniteLanes("X..xX..xX..xX..x", "..x..x..x..x.xXX", "xxxxxxxxxxxxxxxx",
                               "......X.......X.", "X..x..x...x.x...", "..oX..oX..oX..oX",
                               nullptr, "X.xx.xX.xx.xX.xx");
        } else {
            applyInfiniteLanes("X..xX..xX..xX..x", nullptr, "x.x.x.x.x.x.x.x.", nullptr,
                               "X..x..x...x.x...", "..o...o...o...o.", nullptr, "X..x..x...x.x...");
        }
    } else if (style == "mena_arabic") {
        // Maqsum / Baladi / Malfuf
        if (isPartB) {
            applyInfiniteLanes("X..x..x...x.....", "....X.......X...", "x.x.x.x.x.x.x.x.",
                               nullptr, nullptr, "X..x..x...x.....", nullptr, "x.o.x.o.x.o.x.o.");
        } else if (isPartC) {
            applyInfiniteLanes("X.X...X.X.......", "....X..o....X.XX", "xoxoxoxoxoxoxoxo",
                               "X...............", "....X.......X...", "X.X...X.X...x.x.",
                               nullptr, "X.x.X.x.X.x.XXXX");
        } else {
            applyInfiniteLanes("X.X.....X.......", "....X.......X...", "x.o.x.o.x.o.x.o.",
                               nullptr, nullptr, "..x.....x.......", "......o.......o.",
                               "X.x.x.X.x.x.X.x.");
        }
    } else if (style == "india_tabla") {
        // Teen Taal / Bhajani groove
        if (isPartB) {
            applyInfiniteLanes("X..x..X.....x...", nullptr, "x.o.x.o.x.o.x.o.", nullptr,
                               nullptr, "X..x..X...x.x...", "..o..o..o..o..o.", "X...X...X...X...");
        } else if (isPartC) {
            applyInfiniteLanes("X..x..X.X..x..X.", "....X..o....X.XX", "xoxoxoxoxoxoxoxo",
                               "X.......X.......", nullptr, "X.x.X.x.X.x.x.x.",
                               ".o.o.o.o.o.o.xxx", "X...X...X...XXXX");
        } else {
            applyInfiniteLanes("X..x..X...x.....", "....X.......X..o", "x.o.x.o.x.o.x.o.",
                               nullptr, nullptr, "X..x..x...x.x...", ".o..o..o..o..o..",
                               "X.......X.......");
        }
    } else if (style == "africa_world") {
        // Afrobeat / 12-8 bell & polyrhythm
        if (isPartB) {
            applyInfiniteLanes("X.....X...x.....", nullptr, "x.x.x.x.x.x.x.x.", nullptr,
                               "..x..x...x..x...", "X..x..X...x.x...", nullptr, "X.x.X.x.X.x.X.x.");
        } else if (isPartC) {
            applyInfiniteLanes("X..x..X...x.X...", "....X..o.x..X.XX", "XxxoXxxoXxxoXxxx",
                               "......X.......X.", "..x..x...x..x...", "X..x..X...x.x...",
                               ".o..o..o..o.xxxx", "X.x.X.x.X.x.X.x.");
        } else {
            applyInfiniteLanes("X..x..X...x.....", "....X..o....X...", "X.x.x.X.x.x.X.x.",
                               "......x.......x.", nullptr, "..o..x....o..x..", nullptr,
                               "X..x..X...x.x...");
        }
    } else if (style == "jazz_swing") {
        // Jazz ride spang-a-lang + 2 & 4 hi-hat chick
        if (isPartB) {
            applyInfiniteLanes("X.......o.......", nullptr, "....X.......X...", nullptr,
                               nullptr, "..o...o...o...o.", nullptr, "X..xX.x.X..xX.x.");
        } else if (isPartC) {
            applyInfiniteLanes("X.....o.X.....o.", "..o.X..o..o.X.XX", "....X.......X...",
                               "X...............", nullptr, "..x...x...x.x.x.",
                               "..............xx", "X..xX.x.X..xX.x.");
        } else {
            applyInfiniteLanes("X.....o.o.....o.", "........o..o..o.", "....X.......X...",
                               nullptr, nullptr, nullptr, nullptr, "X..xX.x.X..xX.x.");
        }
    } else {
        for (int c = 0; c < cols; ++c) {
            const int s16 = c % 16;
            if (style == "four_on_floor") {
                if (s16 % 4 == 0) config_.grid[0][static_cast<size_t>(c)] = acc;
                if (s16 == 4 || s16 == 12) {
                    if (!isPartB) config_.grid[1][static_cast<size_t>(c)] = norm;
                    config_.grid[5][static_cast<size_t>(c)] = acc;
                }
                if (s16 % 2 == 0) config_.grid[2][static_cast<size_t>(c)] = norm;
                if (s16 % 4 == 2) config_.grid[3][static_cast<size_t>(c)] = norm;
                if (s16 == 7 || s16 == 15) config_.grid[7][static_cast<size_t>(c)] = ghost;
                if (isPartC && s16 >= 13) config_.grid[5][static_cast<size_t>(c)] = acc;
            } else if (style == "breakbeat") {
                if (s16 == 0 || s16 == 10) config_.grid[0][static_cast<size_t>(c)] = acc;
                if (s16 == 6) config_.grid[4][static_cast<size_t>(c)] = norm;
                if (!isPartB && (s16 == 4 || s16 == 12))
                    config_.grid[5][static_cast<size_t>(c)] = acc;
                if (s16 == 7 || s16 == 9 || s16 == 15)
                    config_.grid[5][static_cast<size_t>(c)] = isPartC ? acc : ghost;
                if (s16 % 2 == 0) config_.grid[2][static_cast<size_t>(c)] = norm;
                if (s16 == 14) config_.grid[3][static_cast<size_t>(c)] = norm;
                if (s16 == 3 || s16 == 11) config_.grid[7][static_cast<size_t>(c)] = norm;
            } else if (style == "trap_hat") {
                if (s16 == 0 || s16 == 7 || s16 == 10)
                    config_.grid[0][static_cast<size_t>(c)] = acc;
                if (s16 == 14) config_.grid[4][static_cast<size_t>(c)] = norm;
                if (!isPartB && (s16 == 4 || s16 == 12)) {
                    config_.grid[1][static_cast<size_t>(c)] = acc;
                    config_.grid[5][static_cast<size_t>(c)] = norm;
                }
                config_.grid[2][static_cast<size_t>(c)] =
                    isPartC ? acc : ((s16 % 2 == 0) ? norm : ghost);
                if (s16 == 3 || s16 == 11) config_.grid[6][static_cast<size_t>(c)] = acc;
                if (s16 == 6) config_.grid[3][static_cast<size_t>(c)] = norm;
                if (s16 == 9 || s16 == 15) config_.grid[7][static_cast<size_t>(c)] = norm;
            } else if (style == "gamelan_ketawang") {
                if (s16 == 0 || s16 == 8) config_.grid[0][static_cast<size_t>(c)] = acc;
                if (s16 == 4 || s16 == 12) config_.grid[4][static_cast<size_t>(c)] = norm;
                if (s16 % 2 == 1) config_.grid[7][static_cast<size_t>(c)] = norm;
                if (!isPartB && (s16 == 2 || s16 == 6 || s16 == 10 || s16 == 14))
                    config_.grid[5][static_cast<size_t>(c)] = norm;
                if (s16 % 2 == 0) config_.grid[2][static_cast<size_t>(c)] = ghost;
                if (s16 == 15 || (isPartC && s16 >= 13))
                    config_.grid[3][static_cast<size_t>(c)] = acc;
            } else {
                // Default: "syntetika_808"
                if (s16 == 0 || s16 == 8 || s16 == 11)
                    config_.grid[0][static_cast<size_t>(c)] = acc;
                if (s16 == 6) config_.grid[4][static_cast<size_t>(c)] = norm;
                if (!isPartB && (s16 == 4 || s16 == 12)) {
                    config_.grid[1][static_cast<size_t>(c)] = acc;
                    config_.grid[5][static_cast<size_t>(c)] = norm;
                }
                if (s16 == 14) config_.grid[5][static_cast<size_t>(c)] = ghost;
                if (s16 % 2 == 0) config_.grid[2][static_cast<size_t>(c)] = norm;
                if (s16 == 2 || s16 == 10) config_.grid[3][static_cast<size_t>(c)] = norm;
                if (s16 == 3 || s16 == 7 || s16 == 15)
                    config_.grid[7][static_cast<size_t>(c)] = (s16 == 15 || isPartC) ? norm : ghost;
                if (s16 == 13 || s16 == 15) {
                    config_.grid[1][static_cast<size_t>(c)] = isPartC ? acc : norm;
                    config_.meta_step_masks[1][static_cast<size_t>(c)] = isPartC ? 0xFFu : 0x88u;
                }
            }
        }
    }

    // Apply subtle deterministic seed variation based on randomization_density when seed > 1
    if (seed > 1u && config_.randomization_density > 0.05f) {
        for (int c = 0; c < cols; ++c) {
            for (int r = 0; r < std::min(8, config_.num_rows); ++r) {
                const float h = hash01(seed * 131u + static_cast<uint32_t>(r * 19),
                                       static_cast<uint32_t>(c + 1));
                if (h < config_.randomization_density * 0.28f &&
                    config_.grid[static_cast<size_t>(r)][static_cast<size_t>(c)] == 0.0f) {
                    config_.grid[static_cast<size_t>(r)][static_cast<size_t>(c)] = ghost;
                }
            }
        }
    }

    if (config_.shift != 0) {
        const int savedShift = config_.shift;
        shiftSteps(savedShift);
        config_.has_custom_grid = false;
    }
}

void DrumSequencerEngine::configure(const DrumSequencerConfig& cfg) {
    const bool rebuildPreset = !cfg.has_custom_grid &&
                               (cfg.pattern_style != config_.pattern_style ||
                                cfg.groove_part != config_.groove_part ||
                                cfg.seed != config_.seed ||
                                cfg.step_interval != config_.step_interval ||
                                cfg.num_measures != config_.num_measures ||
                                cfg.shift != config_.shift ||
                                std::fabs(cfg.randomization_density - config_.randomization_density) > 1e-3f);
    config_ = cfg;
    if (rebuildPreset && config_.pattern_style != "custom_grid") {
        applyPresetPattern(config_.pattern_style, config_.seed);
    }
}

void DrumSequencerEngine::savePattern(int slotIdx) {
    if (slotIdx < 0 || slotIdx >= kNumStepSeqPatternSlots) return;
    PatternSlot& slot = pattern_slots_[static_cast<size_t>(slotIdx)];
    slot.has_data = true;
    slot.grid = config_.grid;
    slot.meta_masks = config_.meta_step_masks;
    slot.num_rows = config_.num_rows;
    slot.num_measures = config_.num_measures;
    slot.step_interval = config_.step_interval;
    slot.strength = config_.strength;
    slot.velocity_type = config_.velocity_type;
}

bool DrumSequencerEngine::loadPattern(int slotIdx) {
    if (slotIdx < 0 || slotIdx >= kNumStepSeqPatternSlots) return false;
    const PatternSlot& slot = pattern_slots_[static_cast<size_t>(slotIdx)];
    if (!slot.has_data) return false;
    config_.grid = slot.grid;
    config_.meta_step_masks = slot.meta_masks;
    config_.num_rows = slot.num_rows;
    config_.num_measures = slot.num_measures;
    config_.step_interval = slot.step_interval;
    config_.strength = slot.strength;
    config_.velocity_type = slot.velocity_type;
    config_.has_custom_grid = true;
    return true;
}

bool DrumSequencerEngine::hasPattern(int slotIdx) const {
    if (slotIdx < 0 || slotIdx >= kNumStepSeqPatternSlots) return false;
    return pattern_slots_[static_cast<size_t>(slotIdx)].has_data;
}

void DrumSequencerEngine::resetTransport() {
    last_evaluated_tick_ = 0;
    has_last_tick_ = false;
    current_column_ = 0;
    last_mod_output_ = 0.0f;
}

void DrumSequencerEngine::evaluateTickRange(uint64_t startTick, uint64_t endTick, uint32_t ppq,
                                            std::vector<ScheduledMidiEvent>& outMidi,
                                            int& outCurrentStep, float& outModLevel) {
    outMidi.clear();
    const uint32_t safePpq = std::max<uint32_t>(24u, ppq);
    if (endTick <= startTick) {
        outCurrentStep = current_column_;
        outModLevel = last_mod_output_;
        return;
    }

    // Handle audio-block boundary float rounding contiguously (same as MidiSequencerEngine)
    if (has_last_tick_ && startTick < last_evaluated_tick_) {
        if (last_evaluated_tick_ - startTick <= 32u) {
            startTick = last_evaluated_tick_;
        }
    }
    has_last_tick_ = true;
    if (endTick > last_evaluated_tick_) {
        last_evaluated_tick_ = endTick;
    }
    if (endTick <= startTick) {
        outCurrentStep = current_column_;
        outModLevel = last_mod_output_;
        return;
    }

    const int stepsPerBar = stepsPerStandardMeasure(config_.step_interval);
    const int totalSteps = numSteps();
    const uint32_t barTicks = safePpq * 4u;
    const uint32_t stepTicks = std::max<uint32_t>(1u, barTicks / static_cast<uint32_t>(stepsPerBar));
    const int activeRows = numRows();

    // Update current playhead column
    current_column_ = static_cast<int>((startTick / stepTicks) % static_cast<uint64_t>(totalSteps));
    outCurrentStep = current_column_;

    const uint64_t firstStepIdx = (startTick > stepTicks) ? ((startTick - stepTicks) / stepTicks) : 0u;
    const uint64_t lastStepIdx = (endTick / stepTicks) + 1u;

    for (uint64_t sIdx = firstStepIdx; sIdx <= lastStepIdx; ++sIdx) {
        const uint64_t baseStepTick = sIdx * stepTicks;
        const int col = static_cast<int>(sIdx % static_cast<uint64_t>(totalSteps));
        const int measureIndex = static_cast<int>(baseStepTick / barTicks);

        // Optional swing on odd steps
        const int64_t swingTicks =
            (col & 1)
                ? static_cast<int64_t>(std::llround(config_.swing * static_cast<float>(stepTicks) * 0.5f))
                : 0;

        float stepPeakVel = 0.0f;

        for (int row = 0; row < activeRows; ++row) {
            const float cellVal = getCell(col, row);
            if (cellVal <= 0.001f) continue;
            if (!isMetaStepActive(measureIndex, col, row)) continue;

            // Per-row micro-timing offset: in Syntetika-Studio StepSequencer.cpp line 834,
            // float offset = -mOffsets[i] / 32 (up to 1/32nd of a bar late or early).
            const float rowOff = rowOffset(row);
            const int64_t rowOffsetTicks = static_cast<int64_t>(
                std::llround((-rowOff / 32.0f) * static_cast<float>(barTicks)));
            const int64_t totalOffset = swingTicks + rowOffsetTicks;

            const uint64_t triggerTick =
                (totalOffset < 0 && static_cast<uint64_t>(-totalOffset) > baseStepTick)
                    ? 0u
                    : static_cast<uint64_t>(static_cast<int64_t>(baseStepTick) + totalOffset);

            if (triggerTick >= startTick && triggerTick < endTick) {
                // Matches Syntetika-Studio StepSequencerRow::PlayStep (line 1231):
                // mSeq->PlayStepNote(time, mRowPitch, val * val);
                const float scaledVal = std::clamp(cellVal * config_.strength, 0.0f, 1.0f);
                const float quadVel = scaledVal * scaledVal;
                const uint8_t midiVel = static_cast<uint8_t>(
                    std::clamp<int>(static_cast<int>(std::lround(quadVel * 127.0f)), 1, 127));
                const uint8_t pitch =
                    static_cast<uint8_t>(std::clamp(rowPitch(row), 0, 127));

                ScheduledMidiEvent onEv;
                onEv.execute_tick = triggerTick;
                onEv.type = ScheduledMidiEvent::Type::NoteOn;
                onEv.channel = 9; // Drum channel
                onEv.data1 = pitch;
                onEv.data2 = midiVel;
                onEv.voice_id = static_cast<uint16_t>(col);
                outMidi.push_back(onEv);

                stepPeakVel = std::max(stepPeakVel, scaledVal);
            }
        }

        if (stepPeakVel > 0.0f) {
            last_mod_output_ = stepPeakVel;
        }
    }

    std::sort(outMidi.begin(), outMidi.end(),
              [](const ScheduledMidiEvent& a, const ScheduledMidiEvent& b) {
                  return a.execute_tick < b.execute_tick;
              });

    outModLevel = last_mod_output_;
}

DrumSequencerConfig drumSequencerConfigFromJson(const json& params, const json& nodeData) {
    DrumSequencerConfig cfg;
    cfg.step_interval = drumStepIntervalFromString(paramStr(params, "step_interval", "16n"));
    cfg.num_measures =
        std::clamp(static_cast<int>(std::lround(paramNum(params, "measures", 1.0f))), 1, 4);
    cfg.num_rows =
        std::clamp(static_cast<int>(std::lround(paramNum(params, "rows", 8.0f))), 1, kNumStepSeqRows);

    const std::string velTypeStr = paramStr(params, "velocity_type", "normal");
    if (velTypeStr == "ghost") {
        cfg.velocity_type = StepVelocityType::Ghost;
    } else if (velTypeStr == "accent") {
        cfg.velocity_type = StepVelocityType::Accent;
    } else {
        cfg.velocity_type = StepVelocityType::Normal;
    }

    cfg.strength = std::clamp(paramNum(params, "vel", 0.8f), 0.05f, 1.0f);
    cfg.randomization_density = std::clamp(paramNum(params, "r_den", 0.25f), 0.0f, 1.0f);
    cfg.randomization_amount = std::clamp(paramNum(params, "r_amt", 1.0f), 0.0f, 1.0f);
    cfg.swing = std::clamp(paramNum(params, "swing", 0.0f), 0.0f, 0.65f);
    cfg.shift = std::clamp(static_cast<int>(std::lround(paramNum(params, "shift", 0.0f))), -16, 16);
    cfg.seed = static_cast<uint32_t>(
        std::clamp(static_cast<int>(std::lround(paramNum(params, "seed", 1.0f))), 1, 9999));
    cfg.pattern_style = paramStr(params, "pattern_style", "syntetika_808");
    cfg.groove_part = paramStr(params, "groove_part", "part_a");

    if (nodeData.is_object()) {
        if (nodeData.contains("row_pitches") && nodeData["row_pitches"].is_array()) {
            const auto& arr = nodeData["row_pitches"];
            for (size_t r = 0; r < arr.size() && r < static_cast<size_t>(kNumStepSeqRows); ++r) {
                if (arr[r].is_number()) {
                    cfg.row_pitches[r] = std::clamp(arr[r].get<int>(), 0, 127);
                }
            }
        }
        if (nodeData.contains("row_offsets") && nodeData["row_offsets"].is_array()) {
            const auto& arr = nodeData["row_offsets"];
            for (size_t r = 0; r < arr.size() && r < static_cast<size_t>(kNumStepSeqRows); ++r) {
                if (arr[r].is_number()) {
                    cfg.row_offsets[r] = std::clamp(arr[r].get<float>(), -1.0f, 1.0f);
                }
            }
        }
        if (nodeData.contains("grid") && nodeData["grid"].is_array() &&
            cfg.pattern_style == "custom_grid") {
            cfg.has_custom_grid = true;
            const auto& rowsArr = nodeData["grid"];
            for (size_t r = 0; r < rowsArr.size() && r < static_cast<size_t>(kNumStepSeqRows); ++r) {
                if (!rowsArr[r].is_array()) continue;
                const auto& colsArr = rowsArr[r];
                for (size_t c = 0; c < colsArr.size() && c < static_cast<size_t>(kMetaStepMax); ++c) {
                    if (colsArr[c].is_number()) {
                        cfg.grid[r][c] = std::clamp(colsArr[c].get<float>(), 0.0f, 1.0f);
                    }
                }
            }
        }
        if (nodeData.contains("meta_masks") && nodeData["meta_masks"].is_array() &&
            cfg.pattern_style == "custom_grid") {
            const auto& rowsArr = nodeData["meta_masks"];
            for (size_t r = 0; r < rowsArr.size() && r < static_cast<size_t>(kNumStepSeqRows); ++r) {
                if (!rowsArr[r].is_array()) continue;
                const auto& colsArr = rowsArr[r];
                for (size_t c = 0; c < colsArr.size() && c < static_cast<size_t>(kMetaStepMax); ++c) {
                    if (colsArr[c].is_number_integer()) {
                        cfg.meta_step_masks[r][c] =
                            static_cast<uint8_t>(std::clamp(colsArr[c].get<int>(), 0, 255));
                    }
                }
            }
        }
    }

    return cfg;
}

void drumSequencerGridToJson(const DrumSequencerConfig& cfg, json& nodeData) {
    if (!nodeData.is_object()) nodeData = json::object();
    const int cols = std::clamp(
        stepsPerStandardMeasure(cfg.step_interval) * std::clamp(cfg.num_measures, 1, 4), 1,
        kMetaStepMax);
    const int rows = std::clamp(cfg.num_rows, 1, kNumStepSeqRows);

    json gridArr = json::array();
    json maskArr = json::array();
    json pitchArr = json::array();
    json offsetArr = json::array();

    for (int r = 0; r < rows; ++r) {
        json rowCells = json::array();
        json rowMasks = json::array();
        for (int c = 0; c < cols; ++c) {
            rowCells.push_back(cfg.grid[static_cast<size_t>(r)][static_cast<size_t>(c)]);
            rowMasks.push_back(static_cast<int>(
                cfg.meta_step_masks[static_cast<size_t>(r)][static_cast<size_t>(c)]));
        }
        gridArr.push_back(std::move(rowCells));
        maskArr.push_back(std::move(rowMasks));
        pitchArr.push_back(cfg.row_pitches[static_cast<size_t>(r)]);
        offsetArr.push_back(cfg.row_offsets[static_cast<size_t>(r)]);
    }

    nodeData["grid"] = std::move(gridArr);
    nodeData["meta_masks"] = std::move(maskArr);
    nodeData["row_pitches"] = std::move(pitchArr);
    nodeData["row_offsets"] = std::move(offsetArr);
}

} // namespace rona::core
