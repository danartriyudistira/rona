#pragma once

#include <QObject>

#include <atomic>
#include <chrono>
#include <functional>
#include <string>
#include <thread>

#include "rona/domain/cook.h"
#include "rona/domain/model.h"

class QThread;

namespace rona::media {

/// One offline Freeze/Cook request. The clip snapshot is rendered frame-by-frame through
/// the same node-graph visual pipeline as `rona_nodes`, piped as raw BGRA frames into
/// FFmpeg, and atomically moved into the cook cache.
struct CookJobRequest {
    core::Clip clip;
    core::CookRecipe recipe;
    std::string cacheRoot;
    std::string projectPath;
    std::string projectDir;
    /// Layer instrument used when a MIDI clip is routed to the layer track (internal synth
    /// or VST). Baked into the audio sidecar and hashed via recipe.audio_context_hash.
    core::LayerInstrumentSpec layerInstrument;
    /// Optional override; computed from clip + recipe + projectDir when empty.
    std::string cookKey;
};

/// Background offline cook worker. Callbacks are delivered on the Qt thread that owns the
/// job (or directly if started without one) so UI code can update progress dialogs safely.
class CookJob : public QObject {
public:
    explicit CookJob(CookJobRequest request, QObject* parent = nullptr);
    ~CookJob() override;

    /// Starts the worker thread. Calling more than once is a no-op.
    void start();
    /// Requests cancellation; the worker kills FFmpeg and removes the partial file.
    void cancel();
    bool running() const;

    std::function<void(int frame, int totalFrames, double progress)> onProgress;
    std::function<void(bool ok, const std::string& error, const std::string& outputPath,
                       const core::CookMeta& meta)>
        onFinished;

private:
    void run();
    void reportProgress(int frame, int totalFrames, bool force = false);
    void finish(bool ok, const std::string& error, const std::string& outputPath,
                core::CookMeta meta);

    CookJobRequest request_;
    QThread* ownerThread_ = nullptr;
    std::thread worker_;
    std::atomic<bool> started_{false};
    std::atomic<bool> cancelRequested_{false};
    std::atomic<bool> finished_{false};
    std::chrono::steady_clock::time_point lastProgress_{};
    bool hasLastProgress_ = false;
};

} // namespace rona::media
