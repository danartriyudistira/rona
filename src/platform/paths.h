#pragma once

#include <QString>

namespace rona {

/// Per-machine locations. Brand is fixed here so a rename is a one-line change.
///
///   settings  %APPDATA%\Rona
///   cache     %LOCALAPPDATA%\Rona\Cache
///   content   %USERPROFILE%\Documents\Rona
struct Paths {
    static QString settingsDir();
    static QString cacheDir();
    static QString contentDir();

    /// Creates the directories if they do not exist. Returns false only if settings
    /// could not be created.
    static bool ensure();
};

} // namespace rona
