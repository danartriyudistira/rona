#include "platform/paths.h"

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
    const QString fallback =
        QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
    return base("LOCALAPPDATA", fallback) + QStringLiteral("/Cache");
}

QString Paths::contentDir() {
    return QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) +
           QLatin1Char('/') + QLatin1String(kBrand);
}

bool Paths::ensure() {
    const bool settings = QDir().mkpath(settingsDir());
    QDir().mkpath(cacheDir());
    QDir().mkpath(contentDir());
    return settings;
}

} // namespace rona
