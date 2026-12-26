#include "rona/ui/dashboard_panel.h"

#include <QComboBox>
#include <QContextMenuEvent>
#include <QFont>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include "rona/ui/theme.h"

namespace rona::ui {
namespace {

QColor controlColor(const core::DashboardControl& control, int alpha = 255) {
    const QString stored = QString::fromStdString(control.color).trimmed();
    QColor color(stored);
    // The default accent is stored in dashboard layouts; keep it on the active theme accent.
    if (!color.isValid() || stored.compare(QStringLiteral("#80FFD2"), Qt::CaseInsensitive) == 0)
        color = token("accent");
    color.setAlpha(std::clamp(alpha, 0, 255));
    return color;
}

void drawCenteredText(QPainter& painter, const QRectF& rect, const QString& text,
                      const QColor& color, int pixelSize, bool bold = false) {
    QFont font = painter.font();
    font.setPixelSize(std::max(7, pixelSize));
    font.setBold(bold);
    painter.setFont(font);
    painter.setPen(color);
    painter.drawText(rect, Qt::AlignCenter, text);
}

QRectF faderTrackRect(const QRectF& cell, bool horizontal) {
    if (horizontal) {
        const double h = std::max(3.0, cell.height() * 0.14);
        return QRectF(cell.left() + cell.width() * 0.10, cell.center().y() - h * 0.5,
                      std::max(1.0, cell.width() * 0.80), h);
    }
    const double w = std::max(3.0, cell.width() * 0.16);
    return QRectF(cell.center().x() - w * 0.5, cell.top() + cell.height() * 0.20, w,
                  std::max(1.0, cell.height() * 0.62));
}

void paintRotaryCell(QPainter& painter, const QRectF& cell, float value, const QColor& accent,
                     const QString& label, bool showLabel) {
    QRectF content = cell;
    if (showLabel) {
        const double labelH = std::clamp(cell.height() * 0.20, 8.0, 16.0);
        drawCenteredText(painter,
                         QRectF(cell.left(), cell.top(), cell.width(), labelH), label,
                         ui::themedColor("#B5C0C9"), std::clamp(static_cast<int>(cell.height() * 0.15), 7, 13),
                         false);
        content.setTop(cell.top() + labelH);
    }
    const double valueH = std::min(std::clamp(content.height() * 0.15, 6.0, 13.0),
                                   content.height() * 0.22);
    const QRectF dialArea(content.left(), content.top(), content.width(),
                          std::max(4.0, content.height() - valueH));
    const double radius =
        std::max(3.0, std::min(dialArea.width(), dialArea.height()) * 0.5 - 1.0);
    const QPointF center = dialArea.center();
    const QRectF knob(center.x() - radius, center.y() - radius, radius * 2.0, radius * 2.0);
    painter.setBrush(ui::themedColor("#0D1012"));
    painter.setPen(QPen(ui::themedColor("#313840"), 1.0));
    painter.drawEllipse(knob);
    const QRectF arcRect =
        knob.adjusted(radius * 0.16, radius * 0.16, -radius * 0.16, -radius * 0.16);
    QPen trackPen(ui::themedColor("#2C343B"), std::max(1.6, radius * 0.15));
    trackPen.setCapStyle(Qt::RoundCap);
    painter.setPen(trackPen);
    painter.setBrush(Qt::NoBrush);
    painter.drawArc(arcRect, 225 * 16, -270 * 16);
    QPen valuePen(accent, std::max(1.6, radius * 0.17));
    valuePen.setCapStyle(Qt::RoundCap);
    painter.setPen(valuePen);
    painter.drawArc(arcRect, 225 * 16, static_cast<int>(-270 * 16 * value));
    const double angle = (225.0 - 270.0 * value) * 3.14159265358979 / 180.0;
    const double inner = radius * 0.18;
    const double outer = radius * 0.62;
    painter.setPen(QPen(accent, std::max(1.2, radius * 0.10)));
    painter.drawLine(QPointF(center.x() + std::cos(angle) * inner,
                             center.y() - std::sin(angle) * inner),
                     QPointF(center.x() + std::cos(angle) * outer,
                             center.y() - std::sin(angle) * outer));
    drawCenteredText(painter,
                     QRectF(content.left(), content.bottom() - valueH, content.width(), valueH),
                     QString::number(std::lround(value * 100.0)) + QStringLiteral("%"), accent,
                     std::clamp(static_cast<int>(content.height() * 0.17), 7, 15), true);
}

void paintFaderCell(QPainter& painter, const QRectF& cell, float value, const QColor& accent,
                    bool horizontal, const QString& label, bool showLabel) {
    if (showLabel) {
        const double labelH = std::clamp(cell.height() * 0.20, 8.0, 16.0);
        drawCenteredText(painter,
                         QRectF(cell.left(), cell.top(), cell.width(), labelH), label,
                         ui::themedColor("#B5C0C9"), std::clamp(static_cast<int>(cell.height() * 0.15), 7, 13),
                         false);
    }
    const QRectF track = faderTrackRect(cell, horizontal);
    painter.setPen(Qt::NoPen);
    painter.setBrush(ui::themedColor("#2C333A"));
    painter.drawRoundedRect(track, 2.0, 2.0);
    QRectF fill = track;
    if (horizontal) fill.setWidth(std::max(0.0, track.width() * value));
    else fill.setTop(track.bottom() - track.height() * value);
    painter.setBrush(accent);
    painter.drawRoundedRect(fill, 2.0, 2.0);
    const double handleLen = std::clamp(std::min(cell.width(), cell.height()) * 0.32, 4.0, 26.0);
    const double handleThick = std::clamp(std::min(cell.width(), cell.height()) * 0.14, 3.0, 14.0);
    QPointF handle = track.center();
    if (horizontal) handle.setX(track.left() + track.width() * value);
    else handle.setY(track.bottom() - track.height() * value);
    painter.setBrush(ui::themedColor("#E6ECEF"));
    painter.setPen(QPen(accent, 1.2));
    if (horizontal)
        painter.drawRoundedRect(QRectF(handle.x() - handleThick * 0.5, handle.y() - handleLen * 0.5,
                                       handleThick, handleLen),
                                2.0, 2.0);
    else
        painter.drawRoundedRect(QRectF(handle.x() - handleLen * 0.5, handle.y() - handleThick * 0.5,
                                       handleLen, handleThick),
                                2.0, 2.0);
    const double valueH = std::clamp(cell.height() * 0.17, 7.0, 14.0);
    drawCenteredText(painter,
                     QRectF(cell.left(), cell.bottom() - valueH, cell.width(), valueH),
                     QString::number(std::lround(value * 100.0)) + QStringLiteral("%"), accent,
                     std::clamp(static_cast<int>(cell.height() * 0.15), 7, 13), true);
}

} // namespace

DashboardCanvasWidget::DashboardCanvasWidget(QWidget* parent) : QWidget(parent) {
    setMinimumSize(120, 68);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setAttribute(Qt::WA_OpaquePaintEvent, false);
}

void DashboardCanvasWidget::setConfig(const core::DashboardConfig& config) {
    config_ = config;
    update();
}

void DashboardCanvasWidget::setValues(const std::unordered_map<uint64_t, float>& values) {
    values_ = values;
    update();
}

void DashboardCanvasWidget::setActiveNotes(const std::unordered_map<int, float>& notes) {
    if (notes == activeNotes_) return;
    activeNotes_ = notes;
    update();
}

void DashboardCanvasWidget::setPerformanceMode(bool on) {
    performanceMode_ = on;
    update();
}

void DashboardCanvasWidget::flashMatrixCell(uint64_t id, int cellIndex) {
    flashMatrixId_ = id;
    flashMatrixCell_ = std::max(0, cellIndex);
    QTimer::singleShot(140, this, [this, id, cellIndex] {
        if (flashMatrixId_ == id && flashMatrixCell_ == cellIndex) {
            flashMatrixId_ = 0;
            flashMatrixCell_ = -1;
            update();
        }
    });
    update();
}

const core::DashboardLayout* DashboardCanvasWidget::activeLayout() const {
    return config_.activeLayout();
}

double DashboardCanvasWidget::canvasScale() const {
    const core::DashboardLayout* layout = activeLayout();
    if (!layout || layout->width <= 0 || layout->height <= 0) return 1.0;
    const double margin = performanceMode_ ? 4.0 : 8.0;
    return std::max(0.01, std::min((width() - margin * 2.0) / layout->width,
                                   (height() - margin * 2.0) / layout->height));
}

QPointF DashboardCanvasWidget::canvasOffset() const {
    const core::DashboardLayout* layout = activeLayout();
    if (!layout) return QPointF(0.0, 0.0);
    const double scale = canvasScale();
    return QPointF((width() - layout->width * scale) * 0.5,
                   (height() - layout->height * scale) * 0.5);
}

QRectF DashboardCanvasWidget::controlRect(const core::DashboardControl& control) const {
    const QPointF offset = canvasOffset();
    const double scale = canvasScale();
    return QRectF(offset.x() + control.x * scale, offset.y() + control.y * scale,
                  control.width * scale, control.height * scale);
}

QRectF DashboardCanvasWidget::controlTitleRect(const core::DashboardControl& control) const {
    const QRectF rect = controlRect(control);
    const double pad = std::max(4.0, std::min(rect.width(), rect.height()) * 0.07);
    if (control.hide_label)
        return QRectF(rect.left() + pad, rect.top() + pad, std::max(1.0, rect.width() - pad * 2.0),
                      0.0);
    const double titleH = std::max(11.0, rect.height() * 0.18);
    return QRectF(rect.left() + pad, rect.top() + 2.0, std::max(1.0, rect.width() - pad * 2.0),
                  titleH);
}

QRectF DashboardCanvasWidget::matrixBodyRect(const core::DashboardControl& control) const {
    const QRectF rect = controlRect(control);
    const double minDim = std::min(rect.width(), rect.height());
    const double pad = control.type == core::DashboardControlType::Rotary
                           ? std::max(1.0, minDim * 0.02)
                           : std::max(4.0, minDim * 0.07);
    return rect.adjusted(pad, pad, -pad, -pad);
}

QRectF DashboardCanvasWidget::controlCellRect(const core::DashboardControl& control,
                                              int cellIndex) const {
    const QRectF body = matrixBodyRect(control);
    const int rows = std::clamp(control.rows, 1, 8);
    const int cols = std::clamp(control.cols, 1, 8);
    if (rows == 1 && cols == 1) return body;
    const double minBody = std::min(body.width(), body.height());
    const double gap = control.type == core::DashboardControlType::Rotary
                           ? std::max(0.75, minBody * 0.006)
                           : std::max(1.5, minBody * 0.025);
    const double cw = (body.width() - (cols - 1) * gap) / cols;
    const double ch = (body.height() - (rows - 1) * gap) / rows;
    const int index = std::clamp(cellIndex, 0, rows * cols - 1);
    const int row = index / cols;
    const int col = index % cols;
    return QRectF(body.left() + col * (cw + gap), body.top() + row * (ch + gap), cw, ch);
}

int DashboardCanvasWidget::controlCellAt(const core::DashboardControl& control,
                                         const QPointF& pos) const {
    const QRectF body = matrixBodyRect(control);
    if (!body.contains(pos) || body.width() <= 0.0 || body.height() <= 0.0) return -1;
    const int cols = std::clamp(control.cols, 1, 8);
    const int rows = std::clamp(control.rows, 1, 8);
    const int col = std::clamp(static_cast<int>((pos.x() - body.left()) / body.width() * cols),
                               0, cols - 1);
    const int row = std::clamp(static_cast<int>((pos.y() - body.top()) / body.height() * rows),
                               0, rows - 1);
    return row * cols + col;
}

int DashboardCanvasWidget::matrixCellAt(const core::DashboardControl& control,
                                        const QPointF& pos) const {
    return controlCellAt(control, pos);
}

const core::DashboardControl* DashboardCanvasWidget::controlAt(const QPointF& pos) const {
    const core::DashboardLayout* layout = activeLayout();
    if (!layout) return nullptr;
    for (auto it = layout->controls.rbegin(); it != layout->controls.rend(); ++it) {
        if (controlRect(*it).contains(pos)) return &*it;
    }
    return nullptr;
}

float DashboardCanvasWidget::valueFor(const core::DashboardControl& control,
                                      int cellIndex) const {
    const auto it = values_.find(core::dashboardCellKey(control.id, cellIndex));
    if (it != values_.end()) return std::clamp(it->second, 0.0f, 1.0f);
    if (cellIndex >= 0 && cellIndex < static_cast<int>(control.cells.size()))
        return std::clamp(control.cells[static_cast<size_t>(cellIndex)].value, 0.0f, 1.0f);
    return std::clamp(control.value, 0.0f, 1.0f);
}

void DashboardCanvasWidget::setLocalValue(uint64_t id, int cellIndex, float value,
                                          bool emitEdit) {
    value = std::clamp(value, 0.0f, 1.0f);
    values_[core::dashboardCellKey(id, cellIndex)] = value;
    update();
    if (emitEdit)
        emit controlValueEdited(static_cast<quint64>(id), cellIndex, value);
}

float DashboardCanvasWidget::faderValueFromMouse(const core::DashboardControl& control,
                                                  int cellIndex, bool horizontal,
                                                  const QPointF& pos) const {
    const QRectF track = faderTrackRect(controlCellRect(control, cellIndex), horizontal);
    if (horizontal)
        return static_cast<float>(
            std::clamp((pos.x() - track.left()) / std::max(1.0, track.width()), 0.0, 1.0));
    return static_cast<float>(
        std::clamp((track.bottom() - pos.y()) / std::max(1.0, track.height()), 0.0, 1.0));
}

void DashboardCanvasWidget::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.fillRect(rect(), ui::themedColor("#0E1012"));
    const core::DashboardLayout* layout = activeLayout();
    if (!layout) {
        drawCenteredText(painter, rect(), QStringLiteral("No dashboard layout"),
                         ui::themedColor("#7D848B"), 13);
        return;
    }
    const QPointF offset = canvasOffset();
    const double scale = canvasScale();
    const QRectF canvasRect(offset.x(), offset.y(), layout->width * scale,
                            layout->height * scale);
    const QString storedBackground = QString::fromStdString(layout->background).trimmed();
    QColor background(storedBackground);
    if (!background.isValid() ||
        storedBackground.compare(QStringLiteral("#101214"), Qt::CaseInsensitive) == 0)
        background = token("bg.window");
    painter.setPen(QPen(ui::themedColor("#2A3036"), 1.36));
    painter.setBrush(background);
    painter.drawRoundedRect(canvasRect, 6.0, 6.0);
    painter.setClipRect(canvasRect.adjusted(1.0, 1.0, -1.0, -1.0));

