#pragma once

#include <QWidget>

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include "rona/domain/model.h"
#include "media/audio_peaks.h"
#include "media/audio_pcm.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QScrollBar;
class QSlider;
class QStackedWidget;

namespace rona::ui {

class AudioWaveformCanvas;
class ElidedLabel;

/// Dockable `Audio Clip` editor for an existing audio/media clip in a grid cell.
///
/// Tahap 2 covers the basic waveform editor: real min/max + RMS waveform, beat
/// ruler, zoom/scroll, live playhead, draggable In/Out trim brackets, gain, pitch
/// (semitones) and non-destructive reverse. Geometry is edited in decoded source
/// frames (48 kHz PCM cache) and stored in Clip::audio_edit; the legacy seconds
/// trim is kept in sync by MainWindow so existing playback paths keep working.
/// The waveform cache is built asynchronously on a worker thread; no decoding or
/// peak scanning happens on the UI thread.
class AudioClipPanel : public QWidget {
    Q_OBJECT

public:
    struct Context {
        int layerIndex = -1;
        int columnIndex = -1;
        bool hasClip = false;
        bool isAudioClip = false;
        bool isPlaying = false;
        uint64_t clipId = 0;
        std::string clipName;
        std::string mediaPath;
        double mediaDuration = 0.0;
        double projectBpm = 120.0;
        core::Clip clip;
    };

    struct Edit {
        core::ClipAudioEdit audioEdit;
        bool updateAudioEdit = false;
        float sampleGainDb = 0.0f;
        bool updateSampleGain = false;
        float pitch = 1.0f;
        bool updatePitch = false;
        int direction = 0;
        bool updateDirection = false;
        std::vector<float> cuePoints;
        bool updateCuePoints = false;
    };

    explicit AudioClipPanel(QWidget* parent = nullptr);
    ~AudioClipPanel() override;

    void setContext(const Context& ctx);
    void setPlayhead(double seconds, bool playing);
    /// BPM snap for the audio editor: trim In/Out brackets (Sample/Warp) and the warped
    /// loop window snap to the beat grid so loop lengths stay whole beats.
    void setTrimSnap(bool enabled, double beats);
    /// Grid step (in beats) currently drawn in the audio editor for this zoom/scroll/mode.
    /// BPM Snap "Auto" snaps to this visible grid.
    double visibleGridBeats() const;
    /// Effective BPM Snap step (beats): explicit grid or Auto -> visible editor grid.
    double effectiveSnapBeats() const;

    uint64_t currentClipId() const { return ctx_.clipId; }

    // Wired by MainWindow. `commitUndo` is true at the end of a gesture / discrete edit.
    std::function<void(uint64_t clipId, const Edit& edit, bool commitUndo)> onEdit;
    /// Fired when the audio editor's own BPM Snap toggle / grid selector changes.
    std::function<void(bool enabled, double beats)> onTrimSnapChanged;

private:
    struct LoadResult {
        uint64_t generation = 0;
        std::string path;
        std::shared_ptr<const media::PcmClip> pcm;
        media::AudioPeaks peaks;
        std::string error;
    };

    void startLoader();
    void loaderLoop();
    void consumeLoadResult();
    void requestPeaks(const std::string& path);
    void resetPeaks(const QString& message);

    double totalFrames() const;
    double sampleRate() const;
    void reloadRegionFromContext();
    void syncRegionControls();
    void syncPlaybackControls();
    void updateInfoLabels();
    void applyRegionEdit(bool commitUndo);
    void applySampleGainEdit(bool commitUndo);
    void applyPitchEdit(bool commitUndo);
    void applyDirectionEdit(bool commitUndo);
    void applyResetTrim();
    void applyAdsrEdit(bool commitUndo);
    void applyEnvelopeEdit(bool commitUndo);
    void applyResetAdsr();
    void clearEnvelope();
    void applyWarpEdit(bool commitUndo);
    void onCanvasWarp(const std::vector<core::AudioWarpMarker>& markers, double playStart,
                      double playEnd, bool commit);
    void applyWarpToggle(bool enabled);
    void applyWarpMode(int index);
    void applyWarpBpm(bool commitUndo);
    void applyWarpWindow(bool commitUndo);
    void applyWarpLoop();
    void resetWarpWindow();
    void syncWarpControls();
    void syncRegionFramesFromWarpEdit();
    void fillRegionFields(core::ClipAudioEdit& edit) const;
    void requestAnalysis(int kind);
    void consumeAnalysisResult();
    void emitCurrentEdit(bool audio, bool sampleGain, bool pitch, bool direction,
                         bool commitUndo);
    void setControlsEnabled(bool enabled);
    void setMode(int mode);
    void syncModeUi();
    void syncAdsrControls();
    void syncEnvelopeControls();
    void pushEditVisuals();
    void onCanvasEnvelope(const std::vector<core::AudioEnvelopePoint>& points, bool commit);
    void onCanvasCues(const std::vector<float>& cues, bool commit);
    double clipLengthBeats() const;
    std::vector<core::AudioEnvelopePoint>& envelopeForTarget();
    const std::vector<core::AudioEnvelopePoint>& envelopeForTarget() const;

