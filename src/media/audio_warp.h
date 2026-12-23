#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "media/audio_stretch.h"

namespace rona::media {

/// A source-frame -> clip-beat anchor used by the offline warp cache renderer.
struct WarpMarker {
    double source_frame = 0.0;
    double beat = 0.0;
};

/// Inputs that fully determine one rendered warp cache. Derived data only: nothing
/// here is stored in the project file.
struct WarpRenderParams {
    std::string path; ///< source identity (part of the cache key only)
    std::vector<WarpMarker> markers;
    double playStart = 0.0; ///< played window start in clip beats
    double playEnd = 0.0;   ///< played window end in beats; 0 = whole warp
    double warpBeats = 0.0; ///< total beats (last marker beat)
    std::string mode = "stretch"; ///< "stretch" (pitch locked) or "re-pitch"
    double bpm = 120.0;     ///< project tempo the cache is rendered for
    double pitch = 1.0;     ///< clip pitch multiplier (baked into the cache)
    int outputSampleRate = 48000;
};

/// Effective played window end beat (whole warp when `playEnd` is unset/invalid).
double warpPlayEndEffective(const WarpRenderParams& params);

/// True when params describe a renderable warp map.
bool warpParamsValid(const WarpRenderParams& params);

/// Stable cache identity for a set of warp render inputs.
uint64_t warpCacheKey(const WarpRenderParams& params);

/// Completed warp cache exposed as a random-access 48 kHz stereo PCM reader.
class WarpedPcm final : public PcmReader {
public:
    WarpedPcm(int sampleRate, std::vector<float> left, std::vector<float> right);

    int sampleRate() const override { return sampleRate_; }
    int channels() const override { return 2; }
    int64_t frames() const override { return static_cast<int64_t>(left_.size()); }
    void read(int channel, int64_t startFrame, int count, float* out) const override;

    const std::vector<float>& left() const { return left_; }
    const std::vector<float>& right() const { return right_; }

private:
    int sampleRate_ = 48000;
    std::vector<float> left_;
    std::vector<float> right_;
};

/// Renders the played window of `source` at `params.bpm` into one cache:
/// output frames = played window beats * 60/bpm * outputSampleRate.
///
/// Each marker segment is time-stretched independently (Bungee, pitch locked for
/// `stretch`; varispeed via pitch = local rate for `re-pitch`) and adjacent segments
/// crossfade around their boundary. Background/worker thread only.
std::shared_ptr<const WarpedPcm> renderWarpCache(std::shared_ptr<const PcmReader> source,
                                                 const WarpRenderParams& params,
                                                 std::string* error = nullptr);

} // namespace rona::media
