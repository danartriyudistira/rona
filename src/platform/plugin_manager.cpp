#include "platform/plugin_manager.h"

#include <cstdio>

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QStandardPaths>
#include <QUrl>

#include <miniz.h>

#include "platform/paths.h"
#include "platform/preferences.h"

namespace rona {
namespace {

constexpr const char* kCablesId = "cables";

} // namespace

PluginManager& PluginManager::instance() {
    static PluginManager manager;
    return manager;
}

PluginManager::PluginManager(QObject* parent) : QObject(parent) {
    network_ = new QNetworkAccessManager(this);

    PluginCatalogEntry cables;
    cables.id = QStringLiteral("cables");
    cables.name = QStringLiteral("Cables Standalone");
    cables.version = QStringLiteral("0.12.1");
    cables.publisher = QStringLiteral("cables.gl / undev");
    cables.license = QStringLiteral("MIT");
    cables.pageUrl = QStringLiteral("https://cables.gl/standalone");
    cables.downloadUrl = QStringLiteral(
        "https://github.com/cables-gl/cables_electron/releases/download/v0.12.1/"
        "cables-0.12.1-win-x64.zip");
    cables.sha256 = QStringLiteral(
        "85b361d0857c38f4327f7618bf2f3e036288dcdf7cb1faed3707934aa20943c0");
    cables.archiveBytes = 330592912;
    cables.executable = QStringLiteral("cables.exe");
    cables.description = QStringLiteral(
        "Node patching untuk clip Cables. Diunduh dari GitHub resmi cables.gl.");
    catalog_.push_back(std::move(cables));
}

const PluginCatalogEntry* PluginManager::find(const QString& id) const {
    for (const PluginCatalogEntry& entry : catalog_)
        if (entry.id == id) return &entry;
    return nullptr;
}

QString PluginManager::rootDir() const {
    return QCoreApplication::applicationDirPath() + QStringLiteral("/plugins");
}

QString PluginManager::pluginDir(const QString& id) const {
    return rootDir() + QLatin1Char('/') + id;
}

QString PluginManager::stagingDir(const QString& id) const {
    // Keep the staging path short so the deep node_modules folders in the Cables archive
    // stay under the Windows MAX_PATH limit while extracting. It has to be on the same
    // drive as the plugin folder so the final rename stays a fast same-volume move.
    const QString pluginParent = QFileInfo(pluginDir(id)).absolutePath();
    const QString driveRoot =
        pluginParent.size() >= 2 && pluginParent.at(1) == QLatin1Char(':')
            ? pluginParent.left(3)
            : QDir::rootPath();
    const QString preferred = QDir::cleanPath(driveRoot + QStringLiteral("RonaPluginTemp/") + id);
    if (QDir().mkpath(preferred) || QFileInfo(preferred).isDir()) return preferred;

    const QString fallback =
        QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) +
        QStringLiteral("/Rona/p/") + id;
    QDir().mkpath(fallback);
    return QDir::cleanPath(fallback);
}

QString PluginManager::executablePath(const QString& id) const {
    const QString dir = pluginDir(id);
    if (!QFileInfo(dir).isDir()) return {};

    QString executable;
    QFile manifest(dir + QStringLiteral("/plugin.json"));
    if (manifest.open(QIODevice::ReadOnly)) {
        const QJsonDocument document = QJsonDocument::fromJson(manifest.readAll());
        if (document.isObject())
            executable = document.object().value(QStringLiteral("executable")).toString();
    }
    if (!executable.isEmpty()) {
        const QString path = dir + QLatin1Char('/') + executable;
        if (QFileInfo(path).isFile()) return QDir::toNativeSeparators(path);
    }

    // Tolerate a hand-copied folder without a manifest. Prefer an exe named after the
    // plugin, then any exe in the folder (Cables ships cables.exe at the root).
    const QString named = dir + QLatin1Char('/') + id + QStringLiteral(".exe");
    if (QFileInfo(named).isFile()) return QDir::toNativeSeparators(named);
    QDirIterator it(dir, {QStringLiteral("*.exe")}, QDir::Files,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) return QDir::toNativeSeparators(it.next());
    return {};
}

bool PluginManager::isInstalled(const QString& id) const {
    return !executablePath(id).isEmpty();
}

