#include "nodes/modules/utility/utility_control.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace rona::nodes {
namespace {

float jsonNumber(const nlohmann::json& params, const char* key, float fallback) {
    if (!params.is_object()) return fallback;
    const auto it = params.find(key);
    return it != params.end() && it->is_number() ? it->get<float>() : fallback;
}

std::string jsonText(const nlohmann::json& params, const char* key, const char* fallback) {
    if (!params.is_object()) return fallback;
    const auto it = params.find(key);
    return it != params.end() && it->is_string() ? it->get<std::string>()
                                                 : std::string(fallback);
}

} // namespace

float evaluateTimerValue(double time, double beat, const nlohmann::json& params) {
    const std::string mode = jsonText(params, "mode", "seconds");
    const double speed = static_cast<double>(jsonNumber(params, "speed", 1.0f));
    const double offset = static_cast<double>(jsonNumber(params, "offset", 0.0f));
    double value = 0.0;
    if (mode == "beats") {
        value = beat * speed + offset;
    } else if (mode == "pingpong") {
        const double length =
            std::max(0.05, static_cast<double>(jsonNumber(params, "length", 4.0f)));
        double phase = std::fmod(time * speed + offset, length * 2.0);
        if (phase < 0.0) phase += length * 2.0;
        value = phase <= length ? phase : (length * 2.0 - phase);
    } else {
        value = time * speed + offset;
    }
    return static_cast<float>(value);
}

float evaluateMathOp(const nlohmann::json& params, bool hasA, float a, bool hasB, float b) {
    if (!hasA) a = jsonNumber(params, "a", 0.0f);
    if (!hasB) b = jsonNumber(params, "b", 1.0f);
    const std::string op = jsonText(params, "op", "add");
    float r = 0.0f;
    if (op == "subtract") r = a - b;
    else if (op == "multiply") r = a * b;
    else if (op == "divide") r = std::fabs(b) > 1e-6f ? a / b : 0.0f;
    else if (op == "pow") r = std::pow(std::max(0.0f, a), b);
    else if (op == "min") r = std::min(a, b);
    else if (op == "max") r = std::max(a, b);
    else if (op == "sin") r = std::sin(a);
    else if (op == "cos") r = std::cos(a);
    else if (op == "abs") r = std::fabs(a);
    else if (op == "fract") r = a - std::floor(a);
    else if (op == "floor") r = std::floor(a);
    else if (op == "sqrt") r = std::sqrt(std::max(0.0f, a));
    else if (op == "negate") r = -a;
    else if (op == "lerp") {
        const float t = std::clamp(jsonNumber(params, "scale", 1.0f), 0.0f, 1.0f);
        return (a + (b - a) * t) + jsonNumber(params, "bias", 0.0f);
    } else if (op == "clamp") {
        const float bound = std::fabs(b);
        r = std::clamp(a, -bound, bound);
    } else {
        r = a + b;
    }
    return r * jsonNumber(params, "scale", 1.0f) + jsonNumber(params, "bias", 0.0f);
}

float evaluateTimeSliderValue(double time, double beat, const nlohmann::json& params) {
    const std::string sync = jsonText(params, "sync", "beats");
    const std::string wave = jsonText(params, "wave", "pingpong");
    double period = 4.0;
    double clock = beat;
    if (sync == "seconds") {
        period = std::max(0.05, static_cast<double>(jsonNumber(params, "seconds", 4.0f)));
        clock = time;
    } else {
        period = std::max(0.25, static_cast<double>(jsonNumber(params, "beats", 4.0f)));
        clock = beat;
    }
    double phase = clock / period + static_cast<double>(jsonNumber(params, "phase", 0.0f));
    phase -= std::floor(phase);
    double w = 0.0;
    if (wave == "ramp") {
        w = phase;
    } else if (wave == "sine") {
        w = 0.5 + 0.5 * std::sin(phase * 2.0 * 3.14159265358979323846);
    } else if (wave == "square") {
        w = phase < 0.5 ? 1.0 : 0.0;
    } else { // pingpong
        w = phase < 0.5 ? phase * 2.0 : (1.0 - phase) * 2.0;
    }
    double lo = std::clamp(static_cast<double>(jsonNumber(params, "min", 0.0f)), 0.0, 1.0);
    double hi = std::clamp(static_cast<double>(jsonNumber(params, "max", 1.0f)), 0.0, 1.0);
    if (hi < lo) std::swap(lo, hi);
    return static_cast<float>(std::clamp(lo + (hi - lo) * std::clamp(w, 0.0, 1.0), 0.0, 1.0));
}

float evaluateFftAudioValue(const std::array<float, 3>& bands, const nlohmann::json& params,
                            double time, FftAudioState& state) {
    double dt = state.lastTime >= 0.0 ? time - state.lastTime : (1.0 / 60.0);
    if (!std::isfinite(dt) || dt <= 0.0) dt = 1.0 / 60.0;
    dt = std::clamp(dt, 1.0 / 240.0, 0.25);
    state.lastTime = time;

    const std::string bandName = jsonText(params, "band", "low");
    float raw = 0.0f;
    if (bandName == "mid") {
        raw = bands[1];
    } else if (bandName == "high") {
        raw = bands[2];
    } else if (bandName == "full") {
        raw = std::max({bands[0], bands[1], bands[2]});
    } else {
        raw = bands[0];
    }
    const float gain = std::clamp(jsonNumber(params, "gain", 1.5f), 0.0f, 4.0f);
    raw = std::clamp(raw * gain, 0.0f, 1.0f);

    const std::string respond = jsonText(params, "respond", "direct");
    const double attack =
        std::max(0.001, static_cast<double>(jsonNumber(params, "attack", 0.02f)));
    const double decay =
        std::max(0.01, static_cast<double>(jsonNumber(params, "decay", 0.25f)));
    const float threshold =
        std::clamp(jsonNumber(params, "threshold", 0.25f), 0.0f, 1.0f);

    if (respond == "trigger") {
        const bool rising =
            raw >= threshold && (state.prev < threshold || raw > state.prev + 0.08f);
        if (rising) {
            state.pulse = 1.0f;
        } else {
            state.pulse *= static_cast<float>(std::exp(-dt / decay));
        }
        state.prev = raw;
        state.smoothed = raw;
        return std::clamp(state.pulse, 0.0f, 1.0f);
    }
    if (respond == "gate") {
        state.prev = raw;
        state.smoothed = raw;
        state.pulse = raw >= threshold ? 1.0f : 0.0f;
        return state.pulse;
    }
    // Direct follow: fast attack, configurable release/decay so the value is smooth but
    // visibly tracks the FFT band.
    const double coeff =
        raw > state.smoothed ? 1.0 - std::exp(-dt / attack) : 1.0 - std::exp(-dt / decay);
    state.smoothed += (raw - state.smoothed) * static_cast<float>(coeff);
    state.prev = raw;
    state.pulse = state.smoothed;
    return std::clamp(state.smoothed, 0.0f, 1.0f);
}

} // namespace rona::nodes
