#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>
#include "nodes/modules/midi/midi_sequencer.h"
#include "rona/domain/types.h"

namespace rona::core {

using json = nlohmann::json;

/// Number of drum pads in DrumPlayer (matches NUM_DRUM_HITS = 16 in Syntetika-Studio).
inline constexpr size_t kNumDrumPlayerHits = 16;

/// Decoded stereo/mono WAV sample in memory (ported from Syntetika-Studio Sample.{h,cpp}).
struct DrumSampleData {
    std::string name;
    std::string path;
    std::string category;
    int sample_rate = 44100;
    int num_channels = 2;
    std::vector<float> left;
    std::vector<float> right;

    int lengthInSamples() const { return static_cast<int>(left.size()); }
    bool empty() const { return left.empty(); }
};

/// Global thread-safe sample bank for Syntetika-Studio's `assets/drums` library (808kit + custom WAVs).
class DrumSampleBank {
public:
    static DrumSampleBank& instance();

    /// Returns the list of available hit category directories (e.g., "808kit/Kick", "808kit/Snare", ...).
    std::vector<std::string> categories() const;

    /// Returns the default 16 pad categories defined by `assets/drums/drums.json`.
    std::array<std::string, kNumDrumPlayerHits> defaultPadCategories() const;

    /// Number of samples available in `category`.
    int sampleCountInCategory(const std::string& category) const;

    /// Returns a sample from `category` by wrapped index.
    std::shared_ptr<const DrumSampleData> sampleInCategory(const std::string& category,
                                                           int index) const;

    /// Loads an arbitrary WAV file from disk (cached by path).
    std::shared_ptr<const DrumSampleData> loadCustomSample(const std::string& filePath);

    /// Decodes a RIFF WAVE byte buffer into a DrumSampleData struct.
    static bool decodeWavBytes(const uint8_t* data, size_t size, DrumSampleData& outSample);

private:
    DrumSampleBank();
    void initialize();

    std::string drumsRootDir_;
    std::vector<std::string> categories_;
    std::array<std::string, kNumDrumPlayerHits> defaultPadCategories_;
    struct CategoryBank {
        std::string name;
        std::vector<std::shared_ptr<const DrumSampleData>> samples;
    };
    std::vector<CategoryBank> banks_;
    std::array<std::shared_ptr<const DrumSampleData>, kNumDrumPlayerHits> fallbackSamples_{};
};

/// Per-pad configuration for DrumPlayer (matches DrumPlayer::DrumHit in Syntetika-Studio).
struct DrumHitConfig {
    std::string category;
    int sample_index = 0;
    std::string custom_path;
    int link_id = -1;
    float vol = 1.0f;                 // 0.0 .. 2.0
    float speed = 1.0f;               // 0.2 .. 3.0
    float pan = 0.0f;                 // -1.0 .. 1.0
    int widen = 0;                    // -150 .. 150 samples (Haas stereo widener)
    float start_offset = 0.0f;        // 0.0 .. 1.0
    bool use_envelope = false;
    float envelope_length_ms = 200.0f; // 10.0 .. 2000.0 ms
    float attack_ms = 1.0f;
    float decay_ms = 100.0f;
    bool has_individual_output = false;
};

/// Global configuration for DrumPlayer (matches DrumPlayer in Syntetika-Studio).
struct DrumPlayerConfig {
    float volume = 1.0f;              // 0.0 .. 2.0
    float speed = 1.0f;               // 0.2 .. 3.0
    float speed_randomization = 0.0f; // 0.0 .. 0.2
    float pan = 0.0f;                 // -1.0 .. 1.0 global pan offset
    int widen = 0;                    // -150 .. 150 global stereo widen
    float start_offset = 0.0f;        // 0.0 .. 0.9 global start offset
    bool use_envelope = false;
    float envelope_length_ms = 200.0f;
    bool mono_output = false;
    bool single_voice = false;
    bool full_velocity = false;
    int kit_seed = 0;                 // deterministic kit shuffle seed (0 = default kit)
    bool has_custom_pads = false;
    std::array<DrumHitConfig, kNumDrumPlayerHits> pads{};

