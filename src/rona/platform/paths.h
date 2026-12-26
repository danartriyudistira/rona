#pragma once

#include <QString>

namespace rona {

/// Per-machine locations. Brand is fixed here so a rename is a one-line change.
///
///   settings  %APPDATA%\Rona
///   cache     %LOCALAPPDATA%\Rona\Cache
///   content   %USERPROFILE%\Documents\Rona
///   presets   %APPDATA%\Rona\presets
///   resources <exe dir>\resources (branding, dashboard, fonts, drums, shaders)
struct Paths {
    static QString settingsDir();
    static QString cacheDir();
    /// Crash-safe autosave copies: <cache>/autosave/pending.rona (+ optional meta).
    static QString autosaveDir();
    /// Crash log path: <cache>/logs/crash.log.
    static QString crashLogPath();
    static QString contentDir();
    /// Runtime resources staged next to rona.exe. `RONA_RESOURCES_DIR` overrides it so
    /// development/test runs can point straight at the repository `resources/` folder.
    static QString resourceDir();
    /// Source presets saved from a clip. `RONA_PRESETS_DIR` overrides it (tests, portable
    /// runs) the same way `RONA_CACHE_DIR` overrides the cache.
    static QString presetsDir();
    /// Bundled showcase/demo project used as the first-run default. Empty when unavailable.
    /// `RONA_DEFAULT_PROJECT` overrides it. Checked beside the app resources, next to the
    /// packaged release root and in the development repository.
    static QString defaultProjectPath();
    /// Bundled default/demo asset folder (audio/, video/, image/, gltf/, web/). Resolves
    /// beside the app resources (`resources/demo`), next to the packaged release root
    /// (`media/demo`) or in the development repository (`media/demo`). Empty when absent.
    /// `RONA_DEMO_ASSETS_DIR` overrides it.
    static QString demoAssetsDir();

    /// Creates the directories if they do not exist. Returns false only if settings
    /// could not be created.
    static bool ensure();
};

} // namespace rona
