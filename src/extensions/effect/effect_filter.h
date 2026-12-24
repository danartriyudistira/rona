#pragma once

#include <cstdint>
#include <vector>

#include "rona/domain/model.h"

#if defined(RONA_HAVE_OBS)
#include <graphics/graphics.h>
#endif

typedef struct obs_source obs_source_t;

namespace rona::render {

/// Registers the "rona_fx" OBS filter source (GPU shader effects). Called once at module
/// load, next to the other native sources.
void registerEffectFilter();

/// Makes the OBS source render exactly `effects`, in order, as OBS source filters. Used for
/// clip effects positioned BEFORE the clip transform (image -> effect -> transform): OBS
/// applies source filters before the scene-item transform. Filters are created, updated or
/// removed only when the chain changes; the check is O(effects) per frame.
void syncClipEffects(obs_source_t* source, const core::Effect* effects, size_t count);
void syncClipEffects(obs_source_t* source, const std::vector<core::Effect>& effects);

/// Drops the cached filter-chain signature for a source before it is destroyed, so a new
/// source allocated at the same address is always synced from scratch.
void forgetClipEffects(obs_source_t* source);

#if defined(RONA_HAVE_OBS)
/// Runs a chain of effects over `input` into two scratch render targets and returns the
/// final texture. Used for composition effects, where there is no OBS source to attach a
/// filter to. Disabled effects are skipped; the targets are created on first use.
gs_texture_t* applyEffectChain(gs_texrender_t** targets, gs_texture_t* input,
                               const std::vector<core::Effect>& effects, uint32_t width,
                               uint32_t height);

/// Drop-shadow specialisation for a normal-blend layer: blurs the shadow and composites the
/// finished layer over `base` in one full-canvas pass. `target` receives opaque RGBA.
bool applyDropShadowOverAccum(gs_texrender_t* target, gs_texture_t* base, gs_texture_t* source,
                              const core::Effect& effect, uint32_t width, uint32_t height);
#endif

} // namespace rona::render
