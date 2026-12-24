#include "rona/platform/paths.h"

#include <QCoreApplication>
#include <QDir>
#include <QStandardPaths>

namespace rona {
namespace {

constexpr const char* kBrand = "Rona";

QString base(const char* env, const QString& fallback) {
    const QString root = qEnvironmentVariable(env);
    return (root.isEmpty() ? fallback : root) + QLatin1Char('/') + QLatin1String(kBrand);
}

} // namespace

QString Paths::settingsDir() {
    const QString fallback =
        QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
    return base("APPDATA", fallback);
}

QString Paths::cacheDir() {
    // A portable/dev run can keep every generated file inside the project folder by
    // pointing RONA_CACHE_DIR at it (run-rona.cmd does exactly that).
    const QString override = qEnvironmentVariable("RONA_CACHE_DIR");
    if (!override.isEmpty()) return override;
    const QString fallback =
        QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
    return base("LOCALAPPDATA", fallback) + QStringLiteral("/Cache");
}

QString Paths::autosaveDir() {
    return cacheDir() + QStringLiteral("/autosave");
}

QString Paths::crashLogPath() {
    return cacheDir() + QStringLiteral("/logs/crash.log");
}

QString Paths::contentDir() {
    return QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) +
           QLatin1Char('/') + QLatin1String(kBrand);
}

QString Paths::presetsDir() {
    const QString override = qEnvironmentVariable("RONA_PRESETS_DIR");
    if (!override.isEmpty()) return override;
    return settingsDir() + QStringLiteral("/presets");
}

QString Paths::resourceDir() {
    const QString override = qEnvironmentVariable("RONA_RESOURCES_DIR");
    if (!override.isEmpty()) return override;
    const QString besideExe =
        QCoreApplication::applicationDirPath() + QStringLiteral("/resources");
    if (QDir(besideExe).exists()) return besideExe;
#if defined(__APPLE__)
    // Rona.app may keep resources under Contents/Resources instead of beside MacOS/rona.
    const QString bundleResources = QCoreApplication::applicationDirPath() +
                                    QStringLiteral("/../Resources/resources");
    if (QDir(bundleResources).exists()) return QDir(bundleResources).absolutePath();
#endif
    return QDir::currentPath() + QStringLiteral("/resources");
}

bool Paths::ensure() {
    const bool settings = QDir().mkpath(settingsDir());
    QDir().mkpath(cacheDir());
    QDir().mkpath(contentDir());
    return settings;
}

} // namespace rona
