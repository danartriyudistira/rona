#pragma once

#include <QWidget>

#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>

#include "stage_mapping/compositor.h"
#include "stage_mapping/source.h"
#include "stage_mapping/types.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QGridLayout;
class QGroupBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QScrollArea;
class QSpinBox;
class QStackedWidget;
class QTabWidget;
class QTimer;

namespace rona::stage {

class StageOutputWindow;
class StageCanvasWidget;
class StageGpuRenderer;
class SpoutReceiver;
class NdiReceiver;
class MediaReceiver;
class WebReceiver;

/// Shared 3-tab Stage Mapping editor (Stage -> Input -> Output) used by both Standalone
/// and RONA's embedded Advanced Display dialog.
class StageEditorWidget : public QWidget {
public:
    explicit StageEditorWidget(QWidget* parent = nullptr);
    ~StageEditorWidget() override;

    void setEmbeddedMode(bool embedded);
    void setProject(StageProject project);
    const StageProject& project() const { return project_; }

    bool loadProjectFile(const QString& path, QString* error = nullptr);
    bool saveProjectFile(const QString& path, QString* error = nullptr);
    QString projectPath() const { return QString::fromStdString(rsmPath_); }

    void refreshDisplays();
    void refreshInputLayerCombo();
    void startUpdates();
    void stopUpdates();
    void shutdownOutputs();

    void setPublishRonaOutput(bool enabled);
    bool publishRonaOutput() const { return publishRonaOutput_; }

    void setProjectPathCallback(std::function<void(const std::string&)> callback) {
        projectPathCallback_ = std::move(callback);
    }
    void setInfoText(const QString& text);

private:
    void buildUi();
    QWidget* buildStageTab();
    QWidget* buildInputTab();
    QWidget* buildOutputTab();
    void tick();
    void syncRuntime();
    void refreshAllLists();
    void refreshSliceLists();
    void refreshProperties();
    void refreshStageList();
    void refreshSummary();
    void selectSlice(uint64_t sliceId);
    void selectScreen(uint64_t screenId);
    void selectLayer(uint64_t layerId);
    void onAddSource();
    void addSourceToActiveStage(SourceDef source);
    void onAddInstance();
    void onAddStage();
    void onDuplicateStage();
    void onDeleteStage();
    void onAddScreen();
    void onAddSlice();
    void onDeleteSlice();
    void onDeleteLayer();
    void onOpenOutput();
    void onOpenFile();
    void onSaveFile(bool saveAs);
    void pushGpuScene();
    void syncGpuOverlays(bool force = false);
    void updateOutputCanvases();
    void syncCanvasSelections();
    void updateGpuOutputWindows();
    void updateCpuOutputWindows();
    uint64_t gpuProjectFingerprint() const;
    void refreshStageCombo();
    void switchStage(uint64_t stageId);
    void showScreenPatchMenu(QListWidget* list, const QPoint& pos);
    void refreshLayerProperties();
    SliceDef* selectedSlice();
    ScreenDef* selectedScreen();
    LayerDef* selectedLayer();
    StageDef* activeStagePtr();

    StageProject project_;
    SourceRuntime runtime_;
    StageCompositor compositor_;
    Image stageRaster_;
    Image stagePreview_;
    std::map<uint64_t, Image> screenPreviews_;
    std::string rsmPath_;
    bool embeddedMode_ = false;
    bool publishRonaOutput_ = false;
    bool demoPattern_ = false;
    std::unique_ptr<SharedFrameReader> ronaDefaultReader_;
    Image ronaDefaultFrame_;
    uint64_t demoFrame_ = 0;
    uint64_t tickCount_ = 0;
    uint64_t lastListUpdateMs_ = 0;
    uint64_t selectedScreenId_ = 0;
    uint64_t selectedSliceId_ = 0;
    uint64_t selectedLayerId_ = 0;
    /// True when Tab Input's active target is a Display (`ScreenDef`); false when a `SliceDef`.
    bool inputFocusScreen_ = true;
    std::unique_ptr<SharedFrameWriter> demoWriter_;
    // GPU pipeline (libobs) state. Frames are copied into shared snapshots only when a
    // source publishes a new sequence; transforms only push a new scene revision.
    std::shared_ptr<StageGpuRenderer> gpu_;
    bool gpuActive_ = false;
    struct GpuSourceCacheEntry {
        uint64_t revision = 0;
        std::shared_ptr<const Image> frame;
    };
    std::map<uint64_t, GpuSourceCacheEntry> gpuSourceCache_;
    std::shared_ptr<const Image> gpuRonaBase_;
    uint64_t gpuRonaBaseRevision_ = 0;
    uint64_t ronaDefaultRevision_ = 0;
    uint64_t ronaDefaultSequence_ = 0;
    uint64_t gpuOverlayFingerprint_ = 0;
    uint64_t gpuInfoLastMs_ = 0;
    uint64_t gpuSceneHash_ = 0;
    bool gpuSceneKnown_ = false;

