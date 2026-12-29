#include "rona/ui/timeline_panel.h"

#include <QAction>
#include <QApplication>
#include <QContextMenuEvent>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLineEdit>
#include <QLabel>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollBar>
#include <QSettings>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <filesystem>
#include <cctype>
#include <cmath>
#include <unordered_set>

#include "rona/domain/clip_index.h"
#include "rona/domain/clip_runtime_plan.h"
#include "rona/domain/model.h"
#include "rona/engine/audio_engine.h"
#include "rona/platform/paths.h"
#include "rona/ui/clip_cell.h"
#include "rona/ui/theme.h"

namespace rona::ui {

namespace {
constexpr char kTimelinePageMime[] = "application/x-rona-timeline-page";

/// Page tab button that supports drag-to-reorder inside the Timeline page strip.
class PageTabButton : public QPushButton {
public:
    using QPushButton::QPushButton;
    QString pageId;
    int pageIndex = -1;
    std::function<void(const QString& pageId, int targetIndex)> onPageDropped;

protected:
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton) pressPos_ = event->pos();
        QPushButton::mousePressEvent(event);
    }
    void mouseMoveEvent(QMouseEvent* event) override {
        if (!(event->buttons() & Qt::LeftButton) || pageId.isEmpty()) {
            QPushButton::mouseMoveEvent(event);
            return;
        }
        if ((event->pos() - pressPos_).manhattanLength() <
            QApplication::startDragDistance()) {
            QPushButton::mouseMoveEvent(event);
            return;
        }
        setDown(false);
        auto* drag = new QDrag(this);
        auto* mime = new QMimeData();
        mime->setData(QString::fromLatin1(kTimelinePageMime), pageId.toUtf8());
        drag->setMimeData(mime);
        drag->exec(Qt::MoveAction);
    }
    void dragEnterEvent(QDragEnterEvent* event) override {
        if (event->mimeData() && event->mimeData()->hasFormat(QLatin1String(kTimelinePageMime)))
            event->acceptProposedAction();
    }
    void dragMoveEvent(QDragMoveEvent* event) override {
        if (event->mimeData() && event->mimeData()->hasFormat(QLatin1String(kTimelinePageMime)))
            event->acceptProposedAction();
    }
    void dropEvent(QDropEvent* event) override {
        if (!event->mimeData() || !event->mimeData()->hasFormat(QLatin1String(kTimelinePageMime)))
            return;
        const QString source =
            QString::fromUtf8(event->mimeData()->data(QLatin1String(kTimelinePageMime)));
        event->acceptProposedAction();
        if (onPageDropped && source != pageId) onPageDropped(source, pageIndex);
    }

private:
    QPoint pressPos_;
};

constexpr int kRulerHeight = 30;
constexpr int kGutterWidth = 176;
constexpr int kRowHeight = 50;
constexpr int kLabelStripHeight = 18;
constexpr int64_t kBeatTicks = 1920;
constexpr int64_t kBarTicks = kBeatTicks * 4;
constexpr double kEdgeGrabPx = 7.0;

QColor layerColor(int color, int index) {
    static const char* palette[] = {
        "#4FB79E", "#5B8DEF", "#C084FC", "#F59E0B",
        "#F472B6", "#34D399", "#FB7185", "#60A5FA",
    };
    const int slot = (color > 0 ? color - 1 + index : index) & 7;
    return ui::themedColor(palette[slot]);
}

QColor mixColor(const QColor& a, const QColor& b, double t) {
    t = std::clamp(t, 0.0, 1.0);
    return QColor(static_cast<int>(std::lround(a.red() * (1.0 - t) + b.red() * t)),
                  static_cast<int>(std::lround(a.green() * (1.0 - t) + b.green() * t)),
                  static_cast<int>(std::lround(a.blue() * (1.0 - t) + b.blue() * t)), 255);
}

QColor inkFor(const QColor& fill) {
    return fill.lightnessF() > 0.58 ? ui::token("line.black") : ui::token("text.primary");
}

QString secondsLabel(double seconds) {
    const int total = std::max(0, static_cast<int>(std::floor(seconds + 0.001)));
    return QStringLiteral("%1:%2")
        .arg(total / 60)
        .arg(total % 60, 2, 10, QLatin1Char('0'));
}

QString timecodeLabelText(int64_t ticks, double bpm) {
    const double seconds = core::timelineTicksToSeconds(ticks, bpm);
    const int whole = std::max(0, static_cast<int>(std::floor(seconds + 1e-4)));
    const int frames =
        std::clamp(static_cast<int>(std::floor((seconds - whole) * 30.0 + 1e-3)), 0, 29);
    return QStringLiteral("%1:%2:%3:%4")
        .arg(whole / 3600, 2, 10, QLatin1Char('0'))
        .arg((whole / 60) % 60, 2, 10, QLatin1Char('0'))
        .arg(whole % 60, 2, 10, QLatin1Char('0'))
        .arg(frames, 2, 10, QLatin1Char('0'));
}

QString compactButtonStyle() {
    return QStringLiteral(
        "QPushButton{background:#15181C;border:1px solid #2C3138;color:#9AA5B3;"
        "border-radius:3px;padding:0 7px;font-size:10px;font-weight:500;}"
        "QPushButton:hover{color:#D8DEE8;border-color:#4A5563;background:#1B1F24;}"
        "QPushButton:pressed{background:#101317;}"
        "QPushButton:checked{background:#1A2628;border-color:#80FFD2;color:#80FFD2;"
        "font-weight:600;}");
}

QString primaryButtonStyle() {
    return QStringLiteral(
        "QPushButton{background:#132320;border:1px solid #80FFD2;color:#80FFD2;"
        "border-radius:3px;padding:0 11px;font-size:10px;font-weight:700;}"
        "QPushButton:hover{background:#17302B;}"
        "QPushButton:pressed{background:#0E1B19;}");
}
} // namespace

class TimelineCanvas : public QWidget {
public:
    explicit TimelineCanvas(TimelinePanel* owner) : QWidget(owner), owner_(owner) {
        setAcceptDrops(true);
        setMouseTracking(true);
        setFocusPolicy(Qt::StrongFocus);
        setMinimumHeight(80);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        setCursor(Qt::PointingHandCursor);
        setToolTip(QStringLiteral(
            "Timeline: drag ruler untuk scrub, drag blok untuk move, tarik tepi untuk trim/loop, "
            "V select, C razor, Del hapus, Ctrl+K split, Ctrl+D duplicate, panah nudge, S snap, "
            "M marker, L loop, Space play/stop, wheel zoom, Shift+wheel scroll."));
        const auto makeFont = [this](int px, QFont::Weight weight) {
            QFont f = font();
            f.setPixelSize(px);
            f.setWeight(weight);
            return f;
        };
        font7_ = makeFont(7, QFont::Normal);
        font7Bold_ = makeFont(7, QFont::DemiBold);
        font8_ = makeFont(8, QFont::Normal);
        font8Bold_ = makeFont(8, QFont::DemiBold);
        font10Bold_ = makeFont(10, QFont::DemiBold);
    }

protected:
    enum class DragKind { None, Move, TrimStart, TrimEnd };

    int rowCount() const {
        if (owner_->tracksCollapsed_) return 1;
        return std::max(1, static_cast<int>(owner_->rows_.size()));
    }
    int displayRowForLayer(uint64_t layerId) const {
        if (owner_->tracksCollapsed_) return 0;
        return owner_->rowForLayer(layerId);
    }
    int contentHeight() const { return owner_->rulerHeight() + rowCount() * owner_->rowHeight(); }
    int64_t xToTick(double x) const {
        return std::max<int64_t>(
            0, static_cast<int64_t>(std::llround(
                   (x - owner_->gutterWidth() + owner_->scrollPx_) / owner_->pxPerTick_)));
    }
    double tickToX(int64_t tick) const {
        return owner_->gutterWidth() + static_cast<double>(tick) * owner_->pxPerTick_ -
               owner_->scrollPx_;
    }
    int yToRow(double y) const {
        if (y < owner_->rulerHeight() || owner_->rows_.empty()) return -1;
        const int row = static_cast<int>((y - owner_->rulerHeight()) / owner_->rowHeight());
        if (owner_->tracksCollapsed_) return row == 0 ? 0 : -1;
        return row >= 0 && row < static_cast<int>(owner_->rows_.size()) ? row : -1;
    }
    int64_t snapTick(int64_t tick) const { return owner_->snapValue(tick); }

    QRectF blockRect(int row, int64_t startTick, int64_t lengthTicks) const {
        const double x = tickToX(startTick);
        const double w = std::max(4.0, static_cast<double>(lengthTicks) * owner_->pxPerTick_);
        return QRectF(x, owner_->rulerHeight() + row * owner_->rowHeight() + 4, w, owner_->rowHeight() - 8);
    }

    const TimelinePanel::PreviewBlock* previewFor(uint64_t placementId) const {
        for (const auto& block : owner_->previewBlocks_)
            if (block.id == placementId) return &block;
        return nullptr;
    }

    TimelinePanel::ClipKind kindFor(uint64_t clipId) const {
        const auto it = owner_->clipKinds_.find(clipId);
        return it != owner_->clipKinds_.end() ? it->second : TimelinePanel::ClipKind::Generator;
    }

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

