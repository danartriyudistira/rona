#pragma once

#include <nlohmann/json.hpp>

namespace rona::nodes {

/// Evaluates the utility `timer` node in the visual/audio clock.
float evaluateTimerValue(double time, double beat, const nlohmann::json& params);

/// Evaluates the utility `math_op` node. Unwired inputs fall back to the node's A/B params.
float evaluateMathOp(const nlohmann::json& params, bool hasA, float a, bool hasB, float b);

} // namespace rona::nodes
