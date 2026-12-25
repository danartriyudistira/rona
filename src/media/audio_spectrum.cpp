#include "media/audio_spectrum.h"

#include <pffft.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>

namespace rona::media {
namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kFloorDb = -120.0f;
constexpr int64_t kStaleNs = 500000000ll; // 0.5 s without audio -> stale

} // namespace

struct SpectrumTap::Impl {
    PFFFT_Setup* setup = nullptr;
    float* alignedIn = nullptr;
    float* alignedOut = nullptr;
    float* alignedWork = nullptr;
    std::array<float, kFftSize> ring{};
    std::array<float, kFftSize> hann{};
    std::array<int, kBandCount> bandStart{};
    std::array<int, kBandCount> bandEnd{};
    std::array<int, kFftSize / 2> binBand{};
    int writePos = 0;
    int hopCount = 0;
    std::array<std::atomic<float>, kBandCount> levels{};
    std::atomic<uint64_t> serial{0};
    std::atomic<int64_t> lastPushNs{0};

    Impl() {
        setup = pffft_new_setup(kFftSize, PFFFT_REAL);
        alignedIn = static_cast<float*>(pffft_aligned_malloc(sizeof(float) * kFftSize));
        alignedOut = static_cast<float*>(pffft_aligned_malloc(sizeof(float) * kFftSize));
        alignedWork = static_cast<float*>(pffft_aligned_malloc(sizeof(float) * kFftSize));
        for (int i = 0; i < kFftSize; ++i) {
            hann[static_cast<size_t>(i)] =
                0.5f * (1.0f - std::cos(2.0f * kPi * static_cast<float>(i) /
                                        static_cast<float>(kFftSize - 1)));
        }
        std::fill(binBand.begin(), binBand.end(), -1);
        const float binHz = 48000.0f / static_cast<float>(kFftSize);
        const float ratio = kMaxHz / kMinHz;
        for (int b = 0; b < kBandCount; ++b) {
            const float f0 = kMinHz * std::pow(ratio, static_cast<float>(b) / kBandCount);
            const float f1 = kMinHz * std::pow(ratio, static_cast<float>(b + 1) / kBandCount);
            int lo = static_cast<int>(std::floor(f0 / binHz));
            int hi = static_cast<int>(std::ceil(f1 / binHz));
            lo = std::clamp(lo, 1, kFftSize / 2 - 1);
            hi = std::clamp(std::max(hi, lo + 1), lo + 1, kFftSize / 2);
            bandStart[static_cast<size_t>(b)] = lo;
            bandEnd[static_cast<size_t>(b)] = hi;
            for (int k = lo; k < hi; ++k)
                binBand[static_cast<size_t>(k)] = b;
        }
        for (auto& level : levels) level.store(kFloorDb, std::memory_order_relaxed);
    }

    ~Impl() {
        if (alignedWork) pffft_aligned_free(alignedWork);
        if (alignedOut) pffft_aligned_free(alignedOut);
        if (alignedIn) pffft_aligned_free(alignedIn);
        if (setup) pffft_destroy_setup(setup);
    }

    void publishFloor() {
        for (auto& level : levels) level.store(kFloorDb, std::memory_order_relaxed);
        serial.fetch_add(1, std::memory_order_release);
    }

