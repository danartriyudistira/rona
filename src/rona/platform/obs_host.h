#pragma once

namespace rona {

/// Owns the libobs lifecycle: startup, video/audio reset, module loading, shutdown.
///
/// Everything OBS-related must go through here so the rest of the app never sees raw
/// libobs initialisation order. Safe to construct without OBS; start() then returns false.
class ObsHost {
public:
    ObsHost() = default;
    ~ObsHost();

    ObsHost(const ObsHost&) = delete;
    ObsHost& operator=(const ObsHost&) = delete;

    /// Starts libobs at 1080p60 D3D11 and 48 kHz stereo. Returns false on failure and
    /// leaves the host stopped.
    bool start();

    /// Stops libobs. Idempotent.
    void stop();

    bool running() const { return running_; }

    /// True if a source with this id is registered, e.g. "dshow_input". Used by the
    /// smoke test to prove a module actually loaded.
    static bool hasSource(const char* id);

    /// macOS: obs-browser drives CEF's message loop through Qt's main-thread event
    /// dispatcher (ENABLE_BROWSER_QT_LOOP). Composition sources are created lazily on the
    /// OBS video thread, so CEF must be initialized on the Qt main thread before the first
    /// browser_source is created; otherwise no renderer process is spawned. Safe to call
    /// repeatedly from any thread.
    static void ensureBrowserReady();

private:
    bool running_ = false;
};

} // namespace rona
