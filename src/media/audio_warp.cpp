#include "media/audio_warp.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace rona::media {
namespace {

constexpr int kFadeFrames = 192; // ~4 ms equal-gain overlap around marker boundaries

void hashBytes(uint64_t& h, const void* data, size_t size) {
    const auto* bytes = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < size; ++i) {
        h ^= bytes[i];
        h *= 1099511628211ull;
    }
}

void hashDouble(uint64_t& h, double value) {
    if (value == 0.0) value = 0.0; // fold -0.0
    uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    hashBytes(h, &bits, sizeof(bits));
}

double beatToSource(const std::vector<WarpMarker>& markers, double beat) {
    if (markers.empty()) return 0.0;
    if (beat <= markers.front().beat || markers.size() == 1) return markers.front().source_frame;
    for (size_t i = 1; i < markers.size(); ++i) {
        const WarpMarker& a = markers[i - 1];
        const WarpMarker& b = markers[i];
        if (beat <= b.beat) {
            const double span = b.beat - a.beat;
            if (span <= 0.0) return b.source_frame;
            const double t = std::clamp((beat - a.beat) / span, 0.0, 1.0);
            return a.source_frame + (b.source_frame - a.source_frame) * t;
        }
    }
    return markers.back().source_frame;
}

} // namespace

double warpPlayEndEffective(const WarpRenderParams& params) {
    double total = params.warpBeats;
    if (!params.markers.empty() && params.markers.back().beat > 0.0)
        total = params.markers.back().beat;
    if (!(total > 0.0) || !std::isfinite(total)) return 0.0;
    const double start = std::clamp(params.playStart, 0.0, total);
    double end = params.playEnd;
    if (!(end > start + 0.05) || end > total) end = total;
    return std::max(start, end);
}

bool warpParamsValid(const WarpRenderParams& params) {
    if (!(params.bpm > 0.0) || !std::isfinite(params.bpm)) return false;
    if (!(params.outputSampleRate > 0)) return false;
    if (!(params.pitch > 0.0) || !std::isfinite(params.pitch)) return false;
    if (params.markers.size() < 2) return false;
    const WarpMarker& first = params.markers.front();
    const WarpMarker& last = params.markers.back();
    if (!std::isfinite(first.source_frame) || !std::isfinite(last.source_frame) ||
        !std::isfinite(first.beat) || !std::isfinite(last.beat))
        return false;
    if (!(last.source_frame > first.source_frame) || !(last.beat > first.beat)) return false;
    for (size_t i = 1; i < params.markers.size(); ++i) {
        if (params.markers[i].source_frame < params.markers[i - 1].source_frame) return false;
        if (params.markers[i].beat < params.markers[i - 1].beat) return false;
    }
    const double end = warpPlayEndEffective(params);
    return end > std::max(0.0, params.playStart) + 0.05;
}

uint64_t warpCacheKey(const WarpRenderParams& params) {
    uint64_t h = 1469598103934665603ull;
    hashBytes(h, params.path.data(), params.path.size());
    hashBytes(h, params.mode.data(), params.mode.size());
    hashDouble(h, params.playStart);
    hashDouble(h, params.playEnd);
    hashDouble(h, params.warpBeats);
    hashDouble(h, params.bpm);
    hashDouble(h, params.pitch);
    hashBytes(h, &params.outputSampleRate, sizeof(params.outputSampleRate));
    const uint64_t count = params.markers.size();
    hashBytes(h, &count, sizeof(count));
    for (const WarpMarker& marker : params.markers) {
        hashDouble(h, marker.source_frame);
        hashDouble(h, marker.beat);
    }
    return h;
}

WarpedPcm::WarpedPcm(int sampleRate, std::vector<float> left, std::vector<float> right)
    : sampleRate_(sampleRate > 0 ? sampleRate : 48000), left_(std::move(left)),
      right_(std::move(right)) {
    if (right_.size() < left_.size()) right_.resize(left_.size(), 0.0f);
    if (left_.size() < right_.size()) left_.resize(right_.size(), 0.0f);
}

