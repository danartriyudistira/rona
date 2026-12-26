#include "media/audio_fft.h"

#include <pffft.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace rona::media {
namespace {

constexpr float kPi = 3.14159265358979323846f;

std::array<float, 3> computeBandsFromSpectrum(const float* spectrum, int sampleRate) {
    const float binHz = static_cast<float>(std::max(8000, sampleRate)) /
                        static_cast<float>(FftAnalyzer::kFftSize);
    const float norm = 2.0f / static_cast<float>(FftAnalyzer::kFftSize);

    double sumSq[3] = {0.0, 0.0, 0.0};
    int count[3] = {0, 0, 0};

    // Ordered real transform output from pffft_transform_ordered:
    // spectrum[0] = DC, spectrum[1] = Nyquist,
    // spectrum[2*k] = Re(k), spectrum[2*k + 1] = Im(k) for k = 1 .. N/2 - 1.
    const int half = FftAnalyzer::kFftSize / 2;
    for (int k = 1; k < half; ++k) {
        const float hz = k * binHz;
        if (hz < 20.0f || hz > 16500.0f) continue;

        const float re = spectrum[2 * k] * norm;
        const float im = spectrum[2 * k + 1] * norm;
        const double magSq = static_cast<double>(re) * re + static_cast<double>(im) * im;

        int band = 0;
        if (hz >= 2500.0f)
            band = 2; // High: ~2.5 kHz – 16.5 kHz
        else if (hz >= 250.0f)
            band = 1; // Mid:  ~250 Hz – 2.5 kHz
        else
            band = 0; // Low:  ~20 Hz – 250 Hz

        sumSq[band] += magSq;
        ++count[band];
    }

    // Perceptual band weights: high frequencies carry less energy per bin in natural music
    // and have more bins, so scale RMS to feel balanced for VJ modulation.
    constexpr float kBandGain[3] = {3.8f, 6.2f, 11.5f};
    std::array<float, 3> result{0.0f, 0.0f, 0.0f};
    for (int b = 0; b < 3; ++b) {
        if (count[b] <= 0) continue;
        const float rms = static_cast<float>(std::sqrt(sumSq[b] / count[b]));
        // Soft knee compression (sqrt curve) so both quiet passages and loud peaks read well.
        const float scaled = std::min(1.0f, std::sqrt(rms * kBandGain[b]));
        result[b] = scaled < 0.005f ? 0.0f : scaled;
    }
    return result;
}

} // namespace

FftAnalyzer::FftAnalyzer(int sampleRate) : sampleRate_(std::max(8000, sampleRate)) {
    setup_ = pffft_new_setup(kFftSize, PFFFT_REAL);
    alignedIn_ = static_cast<float*>(pffft_aligned_malloc(sizeof(float) * kFftSize));
    alignedOut_ = static_cast<float*>(pffft_aligned_malloc(sizeof(float) * kFftSize));
    alignedWork_ = static_cast<float*>(pffft_aligned_malloc(sizeof(float) * kFftSize));
    for (int i = 0; i < kFftSize; ++i) {
        hann_[i] = 0.5f * (1.0f - std::cos(2.0f * kPi * static_cast<float>(i) /
                                           static_cast<float>(kFftSize - 1)));
    }
}

FftAnalyzer::~FftAnalyzer() {
    if (alignedWork_) pffft_aligned_free(alignedWork_);
    if (alignedOut_) pffft_aligned_free(alignedOut_);
    if (alignedIn_) pffft_aligned_free(alignedIn_);
    if (setup_) pffft_destroy_setup(setup_);
}

FftAnalyzer::FftAnalyzer(FftAnalyzer&& other) noexcept
    : sampleRate_(other.sampleRate_),
      setup_(std::exchange(other.setup_, nullptr)),
      alignedIn_(std::exchange(other.alignedIn_, nullptr)),
      alignedOut_(std::exchange(other.alignedOut_, nullptr)),
      alignedWork_(std::exchange(other.alignedWork_, nullptr)),
      ring_(other.ring_),
      hann_(other.hann_),
      writePos_(other.writePos_),
      hopCount_(other.hopCount_),
      bands_(other.bands_) {}

