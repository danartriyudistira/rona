#pragma once

#include <QByteArray>
#include <QElapsedTimer>
#include <QMainWindow>
#include <QPixmap>
#include <QPoint>
#include <QPointer>
#include <QStringList>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "rona/ui/clip_cell.h"
#include "nodes/modules/midi/midi_clip_tools.h"
#include "rona/domain/model.h"
#include "rona/project/project.h"
#include "rona/domain/undo_snapshot.h"
#include "nodes/core/node_graph.h"
#include "rona/domain/tempo.h"
#include "rona/domain/transform.h"
#include "rona/engine/mix_state.h"
#include "rona/domain/instance_key.h"
#include "rona/domain/session_controller.h"
#include "rona/domain/timeline_playback.h"
#include "rona/domain/transport_arbiter.h"
#include "rona/domain/placement_runtime.h"
#include "rona/domain/timeline_commands.h"
#include "rona/platform/update_checker.h"

class QCloseEvent;
class QAction;
class QDialog;
class QFrame;
class QPushButton;
class QScreen;
class QResizeEvent;
class QDockWidget;
class QTabBar;
class QRubberBand;
class QTabWidget;
class QEvent;
class QScrollArea;
class QVBoxLayout;
class QComboBox;
class QSlider;
class QToolButton;
class QSpinBox;
class QDoubleSpinBox;
class QGridLayout;
class QHBoxLayout;
class QLabel;
class QPoint;
class QKeyEvent;
class QPushButton;
class QSlider;
class QListWidget;
class QTreeWidget;
class QLineEdit;
class QCheckBox;
class QTimer;
class QWidget;

namespace rona {
class PreviewDisplay;
class OutputWindow;
namespace platform {
class AddonManager;
class DashboardServer;
class ResolumeLink;
}
namespace ui {
class RotaryKnob;
}
}

namespace rona::ui {

class ModSlider;
class TrimBar;
class LayerStrip;
class ColumnHeader;
class NodeEditorWindow;
class SplashScreen;
class MidiClipPanel;
class AudioClipPanel;
class DashboardPanel;
class TimelinePanel;
struct TimelineEditRequest;
class ElidedLabel;
class DockDropPreview;
class DockDragGhost;

/// The first usable Rona window: clip grid, layer strips, transport and a live preview.
class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

    render::MixState* mixState() { return &mix_; }

