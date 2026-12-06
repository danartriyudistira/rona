#pragma once

#include <cstdint>

namespace rona::render {

/// Registers Rona's own libobs source types. Call once, after ObsHost::start().
void registerSources();

/// Returns the live OBS source for `clipId` with an added reference, or nullptr when the
/// clip has no source yet (not triggered). The caller must release it with
/// obs_source_release.
void* acquireSource(uint64_t clipId);

} // namespace rona::render
