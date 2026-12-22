#include "extensions/source/source_size.h"

#include <algorithm>

namespace rona::core {

bool sourceFollowsCanvas(const std::string& sourceId) {
    return sourceId == "rona_nodes" || sourceId == "rona_text" ||
           sourceId == "browser_source" || sourceId == "color_source";
}

bool applyCanvasSize(json& source, int width, int height) {
    if (!source.is_object()) return false;
    if (!sourceFollowsCanvas(source.value("id", std::string()))) return false;
    width = std::clamp(width, 16, 7680);
    height = std::clamp(height, 16, 4320);
    if (!source.contains("settings") || !source["settings"].is_object())
        source["settings"] = json::object();
    json& settings = source["settings"];
    if (settings.value("width", 0) == width && settings.value("height", 0) == height)
        return false;
    settings["width"] = width;
    settings["height"] = height;
    return true;
}

bool applyCanvasSize(Clip& clip, int width, int height) {
    return applyCanvasSize(clip.source, width, height);
}

} // namespace rona::core
