#pragma once

#include <functional>

#include <QDialog>
#include <QPointF>

#include "core/node_graph.h"

class QComboBox;
class QCloseEvent;
class QFormLayout;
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

    using ChangeCallback = std::function<void(const core::NodeGraph&)>;
    void setOnChanged(ChangeCallback callback);

    core::NodeGraph graph() const;
    void setGraph(const core::NodeGraph& graph);

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    void addNode(const QString& type);
    void addNodeAt(const QString& type, const QPointF& graphPos);
    void openPalette(const QPointF& graphPos, const QString& seed = QString());
    void deleteSelected();
    void refreshNodePanel();
    void notifyChanged();
    void importMidi(uint32_t nodeId);
    void chooseImage(uint32_t nodeId);
    bool applyMidiFile(uint32_t nodeId, const QString& path);

    NodeCanvas* canvas_ = nullptr;
    SearchPalette* palette_ = nullptr;
    QComboBox* typeCombo_ = nullptr;
    QLabel* nodeTitle_ = nullptr;
    QFormLayout* paramForm_ = nullptr;
    ChangeCallback onChanged_;
};

} // namespace rona::ui