    void paintClipContent(QPainter& p, const QRectF& content, QColor layer, QColor body,
                          uint64_t clipId, TimelinePanel::ClipKind kind) {
        if (content.width() < 4.0 || content.height() < 3.0) return;
        const QColor pale = mixColor(layer, ui::token("text.primary"), 0.55);

        // 1) Clip thumbnail (tiled filmstrip) as the base; neutral placeholder when absent.
        const auto thumbIt = owner_->thumbnails_.find(clipId);
        const QPixmap* thumb =
            (thumbIt != owner_->thumbnails_.end() && !thumbIt->second.isNull())
                ? &thumbIt->second
                : nullptr;
        if (thumb) {
            const double th = content.height();
            double tileW = (thumb->width() > 0 && thumb->height() > 0)
                               ? th * static_cast<double>(thumb->width()) /
                                     static_cast<double>(thumb->height())
                               : th * 16.0 / 9.0;
            tileW = std::clamp(tileW, 40.0, 112.0);
            p.save();
            p.setClipRect(content, Qt::IntersectClip);
            p.setRenderHint(QPainter::SmoothPixmapTransform, true);
            double firstTileX = content.left();
            if (!paintDirty_.isEmpty()) {
                const double visibleLeft =
                    std::max(content.left(), static_cast<double>(paintDirty_.left()) - tileW);
                const double tileIndex = std::ceil((visibleLeft - content.left()) / tileW);
                firstTileX = content.left() + std::max(0.0, tileIndex) * tileW;
            }
            for (double x = firstTileX; x < content.right(); x += tileW) {
                if (!paintDirty_.isEmpty() && x > static_cast<double>(paintDirty_.right()))
                    break;
                const QRectF target(x, content.top(), tileW, th);
                p.drawPixmap(target, *thumb, QRectF(thumb->rect()));
                QColor sep = ui::token("bg.window");
                sep.setAlpha(140);
                p.setPen(QPen(sep, 1.0));
                p.drawLine(QPointF(x, content.top()), QPointF(x, content.bottom()));
            }
            p.restore();
        } else {
            p.save();
            p.setClipRect(content, Qt::IntersectClip);
            const QColor cell = mixColor(body, ui::token("bg.window"), 0.24);
            p.fillRect(content, cell);
            if (kind == TimelinePanel::ClipKind::Generator) {
                QColor stripe = pale;
                stripe.setAlpha(30);
                p.setPen(QPen(stripe, 2.0));
                for (double x = content.left() - content.height(); x < content.right();
                     x += 14.0)
                    p.drawLine(QPointF(x, content.bottom()),
                               QPointF(x + content.height(), content.top()));
            } else if (kind == TimelinePanel::ClipKind::Midi) {
                QColor grid = ui::token("border");
                grid.setAlpha(85);
                p.setPen(QPen(grid, 1.0));
                const int rows = std::max(2, static_cast<int>(content.height() / 9.0));
                for (int r = 1; r < rows; ++r) {
                    const double y = content.top() + content.height() * r / rows;
                    p.drawLine(QPointF(content.left(), y), QPointF(content.right(), y));
                }
            }
            p.restore();
        }

        // 2) Audio waveform overlay when the clip actually has audio.
        const auto waveIt = owner_->waveforms_.find(clipId);
        if (waveIt != owner_->waveforms_.end() && !waveIt->second.empty()) {
            const auto& values = waveIt->second;
            const double mid = content.center().y();
            const double maxAmp = content.height() * 0.44;
            const int n = static_cast<int>(values.size());
            QPolygonF envelope;
            envelope.reserve(static_cast<int>(n * 2 + 2));
            envelope << QPointF(content.left(), mid);
            for (int i = 0; i < n; ++i) {
                const double x = content.left() + content.width() * (i + 0.5) / n;
                const double a = std::clamp(static_cast<double>(values[static_cast<size_t>(i)]),
                                            0.0, 1.0);
                envelope << QPointF(x, mid - a * maxAmp);
            }
            for (int i = n - 1; i >= 0; --i) {
                const double x = content.left() + content.width() * (i + 0.5) / n;
                const double a = std::clamp(static_cast<double>(values[static_cast<size_t>(i)]),
                                            0.0, 1.0);
                envelope << QPointF(x, mid + a * maxAmp);
            }
            envelope << QPointF(content.right(), mid);
            QColor wave = ui::token("text.primary");
            wave.setAlpha(125);
            p.save();
            p.setClipRect(content, Qt::IntersectClip);
            p.setPen(Qt::NoPen);
            p.setBrush(wave);
            p.drawPolygon(envelope);
            QColor midLine = ui::token("accent");
            midLine.setAlpha(135);
            p.setPen(QPen(midLine, 1.0));
            p.drawLine(QPointF(content.left(), mid), QPointF(content.right(), mid));
            p.restore();
        }

        // 3) MIDI overlay when the clip carries MIDI notes (actual note data).
        const auto midiIt = owner_->midiOverlays_.find(clipId);
        if (midiIt != owner_->midiOverlays_.end() && !midiIt->second.notes.empty()) {
            const auto& overlay = midiIt->second;
            const double lengthBeats =
                std::max(0.25, static_cast<double>(overlay.lengthBeats));
            int minPitch = 127, maxPitch = 0;
            for (const core::MidiClipNote& note : overlay.notes) {
                minPitch = std::min(minPitch, note.pitch);
                maxPitch = std::max(maxPitch, note.pitch);
            }
            const double span = std::max(12.0, static_cast<double>(maxPitch - minPitch + 1));
            const double rowH = content.height() / span;
            const double noteH = std::clamp(rowH, 2.0, 5.5);
            QColor noteFill = ui::token("accent");
            noteFill.setAlpha(230);
            QColor noteBorder = ui::token("bg.window");
            noteBorder.setAlpha(190);
            p.save();
            p.setClipRect(content, Qt::IntersectClip);
            p.setPen(QPen(noteBorder, 0.8));
            p.setBrush(noteFill);
            for (const core::MidiClipNote& note : overlay.notes) {
                const double x0 = content.left() +
                                  std::clamp(static_cast<double>(note.start) / lengthBeats, 0.0,
                                             1.0) *
                                      content.width();
                const double x1 = content.left() +
                                  std::clamp(static_cast<double>(note.start + note.length) /
                                                 lengthBeats,
                                             0.0, 1.0) *
                                      content.width();
                const double w = std::max(2.0, x1 - x0 - 1.0);
                double y = content.bottom() -
                           (static_cast<double>(note.pitch - minPitch) + 1.0) * rowH;
                y = std::clamp(y, content.top() + 0.5,
                               std::max(content.top() + 0.5, content.bottom() - noteH - 0.5));
                p.drawRoundedRect(QRectF(x0, y, w, noteH), 1.2, 1.2);
            }
            p.restore();
        }
    }

    void paintBlock(QPainter& p, const QFontMetrics& metrics, const QRectF& rawRect, int row,
                    uint64_t clipId, bool selected, bool loopBadge, const QString& label,
                    bool ghost) {
        const int w = width();
        if (rawRect.right() < owner_->gutterWidth() || rawRect.left() > w) return;
        if (!paintDirty_.isEmpty() && !rawRect.intersects(QRectF(paintDirty_))) return;
        QRectF rect = rawRect;
        const bool clippedLeft = rect.left() < owner_->gutterWidth();
        rect.setLeft(std::max(rect.left(), static_cast<double>(owner_->gutterWidth())));
        const QColor layer = layerColor(owner_->rows_[static_cast<size_t>(row)].color, row);
        const QColor body = mixColor(ui::token("bg.panel"), layer, ghost ? 0.22 : 0.30);
        const QColor strip = mixColor(ui::token("bg.panelHeader"), layer, 0.44);
        QPainterPath path;
        path.addRoundedRect(rect, 3.0, 3.0);
        if (ghost) {
            QColor wash = ui::token("accent");
            wash.setAlpha(55);
            p.fillPath(path, wash);
        } else {
            p.fillPath(path, body);
        }
        // Thumbnail + optional audio waveform / MIDI overlays clipped to the block.
        const QRectF content(rect.left(), rect.top() + kLabelStripHeight, rect.width(),
                             std::max(0.0, rect.height() - kLabelStripHeight));
        if (!ghost && content.height() > 2.0) {
            p.save();
            p.setClipPath(path);
            paintClipContent(p, content, layer, body, clipId, kindFor(clipId));
            p.restore();
        }
        // Label strip.
        p.save();
        p.setClipPath(path);
        if (!ghost) p.fillRect(QRectF(rect.left(), rect.top(), rect.width(), kLabelStripHeight), strip);
        p.restore();
        p.setBrush(Qt::NoBrush);
        if (ghost) {
            p.setPen(QPen(ui::token("accent"), 1.7, Qt::DashLine));
        } else if (selected) {
            p.setPen(QPen(ui::token("text.primary"), 2.0));
        } else {
            p.setPen(QPen(mixColor(ui::token("border"), layer, 0.45), 1.0));
        }
        p.drawPath(path);
        const QColor stripInk = inkFor(strip);
        if (selected && !ghost && rect.width() > 36.0) {
            // Trim / loop-extend grips like an NLE clip selection.
            p.setPen(Qt::NoPen);
            p.setBrush(ui::token("text.primary"));
            if (!clippedLeft)
                p.drawRoundedRect(QRectF(rect.left() + 2.0, rect.center().y() - 7.0, 3.0, 14.0),
                                  1.0, 1.0);
            if (rect.right() < w)
                p.drawRoundedRect(QRectF(rect.right() - 5.0, rect.center().y() - 7.0, 3.0, 14.0),
                                  1.0, 1.0);
        }
        if (label.isEmpty() || rect.width() < 18.0) return;
        double textRight = rect.width() - 6.0;
        if (loopBadge && rect.width() > 86.0) {
            const QRectF badge(rect.right() - 38.0, rect.top() + 2.0, 32.0, 14.0);
            p.setPen(Qt::NoPen);
            p.setBrush(mixColor(ui::token("bg.window"), layer, 0.2));
            p.drawRoundedRect(badge, 2.0, 2.0);
            p.setPen(ui::token("text.primary"));
            p.setFont(font7Bold_);
            p.drawText(badge, Qt::AlignCenter, QStringLiteral("LOOP"));
            p.setFont(font());
            textRight = badge.left() - rect.left() - 4.0;
        }
        p.setPen(stripInk);
        p.setFont(font8_);
        const QString elided =
            metrics.elidedText(label, Qt::ElideRight, std::max(8, static_cast<int>(textRight - 4.0)));
        const QRectF labelRect(rect.left() + 7.0, rect.top(),
                               std::max(4.0, rect.width() - 11.0), kLabelStripHeight);
        p.drawText(labelRect, Qt::AlignVCenter | Qt::AlignLeft, elided);
        p.setFont(font());
    }

    void paintEvent(QPaintEvent* event) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const int w = width();
        const int h = height();
        if (w <= 0 || h <= 0) return;
        paintDirty_ = event ? event->rect() : rect();
        const QRect dirty = paintDirty_;

        p.fillRect(rect(), ui::token("bg.panel"));
        p.fillRect(QRect(0, 0, w, owner_->rulerHeight()), ui::token("bg.panelHeader"));
        p.fillRect(QRect(0, owner_->rulerHeight(), owner_->gutterWidth(), h - owner_->rulerHeight()),
                   ui::token("bg.panelHeader"));

