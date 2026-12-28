#include "rona/ui/timeline_panel.h"

#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

#include "rona/domain/clip_index.h"
#include "rona/domain/model.h"
#include "rona/ui/clip_cell.h"
#include "rona/ui/theme.h"

namespace rona::ui {

namespace {
constexpr int kRulerHeight = 30;
constexpr int kGutterWidth = 150;
constexpr int kRowHeight = 46;
constexpr int64_t kBeatTicks = 1920;
constexpr int64_t kBarTicks = kBeatTicks * 4;
constexpr double kEdgeGrabPx = 7.0;

QColor rowColor(int color, int index) {
    static const QColor palette[] = {
        QColor("#4FB79E"), QColor("#5B8DEF"), QColor("#C084FC"), QColor("#F59E0B"),
        QColor("#F472B6"), QColor("#34D399"), QColor("#FB7185"), QColor("#60A5FA"),
    };
    const int slot = (color > 0 ? color - 1 + index : index) & 7;
    return palette[slot];
}

QString secondsLabel(double seconds) {
    const int total = std::max(0, static_cast<int>(std::floor(seconds + 0.001)));
    return QStringLiteral("%1:%2")
        .arg(total / 60)
        .arg(total % 60, 2, 10, QLatin1Char('0'));
}
} // namespace

class TimelineCanvas : public QWidget {
public:
    explicit TimelineCanvas(TimelinePanel* owner) : QWidget(owner), owner_(owner) {
        setAcceptDrops(true);
        setMouseTracking(true);
        setFocusPolicy(Qt::StrongFocus);
        setMinimumHeight(170);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        setCursor(Qt::PointingHandCursor);
        setToolTip(QStringLiteral(
            "Timeline: drag ruler untuk scrub, drag blok untuk move, tarik tepi untuk trim/loop, "
            "C razor, Del hapus, Ctrl+K split, Ctrl+D duplicate, panah nudge, S snap, M marker, "
            "L loop, Space play/stop, wheel zoom."));
    }

protected:
    enum class DragKind { None, Move, TrimStart, TrimEnd };

    int rowCount() const { return std::max(1, static_cast<int>(owner_->rows_.size())); }
    int contentHeight() const { return kRulerHeight + rowCount() * kRowHeight; }
    int64_t xToTick(double x) const {
        return std::max<int64_t>(0, static_cast<int64_t>(
                                       std::llround((x - kGutterWidth) / owner_->pxPerTick_)));
    }
    double tickToX(int64_t tick) const {
        return kGutterWidth + static_cast<double>(tick) * owner_->pxPerTick_;
    }
    int yToRow(double y) const {
        if (y < kRulerHeight || owner_->rows_.empty()) return -1;
        const int row = static_cast<int>((y - kRulerHeight) / kRowHeight);
        return row >= 0 && row < static_cast<int>(owner_->rows_.size()) ? row : -1;
    }
    int64_t snapTick(int64_t tick) const { return owner_->snapValue(tick); }

    QRectF blockRect(int row, int64_t startTick, int64_t lengthTicks) const {
        const double x = tickToX(startTick);
        const double w = std::max(4.0, static_cast<double>(lengthTicks) * owner_->pxPerTick_);
        return QRectF(x, kRulerHeight + row * kRowHeight + 4, w, kRowHeight - 8);
    }

    const TimelinePanel::PreviewBlock* previewFor(uint64_t placementId) const {
        for (const auto& block : owner_->previewBlocks_)
            if (block.id == placementId) return &block;
        return nullptr;
    }

    /// Hit-tests a placement under `pos`. `edge`: -1 = left trim, +1 = right trim, 0 = body.
    uint64_t placementAt(const QPointF& pos, int* edge) const {
        if (edge) *edge = 0;
        const int row = yToRow(pos.y());
        if (row < 0) return 0;
        const uint64_t layerId = owner_->rows_[static_cast<size_t>(row)].id;
        for (auto it = owner_->placements_.rbegin(); it != owner_->placements_.rend(); ++it) {
            const core::Placement& p = *it;
            if (p.layerId != layerId) continue;
            const QRectF rect = blockRect(row, p.startTick, p.lengthTicks);
            if (!rect.contains(pos)) continue;
            if (edge) {
                if (pos.x() - rect.left() <= kEdgeGrabPx) *edge = -1;
                else if (rect.right() - pos.x() <= kEdgeGrabPx) *edge = 1;
            }
            return p.id;
        }
        return 0;
    }

    void paintBlock(QPainter& p, const QFontMetrics& metrics, const QRectF& rawRect, int row,
                    bool selected, bool loopBadge, const QString& label, bool ghost) {
        const int w = width();
        if (rawRect.right() < kGutterWidth || rawRect.left() > w) return;
        QRectF rect = rawRect;
        rect.setLeft(std::max(rect.left(), static_cast<double>(kGutterWidth)));
        QColor fill = rowColor(owner_->rows_[static_cast<size_t>(row)].color, row);
        QColor body = fill;
        body.setAlpha(ghost ? 110 : selected ? 230 : 175);
        p.setBrush(body);
        QPen pen(selected ? QColor("#F5F5F5") : fill.darker(150), selected ? 2.0 : 1.0);
        if (ghost) pen = QPen(ui::token("accent"), 1.8, Qt::DashLine);
        p.setPen(pen);
        p.drawRoundedRect(rect, 4.0, 4.0);
        if (label.isEmpty() || rect.width() < 22.0) return;
        double textRight = rect.width() - 8.0;
        if (loopBadge && rect.width() > 78.0) {
            const QRectF badge(rect.right() - 38.0, rect.center().y() - 8.0, 32.0, 16.0);
            QColor badgeFill = QColor("#0B0F0E");
            badgeFill.setAlpha(70);
            p.setPen(Qt::NoPen);
            p.setBrush(badgeFill);
            p.drawRoundedRect(badge, 3.0, 3.0);
            p.setPen(QColor("#DDF7EE"));
            p.setFont(QFont(font().family(), 7, QFont::DemiBold));
            p.drawText(badge, Qt::AlignCenter, QStringLiteral("LOOP"));
            p.setFont(font());
            textRight = badge.left() - rect.left() - 4.0;
        }
        p.setPen(QColor("#0B0F0E"));
        const QString elided =
            metrics.elidedText(label, Qt::ElideRight, std::max(8, static_cast<int>(textRight - 4.0)));
        p.drawText(rect.adjusted(6, 0, -4, 0), Qt::AlignVCenter | Qt::AlignLeft, elided);
    }

    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const int w = width();
        const int h = height();
        p.fillRect(rect(), ui::themedColor("#0F1012"));
        p.fillRect(QRect(0, 0, kGutterWidth, h), ui::themedColor("#16181A"));
        p.fillRect(QRect(0, 0, w, kRulerHeight), ui::themedColor("#1B1D20"));

