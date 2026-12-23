#include "media/audio_peaks.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "media/audio_stretch.h"

namespace rona::media {
namespace {

void ensureBuffer(std::vector<float>& buffer, int count) {
    if (static_cast<int>(buffer.size()) < count) buffer.resize(static_cast<size_t>(count));
}

/// Reads `count` frames starting at `startFrame` as a mono blend (average of all
/// channels; stereo mid for 2-channel PCM). `mono` and `scratch` must hold `count` floats.
void readMonoChunk(const PcmReader& reader, int64_t startFrame, int count,
                   std::vector<float>& mono, std::vector<float>& scratch) {
    if (count <= 0) return;
    ensureBuffer(mono, count);
    const int channels = reader.channels();
    if (channels <= 0) {
        std::fill(mono.begin(), mono.begin() + count, 0.0f);
        return;
    }
    reader.read(0, startFrame, count, mono.data());
    if (channels == 1) return;
    ensureBuffer(scratch, count);
    for (int ch = 1; ch < channels; ++ch) {
        reader.read(ch, startFrame, count, scratch.data());
        for (int i = 0; i < count; ++i) mono[static_cast<size_t>(i)] += scratch[static_cast<size_t>(i)];
    }
    const float inv = 1.0f / static_cast<float>(channels);
    for (int i = 0; i < count; ++i) mono[static_cast<size_t>(i)] *= inv;
}

struct RangeStats {
    float mn = 0.0f;
    float mx = 0.0f;
    float rms = 0.0f;
    int64_t count = 0;
};

RangeStats scanRange(const PcmReader& reader, int64_t f0, int64_t f1,
                     std::vector<float>& mono, std::vector<float>& scratch) {
    constexpr int kScanChunk = 4096;
    RangeStats stats;
    if (f1 <= f0) return stats;
    ensureBuffer(mono, kScanChunk);
    ensureBuffer(scratch, kScanChunk);
    float mn = std::numeric_limits<float>::infinity();
    float mx = -std::numeric_limits<float>::infinity();
    double sumSquares = 0.0;
    int64_t count = 0;
    for (int64_t base = f0; base < f1; base += kScanChunk) {
        const int n = static_cast<int>(std::min<int64_t>(kScanChunk, f1 - base));
        readMonoChunk(reader, base, n, mono, scratch);
        for (int i = 0; i < n; ++i) {
            const float v = mono[static_cast<size_t>(i)];
            mn = std::min(mn, v);
            mx = std::max(mx, v);
            sumSquares += static_cast<double>(v) * static_cast<double>(v);
        }
        count += n;
    }
    if (count <= 0) return stats;
    stats.mn = mn;
    stats.mx = mx;
    stats.rms = static_cast<float>(std::sqrt(sumSquares / static_cast<double>(count)));
    stats.count = count;
    return stats;
}

void mergeStats(RangeStats& into, const RangeStats& part) {
    if (part.count <= 0) return;
    if (into.count <= 0) {
        into = part;
        return;
    }
    const double totalCount = static_cast<double>(into.count + part.count);
    const double sum =
        static_cast<double>(into.rms) * into.rms * static_cast<double>(into.count) +
        static_cast<double>(part.rms) * part.rms * static_cast<double>(part.count);
    into.mn = std::min(into.mn, part.mn);
    into.mx = std::max(into.mx, part.mx);
    into.rms = static_cast<float>(std::sqrt(sum / totalCount));
    into.count += part.count;
}

RangeStats peakRangeImpl(const PcmReader& reader, const AudioPeaks& peaks, int64_t f0,
                         int64_t f1, bool useTable, std::vector<float>& mono,
                         std::vector<float>& scratch) {
    RangeStats result;
    if (f1 <= f0) return result;
    const int64_t blockFrames = AudioPeaks::kBlockFrames;
    if (useTable && f1 - f0 >= 4 * blockFrames) {
        const int64_t firstWhole = (f0 + blockFrames - 1) / blockFrames;
        const int64_t lastWholeExclusive = f1 / blockFrames;
        if (lastWholeExclusive > firstWhole) {
            mergeStats(result, scanRange(reader, f0, firstWhole * blockFrames, mono, scratch));
            RangeStats mid;
            double sum = 0.0;
            const int64_t blocks = lastWholeExclusive - firstWhole;
            for (int64_t b = firstWhole; b < lastWholeExclusive; ++b) {
                const double rms = static_cast<double>(peaks.rms_values[static_cast<size_t>(b)]);
                sum += rms * rms * static_cast<double>(blockFrames);
                const float mn = peaks.min_values[static_cast<size_t>(b)];
                const float mx = peaks.max_values[static_cast<size_t>(b)];
                if (mid.count == 0) {
                    mid.mn = mn;
                    mid.mx = mx;
                } else {
                    mid.mn = std::min(mid.mn, mn);
                    mid.mx = std::max(mid.mx, mx);
                }
                mid.count += blockFrames;
            }
            mid.rms = static_cast<float>(
                std::sqrt(sum / static_cast<double>(std::max<int64_t>(1, blocks * blockFrames))));
            mergeStats(result, mid);
            mergeStats(result,
                       scanRange(reader, lastWholeExclusive * blockFrames, f1, mono, scratch));
            return result;
        }
    }
    return scanRange(reader, f0, f1, mono, scratch);
}

AudioPeakBucket toBucket(const RangeStats& stats) {
    if (stats.count <= 0) return AudioPeakBucket{};
    AudioPeakBucket bucket;
    bucket.min_value = stats.mn;
    bucket.max_value = stats.mx;
    bucket.rms = stats.rms;
    return bucket;
}

} // namespace

AudioPeaks buildAudioPeaks(const PcmReader& reader) {
    AudioPeaks peaks;
    peaks.sampleRate = std::max(0, reader.sampleRate());
    const int64_t total = std::max<int64_t>(0, reader.frames());
    if (total <= 0 || peaks.sampleRate <= 0 || reader.channels() <= 0) return peaks;
    peaks.frames = total;
    const int64_t blocks = peaks.blockCount();
    peaks.min_values.assign(static_cast<size_t>(blocks), 0.0f);
    peaks.max_values.assign(static_cast<size_t>(blocks), 0.0f);
    peaks.rms_values.assign(static_cast<size_t>(blocks), 0.0f);

    constexpr int64_t kChunkFrames = AudioPeaks::kBlockFrames * 64;
    std::vector<float> mono;
    std::vector<float> scratch;
    mono.resize(static_cast<size_t>(kChunkFrames));
    scratch.resize(static_cast<size_t>(kChunkFrames));
    for (int64_t base = 0; base < total; base += kChunkFrames) {
        const int n = static_cast<int>(std::min<int64_t>(kChunkFrames, total - base));
        readMonoChunk(reader, base, n, mono, scratch);
        for (int offset = 0; offset < n; offset += static_cast<int>(AudioPeaks::kBlockFrames)) {
            const int count =
                std::min<int>(static_cast<int>(AudioPeaks::kBlockFrames), n - offset);
            const size_t b = static_cast<size_t>((base + offset) / AudioPeaks::kBlockFrames);
            float mn = std::numeric_limits<float>::infinity();
            float mx = -std::numeric_limits<float>::infinity();
            double sumSquares = 0.0;
            for (int i = 0; i < count; ++i) {
                const float v = mono[static_cast<size_t>(offset + i)];
                mn = std::min(mn, v);
                mx = std::max(mx, v);
                sumSquares += static_cast<double>(v) * static_cast<double>(v);
            }
            peaks.min_values[b] = mn;
            peaks.max_values[b] = mx;
            peaks.rms_values[b] =
                static_cast<float>(std::sqrt(sumSquares / static_cast<double>(count)));
        }
    }
    return peaks;
}

AudioPeakBucket audioPeakRange(const PcmReader& reader, const AudioPeaks& peaks,
                               int64_t startFrame, int64_t endFrame) {
    const int64_t total = std::max<int64_t>(0, reader.frames());
    const int64_t f0 = std::clamp<int64_t>(startFrame, 0, total);
    const int64_t f1 = std::clamp<int64_t>(endFrame, 0, total);
    if (f1 <= f0) return AudioPeakBucket{};
    const bool useTable = peaks.valid() && peaks.frames == total;
    std::vector<float> mono;
    std::vector<float> scratch;
    return toBucket(peakRangeImpl(reader, peaks, f0, f1, useTable, mono, scratch));
}

std::vector<AudioPeakBucket> queryAudioPeaks(const PcmReader& reader, const AudioPeaks& peaks,
                                             int64_t startFrame, int64_t endFrame, int buckets) {
    if (buckets <= 0) return {};
    const int64_t total = std::max<int64_t>(0, reader.frames());
    const int64_t f0 = std::clamp<int64_t>(startFrame, 0, total);
    const int64_t f1 = std::clamp<int64_t>(endFrame, 0, total);
    if (f1 <= f0) return {};
    const bool useTable = peaks.valid() && peaks.frames == total;
    std::vector<AudioPeakBucket> out(static_cast<size_t>(buckets));
    std::vector<float> mono;
    std::vector<float> scratch;
    const int64_t span = f1 - f0;
    for (int i = 0; i < buckets; ++i) {
        const int64_t b0 = f0 + (span * i) / buckets;
        const int64_t b1 = f0 + (span * (i + 1)) / buckets;
        if (b1 <= b0) continue;
        out[static_cast<size_t>(i)] = toBucket(
            peakRangeImpl(reader, peaks, b0, b1, useTable, mono, scratch));
    }
    return out;
}

} // namespace rona::media
