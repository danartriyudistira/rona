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
#include <QStringList>
#include <QUrl>

#include <algorithm>
#include <limits>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winver.h>
#include <miniz.h>
#endif

namespace rona {

namespace {

#if defined(_WIN32)

QString windowsFileVersionString(const QString& path) {
    const QString nativePath = QDir::toNativeSeparators(path);
    const std::wstring widePath = nativePath.toStdWString();
    DWORD dummy = 0;
    const DWORD size = GetFileVersionInfoSizeW(widePath.c_str(), &dummy);
    if (size == 0) return {};
    std::vector<BYTE> data(size);
    if (!GetFileVersionInfoW(widePath.c_str(), 0, size, data.data())) return {};

    auto query = [&](const QString& block) -> QString {
        LPVOID value = nullptr;
        UINT length = 0;
        const std::wstring wideBlock = block.toStdWString();
        if (!VerQueryValueW(data.data(), wideBlock.c_str(), &value, &length) || !value ||
            length == 0) {
            return {};
        }
        return QString::fromWCharArray(static_cast<const wchar_t*>(value)).trimmed();
    };

    struct Translation {
        WORD language;
        WORD codePage;
    };
    LPVOID translationsPtr = nullptr;
    UINT translationsSize = 0;
    if (VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation", &translationsPtr,
                       &translationsSize) &&
        translationsPtr) {
        const auto* translations = static_cast<const Translation*>(translationsPtr);
        const UINT count = translationsSize / sizeof(Translation);
        for (UINT i = 0; i < count; ++i) {
            const QString prefix =
                QStringLiteral("\\StringFileInfo\\%1%2\\")
                    .arg(translations[i].language, 4, 16, QLatin1Char('0'))
                    .arg(translations[i].codePage, 4, 16, QLatin1Char('0'));
            QString version = query(prefix + QStringLiteral("FileVersion"));
            if (version.isEmpty()) version = query(prefix + QStringLiteral("ProductVersion"));
            if (!version.isEmpty()) return version;
        }
    }
    QString version = query(QStringLiteral("\\StringFileInfo\\040904b0\\FileVersion"));
    if (version.isEmpty())
        version = query(QStringLiteral("\\StringFileInfo\\040904b0\\ProductVersion"));
    if (!version.isEmpty()) return version;

