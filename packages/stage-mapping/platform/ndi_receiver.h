#pragma once

#include <memory>
#include <string>
#include <vector>

#include "stage_mapping/types.h"

namespace rona::stage {

/// NDI receiver. The NDI runtime DLL (Processing.NDI.Lib.x64.dll) is loaded dynamically
/// from PATH/common install locations; the SDK is not vendored into the repo. When the
/// runtime is unavailable, sources remain disconnected and the UI can fall back to a
/// shared-memory bridge channel (`shm:<name>`).
class NdiReceiver {
public:
    explicit NdiReceiver(const std::string& sourceName);
    ~NdiReceiver();
    NdiReceiver(const NdiReceiver&) = delete;
    NdiReceiver& operator=(const NdiReceiver&) = delete;

    static bool runtimeAvailable();
    static std::vector<std::string> enumerateSources();

    /// Returns true when a new video frame was received.
    bool receive(Image& out);
    bool active() const;
    void close();
    const std::string& status() const { return status_; }

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::string sourceName_;
    std::string status_;
};

} // namespace rona::stage
