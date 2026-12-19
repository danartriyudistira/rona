#pragma once

#include <mutex>
#include <string>

struct gs_texture;
using gs_texture_t = struct gs_texture;

namespace rona::platform {

/// Optional Spout2 output for the final Composition frame.
///
/// All Spout/DirectX calls happen on the render thread inside send(). The UI thread only
/// updates the requested state through configure()/stop() and reads status(), so the normal
/// preview/OBS/OutputWindow path is untouched whether Spout is built in or not.
class SpoutSender {
public:
    struct Status {
        bool supported = false; // Rona was built with the external Spout2 SDK
        bool enabled = false;   // requested in Preferences
        bool active = false;    // sender is open and frames are published
        std::string name;       // sender name currently in use
        std::string error;      // last failure, empty when healthy
        int width = 0;
        int height = 0;
        unsigned long long frames = 0;
    };

    static SpoutSender& instance();

    /// True when compiled with RONA_HAVE_SPOUT. Does not touch DirectX.
    static bool supported();

    /// Requested state, safe from any thread. The sender is opened or reopened lazily on
    /// the next send() call so DirectX stays on the render thread.
    void configure(bool enabled, const std::string& name);

    /// Render thread: publish the composition texture. Returns false when Spout is
    /// disabled or unavailable; never throws and never affects normal rendering.
    bool send(gs_texture_t* texture, int width, int height);

    /// Disable and release on the next send(); safe from the UI thread.
    void stop();

    Status status() const;

private:
    SpoutSender() = default;
    ~SpoutSender();
    SpoutSender(const SpoutSender&) = delete;
    SpoutSender& operator=(const SpoutSender&) = delete;

    void closeLocked();
    struct Impl;

    mutable std::mutex mutex_;
    bool enabled_ = false;
    std::string requestedName_ = "Rona Output";
    std::string lastError_;
    Impl* impl_ = nullptr;
};

} // namespace rona::platform