    VS_FIXEDFILEINFO* fixed = nullptr;
    UINT fixedSize = 0;
    if (VerQueryValueW(data.data(), L"\\", reinterpret_cast<LPVOID*>(&fixed), &fixedSize) &&
        fixed && fixedSize >= sizeof(VS_FIXEDFILEINFO)) {
        return QStringLiteral("%1.%2.%3.%4")
            .arg(HIWORD(fixed->dwFileVersionMS))
            .arg(LOWORD(fixed->dwFileVersionMS))
            .arg(HIWORD(fixed->dwFileVersionLS))
            .arg(LOWORD(fixed->dwFileVersionLS));
    }
    return {};
}

/// Compares dotted numeric versions, treating missing trailing components as zero
/// (Inno Setup installers report e.g. "0.2.8.0" while releases use "0.2.8").
bool packageVersionMatches(const QString& packageVersion, const QString& expected) {
    auto parts = [](const QString& text) {
        std::vector<int> out;
        const QStringList pieces = text.split(QLatin1Char('.'));
        for (const QString& piece : pieces) {
            QString digits;
            for (const QChar c : piece) {
                if (!c.isDigit()) break;
                digits += c;
            }
            if (digits.isEmpty()) break;
            out.push_back(digits.toInt());
        }
        return out;
    };
    std::vector<int> a = parts(packageVersion);
    std::vector<int> b = parts(expected);
    if (a.empty() || b.empty()) return false;
    while (a.size() < b.size()) a.push_back(0);
    while (b.size() < a.size()) b.push_back(0);
    return a == b;
}

bool safeZipEntryPath(const QString& rawName, QString* relativeOut) {
    QString name = rawName;
    name.replace(QLatin1Char('\\'), QLatin1Char('/'));
    if (name.isEmpty() || name.startsWith(QLatin1Char('/'))) return false;
    if (name.size() >= 2 && name.at(1) == QLatin1Char(':')) return false;
    const QStringList parts = name.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    QStringList clean;
    clean.reserve(parts.size());
    static const QStringList kReservedDeviceNames = {
        QStringLiteral("CON"),  QStringLiteral("PRN"),  QStringLiteral("AUX"),
        QStringLiteral("NUL"),  QStringLiteral("COM1"), QStringLiteral("COM2"),
        QStringLiteral("COM3"), QStringLiteral("COM4"), QStringLiteral("COM5"),
        QStringLiteral("COM6"), QStringLiteral("COM7"), QStringLiteral("COM8"),
        QStringLiteral("COM9"), QStringLiteral("LPT1"), QStringLiteral("LPT2"),
        QStringLiteral("LPT3"), QStringLiteral("LPT4"), QStringLiteral("LPT5"),
        QStringLiteral("LPT6"), QStringLiteral("LPT7"), QStringLiteral("LPT8"),
        QStringLiteral("LPT9")};
    for (const QString& part : parts) {
        if (part == QStringLiteral(".")) continue;
        if (part == QStringLiteral("..")) return false;
        if (part.contains(QLatin1Char(':')) || part.contains(QChar(0))) return false;
        // Win32 strips trailing spaces/dots from path components; reject them so a
        // component like ".. " or "..." can never be normalized into a parent traversal.
        if (part.endsWith(QLatin1Char(' ')) || part.endsWith(QLatin1Char('.'))) return false;
        QString base = part;
        const int dot = base.indexOf(QLatin1Char('.'));
        if (dot >= 0) base.truncate(dot);
        if (kReservedDeviceNames.contains(base.toUpper())) return false;
        clean.append(part);
    }
    if (clean.isEmpty()) return false;
    *relativeOut = clean.join(QLatin1Char('/'));
    return true;
}

struct ZipExtractSink {
    QFile* file = nullptr;
    bool ok = false;
};

size_t zipExtractWriteCallback(void* opaque, mz_uint64 fileOfs, const void* buffer, size_t size) {
    auto* sink = static_cast<ZipExtractSink*>(opaque);
    if (!sink || !sink->file || !sink->ok) return 0;
    if (fileOfs > static_cast<mz_uint64>(std::numeric_limits<qint64>::max())) return 0;
    const qint64 offset = static_cast<qint64>(fileOfs);
    if (sink->file->pos() != offset && !sink->file->seek(offset)) {
        sink->ok = false;
        return 0;
    }
    const qint64 written =
        sink->file->write(static_cast<const char*>(buffer), static_cast<qint64>(size));
    if (written != static_cast<qint64>(size)) {
        sink->ok = false;
        return written > 0 ? static_cast<size_t>(written) : 0;
    }
    return size;
}

bool extractZipSafely(const QString& zipPath, const QString& extractDir, QString* error) {
    mz_zip_archive zip{};
    if (!mz_zip_reader_init_file(&zip, zipPath.toUtf8().constData(), 0)) {
        if (error) *error = QStringLiteral("Paket update bukan arsip ZIP yang valid.");
        return false;
    }
    const QString rootAbs = QDir(extractDir).absolutePath();
    const QString rootPrefix =
        rootAbs.endsWith(QLatin1Char('/')) ? rootAbs : rootAbs + QLatin1Char('/');
    constexpr mz_uint64 kMaxExtractedBytes = 12ULL * 1024ULL * 1024ULL * 1024ULL;
    mz_uint64 totalUncompressed = 0;
    bool ok = true;
    const mz_uint count = mz_zip_reader_get_num_files(&zip);
    for (mz_uint i = 0; i < count; ++i) {
        char nameBuffer[1024]{};
        if (mz_zip_reader_get_filename(&zip, i, nameBuffer, sizeof(nameBuffer)) == 0) {
            ok = false;
            if (error) *error = QStringLiteral("Nama file di dalam paket update tidak valid.");
            break;
        }
        const QString rawName = QString::fromUtf8(nameBuffer);
        QString relative;
        if (!safeZipEntryPath(rawName, &relative)) {
            ok = false;
            if (error) {
                *error = QStringLiteral("Paket update berisi path tidak aman (%1).").arg(rawName);
            }
            break;
        }
        const QString target = QDir::cleanPath(rootAbs + QLatin1Char('/') + relative);
        if (!target.startsWith(rootPrefix, Qt::CaseInsensitive)) {
            ok = false;
            if (error) {
                *error = QStringLiteral("Paket update berisi path di luar folder staging (%1).")
                             .arg(rawName);
            }
            break;
        }
        const bool isDirectory =
            mz_zip_reader_is_file_a_directory(&zip, i) == MZ_TRUE ||
            rawName.endsWith(QLatin1Char('/')) || rawName.endsWith(QLatin1Char('\\'));
        if (isDirectory) {
            if (!QDir().mkpath(target)) {
                ok = false;
                if (error) {
                    *error = QStringLiteral("Tidak dapat membuat folder update: %1").arg(relative);
                }
                break;
            }
            continue;
        }
        mz_zip_archive_file_stat stat{};
        if (mz_zip_reader_file_stat(&zip, i, &stat) != MZ_TRUE) {
            ok = false;
            if (error) *error = QStringLiteral("Metadata file paket update tidak dapat dibaca.");
            break;
        }
        if (stat.m_uncomp_size > kMaxExtractedBytes ||
            totalUncompressed > kMaxExtractedBytes - stat.m_uncomp_size) {
            ok = false;
            if (error) *error = QStringLiteral("Ukuran hasil ekstrak paket update terlalu besar.");
            break;
        }
        totalUncompressed += stat.m_uncomp_size;
        const QString parent = QFileInfo(target).absolutePath();
        if (!QDir().mkpath(parent)) {
            ok = false;
            if (error) *error = QStringLiteral("Tidak dapat membuat folder update: %1").arg(relative);
            break;
        }
        QFile out(target);
        if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            ok = false;
            if (error) *error = QStringLiteral("Tidak dapat menulis file update: %1").arg(relative);
            break;
        }
        ZipExtractSink sink{&out, true};
        const bool extracted =
            mz_zip_reader_extract_to_callback(&zip, i, &zipExtractWriteCallback, &sink, 0) ==
            MZ_TRUE;
        out.close();
        if (!extracted || !sink.ok) {
            ok = false;
            if (error) {
                *error = QStringLiteral("Gagal mengekstrak file paket update: %1").arg(relative);
            }
            break;
        }
    }
    mz_zip_reader_end(&zip);
    return ok;
}