void WarpedPcm::read(int channel, int64_t startFrame, int count, float* out) const {
    if (!out || count <= 0) return;
    std::fill(out, out + count, 0.0f);
    const auto& src = channel == 0 ? left_ : right_;
    const int64_t total = static_cast<int64_t>(src.size());
    int64_t dst = 0;
    int64_t f = startFrame;
    if (f < 0) {
        dst = -f;
        f = 0;
    }
    if (f >= total || dst >= count) return;
    const int64_t take = std::min<int64_t>(count - dst, total - f);
    std::memcpy(out + dst, src.data() + f, static_cast<size_t>(take) * sizeof(float));
}

std::shared_ptr<const WarpedPcm> renderWarpCache(std::shared_ptr<const PcmReader> source,
                                                 const WarpRenderParams& params,
                                                 std::string* error) {
    const auto fail = [&](const char* message) -> std::shared_ptr<const WarpedPcm> {
        if (error) *error = message;
        return nullptr;
    };
    if (!source || source->frames() <= 0) return fail("no decoded source");
    if (!warpParamsValid(params)) return fail("invalid warp map");
    if (!(source->sampleRate() > 0)) return fail("invalid source sample rate");

    const int outSR = std::clamp(params.outputSampleRate, 8000, 192000);
    const double srcSR = static_cast<double>(source->sampleRate());
    const double spb = 60.0 / params.bpm;
    const double playStart = std::clamp(params.playStart, 0.0, params.markers.back().beat);
    const double playEnd = warpPlayEndEffective(params);
    const int64_t totalFrames = static_cast<int64_t>(std::llround((playEnd - playStart) * spb * outSR));
    if (totalFrames <= 0 || totalFrames > static_cast<int64_t>(outSR) * 60 * 15)
        return fail("played window too long");

    // Segment boundaries: played window endpoints plus every interior warp marker.
    std::vector<double> cuts;
    cuts.push_back(playStart);
    for (const WarpMarker& marker : params.markers) {
        if (marker.beat > playStart + 1e-7 && marker.beat < playEnd - 1e-7)
            cuts.push_back(marker.beat);
    }
    cuts.push_back(playEnd);
    std::sort(cuts.begin(), cuts.end());
    cuts.erase(std::unique(cuts.begin(), cuts.end(),
                           [](double a, double b) { return std::fabs(a - b) < 1e-7; }),
               cuts.end());
    if (cuts.size() < 2) return fail("empty warp window");

    struct Segment {
        double b0 = 0.0;
        double b1 = 0.0;
        double f0 = 0.0;
        double f1 = 0.0;
        int64_t outStart = 0;
        int64_t outEnd = 0;
        int64_t fadeIn = 0;
        int64_t fadeOut = 0;
    };
    std::vector<Segment> segments;
    segments.reserve(cuts.size() - 1);
    for (size_t i = 0; i + 1 < cuts.size(); ++i) {
        Segment seg;
        seg.b0 = cuts[i];
        seg.b1 = cuts[i + 1];
        if (!(seg.b1 > seg.b0)) continue;
        seg.f0 = beatToSource(params.markers, seg.b0);
        seg.f1 = beatToSource(params.markers, seg.b1);
        seg.outStart = static_cast<int64_t>(std::llround((seg.b0 - playStart) * spb * outSR));
        seg.outEnd = (i + 2 == cuts.size())
                         ? totalFrames
                         : static_cast<int64_t>(std::llround((seg.b1 - playStart) * spb * outSR));
        seg.outStart = std::clamp<int64_t>(seg.outStart, 0, totalFrames);
        seg.outEnd = std::clamp<int64_t>(seg.outEnd, seg.outStart, totalFrames);
        segments.push_back(seg);
    }
    if (segments.empty()) return fail("empty warp window");

    // Crossfade width per internal boundary, shared by both neighbours.
    std::vector<int64_t> boundaryFade(segments.size(), 0);
    for (size_t i = 0; i + 1 < segments.size(); ++i) {
        const int64_t lenA = segments[i].outEnd - segments[i].outStart;
        const int64_t lenB = segments[i + 1].outEnd - segments[i + 1].outStart;
        const int64_t fade = std::min<int64_t>({kFadeFrames, lenA / 2, lenB / 2});
        boundaryFade[i] = std::max<int64_t>(0, fade);
    }
    for (size_t i = 0; i < segments.size(); ++i) {
        if (i > 0) segments[i].fadeIn = boundaryFade[i - 1];
        if (i + 1 < segments.size()) segments[i].fadeOut = boundaryFade[i];
    }

    std::vector<float> outL(static_cast<size_t>(totalFrames), 0.0f);
    std::vector<float> outR(static_cast<size_t>(totalFrames), 0.0f);
    const bool rePitch = params.mode == "re-pitch";

    std::vector<float> segL;
    std::vector<float> segR;
    for (size_t index = 0; index < segments.size(); ++index) {
        const Segment& seg = segments[index];
        const int64_t segOut = seg.outEnd - seg.outStart;
        if (segOut <= 0) continue;
        if (!(seg.f1 > seg.f0 + 1e-9)) continue; // zero-length source span: silence

        const double outSeconds = static_cast<double>(segOut) / outSR;
        const double srcSeconds = (seg.f1 - seg.f0) / srcSR;
        double speed = srcSeconds / outSeconds;
        if (!(speed > 1e-4) || !std::isfinite(speed)) continue;
        speed = std::clamp(speed, 0.05, 20.0);
        double pitch = params.pitch;
        if (rePitch) pitch *= speed;
        pitch = std::clamp(pitch, 0.125, 8.0);

        const int64_t pre = seg.fadeIn;
        const int64_t renderFrames = pre + segOut;
        if (renderFrames <= 0) continue;
        segL.assign(static_cast<size_t>(renderFrames), 0.0f);
        segR.assign(static_cast<size_t>(renderFrames), 0.0f);

        StretchVoice voice(source);
        voice.setRate(speed);
        voice.setPitch(pitch);
        const double srcStartSeconds =
            seg.f0 / srcSR - speed * (static_cast<double>(pre) / outSR);
        voice.seek(std::max(0.0, srcStartSeconds));
        // Render in engine-sized blocks: StretchVoice caps grains per render() call.
        for (int64_t done = 0; done < renderFrames;) {
            const int chunk = static_cast<int>(
                std::min<int64_t>(512, renderFrames - done));
            voice.render(segL.data() + done, segR.data() + done, chunk);
            done += chunk;
        }

        const int64_t dstStart = seg.outStart - pre;
        for (int64_t i = 0; i < renderFrames; ++i) {
            const int64_t dst = dstStart + i;
            if (dst < 0 || dst >= totalFrames) continue;
            double gain = 1.0;
            if (pre > 0 && i < pre)
                gain *= static_cast<double>(i) / static_cast<double>(pre);
            if (seg.fadeOut > 0) {
                const int64_t tailStart = pre + segOut - seg.fadeOut;
                if (i >= tailStart) {
                    const double remaining =
                        static_cast<double>(pre + segOut - i) / static_cast<double>(seg.fadeOut);
                    gain *= std::clamp(remaining, 0.0, 1.0);
                }
            }
            const float g = static_cast<float>(std::clamp(gain, 0.0, 1.0));
            outL[static_cast<size_t>(dst)] += segL[static_cast<size_t>(i)] * g;
            outR[static_cast<size_t>(dst)] += segR[static_cast<size_t>(i)] * g;
        }
    }

    return std::make_shared<WarpedPcm>(outSR, std::move(outL), std::move(outR));
}

} // namespace rona::media
