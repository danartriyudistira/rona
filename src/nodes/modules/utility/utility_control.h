#pragma once

#include <array>

#include <nlohmann/json.hpp>

namespace rona::nodes {

/// Evaluates the utility `timer` node in the visual/audio clock.
float evaluateTimerValue(double time, double beat, const nlohmann::json& params);

/// Evaluates the utility `math_op` node. Unwired inputs fall back to the node's A/B params.
float evaluateMathOp(const nlohmann::json& params, bool hasA, float a, bool hasB, float b);

/// Evaluates the animated 0..1 `time_slider` utility node from the visual/song clock.
float evaluateTimeSliderValue(double time, double beat, const nlohmann::json& params);

/// State for the `fft_audio` utility node (smoothing + trigger envelope).
struct FftAudioState {
    float smoothed = 0.0f;
    float pulse = 0.0f;
    float prev = 0.0f;
    double lastTime = -1.0;
};

/// Evaluates the `fft_audio` utility node from Low/Mid/High bands (0..1). `respond` selects
/// direct level following, trigger pulse with decay, or gate; output is clamped 0..1.
float evaluateFftAudioValue(const std::array<float, 3>& bands, const nlohmann::json& params,
                            double time, FftAudioState& state);

} // namespace rona::nodes