QString findStagedAppDir(const QString& extractDir) {
    auto hasExecutable = [](const QString& dir) {
        return QFileInfo::exists(dir + QStringLiteral("/rona.exe")) &&
               QFileInfo(dir + QStringLiteral("/rona.exe")).isFile();
    };
    if (hasExecutable(extractDir)) return QDir(extractDir).absolutePath();
    QDirIterator it(extractDir, QDir::Dirs | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        if (hasExecutable(path)) return QDir(path).absolutePath();
    }
    return {};
}

#endif // _WIN32

} // namespace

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
#if defined(_WIN32)
    const QString testOverride = qEnvironmentVariable("RONA_UPDATE_TEST_APP_DIR");
    if (!testOverride.isEmpty()) return QDir::cleanPath(testOverride);
    return QDir::cleanPath(QCoreApplication::applicationDirPath());
#else
    const QString testOverride = qEnvironmentVariable("RONA_UPDATE_TEST_APP_BUNDLE");
    if (!testOverride.isEmpty()) return testOverride;
    QDir dir(QCoreApplication::applicationDirPath());
    // .../Rona.app/Contents/MacOS -> .../Rona.app
    if (dir.dirName() == QStringLiteral("MacOS")) {
        dir.cdUp(); // Contents
        if (dir.dirName() == QStringLiteral("Contents")) dir.cdUp(); // Rona.app
    }
    return dir.absolutePath();
#endif
}

