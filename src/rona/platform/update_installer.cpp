#include "rona/platform/update_installer.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUrl>

#include <algorithm>

namespace rona {

UpdateInstaller::UpdateInstaller(QObject* parent) : QObject(parent) {
    network_ = new QNetworkAccessManager(this);
}

UpdateInstaller::~UpdateInstaller() {
    if (reply_) {
        reply_->disconnect(this);
        reply_->abort();
    }
    if (file_) {
        file_->close();
        delete file_;
        file_ = nullptr;
    }
    // Remove leftover staging directory when the update was not installed. After the
    // swap helper was launched it owns the staging directory and removes it itself.
    if (!handedOff_ && !stagingRoot_.isEmpty() && QDir(stagingRoot_).exists()) {
        QDir(stagingRoot_).removeRecursively();
    }
}

QString UpdateInstaller::sha256OfFile(const QString& path, bool* ok) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (ok) *ok = false;
        return {};
    }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&file)) {
        if (ok) *ok = false;
        return {};
    }
    if (ok) *ok = true;
    return QString::fromLatin1(hash.result().toHex());
}

QString UpdateInstaller::currentAppBundlePath() const {
    const QString testOverride = qEnvironmentVariable("RONA_UPDATE_TEST_APP_BUNDLE");
    if (!testOverride.isEmpty()) return testOverride;
    QDir dir(QCoreApplication::applicationDirPath());
    // .../Rona.app/Contents/MacOS -> .../Rona.app
    if (dir.dirName() == QStringLiteral("MacOS")) {
        dir.cdUp(); // Contents
        if (dir.dirName() == QStringLiteral("Contents")) dir.cdUp(); // Rona.app
    }
    return dir.absolutePath();
}

void UpdateInstaller::start(const UpdateInfo& info) {
    if (working_ || ready_) return;
    if (info.assetUrl.isEmpty()) {
        emit finished(false, QStringLiteral("Rilis ini tidak memiliki paket update untuk macOS."));
        return;
    }
#if !defined(__APPLE__)
    Q_UNUSED(info);
    emit finished(false, QStringLiteral("Update otomatis in-app saat ini tersedia di macOS."));
    return;
#else
    info_ = info;
    cancelled_ = false;
    working_ = true;
    ready_ = false;
    appBundlePath_ = currentAppBundlePath();
    if (!appBundlePath_.endsWith(QStringLiteral(".app")) ||
        !QFileInfo::exists(appBundlePath_ + QStringLiteral("/Contents/MacOS/rona"))) {
        fail(QStringLiteral("Aplikasi ini tidak dijalankan dari bundle Rona.app; update "
                            "otomatis tidak dapat mengganti bundle."));
        return;
    }
    const QString parentDir = QFileInfo(appBundlePath_).absolutePath();
    stagingRoot_ =
        parentDir + QStringLiteral("/.rona-update-") + QString::number(QCoreApplication::applicationPid());
    backupPath_ = parentDir + QStringLiteral("/.rona-update-backup-") +
                  QString::number(QCoreApplication::applicationPid());
    QDir(stagingRoot_).removeRecursively();
    if (!QDir().mkpath(stagingRoot_)) {
        fail(QStringLiteral("Folder aplikasi tidak dapat ditulis (%1). Pindahkan Rona.app ke "
                            "folder yang dapat ditulis (mis. Applications) lalu coba lagi.")
                 .arg(parentDir));
        return;
    }
    zipPath_ = stagingRoot_ + QStringLiteral("/update.zip");
    emit progress(1, QStringLiteral("Menyiapkan update %1...").arg(info_.releaseTag));
    beginChecksumDownload();
#endif
}

void UpdateInstaller::beginChecksumDownload() {
    if (!info_.sha256Url.isEmpty()) {
        emit progress(2, QStringLiteral("Mengunduh checksum..."));
        QNetworkRequest request(QUrl(info_.sha256Url));
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                             QNetworkRequest::NoLessSafeRedirectPolicy);
        reply_ = network_->get(request);
        connect(reply_, &QNetworkReply::finished, this, [this] { onChecksumFinished(); });
        return;
    }
    if (!info_.sha256.trimmed().isEmpty()) {
        expectedSha_ = info_.sha256.trimmed().toLower();
        beginZipDownload();
        return;
    }
    fail(QStringLiteral("Checksum SHA-256 untuk paket update tidak tersedia; update dibatalkan."));
}

