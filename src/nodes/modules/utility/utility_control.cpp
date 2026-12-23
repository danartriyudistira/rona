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

} // namespace rona::nodes