    void computeFrame() {
        if (!setup || !alignedIn || !alignedOut || !alignedWork) return;
        float maxAbs = 0.0f;
        for (int i = 0; i < kFftSize; ++i) {
            const int idx = (writePos + i) & (kFftSize - 1);
            const float sample = ring[static_cast<size_t>(idx)];
            maxAbs = std::max(maxAbs, std::fabs(sample));
            alignedIn[i] = sample * hann[static_cast<size_t>(i)];
        }
        if (maxAbs < 1e-7f) {
            publishFloor();
            return;
        }
        pffft_transform_ordered(setup, alignedIn, alignedOut, alignedWork, PFFFT_FORWARD);

        // Sum power per log band. PFFFT ordered real output: [0]=DC, [1]=Nyquist,
        // [2k]=Re(k), [2k+1]=Im(k) for k=1..N/2-1.
        std::array<double, kBandCount> power{};
        std::array<int, kBandCount> count{};
        for (int k = 1; k < kFftSize / 2; ++k) {
            const int band = binBand[static_cast<size_t>(k)];
            if (band < 0) continue;
            const float re = alignedOut[2 * k];
            const float im = alignedOut[2 * k + 1];
            power[static_cast<size_t>(band)] +=
                static_cast<double>(re) * re + static_cast<double>(im) * im;
            ++count[static_cast<size_t>(band)];
        }
        const float amplitudeScale = 4.0f / static_cast<float>(kFftSize);
        for (int b = 0; b < kBandCount; ++b) {
            const int n = count[static_cast<size_t>(b)];
            const float amp =
                n > 0 ? static_cast<float>(std::sqrt(power[static_cast<size_t>(b)] / n)) *
                            amplitudeScale
                      : 0.0f;
            const float db =
                std::clamp(20.0f * std::log10(std::max(amp, 1e-6f)), kFloorDb, 0.0f);
            levels[static_cast<size_t>(b)].store(db, std::memory_order_relaxed);
        }
        serial.fetch_add(1, std::memory_order_release);
    }

    void push(const float* left, const float* right, int frames, bool silence) {
        if (frames <= 0) {
            lastPushNs.store(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                 std::chrono::steady_clock::now().time_since_epoch())
                                 .count(),
                             std::memory_order_release);
            return;
        }
        for (int i = 0; i < frames; ++i) {
            float sample = 0.0f;
            if (!silence) {
                if (left && right)
                    sample = 0.5f * (left[i] + right[i]);
                else if (left)
                    sample = left[i];
                else if (right)
                    sample = right[i];
            }
            ring[static_cast<size_t>(writePos)] = sample;
            writePos = (writePos + 1) & (kFftSize - 1);
            if (++hopCount >= kHopSize) {
                hopCount = 0;
                computeFrame();
            }
        }
        lastPushNs.store(std::chrono::duration_cast<std::chrono::nanoseconds>(
                             std::chrono::steady_clock::now().time_since_epoch())
                             .count(),
                         std::memory_order_release);
    }
};

SpectrumTap::SpectrumTap() : impl_(std::make_unique<Impl>()) {}
SpectrumTap::~SpectrumTap() = default;

SpectrumTap& SpectrumTap::instance() {
    static SpectrumTap tap;
    return tap;
}

void SpectrumTap::pushStereoPlanar(const float* left, const float* right, int frames) {
    impl_->push(left, right, frames, false);
}

void SpectrumTap::pushSilence(int frames) {
    impl_->push(nullptr, nullptr, frames, true);
}

void SpectrumTap::reset() {
    impl_->ring.fill(0.0f);
    impl_->writePos = 0;
    impl_->hopCount = 0;
    for (auto& level : impl_->levels) level.store(kFloorDb, std::memory_order_relaxed);
    impl_->serial.store(0, std::memory_order_release);
    impl_->lastPushNs.store(0, std::memory_order_release);
}

bool SpectrumTap::latest(std::array<float, kBandCount>& bandDb, uint64_t* serial) const {
    const uint64_t before = impl_->serial.load(std::memory_order_acquire);
    if (before == 0) return false;
    const int64_t last = impl_->lastPushNs.load(std::memory_order_acquire);
    const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(
                            std::chrono::steady_clock::now().time_since_epoch())
                            .count();
    if (last <= 0 || now - last > kStaleNs) return false;
    for (int b = 0; b < kBandCount; ++b)
        bandDb[static_cast<size_t>(b)] = impl_->levels[static_cast<size_t>(b)].load(
            std::memory_order_relaxed);
    const uint64_t after = impl_->serial.load(std::memory_order_acquire);
    if (after != before) {
        // A newer frame landed while copying; retry once to avoid a torn mix of two frames.
        for (int b = 0; b < kBandCount; ++b)
            bandDb[static_cast<size_t>(b)] = impl_->levels[static_cast<size_t>(b)].load(
                std::memory_order_relaxed);
    }
    if (serial) *serial = after;
    return true;
}

} // namespace rona::media