    for (const core::DashboardControl& control : layout->controls) {
        const QRectF rect = controlRect(control);
        if (rect.width() < 8.0 || rect.height() < 8.0) continue;
        const QColor accent = controlColor(control);

        const int rows = std::clamp(control.rows, 1, 8);
        const int cols = std::clamp(control.cols, 1, 8);
        const bool multiGrid = rows > 1 || cols > 1;
        if (control.type == core::DashboardControlType::Rotary ||
            control.type == core::DashboardControlType::FaderX ||
            control.type == core::DashboardControlType::FaderY) {
            const int cellCount = std::max(1, rows * cols);
            for (int idx = 0; idx < cellCount; ++idx) {
                const QRectF cellRect = controlCellRect(control, idx);
                if (control.type == core::DashboardControlType::Rotary)
                    paintRotaryCell(painter, cellRect, valueFor(control, idx), accent,
                                    QString(), false);
                else
                    paintFaderCell(painter, cellRect, valueFor(control, idx), accent,
                                   control.type == core::DashboardControlType::FaderX, QString(),
                                   false);
            }
        } else if (control.type == core::DashboardControlType::MatrixButton) {
            const int cellCount = rows * cols;
            if (!multiGrid) {
                const bool pressed =
                    (pressedMatrixId_ == control.id && pressedMatrixCell_ == 0) ||
                    (flashMatrixId_ == control.id && flashMatrixCell_ == 0);
                const QRectF body = controlCellRect(control, 0);
                painter.setPen(QPen(pressed ? ui::themedColor("#FFFFFF") : controlColor(control, 190),
                                    pressed ? 2.0 : 1.2));
                painter.setBrush(pressed ? accent : controlColor(control, 42));
                painter.drawRoundedRect(body, 5.0, 5.0);
            } else {
                for (int idx = 0; idx < cellCount; ++idx) {
                    const QRectF cellRect = controlCellRect(control, idx);
                    const core::DashboardMatrixCell* cell =
                        idx < static_cast<int>(control.cells.size())
                            ? &control.cells[static_cast<size_t>(idx)]
                            : nullptr;
                    const bool pressed =
                        (pressedMatrixId_ == control.id && pressedMatrixCell_ == idx) ||
                        (flashMatrixId_ == control.id && flashMatrixCell_ == idx);
                    const bool hasTargets = cell && !cell->actions.empty();
                    painter.setPen(QPen(pressed ? ui::themedColor("#FFFFFF")
                                                : controlColor(control, hasTargets ? 200 : 90),
                                        pressed ? 1.8 : 1.1));
                    painter.setBrush(pressed ? accent : controlColor(control, hasTargets ? 45 : 16));
                    const double radius =
                        std::max(2.0, std::min(cellRect.width(), cellRect.height()) * 0.12);
                    painter.drawRoundedRect(cellRect, radius, radius);
                }
            }
        } else if (control.type == core::DashboardControlType::Text) {
            QFont font = painter.font();
            const double fontPx = std::max(6.0, static_cast<double>(control.font_size) * scale);
            font.setPixelSize(static_cast<int>(std::lround(fontPx)));
            font.setBold(control.bold);
            painter.setFont(font);
            painter.setPen(controlColor(control));
            Qt::Alignment align = Qt::AlignLeft;
            if (control.text_align == "center") align = Qt::AlignHCenter;
            else if (control.text_align == "right") align = Qt::AlignRight;
            painter.drawText(rect, align | Qt::AlignVCenter | Qt::TextWordWrap,
                             QString::fromStdString(control.text));
        } else if (control.type == core::DashboardControlType::Piano) {
            const QRectF body = matrixBodyRect(control);
            const core::DashboardPianoSettings& ps = control.piano;
            const int startNote = std::clamp(ps.start_note, 0, 127);
            const int octaves = std::clamp(ps.octaves, 1, 8);
            const int endNote = std::min(127, startNote + octaves * 12);
            int whiteCount = 0;
            for (int n = startNote; n <= endNote; ++n) {
                const int pc = n % 12;
                if (pc == 0 || pc == 2 || pc == 4 || pc == 5 || pc == 7 || pc == 9 || pc == 11)
                    ++whiteCount;
            }
            if (whiteCount <= 0) continue;
            const double whiteW = body.width() / whiteCount;
            painter.setPen(QPen(ui::themedColor("#2B3035"), 0.8));
            int wi = 0;
            for (int n = startNote; n <= endNote; ++n) {
                const int pc = n % 12;
                if (!(pc == 0 || pc == 2 || pc == 4 || pc == 5 || pc == 7 || pc == 9 || pc == 11))
                    continue;
                const QRectF key(body.left() + wi * whiteW + 0.5, body.top(),
                                 std::max(1.0, whiteW - 1.0), body.height());
                const auto activeIt = activeNotes_.find(n);
                if (activeIt != activeNotes_.end() && activeIt->second > 0.0f)
                    painter.setBrush(accent.lighter(130));
                else
                    painter.setBrush(ui::themedColor("#DDE3E8"));
                painter.drawRect(key);
                ++wi;
            }
            for (int n = startNote; n <= endNote; ++n) {
                const int pc = n % 12;
                if (!(pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10)) continue;
                int whiteIndexInRange = 0;
                for (int m = startNote; m < n; ++m) {
                    const int mpc = m % 12;
                    if (mpc == 0 || mpc == 2 || mpc == 4 || mpc == 5 || mpc == 7 ||
                        mpc == 9 || mpc == 11)
                        ++whiteIndexInRange;
                }
                const double blackW = whiteW * 0.62;
                const double bx = body.left() + whiteIndexInRange * whiteW - blackW * 0.5;
                const QRectF key(bx, body.top(), blackW, body.height() * 0.62);
                const auto activeIt = activeNotes_.find(n);
                if (activeIt != activeNotes_.end() && activeIt->second > 0.0f) {
                    painter.setPen(QPen(accent, 1.2));
                    painter.setBrush(accent.darker(115));
                } else {
                    painter.setPen(QPen(ui::themedColor("#111417"), 0.8));
                    painter.setBrush(ui::themedColor("#111418"));
                }
                painter.drawRoundedRect(key, 1.5, 1.5);
            }
        }
    }
    if (!performanceMode_) {
        painter.setPen(QPen(ui::themedColor("#2D343B"), 1.0));
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(rect().adjusted(0, 0, -1, -1));
    }
}

