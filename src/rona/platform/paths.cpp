#include "rona/platform/paths.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <QStringList>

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
    const QString override = qEnvironmentVariable("RONA_CONTENT_DIR");
    if (!override.isEmpty()) return override;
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

QString Paths::defaultProjectPath() {
    const QString override = qEnvironmentVariable("RONA_DEFAULT_PROJECT");
    if (!override.isEmpty()) {
        const QFileInfo info(override);
        return info.exists() && info.isFile() ? info.absoluteFilePath() : QString();
    }
    const QString name = QStringLiteral("Rona Demo V020.rona");
    const QString appDir = QCoreApplication::applicationDirPath();
    const QString current = QDir::currentPath();
    QStringList candidates;
    candidates << resourceDir() + QStringLiteral("/projects/") + name;
#if defined(__APPLE__)
    candidates << appDir + QStringLiteral("/../Resources/projects/") + name;
    candidates << appDir + QStringLiteral("/../../resources/projects/") + name;
#endif
    // Packaged ZIP/DMG root: <stage>/Rona.app/Contents/MacOS/rona and <stage>/Project/.
    candidates << appDir + QStringLiteral("/../../../Project/") + name;
    candidates << appDir + QStringLiteral("/../../../library/projects/") + name;
    // Development build tree: <repo>/build/bin/rona -> <repo>/library/projects/.
    candidates << appDir + QStringLiteral("/../../library/projects/") + name;
    candidates << appDir + QStringLiteral("/../../Project/") + name;
    candidates << current + QStringLiteral("/library/projects/") + name;
    candidates << current + QStringLiteral("/Project/") + name;
    for (const QString& candidate : candidates) {
        const QFileInfo info(candidate);
        if (info.exists() && info.isFile()) return info.absoluteFilePath();
    }
    return {};
}

QString Paths::demoAssetsDir() {
    const QString override = qEnvironmentVariable("RONA_DEMO_ASSETS_DIR");
    if (!override.isEmpty()) {
        const QFileInfo info(override);
        return info.exists() && info.isDir() ? info.absoluteFilePath() : QString();
    }
    const QString appDir = QCoreApplication::applicationDirPath();
    const QString current = QDir::currentPath();
    QStringList candidates;
    candidates << resourceDir() + QStringLiteral("/demo");
#if defined(__APPLE__)
    candidates << appDir + QStringLiteral("/../Resources/resources/demo");
    candidates << appDir + QStringLiteral("/../../resources/demo");
#endif
    // Packaged ZIP/DMG root: <stage>/Rona.app/Contents/MacOS/rona + <stage>/media/demo.
    candidates << appDir + QStringLiteral("/../../../media/demo");
    candidates << appDir + QStringLiteral("/../../../resources/demo");
    // Development build tree: <repo>/build/bin/rona -> <repo>/media/demo.
    candidates << appDir + QStringLiteral("/../../media/demo");
    candidates << current + QStringLiteral("/media/demo");
    for (const QString& candidate : candidates) {
        const QFileInfo info(candidate);
        if (info.exists() && info.isDir()) return info.absoluteFilePath();
    }
    return {};
}

bool Paths::ensure() {
    const bool settings = QDir().mkpath(settingsDir());
    QDir().mkpath(cacheDir());
    QDir().mkpath(contentDir());
    return settings;
}

} // namespace rona
