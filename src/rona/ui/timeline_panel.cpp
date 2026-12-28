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
constexpr int kRulerHeight = 24;
constexpr int kGutterWidth = 150;
constexpr int kRowHeight = 46;
constexpr int64_t kBeatTicks = 1920;
constexpr int64_t kBarTicks = kBeatTicks * 4;

QColor rowColor(int color, int index) {
    static const QColor palette[] = {
        QColor("#4FB79E"), QColor("#5B8DEF"), QColor("#C084FC"), QColor("#F59E0B"),
        QColor("#F472B6"), QColor("#34D399"), QColor("#FB7185"), QColor("#60A5FA"),
    };
    const int slot = (color > 0 ? color - 1 + index : index) & 7;
    return palette[slot];
}
} // namespace

class TimelineCanvas : public QWidget {
public:
    explicit TimelineCanvas(TimelinePanel* owner) : QWidget(owner), owner_(owner) {
        setAcceptDrops(true);
        setMouseTracking(true);
        setFocusPolicy(Qt::StrongFocus);
        setMinimumHeight(160);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        setCursor(Qt::PointingHandCursor);
        setToolTip(QStringLiteral(
            "Timeline: drag ruler untuk scrub playhead, Space play/stop, drag clip dari "
            "Session ke baris layer, double-click baris untuk Add at Playhead, wheel untuk zoom."));
    }

protected:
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
    int64_t snapTick(int64_t tick, bool bar = false) const {
        const int64_t unit = bar ? kBarTicks : kBeatTicks;
        return std::max<int64_t>(0, ((tick + unit / 2) / unit) * unit);
    }

    QRectF blockRect(int row, int64_t startTick, int64_t lengthTicks) const {
        const double x = tickToX(startTick);
        const double w = std::max(4.0, static_cast<double>(lengthTicks) * owner_->pxPerTick_);
        return QRectF(x, kRulerHeight + row * kRowHeight + 4, w, kRowHeight - 8);
    }

    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const int w = width();
        const int h = height();
        p.fillRect(rect(), ui::themedColor("#0F1012"));
        p.fillRect(QRect(0, 0, kGutterWidth, h), ui::themedColor("#16181A"));
        p.fillRect(QRect(0, 0, w, kRulerHeight), ui::themedColor("#1B1D20"));

        // Loop region tint.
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
            }
        }

        // Ruler: pick a bar step that leaves at least ~64px between labels.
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
            p.drawText(QPointF(x + 4.0, 14.0), QString::number(bars + 1));
        }
        // Beat ticks (short) when zoomed in enough.
        if (owner_->pxPerTick_ * kBeatTicks >= 10.0) {
            p.setPen(QPen(ui::themedColor("#2C3035"), 1.0));
            for (int64_t t = 0; t <= maxTick; t += kBeatTicks) {
                if (t % kBarTicks == 0) continue;
                const double x = tickToX(t);
                if (x < kGutterWidth || x > w) continue;
                p.drawLine(QPointF(x, kRulerHeight - 4), QPointF(x, kRulerHeight));
            }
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

        // Placements.
        bool anyPlacement = false;
        for (const core::Placement& placement : owner_->placements_) {
            int row = -1;
            for (int r = 0; r < static_cast<int>(owner_->rows_.size()); ++r)
                if (owner_->rows_[static_cast<size_t>(r)].id == placement.layerId) {
                    row = r;
                    break;
                }
            if (row < 0) continue;
            anyPlacement = true;
            QRectF rect = blockRect(row, placement.startTick, placement.lengthTicks);
            if (rect.right() < kGutterWidth || rect.left() > w) continue;
            rect.setLeft(std::max(rect.left(), static_cast<double>(kGutterWidth)));
            QColor fill = rowColor(owner_->rows_[static_cast<size_t>(row)].color, row);
            const bool selected = placement.id == owner_->selectedPlacementId_;
            QColor body = fill;
            body.setAlpha(selected ? 230 : 170);
            p.setBrush(body);
            p.setPen(QPen(selected ? QColor("#F5F5F5") : fill.darker(150),
                          selected ? 2.0 : 1.0));
            p.drawRoundedRect(rect, 4.0, 4.0);
            QString label = QString::fromStdString(placement.label);
            if (label.isEmpty()) {
                const auto it = owner_->clipNames_.find(placement.clipId);
                label = it != owner_->clipNames_.end() ? QString::fromStdString(it->second)
                                                       : QStringLiteral("Clip %1").arg(placement.clipId);
            }
            if (!label.isEmpty() && rect.width() > 22.0) {
                p.setPen(QColor("#0B0F0E"));
                const QString elided =
                    metrics.elidedText(label, Qt::ElideRight, static_cast<int>(rect.width() - 10));
                p.drawText(rect.adjusted(6, 0, -4, 0),
                           Qt::AlignVCenter | Qt::AlignLeft, elided);
            }
        }

        if (!anyPlacement) {
            p.setPen(ui::themedColor("#6E7378"));
            p.drawText(QRect(kGutterWidth + 16, kRulerHeight, w - kGutterWidth - 32,
                             std::max(kRowHeight, h - kRulerHeight)),
                       Qt::AlignCenter | Qt::TextWordWrap,
                       QStringLiteral("Timeline kosong — drag clip dari Session ke baris layer "
                                      "atau klik Add at Playhead"));
        }

        // Drop preview.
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
            if (pos.x() >= kGutterWidth) {
                const int64_t tick = snapTick(xToTick(pos.x()));
                owner_->beginScrubFromCanvas(tick);
            }
            return;
        }
        const int row = yToRow(pos.y());
        if (row >= 0) {
            owner_->selectedRow_ = row;
            owner_->selectedPlacementId_ = 0;
            for (const core::Placement& placement : owner_->placements_) {
                if (placement.layerId != owner_->rows_[static_cast<size_t>(row)].id) continue;
                const QRectF rect = blockRect(row, placement.startTick, placement.lengthTicks);
                if (rect.contains(pos)) {
                    owner_->selectedPlacementId_ = placement.id;
                    break;
                }
            }
            update();
        }
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if (!owner_->draggingPlayhead_) {
            QWidget::mouseMoveEvent(event);
            return;
        }
        if (!(event->buttons() & Qt::LeftButton)) {
            owner_->endScrubFromCanvas();
            return;
        }
        const double x = std::max<double>(event->position().x(), kGutterWidth);
        owner_->continueScrubFromCanvas(snapTick(xToTick(x)));
        event->accept();
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && owner_->draggingPlayhead_) {
            owner_->endScrubFromCanvas();
            event->accept();
            return;
        }
        QWidget::mouseReleaseEvent(event);
    }

    void keyPressEvent(QKeyEvent* event) override {
        if (event->key() == Qt::Key_Space) {
            owner_->toggleTransportFromCanvas();
            event->accept();
            return;
        }
        QWidget::keyPressEvent(event);
    }

    void mouseDoubleClickEvent(QMouseEvent* event) override {
        if (event->button() != Qt::LeftButton) return;
        const QPointF pos = event->position();
        if (pos.y() < kRulerHeight) return;
        const int row = yToRow(pos.y());
        if (row < 0) return;
        const int64_t tick = snapTick(xToTick(pos.x()));
        owner_->selectedRow_ = row;
        owner_->addAtFromCanvas(row, tick);
    }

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
};