FftAnalyzer& FftAnalyzer::operator=(FftAnalyzer&& other) noexcept {
    if (this == &other) return *this;
    if (alignedWork_) pffft_aligned_free(alignedWork_);
    if (alignedOut_) pffft_aligned_free(alignedOut_);
    if (alignedIn_) pffft_aligned_free(alignedIn_);
    if (setup_) pffft_destroy_setup(setup_);

    sampleRate_ = other.sampleRate_;
    setup_ = std::exchange(other.setup_, nullptr);
    alignedIn_ = std::exchange(other.alignedIn_, nullptr);
    alignedOut_ = std::exchange(other.alignedOut_, nullptr);
    alignedWork_ = std::exchange(other.alignedWork_, nullptr);
    ring_ = other.ring_;
    hann_ = other.hann_;
    writePos_ = other.writePos_;
    hopCount_ = other.hopCount_;
    bands_ = other.bands_;
    return *this;
}

void FftAnalyzer::setSampleRate(int sampleRate) {
    sampleRate_ = std::max(8000, sampleRate);
}

void FftAnalyzer::pushMono(const float* samples, int frames, float scale) {
    if (!samples || frames <= 0) return;
    for (int i = 0; i < frames; ++i) {
        ring_[writePos_] = samples[i] * scale;
        writePos_ = (writePos_ + 1) & (kFftSize - 1);
        if (++hopCount_ >= kHopSize) {
            hopCount_ = 0;
            computeFrame();
        }
    }
}

void FftAnalyzer::pushStereoPlanar(const float* left, const float* right, int frames,
                                   float scale) {
    if (!left || frames <= 0) return;
    for (int i = 0; i < frames; ++i) {
        const float mono = right ? 0.5f * (left[i] + right[i]) : left[i];
        ring_[writePos_] = mono * scale;
        writePos_ = (writePos_ + 1) & (kFftSize - 1);
        if (++hopCount_ >= kHopSize) {
            hopCount_ = 0;
            computeFrame();
        }
    }
}

void FftAnalyzer::decay(float factor) {
    const float clamped = std::clamp(factor, 0.0f, 1.0f);
    for (float& b : bands_) {
        b *= clamped;
        if (b < 0.002f) b = 0.0f;
    }
}

void FftAnalyzer::reset() {
    ring_.fill(0.0f);
    writePos_ = 0;
    hopCount_ = 0;
    bands_ = {0.0f, 0.0f, 0.0f};
}

void FftAnalyzer::computeFrame() {
    if (!setup_ || !alignedIn_ || !alignedOut_ || !alignedWork_) return;
    float maxAbs = 0.0f;
    for (int i = 0; i < kFftSize; ++i) {
        const int idx = (writePos_ + i) & (kFftSize - 1);
        const float sample = ring_[idx];
        maxAbs = std::max(maxAbs, std::fabs(sample));
        alignedIn_[i] = sample * hann_[i];
    }
    if (maxAbs < 1e-6f) {
        for (int b = 0; b < 3; ++b) {
            bands_[b] *= 0.75f;
            if (bands_[b] < 0.002f) bands_[b] = 0.0f;
        }
        return;
    }
    pffft_transform_ordered(setup_, alignedIn_, alignedOut_, alignedWork_, PFFFT_FORWARD);
    const std::array<float, 3> target = computeBandsFromSpectrum(alignedOut_, sampleRate_);
    // Fast attack so transients punch immediately; smooth release so bars don't flicker.
    for (int b = 0; b < 3; ++b) {
        const float current = bands_[b];
        const float next = target[b];
        const float alpha = next > current ? 0.65f : 0.25f;
        bands_[b] = current + (next - current) * alpha;
    }
}

std::array<float, 3> FftAnalyzer::analyzeWindow(const float* window1024, int sampleRate) {
    if (!window1024) return {0.0f, 0.0f, 0.0f};
    FftAnalyzer analyzer(sampleRate);
    if (!analyzer.setup_ || !analyzer.alignedIn_ || !analyzer.alignedOut_ ||
        !analyzer.alignedWork_) {
        return {0.0f, 0.0f, 0.0f};
    }
    for (int i = 0; i < kFftSize; ++i)
        analyzer.alignedIn_[i] = window1024[i] * analyzer.hann_[i];
    pffft_transform_ordered(analyzer.setup_, analyzer.alignedIn_, analyzer.alignedOut_,
                            analyzer.alignedWork_, PFFFT_FORWARD);
    return computeBandsFromSpectrum(analyzer.alignedOut_, analyzer.sampleRate_);
}

} // namespace rona::media
