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

/// One media asset referenced by a project. Paths in `Composition` may point at either a
/// packed archive entry (extracted to the cache on load) or an external file on disk.
struct MediaResourceInfo {
    /// Logical/original path recorded in the manifest. For old archives (no manifest
    /// resource table) this is the relative entry name inside visuals/media/.
    std::string originalPath;
    /// Actual filesystem path usable in this session: cache extraction path for packed
    /// media, or the external path for referenced media.
    std::string resolvedPath;
    /// Archive entry (visuals/media/...) when packed; empty when external/missing.
    std::string packedEntry;
    uint64_t size = 0;
    bool packed = false;
    bool missing = false;
};

/// Media state of a project as read from the manifest / passed between save calls.
struct ProjectMediaInfo {
    std::string mediaMode = "reference"; ///< "reference" (default) or "packed"
    std::vector<MediaResourceInfo> resources;
};

/// Options for saveProject. By default projects stay lightweight: only resources already
/// marked packed in `previousMedia` are embedded. `autoPack` emulates Blender's
/// "Automatically Pack Resources" and packs every referenced external file on save.
struct ProjectSaveOptions {
    bool autoPack = false;
    /// Additional paths to pack on this save (used by Pack Selected). Matched against the
    /// current composition path, resolvedPath, or originalPath.
    std::vector<std::string> packPaths;
};

struct ProjectArchiveEntry {
    std::string name;
    uint64_t size = 0;
};

/// Writes `comp` as a `.rona` project (ZIP with `.package/manifest.json`,
/// `visuals/composition.json`, optional packed media under `visuals/media/`, and optional
/// clip thumbnails under `thumbnails/<clip id>.png`).
///
/// Reference media is NOT copied; only resources marked packed (or covered by
/// `options.autoPack` / `options.packPaths`) are embedded. `previousMedia` supplies the
/// packed flags/original paths of an already-loaded project, and `outMedia` receives the
/// updated media table written to the manifest.
ProjectResult saveProject(const std::string& path, const Composition& comp,
                          const ThumbnailMap* thumbnails = nullptr,
                          const ProjectSaveOptions* options = nullptr,
                          const ProjectMediaInfo* previousMedia = nullptr,
                          ProjectMediaInfo* outMedia = nullptr);

/// Reads a `.rona` project into `comp`. Packed entries are extracted to the cache folder
/// and rewritten to point there; reference media keeps its external path (relative paths
/// are resolved against the project directory). `outMedia` receives the resource table.
ProjectResult loadProject(const std::string& path, Composition& comp,
                          ThumbnailMap* thumbnails = nullptr,
                          ProjectMediaInfo* outMedia = nullptr);

/// Scans every media reference in `comp` and returns resource entries, preserving packed
/// state/original paths when matched by `existing`.
std::vector<MediaResourceInfo> scanCompositionMedia(const Composition& comp,
                                                    const ProjectMediaInfo* existing = nullptr);

/// Rewrites every recognized media path inside `comp` in place (clip sources, ClipGraph
/// node parameters/data, HTML pages, SVG paths). Used by Pack/Unpack/Relink.
void rewriteCompositionMediaPaths(Composition& comp,
                                  const std::map<std::string, std::string>& mapping);

/// Lists archive entries (name + uncompressed size) for cleanup/reporting.
bool listProjectArchive(const std::string& path, std::vector<ProjectArchiveEntry>& entries);

} // namespace rona::core
