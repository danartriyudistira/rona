#include "stage_gpu_host.h"

#include <memory>
#include <mutex>

#include "rona/platform/obs_host.h"

#if defined(RONA_HAVE_OBS)
#include <obs.h>
#endif

namespace rona::stage {
namespace {

struct HostState {
    std::mutex mutex;
    std::unique_ptr<rona::ObsHost> host;
    bool owned = false;
};

HostState& hostState() {
    static HostState state;
    return state;
}

} // namespace

bool StageGpuHost::running() {
#if defined(RONA_HAVE_OBS)
    return obs_initialized();
#else
    return false;
#endif
}

bool StageGpuHost::ensureStarted(std::string* error) {
    HostState& state = hostState();
    std::lock_guard<std::mutex> lock(state.mutex);
#if !defined(RONA_HAVE_OBS)
    if (error) *error = "GPU pipeline is not available in this build";
    return false;
#else
    if (obs_initialized()) return true;
    if (state.host) return false;
    auto host = std::make_unique<rona::ObsHost>();
    if (!host->start()) {
        if (error) *error = "GPU pipeline failed to start (graphics runtime not staged?)";
        return false;
    }
    state.host = std::move(host);
    state.owned = true;
    return true;
#endif
}

void StageGpuHost::shutdownIfOwned() {
    HostState& state = hostState();
    std::lock_guard<std::mutex> lock(state.mutex);
    if (!state.owned || !state.host) return;
#if defined(RONA_HAVE_OBS)
    state.host->stop();
#endif
    state.host.reset();
    state.owned = false;
}

} // namespace rona::stage