    DrumPlayerConfig();
};

/// 16-Pad Sample Drum Player engine ported from Syntetika-Studio's `DrumPlayer`.
class DrumPlayerEngine {
public:
    DrumPlayerEngine();

    void configure(const DrumPlayerConfig& cfg);
    const DrumPlayerConfig& config() const { return config_; }

    /// Lightweight clip-automation update for the 5 Synth Macro scalars. Keeps the loaded
    /// pad bank intact and avoids copying pad strings every audio sub-block.
    void setMacroValues(float speed, int widen, float startOffset, int kitSeed, float volume);

    /// Shuffles all 16 pads across their 808kit categories with subtle volume/speed/pan variation
    /// (matches `DrumPlayer::ShuffleKit()` in Syntetika-Studio).
    void shuffleKit(uint32_t seed);

    /// Triggers a pad via MIDI event (pitch 0..15 or GM drum notes 36..51).
    void triggerEvent(const ScheduledMidiEvent& ev);

    /// Direct pad trigger (padIdx in 0..15, velocity in 0..127).
    void playPad(int padIdx, int velocity, float panMod = 0.0f);

    /// Stops all playing pads immediately.
    void allNotesOff();

    /// Renders one stereo frame `[outLeft, outRight]` and returns mono sum.
    float renderStereoSample(float sampleRate, float& outLeft, float& outRight,
                             float speedMod = 0.0f, float panMod = 0.0f, float startMod = 0.0f);

    /// Renders one mono sample.
    float renderSample(float sampleRate, float speedMod = 0.0f, float panMod = 0.0f,
                       float startMod = 0.0f);

    /// Normalized playback progress [0..1] for pad `padIdx` (< 1.0 while playing, 1.0 when idle).
    float padPlayProgress(size_t padIdx) const;

    /// Peak envelope follower across all 16 pads (for beat-reactive visual modulation).
    float lastEnvelope() const { return last_env_; }

    /// Returns the currently loaded sample name for pad `padIdx` (0..15).
    std::string padSampleName(size_t padIdx) const;

    /// Returns the category for pad `padIdx` (0..15).
    std::string padCategory(size_t padIdx) const;

    /// Maps a MIDI note (0..127) to a DrumPlayer pad index (0..15).
    static int padForMidiNote(uint8_t note);

    /// Linear sample interpolation (matches `GetInterpolatedSample` in Syntetika-Studio).
    static float getInterpolatedSample(double offset, const std::vector<float>& buffer);

private:
    struct Playhead {
        double start_time_ms = -1.0;
        double cutoff_time_ms = -1.0;
        double offset = 0.0;
        double envelope_time_ms = 0.0;
        double envelope_scale = 1.0;
        float speed_tweak = 1.0f;
    };

    struct DrumHitRuntime {
        DrumHitConfig cfg;
        std::shared_ptr<const DrumSampleData> sample;
        std::array<Playhead, 2> playheads{};
        int current_playhead_index = 0;
        float velocity = 1.0f;
        float pan_input = 0.0f;
        std::array<float, 512> widener_left{};
        std::array<float, 512> widener_right{};
        int widener_write_pos = 0;

        void startPlayhead(double timeMs, float startOffsetPercent, float vel,
                           float speedRandomization, uint32_t& rng);
        void stopLinked(double timeMs);
        float playProgress(double timeMs) const;
        float evaluateEnvelope(double envTimeMs, float envLengthMs) const;
    };

    void syncPadSamples();
    float nextRandom01();

    DrumPlayerConfig config_{};
    std::array<DrumHitRuntime, kNumDrumPlayerHits> hits_{};
    double elapsed_time_ms_ = 0.0;
    uint32_t rng_ = 0xA341316Cu;
    float last_env_ = 0.0f;
    int applied_kit_seed_ = -999999;
};

/// Parses a `DrumPlayerConfig` from a node's `params` and optional `nodeData` JSON.
DrumPlayerConfig drumPlayerConfigFromJson(const json& params, const json& nodeData = json::object());

/// Serializes per-pad `DrumHitConfig` array into `nodeData["pads"]`.
json drumPlayerPadsToJson(const std::array<DrumHitConfig, kNumDrumPlayerHits>& pads);

} // namespace rona::core
