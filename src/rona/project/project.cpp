#include "rona/project/project.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <random>
#include <set>
#include <cctype>
#include <string>
#include <vector>

#include <miniz.h>
#include <nlohmann/json.hpp>

#include "rona/domain/clip_index.h"
#include "rona/domain/model.h"
#include "rona/domain/timeline.h"
#include "rona/platform/atomic_file.h"

namespace rona::core {
namespace {

using json = nlohmann::json;
namespace fs = std::filesystem;

constexpr const char* kManifest = ".package/manifest.json";
constexpr const char* kComposition = "visuals/composition.json";
constexpr const char* kMediaPrefix = "visuals/media/";
constexpr const char* kThumbPrefix = "thumbnails/";

std::string isoNow() {
    std::time_t now = std::time(nullptr);
    std::tm tm{};
#if defined(_WIN32)
    gmtime_s(&tm, &now);
#else
    gmtime_r(&now, &tm);
#endif
    char buf[32]{};
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tm);
    return buf;
}

std::string randomId() {
    std::random_device rd;
    std::mt19937_64 gen(rd());
    std::uniform_int_distribution<uint64_t> dist;
    char buf[33]{};
    std::snprintf(buf, sizeof(buf), "%016llx%016llx",
                  static_cast<unsigned long long>(dist(gen)),
                  static_cast<unsigned long long>(dist(gen)));
    return buf;
}

std::string cacheRoot() {
    // Honour the same override the app uses, so extracted project media also stays inside
    // the project folder when it is launched through run-rona.cmd.
    if (const char* explicitDir = std::getenv("RONA_CACHE_DIR")) {
        if (explicitDir && *explicitDir)
            return (fs::path(explicitDir) / "Projects").string();
    }
    const char* local = std::getenv("LOCALAPPDATA");
    fs::path base = local ? fs::path(local) : fs::temp_directory_path();
    return (base / "Rona" / "Cache" / "Projects").string();
}

bool readFile(const std::string& path, std::vector<char>& out) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    file.seekg(0, std::ios::end);
    const auto size = file.tellg();
    file.seekg(0, std::ios::beg);
    out.resize(static_cast<size_t>(size));
    file.read(out.data(), size);
    return file.good() || file.eof();
}

// Walks every clip source in the composition JSON and rewrites media paths (legacy
// "path" plus OBS settings "local_file"/"file").
// --- file:// URLs (browser sources store their page as a URL) ---------------

bool isFileUrl(const std::string& url) { return url.rfind("file:", 0) == 0; }