void UpdateInstaller::onChecksumFinished() {
    if (!reply_) return;
    QNetworkReply* reply = reply_;
    reply_.clear();
    const QByteArray body = reply->isOpen() ? reply->readAll() : QByteArray();
    reply->deleteLater();
    if (cancelled_) {
        fail(QStringLiteral("Update dibatalkan."));
        return;
    }
    if (reply->error() != QNetworkReply::NoError) {
        fail(QStringLiteral("Gagal mengunduh checksum: %1").arg(reply->errorString()));
        return;
    }
    const QString text = QString::fromUtf8(body).trimmed();
    const QString first = text.section(QRegularExpression(QStringLiteral("\\s+")), 0, 0).trimmed();
    bool valid = first.size() == 64;
    for (const QChar c : first) {
        if (!c.isDigit() && !(c.toLower() >= QLatin1Char('a') && c.toLower() <= QLatin1Char('f'))) {
            valid = false;
            break;
        }
    }
    if (!valid) {
        fail(QStringLiteral("File checksum tidak valid."));
        return;
    }
    expectedSha_ = first.toLower();
    beginZipDownload();
}

void UpdateInstaller::beginZipDownload() {
    if (cancelled_) {
        fail(QStringLiteral("Update dibatalkan."));
        return;
    }
    QFile::remove(zipPath_);
    file_ = new QFile(zipPath_, this);
    if (!file_->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        fail(QStringLiteral("Tidak dapat menulis file update sementara: %1").arg(zipPath_));
        return;
    }
    downloadTotal_ = info_.assetSize;
    downloadReceived_ = 0;
    QNetworkRequest request(QUrl(info_.assetUrl));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("Rona-AV-Sequencer/") + UpdateChecker::currentVersion());
    reply_ = network_->get(request);
    connect(reply_, &QNetworkReply::readyRead, this, [this] {
        if (!reply_ || !file_) return;
        const QByteArray chunk = reply_->readAll();
        downloadReceived_ += chunk.size();
        file_->write(chunk);
        if (downloadTotal_ > 0) {
            const int pct = static_cast<int>(
                std::clamp(5.0 + 75.0 * static_cast<double>(downloadReceived_) /
                                      static_cast<double>(downloadTotal_), 5.0, 80.0));
            emit progress(pct, QStringLiteral("Mengunduh update... %1 / %2 MB")
                                   .arg(downloadReceived_ / (1024.0 * 1024.0), 0, 'f', 1)
                                   .arg(downloadTotal_ / (1024.0 * 1024.0), 0, 'f', 1));
        }
    });
    connect(reply_, &QNetworkReply::downloadProgress, this, [this](qint64 received, qint64 total) {
        if (total > 0) downloadTotal_ = total;
        downloadReceived_ = std::max(downloadReceived_, received);
        if (downloadTotal_ > 0) {
            const int pct = static_cast<int>(
                std::clamp(5.0 + 75.0 * static_cast<double>(downloadReceived_) /
                                      static_cast<double>(downloadTotal_), 5.0, 80.0));
            emit progress(pct, QStringLiteral("Mengunduh update... %1 / %2 MB")
                                   .arg(downloadReceived_ / (1024.0 * 1024.0), 0, 'f', 1)
                                   .arg(downloadTotal_ / (1024.0 * 1024.0), 0, 'f', 1));
        }
    });
    connect(reply_, &QNetworkReply::finished, this, [this] { onZipFinished(); });
}

