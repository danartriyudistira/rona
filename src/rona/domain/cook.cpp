#include "rona/domain/cook.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <vector>

#include "rona/domain/model.h"

namespace rona::core {
namespace {

namespace fs = std::filesystem;

constexpr uint64_t kFnvOffset = 14695981039346656037ull;
constexpr uint64_t kFnvPrime = 1099511628211ull;

uint64_t fnvUpdate(uint64_t hash, const void* data, size_t size) {
    const auto* bytes = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < size; ++i) {
        hash ^= static_cast<uint64_t>(bytes[i]);
        hash *= kFnvPrime;
    }
    return hash;
}

uint64_t fnvString(const std::string& text) {
    return fnvUpdate(kFnvOffset, text.data(), text.size());
}

std::string hex64(uint64_t value) {
    char buffer[17]{};
    std::snprintf(buffer, sizeof(buffer), "%016llx",
                  static_cast<unsigned long long>(value));
    return std::string(buffer);
}

template <typename T>
T cookGetOr(const json& j, const char* key, T fallback) {
    if (!j.is_object()) return fallback;
    const auto it = j.find(key);
    if (it == j.end() || it->is_null()) return fallback;
    try {
        return it->get<T>();
    } catch (...) {
        return fallback;
    }
}

std::string sanitizeKey(const std::string& value) {
    std::string out;
    out.reserve(std::min<size_t>(value.size(), 32));
    for (unsigned char c : value) {
        if (out.size() >= 32) break;
        if (std::isalnum(c) || c == '-' || c == '_') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('_');
        }
    }
    if (out.empty()) out = "nokey";
    return out;
}

std::string sanitizeFileName(const std::string& value) {
    std::string out;
    out.reserve(value.size());
    for (unsigned char c : value) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.') {
            out.push_back(static_cast<char>(c));
        } else if (c == ' ') {
            out.push_back('_');
        }
    }
    if (out.empty()) out = "project";
    return out;
}

