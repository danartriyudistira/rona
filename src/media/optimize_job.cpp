#include "media/optimize_job.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QProcess>
#include <QStringList>
#include <QThread>

#include <algorithm>
#include <atomic>
#include <cstdio>

#include "media/hap_convert.h"
#include "syntetika/media/media_optimize.h"

namespace rona::media {
namespace {

std::atomic<uint64_t> gOptimizePartCounter{0};

std::string temporaryPathFor(const std::string& outputPath) {
    if (outputPath.empty()) return {};
    const QFileInfo info(QString::fromStdString(outputPath));
    const QString dir = info.absolutePath();
    const QString base = info.completeBaseName();
    const QString suffix = info.suffix().isEmpty() ? QStringLiteral("mov") : info.suffix();
    const QString part = base + QStringLiteral(".part.") +
                         QString::number(QCoreApplication::applicationPid()) +
                         QLatin1Char('.') +
                         QString::number(gOptimizePartCounter.fetch_add(1) + 1) +
                         QLatin1Char('.') + suffix;
    return QDir(dir).filePath(part).toStdString();
}

double parseTimecode(const QString& value) {
    const QStringList parts = value.trimmed().split(QLatin1Char(':'));
    if (parts.size() != 3) return -1.0;
    bool okH = false, okM = false, okS = false;
    const double hours = parts[0].toDouble(&okH);
    const double minutes = parts[1].toDouble(&okM);
    const double seconds = parts[2].toDouble(&okS);
    if (!okH || !okM || !okS) return -1.0;
    return hours * 3600.0 + minutes * 60.0 + seconds;
}

} // namespace

OptimizeJob::OptimizeJob(OptimizeJobRequest request, QObject* parent)
    : QObject(parent), request_(std::move(request)), ownerThread_(QThread::currentThread()) {}

OptimizeJob::~OptimizeJob() {
    cancel();
    if (worker_.joinable()) worker_.join();
}

void OptimizeJob::start() {
    if (started_.exchange(true)) return;
    ownerThread_ = QThread::currentThread();
    worker_ = std::thread([this] { run(); });
}

void OptimizeJob::cancel() {
    cancelRequested_.store(true, std::memory_order_relaxed);
}

bool OptimizeJob::running() const {
    return started_.load(std::memory_order_relaxed) &&
           !finished_.load(std::memory_order_relaxed);
}

void OptimizeJob::publishProgress(double progress, bool knownDuration) {
    if (!onProgress) return;
    const auto now = std::chrono::steady_clock::now();
    if (hasLastProgress_) {
        const auto elapsed =
            std::chrono::duration_cast<std::chrono::milliseconds>(now - lastProgress_).count();
        if (elapsed < 100) return;
    }
    lastProgress_ = now;
    hasLastProgress_ = true;
    const double clamped = std::clamp(progress, 0.0, 1.0);
    if (QThread::currentThread() == ownerThread_ || !ownerThread_) {
        if (onProgress) onProgress(clamped, knownDuration);
        return;
    }
    QMetaObject::invokeMethod(
        this,
        [this, clamped, knownDuration] {
            if (onProgress) onProgress(clamped, knownDuration);
        },
        Qt::QueuedConnection);
}

void OptimizeJob::finish(bool ok, const std::string& error, const std::string& outputPath) {
    if (finished_.exchange(true)) return;
    if (!onFinished) return;
    const std::string inputPath = request_.inputPath;
    if (QThread::currentThread() == ownerThread_ || !ownerThread_) {
        onFinished(ok, error, inputPath, outputPath);
        return;
    }
    QMetaObject::invokeMethod(
        this,
        [this, ok, error, inputPath, outputPath] {
            if (onFinished) onFinished(ok, error, inputPath, outputPath);
        },
        Qt::QueuedConnection);
}

void OptimizeJob::run() {
    if (cancelRequested_.load(std::memory_order_relaxed)) {
        finish(false, "Dibatalkan", {});
        return;
    }
    const QString ffmpeg = HapConvertJob::ffmpegExecutable();
    if (ffmpeg.isEmpty() || !QFileInfo::exists(ffmpeg)) {
        finish(false, "ffmpeg tidak ditemukan di samping aplikasi Rona (atau set RONA_FFMPEG_PATH)", {});
        return;
    }
    const QString outputQ = QString::fromStdString(request_.outputPath);
    const QFileInfo outputInfo(outputQ);
    if (!QDir().mkpath(outputInfo.absolutePath())) {
        finish(false, "Folder output tidak dapat dibuat", {});
        return;
    }
    const std::string tempPath = temporaryPathFor(request_.outputPath);
    QFile::remove(QString::fromStdString(tempPath));

    syntetika::media::OptimizeOptions options;
    options.inputPath = request_.inputPath;
    options.outputPath = request_.outputPath;
    options.preset = request_.preset;
    options.threads = request_.threads;
    options.crf = request_.crf;
    const std::vector<std::string> rawArgs =
        syntetika::media::buildOptimizeFfmpegArgs(options, tempPath);
    QStringList args;
    args.reserve(static_cast<int>(rawArgs.size()));
    for (const std::string& arg : rawArgs) args.append(QString::fromStdString(arg));

    QProcess process;
    process.setProcessChannelMode(QProcess::SeparateChannels);
    process.start(ffmpeg, args);
    if (!process.waitForStarted(10000)) {
        QFile::remove(QString::fromStdString(tempPath));
        finish(false, "Gagal menjalankan ffmpeg", {});
        return;
    }

    QByteArray stdoutBuf;
    std::string stderrText;
    auto drain = [&]() {
        stdoutBuf += process.readAllStandardOutput();
        const QByteArray chunk = process.readAllStandardError();
        if (!chunk.isEmpty()) {
            stderrText.append(chunk.constData(), static_cast<size_t>(chunk.size()));
            if (stderrText.size() > 64 * 1024)
                stderrText = stderrText.substr(stderrText.size() - 32 * 1024);
        }
        for (;;) {
            const int nl = stdoutBuf.indexOf('\n');
            if (nl < 0) break;
            const QString line = QString::fromUtf8(stdoutBuf.left(nl)).trimmed();
            stdoutBuf.remove(0, nl + 1);
            if (line.startsWith(QStringLiteral("out_time_us="))) {
                bool ok = false;
                const double us = line.mid(12).toDouble(&ok);
                if (ok && request_.durationSecs > 0.0) {
                    const double seconds = us / 1000000.0;
                    publishProgress(seconds / request_.durationSecs, true);
                }
            } else if (line.startsWith(QStringLiteral("out_time="))) {
                const double seconds = parseTimecode(line.mid(9));
                if (seconds >= 0.0 && request_.durationSecs > 0.0)
                    publishProgress(seconds / request_.durationSecs, true);
            }
        }
    };

    bool canceled = false;
    while (process.state() != QProcess::NotRunning) {
        if (cancelRequested_.load(std::memory_order_relaxed)) {
            canceled = true;
            process.kill();
        }
        process.waitForFinished(100);
        drain();
    }
    drain();
    if (canceled || cancelRequested_.load(std::memory_order_relaxed)) {
        QFile::remove(QString::fromStdString(tempPath));
        finish(false, "Dibatalkan", {});
        return;
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        std::string error = stderrText;
        if (error.empty())
            error = "ffmpeg gagal (exit " + std::to_string(process.exitCode()) + ")";
        QFile::remove(QString::fromStdString(tempPath));
        finish(false, error, {});
        return;
    }
    if (!QFile::exists(QString::fromStdString(tempPath))) {
        finish(false, "ffmpeg selesai tetapi file output tidak ditemukan", {});
        return;
    }
    if (QFile::exists(outputQ) && !QFile::remove(outputQ)) {
        QFile::remove(QString::fromStdString(tempPath));
        finish(false, "File output lama tidak dapat ditimpa", {});
        return;
    }
    if (!QFile::rename(QString::fromStdString(tempPath), outputQ)) {
        QFile::remove(QString::fromStdString(tempPath));
        finish(false, "Gagal memindahkan file hasil optimasi", {});
        return;
    }
    publishProgress(1.0, true);
    finish(true, {}, request_.outputPath);
}

} // namespace rona::media
