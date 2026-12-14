#pragma once

#include <array>

struct PFFFT_Setup;

namespace rona::media {

/// Real-time 3-band FFT analyzer (Low: ~23–250 Hz, Mid: ~250–2500 Hz, High: ~2500–16000 Hz)
/// built on PFFFT with a 1024-sample Hann window and asymmetric attack/release envelope
/// smoothing. Used for Clip FFT, Composition FFT and External FFT modulation.
class FftAnalyzer {
public:
    static constexpr int kFftSize = 1024;
    static constexpr int kHopSize = 256;

    explicit FftAnalyzer(int sampleRate = 48000);
    ~FftAnalyzer();

    FftAnalyzer(const FftAnalyzer&) = delete;
    FftAnalyzer& operator=(const FftAnalyzer&) = delete;
    FftAnalyzer(FftAnalyzer&& other) noexcept;
    FftAnalyzer& operator=(FftAnalyzer&& other) noexcept;

    void setSampleRate(int sampleRate);

    /// Feeds mono samples into the rolling window and updates the 3-band levels whenever
    /// a hop completes. `scale` is applied to each sample (e.g. post-fader volume).
    void pushMono(const float* samples, int frames, float scale = 1.0f);

    /// Feeds planar left/right samples (averaged to mono). `right` may be null for mono.
    void pushStereoPlanar(const float* left, const float* right, int frames, float scale = 1.0f);

    /// Decays the current levels smoothly toward zero when no audio blocks are arriving.
    void decay(float factor = 0.85f);

    void reset();

    /// Normalized 0..1 levels for [0]=Low, [1]=Mid, [2]=High.
    std::array<float, 3> bands() const { return bands_; }

    /// Computes instantaneous unsmoothed 3-band levels from a single 1024-sample window.
    static std::array<float, 3> analyzeWindow(const float* window1024, int sampleRate = 48000);

private:
    void computeFrame();

    int sampleRate_ = 48000;
    PFFFT_Setup* setup_ = nullptr;
    float* alignedIn_ = nullptr;
    float* alignedOut_ = nullptr;
    float* alignedWork_ = nullptr;
    std::array<float, kFftSize> ring_{};
    std::array<float, kFftSize> hann_{};
    int writePos_ = 0;
    int hopCount_ = 0;
    std::array<float, 3> bands_{0.0f, 0.0f, 0.0f};
};

} // namespace rona::media
