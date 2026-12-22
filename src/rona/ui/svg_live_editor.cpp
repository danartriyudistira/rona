#include "rona/ui/svg_live_editor.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMessageBox>
#include <QProcess>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUuid>

namespace rona::ui {

QString svgLiveEditorDir() {
    const QString appData = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    return QDir(appData).filePath(QStringLiteral("svg-live"));
}

QString newLiveSvgFilePath(const QString& prefix) {
    QDir().mkpath(svgLiveEditorDir());
    const QString token = QUuid::createUuid().toString(QUuid::WithoutBraces).left(12);
    const QString base = prefix.isEmpty() ? QStringLiteral("svg") : prefix;
    return QDir(svgLiveEditorDir())
        .filePath(base + QLatin1Char('-') + token + QStringLiteral(".svg"));
}

bool writeLiveSvgFile(const QString& liveFile, const QString& document, QWidget* parent) {
    {
        QFile file(liveFile);
        if (file.open(QIODevice::ReadOnly | QIODevice::Text) &&
            QString::fromUtf8(file.readAll()) == document)
            return true;
    }
    QDir().mkpath(QFileInfo(liveFile).absolutePath());
    QSaveFile file(liveFile);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        QMessageBox::warning(parent, QStringLiteral("SVG Editor"),
                             QStringLiteral("Could not create the live SVG file."));
        return false;
    }
    file.write(document.toUtf8());
    if (!file.commit()) {
        QMessageBox::warning(parent, QStringLiteral("SVG Editor"),
                             QStringLiteral("Could not write the live SVG file."));
        return false;
    }
    return true;
}

namespace {

/// Walks up from the executable directory until scripts/launch-svg-live.ps1 is found, so
/// the editor starts from any build layout (build/bin/64bit/rona.exe or a copied build).
QString findRepoRoot() {
    QDir dir(QCoreApplication::applicationDirPath());
    for (int depth = 0; depth < 6; ++depth) {
        if (QFileInfo::exists(dir.filePath(QStringLiteral("scripts/launch-svg-live.ps1"))))
            return dir.absolutePath();
        if (!dir.cdUp()) break;
    }
    return QString();
}

} // namespace

bool launchSvgLiveEditor(const QString& liveFile, QWidget* parent, const QString& background) {
    const QString repoPath = findRepoRoot();
    if (repoPath.isEmpty()) {
        QMessageBox::warning(parent, QStringLiteral("SVG Editor"),
                             QStringLiteral("Live SVG launcher is not available."));
        return false;
    }
    const QString launcher =
        QDir(repoPath).filePath(QStringLiteral("scripts/launch-svg-live.ps1"));
    QStringList args{"-NoProfile", "-ExecutionPolicy", "Bypass", "-File", launcher,
                     "-File", liveFile, "-Port", "18400"};
    if (!background.isEmpty()) {
        args << QStringLiteral("-Background") << background;
    }
    if (!QProcess::startDetached(QStringLiteral("powershell.exe"), args, repoPath)) {
        QMessageBox::warning(parent, QStringLiteral("SVG Editor"),
                             QStringLiteral("Could not start the external SVG editor."));
        return false;
    }
    return true;
}

} // namespace rona::ui