void DashboardCanvasWidget::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    const QPointF pos = event->position();
    const core::DashboardControl* control = controlAt(pos);
    if (!control) return;
    if (control->type == core::DashboardControlType::Piano ||
        control->type == core::DashboardControlType::Text)
        return;
    const int cellIndex = controlCellAt(*control, pos);
    if (cellIndex < 0) return;
    if (control->type == core::DashboardControlType::MatrixButton) {
        pressedMatrixId_ = control->id;
        pressedMatrixCell_ = cellIndex;
        dragControlId_ = control->id;
        update();
        return;
    }
    dragControlId_ = control->id;
    dragCellIndex_ = cellIndex;
    dragStartY_ = pos.y();
    dragStartValue_ = valueFor(*control, cellIndex);
    if (control->type == core::DashboardControlType::FaderX ||
        control->type == core::DashboardControlType::FaderY) {
        setLocalValue(control->id, cellIndex,
                      faderValueFromMouse(*control, cellIndex,
                                          control->type == core::DashboardControlType::FaderX,
                                          pos),
                      true);
    }
    setFocus();
}

void DashboardCanvasWidget::mouseMoveEvent(QMouseEvent* event) {
    if (dragControlId_ == 0 || !(event->buttons() & Qt::LeftButton)) return;
    const core::DashboardLayout* layout = activeLayout();
    if (!layout) return;
    const core::DashboardControl* control = nullptr;
    for (const core::DashboardControl& item : layout->controls)
        if (item.id == dragControlId_) { control = &item; break; }
    if (!control) return;
    if (control->type == core::DashboardControlType::MatrixButton ||
        control->type == core::DashboardControlType::Piano ||
        control->type == core::DashboardControlType::Text)
        return;
    if (control->type == core::DashboardControlType::Rotary) {
        const double fine = (event->modifiers() & Qt::ShiftModifier) ? 0.25 : 1.0;
        const double delta = (dragStartY_ - event->position().y()) * fine / 140.0;
        setLocalValue(control->id, dragCellIndex_,
                      static_cast<float>(dragStartValue_ + delta), true);
    } else {
        setLocalValue(control->id, dragCellIndex_,
                      faderValueFromMouse(*control, dragCellIndex_,
                                          control->type == core::DashboardControlType::FaderX,
                                          event->position()),
                      true);
    }
}

