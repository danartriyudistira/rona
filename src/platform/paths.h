#pragma once

#include <QString>

namespace rona {

/// Per-machine locations. Brand is fixed here so a rename is a one-line change.
///
///   settings  %APPDATA%\Rona
///   cache     %LOCALAPPDATA%\Rona\Cache
///   content   %USERPROFILE%\Documents\Rona
///   presets   %APPDATA%\Rona\presets
struct Paths {
    static QString settingsDir();
    static QString cacheDir();
    static QString contentDir();
    /// Source presets saved from a clip. `RONA_PRESETS_DIR` overrides it (tests, portable
    /// runs) the same way `RONA_CACHE_DIR` overrides the cache.
    static QString presetsDir();

    /// Creates the directories if they do not exist. Returns false only if settings
    /// could not be created.
    static bool ensure();
};

} // namespace rona