        // Loop region tint and ruler brace.
        if (owner_->loop_.enabled && owner_->loop_.endTick > owner_->loop_.startTick) {
            const double x0 = std::max<double>(kGutterWidth, tickToX(owner_->loop_.startTick));
            const double x1 = tickToX(owner_->loop_.endTick);
            if (x1 > x0) {
                QColor tint = ui::token("accent");
                tint.setAlpha(26);
                p.fillRect(QRectF(x0, kRulerHeight, x1 - x0, h - kRulerHeight), tint);
                p.setPen(QPen(ui::token("accent"), 1.0, Qt::DashLine));
                p.drawLine(QPointF(x0, kRulerHeight), QPointF(x0, h));
                p.drawLine(QPointF(x1, kRulerHeight), QPointF(x1, h));
                p.setPen(QPen(ui::token("accent"), 3.0));
                p.drawLine(QPointF(x0, 3.0), QPointF(x1, 3.0));
                p.setBrush(ui::token("accent"));
                p.setPen(Qt::NoPen);
                p.drawRoundedRect(QRectF(x0 - 3.0, 0.0, 6.0, 7.0), 1.5, 1.5);
                p.drawRoundedRect(QRectF(x1 - 3.0, 0.0, 6.0, 7.0), 1.5, 1.5);
            }
        }

        // Ruler: bar/beat lines + labels, and a secondary seconds row.
        int64_t step = kBarTicks;
        while (static_cast<double>(step) * owner_->pxPerTick_ < 64.0 && step < kBarTicks * 64)
            step *= 2;
        p.setFont(QFont(font().family(), 8));
        const int64_t maxTick = std::max<int64_t>(
            xToTick(w) + step, owner_->durationTicks() + kBarTicks);
        for (int64_t t = 0; t <= maxTick; t += step) {
            const double x = tickToX(t);
            if (x < kGutterWidth - 1.0) continue;
            if (x > w + 1.0) break;
            p.setPen(QPen(ui::themedColor("#3A3E44"), 1.0));
            p.drawLine(QPointF(x, kRulerHeight - 7), QPointF(x, kRulerHeight));
            p.drawLine(QPointF(x, kRulerHeight), QPointF(x, h));
            p.setPen(ui::themedColor("#8A9097"));
            const int bars = static_cast<int>(t / kBarTicks);
            p.drawText(QPointF(x + 4.0, 13.0), QString::number(bars + 1));
        }
        const double bpm = owner_->bpm_ > 1.0f ? static_cast<double>(owner_->bpm_) : 120.0;
        const double ticksPerSecond = bpm / 60.0 * static_cast<double>(core::kTimelinePpq);
        double secStep = 1.0;
        while (secStep * ticksPerSecond * owner_->pxPerTick_ < 52.0 && secStep < 3600.0)
            secStep *= 2.0;
        const int64_t secTick = std::max<int64_t>(1, static_cast<int64_t>(std::llround(secStep * ticksPerSecond)));
        p.setFont(QFont(font().family(), 7));
        for (int64_t t = 0; t <= maxTick; t += secTick) {
            const double x = tickToX(t);
            if (x < kGutterWidth - 1.0) continue;
            if (x > w + 1.0) break;
            if (t % kBarTicks != 0) {
                p.setPen(QPen(ui::themedColor("#2C3035"), 1.0));
                p.drawLine(QPointF(x, kRulerHeight - 4), QPointF(x, kRulerHeight));
            }
            p.setPen(ui::themedColor("#6E7378"));
            p.drawText(QPointF(x + 4.0, 25.0),
                       secondsLabel(core::timelineTicksToSeconds(t, bpm)));
        }
        // Beat ticks when zoomed in enough.
        if (owner_->pxPerTick_ * kBeatTicks >= 10.0) {
            p.setPen(QPen(ui::themedColor("#2C3035"), 1.0));
            for (int64_t t = 0; t <= maxTick; t += kBeatTicks) {
                if (t % kBarTicks == 0) continue;
                const double x = tickToX(t);
                if (x < kGutterWidth || x > w) continue;
                p.drawLine(QPointF(x, kRulerHeight - 4), QPointF(x, kRulerHeight));
            }
        }

        // Markers (line + flag + name).
        for (const core::TimelineMarker& marker : owner_->markers_) {
            const double x = tickToX(marker.tick);
            if (x < kGutterWidth || x > w) continue;
            const QColor color = rowColor(marker.color, static_cast<int>(marker.id & 7));
            p.setPen(QPen(color, 1.2));
            p.drawLine(QPointF(x, 0), QPointF(x, h));
            p.setBrush(color);
            p.setPen(Qt::NoPen);
            const QString name = marker.name.empty()
                                     ? QStringLiteral("M")
                                     : QString::fromStdString(marker.name);
            const QFontMetrics m(font());
            const double labelW = std::min(110.0, static_cast<double>(m.horizontalAdvance(name)) + 12.0);
            const QRectF flag(x, 13.0, labelW, 14.0);
            p.drawRoundedRect(flag, 2.0, 2.0);
            p.setPen(QColor("#0B0F0E"));
            p.drawText(flag.adjusted(4, 0, -2, 0), Qt::AlignVCenter | Qt::AlignLeft,
                       m.elidedText(name, Qt::ElideRight, static_cast<int>(labelW - 6.0)));
        }