void UpdateInstaller::onZipFinished() {
    if (!reply_) return;
    QNetworkReply* reply = reply_;
    reply_.clear();
    if (file_) {
        const QByteArray tail = reply->readAll();
        if (!tail.isEmpty()) file_->write(tail);
        file_->close();
        delete file_;
        file_ = nullptr;
    }
    reply->deleteLater();
    if (cancelled_) {
        fail(QStringLiteral("Update dibatalkan."));
        return;
    }
    if (reply->error() != QNetworkReply::NoError) {
        fail(QStringLiteral("Gagal mengunduh paket update: %1").arg(reply->errorString()));
        return;
    }
    const qint64 size = QFileInfo(zipPath_).size();
    if (size <= 0) {
        fail(QStringLiteral("Paket update kosong atau gagal diunduh."));
        return;
    }
    if (info_.assetSize > 0 && size != info_.assetSize) {
        fail(QStringLiteral("Ukuran paket update tidak sesuai (diharapkan %1 byte, didapat %2).")
                 .arg(info_.assetSize)
                 .arg(size));
        return;
    }
    emit progress(82, QStringLiteral("Memverifikasi SHA-256..."));
    bool hashOk = false;
    const QString actual = sha256OfFile(zipPath_, &hashOk);
    if (!hashOk || actual.compare(expectedSha_, Qt::CaseInsensitive) != 0) {
        fail(QStringLiteral("Checksum SHA-256 tidak cocok — update dibatalkan demi keamanan."));
        return;
    }
    extractAndVerify();
}

void UpdateInstaller::extractAndVerify() {
#if !defined(__APPLE__)
    fail(QStringLiteral("Update otomatis in-app saat ini tersedia di macOS."));
#else
    emit progress(86, QStringLiteral("Mengekstrak paket update..."));
    QCoreApplication::processEvents();
    if (cancelled_) {
        fail(QStringLiteral("Update dibatalkan."));
        return;
    }
    const QString extractDir = stagingRoot_ + QStringLiteral("/extracted");
    QDir(extractDir).removeRecursively();
    QProcess ditto;
    ditto.start(QStringLiteral("/usr/bin/ditto"),
                {QStringLiteral("-x"), QStringLiteral("-k"), zipPath_, extractDir});
    if (!ditto.waitForStarted(5000) || !ditto.waitForFinished(180000) ||
        ditto.exitStatus() != QProcess::NormalExit || ditto.exitCode() != 0) {
        fail(QStringLiteral("Gagal mengekstrak paket update: %1")
                 .arg(QString::fromLocal8Bit(ditto.readAllStandardError()).trimmed()));
        return;
    }
    QString found;
    QDirIterator it(extractDir, QDir::Dirs | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        if (QFileInfo(path).fileName() == QStringLiteral("Rona.app") &&
            QFileInfo::exists(path + QStringLiteral("/Contents/MacOS/rona"))) {
            found = path;
            break;
        }
    }
    if (found.isEmpty()) {
        fail(QStringLiteral("Paket update tidak berisi Rona.app."));
        return;
    }
    if (!QFileInfo::exists(found + QStringLiteral("/Contents/MacOS/ffmpeg"))) {
        fail(QStringLiteral("Paket update tidak lengkap (ffmpeg tidak ditemukan)."));
        return;
    }
    emit progress(93, QStringLiteral("Memeriksa tanda tangan & versi..."));
    QCoreApplication::processEvents();
    QProcess verify;
    verify.start(QStringLiteral("/usr/bin/codesign"),
                 {QStringLiteral("--verify"), QStringLiteral("--deep"), QStringLiteral("--strict"),
                  found});
    if (!verify.waitForStarted(5000) || !verify.waitForFinished(120000) ||
        verify.exitStatus() != QProcess::NormalExit || verify.exitCode() != 0) {
        fail(QStringLiteral("Verifikasi tanda tangan paket update gagal."));
        return;
    }
    if (!info_.releaseVersion.isEmpty()) {
        QProcess plist;
        plist.start(QStringLiteral("/usr/libexec/PlistBuddy"),
                    {QStringLiteral("-c"),
                     QStringLiteral("Print :CFBundleShortVersionString"),
                     found + QStringLiteral("/Contents/Info.plist")});
        if (plist.waitForStarted(3000) && plist.waitForFinished(5000) &&
            plist.exitStatus() == QProcess::NormalExit && plist.exitCode() == 0) {
            const QString version =
                QString::fromUtf8(plist.readAllStandardOutput()).trimmed();
            if (!version.isEmpty() && version != info_.releaseVersion) {
                fail(QStringLiteral("Versi paket update tidak cocok (paket %1, diharapkan %2).")
                         .arg(version, info_.releaseVersion));
                return;
            }
        }
    }
    stagedAppPath_ = found;
    working_ = false;
    ready_ = true;
    emit progress(100, QStringLiteral("Update siap dipasang."));
    emit finished(true, QStringLiteral("Paket update %1 siap dipasang.").arg(info_.releaseTag));
#endif
}

