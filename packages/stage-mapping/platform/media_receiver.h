#pragma once

#include <memory>
#include <string>

#include "stage_mapping/types.h"

namespace rona::stage {

/// Real media source receiver: images via Qt image loader, video via FFmpeg libs.
class MediaReceiver {
public:
    explicit MediaReceiver(const std::string& path);
    ~MediaReceiver();
    MediaReceiver(const MediaReceiver&) = delete;
    MediaReceiver& operator=(const MediaReceiver&) = delete;

    /// Returns true when a new frame is ready (still images only once; video per frame).
    bool receive(Image& out, uint64_t nowMs);
    /// True while the source is usable (for keeping still images Live between ticks).
    bool active() const;
    bool isImage() const { return isImage_; }
    void close();
    const std::string& status() const { return status_; }

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::string path_;
    std::string status_;
    bool isImage_ = false;
    bool imageLoaded_ = false;
};

} // namespace rona::stage
