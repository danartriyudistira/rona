#pragma once

#include <string>

#include "rona/domain/model.h"

namespace rona::core {

/// True for sources that render their own image at a fixed internal resolution: node graphs,
/// the native text node, browser pages and solid colours. File-backed sources (video, image)
/// keep their own size and are fitted by the clip transform.
bool sourceFollowsCanvas(const std::string& sourceId);

/// Sets `source.settings.width/height` to the canvas size for the sources above. Sources that
/// do not follow the canvas are left untouched. Returns true when a value changed.
bool applyCanvasSize(json& source, int width, int height);

/// Convenience overload for a whole clip.
bool applyCanvasSize(Clip& clip, int width, int height);

} // namespace rona::core
