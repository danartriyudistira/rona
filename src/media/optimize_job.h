#pragma once

#include <QObject>

#include <atomic>
#include <chrono>
#include <functional>
#include <string>
#include <thread>

#include "syntetika/media/media_optimize.h"

class QThread;

namespace rona::media {

struct OptimizeJobRequest {
    std::string inputPath;
    std::string outputPath;
    syntetika::media::OptimizePreset preset = syntetika::media::OptimizePreset::Hap;
    double durationSecs = 0.0;
    int threads = 2;
    int crf = 20;
};

/// Background FFmpeg convert job for Batch Optimize Media. Writes a temporary file and
/// atomically renames it; callbacks are delivered on the owning Qt thread.
class OptimizeJob : public QObject {
public:
    explicit OptimizeJob(OptimizeJobRequest request, QObject* parent = nullptr);
    ~OptimizeJob() override;

    void start();
    void cancel();
    bool running() const;

    std::function<void(double progress, bool knownDuration)> onProgress;
    std::function<void(bool ok, const std::string& error, const std::string& inputPath,
                       const std::string& outputPath)>
        onFinished;

private:
    void run();
    void publishProgress(double progress, bool knownDuration);
    void finish(bool ok, const std::string& error, const std::string& outputPath);

    OptimizeJobRequest request_;
    QThread* ownerThread_ = nullptr;
    std::thread worker_;
    std::atomic<bool> started_{false};
    std::atomic<bool> cancelRequested_{false};
    std::atomic<bool> finished_{false};
    std::chrono::steady_clock::time_point lastProgress_{};
    bool hasLastProgress_ = false;
};

} // namespace rona::media
