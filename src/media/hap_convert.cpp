#include "media/hap_convert.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStandardPaths>
#include <QStringList>
#include <QTimer>

#include <algorithm>
#include <atomic>

namespace rona::media {
namespace {

double parseProgressTime(const QString& value) {
    // FFmpeg -progress prints out_time=HH:MM:SS.microseconds.
    const QString trimmed = value.trimmed();
    const QStringList parts = trimmed.split(QLatin1Char(':'));
    if (parts.size() != 3) return -1.0;
    bool okH = false, okM = false, okS = false;
    const double hours = parts[0].toDouble(&okH);
    const double minutes = parts[1].toDouble(&okM);
    const double seconds = parts[2].toDouble(&okS);
    if (!okH || !okM || !okS) return -1.0;
    return hours * 3600.0 + minutes * 60.0 + seconds;
}

} // namespace

HapConvertJob::HapConvertJob(const syntetika::media::HapTranscodeOptions& options,
                             double durationSeconds, QObject* parent)
    : QObject(parent), options_(options), durationSeconds_(std::max(0.0, durationSeconds)) {
    temporaryPath_ = temporaryPathFor(options_.outputPath);
}

HapConvertJob::~HapConvertJob() {
    if (process_) {
        process_->disconnect(this);
        if (process_->state() != QProcess::NotRunning) {
            process_->kill();
            process_->waitForFinished(2000);
        }
    }
    removeTemporary();
}

QString HapConvertJob::ffmpegExecutable() {
    for (const char* envName : {"RONA_FFMPEG_PATH", "RONA_FFMPEG"}) {
        const QString override = qEnvironmentVariable(envName).trimmed();
        if (!override.isEmpty() && QFileInfo(override).exists()) return override;
    }
#if defined(_WIN32)
    const QString bundledName = QStringLiteral("ffmpeg.exe");
#else
    const QString bundledName = QStringLiteral("ffmpeg");
#endif
    const QString appDir = QCoreApplication::applicationDirPath();
    QStringList candidates;
    candidates << QDir(appDir).filePath(bundledName);
#if defined(__APPLE__)
    // Rona.app/Contents/MacOS/rona + Contents/MacOS/ffmpeg; also Resources for manual bundles.
    candidates << QDir(appDir).filePath(QStringLiteral("../Resources/") + bundledName);
#endif
    // Development build tree / portable folders: ffmpeg beside the exe or one/two levels up.
    candidates << QDir(appDir).filePath(QStringLiteral("../") + bundledName)
               << QDir(appDir).filePath(QStringLiteral("../../") + bundledName)
               << QDir(appDir).filePath(QStringLiteral("../../../") + bundledName);
    // Tolerate the other platform's binary name if the user copied it manually.
    candidates << QDir(appDir).filePath(bundledName == QStringLiteral("ffmpeg")
                                            ? QStringLiteral("ffmpeg.exe")
                                            : QStringLiteral("ffmpeg"));
    for (const QString& candidate : candidates) {
        const QFileInfo info(candidate);
        if (info.exists() && info.isFile()) return info.absoluteFilePath();
    }
    for (const QString& name : {bundledName, QStringLiteral("ffmpeg"), QStringLiteral("ffmpeg.exe")}) {
        const QString onPath = QStandardPaths::findExecutable(name);
        if (!onPath.isEmpty()) return onPath;
    }
    return {};
}

bool HapConvertJob::isHapVideoFile(const std::string& path) {
    return syntetika::media::isHapMovieFile(path);
}

bool HapConvertJob::running() const {
    return started_ && !finished_;
}

std::string HapConvertJob::temporaryPathFor(const std::string& outputPath) const {
    if (outputPath.empty()) return {};
    static std::atomic<uint64_t> counter{0};
    const QFileInfo info(QString::fromStdString(outputPath));
    const QString dir = info.absolutePath();
    const QString base = info.completeBaseName();
    const QString suffix = info.suffix().isEmpty() ? QStringLiteral("mov") : info.suffix();
    // Unique per job so two concurrent conversions can never share/delete each other's
    // partial file (same clip converted twice, or two sources with the same stem).
    const QString part = base + QStringLiteral(".part.") +
                         QString::number(QCoreApplication::applicationPid()) + QLatin1Char('.') +
                         QString::number(counter.fetch_add(1) + 1) + QLatin1Char('.') + suffix;
    return QDir(dir).filePath(part).toStdString();
}

void HapConvertJob::start() {
    if (started_) return;
    started_ = true;
    stderrBuffer_.clear();
    stdoutBuffer_.clear();
    if (options_.inputPath.empty()) {
        QTimer::singleShot(0, this, [this] { finish(false, "Input file kosong"); });
        return;
    }
    if (options_.outputPath.empty()) {
        QTimer::singleShot(0, this, [this] { finish(false, "Output file kosong"); });
        return;
    }
    if (QFileInfo::exists(QString::fromStdString(options_.inputPath)) == false) {
        QTimer::singleShot(0, this, [this] { finish(false, "File input tidak ditemukan"); });
        return;
    }
    const QFileInfo in(QString::fromStdString(options_.inputPath));
    const QFileInfo out(QString::fromStdString(options_.outputPath));
    if (!in.absoluteFilePath().isEmpty() &&
        in.absoluteFilePath().compare(out.absoluteFilePath(), Qt::CaseInsensitive) == 0) {
        QTimer::singleShot(0, this, [this] { finish(false, "Output tidak boleh sama dengan file input"); });
        return;
    }
    const QString ffmpeg = ffmpegExecutable();
    if (ffmpeg.isEmpty() || !QFileInfo::exists(ffmpeg)) {
        QTimer::singleShot(0, this, [this] {
            finish(false, "ffmpeg tidak ditemukan di samping aplikasi Rona (atau set RONA_FFMPEG_PATH).");
        });
        return;
    }
    if (!QDir().mkpath(out.absolutePath())) {
        QTimer::singleShot(0, this, [this] { finish(false, "Folder output tidak dapat dibuat"); });
        return;
    }
    QFile::remove(QString::fromStdString(temporaryPath_));

    const auto rawArgs = syntetika::media::buildHapFfmpegArgs(options_, temporaryPath_);
    QStringList args;
    args.reserve(static_cast<int>(rawArgs.size()));
    for (const std::string& arg : rawArgs) args.append(QString::fromStdString(arg));

    process_ = new QProcess(this);
    process_->setProcessChannelMode(QProcess::SeparateChannels);
    connect(process_, &QProcess::readyReadStandardOutput, this, [this] { handleStdout(); });
    connect(process_, &QProcess::readyReadStandardError, this, [this] { handleStderr(); });
    connect(process_, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this](int exitCode, QProcess::ExitStatus status) {
                if (process_) {
                    stdoutBuffer_ += process_->readAllStandardOutput();
                    stderrBuffer_ += process_->readAllStandardError();
                }
                handleStdout();
                handleFinished(exitCode, static_cast<int>(status));
            });
    connect(process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) return;
        hadProcessError_ = true;
        QTimer::singleShot(0, this, [this] {
            if (finished_) return;
            handleFinished(-1, static_cast<int>(QProcess::CrashExit));
        });
    });
    process_->start(ffmpeg, args);
}

