#pragma once

#include <cstdint>
#include <vector>

#include "core/model.h"

#if defined(RONA_HAVE_OBS)
#include <graphics/graphics.h>
#endif

typedef struct obs_source obs_source_t;

namespace rona::render {

/// Registers the "rona_fx" OBS filter source (GPU shader effects). Called once at module
/// load, next to the other native sources.
void registerEffectFilter();

/// Makes the OBS source render exactly `effects`, in order. Filters are created, updated or
/// removed only when the chain changes; the check is O(effects) per frame.
void syncClipEffects(obs_source_t* source, const std::vector<core::Effect>& effects);

#if defined(RONA_HAVE_OBS)
/// Runs a chain of effects over `input` into two scratch render targets and returns the
/// final texture. Used for composition effects, where there is no OBS source to attach a
/// filter to. Disabled effects are skipped; the targets are created on first use.
gs_texture_t* applyEffectChain(gs_texrender_t** targets, gs_texture_t* input,
                               const std::vector<core::Effect>& effects, uint32_t width,
                               uint32_t height);
#endif

} // namespace rona::render
