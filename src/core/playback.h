#pragma once

#include <cstddef>
#include <optional>
#include <vector>

#include "core/types.h"

namespace rona::core {

/// The beat at which a quantised launch fires: the next beat or bar boundary after
/// `beat`. Returns `beat` when quantisation is off.
double next_launch_beat(double beat, LaunchQuantise quantise, double beats_per_bar = 4.0);

/// The column Autopilot picks after the clip in `current` finishes. `has_clip[c]` says
/// whether column c is occupied. Returns nullopt for Off or when the layer is empty.
/// `random01` (0..1) selects among the occupied columns for Autopilot::Random.
std::optional<size_t> autopilot_column(const std::vector<bool>& has_clip, size_t current,
                                       Autopilot mode, double random01 = 0.5);

} // namespace rona::core
