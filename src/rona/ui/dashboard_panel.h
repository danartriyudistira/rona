#pragma once

#include <QPoint>
#include <QWidget>

#include <cstdint>
#include <unordered_map>

#include "rona/domain/dashboard.h"

class QComboBox;
class QLabel;
class QPushButton;

namespace rona::ui {

/// Interactive renderer for one DashboardLayout. Controls are painted and hit-tested in
/// layout coordinates scaled to fit the widget, so the editor canvas and the in-app
/// panel share the same geometry.
class DashboardCanvasWidget : public QWidget {
    Q_OBJECT

public:
    explicit DashboardCanvasWidget(QWidget* parent = nullptr);

    void setConfig(const core::DashboardConfig& config);
    const core::DashboardConfig& config() const { return config_; }
    void setValues(const std::unordered_map<uint64_t, float>& values);
    void setActiveNotes(const std::unordered_map<int, float>& notes);
    void setPerformanceMode(bool on);
    void flashMatrixCell(uint64_t id, int cellIndex);

signals:
    void controlValueEdited(quint64 id, int cellIndex, float normalizedValue);
    void matrixPressed(quint64 id, int cellIndex);
    void controlContextMenuRequested(quint64 id, int cellIndex, QPoint globalPos);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    const core::DashboardLayout* activeLayout() const;
    double canvasScale() const;
    QPointF canvasOffset() const;
    QRectF controlRect(const core::DashboardControl& control) const;
    QRectF controlTitleRect(const core::DashboardControl& control) const;
    QRectF controlCellRect(const core::DashboardControl& control, int cellIndex) const;
    int controlCellAt(const core::DashboardControl& control, const QPointF& pos) const;
    QRectF matrixBodyRect(const core::DashboardControl& control) const;
    int matrixCellAt(const core::DashboardControl& control, const QPointF& pos) const;
    const core::DashboardControl* controlAt(const QPointF& pos) const;
    float valueFor(const core::DashboardControl& control, int cellIndex) const;
    void setLocalValue(uint64_t id, int cellIndex, float value, bool emitEdit);
    float faderValueFromMouse(const core::DashboardControl& control, int cellIndex,
                              bool horizontal, const QPointF& pos) const;

    core::DashboardConfig config_;
    std::unordered_map<uint64_t, float> values_;
    std::unordered_map<int, float> activeNotes_;
    bool performanceMode_ = false;

    uint64_t dragControlId_ = 0;
    int dragCellIndex_ = 0;
    double dragStartY_ = 0.0;
    double dragStartValue_ = 0.0;
    uint64_t pressedMatrixId_ = 0;
    uint64_t flashMatrixId_ = 0;
    int pressedMatrixCell_ = -1;
    int flashMatrixCell_ = -1;
};

/// Dashboard panel widget: compact toolbar (layout selector, status, editor/performance
/// buttons) above the interactive canvas.
class DashboardPanel : public QWidget {
    Q_OBJECT

public:
    explicit DashboardPanel(QWidget* parent = nullptr);

    void setDashboardConfig(const core::DashboardConfig& config);
    void setValues(const std::unordered_map<uint64_t, float>& values);
    void setActiveNotes(const std::unordered_map<int, float>& notes);
    void setPerformanceMode(bool on);
    void setMidiStatus(const QString& status);
    void setEditorAvailable(bool available);
    void flashMatrixCell(uint64_t id, int cellIndex);
    uint64_t activeLayoutId() const;

signals:
    void layoutSelected(quint64 layoutId);
    void controlValueEdited(quint64 id, int cellIndex, float normalizedValue);
    void matrixPressed(quint64 id, int cellIndex);
    void controlContextMenuRequested(quint64 id, int cellIndex, QPoint globalPos);
    void editInBrowserRequested();
    void performanceModeToggled(bool on);

private:
    QComboBox* layoutCombo_ = nullptr;
    QLabel* statusLabel_ = nullptr;
    QPushButton* editButton_ = nullptr;
    QPushButton* performanceButton_ = nullptr;
    DashboardCanvasWidget* canvas_ = nullptr;
};

} // namespace rona::ui
