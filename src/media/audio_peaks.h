#pragma once

#include <cstdint>
#include <vector>

namespace rona::media {

class PcmReader;

/// One waveform bucket produced by the peak/RMS cache. Values are of the stereo
/// mid signal (mono/dual-mono average), matching the waveform display.
struct AudioPeakBucket {
    float min_value = 0.0f;
    float max_value = 0.0f;
    float rms = 0.0f; ///< linear RMS, same scale as the samples
};

/// Non-realtime waveform overview for a decoded clip.
///
/// Built on a worker thread from the same PCM reader the engine plays (48 kHz stereo
/// float). The table stores min/max and linear RMS per 512-frame block; zoomed views
/// answer range queries from the table plus exact edge scans instead of touching every
/// frame of a long file. Derived data only: never persisted in a project.
struct AudioPeaks {
    static constexpr int64_t kBlockFrames = 512;

    int64_t frames = 0;
    int sampleRate = 0;
    std::vector<float> min_values; ///< one entry per block
    std::vector<float> max_values;
    std::vector<float> rms_values;

    int64_t blockCount() const {
        return frames > 0 ? (frames + kBlockFrames - 1) / kBlockFrames : 0;
    }
    bool valid() const {
        const int64_t blocks = blockCount();
        return frames > 0 && sampleRate > 0 && blocks > 0 &&
               static_cast<int64_t>(min_values.size()) == blocks &&
               static_cast<int64_t>(max_values.size()) == blocks &&
               static_cast<int64_t>(rms_values.size()) == blocks;
    }
};

/// Builds the block overview for the whole reader (stereo mid). Returns an empty table
/// when the reader has no frames or no channels.
AudioPeaks buildAudioPeaks(const PcmReader& reader);

/// Exact min/max/RMS over [startFrame, endFrame), using `peaks` for the whole interior
/// blocks when available. Clamps the range to the reader; an empty range yields zeros.
AudioPeakBucket audioPeakRange(const PcmReader& reader, const AudioPeaks& peaks,
                               int64_t startFrame, int64_t endFrame);

/// Splits [startFrame, endFrame) into `buckets` waveform columns. Edge buckets may be
/// empty when fewer frames than buckets are requested; empty ranges return an empty
/// vector. Prefer splitting the visible range so zoomed views request detailed columns.
std::vector<AudioPeakBucket> queryAudioPeaks(const PcmReader& reader, const AudioPeaks& peaks,
                                             int64_t startFrame, int64_t endFrame, int buckets);

} // namespace rona::media