std::string pathKey(const std::string& path) {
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

bool looksAbsolute(const std::string& value) {
    if (value.empty()) return false;
    if (value[0] == '/' || value[0] == '\\') return true;
    const unsigned char first = static_cast<unsigned char>(value[0]);
    return value.size() >= 3 && std::isalpha(first) && value[1] == ':';
}

bool isFileUrl(const std::string& value) {
    return value.rfind("file://", 0) == 0;
}

std::string fileUrlToPath(const std::string& value) {
    std::string path = value.substr(7); // strip "file://"
    std::string decoded;
    decoded.reserve(path.size());
    auto hexDigit = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < path.size(); ++i) {
        if (path[i] == '%' && i + 2 < path.size()) {
            const int hi = hexDigit(path[i + 1]);
            const int lo = hexDigit(path[i + 2]);
            if (hi >= 0 && lo >= 0) {
                decoded.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        decoded.push_back(path[i]);
    }
#if defined(_WIN32)
    if (decoded.size() >= 3 && decoded[0] == '/' &&
        std::isalpha(static_cast<unsigned char>(decoded[1])) && decoded[2] == ':')
        decoded.erase(decoded.begin());
#endif
    return decoded;
}

/// Collects media/asset paths referenced by a clip JSON snapshot. Mirrors the project
/// packaging collector so cook hashing sees the same assets.
void collectCookAssetPaths(const json& node, std::set<std::string>& out) {
    if (node.is_array()) {
        for (const auto& item : node) collectCookAssetPaths(item, out);
        return;
    }
    if (!node.is_object()) return;

    auto add = [&](const std::string& path) {
        if (!path.empty()) out.insert(path);
    };

    if (const auto type = node.find("type");
        type != node.end() && type->is_string()) {
        const std::string nodeType = type->get<std::string>();
        if (nodeType == "media.video" || nodeType == "media.audio" ||
            nodeType == "media_clip") {
            if (const auto params = node.find("params");
                params != node.end() && params->is_object()) {
                if (const auto asset = params->find("asset");
                    asset != params->end() && asset->is_string())
                    add(asset->get<std::string>());
            }
        } else if (nodeType == "gltf_mesh") {
            if (const auto params = node.find("params");
                params != node.end() && params->is_object()) {
                if (const auto path = params->find("path");
                    path != params->end() && path->is_string())
                    add(path->get<std::string>());
            }
        } else if (nodeType == "image") {
            if (const auto data = node.find("data");
                data != node.end() && data->is_object()) {
                if (const auto path = data->find("path");
                    path != data->end() && path->is_string())
                    add(path->get<std::string>());
            }
        }
    }

    if (const auto source = node.find("source");
        source != node.end() && source->is_object()) {
        if (const auto path = source->find("path");
            path != source->end() && path->is_string())
            add(path->get<std::string>());
        if (const auto settings = source->find("settings");
            settings != source->end() && settings->is_object()) {
            for (const char* key : {"local_file", "file"}) {
                if (const auto item = settings->find(key);
                    item != settings->end() && item->is_string())
                    add(item->get<std::string>());
            }
            if (const auto url = settings->find("url");
                url != settings->end() && url->is_string()) {
                const std::string current = url->get<std::string>();
                if (isFileUrl(current)) add(fileUrlToPath(current));
            }
        }
    }

    for (const auto& [key, child] : node.items()) {
        (void)key;
        collectCookAssetPaths(child, out);
    }
}

fs::path resolveAssetPath(const std::string& raw, const std::string& projectDir) {
    fs::path path(raw);
    if (looksAbsolute(raw)) return path;
    if (!projectDir.empty()) return fs::path(projectDir) / path;
    return path;
}

uint64_t hashFile(const fs::path& file, uint64_t size) {
    uint64_t hash = kFnvOffset;
    std::ifstream in(file, std::ios::binary);
    if (!in) return fnvUpdate(hash, &size, sizeof(size));
    char buffer[65536];
    while (in) {
        in.read(buffer, sizeof(buffer));
        const std::streamsize got = in.gcount();
        if (got <= 0) break;
        hash = fnvUpdate(hash, buffer, static_cast<size_t>(got));
    }
    return hash;
}

json recipeJson(const CookRecipe& recipe) {
    json out = json{{"width", recipe.width},
                    {"height", recipe.height},
                    {"fps", recipe.fps},
                    {"bpm", recipe.bpm},
                    {"length_ticks", recipe.length_ticks},
                    {"codec", recipe.codec}};
    // Additive field: omit when empty so existing visual cook keys stay bit-identical.
    if (!recipe.audio_context_hash.empty())
        out["audio_context_hash"] = recipe.audio_context_hash;
    return out;
}

} // namespace

// --- CookMeta JSON ---------------------------------------------------------

void to_json(json& j, const CookMeta& v) {
    j = json{{"enabled", v.enabled},
             {"cook_key", v.cook_key},
             {"file", v.file},
             {"width", v.width},
             {"height", v.height},
             {"fps", v.fps},
             {"frames", v.frames},
             {"duration_secs", v.duration_secs},
             {"length_ticks", v.length_ticks},
             {"baked_bpm", v.baked_bpm},
             {"codec", v.codec},
             {"created_at", v.created_at},
             {"loop", v.loop},
             {"has_audio", v.has_audio},
             {"audio_file", v.audio_file},
             {"audio_frames", v.audio_frames},
             {"audio_sample_rate", v.audio_sample_rate},
             {"audio_context_hash", v.audio_context_hash}};
}

void from_json(const json& j, CookMeta& v) {
    v = CookMeta{};
    if (!j.is_object()) return;
    v.enabled = cookGetOr<bool>(j, "enabled", false);
    v.cook_key = cookGetOr<std::string>(j, "cook_key", std::string());
    v.file = cookGetOr<std::string>(j, "file", std::string());
    v.width = cookGetOr<int>(j, "width", 0);
    v.height = cookGetOr<int>(j, "height", 0);
    v.fps = cookGetOr<double>(j, "fps", 0.0);
    v.frames = cookGetOr<int64_t>(j, "frames", 0);
    v.duration_secs = cookGetOr<double>(j, "duration_secs", 0.0);
    v.length_ticks = cookGetOr<int64_t>(j, "length_ticks", 0);
    v.baked_bpm = cookGetOr<double>(j, "baked_bpm", 0.0);
    v.codec = cookGetOr<std::string>(j, "codec", std::string());
    v.created_at = cookGetOr<std::string>(j, "created_at", std::string());
    v.loop = cookGetOr<bool>(j, "loop", true);
    v.has_audio = cookGetOr<bool>(j, "has_audio", false);
    v.audio_file = cookGetOr<std::string>(j, "audio_file", std::string());
    v.audio_frames = cookGetOr<int64_t>(j, "audio_frames", 0);
    v.audio_sample_rate = cookGetOr<int>(j, "audio_sample_rate", 0);
    v.audio_context_hash = cookGetOr<std::string>(j, "audio_context_hash", std::string());
}

// --- Status / timing -------------------------------------------------------

const char* cookStatusToString(CookStatus status) {
    switch (status) {
    case CookStatus::Live: return "live";
    case CookStatus::Cooked: return "cooked";
    case CookStatus::NeedsRecook: return "needs_recook";
    case CookStatus::Missing: return "missing";
    }
    return "live";
}

CookStatus cookStatusFromString(const std::string& value) {
    if (value == "cooked") return CookStatus::Cooked;
    if (value == "needs_recook") return CookStatus::NeedsRecook;
    if (value == "missing") return CookStatus::Missing;
    return CookStatus::Live;
}

CookRecipe cookRecipeFromMeta(const CookMeta& meta) {
    CookRecipe recipe;
    if (meta.width > 0) recipe.width = meta.width;
    if (meta.height > 0) recipe.height = meta.height;
    if (std::isfinite(meta.fps) && meta.fps > 0.0) recipe.fps = meta.fps;
    if (std::isfinite(meta.baked_bpm) && meta.baked_bpm > 0.0) recipe.bpm = meta.baked_bpm;
    if (meta.length_ticks > 0) recipe.length_ticks = meta.length_ticks;
    if (!meta.codec.empty()) recipe.codec = meta.codec;
    // Visual cooks from before the HAP Alpha switch stored "hap"/"hapq" (opaque, black
    // background). Map those legacy recipes to "hap_alpha" so the recomputed key no longer
    // matches the opaque cached file: status becomes NeedsRecook and runtime falls back to
    // the live graph until the user clicks Recook. Audio-only cooks have no codec output and
    // keep their legacy key (meta.file is empty).
    if (!meta.file.empty() && (recipe.codec == "hap" || recipe.codec == "hapq"))
        recipe.codec = "hap_alpha";
    recipe.audio_context_hash = meta.audio_context_hash;
    return recipe;
}

double cookDurationSeconds(int64_t lengthTicks, double bpm) {
    if (lengthTicks <= 0 || !std::isfinite(bpm) || bpm <= 0.0) return 0.0;
    const double beats = static_cast<double>(lengthTicks) /
                         static_cast<double>(kTimelinePpq);
    return beats * 60.0 / bpm;
}

int64_t cookFrameCount(int64_t lengthTicks, double bpm, double fps) {
    if (!std::isfinite(fps) || fps <= 0.0) return 0;
    const double seconds = cookDurationSeconds(lengthTicks, bpm);
    if (seconds <= 0.0) return 0;
    return std::max<int64_t>(1, static_cast<int64_t>(std::llround(seconds * fps)));
}

// --- Cook key --------------------------------------------------------------

std::string cookKeyFor(const Clip& clip, const CookRecipe& recipe,
                       const std::string& projectDir) {
    json clipJson;
    to_json(clipJson, clip);
    clipJson.erase("cook");
    // Non-visual bookkeeping/performance fields: changing these must not invalidate a cook.
    for (const char* key :
         {"id", "name", "color", "playhead", "autopilot", "autopilot_duration_type",
          "autopilot_duration", "autopilot_random", "autopilot_loop", "trigger",
          "beat_snap", "ignore_column", "fader_start", "blend", "transition_secs",
          "transition_blend", "effects", "pre_transform_count"}) {
        clipJson.erase(key);
    }

    std::set<std::string> assetPaths;
    collectCookAssetPaths(clipJson, assetPaths);
    json assets = json::array();
    for (const std::string& raw : assetPaths) {
        const fs::path resolved = resolveAssetPath(raw, projectDir);
        std::error_code ec;
        const bool exists = fs::is_regular_file(resolved, ec);
        uint64_t size = 0;
        std::string contentHash;
        if (exists) {
            size = static_cast<uint64_t>(fs::file_size(resolved, ec));
            if (ec) size = 0;
            contentHash = hex64(hashFile(resolved, size));
        }
        assets.push_back(json{{"path", raw},
                              {"exists", exists},
                              {"size", size},
                              {"hash", contentHash}});
    }

    const json root = json{{"schema", 1},
                           {"clip", clipJson},
                           {"recipe", recipeJson(recipe)},
                           {"assets", assets}};
    const std::string canonical =
        root.dump(-1, ' ', false, json::error_handler_t::replace);
    return hex64(fnvString(canonical));
}

// --- Cache layout ----------------------------------------------------------

std::string cookProjectKey(const std::string& projectPath) {
    if (projectPath.empty()) return "unsaved";
    fs::path path(projectPath);
    std::string stem = sanitizeFileName(path.stem().string());
    const std::string key = hex64(fnvString(pathKey(projectPath)));
    return stem + "-" + key.substr(0, 12);
}

std::string cookDirectory(const std::string& cacheRoot, const std::string& projectPath) {
    return (fs::path(cacheRoot) / "Cooked" / cookProjectKey(projectPath)).string();
}

std::string cookFileName(uint64_t clipId, const std::string& cookKey) {
    return std::to_string(clipId) + "-" + sanitizeKey(cookKey) + ".mov";
}

std::string cookPathFor(const std::string& cacheRoot, const std::string& projectPath,
                        uint64_t clipId, const std::string& cookKey) {
    return (fs::path(cookDirectory(cacheRoot, projectPath)) /
            cookFileName(clipId, cookKey))
        .string();
}

std::string cookAudioFileName(uint64_t clipId, const std::string& cookKey) {
    return std::to_string(clipId) + "-" + sanitizeKey(cookKey) + ".f32";
}

std::string cookAudioPathFor(const std::string& cacheRoot, const std::string& projectPath,
                             uint64_t clipId, const std::string& cookKey) {
    return (fs::path(cookDirectory(cacheRoot, projectPath)) /
            cookAudioFileName(clipId, cookKey))
        .string();
}

CookStatus evaluateCookStatus(const CookMeta& meta, const std::string& currentKey,
                              const std::string& cacheDir) {
    if (!meta.enabled) return CookStatus::Live;
    if (!currentKey.empty() && meta.cook_key != currentKey) return CookStatus::NeedsRecook;
    if (meta.file.empty() && !meta.has_audio) return CookStatus::Missing;
    std::error_code ec;
    auto exists = [&](const std::string& name) {
        if (name.empty()) return false;
        const fs::path file(name);
        const fs::path full =
            file.is_absolute() || cacheDir.empty() ? file : fs::path(cacheDir) / file;
        return fs::is_regular_file(full, ec);
    };
    if (!meta.file.empty() && !exists(meta.file)) return CookStatus::Missing;
    if (meta.has_audio && !exists(meta.audio_file)) return CookStatus::Missing;
    return CookStatus::Cooked;
}

// --- Capabilities / audio context -----------------------------------------

CookCapabilities cookCapabilitiesForClip(const Clip& clip,
                                         const LayerInstrumentSpec& layerInstrument) {
    CookCapabilities caps;
    const std::string sourceId = clip.source.value("id", std::string());
    caps.visual =
        sourceId == "rona_nodes" ||
        (clip.clip_graph && clipHasSplitMediaGraph(clip) && clipGraphUsesNodeVisuals(clip));

    // Node-graph audio path: rona_nodes graphs that contain an Audio Output node.
    if (sourceId == "rona_nodes") {
        const auto settingsIt = clip.source.find("settings");
        if (settingsIt != clip.source.end() && settingsIt->is_object()) {
            const auto graphIt = settingsIt->find("graph");
            json graphJson;
            const json* graphPtr = nullptr;
            if (graphIt != settingsIt->end()) {
                if (graphIt->is_object()) graphPtr = &*graphIt;
                else if (graphIt->is_string()) {
                    graphJson = json::parse(graphIt->get<std::string>(), nullptr, false);
                    if (!graphJson.is_discarded() && graphJson.is_object())
                        graphPtr = &graphJson;
                }
            }
            if (graphPtr && graphPtr->is_object()) {
                if (const auto nodesIt = graphPtr->find("nodes");
                    nodesIt != graphPtr->end() && nodesIt->is_array()) {
                    for (const json& node : *nodesIt) {
                        if (!node.is_object()) continue;
                        const std::string type = node.value("type", std::string());
                        if (type == "audio_output") {
                            caps.audio = true;
                            break;
                        }
                    }
                }
            }
        }
    }

    // Clip-level instrument routed from the clip MIDI to clip_output.audio. DAW
    // instruments are only cookable while the MIDI DAW foundation is enabled.
    const bool dawOn = core::midiDawEnabled();
    LayerInstrumentSpec clipInstrument;
    if (dawOn && clipGraphClipInstrument(clip, clipInstrument) && clipInstrument.active() &&
        clipInstrument.kind != "node" && clipInstrument.kind != "midi_out") {
        caps.audio = true;
    }

    // MIDI clip routed to the layer instrument (internal synth/drum or VST).
    if (dawOn && clipGraphMidiRoutesToLayer(clip) && layerInstrument.active() &&
        layerInstrument.kind != "node" && layerInstrument.kind != "midi_out" &&
        !clip.midi_clip.notes.empty()) {
        caps.audio = true;
    }
    return caps;
}

std::string cookAudioContextKey(const LayerInstrumentSpec& layerInstrument) {
    if (!layerInstrument.active() || layerInstrument.kind.empty() ||
        layerInstrument.kind == "none" || layerInstrument.kind == "node" ||
        layerInstrument.kind == "midi_out") {
        return {};
    }
    json j = json{{"kind", layerInstrument.kind},
                  {"plugin_path", layerInstrument.plugin_path},
                  {"params", layerInstrument.params},
                  {"state_b64", layerInstrument.state_b64},
                  {"bypass", layerInstrument.bypass},
                  {"gain", layerInstrument.gain}};
    return hex64(fnvString(j.dump()));
}

CookCleanupResult cleanupCookCache(const std::string& directory,
                                   const std::vector<CookMeta>& keep) {
    CookCleanupResult result;
    std::error_code ec;
    const fs::path dir(directory);
    if (!fs::is_directory(dir, ec)) return result;

    std::set<std::string> keepFiles;
    for (const CookMeta& meta : keep) {
        if (!meta.file.empty())
            keepFiles.insert(fs::path(meta.file).filename().string());
        if (!meta.audio_file.empty())
            keepFiles.insert(fs::path(meta.audio_file).filename().string());
    }

    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code entryEc;
        if (!it->is_regular_file(entryEc)) continue;
        const std::string name = it->path().filename().string();
        if (keepFiles.count(name) > 0) {
            ++result.kept_files;
            continue;
        }
        const uintmax_t rawSize = it->file_size(entryEc);
        const bool haveSize = !entryEc;
        const uint64_t size = haveSize ? static_cast<uint64_t>(rawSize) : 0;
        std::error_code removeEc;
        fs::remove(it->path(), removeEc);
        if (removeEc) continue;
        ++result.removed_files;
        result.freed_bytes += size;
    }
    return result;
}

} // namespace rona::core
