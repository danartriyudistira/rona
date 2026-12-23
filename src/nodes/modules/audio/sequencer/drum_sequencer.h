#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>
#include "nodes/modules/midi/midi_sequencer.h"
#include "rona/domain/types.h"

namespace rona::core {

using json = nlohmann::json;

/// Constants matching `Syntetika-Studio/Source/StepSequencer.h`.
inline constexpr int kNumStepSeqRows = 16;
inline constexpr int kMetaStepMax = 64;
inline constexpr int kMetaStepLoop = 8;
inline constexpr int kNumStepSeqPatternSlots = 32;

/// Velocity levels matching `StepVelocityType` & `gStepVelocityLevels` in Syntetika-Studio.
enum class StepVelocityType : uint8_t {
    Ghost = 0,  // 0.4f
    Normal = 1, // 0.8f
    Accent = 2, // 1.0f
};

float stepVelocityLevel(StepVelocityType type);

/// Step interval matching `NoteInterval` in Syntetika-Studio's `StepSequencer`.
enum class DrumStepInterval : uint8_t {
    Interval_4n = 0,
    Interval_4nt,
    Interval_8n,
    Interval_8nt,
    Interval_16n,
    Interval_16nt,
    Interval_32n,
    Interval_32nt,
    Interval_64n,
};

DrumStepInterval drumStepIntervalFromString(const std::string& s);
const char* drumStepIntervalToString(DrumStepInterval interval);

/// Number of steps per 4/4 measure for a given `DrumStepInterval`.
int stepsPerStandardMeasure(DrumStepInterval interval);

/// Configuration and grid state for `DrumSequencerEngine` (ported from `StepSequencer`).
struct DrumSequencerConfig {
    DrumStepInterval step_interval = DrumStepInterval::Interval_16n;
    int num_measures = 1;                  // 1..4
    int num_rows = 8;                      // 1..16 (default 8)
    StepVelocityType velocity_type = StepVelocityType::Normal;
    float strength = 0.8f;                 // 0.0 .. 1.0
    float randomization_density = 0.25f;   // r_den (0.0 .. 1.0)
    float randomization_amount = 1.0f;     // r_amt (0.0 .. 1.0)
    float swing = 0.0f;                    // 0.0 .. 0.65
    int shift = 0;                         // -16 .. +16 circular column shift
    uint32_t seed = 1;                     // deterministic randomization seed
    std::string pattern_style = "syntetika_808";
    std::string groove_part = "part_a";    // "part_a" (Verse), "part_b" (Bridge), "part_c" (Chorus+Fill)
    bool has_custom_grid = false;

    std::array<int, kNumStepSeqRows> row_pitches{};
    std::array<float, kNumStepSeqRows> row_offsets{}; // -1.0 .. 1.0 (each unit = -1/32nd bar)
    std::array<std::array<float, kMetaStepMax>, kNumStepSeqRows> grid{};
    std::array<std::array<uint8_t, kMetaStepMax>, kNumStepSeqRows> meta_step_masks{};

    DrumSequencerConfig();
};

/// 16-Row × 64-Step Drum Sequencer ported from Syntetika-Studio's `StepSequencer` (`drumsequencer`).
class DrumSequencerEngine {
public:
    DrumSequencerEngine();

    void configure(const DrumSequencerConfig& cfg);
    const DrumSequencerConfig& config() const { return config_; }

    /// Total number of active columns (`stepsPerStandardMeasure(interval) * num_measures`, clamped to 64).
    int numSteps() const;
    int numRows() const { return std::clamp(config_.num_rows, 1, kNumStepSeqRows); }

    /// Accessors matching `StepSequencer::GetStep` / `SetStep` (velocity in 0..127 or float 0..1).
    int getStepVelocity127(int step, int row) const;
    void setStepVelocity127(int step, int row, int velocity127);
    float getCell(int col, int row) const;
    void setCell(int col, int row, float val01);

    /// 8-loop meta-step mask (0x01..0xFF) per cell `(col, row)`.
    uint8_t getMetaStepMask(int col, int row) const;
    void setMetaStepMask(int col, int row, uint8_t mask);
    void toggleMetaStepBit(int col, int row, int metaStepBit);
    bool isMetaStepActive(int measureIndex, int col, int row) const;

    /// Row pitch & micro-timing offset (`-1.0 .. 1.0` -> up to ±1/32nd of a bar).
    int rowPitch(int row) const;
    void setRowPitch(int row, int pitch);
    float rowOffset(int row) const;
    void setRowOffset(int row, float offset);

    /// Randomize one row or all rows (matches `StepSequencer::RandomizeRow` in Syntetika-Studio).
    void randomizeRow(int row, uint32_t seedSalt = 0);
    void randomizeAll(uint32_t seedSalt = 0);

    /// Shift all rows left (`shift = -1`) or right (`shift = +1`).
    void shiftSteps(int shiftDelta);

    /// Clears all grid cells to 0 and resets meta-step masks to 0xFF.
    void clear();

    /// Populates the grid from one of the built-in musical pattern styles + seed.
    void applyPresetPattern(const std::string& style, uint32_t seed);

    /// Pattern slots (`0..31`) matching `StepSequencer::SavePattern` / `LoadPattern`.
    void savePattern(int slotIdx);
    bool loadPattern(int slotIdx);
    bool hasPattern(int slotIdx) const;

    /// Resets playback tick cursor.
    void resetTransport();

    /// Evaluates `[startTick, endTick)` at 960 PPQ and emits sample-accurate MIDI NoteOn/NoteOff events.
    void evaluateTickRange(uint64_t startTick, uint64_t endTick, uint32_t ppq,
                           std::vector<ScheduledMidiEvent>& outMidi, int& outCurrentStep,
                           float& outModLevel);

    int currentColumn() const { return current_column_; }
    float lastModOutput() const { return last_mod_output_; }

    /// Standard row labels for the 16 DrumPlayer pads.
    static const char* rowName(int row);

private:
    struct PatternSlot {
        bool has_data = false;
        std::array<std::array<float, kMetaStepMax>, kNumStepSeqRows> grid{};
        std::array<std::array<uint8_t, kMetaStepMax>, kNumStepSeqRows> meta_masks{};
        int num_rows = 8;
        int num_measures = 1;
        DrumStepInterval step_interval = DrumStepInterval::Interval_16n;
        float strength = 0.8f;
        StepVelocityType velocity_type = StepVelocityType::Normal;
    };

    DrumSequencerConfig config_{};
    std::array<PatternSlot, kNumStepSeqPatternSlots> pattern_slots_{};
    uint64_t last_evaluated_tick_ = 0;
    bool has_last_tick_ = false;
    int current_column_ = 0;
    float last_mod_output_ = 0.0f;
};

/// Parses `DrumSequencerConfig` from node `params` and optional `nodeData` JSON.
DrumSequencerConfig drumSequencerConfigFromJson(const json& params,
                                                const json& nodeData = json::object());

/// Serializes the interactive grid, meta-step masks, row offsets, and row pitches into `nodeData`.
void drumSequencerGridToJson(const DrumSequencerConfig& cfg, json& nodeData);

} // namespace rona::core
