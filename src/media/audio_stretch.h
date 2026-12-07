#pragma once

#include <cstdint>
#include <memory>
#include <vector>

namespace rona::media {

/// Random-access PCM the stretcher reads from. Implemented by the decoded clip cache
/// (memory-mapped) and by in-memory buffers in tests.
class PcmReader {
public:
    virtual ~PcmReader() = default;
    virtual int sampleRate() const = 0;
    virtual int channels() const = 0;
    virtual int64_t frames() const = 0;
    /// Copies `count` samples of `channel` from `startFrame`; outside the track reads as
    /// silence so trims can never overrun the buffer.
    virtual void read(int channel, int64_t startFrame, int count, float* out) const = 0;

    double seconds() const {
        const int rate = sampleRate();
        return rate > 0 ? static_cast<double>(frames()) / rate : 0.0;
    }
};

/// Bungee granular time-stretcher for one clip.
///
/// Rate and pitch are independent: rate changes how fast the source is consumed, pitch
/// stays where it is unless asked. Negative rates scrub backwards, which is what loop,
/// ping-pong and reverse transport need.
///
/// The implementation is hidden so Bungee, Eigen and PFFFT never leak into other
/// translation units.
class StretchVoice {
public:
    explicit StretchVoice(std::shared_ptr<const PcmReader> pcm);
    ~StretchVoice();
    StretchVoice(const StretchVoice&) = delete;
    StretchVoice& operator=(const StretchVoice&) = delete;

    /// Signed media seconds per output second. 1 = native, 0 = frozen frame.
    void setRate(double rate);
    /// Pitch multiplier; 1.0 keeps the source pitch.
    void setPitch(double pitch);

    /// Hard restart at a media position (trigger, seek, loop point).
    void seek(double seconds);

    /// Fills up to `frames` stereo frames, zero-filling anything it cannot produce.
    /// Returns the number of frames actually generated.
    int render(float* left, float* right, int frames);

    /// Media position at the end of the audio rendered so far.
    double outputPosition() const { return outputPos_; }

    /// Moves the read head so outputPosition() becomes `seconds` (drift correction).
    void alignTo(double seconds);

    int sampleRate() const;

private:
    struct Impl;
    static bool produceGrain(StretchVoice& self, Impl& impl, int sampleRate);

    std::unique_ptr<Impl> impl_;
    double outputPos_ = 0.0;
};

} // namespace rona::media