        // Layer rows and names.
        const QFontMetrics metrics(font());
        for (int r = 0; r < rowCount(); ++r) {
            const int y = kRulerHeight + r * kRowHeight;
            if (r >= static_cast<int>(owner_->rows_.size())) break;
            const TimelinePanel::LayerRow& row = owner_->rows_[static_cast<size_t>(r)];
            if (r == owner_->selectedRow_) {
                QColor sel = ui::token("accent");
                sel.setAlpha(18);
                p.fillRect(QRect(kGutterWidth, y, w - kGutterWidth, kRowHeight), sel);
            }
            p.setPen(QPen(ui::themedColor("#232629"), 1.0));
            p.drawLine(QPointF(0, y + kRowHeight), QPointF(w, y + kRowHeight));
            p.setPen(Qt::NoPen);
            p.setBrush(rowColor(row.color, r));
            p.drawEllipse(QPointF(12.0, y + kRowHeight / 2.0), 3.5, 3.5);
            p.setPen(ui::themedColor("#D8DCE0"));
            const QString name = metrics.elidedText(QString::fromStdString(row.name),
                                                    Qt::ElideRight, kGutterWidth - 28);
            p.drawText(QRect(22, y, kGutterWidth - 26, kRowHeight),
                       Qt::AlignVCenter | Qt::AlignLeft, name);
        }

        // Placements (while dragging, previews replace the dragged blocks).
        for (const core::Placement& placement : owner_->placements_) {
            if (owner_->dragActive_ && previewFor(placement.id)) continue;
            const int row = owner_->rowForLayer(placement.layerId);
            if (row < 0) continue;
            QString label = QString::fromStdString(placement.label);
            if (label.isEmpty()) {
                const auto it = owner_->clipNames_.find(placement.clipId);
                label = it != owner_->clipNames_.end() ? QString::fromStdString(it->second)
                                                       : QStringLiteral("Clip %1").arg(placement.clipId);
            }
            const QRectF rect = blockRect(row, placement.startTick, placement.lengthTicks);
            paintBlock(p, metrics, rect, row, owner_->isSelected(placement.id), placement.loop,
                       label, false);
        }
        for (const auto& preview : owner_->previewBlocks_) {
            const int row = owner_->rowForLayer(preview.layerId);
            if (row < 0) continue;
            const core::Placement* p0 = owner_->findPlacement(preview.id);
            QString label = p0 ? QString::fromStdString(p0->label) : QString();
            if (label.isEmpty() && p0) {
                const auto it = owner_->clipNames_.find(p0->clipId);
                label = it != owner_->clipNames_.end() ? QString::fromStdString(it->second) : QString();
            }
            const QRectF rect = blockRect(row, preview.startTick, preview.lengthTicks);
            paintBlock(p, metrics, rect, row, true, p0 && p0->loop, label, true);
        }

        if (owner_->placements_.empty() && !owner_->dragActive_) {
            p.setPen(ui::themedColor("#6E7378"));
            p.drawText(QRect(kGutterWidth + 16, kRulerHeight, w - kGutterWidth - 32,
                             std::max(kRowHeight, h - kRulerHeight)),
                       Qt::AlignCenter | Qt::TextWordWrap,
                       QStringLiteral("Timeline kosong — drag clip dari Session ke baris layer "
                                      "atau klik Add at Playhead"));
        }

        // External Session drop preview.
        if (dragRow_ >= 0) {
            QColor accent = ui::token("accent");
            accent.setAlpha(60);
            p.fillRect(QRectF(kGutterWidth, kRulerHeight + dragRow_ * kRowHeight,
                              w - kGutterWidth, kRowHeight),
                       accent);
            const double x = tickToX(dragTick_);
            p.setPen(QPen(ui::token("accent"), 2.0));
            p.drawLine(QPointF(x, kRulerHeight), QPointF(x, h));
        }

