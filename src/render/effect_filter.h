#pragma once

#include <vector>

#include "core/model.h"

typedef struct obs_source obs_source_t;

namespace rona::render {

/// Registers the "rona_fx" OBS filter source (GPU shader effects). Called once at module
/// load, next to the other native sources.
void registerEffectFilter();

/// Makes the OBS source render exactly `effects`, in order. Filters are created, updated or
/// removed only when the chain changes; the check is O(effects) per frame.
void syncClipEffects(obs_source_t* source, const std::vector<core::Effect>& effects);

} // namespace rona::render