void DashboardCanvasWidget::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton || dragControlId_ == 0) return;
    const uint64_t id = dragControlId_;
    dragControlId_ = 0;
    const core::DashboardLayout* layout = activeLayout();
    const core::DashboardControl* control = nullptr;
    if (layout) {
        for (const core::DashboardControl& item : layout->controls)
            if (item.id == id) { control = &item; break; }
    }
    if (control && control->type == core::DashboardControlType::MatrixButton) {
        const int cell = controlCellAt(*control, event->position());
        const int pressedCell = pressedMatrixCell_;
        pressedMatrixId_ = 0;
        pressedMatrixCell_ = -1;
        update();
        if (cell >= 0 && cell == pressedCell) {
            flashMatrixCell(id, cell);
            emit matrixPressed(static_cast<quint64>(id), cell);
        }
    }
}

void DashboardCanvasWidget::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    const core::DashboardControl* control = controlAt(event->position());
    if (!control) return;
    if (control->type == core::DashboardControlType::Rotary ||
        control->type == core::DashboardControlType::FaderX ||
        control->type == core::DashboardControlType::FaderY) {
        const int cellIndex = controlCellAt(*control, event->position());
        if (cellIndex < 0) return;
        const float fallback =
            cellIndex < static_cast<int>(control->cells.size())
                ? control->cells[static_cast<size_t>(cellIndex)].value
                : control->value;
        setLocalValue(control->id, cellIndex, fallback, true);
    }
}