    Context ctx_;
    std::string peaksPath_;
    bool peaksLoading_ = false;
    std::string peaksError_;
    std::shared_ptr<const media::PcmClip> pcm_;
    media::AudioPeaks peaks_;
    double regionStartFrame_ = 0.0;
    double regionEndFrame_ = 0.0;
    double lastPlayheadSeconds_ = 0.0;
    bool lastPlayheadPlaying_ = false;
    bool syncingControls_ = false;
    bool hasRegionEdit_ = false;
    int mode_ = 0;           // 0 Sample, 1 Envelope, 2 ADSR, 3 Warp
    int envelopeTarget_ = 0; // 0 Volume, 1 Pan
    bool analysisBusy_ = false;
    int analysisKind_ = 0; // 0 tempo, 1 transients
    bool pendingTransientPin_ = false;
    std::string warpStatusMessage_;

    AudioWaveformCanvas* canvas_ = nullptr;
    QLabel* nameLabel_ = nullptr;
    ElidedLabel* infoLabel_ = nullptr;
    QLabel* statusLabel_ = nullptr;
    QLabel* playheadLabel_ = nullptr;
    QLabel* zoomLabel_ = nullptr;
    QPushButton* zoomOutBtn_ = nullptr;
    QPushButton* zoomInBtn_ = nullptr;
    QPushButton* zoomFitBtn_ = nullptr;
    QPushButton* modeSampleBtn_ = nullptr;
    QPushButton* modeEnvelopeBtn_ = nullptr;
    QPushButton* modeAdsrBtn_ = nullptr;
    QPushButton* modeWarpBtn_ = nullptr;
    // Shared trim snap state (kept in sync with the Clip panel Transport controls).
    bool snapEnabled_ = true;
    double snapBeats_ = 0.0; ///< 0 = Auto: follow the grid step visible in the editor
    QPushButton* snapToggleBtn_ = nullptr;
    QComboBox* snapGridCombo_ = nullptr;
    QScrollBar* hScroll_ = nullptr;
    QStackedWidget* sidebarStack_ = nullptr;
    QDoubleSpinBox* inSpin_ = nullptr;
    QDoubleSpinBox* outSpin_ = nullptr;
    QPushButton* resetTrimBtn_ = nullptr;
    QSlider* gainSlider_ = nullptr;
    QLabel* gainValueLabel_ = nullptr;
    QDoubleSpinBox* pitchSpin_ = nullptr;
    QCheckBox* reverseCheck_ = nullptr;
    QPushButton* resetPlaybackBtn_ = nullptr;
    QComboBox* envelopeTargetCombo_ = nullptr;
    QLabel* envelopeHint_ = nullptr;
    QPushButton* clearEnvelopeBtn_ = nullptr;
    QDoubleSpinBox* attackSpin_ = nullptr;
    QDoubleSpinBox* decaySpin_ = nullptr;
    QDoubleSpinBox* sustainSpin_ = nullptr;
    QDoubleSpinBox* releaseSpin_ = nullptr;
    QPushButton* resetAdsrBtn_ = nullptr;
    QCheckBox* warpEnableCheck_ = nullptr;
    QComboBox* warpModeCombo_ = nullptr;
    QDoubleSpinBox* warpBpmSpin_ = nullptr;
    QPushButton* detectTempoBtn_ = nullptr;
    QPushButton* transientsBtn_ = nullptr;
    QComboBox* warpLoopCombo_ = nullptr;
    QDoubleSpinBox* warpStartSpin_ = nullptr;
    QDoubleSpinBox* warpEndSpin_ = nullptr;
    QPushButton* resetWarpWindowBtn_ = nullptr;
    QLabel* warpInfoLabel_ = nullptr;

    struct AnalysisRequest {
        uint64_t generation = 0;
        int kind = 0; // 0 tempo, 1 transients
        std::shared_ptr<const media::PcmClip> pcm;
        int64_t offsetFrames = 0;
        int64_t lengthFrames = 0;
        double sampleRate = 48000.0;
    };
    struct AnalysisResult {
        uint64_t generation = 0;
        int kind = 0;
        double bpm = 0.0;
        std::vector<double> transients;
        std::string error;
    };

    // Single background worker: decode PCM cache + build the peak/RMS table, and
    // run offline tempo/transient analysis for the Warp page.
    std::thread loaderThread_;
    std::mutex loaderMutex_;
    std::condition_variable loaderCv_;
    std::string loaderPendingPath_;
    std::optional<AnalysisRequest> loaderPendingAnalysis_;
    std::optional<AnalysisResult> loaderAnalysisResult_;
    uint64_t loaderNextGeneration_ = 0;
    uint64_t loaderLatestGeneration_ = 0;
    uint64_t loaderPendingGeneration_ = 0;
    uint64_t currentLoadGeneration_ = 0;
    bool loaderQuit_ = false;
    std::optional<LoadResult> loaderResult_;
};

} // namespace rona::ui