    QTimer* timer_ = nullptr;
    QTabWidget* tabs_ = nullptr;
    StageCanvasWidget* stageCanvas_ = nullptr;
    StageCanvasWidget* inputCanvas_ = nullptr;
    StageCanvasWidget* outputCanvas_ = nullptr;
    QListWidget* stageList_ = nullptr;
    QListWidget* inputList_ = nullptr;
    QListWidget* outputList_ = nullptr;
    QLabel* summaryLabel_ = nullptr;
    QLabel* infoLabel_ = nullptr;
    QCheckBox* calibrationCheck_ = nullptr;
    QCheckBox* ronaDefaultCheck_ = nullptr;
    QCheckBox* testCardCheck_ = nullptr;
    QCheckBox* demoCheck_ = nullptr;
    QCheckBox* publishCheck_ = nullptr;

    // Stage tab controls
    QComboBox* stageCombo_ = nullptr;
    QSpinBox* canvasWidthSpin_ = nullptr;
    QSpinBox* canvasHeightSpin_ = nullptr;
    QComboBox* aspectCombo_ = nullptr;
    double canvasAspect_ = 16.0 / 9.0;
    /// When true, editing W/H preserves canvasAspect_ (ratio locked to the chosen preset or
    /// typed ratio). When false (Aspect = Auto), W and H are independent manual resolution
    /// fields and canvasAspect_ is re-derived from the current W x H.
    bool canvasRatioLocked_ = true;
    bool updatingCanvasSize_ = false;
    QLabel* layerLabel_ = nullptr;
    QDoubleSpinBox* layerX_ = nullptr;
    QDoubleSpinBox* layerY_ = nullptr;
    QDoubleSpinBox* layerW_ = nullptr;
    QDoubleSpinBox* layerH_ = nullptr;
    QDoubleSpinBox* layerOpacity_ = nullptr;
    QDoubleSpinBox* layerRotation_ = nullptr;
    QDoubleSpinBox* layerCropL_ = nullptr;
    QDoubleSpinBox* layerCropR_ = nullptr;
    QDoubleSpinBox* layerCropT_ = nullptr;
    QDoubleSpinBox* layerCropB_ = nullptr;
    QComboBox* layerBlend_ = nullptr;
    QCheckBox* layerVisible_ = nullptr;

    // Input tab controls (Edge-blend suggestion banner + Display / Slice stacked inspector)
    QGroupBox* inOverlapBox_ = nullptr;
    QLabel* inOverlapLabel_ = nullptr;
    QPushButton* inApplyOverlapBlendBtn_ = nullptr;
    QStackedWidget* inputInspectorStack_ = nullptr;

    // Input tab — Selected Display page
    QLabel* inDisplayTitleLabel_ = nullptr;
    QLineEdit* inDisplayName_ = nullptr;
    QCheckBox* inDisplayEnabled_ = nullptr;
    QLabel* inDisplayDeviceLabel_ = nullptr;
    QSpinBox* inDisplayNativeW_ = nullptr;
    QSpinBox* inDisplayNativeH_ = nullptr;
    QLabel* inDisplayVsStageLabel_ = nullptr;
    QDoubleSpinBox* inDisplayStageX_ = nullptr;
    QDoubleSpinBox* inDisplayStageY_ = nullptr;
    QDoubleSpinBox* inDisplayStageW_ = nullptr;
    QDoubleSpinBox* inDisplayStageH_ = nullptr;
    QDoubleSpinBox* inDisplayScaleX_ = nullptr;
    QDoubleSpinBox* inDisplayScaleY_ = nullptr;
    QDoubleSpinBox* inDisplayRotation_ = nullptr;
    QLabel* inDisplaySlicesLabel_ = nullptr;

