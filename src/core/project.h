#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace rona::core {

struct Composition;
struct ProjectResult {
    bool ok = false;
    std::string error;
};

/// Per-clip thumbnail images (PNG bytes), keyed by clip id. They are stored inside the
/// project package so a saved grid looks the same when it is opened again.
using ThumbnailMap = std::map<uint64_t, std::vector<uint8_t>>;

/// Writes `comp` as a `.syntetika` project: a ZIP with `.package/manifest.json`,
/// `visuals/composition.json`, and copies of referenced media under `visuals/media/`.
/// When `thumbnails` is given, each image is stored as `thumbnails/<clip id>.png`.
ProjectResult saveProject(const std::string& path, const Composition& comp,
                          const ThumbnailMap* thumbnails = nullptr);

/// Reads a `.syntetika` project into `comp`. Media is extracted to the cache folder and
/// the clip paths are rewritten to point at it. Thumbnails are read into `thumbnails`
/// when it is not null.
ProjectResult loadProject(const std::string& path, Composition& comp,
                          ThumbnailMap* thumbnails = nullptr);

} // namespace rona::core