void UpdateInstaller::start(const UpdateInfo& info) {
    if (working_ || ready_) return;
    cancelled_ = false;
#if defined(_WIN32)
    if (info.assetUrl.isEmpty()) {
        emit finished(false, QStringLiteral("Rilis ini tidak memiliki paket update untuk Windows."));
        return;
    }
    info_ = info;
    cancelled_ = false;
    working_ = true;
    ready_ = false;
    appBundlePath_ = currentAppBundlePath();
    if (appBundlePath_.isEmpty() ||
        !QFileInfo(appBundlePath_ + QStringLiteral("/rona.exe")).isFile()) {
        fail(QStringLiteral("Aplikasi ini tidak dijalankan dari folder RONA yang valid; update "
                            "otomatis tidak dapat mengganti folder aplikasi."));
        return;
    }
    const QString parentDir = QFileInfo(appBundlePath_).absolutePath();
    stagingRoot_ = parentDir + QStringLiteral("/.rona-update-") +
                   QString::number(QCoreApplication::applicationPid());
    backupPath_ = parentDir + QStringLiteral("/.rona-update-backup-") +
                  QString::number(QCoreApplication::applicationPid());
    QDir(stagingRoot_).removeRecursively();
    if (!QDir().mkpath(stagingRoot_)) {
        fail(QStringLiteral("Folder aplikasi tidak dapat ditulis (%1). Pindahkan folder RONA ke "
                            "lokasi yang dapat ditulis (mis. Documents) lalu coba lagi.")
                 .arg(parentDir));
        return;
    }
    installerMode_ = info_.assetName.endsWith(QStringLiteral("-setup.exe"), Qt::CaseInsensitive) ||
                     info_.assetUrl.endsWith(QStringLiteral("-setup.exe"), Qt::CaseInsensitive);
    zipPath_ = stagingRoot_ +
               (installerMode_ ? QStringLiteral("/update-setup.exe")
                               : QStringLiteral("/update.zip"));
    emit progress(1, QStringLiteral("Menyiapkan update %1...").arg(info_.releaseTag));
    beginChecksumDownload();
#elif defined(__APPLE__)
    if (info.assetUrl.isEmpty()) {
        emit finished(false, QStringLiteral("Rilis ini tidak memiliki paket update untuk macOS."));
        return;
    }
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
#else
    Q_UNUSED(info);
    emit finished(false, QStringLiteral("Update otomatis in-app saat ini tersedia di macOS dan "
                                        "Windows."));
    return;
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
#if defined(_WIN32)
    if (installerMode_) {
        // Windows releases use an Inno Setup installer: verify the file and its embedded
        // version resource now; the detached helper runs it silently after RONA exits and
        // rolls back the previous folder if installation or relaunch fails.
        emit progress(86, QStringLiteral("Memeriksa installer update..."));
        QCoreApplication::processEvents();
        if (cancelled_ || !working_) return;
        if (!QFileInfo(zipPath_).isFile() || QFileInfo(zipPath_).size() <= 0) {
            fail(QStringLiteral("Installer update tidak ditemukan atau kosong."));
            return;
        }
        emit progress(93, QStringLiteral("Memeriksa versi installer..."));
        QCoreApplication::processEvents();
        if (cancelled_ || !working_) return;
        if (!info_.releaseVersion.isEmpty()) {
            const QString version = windowsFileVersionString(zipPath_);
            if (version.isEmpty()) {
                fail(QStringLiteral("Versi installer update tidak dapat dibaca."));
                return;
            }
            if (!packageVersionMatches(version, info_.releaseVersion)) {
                fail(QStringLiteral("Versi installer update tidak cocok (paket %1, diharapkan %2).")
                         .arg(version, info_.releaseVersion));
                return;
            }
        }
        stagedAppPath_.clear();
        working_ = false;
        ready_ = true;
        emit progress(100, QStringLiteral("Update siap dipasang."));
        emit finished(true, QStringLiteral("Installer update %1 siap dipasang.").arg(info_.releaseTag));
        return;
    }
    emit progress(86, QStringLiteral("Mengekstrak paket update..."));
    QCoreApplication::processEvents();
    if (cancelled_ || !working_) return;
    const QString extractDir = stagingRoot_ + QStringLiteral("/extracted");
    QDir(extractDir).removeRecursively();
    if (!QDir().mkpath(extractDir)) {
        fail(QStringLiteral("Tidak dapat menyiapkan folder ekstrak update."));
        return;
    }
    QString extractError;
    if (!extractZipSafely(zipPath_, extractDir, &extractError)) {
        fail(extractError.isEmpty() ? QStringLiteral("Gagal mengekstrak paket update.")
                                    : extractError);
        return;
    }
    if (cancelled_ || !working_) return;
    const QString found = findStagedAppDir(extractDir);
    if (found.isEmpty()) {
        fail(QStringLiteral("Paket update tidak berisi rona.exe."));
        return;
    }
    const QStringList requiredFiles = {
        QStringLiteral("rona.exe"), QStringLiteral("ffmpeg.exe"), QStringLiteral("obs.dll"),
        QStringLiteral("Qt6Core.dll")};
    for (const QString& name : requiredFiles) {
        if (!QFileInfo(found + QLatin1Char('/') + name).isFile()) {
            fail(QStringLiteral("Paket update tidak lengkap (%1 tidak ditemukan).").arg(name));
            return;
        }
    }
    const QStringList requiredDirs = {QStringLiteral("resources"), QStringLiteral("core"),
                                      QStringLiteral("data"), QStringLiteral("platforms")};
    for (const QString& name : requiredDirs) {
        if (!QFileInfo(found + QLatin1Char('/') + name).isDir()) {
            fail(QStringLiteral("Paket update tidak lengkap (folder %1 tidak ditemukan).").arg(name));
            return;
        }
    }
    emit progress(93, QStringLiteral("Memeriksa versi paket..."));
    QCoreApplication::processEvents();
    if (cancelled_ || !working_) return;
    if (!info_.releaseVersion.isEmpty()) {
        const QString version = windowsFileVersionString(found + QStringLiteral("/rona.exe"));
        if (version.isEmpty()) {
            fail(QStringLiteral("Versi paket update tidak dapat dibaca dari rona.exe."));
            return;
        }
        if (version != info_.releaseVersion) {
            fail(QStringLiteral("Versi paket update tidak cocok (paket %1, diharapkan %2).")
                     .arg(version, info_.releaseVersion));
            return;
        }
    }
    stagedAppPath_ = found;
    working_ = false;
    ready_ = true;
    emit progress(100, QStringLiteral("Update siap dipasang."));
    emit finished(true, QStringLiteral("Paket update %1 siap dipasang.").arg(info_.releaseTag));
#elif defined(__APPLE__)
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
#else
    fail(QStringLiteral("Update otomatis in-app saat ini tersedia di macOS dan Windows."));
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
#if defined(_WIN32)
    if (installerMode_) {
        if (!ready_ || zipPath_.isEmpty() || !QFileInfo(zipPath_).isFile()) {
            if (error) *error = QStringLiteral("Installer update belum siap dipasang.");
            return false;
        }
        if (appBundlePath_.isEmpty() ||
            !QFileInfo(appBundlePath_ + QStringLiteral("/rona.exe")).isFile()) {
            if (error) *error = QStringLiteral("Folder aplikasi saat ini tidak ditemukan.");
            return false;
        }
        const QString parentDir = QFileInfo(appBundlePath_).absolutePath();
        scriptPath_ = QDir::tempPath() + QStringLiteral("/rona-update-install-") +
                      QString::number(QCoreApplication::applicationPid()) + QStringLiteral(".ps1");
        QFile script(scriptPath_);
        if (!script.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            if (error) *error = QStringLiteral("Tidak dapat menulis helper update.");
            return false;
        }
        const QByteArray body = R"PWS(param(
    [Parameter(Mandatory = $true)][string]$App,
    [Parameter(Mandatory = $true)][string]$Installer,
    [Parameter(Mandatory = $true)][string]$Backup,
    [Parameter(Mandatory = $true)][int]$WaitPid,
    [Parameter(Mandatory = $true)][string]$Clean,
    [string]$ExpectedVersion = ''
)
$ErrorActionPreference = 'Stop'
$helperLog = Join-Path $env:TEMP 'rona-update-helper.log'
function Write-HelperLog {
    param([string]$Message)
    try {
        $line = ('{0:yyyy-MM-dd HH:mm:ss} [install] {1}' -f (Get-Date), $Message)
        Add-Content -LiteralPath $helperLog -Value $line -Encoding UTF8 -ErrorAction SilentlyContinue
    } catch { }
}
# Leave the app folder as working directory: Windows cannot move a directory that is the
# current directory of a live process (the helper inherits RONA's cwd).
try {
    $safeTemp = [System.IO.Path]::GetTempPath()
    Set-Location -LiteralPath $safeTemp
    [System.IO.Directory]::SetCurrentDirectory($safeTemp)
    [Environment]::CurrentDirectory = $safeTemp
} catch { }
Write-HelperLog ("start pid=$PID waitPid=$WaitPid app=$App installer=$Installer expected=$ExpectedVersion")

function Wait-Gone {
    param([int]$ProcessId, [int]$TimeoutMs)
    $watch = [System.Diagnostics.Stopwatch]::StartNew()
    while ($watch.ElapsedMilliseconds -lt $TimeoutMs) {
        if (-not (Get-Process -Id $ProcessId -ErrorAction SilentlyContinue)) { return $true }
        Start-Sleep -Milliseconds 100
    }
    return $false
}

function Remove-PathWithRetry {
    param([string]$Path)
    for ($i = 0; $i -lt 50; $i++) {
        try {
            if (-not (Test-Path -LiteralPath $Path)) { return $true }
            Remove-Item -LiteralPath $Path -Recurse -Force -ErrorAction Stop
            return $true
        } catch {
            Start-Sleep -Milliseconds 200
        }
    }
    return $false
}

function Move-DirWithRetry {
    param([string]$From, [string]$To)
    for ($i = 0; $i -lt 50; $i++) {
        try {
            [System.IO.Directory]::Move($From, $To)
            return $true
        } catch {
            Start-Sleep -Milliseconds 200
        }
    }
    return $false
}

function Start-Rona {
    param([int]$VerifyMs = 0)
    $exePath = Join-Path $App 'rona.exe'
    if (-not (Test-Path -LiteralPath $exePath)) { return $false }
    try {
        $proc = Start-Process -FilePath $exePath -WorkingDirectory $App -PassThru
        if ($null -eq $proc) { return $false }
        if ($VerifyMs -gt 0) {
            Start-Sleep -Milliseconds $VerifyMs
            $proc.Refresh()
            if ($proc.HasExited) { return $false }
        }
        return $true
    } catch {
        return $false
    }
}

function Test-RonaVersion {
    param([string]$Exe, [string]$Expected)
    if (-not $Expected) { return $true }
    try {
        $info = [System.Diagnostics.FileVersionInfo]::GetVersionInfo($Exe)
        $text = if ($info.FileVersion) { $info.FileVersion } else { $info.ProductVersion }
        if (-not $text) { return $false }
        $pkg = @()
        foreach ($part in ($text -split '\.')) {
            if ($part -match '^(\d+)') { $pkg += [int]$Matches[1] } else { break }
        }
        $exp = @()
        foreach ($part in ($Expected -split '\.')) {
            if ($part -match '^(\d+)') { $exp += [int]$Matches[1] } else { break }
        }
        if ($pkg.Count -eq 0 -or $exp.Count -eq 0) { return $false }
        $count = [Math]::Max($pkg.Count, $exp.Count)
        for ($i = 0; $i -lt $count; $i++) {
            $a = if ($i -lt $pkg.Count) { $pkg[$i] } else { 0 }
            $b = if ($i -lt $exp.Count) { $exp[$i] } else { 0 }
            if ($a -ne $b) { return $false }
        }
        return $true
    } catch {
        return $false
    }
}

if (-not (Wait-Gone -ProcessId $WaitPid -TimeoutMs 120000)) {
    Write-HelperLog 'parent process did not exit within 120s; aborting'
    $null = Remove-PathWithRetry -Path $Clean
    try { Remove-Item -LiteralPath $PSCommandPath -Force -ErrorAction SilentlyContinue } catch { }
    exit 1
}
Start-Sleep -Milliseconds 250

$exitCode = 1
$logPath = Join-Path $env:TEMP 'rona-update-install.log'
$failure = ''
try {
    if (Test-Path -LiteralPath $Backup) {
        if (-not (Remove-PathWithRetry -Path $Backup)) { throw 'backup-clean-failed' }
    }
    Write-HelperLog "moving app to backup: $Backup"
    if (-not (Move-DirWithRetry -From $App -To $Backup)) { throw 'app-move-failed' }
    Write-HelperLog 'running installer silently'
    $installArgs = @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', '/SP-',
                     '/CLOSEAPPLICATIONS', '/FORCECLOSEAPPLICATIONS',
                     ('/DIR="' + $App + '"'), ('/LOG="' + $logPath + '"'))
    $setup = Start-Process -FilePath $Installer -ArgumentList $installArgs -PassThru -Wait
    $newExe = Join-Path $App 'rona.exe'
    Write-HelperLog ("installer exit=" + $(if ($null -eq $setup) { 'null' } else { $setup.ExitCode }))
    if ($null -eq $setup -or $setup.ExitCode -ne 0 -or -not (Test-Path -LiteralPath $newExe)) {
        throw 'installer-failed'
    }
    if (-not (Test-RonaVersion -Exe $newExe -Expected $ExpectedVersion)) { throw 'version-mismatch' }
    if (-not (Start-Rona -VerifyMs 1500)) { throw 'launch-failed' }
    $null = Remove-PathWithRetry -Path $Backup
    Write-HelperLog 'update installed and relaunched'
    $exitCode = 0
} catch {
    $failure = [string]$_
    Write-HelperLog ("failed: " + $failure)
    if (Test-Path -LiteralPath $Backup) {
        if (Test-Path -LiteralPath $App) { $null = Remove-PathWithRetry -Path $App }
        if (Move-DirWithRetry -From $Backup -To $App) {
            Write-HelperLog 'rolled back to previous app folder'
        } else {
            Write-HelperLog 'rollback move failed; backup left in place'
        }
    }
    $null = Start-Rona
    $exitCode = 1
}
$null = Remove-PathWithRetry -Path $Clean
try { Remove-Item -LiteralPath $PSCommandPath -Force -ErrorAction SilentlyContinue } catch { }
exit $exitCode
)PWS";
        script.write(body);
        script.close();
        QString powershell = QStringLiteral("powershell.exe");
        const QString systemRoot = qEnvironmentVariable("SystemRoot");
        if (!systemRoot.isEmpty()) {
            const QString candidate = QDir(systemRoot).filePath(
                QStringLiteral("System32/WindowsPowerShell/v1.0/powershell.exe"));
            if (QFileInfo(candidate).isFile()) powershell = candidate;
        }
        const bool started = QProcess::startDetached(
            powershell,
            {QStringLiteral("-NoProfile"), QStringLiteral("-ExecutionPolicy"),
             QStringLiteral("Bypass"), QStringLiteral("-WindowStyle"), QStringLiteral("Hidden"),
             QStringLiteral("-File"), QDir::toNativeSeparators(scriptPath_), QStringLiteral("-App"),
             QDir::toNativeSeparators(appBundlePath_), QStringLiteral("-Installer"),
             QDir::toNativeSeparators(zipPath_), QStringLiteral("-Backup"),
             QDir::toNativeSeparators(backupPath_), QStringLiteral("-WaitPid"),
             QString::number(QCoreApplication::applicationPid()), QStringLiteral("-Clean"),
             QDir::toNativeSeparators(stagingRoot_), QStringLiteral("-ExpectedVersion"),
             info_.releaseVersion},
            QDir::tempPath());
        if (!started) {
            if (error)
                *error = QStringLiteral("Gagal menjalankan helper update (%1; folder: %2).")
                             .arg(scriptPath_, parentDir);
            return false;
        }
        handedOff_ = true;
        return true;
    }
    if (!ready_ || stagedAppPath_.isEmpty() || !QDir(stagedAppPath_).exists()) {
        if (error) *error = QStringLiteral("Paket update belum siap dipasang.");
        return false;
    }
    if (appBundlePath_.isEmpty() || !QFileInfo(appBundlePath_ + QStringLiteral("/rona.exe")).isFile()) {
        if (error) *error = QStringLiteral("Folder aplikasi saat ini tidak ditemukan.");
        return false;
    }
    const QString parentDir = QFileInfo(appBundlePath_).absolutePath();
    scriptPath_ = QDir::tempPath() + QStringLiteral("/rona-update-swap-") +
                  QString::number(QCoreApplication::applicationPid()) + QStringLiteral(".ps1");
    QFile script(scriptPath_);
    if (!script.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error) *error = QStringLiteral("Tidak dapat menulis helper update.");
        return false;
    }
    const QByteArray body = R"PWS(param(
    [Parameter(Mandatory = $true)][string]$App,
    [Parameter(Mandatory = $true)][string]$New,
    [Parameter(Mandatory = $true)][string]$Backup,
    [Parameter(Mandatory = $true)][int]$WaitPid,
    [Parameter(Mandatory = $true)][string]$Clean
)
$ErrorActionPreference = 'Stop'
$helperLog = Join-Path $env:TEMP 'rona-update-helper.log'
function Write-HelperLog {
    param([string]$Message)
    try {
        $line = ('{0:yyyy-MM-dd HH:mm:ss} [swap] {1}' -f (Get-Date), $Message)
        Add-Content -LiteralPath $helperLog -Value $line -Encoding UTF8 -ErrorAction SilentlyContinue
    } catch { }
}
# Leave the app folder as working directory: Windows cannot move a directory that is the
# current directory of a live process (the helper inherits RONA's cwd).
try {
    $safeTemp = [System.IO.Path]::GetTempPath()
    Set-Location -LiteralPath $safeTemp
    [System.IO.Directory]::SetCurrentDirectory($safeTemp)
    [Environment]::CurrentDirectory = $safeTemp
} catch { }
Write-HelperLog ("start pid=$PID waitPid=$WaitPid app=$App")