std::string percentDecode(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 2 < text.size()) {
            const auto hex = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            const int hi = hex(text[i + 1]);
            const int lo = hex(text[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        out.push_back(text[i]);
    }
    return out;
}

std::string fileUrlToPath(const std::string& url) {
    std::string rest = url.substr(5); // after "file:"
    if (rest.rfind("///", 0) == 0)
        rest = rest.substr(3);
    else if (rest.rfind("//", 0) == 0)
        rest = rest.substr(2);
    return percentDecode(rest);
}

std::string pathToFileUrl(const std::string& path) {
    static const char* kHex = "0123456789ABCDEF";
    std::string out = "file:///";
    for (unsigned char c : path) {
        if (c == '\\') {
            out.push_back('/');
        } else if (c >= 0x80 || c == ' ' || c == '%' || c == '#' || c == '?') {
            out.push_back('%');
            out.push_back(kHex[c >> 4]);
            out.push_back(kHex[c & 0x0F]);
        } else {
            out.push_back(static_cast<char>(c));
        }
    }
    return out;
}

/// True for paths that are absolute on any supported platform, including Windows drive
/// paths (`C:/...`, `C:\\...`) and UNC paths when a project travels to POSIX (where
/// std::filesystem::path::is_relative() would wrongly treat `C:/...` as relative).
bool isPortableAbsolutePath(const std::string& value) {
    if (value.empty()) return false;
    const unsigned char first = static_cast<unsigned char>(value[0]);
    if (value[0] == '/' || value[0] == '\\') return true;
    return value.size() >= 3 && std::isalpha(first) && value[1] == ':' &&
           (value[2] == '/' || value[2] == '\\');
}

/// Forward-slash form used inside archives and for project-relative references, so a
/// project authored on Windows keeps working when opened on macOS/Linux.
std::string genericSlashes(std::string value) {
    for (char& c : value)
        if (c == '\\') c = '/';
    return value;
}

/// Rejects archive entry paths that could escape the extraction directory when the zip is
/// unpacked (absolute paths, drive letters, UNC paths or `..` components).
bool isSafeArchiveRelative(const std::string& relative) {
    if (relative.empty()) return false;
    if (relative[0] == '/' || relative[0] == '\\') return false;
    if (relative.size() >= 2 && std::isalpha(static_cast<unsigned char>(relative[0])) &&
        relative[1] == ':')
        return false;
    size_t start = 0;
    while (start <= relative.size()) {
        const size_t end = relative.find_first_of("/\\", start);
        const std::string part =
            relative.substr(start, (end == std::string::npos ? relative.size() : end) - start);
        if (part == "..") return false;
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return true;
}

void rewriteSourcePaths(json& value, const std::map<std::string, std::string>& mapping) {
    if (value.is_array()) {
        for (auto& item : value) rewriteSourcePaths(item, mapping);
        return;
    }
    if (!value.is_object()) return;

    // ClipGraph media nodes keep their asset path in params.asset; rewrite it alongside
    // legacy source settings so converted clips stay portable in packaged projects.
    if (const auto type = value.find("type");
        type != value.end() && type->is_string()) {
        const std::string nodeType = type->get<std::string>();
        if (nodeType == "media.video" || nodeType == "media.audio" ||
            nodeType == "media_clip") {
            const auto params = value.find("params");
            if (params != value.end() && params->is_object()) {
                const auto asset = params->find("asset");
                if (asset != params->end() && asset->is_string()) {
                    const auto found = mapping.find(asset->get<std::string>());
                    if (found != mapping.end()) *asset = found->second;
                }
            }
        } else if (nodeType == "gltf_mesh") {
            const auto params = value.find("params");
            if (params != value.end() && params->is_object()) {
                const auto path = params->find("path");
                if (path != params->end() && path->is_string()) {
                    const auto found = mapping.find(path->get<std::string>());
                    if (found != mapping.end()) *path = found->second;
                }
            }
        } else if (nodeType == "image") {
            const auto data = value.find("data");
            if (data != value.end() && data->is_object()) {
                const auto path = data->find("path");
                if (path != data->end() && path->is_string()) {
                    const auto found = mapping.find(path->get<std::string>());
                    if (found != mapping.end()) *path = found->second;
                }
            }
        }
    }

    if (auto source = value.find("source"); source != value.end() && source->is_object()) {
        auto path = source->find("path");
        if (path != source->end() && path->is_string()) {
            const auto found = mapping.find(path->get<std::string>());
            if (found != mapping.end()) *path = found->second;
        }
        auto settings = source->find("settings");
        if (settings != source->end() && settings->is_object()) {
            for (const char* key : {"local_file", "file"}) {
                auto item = settings->find(key);
                if (item == settings->end() || !item->is_string()) continue;
                const auto found = mapping.find(item->get<std::string>());
                if (found != mapping.end()) *item = found->second;
            }
            // A browser source keeps its page in `url`, which is a file:// URL when the
            // page is local. Rewrite it so a packaged project carries its HTML with it.
            auto url = settings->find("url");
            if (url != settings->end() && url->is_string()) {
                const std::string current = url->get<std::string>();
                if (isFileUrl(current)) {
                    const auto found = mapping.find(fileUrlToPath(current));
                    if (found != mapping.end()) {
                        // Packaged / project-relative pages are stored as plain relative
                        // URLs (`folder/index.html`); emitting `file:///folder/...` would
                        // point at the filesystem root on load.
                        *url = isPortableAbsolutePath(found->second)
                                   ? pathToFileUrl(found->second)
                                   : genericSlashes(found->second);
                    }
                } else if (!current.empty() &&
                           current.find("://") == std::string::npos &&
                           current.rfind("data:", 0) != 0) {
                    // Saved projects store a packaged page as a project-relative path
                    // (`folder/index.html`). Resolve it back to the extracted file.
                    auto found = mapping.find(current);
                    if (found == mapping.end()) found = mapping.find(genericSlashes(current));
                    if (found != mapping.end())
                        *url = isPortableAbsolutePath(found->second)
                                   ? pathToFileUrl(found->second)
                                   : genericSlashes(found->second);
                }
            }
        }
    }
    for (auto& [key, child] : value.items()) {
        (void)key;
        rewriteSourcePaths(child, mapping);
    }
}

std::string baseName(const std::string& path) { return fs::path(path).filename().string(); }

// --- HTML pages and their assets ------------------------------------------
//
// A browser clip's page usually pulls in sibling files (css, js, images). Packaging only
// the .html file would leave the project broken as soon as it moves, so the page is stored
// under its own folder with the same relative layout and every local file it references is
// carried along. References are discovered from the page and from the css it loads.

bool isRemoteRef(const std::string& ref) {
    return ref.rfind("http://", 0) == 0 || ref.rfind("https://", 0) == 0 ||
           ref.rfind("//", 0) == 0 || ref.rfind("data:", 0) == 0 ||
           ref.rfind("javascript:", 0) == 0 || ref.rfind("mailto:", 0) == 0 ||
           ref.empty() || ref[0] == '#';
}

std::string stripQuery(const std::string& ref) {
    const size_t cut = ref.find_first_of("?#");
    return cut == std::string::npos ? ref : ref.substr(0, cut);
}

/// Relative paths (with '/' separators) of every local file the page needs, page included.
std::vector<std::string> htmlBundle(const std::string& pagePath) {
    std::vector<std::string> relatives;
    std::vector<std::string> queue{pagePath};
    std::vector<std::string> seen{pagePath};
    const fs::path root = fs::path(pagePath).parent_path();

    // References resolve against the file that contains them (a css lives in its own
    // folder and commonly points at ../img/...).
    auto add = [&](const fs::path& base, const std::string& value) {
        const std::string ref = stripQuery(value);
        if (isRemoteRef(ref) || ref.empty()) return;
        if (ref[0] == '/' || ref[0] == '\\') return; // absolute: cannot be relocated
        std::error_code ec;
        const fs::path file = fs::weakly_canonical(base / fs::path(ref), ec);
        if (ec || !fs::is_regular_file(file, ec)) return;
        // Only files inside the page folder can keep their relative layout.
        const fs::path page = fs::weakly_canonical(root, ec);
        const auto rel = fs::relative(file, page, ec);
        if (ec || rel.empty() || rel.native().rfind(fs::path(".."), 0) == 0) return;
        const std::string text = rel.generic_string();
        if (std::find(relatives.begin(), relatives.end(), text) != relatives.end()) return;
        relatives.push_back(text);
        if (file.extension() != ".html" && file.extension() != ".htm" &&
            file.extension() != ".css")
            return; // nothing to scan for further references
        if (std::find(seen.begin(), seen.end(), file.string()) == seen.end()) {
            seen.push_back(file.string());
            queue.push_back(file.string());
        }
    };

    for (size_t i = 0; i < queue.size() && relatives.size() < 200; ++i) {
        std::vector<char> bytes;
        if (!readFile(queue[i], bytes)) continue;
        const std::string text(bytes.begin(), bytes.end());
        for (size_t at = 0; at < text.size(); ++at) {
            const char c = text[at];
            std::string value;
            size_t cursor = 0;
            if ((c == 's' && text.compare(at, 4, "src=") == 0) ||
                (c == 'p' && text.compare(at, 7, "poster=") == 0)) {
                cursor = at + (c == 's' ? 4 : 7);
            } else if (c == 'h' && text.compare(at, 5, "href=") == 0) {
                cursor = at + 5;
            } else if (c == 'u' && text.compare(at, 4, "url(") == 0) {
                cursor = at + 4;
            } else {
                continue;
            }
            while (cursor < text.size() && (text[cursor] == ' ' || text[cursor] == '"' ||
                                            text[cursor] == '\''))
                ++cursor;
            while (cursor < text.size() && text[cursor] != '"' && text[cursor] != '\'' &&
                   text[cursor] != ')' && text[cursor] != ' ' && text[cursor] != '\n')
                value.push_back(text[cursor++]);
            add(fs::path(queue[i]).parent_path(), value);
            at = cursor;
        }
    }
    return relatives;
}

/// Absolute paths of every local browser page in the composition.
std::vector<std::string> collectHtmlPages(const json& value) {
    std::vector<std::string> pages;
    std::function<void(const json&)> walk = [&](const json& node) {
        if (node.is_array()) {
            for (const auto& item : node) walk(item);
            return;
        }
        if (!node.is_object()) return;
        if (auto source = node.find("source");
            source != node.end() && source->is_object() &&
            source->value("id", std::string()) == "browser_source") {
            auto settings = source->find("settings");
            if (settings != source->end() && settings->is_object()) {
                auto url = settings->find("url");
                if (url != settings->end() && url->is_string()) {
                    const std::string current = url->get<std::string>();
                    if (isFileUrl(current)) {
                        const std::string path = fileUrlToPath(current);
                        if (std::find(pages.begin(), pages.end(), path) == pages.end())
                            pages.push_back(path);
                    }
                }
            }
        }
        for (auto& [key, child] : node.items()) {
            (void)key;
            walk(child);
        }
    };
    walk(value);
    return pages;
}

std::vector<std::string> collectMediaPaths(const json& value) {
    std::vector<std::string> paths;
    std::function<void(const json&)> walk = [&](const json& node) {
        if (node.is_array()) {
            for (const auto& item : node) walk(item);
            return;
        }
        if (!node.is_object()) return;
        if (const auto type = node.find("type");
            type != node.end() && type->is_string()) {
            const std::string nodeType = type->get<std::string>();
            if (nodeType == "media.video" || nodeType == "media.audio" ||
                nodeType == "media_clip") {
                const auto params = node.find("params");
                if (params != node.end() && params->is_object()) {
                    const auto asset = params->find("asset");
                    if (asset != params->end() && asset->is_string())
                        paths.push_back(asset->get<std::string>());
                }
            } else if (nodeType == "gltf_mesh") {
                const auto params = node.find("params");
                if (params != node.end() && params->is_object()) {
                    const auto path = params->find("path");
                    if (path != params->end() && path->is_string())
                        paths.push_back(path->get<std::string>());
                }
            } else if (nodeType == "image") {
                const auto data = node.find("data");
                if (data != node.end() && data->is_object()) {
                    const auto path = data->find("path");
                    if (path != data->end() && path->is_string())
                        paths.push_back(path->get<std::string>());
                }
            }
        }
        if (auto source = node.find("source"); source != node.end() && source->is_object()) {
            auto path = source->find("path");
            if (path != source->end() && path->is_string())
                paths.push_back(path->get<std::string>());
            auto settings = source->find("settings");
            if (settings != source->end() && settings->is_object()) {
                for (const char* key : {"local_file", "file"}) {
                    auto item = settings->find(key);
                    if (item != settings->end() && item->is_string())
                        paths.push_back(item->get<std::string>());
                }
                auto url = settings->find("url");
                if (url != settings->end() && url->is_string()) {
                    const std::string current = url->get<std::string>();
                    if (isFileUrl(current)) paths.push_back(fileUrlToPath(current));
                }
            }
        }
        for (const auto& [key, child] : node.items()) {
            (void)key;
            walk(child);
        }
    };
    walk(value);
    return paths;
}

bool zipAdd(mz_zip_archive& zip, const std::string& name, const void* data, size_t size,
            mz_uint level) {
    return mz_zip_writer_add_mem(&zip, name.c_str(), data, size, level) == MZ_TRUE;
}

} // namespace

namespace {

std::string pathKey(const std::string& path) {
    if (path.empty()) return {};
    std::error_code ec;
    fs::path p(path);
    fs::path abs = fs::absolute(p, ec);
    if (ec) abs = p;
    std::string key = abs.lexically_normal().generic_string();
#if defined(_WIN32)
    for (char& c : key)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
#endif
    return key;
}

bool samePath(const std::string& a, const std::string& b) {
    if (a.empty() || b.empty()) return false;
    return pathKey(a) == pathKey(b);
}

std::string resolveProjectRelative(const std::string& projectPath, const std::string& value) {
    if (value.empty()) return {};
    if (isPortableAbsolutePath(value)) return fs::path(value).lexically_normal().string();
    std::error_code ec;
#if !defined(_WIN32)
    // Relative paths recorded on Windows may use backslashes; treat them as separators
    // when the project is opened on POSIX.
    fs::path p(genericSlashes(value));
#else
    fs::path p(value);
#endif
    if (p.is_relative()) p = fs::path(projectPath).parent_path() / p;
    fs::path abs = fs::absolute(p, ec);
    if (ec) abs = p;
    return abs.lexically_normal().string();
}

const MediaResourceInfo* findPreviousResource(const ProjectMediaInfo* media,
                                              const std::string& path) {
    if (!media || path.empty()) return nullptr;
    const std::string key = pathKey(path);
    for (const MediaResourceInfo& resource : media->resources) {
        if (!resource.resolvedPath.empty() && pathKey(resource.resolvedPath) == key)
            return &resource;
        if (!resource.originalPath.empty() && pathKey(resource.originalPath) == key)
            return &resource;
    }
    return nullptr;
}

std::string packedRelative(const std::string& entry) {
    const std::string prefix(kMediaPrefix);
    if (entry.rfind(prefix, 0) == 0) return entry.substr(prefix.size());
    return entry;
}

bool wantPack(const std::string& projectPath, const ProjectSaveOptions& options,
              const MediaResourceInfo* prev, const std::string& current,
              const std::string& logical) {
    if (options.autoPack) return true;
    if (prev && prev->packed) return true;
    auto sameText = [](const std::string& a, const std::string& b) {
        if (a.empty() || b.empty()) return false;
        std::string left = genericSlashes(a);
        std::string right = genericSlashes(b);
#if defined(_WIN32)
        for (char& c : left) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        for (char& c : right) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
#endif
        return left == right;
    };
    auto sameCandidate = [&](const std::string& candidate) {
        return samePath(candidate, current) || samePath(candidate, logical) ||
               (prev && samePath(candidate, prev->originalPath)) ||
               sameText(candidate, current) || sameText(candidate, logical) ||
               (prev && sameText(candidate, prev->originalPath));
    };
    for (const std::string& candidate : options.packPaths) {
        if (sameCandidate(candidate)) return true;
        // Relative packPaths are project-relative, e.g. the originalPath recorded for a
        // reference resource ("media/clip.mov"), not relative to the process CWD.
        if (!candidate.empty() && !isPortableAbsolutePath(candidate)) {
            const std::string resolved = resolveProjectRelative(projectPath, candidate);
            if (resolved != candidate && sameCandidate(resolved)) return true;
        }
    }
    return false;
}

bool readArchiveEntryBytes(const std::string& archivePath, const std::string& entryName,
                           std::vector<char>& out) {
    if (archivePath.empty() || entryName.empty()) return false;
    mz_zip_archive zip{};
    if (!mz_zip_reader_init_file(&zip, archivePath.c_str(), 0)) return false;
    const int index = mz_zip_reader_locate_file(&zip, entryName.c_str(), nullptr, 0);
    if (index < 0) {
        mz_zip_reader_end(&zip);
        return false;
    }
    size_t size = 0;
    void* data = mz_zip_reader_extract_to_heap(&zip, static_cast<mz_uint>(index), &size, 0);
    if (!data) {
        mz_zip_reader_end(&zip);
        return false;
    }
    out.assign(static_cast<char*>(data), static_cast<char*>(data) + size);
    mz_free(data);
    mz_zip_reader_end(&zip);
    return true;
}

void rewriteClipMediaPaths(Clip& clip, const std::map<std::string, std::string>& mapping) {
    // rewriteSourcePaths expects the wrapper shape used by composition JSON: sources live
    // under a "source" key, and node media paths under node objects carrying "type".
    json sourceWrapper = json::object();
    sourceWrapper["source"] = clip.source;
    rewriteSourcePaths(sourceWrapper, mapping);
    clip.source = std::move(sourceWrapper["source"]);
    if (clip.clip_graph) {
        for (NodeGraphNode& node : clip.clip_graph->graph.nodes) {
            json nodeWrapper = json::object();
            nodeWrapper["type"] = node.type;
            nodeWrapper["params"] = node.params;
            nodeWrapper["data"] = node.data;
            rewriteSourcePaths(nodeWrapper, mapping);
            if (nodeWrapper.contains("params")) node.params = std::move(nodeWrapper["params"]);
            if (nodeWrapper.contains("data")) node.data = std::move(nodeWrapper["data"]);
        }
    }
}

} // namespace

ProjectResult saveProject(const std::string& path, const Composition& comp,
                          const ThumbnailMap* thumbnails, const ProjectSaveOptions* options,
                          const ProjectMediaInfo* previousMedia, ProjectMediaInfo* outMedia) {
    ProjectResult result;
    if (fs::path(path).extension() != ".rona") {
        result.error = "RONA projects must use the .rona extension";
        return result;
    }

    ProjectSaveOptions opt;
    if (options) opt = *options;

    const bool formatV3 =
        !comp.timeline.empty() || !comp.clips.empty() || !comp.timeline_pages.empty();
    Composition serialized = comp;
    if (formatV3) {
        ensureLayerIds(serialized);
        buildClipPool(serialized);
        if (!serialized.timeline_pages.empty()) {
            commitActiveTimeline(serialized);
            repairTimelinePages(serialized, nullptr);
        } else {
            repairTimeline(serialized.timeline, serialized, nullptr);
        }
    }
    json composition = serialized;

    const std::vector<std::string> paths = collectMediaPaths(composition);
    const std::vector<std::string> pages = collectHtmlPages(composition);
    std::set<std::string> pageKeys;
    for (const std::string& page : pages) pageKeys.insert(pathKey(page));

    std::map<std::string, std::string> rewrite;
    std::vector<std::pair<std::string, std::string>> media; // entry name -> source path
    std::map<std::string, std::vector<char>> fallbackMediaBytes;
    std::set<std::string> usedEntries;
    std::vector<MediaResourceInfo> outResources;

    auto entryPrefixUsed = [&](const std::string& prefix) {
        for (const std::string& entry : usedEntries) {
            if (entry.rfind(prefix, 0) == 0) return true;
        }
        return false;
    };

    std::set<std::string> seenCurrent;
    for (const std::string& currentPath : paths) {
        if (currentPath.empty()) continue;
        if (pageKeys.count(pathKey(currentPath))) continue;
        if (!seenCurrent.insert(pathKey(currentPath)).second) continue;

        const MediaResourceInfo* prev = findPreviousResource(previousMedia, currentPath);
        std::string logical = currentPath;
        if (prev && !prev->originalPath.empty()) logical = prev->originalPath;
        std::error_code ec;
        std::string sourcePath = currentPath;
        if (prev && !prev->resolvedPath.empty() &&
            fs::is_regular_file(prev->resolvedPath, ec))
            sourcePath = prev->resolvedPath;
        if (!fs::is_regular_file(sourcePath, ec) && fs::is_regular_file(logical, ec))
            sourcePath = logical;
        if (!fs::is_regular_file(sourcePath, ec) && !isPortableAbsolutePath(currentPath)) {
            const std::string viaProject = resolveProjectRelative(path, currentPath);
            if (fs::is_regular_file(viaProject, ec)) sourcePath = viaProject;
        }
        const bool exists = fs::is_regular_file(sourcePath, ec);
        const bool packed = wantPack(path, opt, prev, currentPath, logical);
        MediaResourceInfo res;
        res.originalPath = logical;
        res.resolvedPath = currentPath;
        res.packed = packed;
        res.size = exists ? static_cast<uint64_t>(fs::file_size(sourcePath, ec))
                          : (prev ? prev->size : 0);
        res.missing = !exists;

        if (packed) {
            std::string entry;
            if (prev && !prev->packedEntry.empty() && !usedEntries.count(prev->packedEntry) &&
                isSafeArchiveRelative(packedRelative(prev->packedEntry)))
                entry = prev->packedEntry;
            if (entry.empty()) {
                const std::string name = baseName(!logical.empty() ? logical : sourcePath);
                entry = std::string(kMediaPrefix) + name;
                int suffix = 1;
                while (usedEntries.count(entry))
                    entry = std::string(kMediaPrefix) + std::to_string(suffix++) + "-" + name;
            }
            if (!exists) {
                // The original file may have been moved/deleted after a previous Pack:
                // reuse the already packed bytes from the existing archive if available.
                std::vector<char> existingBytes;
                if (readArchiveEntryBytes(path, entry, existingBytes)) {
                    fallbackMediaBytes[entry] = std::move(existingBytes);
                    res.missing = false;
                    res.size = fallbackMediaBytes[entry].size();
                } else {
                    // Nothing to embed: keep the missing file as a reference instead of
                    // failing the whole save (autoPack / Pack with an offline file).
                    res.packed = false;
                    res.missing = true;
                    res.packedEntry.clear();
                    if (!logical.empty() && logical != currentPath) rewrite[currentPath] = logical;
                    outResources.push_back(std::move(res));
                    continue;
                }
            }
            usedEntries.insert(entry);
            res.packedEntry = entry;
            const std::string relative = packedRelative(entry);
            rewrite[currentPath] = relative;
            if (!logical.empty() && logical != currentPath) rewrite[logical] = relative;
            media.emplace_back(entry, sourcePath);
        } else {
            if (!logical.empty() && logical != currentPath) rewrite[currentPath] = logical;
            res.packedEntry.clear();
        }
        outResources.push_back(std::move(res));
    }

    // Browser pages: when packed, carry the page + local assets in one folder; when
    // external (default reference mode), keep the page path as-is.
    std::set<std::string> seenPages;
    for (const std::string& pagePath : pages) {
        if (pagePath.empty()) continue;
        const std::string key = pathKey(pagePath);
        if (!seenPages.insert(key).second) continue;
        const MediaResourceInfo* prev = findPreviousResource(previousMedia, pagePath);
        std::string logical = pagePath;
        if (prev && !prev->originalPath.empty()) logical = prev->originalPath;
        std::error_code ec;
        std::string sourcePath = pagePath;
        if (prev && !prev->resolvedPath.empty() &&
            fs::is_regular_file(prev->resolvedPath, ec))
            sourcePath = prev->resolvedPath;
        if (!fs::is_regular_file(sourcePath, ec) && fs::is_regular_file(logical, ec))
            sourcePath = logical;
        if (!fs::is_regular_file(sourcePath, ec) && !isPortableAbsolutePath(pagePath)) {
            const std::string viaProject = resolveProjectRelative(path, pagePath);
            if (fs::is_regular_file(viaProject, ec)) sourcePath = viaProject;
        }
        const bool exists = fs::is_regular_file(sourcePath, ec);
        const bool packed = wantPack(path, opt, prev, pagePath, logical);
        MediaResourceInfo pageRes;
        pageRes.originalPath = logical;
        pageRes.resolvedPath = pagePath;
        pageRes.packed = packed;
        pageRes.size = exists ? static_cast<uint64_t>(fs::file_size(sourcePath, ec))
                              : (prev ? prev->size : 0);
        pageRes.missing = !exists;

        if (packed) {
            if (!exists) {
                pageRes.packed = false;
                pageRes.missing = true;
                pageRes.packedEntry.clear();
                if (!logical.empty() && logical != pagePath) rewrite[pagePath] = logical;
                outResources.push_back(std::move(pageRes));
                continue;
            }
            const fs::path pageFilePath = fs::path(sourcePath);
            std::string folder = pageFilePath.stem().string();
            if (folder.empty()) folder = "page";
            std::string folderEntry = std::string(kMediaPrefix) + folder + "/";
            int suffix = 0;
            while (entryPrefixUsed(folderEntry)) {
                folder = pageFilePath.stem().string() + "-" + std::to_string(++suffix);
                folderEntry = std::string(kMediaPrefix) + folder + "/";
            }
            const std::string pageEntry = folderEntry + baseName(sourcePath);
            usedEntries.insert(pageEntry);
            const std::string relPage = folder + "/" + baseName(sourcePath);
            rewrite[pagePath] = relPage;
            if (!logical.empty() && logical != pagePath) rewrite[logical] = relPage;
            media.emplace_back(pageEntry, sourcePath);
            pageRes.packedEntry = pageEntry;
            outResources.push_back(pageRes);

            for (const std::string& asset : htmlBundle(sourcePath)) {
                const fs::path file = pageFilePath.parent_path() / fs::path(asset);
                if (!fs::is_regular_file(file, ec)) continue;
                std::string entry = folderEntry + asset;
                if (usedEntries.count(entry)) continue;
                usedEntries.insert(entry);
                media.emplace_back(entry, file.string());
                MediaResourceInfo assetRes;
                assetRes.originalPath = file.lexically_normal().string();
                assetRes.resolvedPath = assetRes.originalPath;
                assetRes.packedEntry = entry;
                assetRes.packed = true;
                assetRes.size = static_cast<uint64_t>(fs::file_size(file, ec));
                assetRes.missing = false;
                outResources.push_back(std::move(assetRes));
            }
        } else {
            if (!logical.empty() && logical != pagePath) rewrite[pagePath] = logical;
            outResources.push_back(pageRes);
        }
    }

    rewriteSourcePaths(composition, rewrite);

    json resourcesJson = json::array();
    for (const MediaResourceInfo& res : outResources) {
        resourcesJson.push_back(json{{"originalPath", res.originalPath},
                                     {"packedEntry", res.packedEntry},
                                     {"size", res.size},
                                     {"packed", res.packed},
                                     {"missing", res.missing}});
    }
    const bool allPacked =
        !outResources.empty() &&
        std::all_of(outResources.begin(), outResources.end(),
                    [](const MediaResourceInfo& res) { return res.packed; });
    const std::string mediaMode = allPacked ? "packed" : "reference";
    const json manifest = {
        {"format", "syntetika-project"},
        {"formatVersion", formatV3 ? 3 : 2},
        {"kind", "visual"},
        {"mediaMode", mediaMode},
        {"resources", resourcesJson},
        {"createdBy", {{"app", "rona"}, {"version", "0.2.10"}}},
        {"savedAt", isoNow()},
        {"ids", {{"visual", randomId()}}},
        {"compatibility", {{"minReader", formatV3 ? 3 : 2}}},
    };

    const std::string manifestText = manifest.dump(2);
    const std::string compositionText = composition.dump(2);

    // Write to a temporary archive next to the destination and replace the project only
    // after the new archive has been finalized, so a failed save (disk full, unreadable
    // media) never destroys the previously saved project.
    const std::string tempPath = path + ".saving-" + randomId() + ".tmp";
    mz_zip_archive zip{};
    if (!mz_zip_writer_init_file(&zip, tempPath.c_str(), 0)) {
        result.error = "could not create " + path;
        return result;
    }

    bool ok = zipAdd(zip, kManifest, manifestText.data(), manifestText.size(),
                     MZ_DEFAULT_COMPRESSION) &&
              zipAdd(zip, kComposition, compositionText.data(), compositionText.size(),
                     MZ_DEFAULT_COMPRESSION);

    for (const auto& [entry, source] : media) {
        if (!ok) break;
        std::vector<char> bytes;
        const auto fallback = fallbackMediaBytes.find(entry);
        if (fallback != fallbackMediaBytes.end()) {
            bytes = fallback->second;
        } else if (!readFile(source, bytes)) {
            ok = false;
            result.error = "could not read media " + source;
            break;
        }
        ok = zipAdd(zip, entry, bytes.data(), bytes.size(), MZ_NO_COMPRESSION);
        if (!ok) result.error = "could not add " + entry + " to the project";
    }

    if (thumbnails) {
        for (const auto& [clipId, png] : *thumbnails) {
            if (!ok) break;
            if (png.empty()) continue;
            const std::string entry = std::string(kThumbPrefix) + std::to_string(clipId) + ".png";
            ok = zipAdd(zip, entry, png.data(), png.size(), MZ_DEFAULT_COMPRESSION);
            if (!ok) result.error = "could not add " + entry + " to the project";
        }
    }

    if (ok) {
        ok = mz_zip_writer_finalize_archive(&zip) == MZ_TRUE;
        if (!ok) result.error = "could not finalize the project archive";
    }
    mz_zip_writer_end(&zip);

    if (ok) {
        std::error_code renameEc;
        if (!replaceFilePreservingOld(fs::path(tempPath), fs::path(path), renameEc)) {
            ok = false;
            result.error = "could not replace " + path + ": " + renameEc.message();
        }
    }
    if (!ok) {
        std::error_code cleanupEc;
        fs::remove(tempPath, cleanupEc);
    }

    if (ok && outMedia) {
        outMedia->mediaMode = mediaMode;
        outMedia->resources = std::move(outResources);
    }
    result.ok = ok;
    return result;
}

ProjectResult loadProject(const std::string& path, Composition& comp,
                          ThumbnailMap* thumbnails, ProjectMediaInfo* outMedia) {
    ProjectResult result;
    if (fs::path(path).extension() != ".rona") {
        result.error = "RONA projects must use the .rona extension";
        return result;
    }

    mz_zip_archive zip{};
    if (!mz_zip_reader_init_file(&zip, path.c_str(), 0)) {
        result.error = "not a .rona archive: " + path;
        return result;
    }

    auto readEntry = [&](const char* name, std::string& out) -> bool {
        const int index = mz_zip_reader_locate_file(&zip, name, nullptr, 0);
        if (index < 0) return false;
        size_t size = 0;
        void* data = mz_zip_reader_extract_to_heap(&zip, static_cast<mz_uint>(index), &size, 0);
        if (!data) return false;
        out.assign(static_cast<char*>(data), size);
        mz_free(data);
        return true;
    };

    std::string manifestText;
    if (!readEntry(kManifest, manifestText)) {
        result.error = "the project has no .package/manifest.json";
        mz_zip_reader_end(&zip);
        return result;
    }
    json manifest = json::object();
    {
        json parsed = json::parse(manifestText, nullptr, false);
        if (!parsed.is_discarded() && parsed.is_object()) {
            manifest = std::move(parsed);
            auto readVersion = [](const json& object, const char* key, int fallback) {
                const auto it = object.find(key);
                if (it == object.end() || it->is_null()) return fallback;
                if (it->is_number_integer()) return it->get<int>();
                if (it->is_string()) {
                    try {
                        return std::stoi(it->get<std::string>());
                    } catch (...) {
                        return fallback;
                    }
                }
                return fallback;
            };
            const int formatVersion = readVersion(manifest, "formatVersion", 2);
            int minReader = 2;
            if (const auto compat = manifest.find("compatibility");
                compat != manifest.end() && compat->is_object())
                minReader = readVersion(*compat, "minReader", 2);
            if (formatVersion > 3 || minReader > 3) {
                result.error = "project format version " + std::to_string(formatVersion) +
                               " (minReader " + std::to_string(minReader) +
                               ") is newer than supported (max 3)";
                mz_zip_reader_end(&zip);
                return result;
            }
        }
    }

    std::string compositionText;
    if (!readEntry(kComposition, compositionText)) {
        result.error = "the project has no visuals/composition.json";
        mz_zip_reader_end(&zip);
        return result;
    }

    // Extract only packed media entries (reference projects have none) to the cache folder.
    fs::path mediaDir = fs::path(cacheRoot()) / baseName(path);
    std::error_code ec;
    fs::remove_all(mediaDir, ec);
    fs::create_directories(mediaDir, ec);

    std::map<std::string, std::string> extracted; // entry name / relative / basename -> cache path
    std::map<std::string, std::string> entryTargets;
    std::map<std::string, uint64_t> entrySizes;
    const mz_uint count = mz_zip_reader_get_num_files(&zip);
    for (mz_uint i = 0; i < count; ++i) {
        char name[512]{};
        if (mz_zip_reader_get_filename(&zip, i, name, sizeof(name)) == 0) continue;
        const std::string entry(name);
        if (thumbnails && entry.rfind(kThumbPrefix, 0) == 0) {
            const std::string file = entry.substr(std::string(kThumbPrefix).size());
            if (file.size() <= 4 || file.compare(file.size() - 4, 4, ".png") != 0) continue;
            uint64_t clipId = 0;
            try {
                clipId = std::stoull(file.substr(0, file.size() - 4));
            } catch (const std::exception&) {
                continue;
            }
            size_t size = 0;
            void* data = mz_zip_reader_extract_to_heap(&zip, i, &size, 0);
            if (!data) continue;
            const auto* bytes = static_cast<const uint8_t*>(data);
            (*thumbnails)[clipId] = std::vector<uint8_t>(bytes, bytes + size);
            mz_free(data);
            continue;
        }
        if (entry.rfind(kMediaPrefix, 0) != 0) continue;

        const std::string file = baseName(entry);
        const std::string relative = packedRelative(entry);
        // Untrusted archives must never write outside the per-project cache folder
        // (zip-slip: `..` components, absolute paths, Windows drive / UNC entries).
        if (relative.empty() || relative.back() == '/' || relative.back() == '\\' ||
            !isSafeArchiveRelative(relative))
            continue;

        size_t size = 0;
        void* data = mz_zip_reader_extract_to_heap(&zip, i, &size, 0);
        if (!data) continue;

        const fs::path target = mediaDir / fs::path(relative);
        fs::create_directories(target.parent_path(), ec);
        std::ofstream out(target, std::ios::binary);
        out.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
        out.close();
        mz_free(data);

        const std::string targetString = target.lexically_normal().string();
        extracted[file] = targetString;
        extracted[entry] = targetString;
        if (!relative.empty()) extracted[relative] = targetString;
        entryTargets[entry] = targetString;
        entrySizes[entry] = static_cast<uint64_t>(size);
    }

    // Manifest fields come from an untrusted archive: wrong JSON types must never throw
    // (json::value would) and instead fall back to safe defaults.
    auto stringField = [](const json& object, const char* key, std::string fallback) {
        const auto it = object.find(key);
        return it != object.end() && it->is_string() ? it->get<std::string>() : fallback;
    };
    auto boolField = [](const json& object, const char* key, bool fallback) {
        const auto it = object.find(key);
        if (it == object.end()) return fallback;
        if (it->is_boolean()) return it->get<bool>();
        if (it->is_number_integer()) return it->get<long long>() != 0;
        return fallback;
    };
    auto sizeField = [](const json& object, const char* key, uint64_t fallback) {
        const auto it = object.find(key);
        if (it == object.end()) return fallback;
        if (it->is_number_unsigned()) return it->get<uint64_t>();
        if (it->is_number_integer()) {
            const auto value = it->get<long long>();
            return value > 0 ? static_cast<uint64_t>(value) : uint64_t(0);
        }
        if (it->is_number_float()) {
            const double value = it->get<double>();
            return value > 0.0 ? static_cast<uint64_t>(value) : uint64_t(0);
        }
        if (it->is_string()) {
            try {
                return static_cast<uint64_t>(std::stoull(it->get<std::string>()));
            } catch (...) {
                return fallback;
            }
        }
        return fallback;
    };

    ProjectMediaInfo media;
    media.mediaMode = stringField(manifest, "mediaMode", "reference");
    if (manifest.contains("resources") && manifest["resources"].is_array()) {
        for (const json& item : manifest["resources"]) {
            if (!item.is_object()) continue;
            MediaResourceInfo res;
            res.originalPath = stringField(item, "originalPath", std::string());
            res.packedEntry = stringField(item, "packedEntry", std::string());
            res.size = sizeField(item, "size", 0);
            res.packed = boolField(item, "packed", !res.packedEntry.empty());
            if (res.packed) {
                const std::string packedRel = packedRelative(res.packedEntry);
                const auto it = entryTargets.find(res.packedEntry);
                if (it != entryTargets.end()) {
                    res.resolvedPath = it->second;
                    res.missing = false;
                    if (it->second.size()) {
                        const auto sizeIt = entrySizes.find(res.packedEntry);
                        if (sizeIt != entrySizes.end()) res.size = sizeIt->second;
                    }
                } else if (isSafeArchiveRelative(packedRel)) {
                    res.resolvedPath = (mediaDir / fs::path(packedRel)).lexically_normal().string();
                    res.missing = true;
                } else {
                    // Never resolve an unsafe manifest entry outside the cache folder.
                    res.resolvedPath = mediaDir.lexically_normal().string();
                    res.missing = true;
                }
            } else {
                const std::string resolved =
                    isPortableAbsolutePath(res.originalPath)
                        ? res.originalPath
                        : resolveProjectRelative(path, res.originalPath);
                res.resolvedPath = resolved.empty() ? res.originalPath : resolved;
                res.missing = !fs::is_regular_file(res.resolvedPath, ec);
                if (!res.missing) res.size = static_cast<uint64_t>(fs::file_size(res.resolvedPath, ec));
                if (!res.originalPath.empty() && res.originalPath != res.resolvedPath) {
                    extracted[res.originalPath] = res.resolvedPath;
                    extracted[genericSlashes(res.originalPath)] = res.resolvedPath;
                }
            }
            media.resources.push_back(std::move(res));
        }
    } else {
        // Legacy archive with embedded media but no manifest resource table.
        std::vector<std::string> entries;
        entries.reserve(entryTargets.size());
        for (const auto& [entry, target] : entryTargets) {
            (void)target;
            entries.push_back(entry);
        }
        std::sort(entries.begin(), entries.end());
        for (const std::string& entry : entries) {
            MediaResourceInfo res;
            res.originalPath = packedRelative(entry);
            res.resolvedPath = entryTargets[entry];
            res.packedEntry = entry;
            res.packed = true;
            res.size = entrySizes[entry];
            res.missing = false;
            media.resources.push_back(std::move(res));
        }
        media.mediaMode = entryTargets.empty() ? "reference" : "packed";
    }
    if (outMedia) *outMedia = media;

    json composition = json::parse(compositionText, nullptr, false);
    if (composition.is_discarded()) {
        result.error = "bad composition JSON";
        mz_zip_reader_end(&zip);
        return result;
    }
    rewriteSourcePaths(composition, extracted);

    try {
        comp = composition.get<Composition>();
    } catch (const std::exception& e) {
        result.error = std::string("bad composition: ") + e.what();
        mz_zip_reader_end(&zip);
        return result;
    }

    mz_zip_reader_end(&zip);
    result.ok = true;
    return result;
}

std::vector<MediaResourceInfo> scanCompositionMedia(const Composition& comp,
                                                    const ProjectMediaInfo* existing) {
    json composition = comp;
    const std::vector<std::string> paths = collectMediaPaths(composition);
    const std::vector<std::string> pages = collectHtmlPages(composition);
    std::vector<MediaResourceInfo> out;
    std::set<std::string> seen;
    auto addPath = [&](const std::string& path) {
        if (path.empty()) return;
        const std::string key = pathKey(path);
        if (!seen.insert(key).second) return;
        const MediaResourceInfo* prev = findPreviousResource(existing, path);
        MediaResourceInfo res;
        std::error_code ec;
        if (prev) {
            res = *prev;
            res.resolvedPath = path;
            if (res.packed) {
                res.missing = !fs::is_regular_file(res.resolvedPath, ec);
                if (!res.missing)
                    res.size = static_cast<uint64_t>(fs::file_size(res.resolvedPath, ec));
            } else {
                res.missing = !fs::is_regular_file(path, ec);
                if (!res.missing)
                    res.size = static_cast<uint64_t>(fs::file_size(path, ec));
            }
        } else {
            res.originalPath = path;
            res.resolvedPath = path;
            res.packed = false;
            res.missing = !fs::is_regular_file(path, ec);
            if (!res.missing) res.size = static_cast<uint64_t>(fs::file_size(path, ec));
        }
        out.push_back(std::move(res));
    };
    for (const std::string& path : paths) addPath(path);
    for (const std::string& page : pages) addPath(page);
    // Keep known packed sidecar resources (HTML bundle assets etc.) attached to the project.
    if (existing) {
        for (const MediaResourceInfo& res : existing->resources) {
            if (!res.packed || res.resolvedPath.empty()) continue;
            std::error_code ec;
            if (!fs::is_regular_file(res.resolvedPath, ec)) continue;
            const std::string key = pathKey(res.resolvedPath);
            if (!seen.insert(key).second) continue;
            out.push_back(res);
        }
    }
    return out;
}

void rewriteCompositionMediaPaths(Composition& comp,
                                  const std::map<std::string, std::string>& mapping) {
    if (mapping.empty()) return;
    auto rewriteClip = [&](Clip& clip) { rewriteClipMediaPaths(clip, mapping); };
    for (Layer& layer : comp.layers)
        for (auto& slot : layer.clips)
            if (slot) rewriteClip(*slot);
    for (Deck& deck : comp.decks)
        for (auto& column : deck.clips)
            for (auto& slot : column)
                if (slot) rewriteClip(*slot);
    for (auto& [id, clip] : comp.clips) {
        (void)id;
        rewriteClip(clip);
    }
}

bool listProjectArchive(const std::string& path, std::vector<ProjectArchiveEntry>& entries) {
    entries.clear();
    mz_zip_archive zip{};
    if (!mz_zip_reader_init_file(&zip, path.c_str(), 0)) return false;
    const mz_uint count = mz_zip_reader_get_num_files(&zip);
    for (mz_uint i = 0; i < count; ++i) {
        char name[512]{};
        if (mz_zip_reader_get_filename(&zip, i, name, sizeof(name)) == 0) continue;
        mz_zip_archive_file_stat stat{};
        ProjectArchiveEntry entry;
        entry.name = name;
        if (mz_zip_reader_file_stat(&zip, i, &stat)) entry.size = stat.m_uncomp_size;
        entries.push_back(std::move(entry));
    }
    mz_zip_reader_end(&zip);
    return true;
}

} // namespace rona::core
