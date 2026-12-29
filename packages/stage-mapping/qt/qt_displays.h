#pragma once

#include <vector>

#include "stage_mapping/types.h"

namespace rona::stage {

/// Enumerates physical displays through Qt (QScreen), providing name/geometry/index.
std::vector<DisplayDef> enumerateQtDisplays();

/// Refreshes the project's display topology from Qt while preserving existing display IDs.
void refreshProjectDisplaysFromQt(StageProject& project);

} // namespace rona::stage