function Wait-Gone {
    param([int]$ProcessId, [int]$TimeoutMs)
    $watch = [System.Diagnostics.Stopwatch]::StartNew()
    while ($watch.ElapsedMilliseconds -lt $TimeoutMs) {
        if (-not (Get-Process -Id $ProcessId -ErrorAction SilentlyContinue)) { return $true }
        Start-Sleep -Milliseconds 100
    }
    return $false
}

function Remove-PathWithRetry {
    param([string]$Path)
    for ($i = 0; $i -lt 50; $i++) {
        try {
            if (-not (Test-Path -LiteralPath $Path)) { return $true }
            Remove-Item -LiteralPath $Path -Recurse -Force -ErrorAction Stop
            return $true
        } catch {
            Start-Sleep -Milliseconds 200
        }
    }
    return $false
}

function Move-DirWithRetry {
    param([string]$From, [string]$To)
    for ($i = 0; $i -lt 50; $i++) {
        try {
            [System.IO.Directory]::Move($From, $To)
            return $true
        } catch {
            Start-Sleep -Milliseconds 200
        }
    }
    return $false
}

function Start-Rona {
    param([int]$VerifyMs = 0)
    $exePath = Join-Path $App 'rona.exe'
    if (-not (Test-Path -LiteralPath $exePath)) { return $false }
    try {
        $proc = Start-Process -FilePath $exePath -WorkingDirectory $App -PassThru
        if ($null -eq $proc) { return $false }
        if ($VerifyMs -gt 0) {
            Start-Sleep -Milliseconds $VerifyMs
            $proc.Refresh()
            if ($proc.HasExited) { return $false }
        }
        return $true
    } catch {
        return $false
    }
}

