#pragma once

#include <deque>
#include <functional>

#include <QDialog>
#include <QImage>
#include <QPointF>
#include <QPointer>

#include "nodes/core/node_graph.h"

class QComboBox;
class QCloseEvent;
class QDragEnterEvent;
class QDropEvent;
class QEvent;
class QFormLayout;
class QKeyEvent;
class QLabel;
class QPushButton;
class QSpinBox;
class QWidget;

namespace rona::ui {

class NodeCanvas;
class SearchPalette;

/// Opens the standalone interactive 3D camera / light view for `nodeId` in a graph owned
/// by the caller (e.g. the Clip panel's Open Camera View button). `readGraph` supplies the
/// current root graph for the live preview, `readNodeParams`/`writeNodeParams` read and
/// edit a node's params JSON, and `editGroup` brackets undo steps while dragging.
QDialog* openScene3DEditorDialog(
    QWidget* parent, bool camera, uint32_t nodeId,
    std::function<core::NodeGraph()> readGraph,
    std::function<core::json(uint32_t)> readNodeParams,
    std::function<void(uint32_t, const core::json&)> writeNodeParams,
    std::function<void(bool)> editGroup);

/// Floating node editor for one `rona_nodes` clip. Edits a local graph and reports every
/// change through a callback; the host writes it into the clip and the live source.
class NodeEditorWindow : public QDialog {
public:
    explicit NodeEditorWindow(const core::NodeGraph& graph, QWidget* parent = nullptr);
    ~NodeEditorWindow() override;

    using ChangeCallback = std::function<void(const core::NodeGraph&)>;
    using OutputChangeCallback = std::function<void(int width, int height, const QString& format)>;
    using EditCallback = std::function<void()>;
    using AudioEditCallback = std::function<void(uint32_t nodeId)>;
    void setOnChanged(ChangeCallback callback);
    void setOnOutputChanged(OutputChangeCallback callback);
    /// Quick-edit buttons in the node property panel: open the clip's Warp/Audio editor
    /// (media.audio) or MIDI Clip panel (midi_clip).
    void setOnEditAudio(AudioEditCallback callback);
    void setOnEditMidi(EditCallback callback);
    /// Optional preview provider for media.video/media.audio/media_clip node cards.
    /// Arguments: asset path, audio lane flag. Returns an image scaled by the editor.
    using MediaPreviewProvider = std::function<QImage(const std::string&, bool)>;
    void setMediaPreviewProvider(MediaPreviewProvider provider);
    /// Visual output resolution/format shown in the editor (persisted into the clip's
    /// `rona_nodes` source settings as `width`, `height` and `output_format`).
    void setOutputConfig(int width, int height, const QString& format = QString());
    void setCompositionSize(int width, int height);
    /// ClipGraph mode: the editor is editing a media/MIDI clip's graph, so the palette
    /// hides unrelated sink/legacy source nodes.
    void setClipGraphMode(bool enabled);

    core::NodeGraph graph() const;
    void setGraph(const core::NodeGraph& graph);

protected:
    void closeEvent(QCloseEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void addNode(const QString& type);
    void addNodeAt(const QString& type, const QPointF& graphPos);
    void openPalette(const QPointF& graphPos, const QString& seed = QString());
    void deleteSelected();
    void refreshNodePanel();
    void notifyChanged();
    void importMidi(uint32_t nodeId);
    void chooseImage(uint32_t nodeId);
    void chooseMediaAsset(uint32_t nodeId);
    bool applyMediaAsset(uint32_t nodeId, const QString& path);
    void importSvg(uint32_t nodeId);
    void editSvg(uint32_t nodeId);
    void openNodeAnimation(uint32_t nodeId);
    void openCamera3DEditor(uint32_t nodeId);
    void openLight3DEditor(uint32_t nodeId);
    void ensureSvgOutput(uint32_t nodeId);
    bool applyMidiFile(uint32_t nodeId, const QString& path);
    QString outputFormatFromSize(int width, int height) const;
    void syncOutputControls(int width, int height, const QString& format);
    void applyOutputControls();
    void onOutputFormatChanged(int index);
    void onOutputResolutionChanged(int index);
    void onOutputSizeChanged();

    /// Local history. Every user edit records the state before it; a drag or a slider
    /// gesture opens a group so the whole gesture collapses into one undo step.
    void recordHistory();
    void resetHistory();
    void applyHistory(const core::NodeGraph& state);
    void pushHistoryBaseline(const core::NodeGraph& current);
    void undo();
    void redo();
    void beginHistoryGroup();
    void endHistoryGroup();
    void updateHistoryButtons();
    static bool sameContent(const core::NodeGraph& a, const core::NodeGraph& b);

    NodeCanvas* canvas_ = nullptr;
    SearchPalette* palette_ = nullptr;
    QComboBox* typeCombo_ = nullptr;
    QLabel* nodeTitle_ = nullptr;
    QFormLayout* paramForm_ = nullptr;
    QPushButton* undoButton_ = nullptr;
    QPushButton* redoButton_ = nullptr;
    QComboBox* outputFormatCombo_ = nullptr;
    QComboBox* outputResolutionCombo_ = nullptr;
    QSpinBox* outputWidthSpin_ = nullptr;
    QSpinBox* outputHeightSpin_ = nullptr;
    int compositionWidth_ = 0;
    int compositionHeight_ = 0;
    int compositionPresetIndex_ = -1;
    bool syncingOutput_ = false;
    bool clipGraphMode_ = false;
    QDialog* animationDialog_ = nullptr;
    QPointer<QDialog> camera3dEditor_;
    QPointer<QDialog> light3dEditor_;
    uint64_t scenePreviewVersion_ = 0;
    ChangeCallback onChanged_;
    OutputChangeCallback onOutputChanged_;
    AudioEditCallback onEditAudio_;
    EditCallback onEditMidi_;
    MediaPreviewProvider mediaPreviewProvider_;

    std::deque<core::NodeGraph> undoStack_;
    std::deque<core::NodeGraph> redoStack_;
    core::NodeGraph historyBaseline_;
    bool historyBaselineValid_ = false;
    bool applyingHistory_ = false;
    int historyGroupDepth_ = 0;
};

} // namespace rona::ui