bool PluginManager::isEnabled(const QString& id) const {
    const auto it = Preferences::instance().plugins.find(id.toStdString());
    return it != Preferences::instance().plugins.end() && it->second.enabled;
}

void PluginManager::setEnabled(const QString& id, bool enabled) {
    Preferences::instance().plugins[id.toStdString()].enabled = enabled;
    if (enabled) {
        if (const PluginCatalogEntry* entry = find(id))
            Preferences::instance().plugins[id.toStdString()].version =
                entry->version.toStdString();
    }
    Preferences::instance().save();
    emit pluginsChanged();
}

bool PluginManager::wasReminded(const QString& id) const {
    const PluginCatalogEntry* entry = find(id);
    const auto it = Preferences::instance().plugins.find(id.toStdString());
    if (!entry || it == Preferences::instance().plugins.end()) return false;
    return it->second.remindedVersion == entry->version.toStdString();
}

void PluginManager::markReminded(const QString& id) {
    const PluginCatalogEntry* entry = find(id);
    if (!entry) return;
    Preferences::instance().plugins[id.toStdString()].remindedVersion =
        entry->version.toStdString();
    Preferences::instance().save();
}

bool PluginManager::writeManifest(const PluginCatalogEntry& entry, const QString& dir) {
    QJsonObject object;
    object[QStringLiteral("id")] = entry.id;
    object[QStringLiteral("name")] = entry.name;
    object[QStringLiteral("version")] = entry.version;
    object[QStringLiteral("publisher")] = entry.publisher;
    object[QStringLiteral("license")] = entry.license;
    object[QStringLiteral("executable")] = entry.executable;
    object[QStringLiteral("page")] = entry.pageUrl;
    object[QStringLiteral("download")] = entry.downloadUrl;
    object[QStringLiteral("sha256")] = entry.sha256;
    object[QStringLiteral("kind")] = QStringLiteral("external-app");

    QFile manifest(dir + QStringLiteral("/plugin.json"));
    if (!manifest.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    manifest.write(QJsonDocument(object).toJson(QJsonDocument::Indented));
    return manifest.error() == QFileDevice::NoError;
}

bool PluginManager::extractArchive(const QString& archivePath, const QString& targetDir,
                                   QString* error) {
    mz_zip_archive archive{};
    const QByteArray path = QDir::toNativeSeparators(archivePath).toUtf8();
    if (!mz_zip_reader_init_file(&archive, path.constData(), 0)) {
        if (error) *error = QStringLiteral("ZIP plugin tidak bisa dibaca.");
        return false;
    }

    QDir().mkpath(targetDir);
    const QString root = QDir(targetDir).absolutePath();
    const bool debug = qEnvironmentVariableIsSet("RONA_CABLES_DEBUG");
    const mz_uint count = mz_zip_reader_get_num_files(&archive);
    for (mz_uint i = 0; i < count; ++i) {
        mz_zip_archive_file_stat stat{};
        if (!mz_zip_reader_file_stat(&archive, i, &stat)) continue;
        QString name = QString::fromUtf8(stat.m_filename);
        name.replace(QLatin1Char('\\'), QLatin1Char('/'));
        if (name.isEmpty()) continue;
        if (name.startsWith(QLatin1Char('/')) || name.contains(QStringLiteral(".."))) {
            mz_zip_reader_end(&archive);
            if (error) *error = QStringLiteral("ZIP plugin berisi path yang tidak aman.");
            return false;
        }
        const QString target = root + QLatin1Char('/') + name;
        if (mz_zip_reader_is_file_a_directory(&archive, i)) {
            QDir().mkpath(target);
            continue;
        }
        QDir().mkpath(QFileInfo(target).absolutePath());
        const QByteArray targetPath = QDir::toNativeSeparators(target).toUtf8();
        if (debug)
            std::fprintf(stderr, "rona-cables: extract %u/%u %s (%llu)\n", i + 1, count,
                         name.toUtf8().constData(),
                         static_cast<unsigned long long>(stat.m_uncomp_size));
        if (!mz_zip_reader_extract_to_file(&archive, i, targetPath.constData(), 0)) {
            mz_zip_reader_end(&archive);
            if (error)
                *error = QStringLiteral("Gagal mengekstrak %1 dari plugin.").arg(name);
            return false;
        }
    }
    mz_zip_reader_end(&archive);
    return true;
}

bool PluginManager::moveIntoPlace(const QString& temporary, const QString& target,
                                  QString* error) {
    const QString old = target + QStringLiteral(".old");
    QDir(old).removeRecursively();
    if (QDir(target).exists() && !QDir().rename(target, old)) {
        if (error) *error = QStringLiteral("Folder plugin lama tidak bisa dipindahkan.");
        return false;
    }
    if (!QDir().rename(temporary, target)) {
        QDir().rename(old, target);
        if (error) *error = QStringLiteral("Plugin tidak bisa dipasang ke folder Rona.");
        return false;
    }
    QDir(old).removeRecursively();
    return true;
}

bool PluginManager::installFromBundled(const QString& id, QString* error) {
    const QString source =
        QCoreApplication::applicationDirPath() + QStringLiteral("/installer/plugins/") + id;
    if (!QFileInfo(source).isDir()) return false;

    const QString temporary = stagingDir(id);
    QDir(temporary).removeRecursively();
    QDir().mkpath(temporary);

    QDirIterator it(source, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot,
                    QDirIterator::Subdirectories);
    const QDir root(source);
    while (it.hasNext()) {
        const QString from = it.next();
        const QString relative = root.relativeFilePath(from);
        const QString to = temporary + QLatin1Char('/') + relative;
        if (QFileInfo(from).isDir()) {
            QDir().mkpath(to);
            continue;
        }
        QDir().mkpath(QFileInfo(to).absolutePath());
        if (!QFile::copy(from, to)) {
            QDir(temporary).removeRecursively();
            if (error) *error = QStringLiteral("Plugin bawaan tidak bisa disalin.");
            return false;
        }
    }

    if (const PluginCatalogEntry* entry = find(id)) writeManifest(*entry, temporary);
    if (!moveIntoPlace(temporary, pluginDir(id), error)) {
        QDir(temporary).removeRecursively();
        return false;
    }
    if (!isInstalled(id)) {
        QDir(pluginDir(id)).removeRecursively();
        if (error) *error = QStringLiteral("Folder plugin bawaan tidak berisi executable.");
        return false;
    }
    return true;
}

void PluginManager::downloadAndInstall(
    const QString& id, std::function<void(qint64, qint64)> progress,
    std::function<void(bool, const QString&)> finished) {
    const PluginCatalogEntry* entry = find(id);
    if (!entry) {
        if (finished) finished(false, QStringLiteral("Plugin tidak dikenal."));
        return;
    }
    if (reply_) {
        if (finished)
            finished(false, QStringLiteral("Unduhan plugin lain masih berjalan."));
        return;
    }

    const QString folder = Paths::cacheDir() + QStringLiteral("/plugin-downloads");
    QDir().mkpath(folder);
    pendingId_ = id;
    // Dev/test override: point the downloader at a local archive without touching the
    // production catalogue.
    QString downloadUrl = qEnvironmentVariable("RONA_CABLES_URL");
    if (downloadUrl.isEmpty()) downloadUrl = entry->downloadUrl;
    QString expectedHash = qEnvironmentVariable("RONA_CABLES_SHA");
    if (expectedHash.isEmpty()) expectedHash = entry->sha256;
    pendingArchive_ = folder + QLatin1Char('/') + id + QLatin1Char('-') + entry->version +
                      QStringLiteral(".zip");
    QFile::remove(pendingArchive_);
    downloadFile_ = new QFile(pendingArchive_, this);
    if (!downloadFile_->open(QIODevice::WriteOnly)) {
        downloadFile_->deleteLater();
        downloadFile_ = nullptr;
        if (finished) finished(false, QStringLiteral("Tidak bisa menulis file unduhan."));
        return;
    }

    progressCallback_ = std::move(progress);
    finishedCallback_ = std::move(finished);

    QNetworkRequest request{QUrl(downloadUrl)};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Rona/0.1"));
    reply_ = network_->get(request);

    connect(reply_, &QNetworkReply::readyRead, this, [this] {
        if (reply_ && downloadFile_) downloadFile_->write(reply_->readAll());
    });
    connect(reply_, &QNetworkReply::downloadProgress, this,
            [this](qint64 received, qint64 total) {
                if (progressCallback_) progressCallback_(received, total);
            });
    connect(reply_, &QNetworkReply::finished, this, [this, entry, expectedHash] {
        QNetworkReply* reply = reply_;
        if (downloadFile_) {
            downloadFile_->close();
            downloadFile_->deleteLater();
            downloadFile_ = nullptr;
        }
        if (!reply) return;
        const bool debug = qEnvironmentVariableIsSet("RONA_CABLES_DEBUG");
        if (reply->error() != QNetworkReply::NoError) {
            if (debug)
                std::fprintf(stderr, "rona-cables: download error: %s\n",
                             reply->errorString().toUtf8().constData());
            QFile::remove(pendingArchive_);
            finishDownload(false, reply->errorString());
            return;
        }
        if (debug)
            std::fprintf(stderr, "rona-cables: download finished, archive %lld bytes\n",
                         static_cast<long long>(QFileInfo(pendingArchive_).size()));

        QFile archive(pendingArchive_);
        if (!archive.open(QIODevice::ReadOnly)) {
            QFile::remove(pendingArchive_);
            finishDownload(false, QStringLiteral("File unduhan tidak bisa dibaca."));
            return;
        }
        QCryptographicHash hash(QCryptographicHash::Sha256);
        if (!hash.addData(&archive)) {
            QFile::remove(pendingArchive_);
            finishDownload(false, QStringLiteral("Gagal memeriksa checksum plugin."));
            return;
        }
        archive.close();
        const QString digest = QString::fromLatin1(hash.result().toHex());
        if (debug)
            std::fprintf(stderr, "rona-cables: sha256 %s expected %s\n",
                         digest.toUtf8().constData(), expectedHash.toUtf8().constData());
        if (digest.compare(expectedHash, Qt::CaseInsensitive) != 0) {
            QFile::remove(pendingArchive_);
            finishDownload(false,
                           QStringLiteral("Checksum plugin tidak cocok; unduhan dibatalkan."));
            return;
        }

        const QString temporary = stagingDir(pendingId_);
        QDir(temporary).removeRecursively();
        QString error;
        if (debug) std::fprintf(stderr, "rona-cables: extracting to %s\n", temporary.toUtf8().constData());
        if (!extractArchive(pendingArchive_, temporary, &error)) {
            if (debug)
                std::fprintf(stderr, "rona-cables: extract failed: %s\n",
                             error.toUtf8().constData());
            QDir(temporary).removeRecursively();
            QFile::remove(pendingArchive_);
            finishDownload(false, error);
            return;
        }
        if (!writeManifest(*entry, temporary)) {
            if (debug) std::fprintf(stderr, "rona-cables: manifest write failed\n");
            QDir(temporary).removeRecursively();
            QFile::remove(pendingArchive_);
            finishDownload(false, QStringLiteral("plugin.json tidak bisa ditulis."));
            return;
        }
        if (debug) std::fprintf(stderr, "rona-cables: manifest written, moving into place\n");
        if (!moveIntoPlace(temporary, pluginDir(pendingId_), &error)) {
            if (debug)
                std::fprintf(stderr, "rona-cables: move failed: %s\n",
                             error.toUtf8().constData());
            QDir(temporary).removeRecursively();
            QFile::remove(pendingArchive_);
            finishDownload(false, error);
            return;
        }
        if (debug) std::fprintf(stderr, "rona-cables: installed\n");
        QFile::remove(pendingArchive_);

        Preferences::instance().plugins[pendingId_.toStdString()].enabled = true;
        Preferences::instance().plugins[pendingId_.toStdString()].version =
            entry->version.toStdString();
        Preferences::instance().save();
        emit pluginsChanged();
        finishDownload(true, {});
    });
}

void PluginManager::cancelDownload() {
    if (reply_) reply_->abort();
}

void PluginManager::finishDownload(bool ok, const QString& error) {
    auto finished = std::move(finishedCallback_);
    finishedCallback_ = nullptr;
    progressCallback_ = nullptr;
    pendingId_.clear();
    pendingArchive_.clear();
    if (reply_) {
        reply_->deleteLater();
        reply_ = nullptr;
    }
    if (finished) finished(ok, error);
}

} // namespace rona
