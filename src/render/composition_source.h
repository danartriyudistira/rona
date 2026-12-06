#pragma once

#include <cstdint>
#include <string>

namespace rona::render {

/// Registers Rona's own libobs source types. Call once, after ObsHost::start().
void registerSources();

/// Returns the live OBS source for `clipId` with an added reference, or nullptr when the
/// clip has no source yet (not triggered). The caller must release it with
/// obs_source_release. Pass preview=true to get the preview monitor's instance.
void* acquireSource(uint64_t clipId, bool preview = false);

/// Registers a keyframe-dense proxy for a clip and switches any live source to it.
void setProxy(uint64_t clipId, const std::string& path);

/// Drops every registered proxy (used before a project replaces all clips).
void clearProxies();

} // namespace rona::render