if (-not (Wait-Gone -ProcessId $WaitPid -TimeoutMs 120000)) {
    Write-HelperLog 'parent process did not exit within 120s; aborting'
    $null = Remove-PathWithRetry -Path $Clean
    try { Remove-Item -LiteralPath $PSCommandPath -Force -ErrorAction SilentlyContinue } catch { }
    exit 1
}
Start-Sleep -Milliseconds 250

$oldMoved = $false
$exitCode = 1
try {
    if (Test-Path -LiteralPath $Backup) {
        if (-not (Remove-PathWithRetry -Path $Backup)) { throw 'backup-clean-failed' }
    }
    Write-HelperLog "moving app to backup: $Backup"
    if (-not (Move-DirWithRetry -From $App -To $Backup)) { throw 'app-move-failed' }
    $oldMoved = $true
    if (-not (Move-DirWithRetry -From $New -To $App)) { throw 'new-move-failed' }
    if (-not (Start-Rona -VerifyMs 1500)) { throw 'launch-failed' }
    $null = Remove-PathWithRetry -Path $Backup
    Write-HelperLog 'update installed and relaunched'
    $exitCode = 0
} catch {
    Write-HelperLog ("failed: " + [string]$_)
    if ($oldMoved) {
        if (Test-Path -LiteralPath $App) {
            $null = Remove-PathWithRetry -Path $App
        }
        if (Test-Path -LiteralPath $Backup) {
            if (Move-DirWithRetry -From $Backup -To $App) {
                Write-HelperLog 'rolled back to previous app folder'
            } else {
                Write-HelperLog 'rollback move failed; backup left in place'
            }
        }
    }
    $null = Start-Rona
    $exitCode = 1
}
$null = Remove-PathWithRetry -Path $Clean
try { Remove-Item -LiteralPath $PSCommandPath -Force -ErrorAction SilentlyContinue } catch { }
exit $exitCode
)PWS";
    script.write(body);
    script.close();
    QString powershell = QStringLiteral("powershell.exe");
    const QString systemRoot = qEnvironmentVariable("SystemRoot");
    if (!systemRoot.isEmpty()) {
        const QString candidate = QDir(systemRoot).filePath(
            QStringLiteral("System32/WindowsPowerShell/v1.0/powershell.exe"));
        if (QFileInfo(candidate).isFile()) powershell = candidate;
    }
    const bool started = QProcess::startDetached(
        powershell,
        {QStringLiteral("-NoProfile"), QStringLiteral("-ExecutionPolicy"),
         QStringLiteral("Bypass"), QStringLiteral("-WindowStyle"), QStringLiteral("Hidden"),
         QStringLiteral("-File"), QDir::toNativeSeparators(scriptPath_), QStringLiteral("-App"),
         QDir::toNativeSeparators(appBundlePath_), QStringLiteral("-New"),
         QDir::toNativeSeparators(stagedAppPath_), QStringLiteral("-Backup"),
         QDir::toNativeSeparators(backupPath_), QStringLiteral("-WaitPid"),
         QString::number(QCoreApplication::applicationPid()), QStringLiteral("-Clean"),
         QDir::toNativeSeparators(stagingRoot_)},
        QDir::tempPath());
    if (!started) {
        if (error)
            *error = QStringLiteral("Gagal menjalankan helper update (%1; folder: %2).")
                         .arg(scriptPath_, parentDir);
        return false;
    }
    handedOff_ = true;
    return true;
#elif defined(__APPLE__)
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
#else
    if (error)
        *error = QStringLiteral("Update otomatis in-app saat ini tersedia di macOS dan Windows.");
    return false;
#endif
}

} // namespace rona