void HapConvertJob::cancel() {
    if (finished_) return;
    canceled_ = true;
    if (!process_ || process_->state() == QProcess::NotRunning) {
        finish(false, "Dibatalkan");
        return;
    }
    process_->kill();
}

void HapConvertJob::handleStdout() {
    if (!process_) return;
    stdoutBuffer_ += process_->readAllStandardOutput();
    for (;;) {
        int newline = stdoutBuffer_.indexOf('\n');
        const int cr = stdoutBuffer_.indexOf('\r');
        if (newline < 0 && cr < 0) break;
        int end = newline < 0 ? cr : (cr < 0 ? newline : std::min(newline, cr));
        const QByteArray line = stdoutBuffer_.left(end);
        stdoutBuffer_.remove(0, end + 1);
        const QString text = QString::fromUtf8(line).trimmed();
        if (!text.startsWith(QStringLiteral("out_time="))) continue;
        const double seconds = parseProgressTime(text.mid(QStringLiteral("out_time=").size()));
        if (seconds < 0.0) continue;
        if (onProgress) onProgress(seconds, durationSeconds_ > 0.0);
    }
}

void HapConvertJob::handleStderr() {
    if (!process_) return;
    stderrBuffer_ += process_->readAllStandardError();
    if (stderrBuffer_.size() > 64 * 1024) stderrBuffer_ = stderrBuffer_.right(32 * 1024);
}

void HapConvertJob::handleFinished(int exitCode, int exitStatus) {
    const bool normal = exitStatus == static_cast<int>(QProcess::NormalExit);
    if (!process_) return;
    process_->deleteLater();
    process_ = nullptr;
    if (finished_) return;
    if (canceled_) {
        finish(false, "Dibatalkan");
        return;
    }
    if (hadProcessError_) {
        finish(false, "Gagal menjalankan ffmpeg");
        return;
    }
    if (!normal || exitCode != 0) {
        std::string error = QString::fromUtf8(stderrBuffer_).trimmed().toStdString();
        if (error.empty()) error = "ffmpeg gagal mengonversi (exit " + std::to_string(exitCode) + ")";
        if (error.find("Unknown encoder") != std::string::npos ||
            error.find("Encoder not found") != std::string::npos) {
            error += "\nFFmpeg yang dipakai tidak memiliki encoder HAP (butuh build dengan libsnappy).";
        }
        finish(false, error);
        return;
    }
    if (!QFileInfo::exists(QString::fromStdString(temporaryPath_))) {
        finish(false, "ffmpeg selesai tetapi file output tidak ditemukan");
        return;
    }
    const QString output = QString::fromStdString(options_.outputPath);
    if (QFileInfo::exists(output) && !QFile::remove(output)) {
        finish(false, "Output lama tidak dapat ditimpa");
        return;
    }
    if (!QFile::rename(QString::fromStdString(temporaryPath_), output)) {
        finish(false, "Gagal memindahkan hasil konversi ke " + options_.outputPath);
        return;
    }
    temporaryPath_.clear();
    finish(true, {});
}

void HapConvertJob::finish(bool ok, const std::string& error) {
    if (finished_) return;
    finished_ = true;
    if (!ok) removeTemporary();
    if (process_) {
        process_->disconnect(this);
        if (process_->state() != QProcess::NotRunning) process_->kill();
        process_->deleteLater();
        process_ = nullptr;
    }
    if (onFinished) onFinished(ok, error, ok ? options_.outputPath : std::string());
}

void HapConvertJob::removeTemporary() {
    if (!temporaryPath_.empty()) {
        QFile::remove(QString::fromStdString(temporaryPath_));
        temporaryPath_.clear();
    }
}

} // namespace rona::media