        // Playhead.
        const double px = tickToX(owner_->playheadTick_);
        if (px >= kGutterWidth - 0.5 && px <= w + 0.5) {
            p.setPen(QPen(QColor("#FFD23D"), 1.6));
            p.drawLine(QPointF(px, 0), QPointF(px, h));
            p.setBrush(QColor("#FFD23D"));
            p.setPen(Qt::NoPen);
            QPolygonF head;
            head << QPointF(px - 5.0, 0.0) << QPointF(px + 5.0, 0.0) << QPointF(px, 8.0);
            p.drawPolygon(head);
        }
        p.setPen(QPen(ui::themedColor("#2A2C2E"), 1.0));
        p.drawLine(QPointF(kGutterWidth, 0), QPointF(kGutterWidth, h));
        p.drawRect(rect().adjusted(0, 0, -1, -1));
    }

    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() != Qt::LeftButton) return;
        setFocus(Qt::MouseFocusReason);
        const QPointF pos = event->position();
        if (pos.y() < kRulerHeight) {
            if (pos.x() < kGutterWidth) return;
            if (owner_->loop_.enabled && owner_->loop_.endTick > owner_->loop_.startTick) {
                const double x0 = tickToX(owner_->loop_.startTick);
                const double x1 = tickToX(owner_->loop_.endTick);
                if (std::fabs(pos.x() - x0) <= kEdgeGrabPx) {
                    loopDragEdge_ = 1;
                    return;
                }
                if (std::fabs(pos.x() - x1) <= kEdgeGrabPx) {
                    loopDragEdge_ = 2;
                    return;
                }
            }
            owner_->beginScrubFromCanvas(snapTick(xToTick(pos.x())));
            return;
        }
        const int row = yToRow(pos.y());
        if (row < 0) return;
        int edge = 0;
        const uint64_t hit = placementAt(pos, &edge);
        if (owner_->razorMode_) {
            if (hit != 0) {
                owner_->selectOnlyPlacement(hit, row);
                TimelineEditRequest request;
                request.action = TimelineEditAction::Split;
                request.placementId = hit;
                request.tick = snapTick(xToTick(pos.x()));
                request.snapTicks = owner_->snapStep();
                owner_->emitEdit(request);
            }
            return;
        }
        if (hit != 0) {
            const bool ctrl =
                event->modifiers() & (Qt::ControlModifier | Qt::MetaModifier);
            if (ctrl) {
                owner_->togglePlacementSelection(hit, row);
                if (!owner_->isSelected(hit)) return;
            } else if (!owner_->isSelected(hit)) {
                owner_->selectOnlyPlacement(hit, row);
            } else {
                owner_->selectedRow_ = row;
                owner_->primarySelection_ = hit;
                update();
            }
            const core::Placement* placement = owner_->findPlacement(hit);
            if (!placement) return;
            dragKind_ = edge < 0 ? DragKind::TrimStart
                                 : edge > 0 ? DragKind::TrimEnd : DragKind::Move;
            dragPrimary_ = hit;
            pressX_ = pos.x();
            pressY_ = pos.y();
            pressTickRaw_ = xToTick(pos.x());
            pressRow_ = row;
            dragDelta_ = 0;
            dragRowDelta_ = 0;
            dragTargetTick_ = dragKind_ == DragKind::TrimStart ? placement->startTick
                                                               : placement->endTick();
            dragOriginals_.clear();
            if (dragKind_ == DragKind::Move) {
                for (uint64_t id : owner_->selectedIds_)
                    if (const core::Placement* p = owner_->findPlacement(id))
                        dragOriginals_.push_back(*p);
            } else {
                owner_->selectOnlyPlacement(hit, row);
                dragOriginals_.push_back(*placement);
            }
            owner_->dragActive_ = true;
            owner_->previewBlocks_.clear();
            for (const core::Placement& p : dragOriginals_)
                owner_->previewBlocks_.push_back({p.id, p.layerId, p.startTick, p.lengthTicks});
            update();
            return;
        }
        if (!(event->modifiers() & (Qt::ControlModifier | Qt::MetaModifier)))
            owner_->clearSelection();
        owner_->selectedRow_ = row;
        update();
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        const QPointF pos = event->position();
        if (loopDragEdge_ != 0) {
            const int64_t step = std::max<int64_t>(kBeatTicks, owner_->snapStep());
            const int64_t tick = snapTick(xToTick(std::max<double>(pos.x(), kGutterWidth)));
            if (loopDragEdge_ == 1) {
                owner_->loop_.startTick =
                    std::clamp<int64_t>(tick, 0, std::max<int64_t>(0, owner_->loop_.endTick - step));
            } else {
                owner_->loop_.endTick = std::max(owner_->loop_.startTick + step, tick);
            }
            update();
            return;
        }
        if (owner_->draggingPlayhead_) {
            if (!(event->buttons() & Qt::LeftButton)) {
                owner_->endScrubFromCanvas();
                return;
            }
            const double x = std::max<double>(pos.x(), kGutterWidth);
            owner_->continueScrubFromCanvas(snapTick(xToTick(x)));
            event->accept();
            return;
        }
        if (owner_->dragActive_) {
            if (!(event->buttons() & Qt::LeftButton)) return;
            if (dragKind_ == DragKind::Move) {
                if (dragOriginals_.empty()) return;
                const core::Placement* primary = nullptr;
                for (const auto& p : dragOriginals_)
                    if (p.id == dragPrimary_) primary = &p;
                if (!primary) primary = &dragOriginals_.front();
                const int64_t rawDelta = xToTick(pos.x()) - pressTickRaw_;
                int64_t delta = owner_->snapValue(primary->startTick + rawDelta) - primary->startTick;
                int64_t minStart = dragOriginals_.front().startTick;
                int minRow = rowCount(), maxRow = -1;
                for (const auto& p : dragOriginals_) {
                    minStart = std::min(minStart, p.startTick);
                    const int r = owner_->rowForLayer(p.layerId);
                    if (r >= 0) {
                        minRow = std::min(minRow, r);
                        maxRow = std::max(maxRow, r);
                    }
                }
                if (delta < -minStart) delta = -minStart;
                int row = yToRow(pos.y());
                if (row < 0) row = pressRow_;
                int rowDelta = row - pressRow_;
                if (minRow <= maxRow) {
                    rowDelta = std::clamp(rowDelta, -minRow, rowCount() - 1 - maxRow);
                }
                dragDelta_ = delta;
                dragRowDelta_ = rowDelta;
                owner_->previewBlocks_.clear();
                for (const auto& p : dragOriginals_) {
                    const int origRow = owner_->rowForLayer(p.layerId);
                    const int newRow = std::clamp(origRow + rowDelta, 0, rowCount() - 1);
                    owner_->previewBlocks_.push_back(
                        {p.id, owner_->rows_[static_cast<size_t>(newRow)].id,
                         p.startTick + delta, p.lengthTicks});
                }
                update();
                event->accept();
                return;
            }
            if (dragOriginals_.empty()) return;
            const core::Placement& orig = dragOriginals_.front();
            const int64_t unit = owner_->snapStep() > 0 ? owner_->snapStep() : kBeatTicks / 4;
            const int64_t tick = snapTick(xToTick(std::max<double>(pos.x(), kGutterWidth)));
            const int64_t minLen = std::min<int64_t>(orig.lengthTicks, std::max<int64_t>(1, unit));
            if (dragKind_ == DragKind::TrimStart) {
                const int64_t minStart = std::max<int64_t>(0, orig.startTick - orig.offsetTick);
                const int64_t maxStart = orig.endTick() - minLen;
                const int64_t newStart = std::clamp(tick, minStart, std::max(minStart, maxStart));
                dragTargetTick_ = newStart;
                owner_->previewBlocks_.clear();
                owner_->previewBlocks_.push_back(
                    {orig.id, orig.layerId, newStart, orig.endTick() - newStart});
            } else {
                const int64_t minEnd = orig.startTick + minLen;
                const int64_t newEnd = std::max(tick, minEnd);
                dragTargetTick_ = newEnd;
                owner_->previewBlocks_.clear();
                owner_->previewBlocks_.push_back(
                    {orig.id, orig.layerId, orig.startTick, newEnd - orig.startTick});
            }
            update();
            event->accept();
            return;
        }
        // Hover cursor feedback.
        if (owner_->razorMode_) {
            setCursor(Qt::CrossCursor);
        } else if (yToRow(pos.y()) >= 0) {
            int edge = 0;
            const uint64_t hit = placementAt(pos, &edge);
            if (hit != 0 && edge != 0) setCursor(Qt::SizeHorCursor);
            else if (hit != 0) setCursor(Qt::OpenHandCursor);
            else setCursor(Qt::ArrowCursor);
        } else {
            setCursor(Qt::ArrowCursor);
        }
        QWidget::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() != Qt::LeftButton) {
            QWidget::mouseReleaseEvent(event);
            return;
        }
        if (loopDragEdge_ != 0) {
            loopDragEdge_ = 0;
            TimelineEditRequest request;
            request.action = TimelineEditAction::SetLoop;
            request.loopEnabled = true;
            request.tick = owner_->loop_.startTick;
            request.endTick = owner_->loop_.endTick;
            request.snapTicks = owner_->snapStep();
            update();
            owner_->emitEdit(request);
            event->accept();
            return;
        }
        if (owner_->draggingPlayhead_) {
            owner_->endScrubFromCanvas();
            event->accept();
            return;
        }
        if (owner_->dragActive_) {
            const DragKind kind = dragKind_;
            const uint64_t primary = dragPrimary_;
            const std::vector<uint64_t> ids = owner_->selectedIds_;
            const int64_t delta = dragDelta_;
            const int rowDelta = dragRowDelta_;
            const int64_t target = dragTargetTick_;
            owner_->dragActive_ = false;
            owner_->previewBlocks_.clear();
            dragKind_ = DragKind::None;
            dragOriginals_.clear();
            update();
            if (kind == DragKind::Move && !ids.empty()) {
                TimelineEditRequest request;
                request.action = TimelineEditAction::Move;
                request.placementIds = ids;
                request.placementId = primary;
                request.deltaTicks = delta;
                request.rowDelta = rowDelta;
                request.snapTicks = 0;
                owner_->emitEdit(request);
            } else if (kind == DragKind::TrimStart || kind == DragKind::TrimEnd) {
                TimelineEditRequest request;
                request.action = kind == DragKind::TrimStart ? TimelineEditAction::TrimStart
                                                             : TimelineEditAction::TrimEnd;
                request.placementId = primary;
                request.placementIds = {primary};
                request.tick = target;
                request.snapTicks = owner_->snapStep();
                owner_->emitEdit(request);
            }
            event->accept();
            return;
        }
        QWidget::mouseReleaseEvent(event);
    }

    void mouseDoubleClickEvent(QMouseEvent* event) override {
        if (event->button() != Qt::LeftButton) return;
        const QPointF pos = event->position();
        if (pos.y() < kRulerHeight) return;
        const int row = yToRow(pos.y());
        if (row < 0) return;
        if (placementAt(pos, nullptr) != 0) return; // double-click on a block does not add
        const int64_t tick = snapTick(xToTick(pos.x()));
        owner_->selectedRow_ = row;
        owner_->addAtFromCanvas(row, tick);
    }

    void keyPressEvent(QKeyEvent* event) override { owner_->handleKey(event); }

    void wheelEvent(QWheelEvent* event) override {
        const double steps = static_cast<double>(event->angleDelta().y()) / 120.0;
        if (steps == 0.0) return;
        const double factor = std::pow(1.18, steps);
        owner_->setZoom(owner_->pxPerTick_ * factor);
        event->accept();
    }

    void dragEnterEvent(QDragEnterEvent* event) override {
        if (event->mimeData() && event->mimeData()->hasFormat(QLatin1String(kClipMimeType)))
            event->acceptProposedAction();
        else
            event->ignore();
    }

    void dragMoveEvent(QDragMoveEvent* event) override {
        if (!event->mimeData() || !event->mimeData()->hasFormat(QLatin1String(kClipMimeType))) {
            event->ignore();
            return;
        }
        const QPointF pos = event->position();
        dragRow_ = yToRow(pos.y());
        if (dragRow_ < 0 && !owner_->rows_.empty()) dragRow_ = 0;
        dragTick_ = snapTick(xToTick(std::max<double>(pos.x(), kGutterWidth)));
        event->acceptProposedAction();
        update();
    }

    void dragLeaveEvent(QDragLeaveEvent* event) override {
        dragRow_ = -1;
        dragTick_ = 0;
        update();
        QWidget::dragLeaveEvent(event);
    }

    void dropEvent(QDropEvent* event) override {
        if (!event->mimeData() || !event->mimeData()->hasFormat(QLatin1String(kClipMimeType))) {
            event->ignore();
            return;
        }
        const QByteArray data = event->mimeData()->data(QLatin1String(kClipMimeType));
        const QList<QByteArray> parts = data.split(',');
        bool okLayer = false, okColumn = false;
        const int sessionLayer = parts.size() > 0 ? parts[0].toInt(&okLayer) : -1;
        const int sessionColumn = parts.size() > 1 ? parts[1].toInt(&okColumn) : -1;
        int row = yToRow(event->position().y());
        if (row < 0 && !owner_->rows_.empty()) row = 0;
        const int64_t tick = snapTick(xToTick(std::max<double>(event->position().x(),
                                                                kGutterWidth)));
        dragRow_ = -1;
        dragTick_ = 0;
        update();
        if (okLayer && okColumn && row >= 0) {
            owner_->dropClip(sessionLayer, sessionColumn, row, tick);
            event->acceptProposedAction();
        } else {
            event->ignore();
        }
    }

