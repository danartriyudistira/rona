#pragma once

#include <string>

namespace rona::core {

struct Composition;
struct ProjectResult {
    bool ok = false;
    std::string error;
};

/// Writes `comp` as a `.syntetika` project: a ZIP with `.package/manifest.json`,
/// `visuals/composition.json`, and copies of referenced media under `visuals/media/`.
ProjectResult saveProject(const std::string& path, const Composition& comp);

/// Reads a `.syntetika` project into `comp`. Media is extracted to the cache folder and
/// the clip paths are rewritten to point at it.
ProjectResult loadProject(const std::string& path, Composition& comp);

} // namespace rona::core