    void addVideo(const QString& path);
    /// Opens a project file without the file dialog (command line, file association).
    bool openProjectPath(const QString& path);
    void addCuratedSource(const QString& id);
    /// Load a source straight into an explicit grid cell (menu / drag and drop).
    void addCuratedSourceAt(const QString& id, int layer, int column);
    void addFilesAt(const QStringList& paths, int layer, int column);
    /// Adds a built-in source family (or one of its presets) as a new Nodes clip.
    void addFamilyAt(const QString& familyId, const QString& presetId, int layer,
                     int column);
    /// Adds one of the user presets (a saved code page or node graph) as a new clip.
    void addUserPresetAt(const QString& key, int layer, int column);
    /// Captures the clip in `layer`/`column` as a user preset and refreshes the browser.
    void saveSourcePreset(int layer, int column);
    void filterSourceTree(const QString& text);
    void showSourceTreeMenu(const QPoint& position);
    /// Rebuilds the Effects browser from the core effect catalogue.
    void refreshEffectList();
    void filterEffectTree(const QString& text);
    /// Adds an effect (or one of its presets) to the current effect target: the selected
    /// clip, the selected layer, or the composition.
    void addEffectToSelectedTarget(const QString& kind, const QString& presetId);
    /// Adds an effect token ("bloom" or "bloom/soft-glow") directly to the clip at (layer, col).
    void addEffectToClipAt(int layer, int column, const QString& effectToken);
    enum class EffectScope { Clip, Layer, Composition };
    void setEffectScope(EffectScope scope);
    void rebuildLayerEffects();
    void rebuildCompositionEffects();
    bool trigger(int layer, int column);
    void launchColumn(int column);
    /// Independent Layer Control display groups: M/A/V sliders, left controls
    /// (X/B/S/blend/name/lock/bus) and right controls (monitor/transport/transition).
    void setLayerDisplayOptions(bool showSliders, bool showLeftControls, bool showRightControls);
    /// Compatibility wrapper: compact = cells + sliders only (controls hidden).
    void setLayerCompactMode(bool compact) { setLayerDisplayOptions(true, !compact, !compact); }
    /// Shared Timeline command entry point (UI, Node Editor bridge, MCP use the same registry).
    bool executeTimelineCommand(const std::string& id, const std::string& paramsJson,
                                std::string* resultJson = nullptr,
                                std::string* error = nullptr);
    std::string timelineCommandCatalogJson() const;
    void openLayerAudioFxEditor(int fxIndex);
    void openCompositionAudioFxEditor(int fxIndex);
    void resetLayout();
    /// View -> About RONA: opens the splash screen as an about window (stays until closed).
    void showAboutSplash();
    /// Help -> Check for Updates... / splash update card.
    void checkForUpdatesInteractive();
    /// Phase 2 in-app update: download, verify, extract, swap Rona.app and restart.
    void startAppUpdate(const rona::UpdateInfo& info);
    /// Global transport (Layer Control play/pause/stop): act on every active layer/clip,
    /// not only the selected cell.
    void globalTransportPlay();
    void globalTransportPause();
    void globalTransportStop();
    void updateTransportButtons();
    void updateTransportButtons(bool anyActive);

signals:
    /// Emitted when an output window opens or closes, so the Outputs dialog refreshes.
    void outputsChanged();

protected:
    void closeEvent(QCloseEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void saveLayout();
    void restoreLayout();
    void applyDefaultSizes();
    /// Arranges every panel in its factory position (used by Reset layout).
    void applyDefaultDockLayout();
    /// Moves the main Dashboard/Timeline docks to the area selected by mainPanelPosition_.
    void applyMainPanelDockPosition();
    /// Brings a dock to the front, activating its tab when it shares an area.
    void showPanelDock(QDockWidget* dock);
    /// Rebuilds the Sources list from the built-in catalogue.
    void refreshSourceList();
    /// G4.3 bridge: SessionController owns launch/trigger/quantise decisions; LayerRuntime
    /// (mix_.layers) remains the render-facing mirror updated from controller events.
    void syncSessionControllerLocked();
    void publishSchedulerQueueLocked();
    void applySessionControllerEventsLocked(double beat, bool& changed, bool& triggeredNow,
                                            bool& anyLaunched);
    /// v0.3 M2: Timeline transport/playback runtime (dormant until started by Timeline UI/MCP).
    void syncTimelinePlaybackConfigurationLocked();
    void applyTimelineEventsLocked(const std::vector<core::TimelinePlaybackEvent>& events,
                                   double beat, bool& changed, bool& triggeredNow);
    void registerTimelineCommands();
    bool applyTimelineEditRequest(const TimelineEditRequest& request, std::string* errorOut);
    /// Starts/Stops/seeks/scrubs the composition Timeline through the shared master clock.
    void timelinePlay();
    void timelineStop();
    void timelineSeekTick(int64_t tick);
    void timelineScrubBegin();
    void timelineScrubTick(int64_t tick);
    void timelineScrubEnd(int64_t tick);
    /// Remembers the active Timeline page playhead (UI state; not persisted in the project).
    void rememberTimelinePlayhead();
    /// Manual Session launch on a layer takes over until the next Timeline boundary.
    void noteManualSessionOverrideLocked(int layer);
    /// Where a dragged panel dock/tab will land: tab with a target panel, split one side of
    /// it (exact preview rectangle), dock to a window edge, or float outside the window.
    struct DockDropTarget {
        enum class Mode {
            None,
            Float,
            Tab,
            SplitLeft,
            SplitRight,
            SplitTop,
            SplitBottom,
            DockLeft,
            DockRight,
            DockTop,
            DockBottom,
            ReorderTab
        };
        Mode mode = Mode::None;
        QDockWidget* target = nullptr;
        QTabBar* tabBar = nullptr; ///< target tab bar for ReorderTab
        int tabIndex = -1;         ///< target tab index for ReorderTab
        QRect previewRect; ///< local MainWindow coordinates
        QString action;    ///< short guide label shown in the preview/ghost pill
    };
    DockDropTarget computeDockDropTarget(QDockWidget* dock, const QPoint& globalPos) const;
    QRect dockAreaLocalRect() const;
    void beginDockDrag(QDockWidget* dock, const QPoint& globalPos, QTabBar* tabBar);
    void updateDockDragGuide(QDockWidget* dock, const QPoint& globalPos);
    void applyDockDrop(QDockWidget* dock, const QPoint& globalPos,
                       const DockDropTarget& target);
    void cleanupDockDrag();
    /// A tabbed panel shows the tab bar as its only header; a lone dock needs its own
    /// title bar back so it can still be moved.
    void refreshDockHeaders();
    bool clipPanelVisible() const;
    void clearAllLayers();
    void cancelQueuesLocked();
    bool placeClip(core::Clip clip);
    bool placeClipAt(int layer, int column, core::Clip clip, bool fire = false);
    LayerStrip* makeLayerStrip(int layer);
    void selectLayer(int layer);
    void selectCell(int layer, int column);
    void moveClip(int fromLayer, int fromColumn, int toLayer, int toColumn);
    void swapLayers(int fromLayer, int toLayer);
    void renameLayerTo(int layer, const QString& name);
    void renameClipTo(int layer, int column, const QString& name);
    void showLayerMenu(int layer, const QPoint& globalPos);
    /// Locks/unlocks a layer in the TransportArbiter (Timeline-owned override and Session
    /// triggers on locked layers are rejected). UI badges refresh immediately.
    void setLayerLocked(int layer, bool locked);
    /// Runtime toggle for Preferences > Features > Enable Timeline Editor: shows/hides the
    /// Timeline dock + Panels action and stops/rejects Timeline transport when disabled.
    void applyTimelineEditorEnabled(bool enabled);
    /// Runtime toggle for Preferences > Features > Enable Node Editor: closes/rejects the
    /// Node Editor window and hides editor entry points; runtime ClipGraph playback stays.
    void applyNodeEditorEnabled(bool enabled);
    void addLayer(int insertIndex = -1);
    void duplicateLayer(int layer);
    void removeLayer(int layer);
    void showColumnMenu(int column, const QPoint& globalPos);
    void addColumn(int insertIndex = -1);
    void duplicateColumn(int column);
    void removeColumn(int column);
    void renameColumn(int column);
    void clearColumn(int column);
    void layerTransportStep(int layer, int direction);
    void applyPreviewSource();
    void updateEdgeIndicators();
    void buildUi();
    void rebuildGrid();
    void refreshGrid();
    /// Thumbnail-only fast path: repaints just the cells/strip monitor that received stills.
    void refreshGridThumbnails(const std::vector<uint64_t>& clipIds);
    /// Lazily PNG-encodes thumbnails captured since the last save, off the live trigger path.
    void encodePendingThumbnails();
    void addVideosDialog();
    void tick();
    void clearLayer(int layer);
    void renameLayer(int layer);
    void ejectLayer(int layer);
    void clearClip(int layer, int column);
    void copyClip(int layer, int column);
    void pasteClip(int layer, int column);
    void duplicateClip(int layer, int column);
    void renameClip(int layer, int column);
    void setClipColor(int layer, int column, int color);
    /// Resolume-style still thumbnails: capture the clip's current frame once, or load a
    /// custom image. Neither path refreshes on a timer.
    void updateClipThumbnail(int layer, int column);
    void customClipThumbnail(int layer, int column);
    void setClipThumbnailImage(uint64_t clipId, const QImage& image);
    void resetClipSpeed(int layer, int column);
    void applyTriggerLocked(int layer, int column);
    void handleEndedLocked(size_t layer, uint64_t clipId);
    void showClipMenu(int layer, int column, const QPoint& globalPos);
    void setPreview(int layer, int column);
    /// Updates the preview/selection state. Caller must hold mix_.mutex.
    void setPreviewStateLocked(int layer, int column);
    /// Coalesces expensive inspector rebuilds triggered by rapid cell/clip switching.
    void scheduleInspectorRebuild(int delayMs = 160);
    /// OBS-style monitors: preview/program in studio mode, program only otherwise.
    void setStudioMode(bool on);
    /// Live output: the program shows the live composition. Studio can stay on at the
    /// same time, which edits the selection on the preview while the program runs live.
    void setLiveMode(bool on);
    /// Pushes the project canvas size to the monitors and the composition source.
    void syncCanvasSize();
    /// Program monitor header: canvas size and fit mode.
    void updateProgramLabel();
    /// The preview monitor's Fit/Fill/1:1/Stretch acts on the clip being previewed.
    bool previewClipTarget(int& layer, int& column);
    rona::core::FitMode previewClipFit();
    void setPreviewClipFit(rona::core::FitMode mode);
    void updatePreviewFitButton();
    /// Changes the project canvas, scaling pixel-based clip sizes (Resize W/H).
    void setCanvasSize(int width, int height);
    /// Output windows: fullscreen program on any screen, independent of the canvas size.
    void togglePrimaryFullscreen();
    void showOutputsDialog();
#if defined(RONA_HAVE_DISPLAY)
    /// Embedded Advanced Display: Rona Display (.rsm) editor/output publisher.
    void showStageMappingDialog();
#endif
    void toggleOutputOn(QScreen* screen, core::FitMode mode, bool fullscreen);
    void closeAllOutputs();
    void destroyOutputs();
    OutputWindow* outputForScreen(QScreen* screen) const;
    PreviewDisplay* editDisplay() const;
    /// OBS-style transform editing in the preview monitor.
    void transformPress(const QPointF& point, Qt::KeyboardModifiers modifiers,
                        Qt::MouseButton button);
    void transformMove(const QPointF& point, Qt::KeyboardModifiers modifiers);
    void transformRelease(const QPointF& point);
    void syncTransformTarget();
    /// Rect of a clip in composition pixels, resolved through its live source.
    core::TransformRect clipTransformRectFor(const core::Clip& clip);
    void writeTransform(uint64_t clipId, const core::TransformRect& rect, bool applyScale);
    /// The clip shown in the preview monitor, which is what the gizmo edits.
    bool previewedClip(core::Clip& out);
    /// Select the grid cell that holds `clipId`, so the inspector follows the preview.
    void selectClipById(uint64_t clipId);
    struct ModTickState {
        std::array<float, 8> dashboard{};
        float crossfaderPhase = 0.5f;
        std::array<float, 3> compFft{};
        std::array<float, 3> extFft{};
        std::array<float, 3> clipFft{}; ///< selected clip's FFT (matches clip effect/transform)
        /// Active clip FFT per layer (matches the renderer's layer-effect Clip FFT input).
        std::vector<std::array<float, 3>> layerClipFft;
        double activeSince = -1.0;
        const core::Clip* clip = nullptr;
        const core::Layer* layer = nullptr;
    };
    void updateClipModulation(const ModTickState& state);
    /// Pushes modulated values of pinned node parameters into the live Nodes sources.
    void updateNodeParamStream();
    /// Registers every inline Website page (HTML/CSS/JS in the project) with the local
    /// server and points its clip at the current port. Called after load and creation.
    void syncCodePages();
    /// Pinned parameters of the graph currently open in the Node Editor, used to rebuild
    /// the clip panel only when the pin list actually changes.
    std::string nodeEditorExposedSignature_;
    void updateClipTransport();
    void syncProjectBpmToSources();
    void enforceUiTransport();
    /// Drives the virtual mouse (sliders or a recorded take) for interactive sources.
    void updateVirtualInput();
    /// " • audio: stretch 0.31x" and friends, for the status bar.
    QString audioStatusText();
    /// Cached audio readout for the status bar (refreshed a few times a second, not at the
    /// 30 Hz UI tick) and the state that produced it.
    QString audioStatusCache_;
    double audioStatusAt_ = -1.0;
    /// Publishes the clips that need time-stretching to the audio engine and keeps the
    /// native source muted while the engine owns the sound.
    void syncAudioEngine();
    /// Keeps ClipAudioEdit sample trim frames + warped played window in sync with the
    /// Clip panel's legacy In/Out seconds trim.
    void syncAudioEditTrimFromSeconds(uint64_t clipId, double inSeconds, double outSeconds);
    void clearClipAudioPlanCache() { clipAudioPlanCache_.clear(); }
    /// Mutes native audio for clips that just left the output, so switching a layer clip
    /// cannot leave the previous clip's audio running.
    void gateNativeAudio();
    void scheduleTrimSnap();
    void setStatusNotice(const QString& text, double seconds = 3.0);
    void syncCurrentDeckSnapshotLocked();
    void rebuildDeckBar();
    void switchToDeck(size_t deckIndex);
    void addNewDeck(bool duplicateCurrent = false);
    void renameDeck(size_t deckIndex);
    void removeDeck(size_t deckIndex);
    void refreshDashboardPanel();
    void syncDashboardPanel();
    void handleDashboardControlValue(uint64_t controlId, int cellIndex, float normalizedValue);
    void applyDashboardBindings(const std::vector<core::DashboardGroupBinding>& bindings,
                                float normalizedValue);
    bool applyDashboardTargetLocked(const std::string& target, float value);
    void triggerCells(const std::vector<core::DashboardMatrixTarget>& targets);
    void pollDashboardMidi();
    void startDashboardMidiLearn(uint64_t controlId, int cellIndex = 0);
    void showDashboardControlMenu(uint64_t controlId, int cellIndex, const QPoint& globalPos);
    void captureActiveClipsToMatrixCell(uint64_t controlId, int cellIndex);
    void setDashboardPerformanceMode(bool on);
    void openDashboardEditor();
    core::json dashboardEditorState();
    void applyResolumeUiSettings(bool restartLink);
    void saveResolumePreferences();
    void syncResolumeLink(bool force = false);
    void refreshResolumeUi();
    bool applyDashboardEditorConfig(const core::json& configValue, std::string* error);
    void syncLayerToTransport(int layer, double beatOverride = -1.0, bool announce = true);
    void resyncTransportAndLayers();
    void showLayerAutopilotMenu(int layer, const QPoint& globalPos);
    void ensureProxyForClip(uint64_t clipId, const std::string& path);
    void ensureProxyForLastClip(const std::string& path);
    void openInteractWindow(int layer, int column, bool record = false);
    /// Everything the HTML source can configure, in one popup: URL, CSS, frame size, FPS,
    /// virtual input sliders and the recorded mouse take.
    void openHtmlSettings(int layer, int column);
    void openNodeEditor(int layer, int column);
    /// Applies a Node Editor / command graph edit to the pool clip with `clipId`, syncing
    /// the ClipGraph source of truth, legacy Clip mirror and live renderer updates.
    bool applyClipGraphEdit(uint64_t clipId, const core::NodeGraph& changed,
                            bool clipGraphMode);
    /// v0.3 M3 Timeline panel: refresh from comp_, seek transport, add selected clip at
    /// playhead, and accept Session cell drops from the grid.
    void refreshTimelinePanel();
    void onTimelineScrubBegin();
    void onTimelineScrub(int64_t tick);
    void onTimelineScrubEnd(int64_t tick);
    void onTimelineToggleTransport();
    void onTimelineToggleArm();
    void onTimelineEdit(const TimelineEditRequest& request);
    void onTimelineAddClip(int layerRow, int64_t tick);
    void onTimelineDropClip(int sessionLayer, int sessionColumn, int layerRow, int64_t tick);
    void addClipToTimeline(int sessionLayer, int sessionColumn, int layerRow, int64_t tick);
    /// Mutates a clip's node graph (rona_nodes source graph or ClipGraph) and pushes the
    /// change to the live source, including pinned-slider and 3D editor edits.
    bool mutateClipNodeGraph(int layer, int column,
                             const std::function<void(core::NodeGraph&)>& mutate);
    /// Opens the interactive 3D Camera View dialog for the clip's camera3d node.
    void openClipCameraView(int layer, int column);
    /// Opens the interactive 3D Light Editor dialog for the clip's first light3d node.
    void openClipLightEditor(int layer, int column);
    /// Shared camera/light editor launcher for a clip's 3D nodes.
    void openClip3DEditor(int layer, int column, bool camera);
    /// Converts a media clip into the optional node-composition bridge. Legacy clips are
    /// untouched until the user explicitly chooses this. Returns false when not eligible.
    bool convertClipToNode(int layer, int column);
    /// Right-click Convert to HAP: background MOV(HAP Q/HAP) transcode via ffmpeg and
    /// swap the clip's video asset while preserving trim/cue/warp/audio edit state.
    void convertClipToHap(int layer, int column);
    /// Convert-to-HAP entry point from the in-app file browser (converts the file only,
    /// without rebinding a clip).
    void convertFileToHap(const QString& path);
    /// Shared HAP conversion dialog/progress/job runner. ownerClipId is 0 for a plain file
    /// conversion; onConverted returns false when the clip disappeared before completion.
    void beginHapConversion(const QString& inputPath, double durationSeconds,
                            uint64_t ownerClipId,
                            std::function<bool(const std::string&)> onConverted);
    /// Applies a finished HAP transcode to the clip. Returns false when the clip no longer
    /// exists (deleted or replaced while ffmpeg was running).
    bool applyConvertedHapAsset(int layer, int column, uint64_t clipId,
                                const std::string& newPath);
    /// Applies an edit to a converted split-clip graph, syncs the legacy mirror and pushes
    /// the resulting source/media updates. Returns false when the clip is not converted.
    /// Drops a video/AV file onto an occupied media cell: swaps the media.video +
    /// media.audio lanes for the new file while leaving clip/graph effects, transform and
    /// modulation untouched (the cell keeps playing if it was active).
    bool replaceClipMediaPreservingEffects(int layer, int column, const QString& path);
    bool editConvertedClip(int layer, int column,
                           const std::function<void(rona::core::Clip&)>& change,
                           bool rebuildPanel);
    /// Refreshes every converted clip's media_clip node from its legacy mirror before
    /// saving/opening the node editor. Caller holds mix_.mutex.
    void syncConvertedClipGraphsLocked();
    /// Double-click on a clip: open whatever editor that clip has.
    void openClipEditor(int layer, int column);
    void openPreferences();
    void applyMidiDawEnabled(bool enabled, bool persist, bool showNotice = false);
    void applyAppTheme(const QString& themeId);
    void closeNodeEditor();
    void rebuildInspector();
    /// Resolume-style clip panel for media clips: transport, cue points, transition and the
    /// audio/video source cards. Other sources keep the generic inspector.
    void buildMediaClipPanel(
        int layer, int column, const rona::core::Clip& clip, const rona::core::json& settings,
        bool audioOnly,
        const std::function<void(const std::function<void(rona::core::Clip&)>&)>&
            updateClipProps);
    void refreshLayerPanel();
    void refreshBusPanel();
    void refreshCompositionAudioFxPanel();
    void refreshMidiClipPanel();
    void refreshAudioClipPanel();
    void flushPendingNodeMidiGraphUpdate();
    void createMidiClipAt(int layer, int column, const core::MidiClipData& initialData,
                          const std::string& suggestedInstrument,
                          const QString& clipTitle = QString());
    void browseLayerVstInstrument(int layer);
    void openLayerVstGui(int layer);
    void connectNodeMidiIn(uint64_t clipId);
    void ensureNodeInstrumentGraph(int layer, int column);
    void showAttachVisualMenu(int layer, int column, const QPoint& globalPos);
    void attachVisualFamilyToClip(int layer, int column, const QString& familyId,
                                  const QString& presetId);

    /// Undo/redo: snapshots of the document plus the playback mapping. The editor commits a
    /// snapshot when a gesture ends (mouse release) and on a timer, so a drag is one step.
    struct UndoState {
        core::UndoSnapshot snapshot;
        std::vector<render::LayerRuntime> layers;
        std::optional<std::pair<int, int>> lastCell;
        int selectedLayer = -1;
        int selectedColumn = -1;
    };
    UndoState captureUndoState(const core::UndoSnapshot* previous = nullptr);
    void commitUndo(bool force = false, bool pollOnly = false);
    void resetUndoHistory();
    void undo();
    void redo();
    void restoreUndoState(const UndoState& state);
    void trimUndoHistory();
    size_t undoHistoryBytes() const;
    void updateUndoActions();
    /// Keeps an internally probed value (media duration) out of the undo history: it is not a
    /// user edit, so the baseline copy absorbs it without pushing a snapshot.
    void absorbUndoMetadata(uint64_t clipId, double mediaSecs);
    /// Drops per-clip runtime/UI state when the clip is deleted or replaced, so long
    /// sessions cannot accumulate entries for ids that no longer exist.
    void forgetClipState(uint64_t clipId);
    void keyPressEvent(QKeyEvent* event) override;
    void openProject();
    void resetProject();
    void saveProject(bool saveAs);
    /// Synchronises runtime state (decks, converted ClipGraphs, VST state, SVG documents,
    /// transform nodes) and returns the composition snapshot used for Save/Cleanup.
    core::Composition buildSaveSnapshot();
    /// Project media management (Blender-style reference / pack / unpack / cleanup).
    void showProjectMediaDialog();
    void packAllProjectMedia();
    /// Relinks all missing media resources to a new base folder.
    /// Presents a dialog to select the new folder and checks if files exist at the new location.
    void on_actionRelink_Missing_Media_triggered();
    void unpackAllProjectMediaInteractive();
    void cleanupUnusedProjectMedia();
    void unpackProjectMedia(const std::vector<std::string>& keys, bool all, bool restoreOriginal,
                            const QString& customDir);
    std::vector<core::MediaResourceInfo> snapshotProjectMedia();
    core::ProjectMediaInfo projectMedia_;
    bool projectAutoPack_ = false;
    /// Freeze / Cook clip cache (offline HAP bake + locked playback).
    void freezeClipAt(int layer, int column);
    void unlockClipAt(int layer, int column);
    void recookClipAt(int layer, int column);
    void startClipCook(int layer, int column, const core::CookRecipe& recipe, uint64_t clipId);
    void cleanupCookCacheNow();
    void showBatchOptimizeDialog();
    void syncCookRuntimePaths();
    core::CookRecipe defaultCookRecipeForClip(const core::Clip& clip) const;
    std::string cookProjectDir() const;
    /// True when the clip has a valid baked audio file in the cook cache. Fills `audioPath`
    /// and caches key verification per clip so the audio tick never re-hashes assets.
    bool cookedAudioReadyForClip(const core::Clip& clip,
                                 const core::LayerInstrumentSpec& layerInstrument,
                                 std::string& audioPath);
    /// Periodic crash-recovery snapshot in the cache dir while a project has unsaved edits.
    void autosaveTick();
    void recoverAutosave();
    void clearAutosaveFiles();
    void refreshRecoverAutosaveAction();
    int firstLayerWithEmptySlot() const;
    int firstEmptyColumn(int layer) const;

    core::Composition comp_;
    core::BeatClock clock_;
    core::SessionController sessionController_;
    core::TimelinePlayback timelinePlayback_;
    core::TransportArbiter transportArbiter_;
    core::PlacementRuntimeService placementRuntime_;
    core::ClipLaneRegistry timelineLaneRegistry_;
    core::TimelineCommandRegistry timelineCommands_;
    bool timelineConfigValid_ = false;
    core::Timeline timelineConfigured_;
    uint64_t timelineConfiguredPageId_ = 0;
    std::vector<uint64_t> timelineLayerIdsConfigured_;
    /// Cached SessionController layer configs; rebuilt only when clip/layer config changes
    /// instead of copying every cell on the 30 Hz UI tick.
    std::vector<uint64_t> sessionConfiguredLayerIds_;
    std::vector<core::SessionLayerConfig> sessionLayerConfigCache_;
    bool sessionLayerConfigValid_ = false;
    double timelineMasterBeatLast_ = 0.0;
    render::MixState mix_;
    PreviewDisplay* preview_ = nullptr;
    PreviewDisplay* clipPreview_ = nullptr;
    QWidget* gridHost_ = nullptr;
    QWidget* deckBarWidget_ = nullptr;
    QWidget* deckCrossfaderWidget_ = nullptr;
    QVBoxLayout* centralLayout_ = nullptr;
    bool layerShowSliders_ = true;
    bool layerShowLeft_ = true;
    bool layerShowRight_ = true;
    QScrollArea* headerScroll_ = nullptr;
    QScrollArea* bodyScroll_ = nullptr;
    QWidget* headerContent_ = nullptr;
    QWidget* rowContent_ = nullptr;
    QVBoxLayout* rowsLayout_ = nullptr;
    QLabel* topIndicator_ = nullptr;
    QLabel* bottomIndicator_ = nullptr;
    std::vector<QWidget*> rowWidgets_;
    QHBoxLayout* rootLayout_ = nullptr;
    QDoubleSpinBox* bpmBox_ = nullptr;
    QComboBox* quantiseBox_ = nullptr;
    QComboBox* addLayerBox_ = nullptr;
    QSlider* masterSlider_ = nullptr;
    QSlider* fftGainSlider_ = nullptr;
    QLabel* status_ = nullptr;
    QString statusNotice_;
    double statusNoticeUntil_ = 0.0;
    QTimer* timer_ = nullptr;
    QTimer* inspectorRebuildTimer_ = nullptr;
    QTimer* tempoJogTimer_ = nullptr;
    QElapsedTimer elapsed_;
    QElapsedTimer tempoJogClock_;
    double tempoJogSavedBpm_ = 120.0;
    int tempoJogDirection_ = 0;
    double time_ = 0.0;
    double lastTick_ = 0.0;
    std::vector<std::optional<size_t>> errorColumn_;
    std::optional<std::pair<size_t, size_t>> previewCell_;
    std::optional<std::pair<int, int>> lastCell_;
    /// Clip whose inspector is on screen; used to move to the Clip tab only on a change.
    uint64_t inspectorClipId_ = 0;
    std::string projectPath_;
    QTimer* autosaveTimer_ = nullptr;
    QAction* recoverAutosaveAction_ = nullptr;
    bool recoveringAutosave_ = false;
    bool autosaveBaselineValid_ = false;
    core::Composition autosaveBaseline_;

    QDockWidget* previewDock_ = nullptr;
    QDockWidget* programDock_ = nullptr;
    QDockWidget* mixerDock_ = nullptr;
    QDockWidget* compositionDock_ = nullptr;    QDockWidget* layerDock_ = nullptr;
    QDockWidget* clipDock_ = nullptr;
    QDockWidget* midiClipDock_ = nullptr;
    MidiClipPanel* midiClipPanel_ = nullptr;
    QDockWidget* audioClipDock_ = nullptr;
    AudioClipPanel* audioClipPanel_ = nullptr;
    /// Which media.audio node the Audio Clip panel is editing (multi-lane ClipGraphs) and
    /// one-shot node target requested by Node Editor's "Edit Warp / Audio..." button.
    uint64_t audioPanelClipId_ = 0;
    uint32_t audioPanelAudioNodeId_ = 0;
    uint32_t pendingAudioPanelNodeId_ = 0;
    std::string midiDrumVoicesCacheKey_;
    std::vector<core::DrumPadVoice> midiDrumVoicesCache_;
    /// Coalesces expensive panel/grid/undo refreshes while an instrument slider is dragged.
    uint64_t instrumentUiRefreshToken_ = 0;
    uint64_t pendingNodeMidiClipId_ = 0;
    std::optional<core::MidiClipData> pendingNodeMidiData_;
    QDockWidget* groupDock_ = nullptr;
    QDockWidget* sourcesDock_ = nullptr;
    QDockWidget* effectsDock_ = nullptr;
    QDockWidget* filesDock_ = nullptr;
    QTreeWidget* sourceList_ = nullptr;
    QLineEdit* sourceSearch_ = nullptr;
    QTreeWidget* effectList_ = nullptr;
    QLineEdit* effectSearch_ = nullptr;
    QLabel* effectScopeLabel_ = nullptr;
    QVBoxLayout* layerEffectsBody_ = nullptr;
    QVBoxLayout* compEffectsBody_ = nullptr;
    EffectScope effectScope_ = EffectScope::Clip;
    /// Panel-tab drag state. A tab is the only header of a docked panel, so dragging it is
    /// what moves the panel between dock areas.
    QTabBar* dragTabBar_ = nullptr;
    QDockWidget* dragTabDock_ = nullptr;
    QPoint dragTabPress_;
    bool dragTabActive_ = false;
    bool dragFromTitleBar_ = false;
    DockDropPreview* dockDropPreview_ = nullptr;
    DockDragGhost* dockDragGhost_ = nullptr;
    QTimer* dockHeaderTimer_ = nullptr;
    uint64_t dockHeaderTopologyHash_ = 0;
    /// Composition tab: the project canvas (its size is the output frame).
    QSpinBox* canvasWidth_ = nullptr;
    QSpinBox* canvasHeight_ = nullptr;
    QComboBox* canvasPreset_ = nullptr;
    QComboBox* masterOutputCombo_ = nullptr;
    /// Layer tab: controls for the selected layer (pan and column-trigger mode are only here).
    QWidget* layerPanel_ = nullptr;
    QWidget* groupPanel_ = nullptr;
    QWidget* layerBody_ = nullptr;    QLabel* layerNameLabel_ = nullptr;
    QComboBox* layerBlendCombo_ = nullptr;
    QSlider* layerOpacitySlider_ = nullptr;
    QSlider* layerVolumeSlider_ = nullptr;
    QSlider* layerMasterSlider_ = nullptr;
    QSlider* layerPanSlider_ = nullptr;
    QLabel* layerPanLabel_ = nullptr;
    QComboBox* layerColumnCombo_ = nullptr;
    QComboBox* layerAudioOutCombo_ = nullptr;
    QComboBox* layerInstrumentCombo_ = nullptr;
    QComboBox* layerMidiOutCombo_ = nullptr;
    QComboBox* layerMidiOutChanCombo_ = nullptr;
    QSpinBox* layerMidiOutOffsetSpin_ = nullptr;
    bool midiDawUiInitialized_ = false;
    bool midiDawLastEnabled_ = true;
    std::unordered_map<uint64_t, std::string> cookedAudioVerifiedKey_;
    QPushButton* layerVstBrowseBtn_ = nullptr;
    QPushButton* layerVstGuiBtn_ = nullptr;
    QComboBox* layerAudioFxCombo_ = nullptr;
    QPushButton* layerAudioFxAddBtn_ = nullptr;
    QListWidget* layerAudioFxList_ = nullptr;
    QPushButton* layerAudioFxRemoveBtn_ = nullptr;
    QPushButton* layerAudioFxMoveUpBtn_ = nullptr;
    QPushButton* layerAudioFxMoveDownBtn_ = nullptr;
    QPushButton* layerAudioFxBypassBtn_ = nullptr;
    QPushButton* layerAudioFxVstBtn_ = nullptr;
    QPushButton* layerAudioFxGuiBtn_ = nullptr;
    /// Composition tab: master Audio FX chain (processes the summed master output).
    QComboBox* compAudioFxCombo_ = nullptr;
    QPushButton* compAudioFxAddBtn_ = nullptr;
    QListWidget* compAudioFxList_ = nullptr;
    QPushButton* compAudioFxRemoveBtn_ = nullptr;
    QPushButton* compAudioFxMoveUpBtn_ = nullptr;
    QPushButton* compAudioFxMoveDownBtn_ = nullptr;
    QPushButton* compAudioFxBypassBtn_ = nullptr;
    QPushButton* compAudioFxVstBtn_ = nullptr;
    QPushButton* compAudioFxGuiBtn_ = nullptr;
    double nextMidiPollAt_ = 0.0;
    uint64_t liveMidiPreviewClipId_ = 0;
    std::optional<core::MidiClipData> liveMidiPreviewData_;
    /// Composition tab: RONA -> Resolume Link (master control, one-way).
    platform::ResolumeLink* resolumeLink_ = nullptr;
    QCheckBox* resolumeEnableCheck_ = nullptr;
    QLineEdit* resolumeHostEdit_ = nullptr;
    QSpinBox* resolumeOscPortSpin_ = nullptr;
    QSpinBox* resolumeWebPortSpin_ = nullptr;
    QSpinBox* resolumeLayersSpin_ = nullptr;
    QSpinBox* resolumeColumnsSpin_ = nullptr;
    QCheckBox* resolumeTriggersCheck_ = nullptr;
    QCheckBox* resolumeBpmCheck_ = nullptr;
    QCheckBox* resolumeClearCheck_ = nullptr;
    QCheckBox* resolumeTakeoverCheck_ = nullptr;
    QPushButton* resolumeRefreshBtn_ = nullptr;
    QLabel* resolumeStatusLabel_ = nullptr;
    bool resolumeLoadingUi_ = false;
    /// Composition tab: internal audio buses (track -> bus -> master routing).
    QListWidget* busList_ = nullptr;
    QLineEdit* busNameEdit_ = nullptr;
    QSlider* busVolumeSlider_ = nullptr;
    QSlider* busPanSlider_ = nullptr;
    QLabel* busPanLabel_ = nullptr;
    QCheckBox* busMuteCheck_ = nullptr;
    QPushButton* busRemoveButton_ = nullptr;
    QWidget* clipBody_ = nullptr;
    QVBoxLayout* clipForm_ = nullptr;
    QLabel* clipSelection_ = nullptr;
    QScrollArea* clipScroll_ = nullptr;
    ModSlider* clipOpacitySlider_ = nullptr;
    ModSlider* clipSpeedSlider_ = nullptr;
    /// Virtual-input sliders of the selected clip, by modulation key. They are pushed an
    /// effective value every tick so Timeline/BPM/FFT motion is visible on the bar too.
    std::vector<std::pair<std::string, ModSlider*>> clipInputSliders_;
    /// UI-only: Transform card collapsed in the clip effect pipeline stack.
    bool transformStackCollapsed_ = false;
    /// Progress 0..1 of a clip on the transport, for Timeline-mode modulation.
    float clipProgressFor(uint64_t clipId, const core::ModConfig& config);
    TrimBar* clipTrimBar_ = nullptr;
    /// BPM snap for the video trim bar: In snaps to the beat grid, Out snaps to a whole
    /// number of beats from In so the loop duration follows the project tempo.
    bool trimBpmSnap_ = true;
    double trimSnapBeats_ = 1.0; ///< grid step in beats (4 = bar, 1 = beat, 0.5, 0.25)
    /// Monitor swap chains are paused while the composition is the cached idle black frame.
    bool displaysPaused_ = false;
    QDoubleSpinBox* clipInSpin_ = nullptr;
    QDoubleSpinBox* clipOutSpin_ = nullptr;
    QDoubleSpinBox* clipCueSpin_ = nullptr;
    QLabel* clipPlayheadLabel_ = nullptr;
    QComboBox* clipMultiplierCombo_ = nullptr;
    QSlider* clipPositionSlider_ = nullptr;
    QComboBox* clipCueCombo_ = nullptr;
    QLabel* beatDots_[4] = {nullptr, nullptr, nullptr, nullptr};
    QHBoxLayout* deckTabsLayout_ = nullptr;
    QWidget* deckTabsHost_ = nullptr;
    QToolButton* layerTransportPlay_ = nullptr;
    QToolButton* layerTransportPause_ = nullptr;
    QToolButton* layerTransportStop_ = nullptr;
    bool transportPaused_ = false;         ///< global transport pause (all clips + clock)
    bool previewStoppedByTransport_ = false; ///< stop froze the preview clip too
    QDockWidget* dashboardDock_ = nullptr;
    QDockWidget* timelineDock_ = nullptr;
    TimelinePanel* timelinePanel_ = nullptr;
    int64_t timelinePlayheadTick_ = 0;
    std::unordered_map<uint64_t, int64_t> timelinePagePlayheads_;
    bool timelinePanelDirty_ = false;
    DashboardPanel* dashboardPanel_ = nullptr;
    QAction* dashboardPerformanceAction_ = nullptr;
    QAction* layerSlidersAction_ = nullptr;
    QAction* layerLeftAction_ = nullptr;
    QAction* layerRightAction_ = nullptr;
    platform::DashboardServer* dashboardServer_ = nullptr;
    platform::AddonManager* addonManager_ = nullptr;
    std::unordered_map<uint64_t, float> dashboardValues_;
    struct NodeParamGraphCache {
        std::string raw;
        rona::core::NodeGraph graph;
    };
    std::unordered_map<uint64_t, NodeParamGraphCache> nodeParamGraphCache_;
    /// Last param-patch payload sent per clip, so unchanged evaluated values do not enqueue
    /// redundant SourceUpdates / OBS source updates every UI tick.
    std::unordered_map<uint64_t, std::string> nodeParamPatchCache_;
    std::vector<int> lastLayerColumn_;
    uint64_t dashboardMidiCursor_ = 0;
    bool dashboardMidiCursorReady_ = false;
    std::vector<std::string> dashboardMidiDevices_;
    std::unordered_map<uint64_t, bool> dashboardMidiButtonState_;
    std::unordered_map<int, float> dashboardActiveNotes_;
    bool dashboardLearnActive_ = false;
    uint64_t dashboardLearnControl_ = 0;
    int dashboardLearnCell_ = 0;
    bool dashboardPerformanceMode_ = false;
    QByteArray dashboardSavedState_;
    bool dashboardSavedMenuVisible_ = true;
    bool dashboardSavedStatusVisible_ = true;
    std::vector<bool> dashboardSavedToolbarVisible_;
    double nextDashboardUiRefresh_ = 0.0;
    bool dashboardUiDirty_ = false;
    QLabel* fpsLabel_ = nullptr;
    QLabel* perfLabel_ = nullptr;
    QLabel* masterPct_ = nullptr;
    QSlider* crossfader_ = nullptr;
    ElidedLabel* outputRes_ = nullptr;
    /// Cached widget state, so the 30 Hz tick only touches widgets that actually changed.
    int lastBeatDot_ = -1;
    int lastMasterPct_ = -1;
    QString lastStatusText_;
    double nextStatusUpdate_ = 0.0;
    bool livePreview_ = true;
    double lastEsc_ = -1.0;
    double nextFps_ = 0.0;
    bool layoutRestored_ = false;
    int mainPanelPosition_ = 0; // 0 = atas, 1 = bawah (footer)
    std::vector<ClipCell*> cells_;
    std::unordered_map<uint64_t, QPixmap> thumbs_;
    /// PNG copy of every clip thumbnail, so the project can store them in its package.
    std::unordered_map<uint64_t, QByteArray> thumbPng_;
    std::vector<ColumnHeader*> headers_;
    std::vector<LayerStrip*> strips_;
    int selectedLayer_ = -1;
    int selectedColumn_ = -1;
    int inspectorLayerPanel_ = -2;
    QPushButton* applyTransformButton_ = nullptr;
    QPushButton* previewFitButton_ = nullptr;
    ElidedLabel* previewInfo_ = nullptr;
    ElidedLabel* monitorFps_ = nullptr;
    std::unordered_map<std::string, bool> inspectorSectionOpen_;
    struct TransportRuntime {
        double manualTime = -1.0;
        double lastSeekAt = -10.0;
        int64_t lastManualMs = -1;
        int dirSign = 1;
        bool ended = false;
        bool awaitingIn = false;
        /// One-shot trigger seek to the clip's play start (cue, or In when unset).
        bool needStartSeek = true;
        /// Timeline `Seeked` position jump: seek existing source without restarting it.
        bool needTimelineSeek = false;
        int64_t timelineSeekSerial = 0;
        uint64_t generation = 0;
        int playMode = -1;
        int direction = -1;
        int transportMode = -1;
        int beatLoop = -1;
        int speedPercent = 100;
        int nativeLoop = -1;
        bool pausedKnown = false;
        bool lastPaused = false;
        bool fastLoopReady = false;
        double mediaDuration = 0.0;
        double nextProbeAt = 0.0; ///< periodic safety probe for the fast native loop
    };
    std::unordered_map<uint64_t, TransportRuntime> transportRuntime_;
    /// UI-side cache of native OBS source audio state, so steady playback does not query or
    /// write every OBS source 30 times a second (each call locks the decoder/source mutex).
    struct NativeAudioCache {
        uint64_t generation = 0;
        bool preview = false;
        bool initialized = false;
        bool audioCapable = false;
        bool nodeGraph = false;
        bool muted = false;
        bool monitoring = false;
        bool manageVolume = false;
        float volume = 0.0f;
        float pan = 0.0f;
        bool manageNode = false;
        float nodeGain = 0.0f;
        float nodePan = 0.0f;
        bool nodeAudible = false;
        bool nodePauseKnown = false;
        bool nodeLastPaused = false;
    };
    std::unordered_map<uint64_t, NativeAudioCache> nativeAudioCache_;
    std::optional<core::Clip> clipboard_;
    double lastTransportTick_ = 0.0;
    double lastUiModulationUpdate_ = -1.0;
    int trimSnapToken_ = 0;
    std::unordered_map<uint64_t, int> speedTokens_;
    /// Pending debounced video-source speed/tempo refresh for clips whose source settings lag
    /// behind a live change of the project BPM (BPM clock) or node-graph BPM sync.
    std::unordered_map<uint64_t, int> bpmRateTokens_;
    std::unordered_map<uint64_t, double> speedBefore_;
    /// When the speed of a clip last changed. OBS restarts its decoder for a new
    /// speed_percent, so the media time dips for a moment; the audio engine keeps playing
    /// from the captured position until this window closes.
    std::unordered_map<uint64_t, double> speedChangedAt_;
    /// Clips whose native OBS source the audio engine has silenced.
    std::unordered_set<uint64_t> nativeMutedIds_;
    std::vector<uint64_t> lastOutputClipIds_;
    /// Last balance written to a native source, so the per-tick pass does not touch OBS
    /// when the pan has not changed.
    std::unordered_map<uint64_t, float> nativePan_;
    /// Hash of the last audio scene handed to the engine, so an unchanged scene does not
    /// allocate a new spec vector and wake the mixer every UI tick.
    uint64_t lastAudioSceneHash_ = 0;
    bool audioSceneHashValid_ = false;
    /// Per-clip compiled ClipGraph audio-lane plan cache keyed by content fingerprint.
    /// Reused across UI ticks until an audio node param/asset/audio-edit or clip fallback
    /// changes, so steady playback does no lane compilation or allocation.
    struct CachedClipAudioPlan {
        bool valid = false;
        uint64_t fingerprint = 0;
        std::vector<core::ClipGraphAudioLane> lanes;
    };
    std::unordered_map<uint64_t, CachedClipAudioPlan> clipAudioPlanCache_;
    /// Per-clip compiled clip-level instrument plan (LayerInstrumentSpec) cached by the
    /// alloc-free graph routing/params fingerprint so steady audio sync ticks do not
    /// re-parse JSON or traverse the graph.
    struct CachedClipInstrumentPlan {
        bool valid = false;
        uint64_t fingerprint = 0;
        bool hasInstrument = false;
        bool midiRoutesToLayer = true;
        uint64_t paramsHash = 0;
        core::LayerInstrumentSpec spec;
    };
    std::unordered_map<uint64_t, CachedClipInstrumentPlan> clipInstrumentPlanCache_;
    const std::vector<core::ClipGraphAudioLane>& cachedClipAudioLanesLocked(
        const core::Clip& clip);
    /// Worst video-vs-engine sync error since the last log line, in milliseconds.
    double videoDriftMs_ = 0.0;
    /// Per-clip baseline of the constant OBS pipeline/audio-output offset.
    struct VideoSync {
        uint64_t generation = 0;
        int64_t timelineSeekSerial = 0;
        double bias = 0.0;
        int samples = 0;
        double lastSeekAt = -10.0;
        bool forceSeek = false;
        bool pausedKnown = false;
        bool lastPaused = false;
        double nextProbeAt = 0.0; ///< throttle OBS state/time reads to ~12 Hz
    };
    std::unordered_map<uint64_t, VideoSync> videoSync_;
    /// Clips whose engine-reported end has already been handled (once/autopilot).
    std::unordered_set<uint64_t> endedHandled_;
    /// Per-clip virtual mouse state (last position, held buttons, scroll accumulator).
    struct VirtualInputState {
        int32_t x = -1;
        int32_t y = -1;
        bool left = false;
        bool right = false;
        bool middle = false;
        double scrollAccum = 0.0;
        double scrollValue = -1.0;
        double replayTime = 0.0;
        size_t nextEvent = 0;
    };
    std::unordered_map<uint64_t, VirtualInputState> virtualInputs_;
    double virtualInputLast_ = 0.0;

    // Transform editing in the preview monitor.
    bool transformDragActive_ = false;
    core::TransformHandle transformDrag_ = core::TransformHandle::None;
    core::TransformRect transformStartRect_;
    uint64_t transformClipId_ = 0;
    double transformStartX_ = 0.0;
    double transformStartY_ = 0.0;
    uint64_t scrubClipId_ = 0;
    bool uiScrubActive_ = false;
    bool scrubWasPlaying_ = false;
    double scrubPending_ = -1.0;
    double scrubLastSeek_ = -1.0;
    uint64_t proxyToken_ = 0;
    void* previewSource_ = nullptr;
    QFrame* previewFrame_ = nullptr;
    QFrame* programFrame_ = nullptr;
    QPushButton* fullscreenHeaderButton_ = nullptr;
    QToolButton* headerUndoButton_ = nullptr;
    QToolButton* headerRedoButton_ = nullptr;
    QPushButton* studioButton_ = nullptr;
    QPushButton* liveButton_ = nullptr;
    bool studioMode_ = false; // edit the selection on the preview
    bool liveMode_ = true;    // program follows the live composition
    /// Fullscreen program outputs, one per screen. Not owned by the dock.
    std::vector<OutputWindow*> outputs_;
    QPointer<QDialog> outputsDialog_;
#if defined(RONA_HAVE_DISPLAY)
    QPointer<QDialog> stageMappingDialog_;
#endif
    QPointer<NodeEditorWindow> nodeEditor_;
    QPointer<QDialog> clipCameraView_;
    QPointer<SplashScreen> aboutSplash_;
    uint64_t nodeEditorClipId_ = 0;
    bool nodeEditorRefreshPending_ = false;
    void* interactionSource_ = nullptr;
    uint64_t interactionClipId_ = 0;

    // Undo history. The baseline is the state after the last committed edit; the timer and
    // mouse release call commitUndo() so one gesture becomes one undo step.
    std::deque<UndoState> undoStack_;
    std::deque<QString> undoLabels_;
    std::deque<UndoState> redoStack_;
    std::deque<QString> redoLabels_;
    UndoState undoBaseline_;
    bool undoBaselineValid_ = false;
    bool applyingUndo_ = false;
    uint64_t uiActivityEpoch_ = 1;
    uint64_t lastUndoPollEpoch_ = 0;
    QAction* undoAction_ = nullptr;
    QAction* redoAction_ = nullptr;

    // Cached DAW Layer Track sync fingerprint so 30 Hz `syncAudioEngine()` performs 0 heap
    // allocations and 0 `MidiClipData` copies when layer instruments / MIDI clips haven't changed.
    struct CachedLayerMidi {
        uint64_t clipId = 0;
        uint64_t contentHash = 0;
        std::shared_ptr<const core::MidiClipData> ptr;
    };
    uint64_t lastLayerTracksSyncHash_ = 0;
    uint64_t lastLivePreviewNodeMidiHash_ = 0;
    std::vector<CachedLayerMidi> cachedLayerMidi_;
};

} // namespace rona::ui