        // Alternating track bands.
        for (int r = 0; r < rowCount(); ++r) {
            if (r >= static_cast<int>(owner_->rows_.size())) break;
            const int y = owner_->rulerHeight() + r * owner_->rowHeight();
            const QRect band(owner_->gutterWidth(), y, w - owner_->gutterWidth(),
                             owner_->rowHeight());
            if (dirty.intersects(band))
                p.fillRect(band, r % 2 == 0 ? ui::token("bg.row") : ui::token("bg.rowAlt"));
        }

        // Loop region bar under the ruler plus subtle full-height tint.
        if (owner_->loop_.enabled && owner_->loop_.endTick > owner_->loop_.startTick) {
            const double x0 = tickToX(owner_->loop_.startTick);
            const double x1 = tickToX(owner_->loop_.endTick);
            QColor tint = ui::token("accent");
            tint.setAlpha(16);
            const double cx0 = std::max<double>(owner_->gutterWidth(), x0);
            const double cx1 = std::min<double>(w, x1);
            if (cx1 > cx0)
                p.fillRect(QRectF(cx0, owner_->rulerHeight(), cx1 - cx0, h - owner_->rulerHeight()), tint);
            p.setPen(Qt::NoPen);
            p.setBrush(ui::token("accent"));
            if (x1 > x0 && x1 > owner_->gutterWidth() && x0 < w) {
                const double bx0 = std::max<double>(owner_->gutterWidth(), x0);
                const double bx1 = std::min<double>(w, x1);
                p.drawRoundedRect(QRectF(bx0, owner_->rulerHeight() - 5.0, std::max(2.0, bx1 - bx0), 3.0),
                                  1.5, 1.5);
                if (x0 >= owner_->gutterWidth() - 4.0 && x0 <= w + 4.0)
                    p.drawRoundedRect(QRectF(x0 - 3.0, owner_->rulerHeight() - 7.0, 6.0, 7.0), 1.5, 1.5);
                if (x1 >= owner_->gutterWidth() - 4.0 && x1 <= w + 4.0)
                    p.drawRoundedRect(QRectF(x1 - 3.0, owner_->rulerHeight() - 7.0, 6.0, 7.0), 1.5, 1.5);
            }
        }

        // Ruler (bar + seconds, FilmCraft-style tick rhythm).
        int64_t step = kBarTicks;
        while (static_cast<double>(step) * owner_->pxPerTick_ < 72.0 && step < kBarTicks * 64)
            step *= 2;
        const int64_t maxTick = std::max<int64_t>(
            xToTick(w) + step, owner_->durationTicks() + kBarTicks);
        p.setFont(font8_);
        for (int64_t t = 0; t <= maxTick; t += step) {
            const double x = tickToX(t);
            if (x < owner_->gutterWidth() - 1.0) continue;
            if (x > w + 1.0) break;
            if (x < dirty.left() - 42.0 || x > dirty.right() + 2.0) continue;
            p.setPen(QPen(ui::token("border"), 1.0));
            p.drawLine(QPointF(x, owner_->rulerHeight() - 9.0), QPointF(x, owner_->rulerHeight()));
            QColor grid = ui::token("border");
            grid.setAlpha(85);
            p.setPen(QPen(grid, 1.0));
            p.drawLine(QPointF(x, owner_->rulerHeight()), QPointF(x, h));
            p.setPen(ui::token("text.dim"));
            p.drawText(QPointF(x + 5.0, 12.0), QString::number(static_cast<int>(t / kBarTicks) + 1));
        }
        const double bpm = owner_->bpm_ > 1.0f ? static_cast<double>(owner_->bpm_) : 120.0;
        const double ticksPerSecond = bpm / 60.0 * static_cast<double>(core::kTimelinePpq);
        double secStep = 1.0;
        while (secStep * ticksPerSecond * owner_->pxPerTick_ < 58.0 && secStep < 3600.0)
            secStep *= 2.0;
        const int64_t secTick =
            std::max<int64_t>(1, static_cast<int64_t>(std::llround(secStep * ticksPerSecond)));
        p.setFont(font7_);
        for (int64_t t = 0; t <= maxTick; t += secTick) {
            const double x = tickToX(t);
            if (x < owner_->gutterWidth() - 1.0) continue;
            if (x > w + 1.0) break;
            if (x < dirty.left() - 42.0 || x > dirty.right() + 2.0) continue;
            if (t % kBarTicks != 0) {
                p.setPen(QPen(ui::token("border.section"), 1.0));
                p.drawLine(QPointF(x, owner_->rulerHeight() - 4.0), QPointF(x, owner_->rulerHeight()));
            }
            p.setPen(ui::token("text.muted"));
            p.drawText(QPointF(x + 5.0, 24.0), secondsLabel(core::timelineTicksToSeconds(t, bpm)));
        }
        if (owner_->pxPerTick_ * kBeatTicks >= 9.0) {
            p.setPen(QPen(ui::token("border.section"), 1.0));
            for (int64_t t = 0; t <= maxTick; t += kBeatTicks) {
                if (t % kBarTicks == 0) continue;
                const double x = tickToX(t);
                if (x < owner_->gutterWidth() || x > w) continue;
                if (x < dirty.left() - 1.0 || x > dirty.right() + 1.0) continue;
                p.drawLine(QPointF(x, owner_->rulerHeight() - 4.0), QPointF(x, owner_->rulerHeight()));
            }
        }

        // Markers: colored pins on the ruler + hairline down the tracks.
        for (const core::TimelineMarker& marker : owner_->markers_) {
            const double x = tickToX(marker.tick);
            if (x < owner_->gutterWidth() || x > w) continue;
            if (x + 110.0 < dirty.left() || x - 10.0 > dirty.right()) continue;
            const QColor color = layerColor(marker.color, static_cast<int>(marker.id & 7));
            p.setPen(QPen(color, 1.0));
            QColor line = color;
            line.setAlpha(130);
            p.setPen(QPen(line, 1.0, Qt::DashLine));
            p.drawLine(QPointF(x, owner_->rulerHeight()), QPointF(x, h));
            p.setPen(Qt::NoPen);
            p.setBrush(color);
            QPolygonF pin;
            pin << QPointF(x - 5.0, 1.0) << QPointF(x + 5.0, 1.0) << QPointF(x + 5.0, 9.0)
                << QPointF(x, 14.0) << QPointF(x - 5.0, 9.0);
            p.drawPolygon(pin);
            if (!marker.name.empty()) {
                const QFontMetrics m(font());
                const QString name = QString::fromStdString(marker.name);
                const int labelW = std::min(96, m.horizontalAdvance(name));
                p.setPen(color);
                p.drawText(QPointF(x + 8.0, 11.0),
                           m.elidedText(name, Qt::ElideRight, labelW));
            }
        }

        // Header corner button: click to toggle multitrack <-> single Composition row.
        {
            const QRectF trackBtn(6.0, 4.0, owner_->gutterWidth() - 12.0,
                                  owner_->rulerHeight() - 8.0);
            QColor btnBg = owner_->tracksCollapsed_ ? ui::token("accent")
                                                    : ui::token("bg.panel");
            btnBg.setAlpha(owner_->tracksCollapsed_ ? 42 : 220);
            p.setPen(QPen(owner_->tracksCollapsed_ ? ui::token("accent") : ui::token("border"),
                          1.0));
            p.setBrush(btnBg);
            p.drawRoundedRect(trackBtn, 3.0, 3.0);
            p.setPen(owner_->tracksCollapsed_ ? ui::token("accent") : ui::token("text.primary"));
            p.setFont(font7Bold_);
            const QString trackLabel = owner_->tracksCollapsed_
                                           ? QStringLiteral("COMPOSITION  \u25B8")
                                           : QStringLiteral("TRACKS  \u25BE");
            p.drawText(trackBtn, Qt::AlignCenter, trackLabel);
        }

        // Track headers + row dividers.
        const QFontMetrics metrics(font());
        const int gutter = owner_->gutterWidth();
        for (int r = 0; r < rowCount(); ++r) {
            const int y = owner_->rulerHeight() + r * owner_->rowHeight();
            const QRect rowArea(gutter, y, std::max(0, w - gutter), owner_->rowHeight());
            const QRect gutterArea(0, y, gutter, owner_->rowHeight());
            const bool paintRowArea = dirty.intersects(rowArea);
            const bool paintGutter = dirty.intersects(gutterArea);
            if (owner_->tracksCollapsed_) {
                if (paintRowArea && r == owner_->selectedRow_) {
                    QColor sel = ui::token("accent");
                    sel.setAlpha(16);
                    p.fillRect(rowArea, sel);
                }
                if (paintGutter && r == owner_->selectedRow_) {
                    QColor edge = ui::token("accent");
                    edge.setAlpha(170);
                    p.fillRect(QRect(0, y, 2, owner_->rowHeight()), edge);
                }
                if (paintRowArea || paintGutter) {
                    p.setPen(QPen(ui::token("border"), 1.0));
                    p.drawLine(QPointF(0, y + owner_->rowHeight()),
                               QPointF(w, y + owner_->rowHeight()));
                }
                if (paintGutter) {
                    p.setPen(Qt::NoPen);
                    p.setBrush(ui::token("accent"));
                    p.drawRoundedRect(
                        QRectF(9.0, y + 10.0, 4.0, std::max(6.0, owner_->rowHeight() - 20.0)),
                        2.0, 2.0);
                    p.setPen(ui::token("text.primary"));
                    p.setFont(font8Bold_);
                    const QString name =
                        metrics.elidedText(QStringLiteral("Composition"), Qt::ElideRight,
                                           gutter - 58);
                    p.drawText(QRect(21, y + 4, gutter - 58, owner_->rowHeight() - 8),
                               Qt::AlignVCenter | Qt::AlignLeft, name);
                    const QRectF badge(gutter - 30.0,
                                       y + (owner_->rowHeight() - 16.0) / 2.0, 20.0, 16.0);
                    p.setPen(QPen(ui::token("border"), 1.0));
                    p.setBrush(ui::token("bg.panel"));
                    p.drawRoundedRect(badge, 3.0, 3.0);
                    p.setPen(ui::token("text.muted"));
                    p.setFont(font7Bold_);
                    p.drawText(badge, Qt::AlignCenter, QStringLiteral("ALL"));
                    p.setFont(font());
                }
                continue;
            }
            if (r >= static_cast<int>(owner_->rows_.size())) break;
            const TimelinePanel::LayerRow& row = owner_->rows_[static_cast<size_t>(r)];
            if (paintRowArea && r == owner_->selectedRow_) {
                QColor sel = ui::token("accent");
                sel.setAlpha(16);
                p.fillRect(rowArea, sel);
            }
            if (paintGutter && r == owner_->selectedRow_) {
                QColor edge = ui::token("accent");
                edge.setAlpha(170);
                p.fillRect(QRect(0, y, 2, owner_->rowHeight()), edge);
            }
            if (paintRowArea || paintGutter) {
                p.setPen(QPen(ui::token("border"), 1.0));
                p.drawLine(QPointF(0, y + owner_->rowHeight()),
                           QPointF(w, y + owner_->rowHeight()));
            }
            if (paintGutter) {
                p.setPen(Qt::NoPen);
                p.setBrush(layerColor(row.color, r));
                p.drawRoundedRect(
                    QRectF(9.0, y + 11.0, 4.0, owner_->rowHeight() - 22.0), 2.0, 2.0);
                p.setPen(ui::token("text.primary"));
                p.setFont(font8Bold_);
                const QString name = metrics.elidedText(QString::fromStdString(row.name),
                                                        Qt::ElideRight, gutter - 58);
                p.drawText(QRect(21, y + 5, gutter - 58, owner_->rowHeight() - 10),
                           Qt::AlignVCenter | Qt::AlignLeft, name);
                // AV pill badge
                const QRectF badge(gutter - 30.0,
                                   y + (owner_->rowHeight() - 16.0) / 2.0, 20.0, 16.0);
                p.setPen(QPen(ui::token("border"), 1.0));
                p.setBrush(ui::token("bg.panel"));
                p.drawRoundedRect(badge, 3.0, 3.0);
                p.setPen(ui::token("text.muted"));
                p.setFont(font7Bold_);
                p.drawText(badge, Qt::AlignCenter, QStringLiteral("AV"));
                p.setFont(font());
            }
        }
        p.setPen(QPen(ui::token("border"), 1.0));
        p.drawLine(QPointF(0, owner_->rulerHeight()), QPointF(w, owner_->rulerHeight()));
        p.drawLine(QPointF(owner_->gutterWidth(), 0), QPointF(owner_->gutterWidth(), h));