private:
    TimelinePanel* owner_ = nullptr;
    int dragRow_ = -1;
    int64_t dragTick_ = 0;
    DragKind dragKind_ = DragKind::None;
    uint64_t dragPrimary_ = 0;
    double pressX_ = 0.0;
    double pressY_ = 0.0;
    int64_t pressTickRaw_ = 0;
    int pressRow_ = -1;
    std::vector<core::Placement> dragOriginals_;
    int64_t dragDelta_ = 0;
    int dragRowDelta_ = 0;
    int64_t dragTargetTick_ = 0;
    int loopDragEdge_ = 0;
};

TimelinePanel::TimelinePanel(QWidget* parent) : QWidget(parent) {
    setFocusPolicy(Qt::StrongFocus);
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(6, 4, 6, 4);
    root->setSpacing(4);
    auto* bar = new QHBoxLayout();
    bar->setSpacing(4);
    caption_ = new QLabel(this);
    caption_->setWordWrap(true);
    ui::applyStoredStyle(caption_, QStringLiteral("color:#8E8E93;font-size:10px;"));
    bar->addWidget(caption_, 1);
    playButton_ = new QPushButton(QStringLiteral("Play"), this);
    playButton_->setObjectName(QStringLiteral("timelinePlayStop"));
    playButton_->setToolTip(QStringLiteral("Play/Stop Timeline (Space)"));
    snapButton_ = new QPushButton(QStringLiteral("Snap"), this);
    snapButton_->setObjectName(QStringLiteral("timelineSnap"));
    snapButton_->setCheckable(true);
    snapButton_->setChecked(true);
    snapButton_->setToolTip(QStringLiteral("Snap ke beat (S)"));
    razorButton_ = new QPushButton(QStringLiteral("Razor"), this);
    razorButton_->setObjectName(QStringLiteral("timelineRazor"));
    razorButton_->setCheckable(true);
    razorButton_->setToolTip(QStringLiteral("Razor: klik blok untuk split (C)"));
    loopButton_ = new QPushButton(QStringLiteral("Loop"), this);
    loopButton_->setObjectName(QStringLiteral("timelineLoop"));
    loopButton_->setCheckable(true);
    loopButton_->setToolTip(QStringLiteral("Toggle loop region di playhead (L); tarik handle di ruler"));
    auto* marker = new QPushButton(QStringLiteral("Marker"), this);
    marker->setObjectName(QStringLiteral("timelineMarker"));
    marker->setToolTip(QStringLiteral("Tambah marker di playhead (M)"));
    auto* split = new QPushButton(QStringLiteral("Split"), this);
    split->setObjectName(QStringLiteral("timelineSplit"));
    split->setToolTip(QStringLiteral("Split placement terpilih di playhead (Ctrl+K)"));
    auto* dup = new QPushButton(QStringLiteral("Dup"), this);
    dup->setObjectName(QStringLiteral("timelineDuplicate"));
    dup->setToolTip(QStringLiteral("Duplicate placement terpilih (Ctrl+D)"));
    auto* del = new QPushButton(QStringLiteral("Del"), this);
    del->setObjectName(QStringLiteral("timelineDelete"));
    del->setToolTip(QStringLiteral("Hapus placement terpilih tanpa ripple (Del)"));
    auto* zoomOut = new QPushButton(QStringLiteral("-"), this);
    zoomOut->setFixedWidth(24);
    zoomOut->setToolTip(QStringLiteral("Zoom out timeline (-)"));
    auto* zoomIn = new QPushButton(QStringLiteral("+"), this);
    zoomIn->setFixedWidth(24);
    zoomIn->setToolTip(QStringLiteral("Zoom in timeline (+)"));
    auto* fit = new QPushButton(QStringLiteral("Fit"), this);
    fit->setToolTip(QStringLiteral("Zoom timeline agar seluruh durasi terlihat (F)"));
    auto* add = new QPushButton(QStringLiteral("Add at Playhead"), this);
    add->setObjectName(QStringLiteral("timelineAddAtPlayhead"));
    add->setToolTip(QStringLiteral(
        "Tambahkan clip Session yang sedang dipilih ke layer terpilih di posisi playhead"));
    bar->addWidget(playButton_);
    bar->addWidget(snapButton_);
    bar->addWidget(razorButton_);
    bar->addWidget(loopButton_);
    bar->addWidget(marker);
    bar->addWidget(split);
    bar->addWidget(dup);
    bar->addWidget(del);
    bar->addWidget(zoomOut);
    bar->addWidget(zoomIn);
    bar->addWidget(fit);
    bar->addWidget(add);
    root->addLayout(bar);
    canvas_ = new TimelineCanvas(this);
    root->addWidget(canvas_, 1);

    connect(playButton_, &QPushButton::clicked, this, [this] {
        if (onToggleTransport) onToggleTransport();
    });
    connect(snapButton_, &QPushButton::clicked, this, [this] {
        snapEnabled_ = snapButton_->isChecked();
        updateToolButtons();
        refreshCaption();
        if (canvas_) canvas_->update();
    });
    connect(razorButton_, &QPushButton::clicked, this, [this] {
        setRazor(razorButton_->isChecked());
    });
    connect(loopButton_, &QPushButton::clicked, this, [this] {
        if (loopButton_->isChecked() != loop_.enabled) toggleLoop();
        else updateToolButtons();
    });
    connect(marker, &QPushButton::clicked, this, [this] { addMarker(); });
    connect(split, &QPushButton::clicked, this, [this] { splitSelectedAtPlayhead(); });
    connect(dup, &QPushButton::clicked, this, [this] { duplicateSelected(); });
    connect(del, &QPushButton::clicked, this, [this] { deleteSelected(); });
    connect(zoomOut, &QPushButton::clicked, this, [this] { setZoom(pxPerTick_ / 1.25); });
    connect(zoomIn, &QPushButton::clicked, this, [this] { setZoom(pxPerTick_ * 1.25); });
    connect(fit, &QPushButton::clicked, this, [this] { fitToWidth(); });
    connect(add, &QPushButton::clicked, this, [this] {
        if (onAddAtPlayhead) onAddAtPlayhead(selectedRow_, playheadTick_);
    });
    setContextMenuPolicy(Qt::NoContextMenu);
    updatePlayButton();
    updateToolButtons();
    refreshCaption();
}

