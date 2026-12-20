#include "media/audio_analysis.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "media/audio_stretch.h"

namespace rona::media {
namespace {

constexpr double kHopSeconds = 0.01;
constexpr double kMinTempoBpm = 60.0;
constexpr double kMaxTempoBpm = 200.0;
constexpr double kTempoStepBpm = 0.5;
constexpr double kTempoPriorCenterBpm = 120.0;
constexpr double kTempoPriorWidthOctaves = 0.9;

void readMono(const PcmReader& reader, int64_t startFrame, int count,
              std::vector<float>& mono, std::vector<float>& scratch) {
    if (count <= 0) return;
    if (static_cast<int>(mono.size()) < count) mono.resize(static_cast<size_t>(count));
    const int channels = reader.channels();
    if (channels <= 0) {
        std::fill(mono.begin(), mono.begin() + count, 0.0f);
        return;
    }
    reader.read(0, startFrame, count, mono.data());
    if (channels == 1) return;
    if (static_cast<int>(scratch.size()) < count) scratch.resize(static_cast<size_t>(count));
    for (int ch = 1; ch < channels; ++ch) {
        reader.read(ch, startFrame, count, scratch.data());
        for (int i = 0; i < count; ++i)
            mono[static_cast<size_t>(i)] += scratch[static_cast<size_t>(i)];
    }
    const float inv = 1.0f / static_cast<float>(channels);
    for (int i = 0; i < count; ++i) mono[static_cast<size_t>(i)] *= inv;
}

struct OnsetEnvelope {
    int64_t hopFrames = 0;
    std::vector<double> novelty;
};

/// Per-hop log-energy onset novelty of the mono/stereo-mid signal. Returns an empty
/// envelope when the region is too short to contain enough analysis frames.
OnsetEnvelope buildOnsetEnvelope(const PcmReader& reader, int64_t offsetFrames,
                                 int64_t lengthFrames, double sampleRate) {
    OnsetEnvelope result;
    const int64_t total = std::max<int64_t>(0, reader.frames());
    if (total <= 0 || reader.channels() <= 0 || !(sampleRate > 0.0)) return result;
    offsetFrames = std::clamp<int64_t>(offsetFrames, 0, total);
    int64_t len = lengthFrames > 0 ? lengthFrames : total - offsetFrames;
    len = std::min<int64_t>(len, total - offsetFrames);
    if (len <= 0) return result;

    const int64_t hop = std::max<int64_t>(1, static_cast<int64_t>(std::llround(sampleRate * kHopSeconds)));
    const int64_t frameCount = len / hop;
    if (frameCount < 64) return result;

    std::vector<double> energy(static_cast<size_t>(frameCount), 0.0);
    constexpr int kFramesPerChunk = 128;
    const int chunkFrames = static_cast<int>(std::min<int64_t>(kFramesPerChunk, frameCount) * hop);
    std::vector<float> mono(static_cast<size_t>(std::max(1, chunkFrames)), 0.0f);
    std::vector<float> scratch(static_cast<size_t>(std::max(1, chunkFrames)), 0.0f);
    for (int64_t fBase = 0; fBase < frameCount; fBase += kFramesPerChunk) {
        const int framesHere =
            static_cast<int>(std::min<int64_t>(kFramesPerChunk, frameCount - fBase));
        const int sampleCount = static_cast<int>(framesHere * hop);
        readMono(reader, offsetFrames + fBase * hop, sampleCount, mono, scratch);
        for (int f = 0; f < framesHere; ++f) {
            const int start = static_cast<int>(f * hop);
            double sum = 0.0;
            for (int64_t i = 0; i < hop; ++i) {
                const double v = mono[static_cast<size_t>(start + i)];
                sum += v * v;
            }
            energy[static_cast<size_t>(fBase + f)] =
                std::log(1.0 + sum / static_cast<double>(hop));
        }
    }

    result.hopFrames = hop;
    result.novelty.assign(static_cast<size_t>(frameCount), 0.0);
    for (int64_t f = 1; f < frameCount; ++f) {
        const double delta = energy[static_cast<size_t>(f)] - energy[static_cast<size_t>(f - 1)];
        result.novelty[static_cast<size_t>(f)] = delta > 0.0 ? delta : 0.0;
    }
    return result;
}

int countLocalPeaks(const std::vector<double>& novelty, double floor) {
    int peaks = 0;
    for (size_t i = 1; i + 1 < novelty.size(); ++i) {
        const double v = novelty[i];
        if (v > floor && v >= novelty[i - 1] && v > novelty[i + 1]) ++peaks;
    }
    return peaks;
}

} // namespace

double detectTempo(const PcmReader& reader, int64_t offsetFrames, int64_t lengthFrames,
                   double sampleRate) {
    const double sr = sampleRate > 0.0 ? sampleRate : static_cast<double>(reader.sampleRate());
    const OnsetEnvelope env = buildOnsetEnvelope(reader, offsetFrames, lengthFrames, sr);
    if (env.hopFrames <= 0 || env.novelty.size() < 64) return 0.0;
    const std::vector<double>& novelty = env.novelty;
    const int64_t frameCount = static_cast<int64_t>(novelty.size());

    double maxNovelty = 0.0;
    for (double v : novelty) maxNovelty = std::max(maxNovelty, v);
    if (maxNovelty <= 1e-9) return 0.0;

    double mean = 0.0;
    for (double v : novelty) mean += v;
    mean /= static_cast<double>(frameCount);
    // Sustained/steady material has no sparse, sharp onset peaks. Require both a
    // clear peak-to-mean crest and at least two distinct onsets.
    if (maxNovelty < 5.0 * (mean + 1e-12)) return 0.0;
    if (countLocalPeaks(novelty, 0.25 * maxNovelty) < 2) return 0.0;

    std::vector<double> centered = novelty;
    for (double& v : centered) v -= mean;

    const double hopSeconds = static_cast<double>(env.hopFrames) / sr;
    const auto autocorrelation = [&](double lagFrames) {
        const int64_t l0 = static_cast<int64_t>(lagFrames);
        const double frac = lagFrames - static_cast<double>(l0);
        const auto raw = [&](int64_t lag) {
            if (lag <= 0 || lag >= frameCount) return 0.0;
            double acc = 0.0;
            for (int64_t f = lag; f < frameCount; ++f)
                acc += centered[static_cast<size_t>(f)] *
                       centered[static_cast<size_t>(f - lag)];
            return acc / static_cast<double>(frameCount - lag);
        };
        return raw(l0) * (1.0 - frac) + raw(l0 + 1) * frac;
    };

    double bestBpm = 0.0;
    double bestScore = 0.0;
    for (double bpm = kMinTempoBpm; bpm <= kMaxTempoBpm + 1e-9; bpm += kTempoStepBpm) {
        const double lagFrames = (60.0 / bpm) / hopSeconds;
        if (lagFrames < 2.0 || lagFrames >= static_cast<double>(frameCount - 1)) continue;
        const double octaves = std::log2(bpm / kTempoPriorCenterBpm) / kTempoPriorWidthOctaves;
        const double prior = std::exp(-0.5 * octaves * octaves);
        const double score = autocorrelation(lagFrames) * prior;
        if (score > bestScore) {
            bestScore = score;
            bestBpm = bpm;
        }
    }
    return bestBpm;
}

std::vector<double> detectTransients(const PcmReader& reader, int64_t offsetFrames,
                                     int64_t lengthFrames, double sampleRate, int maxCount) {
    std::vector<double> frames;
    if (maxCount <= 0) return frames;
    const double sr = sampleRate > 0.0 ? sampleRate : static_cast<double>(reader.sampleRate());
    const OnsetEnvelope env = buildOnsetEnvelope(reader, offsetFrames, lengthFrames, sr);
    if (env.hopFrames <= 0 || env.novelty.size() < 4) return frames;
    const std::vector<double>& novelty = env.novelty;
    const int64_t frameCount = static_cast<int64_t>(novelty.size());

    double mean = 0.0;
    for (double v : novelty) mean += v;
    mean /= static_cast<double>(frameCount);
    double variance = 0.0;
    for (double v : novelty) {
        const double d = v - mean;
        variance += d * d;
    }
    variance /= static_cast<double>(frameCount);
    const double threshold = mean + 0.8 * std::sqrt(variance);
    if (threshold <= 1e-9) return frames;

    const int64_t minGapFrames = std::max<int64_t>(
        1, static_cast<int64_t>(std::llround(0.05 * sr / static_cast<double>(env.hopFrames))));
    int64_t lastPeak = -minGapFrames - 1;
    for (int64_t f = 1; f + 1 < frameCount && static_cast<int>(frames.size()) < maxCount; ++f) {
        const double v = novelty[static_cast<size_t>(f)];
        if (v > threshold && v >= novelty[static_cast<size_t>(f - 1)] &&
            v > novelty[static_cast<size_t>(f + 1)] && f - lastPeak > minGapFrames) {
            const int64_t absOffset = std::clamp<int64_t>(offsetFrames, 0, reader.frames());
            frames.push_back(static_cast<double>(absOffset + f * env.hopFrames));
            lastPeak = f;
        }
    }
    return frames;
}

} // namespace rona::media
