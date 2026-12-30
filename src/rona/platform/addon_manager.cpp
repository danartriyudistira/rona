#include "rona/platform/addon_manager.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <cctype>

#include <nlohmann/json.hpp>

#include <miniz.h>

#include "rona/platform/paths.h"

namespace rona::platform {
namespace {

using json = nlohmann::json;

bool looksLikeHtmlError(const QByteArray& data) {
    const QByteArray head = data.left(64).trimmed().toLower();
    return head.startsWith("<!doctype html") || head.startsWith("<html");
}

/// Rejects traversal, absolute paths, drive letters and Windows-reserved segments before a
/// zip is handed to the system extractor.
bool safeArchiveEntryPath(const QString& raw, QString* relativeOut) {
    QString name = raw;
    name.replace(QLatin1Char('\\'), QLatin1Char('/'));
    if (name.isEmpty() || name.startsWith(QLatin1Char('/'))) return false;
    if (name.size() >= 2 && name.at(1) == QLatin1Char(':')) return false;
    const QStringList parts = name.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    if (parts.isEmpty()) return false;
    static const QStringList reserved = {
        QStringLiteral("CON"),  QStringLiteral("PRN"),  QStringLiteral("AUX"),
        QStringLiteral("NUL"),  QStringLiteral("COM1"), QStringLiteral("COM2"),
        QStringLiteral("COM3"), QStringLiteral("COM4"), QStringLiteral("COM5"),
        QStringLiteral("COM6"), QStringLiteral("COM7"), QStringLiteral("COM8"),
        QStringLiteral("COM9"), QStringLiteral("LPT1"), QStringLiteral("LPT2"),
        QStringLiteral("LPT3"), QStringLiteral("LPT4"), QStringLiteral("LPT5"),
        QStringLiteral("LPT6"), QStringLiteral("LPT7"), QStringLiteral("LPT8"),
        QStringLiteral("LPT9")};
    QStringList clean;
    for (const QString& part : parts) {
        if (part == QStringLiteral(".")) continue;
        if (part == QStringLiteral("..")) return false;
        if (part.contains(QLatin1Char(':')) || part.contains(QChar(0))) return false;
        if (part.endsWith(QLatin1Char(' ')) || part.endsWith(QLatin1Char('.'))) return false;
        QString base = part;
        const int dot = base.indexOf(QLatin1Char('.'));
        if (dot >= 0) base.truncate(dot);
        if (reserved.contains(base.toUpper())) return false;
        clean.append(part);
    }
    if (clean.isEmpty()) return false;
    if (relativeOut) *relativeOut = clean.join(QLatin1Char('/'));
    return true;
}

QString powerShellQuote(QString text) {
    text.replace(QLatin1Char('\''), QStringLiteral("''"));
    return text;
}

} // namespace

AddonManager::AddonManager(QObject* parent) : QObject(parent) {
    network_ = new QNetworkAccessManager(this);
    connect(this, &AddonManager::progress, this,
            [this](const QString& id, int, const QString& message) {
                progressMessages_[id.toStdString()] = message;
            });
    loadState();
}

AddonManager::~AddonManager() {
    cancelled_ = true;
    if (reply_) {
        reply_->disconnect(this);
        reply_->abort();
    }
    if (file_) {
        file_->close();
        delete file_;
        file_ = nullptr;
    }
    cleanupActive();
}

QString AddonManager::addonsRoot() const {
    return QDir(Paths::settingsDir()).filePath(QStringLiteral("addons"));
}

QString AddonManager::stateFilePath() const {
    return QDir(Paths::settingsDir()).filePath(QStringLiteral("addons.json"));
}

void AddonManager::loadCatalog() {
    catalogError_.clear();
    QString path = qEnvironmentVariable("RONA_ADDONS_CATALOG").trimmed();
    if (path.isEmpty())
        path = QDir(Paths::resourceDir()).filePath(QStringLiteral("addons/catalog.json"));
    std::string error;
    catalog_ = core::loadAddonCatalogFile(path.toStdString(), &error);
    catalogError_ = QString::fromStdString(error);
    loadState();
    for (const core::AddonEntry& entry : catalog_.addons)
        emit changed(QString::fromStdString(entry.id));
}

void AddonManager::reloadState() {
    loadState();
    for (const core::AddonEntry& entry : catalog_.addons)
        emit changed(QString::fromStdString(entry.id));
}

void AddonManager::loadState() {
    states_.clear();
    QFile input(stateFilePath());
    if (!input.open(QIODevice::ReadOnly)) return;
    try {
        const json root = json::parse(input.readAll().toStdString());
        if (!root.is_object()) return;
        const auto addonsIt = root.find("addons");
        if (addonsIt == root.end() || !addonsIt->is_object()) return;
        for (const auto& [id, value] : addonsIt->items()) {
            if (!value.is_object()) continue;
            StateEntry state;
            state.version = value.value("version", std::string());
            state.directory = value.value("directory", std::string());
            state.executable = value.value("executable", std::string());
            state.installedAt = value.value("installedAt", std::string());
            state.source = value.value("source", std::string());
            state.hash = value.value("hash", std::string());
            state.enabled = value.value("enabled", true);
            // State files live in the user profile; never trust a tampered directory path.
            QString safeDir;
            const std::string prefix = id + "/";
            if (state.directory.rfind(prefix, 0) == 0 &&
                state.directory.find('\\') == std::string::npos &&
                state.directory.find("..") == std::string::npos &&
                safeArchiveEntryPath(QString::fromStdString(state.directory), &safeDir) &&
                safeDir == QString::fromStdString(state.directory))
                states_[id] = std::move(state);
        }
    } catch (const std::exception&) {
        states_.clear();
    }
}

bool AddonManager::saveState() const {
    try {
        json root = json::object();
        root["schemaVersion"] = 1;
        json addons = json::object();
        for (const auto& [id, state] : states_) {
            addons[id] = json{{"version", state.version},
                              {"directory", state.directory},
                              {"executable", state.executable},
                              {"installedAt", state.installedAt},
                              {"source", state.source},
                              {"hash", state.hash},
                              {"enabled", state.enabled}};
        }
        root["addons"] = std::move(addons);
        const std::string text = root.dump(2);
        QDir().mkpath(Paths::settingsDir());
        QSaveFile output(stateFilePath());
        if (!output.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
        output.write(text.data(), static_cast<qint64>(text.size()));
        return output.commit();
    } catch (const std::exception&) {
        return false;
    }
}

const core::AddonEntry* AddonManager::findEntry(const std::string& id) const {
    for (const core::AddonEntry& entry : catalog_.addons)
        if (entry.id == id) return &entry;
    return nullptr;
}

QString AddonManager::absoluteInstalledDir(const StateEntry& state) const {
    return QDir(addonsRoot()).filePath(QString::fromStdString(state.directory));
}

QString AddonManager::absoluteExecutablePath(const StateEntry& state) const {
    if (state.executable.empty()) return {};
    return QDir(absoluteInstalledDir(state)).filePath(QString::fromStdString(state.executable));
}

AddonManager::ViewState AddonManager::buildView(const core::AddonEntry& entry) const {
    ViewState view;
    view.id = QString::fromStdString(entry.id);
    view.name = QString::fromStdString(entry.name);
    view.version = QString::fromStdString(entry.version);
    view.author = QString::fromStdString(entry.author);
    view.description = QString::fromStdString(entry.description);
    view.homepage = QString::fromStdString(entry.homepage);
    view.license = QString::fromStdString(entry.license);
    view.platform = QString::fromStdString(core::currentAddonPlatform());
    const core::AddonAsset* asset =
        core::selectAddonAsset(entry, core::currentAddonPlatform());
    if (asset) {
        view.assetAvailable = true;
        view.assetFile = QString::fromStdString(asset->file);
        view.assetSize = asset->size;
        view.archiveKind = QString::fromStdString(core::addonArchiveKind(*asset));
    }
    if (auto it = states_.find(entry.id); it != states_.end()) {
        const StateEntry& state = it->second;
        const QString dir = absoluteInstalledDir(state);
        if (QFileInfo(dir).isDir()) {
            view.installed = true;
            view.installedVersion = QString::fromStdString(state.version);
            view.installedPath = dir;
            const QString executable = absoluteExecutablePath(state);
            if (!executable.isEmpty() && QFileInfo::exists(executable)) {
                view.executableFound = true;
                view.executablePath = executable;
            }
        }
    }
    view.busy = activeId_ == view.id;
    if (view.busy) {
        view.downloading = !activeTempPath_.isEmpty() && reply_ != nullptr;
        view.progress = received_ > 0 && asset && asset->size > 0
                            ? static_cast<int>(std::clamp(
                                  5.0 + 75.0 * static_cast<double>(received_) /
                                            static_cast<double>(asset->size),
                                  5.0, 80.0))
                            : 0;
    }
    if (auto err = errors_.find(entry.id); err != errors_.end()) view.error = err->second;
    if (auto msg = progressMessages_.find(entry.id); msg != progressMessages_.end())
        view.statusText = msg->second;
    if (!catalogError_.isEmpty() && catalog_.addons.empty())
        view.error = catalogError_;
    return view;
}

std::vector<AddonManager::ViewState> AddonManager::entries() const {
    std::vector<ViewState> out;
    out.reserve(catalog_.addons.size());
    for (const core::AddonEntry& entry : catalog_.addons) out.push_back(buildView(entry));
    return out;
}

AddonManager::ViewState AddonManager::entry(const QString& id) const {
    if (const core::AddonEntry* found = findEntry(id.toStdString())) return buildView(*found);
    ViewState empty;
    empty.id = id;
    return empty;
}

void AddonManager::beginDownload() {
    const core::AddonEntry* entry = findEntry(activeId_.toStdString());
    if (!entry) return;
    const core::AddonAsset* asset =
        core::selectAddonAsset(*entry, core::currentAddonPlatform());
    if (!asset) return;
    activeAsset_ = *asset;
    const QString downloadDir = QDir(Paths::cacheDir()).filePath(QStringLiteral("Addons"));
    QDir().mkpath(downloadDir);
    activeTempPath_ = QDir(downloadDir).filePath(
        QString::fromStdString(asset->file) + QStringLiteral(".part"));
    QFile::remove(activeTempPath_);
    received_ = 0;
    const QUrl url(QString::fromStdString(asset->url));
    // Local file URLs are used by offline catalogs and tests; HTTP(S) goes through QNAM.
    if (url.isLocalFile()) {
        localDownload_ = true;
        const QString source = url.toLocalFile();
        if (!QFileInfo(source).isFile() || !QFile::copy(source, activeTempPath_)) {
            setFailure(activeId_, QStringLiteral("File add-on lokal tidak dapat dibaca."));
            return;
        }
        received_ = QFileInfo(activeTempPath_).size();
        emit progress(activeId_, 80,
                      QStringLiteral("Mengunduh… %1 MB").arg(received_ / (1024.0 * 1024.0), 0,
                                                             'f', 1));
        emit changed(activeId_);
        const QString id = activeId_;
        QTimer::singleShot(0, this, [this, id] {
            if (cancelled_ || activeId_ != id) return;
            afterDownloadSucceeded();
        });
        return;
    }
    localDownload_ = false;
    file_ = new QFile(activeTempPath_, this);
    if (!file_->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        const QString failedId = activeId_;
        setFailure(failedId, QStringLiteral("Tidak dapat menulis file add-on sementara."));
        return;
    }
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Rona-AddonManager/1.0"));
    reply_ = network_->get(request);
    connect(reply_, &QNetworkReply::readyRead, this, [this] {
        if (!reply_ || !file_) return;
        const QByteArray chunk = reply_->readAll();
        if (looksLikeHtmlError(chunk) && received_ == 0) {
            // GitHub sometimes returns an HTML error page for a missing asset.
            pendingError_ = QStringLiteral("Server mengembalikan halaman HTML, bukan arsip add-on.");
            cancelled_ = true;
            reply_->abort();
            return;
        }
        file_->write(chunk);
        received_ += chunk.size();
        const int percent =
            activeAsset_.size > 0
                ? static_cast<int>(std::clamp(
                      5.0 + 75.0 * static_cast<double>(received_) /
                                  static_cast<double>(activeAsset_.size),
                      5.0, 80.0))
                : 40;
        emit progress(activeId_, percent, QStringLiteral("Mengunduh… %1 MB")
                                               .arg(received_ / (1024.0 * 1024.0), 0, 'f', 1));
        emit changed(activeId_);
    });
    connect(reply_, &QNetworkReply::downloadProgress, this, [this](qint64 received, qint64 total) {
        (void)total;
        if (received > received_) {
            received_ = received;
            const int percent =
                activeAsset_.size > 0
                    ? static_cast<int>(std::clamp(
                          5.0 + 75.0 * static_cast<double>(received_) /
                                      static_cast<double>(activeAsset_.size),
                          5.0, 80.0))
                    : 40;
            emit progress(activeId_, percent, QStringLiteral("Mengunduh… %1 MB")
                                                   .arg(received_ / (1024.0 * 1024.0), 0, 'f',
                                                        1));
            emit changed(activeId_);
        }
    });
    connect(reply_, &QNetworkReply::finished, this, [this] { onDownloadFinished(); });
    emit progress(activeId_, 5, QStringLiteral("Mengunduh…"));
    emit changed(activeId_);
}

void AddonManager::install(const QString& id) {
    if (!activeId_.isEmpty()) return;
    const core::AddonEntry* entry = findEntry(id.toStdString());
    if (!entry) return;
    const core::AddonAsset* asset =
        core::selectAddonAsset(*entry, core::currentAddonPlatform());
    if (!asset) {
        emit changed(id);
        return;
    }
    activeId_ = id;
    activeAsset_ = *asset;
    errors_.erase(id.toStdString());
    progressMessages_.erase(id.toStdString());
    cancelled_ = false;
    pendingError_.clear();
    received_ = 0;
    activeTempPath_.clear();
    activeStagingDir_.clear();
    activeFinalDir_.clear();
    emit progress(id, 2, QStringLiteral("Menyiapkan unduhan…"));
    emit changed(id);
    beginDownload();
}

void AddonManager::onDownloadFinished() {
    QNetworkReply* reply = reply_;
    reply_.clear();
    const QString id = activeId_;
    if (!reply) return;
    if (file_) {
        const QByteArray tail = reply->readAll();
        if (!cancelled_ && !tail.isEmpty()) file_->write(tail);
        file_->close();
        delete file_;
        file_ = nullptr;
    }
    const bool netError = reply->error() != QNetworkReply::NoError;
    const QString netErrorText = reply->errorString();
    reply->deleteLater();
    if (cancelled_ || id.isEmpty()) {
        if (!id.isEmpty()) {
            if (!pendingError_.isEmpty())
                setFailure(id, pendingError_);
            else {
                cleanupActive();
                activeId_.clear();
                emit progress(id, 0, QStringLiteral("Dibatalkan"));
                emit changed(id);
            }
        }
        return;
    }
    if (netError) {
        setFailure(id, QStringLiteral("Gagal mengunduh: %1").arg(netErrorText));
        return;
    }
    afterDownloadSucceeded();
}

void AddonManager::afterDownloadSucceeded() {
    const QString id = activeId_;
    if (id.isEmpty()) return;
    emit progress(id, 84, QStringLiteral("Memverifikasi paket…"));
    emit changed(id);
    QCoreApplication::processEvents();
    QString error;
    if (!verifyChecksum(activeTempPath_, activeAsset_, &error)) {
        setFailure(id, error);
        return;
    }
    verifyAndInstall();
}

bool AddonManager::verifyChecksum(const QString& path, const core::AddonAsset& asset,
                                  QString* error) const {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("File unduhan tidak dapat dibaca.");
        return false;
    }
    const qint64 actualSize = file.size();
    if (asset.size > 0 && actualSize != asset.size) {
        if (error)
            *error = QStringLiteral("Ukuran paket tidak sesuai (diharapkan %1 byte, didapat %2).")
                         .arg(asset.size)
                         .arg(actualSize);
        return false;
    }
    if (!asset.sha256.empty()) {
        QCryptographicHash hash(QCryptographicHash::Sha256);
        if (!hash.addData(&file)) {
            if (error) *error = QStringLiteral("Gagal menghitung SHA-256 paket.");
            return false;
        }
        const QString actual = QString::fromLatin1(hash.result().toHex());
        if (actual.compare(QString::fromStdString(asset.sha256), Qt::CaseInsensitive) != 0) {
            if (error) *error = QStringLiteral("Checksum SHA-256 tidak cocok — instalasi dibatalkan.");
            return false;
        }
    }
    return true;
}

bool AddonManager::validateArchive(const QString& path, const core::AddonAsset& asset,
                                   QString* error) const {
    const std::string kind = core::addonArchiveKind(asset);
    if (kind != "zip") {
        // tar.gz from the pinned catalog: list entries with the system tar and apply the
        // same traversal/absolute-path guard before extracting.
        const QString tarProgram = QStandardPaths::findExecutable(QStringLiteral("tar"));
        if (tarProgram.isEmpty()) {
            if (error) *error = QStringLiteral("Ekstraktor tar tidak tersedia di sistem.");
            return false;
        }
        QProcess process;
        process.start(tarProgram, {QStringLiteral("-tzf"), path});
        if (!process.waitForStarted(10000) || !process.waitForFinished(30000) ||
            process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
            if (error) *error = QStringLiteral("Arsip TAR.GZ add-on rusak atau tidak didukung.");
            return false;
        }
        const QByteArray listing = process.readAllStandardOutput();
        const QList<QByteArray> lines = listing.split('\n');
        int entries = 0;
        for (const QByteArray& rawLine : lines) {
            const QString line = QString::fromUtf8(rawLine).trimmed();
            if (line.isEmpty()) continue;
            ++entries;
            QString relative;
            if (!safeArchiveEntryPath(line, &relative)) {
                if (error) *error = QStringLiteral("Arsip add-on berisi path tidak aman.");
                return false;
            }
        }
        if (entries == 0 || entries > 50000) {
            if (error) *error = QStringLiteral("Jumlah entri arsip add-on tidak valid.");
            return false;
        }
        return true;
    }
    mz_zip_archive zip{};
    const QByteArray native = QDir::toNativeSeparators(path).toUtf8();
    if (!mz_zip_reader_init_file(&zip, native.constData(), 0)) {
        if (error) *error = QStringLiteral("Arsip ZIP add-on rusak atau tidak didukung.");
        return false;
    }
    const mz_uint count = mz_zip_reader_get_num_files(&zip);
    if (count == 0 || count > 50000) {
        mz_zip_reader_end(&zip);
        if (error) *error = QStringLiteral("Jumlah entri arsip add-on tidak valid.");
        return false;
    }
    mz_uint64 totalUncompressed = 0;
    for (mz_uint i = 0; i < count; ++i) {
        mz_zip_archive_file_stat stat{};
        if (!mz_zip_reader_file_stat(&zip, i, &stat)) {
            mz_zip_reader_end(&zip);
            if (error) *error = QStringLiteral("Entri ZIP add-on tidak dapat dibaca.");
            return false;
        }
        QString relative;
        const QByteArray entryName(stat.m_filename);
        const bool isDirectoryEntry =
            stat.m_is_directory ||
            (entryName.endsWith('/') && entryName != "/");
        if (!safeArchiveEntryPath(QString::fromUtf8(entryName), &relative)) {
            mz_zip_reader_end(&zip);
            if (error) *error = QStringLiteral("Arsip add-on berisi path tidak aman.");
            return false;
        }
        if (isDirectoryEntry) continue;
        totalUncompressed += stat.m_uncomp_size;
        if (totalUncompressed > (2ull << 30)) {
            mz_zip_reader_end(&zip);
            if (error) *error = QStringLiteral("Isi arsip add-on terlalu besar.");
            return false;
        }
    }
    mz_zip_reader_end(&zip);
    return true;
}

bool AddonManager::extractArchive(const QString& archive, const QString& destination,
                                  const core::AddonAsset& asset, QString* error) const {
    QDir().mkpath(destination);
    const std::string kind = core::addonArchiveKind(asset);
    QString program;
    QStringList arguments;
#if defined(_WIN32)
    if (kind == "zip") {
        program = QStringLiteral("powershell.exe");
        const QString script =
            QStringLiteral("Expand-Archive -LiteralPath '%1' -DestinationPath '%2' -Force")
                .arg(powerShellQuote(QDir::toNativeSeparators(archive)),
                     powerShellQuote(QDir::toNativeSeparators(destination)));
        arguments = {QStringLiteral("-NoProfile"), QStringLiteral("-ExecutionPolicy"),
                     QStringLiteral("Bypass"), QStringLiteral("-Command"), script};
    } else {
        program = QStringLiteral("tar.exe");
        arguments = {QStringLiteral("-xzf"), archive, QStringLiteral("-C"), destination};
    }
#elif defined(__APPLE__)
    if (kind == "zip") {
        program = QStringLiteral("/usr/bin/ditto");
        arguments = {QStringLiteral("-x"), QStringLiteral("-k"), archive, destination};
    } else {
        program = QStringLiteral("/usr/bin/tar");
        arguments = {QStringLiteral("-xzf"), archive, QStringLiteral("-C"), destination};
    }
#else
    if (kind == "zip") {
        program = QStringLiteral("unzip");
        arguments = {QStringLiteral("-q"), QStringLiteral("-o"), archive, QStringLiteral("-d"),
                     destination};
    } else {
        program = QStringLiteral("tar");
        arguments = {QStringLiteral("-xzf"), archive, QStringLiteral("-C"), destination};
    }
#endif
    QProcess process;
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(program, arguments);
    if (!process.waitForStarted(10000)) {
        if (error) *error = QStringLiteral("Gagal menjalankan ekstraktor arsip add-on.");
        return false;
    }
    if (!process.waitForFinished(180000) || process.exitStatus() != QProcess::NormalExit ||
        process.exitCode() != 0) {
        if (error)
            *error = QStringLiteral("Gagal mengekstrak arsip add-on: %1")
                         .arg(QString::fromLocal8Bit(process.readAll()).trimmed());
        return false;
    }
    // Keep downloaded archives from carrying the macOS quarantine flag into the add-on app.
#if defined(__APPLE__)
    QProcess xattr;
    xattr.start(QStringLiteral("/usr/bin/xattr"),
                {QStringLiteral("-dr"), QStringLiteral("com.apple.quarantine"), destination});
    xattr.waitForFinished(10000);
#endif
    return true;
}

QString AddonManager::findExecutable(const QString& directory) const {
    QDir root(directory);
    if (!root.exists()) return {};
#if defined(__APPLE__)
    QDirIterator it(directory, QDir::Dirs | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        if (!path.endsWith(QStringLiteral(".app"), Qt::CaseInsensitive)) continue;
        const QString macosDir = QDir(path).filePath(QStringLiteral("Contents/MacOS"));
        const QStringList binaries = QDir(macosDir).entryList(QDir::Files | QDir::Executable);
        if (!binaries.isEmpty()) return root.relativeFilePath(path);
        // Some archives lose the executable bit on extraction; the bundle is still launchable
        // through LaunchServices (QDesktopServices::openUrl).
        if (!QDir(macosDir).entryList(QDir::Files).isEmpty()) return root.relativeFilePath(path);
    }
    return {};
#elif defined(_WIN32)
    QStringList candidates;
    QDirIterator it(directory, {QStringLiteral("*.exe")}, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) candidates << it.next();
    std::sort(candidates.begin(), candidates.end(), [](const QString& a, const QString& b) {
        const bool ap = a.contains(QStringLiteral("p0rt4l"), Qt::CaseInsensitive);
        const bool bp = b.contains(QStringLiteral("p0rt4l"), Qt::CaseInsensitive);
        if (ap != bp) return ap;
        return a.size() < b.size();
    });
    if (candidates.isEmpty()) return {};
    return root.relativeFilePath(candidates.front());
#else
    QStringList candidates;
    QDirIterator it(directory, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QFileInfo info(it.next());
        if (info.isExecutable() && !info.suffix().isEmpty()) candidates << info.filePath();
    }
    if (candidates.isEmpty()) return {};
    return root.relativeFilePath(candidates.front());
#endif
}

void AddonManager::verifyAndInstall() {
    const QString id = activeId_;
    const std::string idStd = id.toStdString();
    const core::AddonEntry* entry = findEntry(idStd);
    if (!entry) {
        setFailure(id, QStringLiteral("Add-on tidak ditemukan di katalog."));
        return;
    }
    QString error;
    if (!validateArchive(activeTempPath_, activeAsset_, &error)) {
        setFailure(id, error);
        return;
    }
    QDir().mkpath(addonsRoot());
    activeStagingDir_ = QDir(addonsRoot()).filePath(
        QStringLiteral(".staging-%1-%2").arg(id).arg(QCoreApplication::applicationPid()));
    QDir(activeStagingDir_).removeRecursively();
    emit progress(id, 88, QStringLiteral("Mengekstrak paket…"));
    emit changed(id);
    QCoreApplication::processEvents();
    if (!extractArchive(activeTempPath_, activeStagingDir_, activeAsset_, &error)) {
        setFailure(id, error);
        return;
    }
    const QString executable = findExecutable(activeStagingDir_);
    // P0RT4L (and future runnable add-ons) must contain an executable/app; content-only
    // add-ons are accepted when the archive is non-empty.
    if (executable.isEmpty() && QDir(activeStagingDir_).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty()) {
        setFailure(id, QStringLiteral("Arsip add-on kosong setelah diekstrak."));
        return;
    }
    activeFinalDir_ = QDir(addonsRoot()).filePath(
        QStringLiteral("%1/%2").arg(id, QString::fromStdString(entry->version)));
    QDir parent = QFileInfo(activeFinalDir_).dir();
    QDir().mkpath(parent.absolutePath());
    if (QDir(activeFinalDir_).exists()) QDir(activeFinalDir_).removeRecursively();
    if (!QDir().rename(activeStagingDir_, activeFinalDir_)) {
        setFailure(id, QStringLiteral("Gagal memindahkan add-on ke folder terpasang."));
        return;
    }
    activeStagingDir_.clear();
    // Drop older versions of the same add-on after a successful update.
    const QString addonDir = QDir(addonsRoot()).filePath(id);
    const QString currentName = QFileInfo(activeFinalDir_).fileName();
    QDirIterator oldIt(addonDir, QDir::Dirs | QDir::NoDotAndDotDot);
    while (oldIt.hasNext()) {
        const QString old = oldIt.next();
        if (QFileInfo(old).fileName() != currentName) QDir(old).removeRecursively();
    }
    StateEntry state;
    state.version = entry->version;
    state.directory = QStringLiteral("%1/%2").arg(id, QString::fromStdString(entry->version)).toStdString();
    state.executable = executable.toStdString();
    state.installedAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toStdString();
    state.source = entry->homepage;
    state.hash = activeAsset_.sha256;
    state.enabled = true;
    states_[idStd] = state;
    saveState();
    cleanupActive();
    activeId_.clear();
    emit progress(id, 100, QStringLiteral("Terpasang"));
    emit changed(id);
}

void AddonManager::setFailure(const QString& id, const QString& message) {
    cleanupActive();
    activeId_.clear();
    errors_[id.toStdString()] = message;
    emit progress(id, 0, message);
    emit changed(id);
}

void AddonManager::cleanupActive() {
    if (file_) {
        file_->close();
        delete file_;
        file_ = nullptr;
    }
    if (!activeTempPath_.isEmpty()) QFile::remove(activeTempPath_);
    if (!activeStagingDir_.isEmpty() && QDir(activeStagingDir_).exists())
        QDir(activeStagingDir_).removeRecursively();
    activeStagingDir_.clear();
    activeTempPath_.clear();
}

void AddonManager::cancel(const QString& id) {
    if (activeId_ != id) return;
    cancelled_ = true;
    pendingError_.clear();
    if (reply_) {
        reply_->disconnect(this);
        reply_->abort();
        reply_->deleteLater();
        reply_.clear();
    }
    cleanupActive();
    activeId_.clear();
    emit progress(id, 0, QStringLiteral("Dibatalkan"));
    emit changed(id);
}

void AddonManager::uninstall(const QString& id) {
    if (activeId_ == id) {
        cancel(id);
        return;
    }
    const std::string idStd = id.toStdString();
    auto it = states_.find(idStd);
    if (it != states_.end()) {
        const QString dir = absoluteInstalledDir(it->second);
        if (QDir(dir).exists()) QDir(dir).removeRecursively();
        states_.erase(it);
    }
    const QString addonDir = QDir(addonsRoot()).filePath(id);
    if (QDir(addonDir).exists()) QDir(addonDir).removeRecursively();
    errors_.erase(idStd);
    progressMessages_.erase(idStd);
    saveState();
    emit changed(id);
}

void AddonManager::openAddon(const QString& id) {
    auto it = states_.find(id.toStdString());
    if (it == states_.end()) return;
    const QString path = absoluteExecutablePath(it->second);
    if (path.isEmpty() || !QFileInfo::exists(path)) return;
    const QFileInfo info(path);
    if (info.isDir() || path.endsWith(QStringLiteral(".app"), Qt::CaseInsensitive)) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(path));
        return;
    }
    QProcess::startDetached(path, {}, info.absolutePath());
}

} // namespace rona::platform
