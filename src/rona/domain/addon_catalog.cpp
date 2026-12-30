#include "rona/domain/addon_catalog.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

#include <nlohmann/json.hpp>

namespace rona::core {
namespace {

std::string lowerCopy(std::string text) {
    for (char& c : text)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

std::string jsonString(const nlohmann::json& object, const char* key,
                       const std::string& fallback = {}) {
    if (!object.is_object()) return fallback;
    const auto it = object.find(key);
    return it != object.end() && it->is_string() ? it->get<std::string>() : fallback;
}

} // namespace

std::string currentAddonPlatform() {
#if defined(_WIN32)
#if defined(_M_ARM64)
    return "windows-arm64";
#else
    return "windows-x64";
#endif
#elif defined(__APPLE__)
#if defined(__aarch64__) || defined(__arm64__)
    return "macos-arm64";
#else
    return "macos-x64";
#endif
#elif defined(__linux__)
    return "linux-x64";
#else
    return "unknown";
#endif
}

const AddonAsset* selectAddonAsset(const AddonEntry& entry, const std::string& platform) {
    if (entry.assets.empty()) return nullptr;
    const std::string key = lowerCopy(platform);
    auto find = [&](const std::string& candidate) -> const AddonAsset* {
        const auto it = entry.assets.find(candidate);
        return it != entry.assets.end() ? &it->second : nullptr;
    };
    if (const AddonAsset* exact = find(key)) return exact;
    // Generic fallbacks: macOS arm64/x64 -> macos, windows-arm64 -> windows-x64, etc.
    if (key.rfind("macos", 0) == 0) {
        if (const AddonAsset* generic = find("macos")) return generic;
        for (const auto& [name, asset] : entry.assets)
            if (lowerCopy(name).rfind("macos", 0) == 0) return &asset;
    } else if (key.rfind("windows", 0) == 0) {
        if (const AddonAsset* generic = find("windows-x64")) return generic;
        for (const auto& [name, asset] : entry.assets)
            if (lowerCopy(name).rfind("windows", 0) == 0) return &asset;
    } else if (key.rfind("linux", 0) == 0) {
        if (const AddonAsset* generic = find("linux-x64")) return generic;
        for (const auto& [name, asset] : entry.assets)
            if (lowerCopy(name).rfind("linux", 0) == 0) return &asset;
    }
    return nullptr;
}

std::string addonArchiveKind(const AddonAsset& asset) {
    const std::string file = lowerCopy(asset.file);
    if (file.size() >= 7 && file.compare(file.size() - 7, 7, ".tar.gz") == 0)
        return "tar.gz";
    if (file.size() >= 4 && file.compare(file.size() - 4, 4, ".tgz") == 0)
        return "tar.gz";
    return "zip";
}

AddonCatalog parseAddonCatalogJson(const std::string& jsonText, std::string* error) {
    AddonCatalog catalog;
    if (error) error->clear();
    nlohmann::json root;
    try {
        root = nlohmann::json::parse(jsonText);
    } catch (const std::exception& ex) {
        if (error) *error = std::string("catalog JSON tidak valid: ") + ex.what();
        return {};
    }
    if (!root.is_object()) {
        if (error) *error = "catalog JSON harus berupa object";
        return {};
    }
    catalog.schemaVersion = root.value("schemaVersion", 1);
    catalog.updatedAt = jsonString(root, "updatedAt");
    const auto addonsIt = root.find("addons");
    if (addonsIt == root.end() || !addonsIt->is_array()) {
        if (error) *error = "catalog tidak memiliki array addons";
        return {};
    }
    for (const auto& item : *addonsIt) {
        if (!item.is_object()) continue;
        AddonEntry entry;
        entry.id = jsonString(item, "id");
        entry.name = jsonString(item, "name");
        entry.version = jsonString(item, "version");
        entry.author = jsonString(item, "author");
        entry.kind = jsonString(item, "kind", "addon-archive");
        entry.description = jsonString(item, "description");
        entry.homepage = jsonString(item, "homepage");
        entry.license = jsonString(item, "license");
        if (entry.id.empty() || entry.name.empty()) continue;
        const auto assetsIt = item.find("assets");
        if (assetsIt != item.end() && assetsIt->is_object()) {
            for (const auto& [platform, assetJson] : assetsIt->items()) {
                if (!assetJson.is_object()) continue;
                AddonAsset asset;
                asset.file = jsonString(assetJson, "file");
                asset.url = jsonString(assetJson, "url");
                asset.sha256 = lowerCopy(jsonString(assetJson, "sha256"));
                asset.size = assetJson.value("size", static_cast<int64_t>(0));
                if (asset.file.empty() || asset.url.empty()) continue;
                if (asset.file.rfind("https://", 0) != 0 && asset.file.rfind("http://", 0) != 0 &&
                    asset.url.rfind("https://", 0) != 0 &&
                    asset.url.rfind("http://", 0) != 0) {
                    // Allow local test file URLs (file://) as well, nothing else.
                    if (asset.url.rfind("file://", 0) != 0) continue;
                }
                entry.assets[lowerCopy(platform)] = std::move(asset);
            }
        }
        if (entry.assets.empty()) continue;
        catalog.addons.push_back(std::move(entry));
    }
    return catalog;
}

AddonCatalog loadAddonCatalogFile(const std::string& path, std::string* error) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        if (error) *error = "catalog add-on tidak ditemukan: " + path;
        return {};
    }
    std::ostringstream buffer;
    buffer << input.rdbuf();
    return parseAddonCatalogJson(buffer.str(), error);
}

} // namespace rona::core
