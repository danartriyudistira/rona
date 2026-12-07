#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "media/audio_stretch.h"

namespace rona::media {

/// Decoded audio for one clip: 48 kHz stereo float, memory-mapped so the stretcher can
/// jump anywhere without loading the whole track.
///
/// The decoder always normalises to this format, so the DSP never deals with container
/// or codec differences and clip sample rates cannot change mid-performance.
class PcmClip : public PcmReader {
public:
    static constexpr int kSampleRate = 48000;
    static constexpr int kChannels = 2;

    ~PcmClip() override;
    PcmClip(const PcmClip&) = delete;
    PcmClip& operator=(const PcmClip&) = delete;

    /// Maps an existing cache file. Returns null when the file is missing or empty.
    static std::shared_ptr<const PcmClip> open(const std::string& path);

    int sampleRate() const override { return kSampleRate; }
    int channels() const override { return kChannels; }
    int64_t frames() const override { return frames_; }
    double seconds() const {
        return static_cast<double>(frames_) / static_cast<double>(kSampleRate);
    }

    /// Copies `count` samples of `channel` starting at `startFrame` into `out`.
    /// Frames outside the track read as silence, so callers never overrun a trim point.
    void read(int channel, int64_t startFrame, int count, float* out) const override;

private:
    PcmClip() = default;

    void* mapping_ = nullptr;
    const float* data_ = nullptr;
    int64_t frames_ = 0;
    int64_t mappedBytes_ = 0;
#if !defined(_WIN32)
    int fd_ = -1;
#endif
};

/// Decodes the first audio stream of `mediaPath` to a 48 kHz stereo float cache inside
/// `cacheDir`. Blocking; call from a worker thread. Returns the cache path, or empty when
/// the file has no audio or decoding failed. `reason`, when given, explains a failure.
std::string decodeAudioCache(const std::string& mediaPath, const std::string& cacheDir,
                             std::string* reason = nullptr);

/// Cache file a decode would produce for this media file (keyed by path, size and mtime).
std::string audioCachePathFor(const std::string& mediaPath, const std::string& cacheDir);

} // namespace rona::media