void DashboardCanvasWidget::contextMenuEvent(QContextMenuEvent* event) {
    const core::DashboardControl* control = controlAt(event->pos());
    if (!control) {
        event->ignore();
        return;
    }
    int cellIndex = 0;
    if (control->type == core::DashboardControlType::MatrixButton ||
        control->type == core::DashboardControlType::Rotary ||
        control->type == core::DashboardControlType::FaderX ||
        control->type == core::DashboardControlType::FaderY) {
        cellIndex = std::max(0, controlCellAt(*control, event->pos()));
    }
    emit controlContextMenuRequested(static_cast<quint64>(control->id), cellIndex,
                                     event->globalPos());
    event->accept();
}

// --- DashboardPanel --------------------------------------------------------

DashboardPanel::DashboardPanel(QWidget* parent) : QWidget(parent) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    auto* bar = new QWidget(this);
    bar->setObjectName(QStringLiteral("dashboardBar"));
    ui::applyStoredStyle(bar, QStringLiteral(
        "QWidget#dashboardBar{background:#15181B;border-bottom:1px solid #2A3036;}"
        "QLabel{color:#9AA3AC;font-size:10px;}"
        "QComboBox{background:#1B1F23;color:#D8E0E6;border:1px solid #343B42;"
        "border-radius:3px;padding:2px 6px;font-size:10px;}"
        "QPushButton{background:#1D2227;color:#C9D2DA;border:1px solid #343C44;"
        "border-radius:3px;padding:3px 9px;font-size:10px;}"
        "QPushButton:hover{border-color:#80FFD2;color:#FFFFFF;}"
        "QPushButton:checked{background:#17302B;border-color:#80FFD2;color:#80FFD2;}"));
    auto* barLayout = new QHBoxLayout(bar);
    barLayout->setContentsMargins(6, 4, 6, 4);
    barLayout->setSpacing(6);
    barLayout->addWidget(new QLabel(QStringLiteral("Layout"), bar));
    layoutCombo_ = new QComboBox(bar);
    layoutCombo_->setMinimumWidth(150);
    layoutCombo_->setObjectName(QStringLiteral("dashboardLayoutCombo"));
    barLayout->addWidget(layoutCombo_);
    statusLabel_ = new QLabel(QStringLiteral("MIDI: idle"), bar);
    statusLabel_->setObjectName(QStringLiteral("dashboardMidiStatus"));
    statusLabel_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    barLayout->addWidget(statusLabel_, 1);
    editButton_ = new QPushButton(QStringLiteral("Edit in Browser"), bar);
    editButton_->setObjectName(QStringLiteral("dashboardEditButton"));
    barLayout->addWidget(editButton_);
    performanceButton_ = new QPushButton(QStringLiteral("Performance Mode"), bar);
    performanceButton_->setObjectName(QStringLiteral("dashboardPerformanceButton"));
    performanceButton_->setCheckable(true);
    barLayout->addWidget(performanceButton_);
    // The dashboard toolbar scrolls horizontally when the dock is narrowed instead of
    // forcing a ~475 px minimum width onto the panel.
    auto* barScroll = new QScrollArea(this);
    barScroll->setFrameShape(QFrame::NoFrame);
    barScroll->setWidgetResizable(true);
    barScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    barScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    barScroll->setWidget(bar);
    barScroll->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    barScroll->setFixedHeight(bar->sizeHint().height() +
                             barScroll->horizontalScrollBar()->sizeHint().height() + 2);
    root->addWidget(barScroll);

    canvas_ = new DashboardCanvasWidget(this);
    canvas_->setObjectName(QStringLiteral("dashboardCanvas"));
    root->addWidget(canvas_, 1);

    connect(layoutCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int index) {
                if (index < 0) return;
                emit layoutSelected(layoutCombo_->itemData(index).toULongLong());
            });
    connect(editButton_, &QPushButton::clicked, this, &DashboardPanel::editInBrowserRequested);
    connect(performanceButton_, &QPushButton::toggled, this,
            &DashboardPanel::performanceModeToggled);
    connect(canvas_, &DashboardCanvasWidget::controlValueEdited, this,
            &DashboardPanel::controlValueEdited);
    connect(canvas_, &DashboardCanvasWidget::matrixPressed, this,
            &DashboardPanel::matrixPressed);
    connect(canvas_, &DashboardCanvasWidget::controlContextMenuRequested, this,
            &DashboardPanel::controlContextMenuRequested);
}

