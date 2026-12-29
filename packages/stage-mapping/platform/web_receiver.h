#pragma once

#include <memory>
#include <string>

#include "stage_mapping/types.h"

namespace rona::stage {

/// Real Web source receiver: polls HTTP(S) image/snapshot URLs and parses MJPEG
/// (multipart/x-mixed-replace) streams into frames using Qt Network.
class WebReceiver {
public:
    explicit WebReceiver(const std::string& url);
    ~WebReceiver();
    WebReceiver(const WebReceiver&) = delete;
    WebReceiver& operator=(const WebReceiver&) = delete;

    /// Returns true when a new image frame arrived.
    bool receive(Image& out, uint64_t nowMs);
    bool active() const;
    void close();
    const std::string& status() const { return status_; }

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::string url_;
    std::string status_;
};

} // namespace rona::stage
