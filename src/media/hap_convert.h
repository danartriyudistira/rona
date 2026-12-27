#pragma once

#include <QObject>
#include <QString>

#include <functional>
#include <string>

#include "syntetika/media/hap_transcode.h"

class QProcess;

namespace rona::media {

/// Background FFmpeg process that converts one video file to MOV + HAP Q / HAP.
/// Emits progress and completion through std::function callbacks on the Qt thread that
/// owns this object. The output is written to a temporary file and renamed atomically on
/// success; cancel/error removes the temporary file and leaves the source untouched.
class HapConvertJob : public QObject {
public:
    explicit HapConvertJob(const syntetika::media::HapTranscodeOptions& options,
                           double durationSeconds, QObject* parent = nullptr);
    ~HapConvertJob() override;

    void start();
    void cancel();
    bool running() const;

    std::function<void(double progressSeconds, bool knownDuration)> onProgress;
    std::function<void(bool ok, const std::string& error, const std::string& outputPath)>
        onFinished;

    /// Returns the ffmpeg executable path used by the job: override RONA_FFMPEG_PATH /
    /// RONA_FFMPEG, bundled ffmpeg(.exe) beside the app/Resources, then PATH.
    static QString ffmpegExecutable();

    /// True when the QuickTime/MP4 sample description declares a HAP fourcc, so the app
    /// can skip proxy transcoding and tell whether a clip is already HAP.
    static bool isHapVideoFile(const std::string& path);

private:
    std::string temporaryPathFor(const std::string& outputPath) const;
    void handleStdout();
    void handleStderr();
    void handleFinished(int exitCode, int exitStatus);
    void finish(bool ok, const std::string& error);
    void removeTemporary();

    syntetika::media::HapTranscodeOptions options_;
    double durationSeconds_ = 0.0;
    std::string temporaryPath_;
    QProcess* process_ = nullptr;
    QByteArray stdoutBuffer_;
    QByteArray stderrBuffer_;
    bool started_ = false;
    bool canceled_ = false;
    bool finished_ = false;
    bool hadProcessError_ = false;
};

} // namespace rona::media