void DashboardPanel::setDashboardConfig(const core::DashboardConfig& config) {
    {
        const QSignalBlocker block(layoutCombo_);
        layoutCombo_->clear();
        for (const core::DashboardLayout& layout : config.layouts) {
            layoutCombo_->addItem(QString::fromStdString(layout.name),
                                  static_cast<qulonglong>(layout.id));
        }
        const uint64_t active = config.active_layout;
        const int index = layoutCombo_->findData(static_cast<qulonglong>(active));
        if (index >= 0) layoutCombo_->setCurrentIndex(index);
    }
    canvas_->setConfig(config);
}

void DashboardPanel::setValues(const std::unordered_map<uint64_t, float>& values) {
    canvas_->setValues(values);
}

void DashboardPanel::setActiveNotes(const std::unordered_map<int, float>& notes) {
    canvas_->setActiveNotes(notes);
}

void DashboardPanel::setPerformanceMode(bool on) {
    canvas_->setPerformanceMode(on);
    const QSignalBlocker block(performanceButton_);
    performanceButton_->setChecked(on);
    performanceButton_->setText(on ? QStringLiteral("Exit Performance")
                                   : QStringLiteral("Performance Mode"));
}

void DashboardPanel::setMidiStatus(const QString& status) {
    if (statusLabel_) statusLabel_->setText(status);
}

void DashboardPanel::setEditorAvailable(bool available) {
    if (editButton_) editButton_->setEnabled(available);
}

void DashboardPanel::flashMatrixCell(uint64_t id, int cellIndex) {
    if (canvas_) canvas_->flashMatrixCell(id, cellIndex);
}

uint64_t DashboardPanel::activeLayoutId() const {
    const core::DashboardLayout* layout = canvas_->config().activeLayout();
    return layout ? layout->id : 0;
}

} // namespace rona::ui
