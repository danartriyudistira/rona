#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace rona::core {

/// One downloadable platform artifact for an add-on (ZIP / TAR.GZ archive).
struct AddonAsset {
    std::string file;
    std::string url;
    std::string sha256;
    int64_t size = 0;
};

/// Catalog entry shown in Preferences > Add-ons (Blender-style in-app installer).
struct AddonEntry {
    std::string id;
    std::string name;
    std::string version;
    std::string author;
    std::string kind = "addon-archive";
    std::string description;
    std::string homepage;
    std::string license;
    /// Platform key -> archive artifact. Keys: windows-x64, macos-arm64, macos-x64,
    /// macos (generic), linux-x64 (and optional *-fallback aliases).
    std::map<std::string, AddonAsset> assets;
};

struct AddonCatalog {
    int schemaVersion = 1;
    std::string updatedAt;
    std::vector<AddonEntry> addons;
};

/// Host platform key used by selectAddonAsset (e.g. "windows-x64", "macos-arm64").
std::string currentAddonPlatform();

/// Picks the artifact for `platform` with sensible generic fallbacks (macos-arm64 ->
/// macos -> first available on that OS family; windows-arm64 -> windows-x64; etc.).
/// Returns nullptr when the entry has no artifact for the platform.
const AddonAsset* selectAddonAsset(const AddonEntry& entry, const std::string& platform);

/// Archive type inferred from the asset file name: "zip" or "tar.gz".
std::string addonArchiveKind(const AddonAsset& asset);

/// Parses catalog JSON; returns an empty catalog and fills `error` on failure.
AddonCatalog parseAddonCatalogJson(const std::string& json, std::string* error = nullptr);
AddonCatalog loadAddonCatalogFile(const std::string& path, std::string* error = nullptr);

} // namespace rona::core
