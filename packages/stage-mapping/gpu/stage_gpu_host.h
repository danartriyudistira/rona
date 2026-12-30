#pragma once

#include <string>

namespace rona::stage {

/// Owns the libobs runtime entry point for the Stage Mapping GPU pipeline.
///
/// Inside RONA, ObsHost is already running and this simply reuses it. For the standalone
/// executable it starts the same ObsHost/adapter used by RONA, so both hosts render through
/// the same libobs graphics pipeline.
class StageGpuHost {
public:
    static bool running();
    /// Ensures libobs is initialised. Returns false with a message when the build has no
    /// libobs runtime or startup failed (callers fall back to the CPU compositor).
    static bool ensureStarted(std::string* error = nullptr);
    /// Stops libobs only if this process started it for Stage Mapping (standalone).
    static void shutdownIfOwned();
};

} // namespace rona::stage