        // Placements.
        for (const core::Placement& placement : owner_->placements_) {
            if (owner_->dragActive_ && previewFor(placement.id)) continue;
            const int row = displayRowForLayer(placement.layerId);
            if (row < 0) continue;
            const QRectF rect = blockRect(row, placement.startTick, placement.lengthTicks);
            if (!rect.intersects(QRectF(dirty))) continue;
            QString label = QString::fromStdString(placement.label);
            if (label.isEmpty()) {
                const auto it = owner_->clipNames_.find(placement.clipId);
                label = it != owner_->clipNames_.end()
                            ? QString::fromStdString(it->second)
                            : QStringLiteral("Clip %1").arg(placement.clipId);
            }
            paintBlock(p, metrics, rect, row, placement.clipId,
                       owner_->isSelected(placement.id), placement.loop, label, false);
        }
        for (const auto& preview : owner_->previewBlocks_) {
            const int row = displayRowForLayer(preview.layerId);
            if (row < 0) continue;
            const core::Placement* p0 = owner_->findPlacement(preview.id);
            QString label = p0 ? QString::fromStdString(p0->label) : QString();
            if (label.isEmpty() && p0) {
                const auto it = owner_->clipNames_.find(p0->clipId);
                label =
                    it != owner_->clipNames_.end() ? QString::fromStdString(it->second) : QString();
            }
            const QRectF rect = blockRect(row, preview.startTick, preview.lengthTicks);
            if (!rect.intersects(QRectF(dirty))) continue;
            paintBlock(p, metrics, rect, row, p0 ? p0->clipId : 0, true, p0 && p0->loop, label,
                       true);
        }

        // Snap guide while dragging (start of the primary preview edge).
        if (owner_->dragActive_ && !owner_->previewBlocks_.empty()) {
            int64_t guideTick = owner_->previewBlocks_.front().startTick;
            for (const auto& preview : owner_->previewBlocks_)
                guideTick = std::min(guideTick, preview.startTick);
            const double gx = tickToX(guideTick);
            if (gx >= owner_->gutterWidth() && gx <= w) {
                QColor guide = ui::token("accent");
                guide.setAlpha(190);
                p.setPen(QPen(guide, 1.0, Qt::DashLine));
                p.drawLine(QPointF(gx, owner_->rulerHeight()), QPointF(gx, h));
            }
        }

        // Empty state.
        if (owner_->placements_.empty() && !owner_->dragActive_) {
            const int bodyH = std::max(owner_->rowHeight(), h - owner_->rulerHeight());
            const double cardW = std::min(460.0, std::max(220.0, w - owner_->gutterWidth() - 48.0));
            const double cardH = 72.0;
            const QRectF card(owner_->gutterWidth() + (w - owner_->gutterWidth() - cardW) / 2.0,
                              owner_->rulerHeight() + (bodyH - cardH) / 2.0, cardW, cardH);
            QColor hintBorder = ui::token("border");
            p.setPen(QPen(hintBorder, 1.0, Qt::DashLine));
            p.setBrush(mixColor(ui::token("bg.panel"), ui::token("bg.panelHeader"), 0.5));
            p.drawRoundedRect(card, 5.0, 5.0);
            p.setPen(ui::token("text.primary"));
            p.setFont(font10Bold_);
            p.drawText(card.adjusted(10, 8, -10, -34), Qt::AlignHCenter | Qt::AlignVCenter,
                       QStringLiteral("Timeline kosong"));
            p.setPen(ui::token("text.muted"));
            p.setFont(font8_);
            p.drawText(card.adjusted(12, 34, -12, -8), Qt::AlignHCenter | Qt::AlignVCenter,
                       QStringLiteral("Drag clip dari Session ke track, atau klik Add at Playhead"));
            p.setFont(font());
        }

        // External Session drop preview.
        if (dragRow_ >= 0) {
            QColor accent = ui::token("accent");
            accent.setAlpha(42);
            p.fillRect(QRectF(owner_->gutterWidth(), owner_->rulerHeight() + dragRow_ * owner_->rowHeight(),
                              w - owner_->gutterWidth(), owner_->rowHeight()),
                       accent);
            const double x = tickToX(dragTick_);
            p.setPen(QPen(ui::token("accent"), 2.0));
            p.drawLine(QPointF(x, owner_->rulerHeight()), QPointF(x, h));
        }

