#pragma once

#include <cstdint>
#include <string>

namespace rona::media {

/// Lightweight container/codec probe for Batch Optimize Media (no frame decode).
struct FootageInfo {
    bool ok = false;
    std::string error;
    std::string codec;
    std::string pixelFormat;
    bool hasVideo = false;
    bool hasAudio = false;
    bool hasAlpha = false;
    int width = 0;
    int height = 0;
    double fps = 0.0;
    double durationSecs = 0.0;
    int64_t bitrate = 0;
    uint64_t sizeBytes = 0;
    std::string audioCodec;
    int sampleRate = 0;
    int channels = 0;
};

FootageInfo probeFootage(const std::string& path);

} // namespace rona::media