void UpdateInstaller::cancel() {
    if (!working_) return;
    cancelled_ = true;
    if (reply_) {
        reply_->disconnect(this);
        reply_->abort();
        reply_->deleteLater();
        reply_.clear();
    }
    if (file_) {
        file_->close();
        delete file_;
        file_ = nullptr;
    }
    working_ = false;
    cleanupStaging();
    emit finished(false, QStringLiteral("Update dibatalkan."));
}

void UpdateInstaller::fail(const QString& message) {
    if (!working_ && ready_) return;
    working_ = false;
    ready_ = false;
    cleanupStaging();
    emit finished(false, message);
}

void UpdateInstaller::succeed(const QString& message) {
    working_ = false;
    emit finished(true, message);
}

void UpdateInstaller::cleanupStaging() {
    if (!stagingRoot_.isEmpty() && QDir(stagingRoot_).exists())
        QDir(stagingRoot_).removeRecursively();
    QFile::remove(zipPath_);
    stagedAppPath_.clear();
}

bool UpdateInstaller::installAndRestart(QString* error) {
#if !defined(__APPLE__)
    if (error) *error = QStringLiteral("Update otomatis in-app saat ini tersedia di macOS.");
    return false;
#else
    if (!ready_ || stagedAppPath_.isEmpty() || !QDir(stagedAppPath_).exists()) {
        if (error) *error = QStringLiteral("Paket update belum siap dipasang.");
        return false;
    }
    const QString parentDir = QFileInfo(appBundlePath_).absolutePath();
    scriptPath_ = QDir::tempPath() + QStringLiteral("/rona-update-swap-") +
                  QString::number(QCoreApplication::applicationPid()) + QStringLiteral(".sh");
    QFile script(scriptPath_);
    if (!script.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error) *error = QStringLiteral("Tidak dapat menulis helper update.");
        return false;
    }
    const QByteArray body = R"SH(#!/bin/bash
set -u
APP="$1"
NEW="$2"
BACKUP="$3"
PID="$4"
CLEAN="$5"
for i in $(seq 1 300); do
  kill -0 "$PID" 2>/dev/null || break
  sleep 0.1
done
rm -rf "$BACKUP"
if ! mv "$APP" "$BACKUP"; then
  open -n "$APP" >/dev/null 2>&1 || true
  rm -f "$0"
  exit 1
fi
if mv "$NEW" "$APP"; then
  xattr -dr com.apple.quarantine "$APP" >/dev/null 2>&1 || true
  rm -rf "$BACKUP"
  rm -rf "$CLEAN"
  open -n "$APP" >/dev/null 2>&1 || true
  rm -f "$0"
  exit 0
else
  rm -rf "$APP"
  mv "$BACKUP" "$APP" >/dev/null 2>&1 || true
  rm -rf "$CLEAN"
  open -n "$APP" >/dev/null 2>&1 || true
  rm -f "$0"
  exit 1
fi
)SH";
    script.write(body);
    script.close();
    script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                          QFileDevice::ExeOwner);
    const bool started = QProcess::startDetached(
        QStringLiteral("/bin/bash"),
        {scriptPath_, appBundlePath_, stagedAppPath_, backupPath_,
         QString::number(QCoreApplication::applicationPid()), stagingRoot_});
    if (!started) {
        if (error)
            *error = QStringLiteral("Gagal menjalankan helper update (%1; folder: %2).")
                         .arg(scriptPath_, parentDir);
        return false;
    }
    handedOff_ = true;
    return true;
#endif
}

} // namespace rona
