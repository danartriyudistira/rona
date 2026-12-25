#pragma once

#include <array>
#include <cstdint>
#include <memory>

namespace rona::media {

/// Lock-free master-bus spectrum tap for visual spectrum analyzers.
///
/// The audio thread pushes the stereo master mix here once per block. A PFFFT 4096-point
/// Hann-windowed transform runs only when a 1024-sample hop completes (~23 Hz at 48 kHz)
/// and publishes 120 log-spaced band levels in dBFS (-120..0). Readers (video/OBS thread)
/// only load atomics: no locks, no allocations, no Qt/OBS dependencies.
class SpectrumTap {
public:
    static constexpr int kFftSize = 4096;
    static constexpr int kHopSize = 1024;
    static constexpr int kBandCount = 120;
    static constexpr float kMinHz = 20.0f;
    static constexpr float kMaxHz = 20000.0f;

    static SpectrumTap& instance();

    /// Feed planar stereo samples from the audio thread. `right` may be null for mono.
    void pushStereoPlanar(const float* left, const float* right, int frames);
    /// Feed digital silence while the engine is idle so visualizers decay to the floor.
    void pushSilence(int frames);
    /// Clear the rolling window and mark the snapshot invalid until new audio arrives.
    void reset();

    /// Copies the newest dBFS per-band snapshot. Returns false when no fresh audio block
    /// has been published recently (idle/stopped engine or Node Editor preview only), so
    /// callers can fall back to a lightweight synthetic preview.
    bool latest(std::array<float, kBandCount>& bandDb, uint64_t* serial = nullptr) const;

    SpectrumTap(const SpectrumTap&) = delete;
    SpectrumTap& operator=(const SpectrumTap&) = delete;

private:
    SpectrumTap();
    ~SpectrumTap();

    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace rona::media