TimelinePanel::TimelinePanel(QWidget* parent) : QWidget(parent) {
    setFocusPolicy(Qt::StrongFocus);
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(6, 4, 6, 4);
    root->setSpacing(4);
    auto* bar = new QHBoxLayout();
    bar->setSpacing(6);
    caption_ = new QLabel(this);
    caption_->setWordWrap(true);
    ui::applyStoredStyle(caption_, QStringLiteral("color:#8E8E93;font-size:10px;"));
    bar->addWidget(caption_, 1);
    playButton_ = new QPushButton(QStringLiteral("Play"), this);
    playButton_->setObjectName(QStringLiteral("timelinePlayStop"));
    playButton_->setToolTip(QStringLiteral("Play/Stop Timeline (Space)"));
    auto* zoomOut = new QPushButton(QStringLiteral("-"), this);
    zoomOut->setFixedWidth(26);
    zoomOut->setToolTip(QStringLiteral("Zoom out timeline"));
    auto* zoomIn = new QPushButton(QStringLiteral("+"), this);
    zoomIn->setFixedWidth(26);
    zoomIn->setToolTip(QStringLiteral("Zoom in timeline"));
    auto* fit = new QPushButton(QStringLiteral("Fit"), this);
    fit->setToolTip(QStringLiteral("Zoom timeline agar seluruh durasi terlihat"));
    auto* add = new QPushButton(QStringLiteral("Add at Playhead"), this);
    add->setObjectName(QStringLiteral("timelineAddAtPlayhead"));
    add->setToolTip(QStringLiteral(
        "Tambahkan clip Session yang sedang dipilih ke layer terpilih di posisi playhead"));
    bar->addWidget(playButton_);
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
    connect(zoomOut, &QPushButton::clicked, this, [this] { setZoom(pxPerTick_ / 1.25); });
    connect(zoomIn, &QPushButton::clicked, this, [this] { setZoom(pxPerTick_ * 1.25); });
    connect(fit, &QPushButton::clicked, this, [this] { fitToWidth(); });
    connect(add, &QPushButton::clicked, this, [this] {
        if (onAddAtPlayhead) onAddAtPlayhead(selectedRow_, playheadTick_);
    });
    setContextMenuPolicy(Qt::NoContextMenu);
    updatePlayButton();
    refreshCaption();
}

void TimelinePanel::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Space) {
        toggleTransportFromCanvas();
        event->accept();
        return;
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
    loop_ = composition.timeline.loop;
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
    if (selectedPlacementId_ != 0) {
        const bool exists = std::any_of(placements_.begin(), placements_.end(),
                                        [&](const core::Placement& p) {
                                            return p.id == selectedPlacementId_;
                                        });
        if (!exists) selectedPlacementId_ = 0;
    }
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

void TimelinePanel::beginScrubFromCanvas(int64_t tick) {
    draggingPlayhead_ = true;
    playheadTick_ = std::max<int64_t>(0, tick);
    selectedPlacementId_ = 0;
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
    if (onDropSessionClip) onDropSessionClip(sessionLayer, sessionColumn, row, std::max<int64_t>(0, tick));
}

void TimelinePanel::refreshCaption() {
    if (!caption_) return;
    caption_->setText(QStringLiteral("Timeline — %1 placement(s) · playhead bar %2 · %3 · %4")
                          .arg(placements_.size())
                          .arg(playheadTick_ / kBarTicks + 1)
                          .arg(static_cast<int>(std::llround(pxPerTick_ * 1000.0)))
                          .arg(playing_ ? QStringLiteral("Play") : QStringLiteral("Stop")));
}

} // namespace rona::ui
