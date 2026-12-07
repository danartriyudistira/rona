#pragma once

#include <atomic>
#include <cstdint>
#include <list>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "media/audio_stretch.h"

namespace rona::media {

/// Sparse, thread-safe cache of decoded PCM at 48 kHz stereo float, filled by a decoder
/// thread and read by the audio mixer. Reading a range that is not decoded yet yields
/// silence and records which chunk the reader is waiting for, so the decoder can jump
/// there instead of decoding the whole file up front.
class AudioCache {
public:
    static constexpr int kSampleRate = 48000;
    static constexpr int kChannels = 2;
    static constexpr int kChunkFrames = 24000; ///< 0.5 s per chunk

    explicit AudioCache(size_t maxChunks = 160); ///< 160 * 0.5 s = 80 s of audio

    void setDurationSeconds(double seconds);
    double durationSeconds() const;

    /// Decoder side: stores planar stereo frames starting at `startFrame`.
    void write(int64_t startFrame, const float* left, const float* right, int frames);

    /// Reader side: copies `count` samples of one channel. Missing ranges stay silent.
    void read(int channel, int64_t startFrame, int count, float* out) const;

    /// Absolute frame the reader is waiting for, or -1 when everything it needs is here.
    int64_t wantedFrame() const { return wanted_.load(); }

    void clear();

private:
    static int64_t chunkIndex(int64_t frame) { return frame / kChunkFrames; }

    mutable std::mutex mutex_;
    std::unordered_map<int64_t, std::vector<float>> chunks_; ///< 2 planes per chunk
    std::list<int64_t> lru_;
    size_t maxChunks_ = 160;
    mutable std::atomic<int64_t> durationFrames_{0};
    mutable std::atomic<int64_t> wanted_{-1};
};

/// PcmReader over an AudioCache, so the existing stretcher can play decoder audio with
/// pitch preservation and no file cache at all.
class NativePcmReader : public PcmReader {
public:
    explicit NativePcmReader(std::shared_ptr<AudioCache> cache) : cache_(std::move(cache)) {}

    int sampleRate() const override { return AudioCache::kSampleRate; }
    int channels() const override { return AudioCache::kChannels; }
    int64_t frames() const override;

    void read(int channel, int64_t startFrame, int count, float* out) const override;

private:
    std::shared_ptr<AudioCache> cache_;
};

} // namespace rona::media
