#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace rona::render {

/// Lock-free real-time telemetry published at ~47 Hz by the 48 kHz audio synthesis thread
/// and consumed at 0 cost by `renderVisual()` on the OBS video thread.
struct LiveAudioTelemetry {
    static constexpr size_t kMaxNodes = 256;
    static constexpr size_t kWaveSamples = 64;

    std::atomic<uint64_t> version{0};
    std::atomic<float> masterRms{0.0f};
    std::atomic<float> masterPeak{0.0f};
    std::array<std::atomic<float>, kMaxNodes> nodeMod{};
    std::array<std::atomic<float>, kWaveSamples> waveLeft{};
    std::array<std::atomic<float>, kWaveSamples> waveRight{};
};

} // namespace rona::render