void TimelinePanel::keyPressEvent(QKeyEvent* event) { handleKey(event); }

void TimelinePanel::handleKey(QKeyEvent* event) {
    if (!event) return;
    const bool ctrl = event->modifiers() & (Qt::ControlModifier | Qt::MetaModifier);
    const bool shift = event->modifiers() & Qt::ShiftModifier;
    switch (event->key()) {
        case Qt::Key_Space:
            toggleTransportFromCanvas();
            event->accept();
            return;
        case Qt::Key_Left:
            if (!ctrl) {
                nudgeSelected(-(shift ? 10 : 1) * kBeatTicks);
                event->accept();
                return;
            }
            break;
        case Qt::Key_Right:
            if (!ctrl) {
                nudgeSelected((shift ? 10 : 1) * kBeatTicks);
                event->accept();
                return;
            }
            break;
        case Qt::Key_Delete:
        case Qt::Key_Backspace:
            deleteSelected();
            event->accept();
            return;
        case Qt::Key_C:
            if (!ctrl) {
                setRazor(!razorMode_);
                event->accept();
                return;
            }
            break;
        case Qt::Key_S:
            if (!ctrl) {
                toggleSnap();
                event->accept();
                return;
            }
            break;
        case Qt::Key_M:
            if (!ctrl) {
                addMarker();
                event->accept();
                return;
            }
            break;
        case Qt::Key_L:
            if (!ctrl) {
                toggleLoop();
                event->accept();
                return;
            }
            break;
        case Qt::Key_F:
            if (!ctrl) {
                fitToWidth();
                event->accept();
                return;
            }
            break;
        case Qt::Key_Plus:
        case Qt::Key_Equal:
            setZoom(pxPerTick_ * 1.25);
            event->accept();
            return;
        case Qt::Key_Minus:
            setZoom(pxPerTick_ / 1.25);
            event->accept();
            return;
        case Qt::Key_Home:
            seekTo(0);
            event->accept();
            return;
        case Qt::Key_End:
            seekTo(durationTicks());
            event->accept();
            return;
        case Qt::Key_Escape:
            clearSelection();
            if (razorMode_) setRazor(false);
            event->accept();
            return;
        case Qt::Key_D:
            if (ctrl) {
                duplicateSelected();
                event->accept();
                return;
            }
            break;
        case Qt::Key_K:
            if (ctrl) {
                splitSelectedAtPlayhead();
                event->accept();
                return;
            }
            break;
        default:
            break;
    }
    QWidget::keyPressEvent(event);
}

