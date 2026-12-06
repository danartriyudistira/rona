#pragma once

#include <cstdint>
#include <functional>
#include <string>

namespace rona::media {

/// Builds a keyframe-dense H.264 proxy for a media file, in the background, using the
/// ffmpeg.exe shipped next to Rona. libobs' ffmpeg source can only seek to keyframes, so
/// proxies with a keyframe every 250 ms make In/Out trim much more precise.
///
/// Callback runs on a worker thread. `proxyPath` is empty when the build failed.
void ensureProxy(uint64_t clipId, const std::string& source, const std::string& cacheDir,
                 std::function<void(uint64_t, std::string)> callback);

/// Path a proxy would use for this source (independent of whether it exists yet).
std::string proxyPathFor(const std::string& source, const std::string& cacheDir);

} // namespace rona::media
