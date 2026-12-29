#pragma once

#include "rona/domain/placement_runtime.h"

namespace rona::render {

/// Registers the built-in ClipLane providers that can drive existing engine state from
/// PlacementRuntimeService transport events. Providers are keyed by the provider names
/// emitted by ClipRuntimePlan::lanes; new modules register their own providers through the
/// same ClipLaneRegistry without touching the Timeline panel or host.
/// Returns the number of providers registered.
int registerBuiltinTimelineLanes(core::ClipLaneRegistry& registry);

} // namespace rona::render
