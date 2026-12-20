#pragma once

#include <cstdint>
#include <vector>

namespace rona::media {

class PcmReader;

/// Offline tempo estimation for a decoded audio region. Uses an onset-novelty envelope
/// and autocorrelation with a log-Gaussian tempo prior (~70-180 BPM). Returns 0 when the
/// region is too short, silent, or too flat to estimate a beat. Worker thread only.
///
/// `lengthFrames <= 0` analyses from `offsetFrames` to the end of the reader;
/// `sampleRate <= 0` uses the reader's sample rate.
double detectTempo(const PcmReader& reader, int64_t offsetFrames, int64_t lengthFrames,
                   double sampleRate = 0.0);

/// Detects transient (onset) positions in the same region, returning absolute source
/// frames in ascending order (capped at `maxCount`). Uses the same onset-novelty
/// envelope as detectTempo. Worker thread only.
std::vector<double> detectTransients(const PcmReader& reader, int64_t offsetFrames,
                                     int64_t lengthFrames, double sampleRate = 0.0,
                                     int maxCount = 256);

} // namespace rona::media