        // Playhead: accent line + FilmCraft-style pentagon handle in the ruler.
        const double px = tickToX(owner_->playheadTick_);
        if (px >= owner_->gutterWidth() - 0.5 && px <= w + 0.5) {
            const QColor accent = ui::token("accent");
            QColor glow = accent;
            glow.setAlpha(24);
            p.fillRect(QRectF(px - 4.0, owner_->rulerHeight(), 8.0, h - owner_->rulerHeight()), glow);
            p.setPen(QPen(accent, 1.6));
            p.drawLine(QPointF(px, 0), QPointF(px, h));
            p.setPen(Qt::NoPen);
            p.setBrush(accent);
            QPolygonF handle;
            handle << QPointF(px - 6.0, 0.0) << QPointF(px + 6.0, 0.0)
                   << QPointF(px + 6.0, 13.0) << QPointF(px, 20.0)
                   << QPointF(px - 6.0, 13.0);
            p.drawPolygon(handle);
        }
        p.setPen(QPen(ui::token("border"), 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawRect(rect().adjusted(0, 0, -1, -1));
    }

    void resizeEvent(QResizeEvent* event) override {
        QWidget::resizeEvent(event);
        owner_->updateScrollRange();
    }

    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() != Qt::LeftButton) return;
        setFocus(Qt::MouseFocusReason);
        const QPointF pos = event->position();
        if (pos.y() < owner_->rulerHeight()) {
            if (pos.x() < owner_->gutterWidth()) {
                // "TRACKS / COMPOSITION" corner button collapses/expands all tracks.
                owner_->setTracksCollapsed(!owner_->tracksCollapsed_);
                event->accept();
                return;
            }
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
            const bool ctrl = event->modifiers() & (Qt::ControlModifier | Qt::MetaModifier);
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
            dragKind_ =
                edge < 0 ? DragKind::TrimStart : edge > 0 ? DragKind::TrimEnd : DragKind::Move;
            dragPrimary_ = hit;
            pressTickRaw_ = xToTick(pos.x());
            dragDelta_ = 0;
            dragRowDelta_ = 0;
            dragTargetTick_ =
                dragKind_ == DragKind::TrimStart ? placement->startTick : placement->endTick();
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
            const int64_t tick = snapTick(xToTick(std::max<double>(pos.x(), owner_->gutterWidth())));
            if (loopDragEdge_ == 1) {
                owner_->loop_.startTick =
                    std::clamp<int64_t>(tick, 0,
                                        std::max<int64_t>(0, owner_->loop_.endTick - step));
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
            const double x = std::max<double>(pos.x(), owner_->gutterWidth());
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
                int64_t delta =
                    owner_->snapValue(primary->startTick + rawDelta) - primary->startTick;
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
                // Clips are locked to their source layer: Timeline move is horizontal-only.
                int rowDelta = 0;
                (void)minRow;
                (void)maxRow;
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
            const int64_t tick = snapTick(xToTick(std::max<double>(pos.x(), owner_->gutterWidth())));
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
        if (pos.y() < owner_->rulerHeight()) return;
        const int row = yToRow(pos.y());
        if (row < 0) return;
        if (placementAt(pos, nullptr) != 0) return;
        const int64_t tick = snapTick(xToTick(pos.x()));
        owner_->selectedRow_ = row;
        owner_->addAtFromCanvas(row, tick);
    }

    void contextMenuEvent(QContextMenuEvent* event) override {
        const QPointF pos = event->pos();
        const int row = yToRow(pos.y());
        int edge = 0;
        const uint64_t hit = row >= 0 ? placementAt(pos, &edge) : 0;
        QMenu menu(this);
        if (hit != 0) {
            if (!owner_->isSelected(hit)) owner_->selectOnlyPlacement(hit, row);
            const core::Placement* placement = owner_->findPlacement(hit);
            QAction* splitAtPlayhead = menu.addAction(QStringLiteral("Split at Playhead"));
            splitAtPlayhead->setEnabled(placement && owner_->playheadTick_ > placement->startTick &&
                                        owner_->playheadTick_ < placement->endTick());
            QAction* duplicate = menu.addAction(QStringLiteral("Duplicate"));
            QAction* remove = menu.addAction(QStringLiteral("Delete"));
            menu.addSeparator();
            QAction* marker = menu.addAction(QStringLiteral("Add Marker at Playhead"));
            QAction* chosen = menu.exec(event->globalPos());
            if (!chosen) return;
            if (chosen == splitAtPlayhead) {
                owner_->splitSelectedAtPlayhead();
            } else if (chosen == duplicate) {
                owner_->duplicateSelected();
            } else if (chosen == remove) {
                owner_->deleteSelected();
            } else if (chosen == marker) {
                owner_->addMarker();
            }
            event->accept();
            return;
        }
        QAction* marker = menu.addAction(QStringLiteral("Add Marker at Playhead"));
        QAction* loop = menu.addAction(owner_->loop_.enabled
                                           ? QStringLiteral("Disable Loop Region")
                                           : QStringLiteral("Enable Loop Region at Playhead"));
        QAction* chosen = menu.exec(event->globalPos());
        if (!chosen) return;
        if (chosen == marker) owner_->addMarker();
        else if (chosen == loop) owner_->toggleLoop();
        event->accept();
    }

    void keyPressEvent(QKeyEvent* event) override { owner_->handleKey(event); }

    void wheelEvent(QWheelEvent* event) override {
        const double steps = static_cast<double>(event->angleDelta().y()) / 120.0;
        if (steps == 0.0) return;
        if (event->modifiers() & Qt::ShiftModifier) {
            owner_->setScrollPx(owner_->scrollPx_ - steps * 120.0);
            event->accept();
            return;
        }
        const double x = std::max<double>(event->position().x(), owner_->gutterWidth());
        const int64_t anchor = xToTick(x);
        owner_->setZoomAt(owner_->pxPerTick_ * std::pow(1.18, steps), anchor, x);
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
        dragTick_ = snapTick(xToTick(std::max<double>(pos.x(), owner_->gutterWidth())));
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
        const int64_t tick =
            snapTick(xToTick(std::max<double>(event->position().x(), owner_->gutterWidth())));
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
    int64_t pressTickRaw_ = 0;
    std::vector<core::Placement> dragOriginals_;
    int64_t dragDelta_ = 0;
    int dragRowDelta_ = 0;
    int64_t dragTargetTick_ = 0;
    int loopDragEdge_ = 0;
    QFont font7_;
    QFont font7Bold_;
    QFont font8_;
    QFont font8Bold_;
    QFont font10Bold_;
    QRect paintDirty_;
};

TimelinePanel::TimelinePanel(QWidget* parent) : QWidget(parent) {
    setFocusPolicy(Qt::StrongFocus);
    ui::applyStoredStyle(this, QStringLiteral("TimelinePanel{background:#0C0E11;}"));
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(8, 5, 8, 6);
    root->setSpacing(4);

    auto makeButton = [this](const QString& text, const QString& tip, bool checkable = false) {
        auto* button = new QPushButton(text, this);
        button->setCheckable(checkable);
        button->setFixedHeight(22);
        button->setFocusPolicy(Qt::NoFocus);
        button->setCursor(Qt::PointingHandCursor);
        button->setToolTip(tip);
        ui::applyStoredStyle(button, compactButtonStyle());
        return button;
    };

    // Header row: FilmCraft-style timecode + compact status.
    headerRowWidget_ = new QWidget(this);
    auto* header = new QHBoxLayout(headerRowWidget_);
    header->setContentsMargins(0, 0, 0, 0);
    header->setSpacing(8);
    timecodeLabel_ = new QLabel(QStringLiteral("00:00:00:00"), this);
    timecodeLabel_->setObjectName(QStringLiteral("timelineTimecode"));
    QFont tcFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    tcFont.setPixelSize(17);
    tcFont.setBold(true);
    timecodeLabel_->setFont(tcFont);
    ui::applyStoredStyle(timecodeLabel_, QStringLiteral("color:#80FFD2;letter-spacing:0.5px;"));
    caption_ = new QLabel(this);
    caption_->setWordWrap(false);
    caption_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    caption_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    ui::applyStoredStyle(caption_, QStringLiteral("color:#8E8E93;font-size:10px;"));
    header->addWidget(timecodeLabel_);
    header->addWidget(caption_, 1);
    root->addWidget(headerRowWidget_);

    // Multi-timeline page strip (tab-like buttons generated from Composition pages).
    pageBarWidget_ = new QWidget(this);
    pageBar_ = new QHBoxLayout(pageBarWidget_);
    pageBar_->setContentsMargins(0, 0, 0, 0);
    pageBar_->setSpacing(4);
    root->addWidget(pageBarWidget_);

    // Tool row: transport, tools, edit actions, zoom, add.
    toolBarWidget_ = new QWidget(this);
    auto* bar = new QHBoxLayout(toolBarWidget_);
    bar->setContentsMargins(0, 0, 0, 0);
    bar->setSpacing(4);
    playButton_ = new QPushButton(QStringLiteral("Play"), this);
    playButton_->setObjectName(QStringLiteral("timelinePlayStop"));
    playButton_->setFixedHeight(22);
    playButton_->setMinimumWidth(48);
    playButton_->setFocusPolicy(Qt::NoFocus);
    playButton_->setCursor(Qt::PointingHandCursor);
    playButton_->setToolTip(QStringLiteral("Play/Stop Timeline (Space)"));
    ui::applyStoredStyle(playButton_, primaryButtonStyle());
    armButton_ = makeButton(QStringLiteral("Arm"),
                            QStringLiteral("Timeline Armed: Session trigger butuh Alt+klik untuk Override"),
                            true);
    armButton_->setObjectName(QStringLiteral("timelineArm"));
    selectButton_ = makeButton(QStringLiteral("Select"), QStringLiteral("Selection tool (V)"), true);
    selectButton_->setObjectName(QStringLiteral("timelineSelectTool"));
    selectButton_->setChecked(true);
    razorButton_ = makeButton(QStringLiteral("Razor"), QStringLiteral("Razor: klik blok untuk split (C)"), true);
    razorButton_->setObjectName(QStringLiteral("timelineRazor"));
    snapButton_ = makeButton(QStringLiteral("Snap"), QStringLiteral("Snap ke beat (S)"), true);
    snapButton_->setObjectName(QStringLiteral("timelineSnap"));
    snapButton_->setChecked(true);
    loopButton_ = makeButton(QStringLiteral("Loop"), QStringLiteral("Toggle loop region di playhead (L); tarik handle di ruler"), true);
    loopButton_->setObjectName(QStringLiteral("timelineLoop"));
    auto* marker = makeButton(QStringLiteral("Marker"), QStringLiteral("Tambah marker di playhead (M)"));
    marker->setObjectName(QStringLiteral("timelineMarker"));
    auto* split = makeButton(QStringLiteral("Split"), QStringLiteral("Split placement terpilih di playhead (Ctrl+K)"));
    split->setObjectName(QStringLiteral("timelineSplit"));
    auto* dup = makeButton(QStringLiteral("Dup"), QStringLiteral("Duplicate placement terpilih (Ctrl+D)"));
    dup->setObjectName(QStringLiteral("timelineDuplicate"));
    auto* del = makeButton(QStringLiteral("Del"), QStringLiteral("Hapus placement terpilih tanpa ripple (Del)"));
    del->setObjectName(QStringLiteral("timelineDelete"));
    auto* zoomOut = makeButton(QStringLiteral("−"), QStringLiteral("Zoom out timeline (−)"));
    zoomOut->setFixedWidth(24);
    auto* zoomIn = makeButton(QStringLiteral("+"), QStringLiteral("Zoom in timeline (+)"));
    zoomIn->setFixedWidth(24);
    auto* fit = makeButton(QStringLiteral("Fit"), QStringLiteral("Zoom timeline agar seluruh durasi terlihat (F)"));
    auto* add = makeButton(QStringLiteral("Add at Playhead"), QStringLiteral("Tambahkan clip Session yang sedang dipilih ke track terpilih di posisi playhead"));
    add->setObjectName(QStringLiteral("timelineAddAtPlayhead"));

    bar->addWidget(playButton_);
    bar->addWidget(armButton_);
    bar->addSpacing(3);
    bar->addWidget(selectButton_);
    bar->addWidget(razorButton_);
    bar->addWidget(snapButton_);
    bar->addWidget(loopButton_);
    bar->addSpacing(3);
    bar->addWidget(marker);
    bar->addWidget(split);
    bar->addWidget(dup);
    bar->addWidget(del);
    bar->addSpacing(3);
    bar->addWidget(zoomOut);
    bar->addWidget(zoomIn);
    bar->addWidget(fit);
    bar->addStretch(1);
    bar->addWidget(add);
    densityButton_ = makeButton(QStringLiteral("Rows 50"),
                                QStringLiteral("Kepadatan track Timeline: Normal 50px / Compact 36px / Slim 28px"));
    densityButton_->setObjectName(QStringLiteral("timelineTrackDensity"));
    densityButton_->setFixedWidth(58);
    collapseButton_ = makeButton(QStringLiteral("\u25BE"),
                                 QStringLiteral("Collapse header Timeline (sembunyikan timecode & tab page)"));
    collapseButton_->setObjectName(QStringLiteral("timelineHeaderCollapse"));
    collapseButton_->setFixedWidth(24);
    bar->addWidget(densityButton_);
    bar->addWidget(collapseButton_);
    root->addWidget(toolBarWidget_);

    canvas_ = new TimelineCanvas(this);
    root->addWidget(canvas_, 1);

    hScroll_ = new QScrollBar(Qt::Horizontal, this);
    hScroll_->setFixedHeight(10);
    hScroll_->setFocusPolicy(Qt::NoFocus);
    ui::applyStoredStyle(hScroll_, QStringLiteral(
        "QScrollBar:horizontal{height:10px;background:#101215;margin:0;border:none;}"
        "QScrollBar::handle:horizontal{background:#2C3138;border-radius:3px;min-width:24px;}"
        "QScrollBar::handle:horizontal:hover{background:#4A5563;}"
        "QScrollBar::add-line:horizontal,QScrollBar::sub-line:horizontal{width:0;height:0;}"
        "QScrollBar::add-page:horizontal,QScrollBar::sub-page:horizontal{background:none;}"));
    root->addWidget(hScroll_);

    connect(playButton_, &QPushButton::clicked, this, [this] {
        if (onToggleTransport) onToggleTransport();
    });
    connect(armButton_, &QPushButton::clicked, this, [this] {
        if (onToggleArm) onToggleArm();
        else updateToolButtons();
    });
    connect(selectButton_, &QPushButton::clicked, this, [this] { setRazor(false); });
    connect(razorButton_, &QPushButton::clicked, this, [this] { setRazor(true); });
    connect(snapButton_, &QPushButton::clicked, this, [this] {
        snapEnabled_ = snapButton_->isChecked();
        updateToolButtons();
        refreshCaption();
        if (canvas_) canvas_->update();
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
        if (!onAddAtPlayhead) return;
        const int layerRow =
            selectedRow_ >= 0 && selectedRow_ < static_cast<int>(rows_.size())
                ? rows_[static_cast<size_t>(selectedRow_)].layerIndex
                : selectedRow_;
        onAddAtPlayhead(layerRow, playheadTick_);
    });
    connect(densityButton_, &QPushButton::clicked, this, [this] { cycleTrackDensity(); });
    connect(collapseButton_, &QPushButton::clicked, this,
            [this] { setHeaderCollapsed(!headerCollapsed_); });
    connect(hScroll_, &QScrollBar::valueChanged, this, [this](int value) {
        const double next = static_cast<double>(value);
        if (std::fabs(next - scrollPx_) < 0.5) return;
        scrollPx_ = next;
        if (canvas_) canvas_->update();
    });
    waveformTimer_ = new QTimer(this);
    waveformTimer_->setInterval(180);
    connect(waveformTimer_, &QTimer::timeout, this, [this] { pollWaveforms(); });
    setContextMenuPolicy(Qt::NoContextMenu);
    {
        QSettings settings(QString::fromStdString(
                               (std::filesystem::path(rona::Paths::settingsDir().toStdString()) /
                                "layout.ini")
                                   .string()),
                           QSettings::IniFormat);
        // Default: compact tracks + collapsed header so the Timeline dock stays usable
        // inside the default 240px height without stealing workspace from the grid.
        const int density = std::clamp(
            settings.value(QStringLiteral("timeline/trackDensity"), 1).toInt(), 0, 2);
        trackDensity_ = static_cast<TrackDensity>(density);
        headerCollapsed_ =
            settings.value(QStringLiteral("timeline/headerCollapsed"), true).toBool();
        tracksCollapsed_ =
            settings.value(QStringLiteral("timeline/tracksCollapsed"), false).toBool();
    }
    updatePlayButton();
    updateToolButtons();
    applyTrackDensity();
    applyHeaderCollapsed();
    applyTracksCollapsed();
    refreshCaption();
}

int TimelinePanel::rowHeight() const {
    switch (trackDensity_) {
        case TrackDensity::Compact: return 36;
        case TrackDensity::Slim: return 28;
        case TrackDensity::Normal:
        default: return kRowHeight;
    }
}

int TimelinePanel::gutterWidth() const {
    switch (trackDensity_) {
        case TrackDensity::Compact: return 132;
        case TrackDensity::Slim: return 112;
        case TrackDensity::Normal:
        default: return kGutterWidth;
    }
}

int TimelinePanel::rulerHeight() const {
    switch (trackDensity_) {
        case TrackDensity::Compact: return 26;
        case TrackDensity::Slim: return 22;
        case TrackDensity::Normal:
        default: return kRulerHeight;
    }
}

void TimelinePanel::applyTrackDensity() {
    if (densityButton_) {
        const int px = rowHeight();
        densityButton_->setText(QStringLiteral("Rows %1").arg(px));
        densityButton_->setToolTip(
            QStringLiteral("Kepadatan track Timeline: Normal 50px / Compact 36px / Slim 28px (sekarang %1px)")
                .arg(px));
    }
    if (canvas_) canvas_->setMinimumHeight(std::max(48, rowHeight() + 28));
    updateScrollRange();
    if (canvas_) canvas_->update();
    refreshCaption();
}

void TimelinePanel::setTrackDensity(TrackDensity density) {
    if (trackDensity_ == density) return;
    trackDensity_ = density;
    QSettings settings(QString::fromStdString(
                           (std::filesystem::path(rona::Paths::settingsDir().toStdString()) / "layout.ini")
                               .string()),
                       QSettings::IniFormat);
    settings.setValue(QStringLiteral("timeline/trackDensity"),
                      static_cast<int>(trackDensity_));
    applyTrackDensity();
}

void TimelinePanel::cycleTrackDensity() {
    switch (trackDensity_) {
        case TrackDensity::Normal: setTrackDensity(TrackDensity::Compact); break;
        case TrackDensity::Compact: setTrackDensity(TrackDensity::Slim); break;
        case TrackDensity::Slim: setTrackDensity(TrackDensity::Normal); break;
    }
}

void TimelinePanel::applyHeaderCollapsed() {
    if (headerRowWidget_) headerRowWidget_->setVisible(!headerCollapsed_);
    if (pageBarWidget_)
        pageBarWidget_->setVisible(!headerCollapsed_ && pages_.size() > 1);
    if (collapseButton_) {
        collapseButton_->setText(headerCollapsed_ ? QStringLiteral("\u25B8")
                                                  : QStringLiteral("\u25BE"));
        collapseButton_->setToolTip(
            headerCollapsed_
                ? QStringLiteral("Expand header Timeline (timecode & tab page)")
                : QStringLiteral("Collapse header Timeline (sembunyikan timecode & tab page)"));
    }
    if (layout()) layout()->activate();
}

void TimelinePanel::applyTracksCollapsed() {
    if (tracksCollapsed_) {
        if (selectedRow_ >= 0 && selectedRow_ < static_cast<int>(rows_.size()))
            selectedLayerHint_ = rows_[static_cast<size_t>(selectedRow_)].layerIndex;
        selectedRow_ = 0;
    } else {
        int restoredRow = -1;
        for (int r = 0; r < static_cast<int>(rows_.size()); ++r) {
            if (rows_[static_cast<size_t>(r)].layerIndex == selectedLayerHint_) {
                restoredRow = r;
                break;
            }
        }
        selectedRow_ = restoredRow >= 0
                           ? restoredRow
                           : std::clamp(selectedRow_, 0,
                                        std::max(0, static_cast<int>(rows_.size()) - 1));
    }
    if (canvas_) {
        canvas_->setMinimumHeight(std::max(48, rowHeight() + 28));
        canvas_->update();
    }
    updateScrollRange();
    refreshCaption();
}

void TimelinePanel::setTracksCollapsed(bool collapsed) {
    if (tracksCollapsed_ == collapsed) return;
    tracksCollapsed_ = collapsed;
    QSettings settings(QString::fromStdString(
                           (std::filesystem::path(rona::Paths::settingsDir().toStdString()) /
                            "layout.ini")
                               .string()),
                       QSettings::IniFormat);
    settings.setValue(QStringLiteral("timeline/tracksCollapsed"), tracksCollapsed_);
    applyTracksCollapsed();
}

void TimelinePanel::setHeaderCollapsed(bool collapsed) {
    if (headerCollapsed_ == collapsed) return;
    headerCollapsed_ = collapsed;
    QSettings settings(QString::fromStdString(
                           (std::filesystem::path(rona::Paths::settingsDir().toStdString()) / "layout.ini")
                               .string()),
                       QSettings::IniFormat);
    settings.setValue(QStringLiteral("timeline/headerCollapsed"), headerCollapsed_);
    applyHeaderCollapsed();
}

void TimelinePanel::keyPressEvent(QKeyEvent* event) { handleKey(event); }

void TimelinePanel::handleKey(QKeyEvent* event) {
    if (!event) return;
    const bool ctrl = event->modifiers() & (Qt::ControlModifier | Qt::MetaModifier);
    const bool shift = event->modifiers() & Qt::ShiftModifier;
    if (ctrl && event->key() == Qt::Key_PageUp) {
        if (onPageSwitchDelta) onPageSwitchDelta(-1);
        event->accept();
        return;
    }
    if (ctrl && event->key() == Qt::Key_PageDown) {
        if (onPageSwitchDelta) onPageSwitchDelta(1);
        event->accept();
        return;
    }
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
        case Qt::Key_V:
            if (!ctrl) {
                setRazor(false);
                event->accept();
                return;
            }
            break;
        case Qt::Key_C:
            if (!ctrl) {
                setRazor(true);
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

void TimelinePanel::setArmed(bool armed) {
    if (armed_ == armed) return;
    armed_ = armed;
    updateToolButtons();
    refreshCaption();
}

void TimelinePanel::updatePlayButton() {
    if (!playButton_) return;
    playButton_->setText(playing_ ? QStringLiteral("Stop") : QStringLiteral("Play"));
    playButton_->setToolTip(playing_ ? QStringLiteral("Stop Timeline (Space)")
                                     : QStringLiteral("Play Timeline (Space)"));
}

void TimelinePanel::updateToolButtons() {
    if (armButton_) {
        const QSignalBlocker block(armButton_);
        armButton_->setChecked(armed_);
        armButton_->setToolTip(
            armed_ ? QStringLiteral("Timeline Armed — klik untuk Session Live")
                   : QStringLiteral("Timeline Armed: Session trigger butuh Alt+klik untuk Override"));
    }
    if (selectButton_) {
        const QSignalBlocker block(selectButton_);
        selectButton_->setChecked(!razorMode_);
    }
    if (razorButton_) {
        const QSignalBlocker block(razorButton_);
        razorButton_->setChecked(razorMode_);
    }
    if (snapButton_) {
        const QSignalBlocker block(snapButton_);
        snapButton_->setChecked(snapEnabled_);
        snapButton_->setToolTip(snapEnabled_ ? QStringLiteral("Snap aktif — klik/S untuk off")
                                            : QStringLiteral("Snap off — klik/S untuk on"));
    }
    if (loopButton_) {
        const QSignalBlocker block(loopButton_);
        loopButton_->setChecked(loop_.enabled);
        loopButton_->setToolTip(loop_.enabled
                                    ? QStringLiteral("Loop region aktif — klik/L untuk off")
                                    : QStringLiteral("Aktifkan loop region di playhead (L)"));
    }
}

void TimelinePanel::setClipThumbnails(const std::map<uint64_t, QPixmap>& thumbnails) {
    thumbnails_ = thumbnails;
    if (canvas_) canvas_->update();
}

void TimelinePanel::updateClipThumbnail(uint64_t clipId, const QPixmap& pixmap) {
    if (clipId == 0 || pixmap.isNull()) return;
    thumbnails_[clipId] = pixmap;
    if (canvas_) canvas_->update();
}

void TimelinePanel::pollWaveforms() {
    bool pending = false;
    bool changed = false;
    for (const auto& [clipId, path] : audioPaths_) {
        if (waveforms_.count(clipId)) continue;
        int& attempts = waveformAttempts_[clipId];
        if (attempts >= 80) continue;
        ++attempts;
        pending = true;
        std::vector<float> peaks =
            render::AudioEngine::instance().waveformPeaks(path, 160);
        if (!peaks.empty()) {
            waveforms_[clipId] = std::move(peaks);
            changed = true;
        }
    }
    if (changed && canvas_) canvas_->update();
    if (waveformTimer_) {
        bool stillPending = false;
        for (const auto& [clipId, path] : audioPaths_) {
            (void)path;
            if (waveforms_.count(clipId)) continue;
            const auto it = waveformAttempts_.find(clipId);
            if (it != waveformAttempts_.end() && it->second >= 80) continue;
            stillPending = true;
            break;
        }
        if (stillPending && !waveformTimer_->isActive()) waveformTimer_->start();
        else if (!stillPending) waveformTimer_->stop();
    }
}

void TimelinePanel::setComposition(const core::Composition& composition) {
    int previousLayerIndex =
        (selectedRow_ >= 0 && selectedRow_ < static_cast<int>(rows_.size()))
            ? rows_[static_cast<size_t>(selectedRow_)].layerIndex
            : selectedLayerHint_;
    rows_.clear();
    // Track order is bottom-to-top like a DAW timeline: Layer 1 (composition.layers[0])
    // sits at the bottom row, higher layers stack above it.
    for (int i = static_cast<int>(composition.layers.size()) - 1; i >= 0; --i) {
        const core::Layer& layer = composition.layers[static_cast<size_t>(i)];
        LayerRow row;
        row.id = layer.id;
        row.layerIndex = i;
        row.name = layer.name.empty() ? "Layer " + std::to_string(i + 1) : layer.name;
        row.color = layer.color;
        rows_.push_back(std::move(row));
    }
    placements_ = composition.timeline.placements;
    markers_ = composition.timeline.markers;
    loop_ = composition.timeline.loop;
    bpm_ = composition.bpm > 1.0f ? composition.bpm : 120.0f;
    pages_.clear();
    for (const core::TimelinePage& page : composition.timeline_pages) {
        PageInfo info;
        info.id = page.id;
        info.name = page.name;
        info.active = page.id == composition.active_timeline_id;
        pages_.push_back(std::move(info));
    }
    rebuildPageStrip();
    clipNames_.clear();
    clipKinds_.clear();
    midiOverlays_.clear();
    std::map<uint64_t, std::string> newAudioPaths;
    std::unordered_set<uint64_t> collectedClipIds;
    auto collect = [&](const core::Clip& clip) {
        // A clip can appear in the pool, a session layer and a deck snapshot at the same
        // time; compile its runtime plan only once per Timeline refresh.
        if (clip.id != 0 && !collectedClipIds.insert(clip.id).second) return;
        if (!clip.name.empty()) clipNames_.emplace(clip.id, clip.name);
        const core::ClipRuntimePlan plan = core::compileClipRuntimePlan(composition, clip);
        core::ClipPreviewKind previewKind = core::clipPlanPreviewKind(plan);
        ClipKind kind = ClipKind::Generator;
        switch (previewKind) {
            case core::ClipPreviewKind::Midi: kind = ClipKind::Midi; break;
            case core::ClipPreviewKind::Audio: kind = ClipKind::Audio; break;
            case core::ClipPreviewKind::Video: kind = ClipKind::Video; break;
            case core::ClipPreviewKind::Generator:
            case core::ClipPreviewKind::Placeholder:
            default: kind = ClipKind::Generator; break;
        }
        clipKinds_[clip.id] = kind;
        core::MidiClipData midi = clip.midi_clip;
        if (midi.notes.empty() && clip.clip_graph) {
            core::MidiClipData extracted;
            if (core::clipGraphMidiData(clip, extracted) && !extracted.notes.empty())
                midi = std::move(extracted);
        }
        if (!midi.notes.empty()) {
            MidiOverlay overlay;
            overlay.notes = std::move(midi.notes);
            overlay.lengthBeats = midi.length_beats > 0.0f ? midi.length_beats : 4.0f;
            midiOverlays_[clip.id] = std::move(overlay);
        }
        if (!plan.previewAudioAsset.empty())
            newAudioPaths[clip.id] = plan.previewAudioAsset;
        else if (!plan.audioAssets.empty())
            newAudioPaths[clip.id] = plan.audioAssets.front();
    };
    for (const auto& [id, clip] : composition.clips) {
        (void)id;
        collect(clip);
    }
    for (const core::Layer& layer : composition.layers)
        for (const auto& slot : layer.clips)
            if (slot) collect(*slot);
    for (const core::Deck& deck : composition.decks)
        for (const auto& col : deck.clips)
            for (const auto& slot : col)
                if (slot) collect(*slot);
    for (const auto& [clipId, path] : newAudioPaths) {
        const auto old = audioPaths_.find(clipId);
        if (old != audioPaths_.end() && old->second == path) continue;
        waveforms_.erase(clipId);
        waveformAttempts_.erase(clipId);
    }
    audioPaths_ = std::move(newAudioPaths);
    for (auto it = waveforms_.begin(); it != waveforms_.end();) {
        if (!audioPaths_.count(it->first)) it = waveforms_.erase(it);
        else ++it;
    }
    for (auto it = waveformAttempts_.begin(); it != waveformAttempts_.end();) {
        if (!audioPaths_.count(it->first)) it = waveformAttempts_.erase(it);
        else ++it;
    }
    if (!tracksCollapsed_ && previousLayerIndex >= 0) {
        int preservedRow = -1;
        for (int r = 0; r < static_cast<int>(rows_.size()); ++r) {
            if (rows_[static_cast<size_t>(r)].layerIndex == previousLayerIndex) {
                preservedRow = r;
                break;
            }
        }
        if (preservedRow >= 0) selectedRow_ = preservedRow;
        selectedLayerHint_ = previousLayerIndex;
    }
    selectedRow_ = std::clamp(selectedRow_, 0, std::max(0, static_cast<int>(rows_.size()) - 1));
    selectedIds_.erase(std::remove_if(selectedIds_.begin(), selectedIds_.end(),
                                      [this](uint64_t id) { return findPlacement(id) == nullptr; }),
                       selectedIds_.end());
    if (primarySelection_ != 0 && findPlacement(primarySelection_) == nullptr)
        primarySelection_ = selectedIds_.empty() ? 0 : selectedIds_.front();
    updateToolButtons();
    updateScrollRange();
    if (!audioPaths_.empty()) pollWaveforms();
    if (canvas_) canvas_->update();
    refreshCaption();
}

void TimelinePanel::setPlayheadTick(int64_t tick) {
    tick = std::clamp<int64_t>(tick, 0, 100000000);
    if (tick == playheadTick_) return;
    const int64_t oldTick = playheadTick_;
    const int64_t oldBar = playheadTick_ / kBarTicks;
    const int64_t oldBeat = playheadTick_ / kBeatTicks;
    playheadTick_ = tick;
    bool autoScrolled = false;
    if (canvas_ && playing_) {
        const double x = gutterWidth() + static_cast<double>(tick) * pxPerTick_ - scrollPx_;
        const double right = canvas_->width() - 48.0;
        if (x > right || x < gutterWidth()) {
            const double target =
                gutterWidth() + static_cast<double>(tick) * pxPerTick_ - canvas_->width() * 0.28;
            setScrollPx(std::max(0.0, target));
            autoScrolled = true;
        }
    }
    if (canvas_ && !autoScrolled) {
        // Only the thin strip around the old/new playhead is dirty during playback. The
        // canvas still draws its base state, but skips everything outside this rect.
        const auto stripFor = [this](int64_t t) {
            const double x = gutterWidth() + static_cast<double>(t) * pxPerTick_ - scrollPx_;
            return QRect(static_cast<int>(std::floor(x - 10.0)), 0, 21, canvas_->height());
        };
        const QRect dirty =
            stripFor(oldTick).united(stripFor(tick)).intersected(canvas_->rect());
        if (!dirty.isEmpty())
            canvas_->update(dirty);
        else
            canvas_->update();
    }
    if (tick / kBarTicks != oldBar || tick / kBeatTicks != oldBeat)
        refreshCaption();
    else if (timecodeLabel_)
        timecodeLabel_->setText(timecodeLabelText(playheadTick_, bpm_));
}

int64_t TimelinePanel::durationTicks() const {
    int64_t duration = kBarTicks * 4;
    for (const core::Placement& placement : placements_)
        duration = std::max(duration, placement.endTick());
    return duration;
}

void TimelinePanel::setSelectedRow(int layerRow) {
    selectedLayerHint_ = layerRow;
    if (tracksCollapsed_) {
        selectedRow_ = 0;
        if (canvas_) canvas_->update();
        refreshCaption();
        return;
    }
    int displayRow = -1;
    for (int r = 0; r < static_cast<int>(rows_.size()); ++r) {
        if (rows_[static_cast<size_t>(r)].layerIndex == layerRow) {
            displayRow = r;
            break;
        }
    }
    if (displayRow < 0) displayRow = layerRow; // fallback: already a display row
    selectedRow_ = std::clamp(displayRow, 0, std::max(0, static_cast<int>(rows_.size()) - 1));
    if (canvas_) canvas_->update();
    refreshCaption();
}

void TimelinePanel::setZoom(double pxPerTick) {
    pxPerTick_ = std::clamp(pxPerTick, 0.004, 0.35);
    updateScrollRange();
    if (canvas_) canvas_->update();
    refreshCaption();
}

void TimelinePanel::setZoomAt(double pxPerTick, int64_t anchorTick, double anchorX) {
    pxPerTick_ = std::clamp(pxPerTick, 0.004, 0.35);
    scrollPx_ = std::max(0.0, gutterWidth() + static_cast<double>(anchorTick) * pxPerTick_ - anchorX);
    updateScrollRange();
    if (canvas_) canvas_->update();
    refreshCaption();
}

void TimelinePanel::updateScrollRange() {
    if (!canvas_ || !hScroll_) return;
    const double content = static_cast<double>(durationTicks()) * pxPerTick_ + 96.0;
    const int viewport = std::max(1, canvas_->width() - gutterWidth());
    const int maxScroll = std::max(0, static_cast<int>(std::ceil(content - viewport)));
    scrollPx_ = std::clamp(scrollPx_, 0.0, static_cast<double>(maxScroll));
    const QSignalBlocker block(hScroll_);
    hScroll_->setRange(0, maxScroll);
    hScroll_->setPageStep(viewport);
    hScroll_->setSingleStep(48);
    hScroll_->setValue(static_cast<int>(std::lround(scrollPx_)));
    hScroll_->setVisible(maxScroll > 0);
}

void TimelinePanel::setScrollPx(double px) {
    double maxScroll = 0.0;
    if (hScroll_) maxScroll = static_cast<double>(hScroll_->maximum());
    scrollPx_ = std::clamp(px, 0.0, maxScroll);
    if (hScroll_) {
        const QSignalBlocker block(hScroll_);
        hScroll_->setValue(static_cast<int>(std::lround(scrollPx_)));
    }
    if (canvas_) canvas_->update();
}

void TimelinePanel::fitToWidth() {
    if (!canvas_) return;
    const double available =
        std::max(120.0, static_cast<double>(canvas_->width() - gutterWidth() - 24));
    scrollPx_ = 0.0;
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

void TimelinePanel::addAtFromCanvas(int displayRow, int64_t tick) {
    if (displayRow < 0 || displayRow >= static_cast<int>(rows_.size())) return;
    selectedRow_ = displayRow;
    playheadTick_ = std::max<int64_t>(0, tick);
    if (canvas_) canvas_->update();
    if (onAddAtPlayhead)
        onAddAtPlayhead(rows_[static_cast<size_t>(displayRow)].layerIndex, playheadTick_);
}

void TimelinePanel::dropClip(int sessionLayer, int sessionColumn, int displayRow,
                             int64_t tick) {
    if (tracksCollapsed_ && displayRow == 0) {
        selectedRow_ = 0;
        if (onDropSessionClip)
            onDropSessionClip(sessionLayer, sessionColumn, sessionLayer,
                              std::max<int64_t>(0, tick));
        return;
    }
    if (displayRow < 0 || displayRow >= static_cast<int>(rows_.size())) return;
    selectedRow_ = displayRow;
    if (onDropSessionClip)
        onDropSessionClip(sessionLayer, sessionColumn,
                          rows_[static_cast<size_t>(displayRow)].layerIndex,
                          std::max<int64_t>(0, tick));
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

void TimelinePanel::rebuildPageStrip() {
    if (!pageBar_) return;
    bool pagesUnchanged = builtPagesValid_ && builtPages_.size() == pages_.size();
    if (pagesUnchanged) {
        for (size_t i = 0; i < pages_.size(); ++i) {
            const PageInfo& a = builtPages_[i];
            const PageInfo& b = pages_[i];
            if (a.id != b.id || a.name != b.name || a.active != b.active) {
                pagesUnchanged = false;
                break;
            }
        }
    }
    if (pagesUnchanged && pageBar_->count() > 0) return;
    builtPages_ = pages_;
    builtPagesValid_ = true;
    applyHeaderCollapsed();
    while (QLayoutItem* item = pageBar_->takeAt(0)) {
        if (QWidget* widget = item->widget()) {
            widget->hide();
            widget->setParent(nullptr);
            widget->deleteLater();
        }
        delete item;
    }
    auto addPageButton = [this](const QString& text, const QString& tip, bool checkable,
                                bool checked, std::function<void()> onClick,
                                uint64_t pageId = 0, int pageIndex = -1) {
        auto* button = new PageTabButton(text, this);
        if (pageId != 0) {
            button->pageId = QString::number(pageId);
            button->pageIndex = pageIndex;
            button->setAcceptDrops(true);
            button->onPageDropped = [this](const QString& source, int targetIndex) {
                if (!onPageMove || targetIndex < 0) return;
                bool ok = false;
                const uint64_t sourceId = source.toULongLong(&ok);
                if (ok && sourceId != 0) onPageMove(sourceId, targetIndex);
            };
        }
        button->setCheckable(checkable);
        button->setChecked(checked);
        button->setFixedHeight(20);
        button->setFocusPolicy(Qt::NoFocus);
        button->setCursor(Qt::PointingHandCursor);
        button->setToolTip(tip);
        ui::applyStoredStyle(button, compactButtonStyle());
        connect(button, &QPushButton::clicked, this, [onClick] {
            if (onClick) onClick();
        });
        if (checkable) {
            button->setContextMenuPolicy(Qt::CustomContextMenu);
            connect(button, &QWidget::customContextMenuRequested, this,
                    [this, button, text, pageId](const QPoint& pos) {
                        if (pageId == 0) return;
                        QMenu menu(this);
                        QAction* renameAction = menu.addAction(QStringLiteral("Rename..."));
                        QAction* duplicateAction = menu.addAction(QStringLiteral("Duplicate"));
                        QAction* leftAction = menu.addAction(QStringLiteral("Move Left"));
                        QAction* rightAction = menu.addAction(QStringLiteral("Move Right"));
                        QAction* removeAction = menu.addAction(QStringLiteral("Remove"));
                        removeAction->setEnabled(pages_.size() > 1);
                        QAction* chosen = menu.exec(button->mapToGlobal(pos));
                        if (!chosen) return;
                        int index = -1;
                        for (size_t i = 0; i < pages_.size(); ++i) {
                            if (pages_[i].id == pageId) {
                                index = static_cast<int>(i);
                                break;
                            }
                        }
                        if (index < 0) return;
                        if (chosen == renameAction) {
                            bool ok = false;
                            const QString next = QInputDialog::getText(
                                this, QStringLiteral("Rename Timeline Page"),
                                QStringLiteral("Page name:"), QLineEdit::Normal, text, &ok);
                            if (ok && !next.trimmed().isEmpty() && onPageRename)
                                onPageRename(pageId, next.trimmed().toStdString());
                        } else if (chosen == duplicateAction) {
                            if (onPageDuplicate) onPageDuplicate(pageId);
                        } else if (chosen == leftAction || chosen == rightAction) {
                            const int target = index + (chosen == leftAction ? -1 : 1);
                            if (target >= 0 &&
                                target < static_cast<int>(pages_.size()) && onPageMove)
                                onPageMove(pageId, target);
                        } else if (chosen == removeAction) {
                            if (onPageRemove) onPageRemove(pageId);
                        }
                    });
        }
        pageBar_->addWidget(button);
    };
    for (size_t pageIdx = 0; pageIdx < pages_.size(); ++pageIdx) {
        const PageInfo& page = pages_[pageIdx];
        const uint64_t id = page.id;
        const QString label =
            QString::fromStdString(page.name.empty() ? std::string("Timeline") : page.name);
        addPageButton(label,
                      QStringLiteral("Pindah Timeline page (Ctrl+PageUp/PageDown, drag untuk urut ulang)"),
                      true, page.active,
                      [this, id] {
                          if (onPageSwitch) onPageSwitch(id);
                      },
                      id, static_cast<int>(pageIdx));
    }
    pageBar_->addStretch(1);
    addPageButton(QStringLiteral("+ Page"), QStringLiteral("Tambah Timeline page kosong"),
                  false, false, [this] {
                      if (onPageAdd) onPageAdd();
                  });
    uint64_t activeId = 0;
    bool activeFound = false;
    for (const PageInfo& page : pages_) {
        if (page.active) {
            activeId = page.id;
            activeFound = true;
            break;
        }
    }
    if (activeFound) {
        addPageButton(QStringLiteral("Dup"), QStringLiteral("Duplikat Timeline page aktif"),
                      false, false, [this, activeId] {
                          if (onPageDuplicate) onPageDuplicate(activeId);
                      });
        if (pages_.size() > 1) {
            addPageButton(QStringLiteral("Del"),
                          QStringLiteral("Hapus Timeline page aktif (minimal satu page tersisa)"),
                          false, false, [this, activeId] {
                              if (onPageRemove) onPageRemove(activeId);
                          });
        }
    }
}

void TimelinePanel::setPendingPageSwitch(uint64_t pageId, int64_t tick) {
    if (pendingPageId_ == pageId && pendingSwitchTick_ == tick) return;
    pendingPageId_ = pageId;
    pendingSwitchTick_ = tick;
    refreshCaption();
}

void TimelinePanel::refreshCaption() {
    if (timecodeLabel_)
        timecodeLabel_->setText(timecodeLabelText(playheadTick_, bpm_));
    if (!caption_) return;
    QString state = playing_ ? QStringLiteral("Play") : QStringLiteral("Stop");
    state += armed_ ? QStringLiteral(" · Armed") : QStringLiteral(" · Live");
    state += razorMode_ ? QStringLiteral(" · Razor") : QStringLiteral(" · Select");
    if (!snapEnabled_) state += QStringLiteral(" · Snap off");
    if (loop_.enabled) state += QStringLiteral(" · Loop");
    if (!selectedIds_.empty())
        state += QStringLiteral(" · %1 selected").arg(selectedIds_.size());
    const int64_t bar = playheadTick_ / kBarTicks + 1;
    const int64_t beat = (playheadTick_ % kBarTicks) / kBeatTicks + 1;
    QString pageSuffix;
    for (const PageInfo& page : pages_) {
        if (!page.active) continue;
        if (!page.name.empty())
            pageSuffix = QStringLiteral(" · Page %1").arg(QString::fromStdString(page.name));
        break;
    }
    if (pendingPageId_ != 0) {
        QString pendingName;
        for (const PageInfo& page : pages_) {
            if (page.id != pendingPageId_) continue;
            pendingName = QString::fromStdString(page.name);
            break;
        }
        state += QStringLiteral(" · Switch queued: %1 @ Bar %2")
                     .arg(pendingName.isEmpty() ? QStringLiteral("Page") : pendingName)
                     .arg(pendingSwitchTick_ / kBarTicks + 1);
    }
    caption_->setText(QStringLiteral("Bar %1 · Beat %2 · %3%4").arg(bar).arg(beat).arg(state).arg(pageSuffix));
}

} // namespace rona::ui