void TimelinePanel::setPlaying(bool playing) {
    if (playing_ == playing) return;
    playing_ = playing;
    updatePlayButton();
    refreshCaption();
}

void TimelinePanel::updatePlayButton() {
    if (!playButton_) return;
    playButton_->setText(playing_ ? QStringLiteral("Stop") : QStringLiteral("Play"));
    playButton_->setToolTip(playing_ ? QStringLiteral("Stop Timeline (Space)")
                                     : QStringLiteral("Play Timeline (Space)"));
}

void TimelinePanel::updateToolButtons() {
    if (snapButton_) {
        const QSignalBlocker block(snapButton_);
        snapButton_->setChecked(snapEnabled_);
        snapButton_->setToolTip(snapEnabled_ ? QStringLiteral("Snap aktif — klik/S untuk off")
                                            : QStringLiteral("Snap off — klik/S untuk on"));
    }
    if (razorButton_) {
        const QSignalBlocker block(razorButton_);
        razorButton_->setChecked(razorMode_);
    }
    if (loopButton_) {
        const QSignalBlocker block(loopButton_);
        loopButton_->setChecked(loop_.enabled);
        loopButton_->setToolTip(loop_.enabled
                                    ? QStringLiteral("Loop region aktif — klik/L untuk off")
                                    : QStringLiteral("Aktifkan loop region di playhead (L)"));
    }
}

void TimelinePanel::setComposition(const core::Composition& composition) {
    rows_.clear();
    for (const core::Layer& layer : composition.layers) {
        LayerRow row;
        row.id = layer.id;
        row.name = layer.name.empty() ? "Layer" : layer.name;
        row.color = layer.color;
        rows_.push_back(std::move(row));
    }
    placements_ = composition.timeline.placements;
    markers_ = composition.timeline.markers;
    loop_ = composition.timeline.loop;
    bpm_ = composition.bpm > 1.0f ? composition.bpm : 120.0f;
    clipNames_.clear();
    for (const auto& [id, clip] : composition.clips)
        if (!clip.name.empty()) clipNames_[id] = clip.name;
    for (const core::Layer& layer : composition.layers)
        for (const auto& slot : layer.clips)
            if (slot && !slot->name.empty()) clipNames_.emplace(slot->id, slot->name);
    for (const core::Deck& deck : composition.decks)
        for (const auto& col : deck.clips)
            for (const auto& slot : col)
                if (slot && !slot->name.empty()) clipNames_.emplace(slot->id, slot->name);
    selectedRow_ = std::clamp(selectedRow_, 0, std::max(0, static_cast<int>(rows_.size()) - 1));
    selectedIds_.erase(std::remove_if(selectedIds_.begin(), selectedIds_.end(),
                                      [this](uint64_t id) { return findPlacement(id) == nullptr; }),
                       selectedIds_.end());
    if (primarySelection_ != 0 && findPlacement(primarySelection_) == nullptr)
        primarySelection_ = selectedIds_.empty() ? 0 : selectedIds_.front();
    updateToolButtons();
    if (canvas_) canvas_->update();
    refreshCaption();
}

void TimelinePanel::setPlayheadTick(int64_t tick) {
    tick = std::clamp<int64_t>(tick, 0, 100000000);
    if (tick == playheadTick_) return;
    const int64_t oldBar = playheadTick_ / kBarTicks;
    playheadTick_ = tick;
    if (canvas_) canvas_->update();
    if (tick / kBarTicks != oldBar) refreshCaption();
}

int64_t TimelinePanel::durationTicks() const {
    int64_t duration = kBarTicks * 4; // always show at least 4 bars
    for (const core::Placement& placement : placements_)
        duration = std::max(duration, placement.endTick());
    return duration;
}

void TimelinePanel::setSelectedRow(int row) {
    selectedRow_ = std::clamp(row, 0, std::max(0, static_cast<int>(rows_.size()) - 1));
    if (canvas_) canvas_->update();
    refreshCaption();
}

void TimelinePanel::setZoom(double pxPerTick) {
    pxPerTick_ = std::clamp(pxPerTick, 0.004, 0.35);
    if (canvas_) canvas_->update();
    refreshCaption();
}

void TimelinePanel::fitToWidth() {
    if (!canvas_) return;
    const double available =
        std::max(120.0, static_cast<double>(canvas_->width() - kGutterWidth - 16));
    setZoom(available / static_cast<double>(durationTicks()));
}

int64_t TimelinePanel::snapStep() const { return snapEnabled_ ? kBeatTicks : 0; }

int64_t TimelinePanel::snapValue(int64_t tick) const {
    tick = std::max<int64_t>(0, tick);
    const int64_t step = snapStep();
    return step > 0 ? std::max<int64_t>(0, core::timelineSnapTick(tick, step)) : tick;
}

bool TimelinePanel::isSelected(uint64_t placementId) const {
    return std::find(selectedIds_.begin(), selectedIds_.end(), placementId) != selectedIds_.end();
}

const core::Placement* TimelinePanel::findPlacement(uint64_t placementId) const {
    for (const core::Placement& p : placements_)
        if (p.id == placementId) return &p;
    return nullptr;
}

int TimelinePanel::rowForLayer(uint64_t layerId) const {
    for (int r = 0; r < static_cast<int>(rows_.size()); ++r)
        if (rows_[static_cast<size_t>(r)].id == layerId) return r;
    return -1;
}

void TimelinePanel::selectOnlyPlacement(uint64_t placementId, int row) {
    selectedIds_.clear();
    selectedIds_.push_back(placementId);
    primarySelection_ = placementId;
    if (row >= 0) selectedRow_ = row;
    if (canvas_) canvas_->update();
    refreshCaption();
}

