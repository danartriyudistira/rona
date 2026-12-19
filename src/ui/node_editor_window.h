#pragma once

#include <deque>
#include <functional>

#include <QDialog>
#include <QPointF>

#include "core/node_graph.h"

class QComboBox;
class QCloseEvent;
class QEvent;
class QFormLayout;
class QKeyEvent;
class QLabel;
class QPushButton;
class QWidget;

namespace rona::ui {

class NodeCanvas;
class SearchPalette;

/// Floating node editor for one `rona_nodes` clip. Edits a local graph and reports every
/// change through a callback; the host writes it into the clip and the live source.
class NodeEditorWindow : public QDialog {
public:
    explicit NodeEditorWindow(const core::NodeGraph& graph, QWidget* parent = nullptr);
    ~NodeEditorWindow() override;

    using ChangeCallback = std::function<void(const core::NodeGraph&)>;
    void setOnChanged(ChangeCallback callback);

    core::NodeGraph graph() const;
    void setGraph(const core::NodeGraph& graph);

protected:
    void closeEvent(QCloseEvent* event) override;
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
    void importSvg(uint32_t nodeId);
    void editSvg(uint32_t nodeId);
    void openNodeAnimation(uint32_t nodeId);
    void ensureSvgOutput(uint32_t nodeId);
    bool applyMidiFile(uint32_t nodeId, const QString& path);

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
    QDialog* animationDialog_ = nullptr;
    ChangeCallback onChanged_;

    std::deque<core::NodeGraph> undoStack_;
    std::deque<core::NodeGraph> redoStack_;
    core::NodeGraph historyBaseline_;
    bool historyBaselineValid_ = false;
    bool applyingHistory_ = false;
    int historyGroupDepth_ = 0;
};

} // namespace rona::ui