    // Input tab — Selected Slice page
    QLabel* inputSliceLabel_ = nullptr;
    QLabel* inSelectedPointLabel_ = nullptr;
    QComboBox* inMode_ = nullptr;
    QCheckBox* inUseStageLayer_ = nullptr;
    QComboBox* inStageLayer_ = nullptr;
    QDoubleSpinBox* inX_ = nullptr;
    QDoubleSpinBox* inY_ = nullptr;
    QDoubleSpinBox* inW_ = nullptr;
    QDoubleSpinBox* inH_ = nullptr;
    QDoubleSpinBox* inRotation_ = nullptr;
    QCheckBox* inBypass_ = nullptr;
    QCheckBox* inSolo_ = nullptr;
    QComboBox* inMaskPreset_ = nullptr;
    QCheckBox* inMaskBezier_ = nullptr;
    QCheckBox* inMaskInvert_ = nullptr;

    // Output tab controls
    QComboBox* screenCombo_ = nullptr;
    QComboBox* screenOutputType_ = nullptr;
    QLineEdit* screenOutputName_ = nullptr;
    QSpinBox* screenWidth_ = nullptr;
    QSpinBox* screenHeight_ = nullptr;
    QCheckBox* screenEnabled_ = nullptr;
    QComboBox* screenTestMode_ = nullptr;
    QCheckBox* renderInfoCheck_ = nullptr;
    struct ScreenRuntimeDiagnostics {
        TestPatternMode mode = TestPatternMode::None;
        bool renderInfo = false;
    };
    std::map<uint64_t, ScreenRuntimeDiagnostics> screenDiagnostics_;
    std::deque<uint64_t> previewFrameTimesMs_;
    double previewFps_ = 0.0;
    TestPatternMode screenRuntimeMode(uint64_t screenId) const;
    bool screenRuntimeRenderInfo(uint64_t screenId) const;
    QDoubleSpinBox* screenOpacity_ = nullptr;
    QDoubleSpinBox* screenBrightness_ = nullptr;
    QDoubleSpinBox* screenContrast_ = nullptr;
    QDoubleSpinBox* screenR_ = nullptr;
    QDoubleSpinBox* screenG_ = nullptr;
    QDoubleSpinBox* screenB_ = nullptr;
    QSpinBox* screenDelay_ = nullptr;

    QLabel* outputSliceLabel_ = nullptr;
    QDoubleSpinBox* outX_ = nullptr;
    QDoubleSpinBox* outY_ = nullptr;
    QDoubleSpinBox* outScaleX_ = nullptr;
    QDoubleSpinBox* outScaleY_ = nullptr;
    QDoubleSpinBox* outRotation_ = nullptr;
    QCheckBox* outFlipH_ = nullptr;
    QCheckBox* outFlipV_ = nullptr;
    QCheckBox* outBlackBg_ = nullptr;
    QCheckBox* outIsKey_ = nullptr;
    QDoubleSpinBox* outColorBrightness_ = nullptr;
    QDoubleSpinBox* outColorContrast_ = nullptr;
    QDoubleSpinBox* outColorR_ = nullptr;
    QDoubleSpinBox* outColorG_ = nullptr;
    QDoubleSpinBox* outColorB_ = nullptr;
    QDoubleSpinBox* blendLeft_ = nullptr;
    QDoubleSpinBox* blendRight_ = nullptr;
    QDoubleSpinBox* blendTop_ = nullptr;
    QDoubleSpinBox* blendBottom_ = nullptr;
    QDoubleSpinBox* blendGamma_ = nullptr;
    QDoubleSpinBox* blendPower_ = nullptr;
    QDoubleSpinBox* blendLuminance_ = nullptr;
    QCheckBox* blendAuto_ = nullptr;
    QSpinBox* meshCols_ = nullptr;
    QSpinBox* meshRows_ = nullptr;
    QCheckBox* meshBezier_ = nullptr;
    QComboBox* outMaskPreset_ = nullptr;
    QCheckBox* outMaskBezier_ = nullptr;
    QCheckBox* outMaskInvert_ = nullptr;

    struct DelayedOutputFrame {
        uint64_t timestampMs = 0;
        Image frame;
    };
    std::map<uint64_t, StageOutputWindow*> outputs_;
    std::map<uint64_t, std::deque<DelayedOutputFrame>> delayedOutputs_;
    std::map<uint64_t, std::unique_ptr<SpoutReceiver>> spoutReceivers_;
    std::map<uint64_t, std::unique_ptr<NdiReceiver>> ndiReceivers_;
    std::map<uint64_t, std::unique_ptr<MediaReceiver>> mediaReceivers_;
    std::map<uint64_t, std::unique_ptr<WebReceiver>> webReceivers_;
    std::function<void(const std::string&)> projectPathCallback_;
};

} // namespace rona::stage
