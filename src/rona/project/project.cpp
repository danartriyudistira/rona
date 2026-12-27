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
#include <string>
#include <vector>

#include <miniz.h>
#include <nlohmann/json.hpp>

#include "rona/domain/clip_index.h"
#include "rona/domain/model.h"
#include "rona/domain/timeline.h"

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
                    if (found != mapping.end()) *url = pathToFileUrl(found->second);
                } else if (!current.empty() &&
                           current.find("://") == std::string::npos &&
                           current.rfind("data:", 0) != 0) {
                    // Saved projects store a packaged page as a project-relative path
                    // (`folder/index.html`). Resolve it back to the extracted file.
                    const auto found = mapping.find(current);
                    if (found != mapping.end()) *url = pathToFileUrl(found->second);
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

ProjectResult saveProject(const std::string& path, const Composition& comp,
                          const ThumbnailMap* thumbnails) {
    ProjectResult result;
    if (fs::path(path).extension() != ".rona") {
        result.error = "RONA projects must use the .rona extension";
        return result;
    }

    const bool formatV3 = !comp.timeline.empty() || !comp.clips.empty();
    Composition serialized = comp;
    if (formatV3) {
        ensureLayerIds(serialized);
        buildClipPool(serialized);
        repairTimeline(serialized.timeline, serialized, nullptr);
    }
    json composition = serialized;
    std::map<std::string, std::string> rewrite;
    std::vector<std::pair<std::string, std::string>> media; // entry name -> source path

    const std::vector<std::string> paths = collectMediaPaths(composition);
    const std::vector<std::string> pages = collectHtmlPages(composition);
    int counter = 0;
    for (const std::string& original : paths) {
        if (original.empty() || rewrite.count(original)) continue;
        // A browser page goes in with its assets, not flat on its own.
        if (std::find(pages.begin(), pages.end(), original) != pages.end()) continue;
        std::error_code ec;
        if (!fs::is_regular_file(original, ec)) continue;

        std::string name = baseName(original);
        std::string entry = std::string(kMediaPrefix) + name;
        while (std::any_of(media.begin(), media.end(),
                           [&](const auto& m) { return m.first == entry; })) {
            name = std::to_string(++counter) + "-" + baseName(original);
            entry = std::string(kMediaPrefix) + name;
        }
        rewrite.emplace(original, name);
        media.emplace_back(entry, original);
    }

    // Pages: one folder per page, same relative layout inside, so its own references keep
    // working after the project is unpacked somewhere else.
    for (const std::string& page : pages) {
        if (page.empty() || rewrite.count(page)) continue;
        std::error_code ec;
        const fs::path pagePath(page);
        if (!fs::is_regular_file(pagePath, ec)) continue;
        std::string folder = pagePath.stem().string();
        if (folder.empty()) folder = "page";
        std::string folderEntry = std::string(kMediaPrefix) + folder + "/";
        int suffix = 0;
        while (std::any_of(media.begin(), media.end(), [&](const auto& m) {
            return m.first.rfind(folderEntry, 0) == 0;
        })) {
            folder = pagePath.stem().string() + "-" + std::to_string(++suffix);
            folderEntry = std::string(kMediaPrefix) + folder + "/";
        }
        media.emplace_back(folderEntry + baseName(page), page);
        rewrite.emplace(page, folder + "/" + baseName(page));
        for (const std::string& asset : htmlBundle(page)) {
            const fs::path file = pagePath.parent_path() / fs::path(asset);
            if (!fs::is_regular_file(file, ec)) continue;
            media.emplace_back(folderEntry + asset, file.string());
        }
    }
    rewriteSourcePaths(composition, rewrite);

    const json manifest = {
        {"format", "syntetika-project"},
        {"formatVersion", formatV3 ? 3 : 2},
        {"kind", "visual"},
        {"createdBy", {{"app", "rona"}, {"version", "0.2.0"}}},
        {"savedAt", isoNow()},
        {"ids", {{"visual", randomId()}}},
        {"compatibility", {{"minReader", formatV3 ? 3 : 2}}},
    };

    const std::string manifestText = manifest.dump(2);
    const std::string compositionText = composition.dump(2);

    mz_zip_archive zip{};
    if (!mz_zip_writer_init_file(&zip, path.c_str(), 0)) {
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
        if (!readFile(source, bytes)) {
            ok = false;
            result.error = "could not read media " + source;
            break;
        }
        ok = zipAdd(zip, entry, bytes.data(), bytes.size(), MZ_NO_COMPRESSION);
        if (!ok) result.error = "could not add " + entry + " to the project";
    }

    // Clip thumbnails are a still each, not media; PNG compresses far better than the raw
    // pixels, so they go in with compression.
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

    result.ok = ok;
    return result;
}

ProjectResult loadProject(const std::string& path, Composition& comp,
                          ThumbnailMap* thumbnails) {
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
    {
        const json manifest = json::parse(manifestText, nullptr, false);
        if (!manifest.is_discarded() && manifest.is_object()) {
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

    // Extract media next to the cache folder so the clips can play from it.
    fs::path mediaDir = fs::path(cacheRoot()) / baseName(path);
    std::error_code ec;
    fs::remove_all(mediaDir, ec);
    fs::create_directories(mediaDir, ec);

    std::map<std::string, std::string> extracted; // entry name (and basename) -> cache path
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

        size_t size = 0;
        void* data = mz_zip_reader_extract_to_heap(&zip, i, &size, 0);
        if (!data) continue;

        const std::string file = baseName(entry);
        // Entries below the prefix keep their relative folder, so a packaged HTML page and
        // its assets stay side by side after extraction.
        const std::string relative = entry.substr(std::string(kMediaPrefix).size());
        const fs::path target = mediaDir / fs::path(relative.empty() ? file : relative);
        fs::create_directories(target.parent_path(), ec);
        std::ofstream out(target, std::ios::binary);
        out.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
        out.close();
        mz_free(data);

        extracted[file] = target.string();
        extracted[entry] = target.string();
        if (!relative.empty()) extracted[relative] = target.string();
    }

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

} // namespace rona::core