void TimelinePanel::togglePlacementSelection(uint64_t placementId, int row) {
    const auto it = std::find(selectedIds_.begin(), selectedIds_.end(), placementId);
    if (it != selectedIds_.end()) {
        selectedIds_.erase(it);
        if (primarySelection_ == placementId)
            primarySelection_ = selectedIds_.empty() ? 0 : selectedIds_.front();
    } else {
        selectedIds_.push_back(placementId);
        primarySelection_ = placementId;
    }
    if (row >= 0) selectedRow_ = row;
    if (canvas_) canvas_->update();
    refreshCaption();
}

void TimelinePanel::clearSelection() {
    selectedIds_.clear();
    primarySelection_ = 0;
    if (canvas_) canvas_->update();
    refreshCaption();
}

void TimelinePanel::selectPlacement(uint64_t placementId) {
    const core::Placement* p = findPlacement(placementId);
    if (!p) return;
    selectOnlyPlacement(placementId, rowForLayer(p->layerId));
}

void TimelinePanel::beginScrubFromCanvas(int64_t tick) {
    draggingPlayhead_ = true;
    playheadTick_ = std::max<int64_t>(0, tick);
    if (canvas_) canvas_->update();
    refreshCaption();
    if (onScrubBegin) onScrubBegin();
    if (onScrub) onScrub(playheadTick_);
}

void TimelinePanel::continueScrubFromCanvas(int64_t tick) {
    tick = std::max<int64_t>(0, tick);
    if (tick == playheadTick_) return;
    playheadTick_ = tick;
    if (canvas_) canvas_->update();
    refreshCaption();
    if (onScrub) onScrub(playheadTick_);
}

void TimelinePanel::endScrubFromCanvas() {
    if (!draggingPlayhead_) return;
    draggingPlayhead_ = false;
    if (onScrubEnd) onScrubEnd(playheadTick_);
}

void TimelinePanel::toggleTransportFromCanvas() {
    if (onToggleTransport) onToggleTransport();
}

void TimelinePanel::seekTo(int64_t tick) {
    tick = std::max<int64_t>(0, tick);
    if (onScrubBegin) onScrubBegin();
    playheadTick_ = tick;
    if (canvas_) canvas_->update();
    refreshCaption();
    if (onScrub) onScrub(tick);
    if (onScrubEnd) onScrubEnd(tick);
}

void TimelinePanel::addAtFromCanvas(int layerRow, int64_t tick) {
    if (layerRow < 0 || layerRow >= static_cast<int>(rows_.size())) return;
    selectedRow_ = layerRow;
    playheadTick_ = std::max<int64_t>(0, tick);
    if (canvas_) canvas_->update();
    if (onAddAtPlayhead) onAddAtPlayhead(layerRow, playheadTick_);
}

void TimelinePanel::dropClip(int sessionLayer, int sessionColumn, int row, int64_t tick) {
    if (row < 0 || row >= static_cast<int>(rows_.size())) return;
    selectedRow_ = row;
    if (onDropSessionClip)
        onDropSessionClip(sessionLayer, sessionColumn, row, std::max<int64_t>(0, tick));
}

void TimelinePanel::emitEdit(TimelineEditRequest request) {
    if (request.placementId == 0 && !request.placementIds.empty())
        request.placementId = request.placementIds.front();
    if (onEdit) onEdit(request);
}

void TimelinePanel::addMarker() { 
    TimelineEditRequest request;
    request.action = TimelineEditAction::AddMarker;
    request.tick = snapValue(playheadTick_);
    request.snapTicks = snapStep();
    emitEdit(request);
}

void TimelinePanel::toggleLoop() {
    TimelineEditRequest request;
    request.action = TimelineEditAction::ToggleLoop;
    request.tick = snapValue(playheadTick_);
    request.snapTicks = snapStep();
    emitEdit(request);
}

void TimelinePanel::toggleSnap() {
    snapEnabled_ = !snapEnabled_;
    updateToolButtons();
    refreshCaption();
    if (canvas_) canvas_->update();
}

void TimelinePanel::setRazor(bool on) {
    razorMode_ = on;
    updateToolButtons();
    if (canvas_) {
        canvas_->setCursor(on ? Qt::CrossCursor : Qt::PointingHandCursor);
        canvas_->update();
    }
    refreshCaption();
}

void TimelinePanel::deleteSelected() {
    if (selectedIds_.empty()) return;
    TimelineEditRequest request;
    request.action = TimelineEditAction::Delete;
    request.placementIds = selectedIds_;
    request.placementId = primarySelection_;
    emitEdit(request);
}

void TimelinePanel::duplicateSelected() {
    const uint64_t primary = primarySelection_ != 0 ? primarySelection_ : 0;
    const core::Placement* p = findPlacement(primary);
    if (!p) return;
    TimelineEditRequest request;
    request.action = TimelineEditAction::Duplicate;
    request.placementId = primary;
    request.placementIds = {primary};
    request.tick = p->endTick();
    request.snapTicks = snapStep();
    emitEdit(request);
}

void TimelinePanel::splitSelectedAtPlayhead() {
    if (selectedIds_.empty()) return;
    TimelineEditRequest request;
    request.action = TimelineEditAction::Split;
    request.placementIds = selectedIds_;
    request.placementId = primarySelection_;
    request.tick = snapValue(playheadTick_);
    request.snapTicks = snapStep();
    emitEdit(request);
}

void TimelinePanel::nudgeSelected(int64_t deltaTicks) {
    if (selectedIds_.empty()) return;
    TimelineEditRequest request;
    request.action = TimelineEditAction::Nudge;
    request.placementIds = selectedIds_;
    request.placementId = primarySelection_;
    request.deltaTicks = deltaTicks;
    request.snapTicks = snapStep();
    emitEdit(request);
}

void TimelinePanel::refreshCaption() {
    if (!caption_) return;
    QString state = playing_ ? QStringLiteral("Play") : QStringLiteral("Stop");
    if (razorMode_) state += QStringLiteral(" · Razor");
    if (!snapEnabled_) state += QStringLiteral(" · Snap off");
    if (loop_.enabled) state += QStringLiteral(" · Loop");
    caption_->setText(QStringLiteral("Timeline — %1 placement(s) · bar %2 · %3 · %4")
                          .arg(placements_.size())
                          .arg(playheadTick_ / kBarTicks + 1)
                          .arg(static_cast<int>(std::llround(pxPerTick_ * 1000.0)))
                          .arg(state));
}

} // namespace rona::ui
