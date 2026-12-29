#include "rona/ui/layer_strip.h"

#include <QApplication>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QHelpEvent>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPolygonF>
#include <QToolTip>

#include <algorithm>
#include <cmath>

#include "rona/ui/icon_button.h"
#include "rona/ui/layout_metrics.h"
#include "rona/ui/mini_fader.h"
#include "rona/ui/theme.h"

namespace rona::ui {
namespace {

const char* kBlendNames[] = {"Normal", "Add", "Screen", "Multiply", "Overlay",
                             "Difference", "Lighten", "Darken", "Subtract"};
const char* kTransitionNames[] = {"Layer", "Alpha", "Add", "Screen", "Multiply"};
const char* kLayerColors[] = {"#80FFD2", "#FF453A", "#FF9F0A", "#FFD60A", "#30D158", "#BF5AF2"};

const QRect kClearRect(0, 0, 45, 67);
const QRect kBypassRect(47, 0, 47, 44);
const QRect kSoloRect(96, 0, 47, 44);
const QRect kBlendRect(47, 45, 96, 22);
const QRect kMonitorRect(209, 0, 90, 67);
const QRect kSyncRect(300, 0, 89, 21);
const QRect kGearRect(300, 22, 44, 22);
const QRect kAutopilotRect(346, 22, 43, 22);
const QRect kTransportRect(300, 45, 89, 22);
const QRect kTransitionRect(391, 0, 31, 44);
const QRect kTransitionBlendRect(391, 45, 31, 22);
const QRect kNameRect(0, 68, 143, 20);
const QRect kLockRect(121, 68, 22, 20);
const QRect kBusARect(145, 68, 20, 20);
const QRect kBusBRect(167, 68, 19, 20);

QColor tint(const QColor& c, int alpha) {
    QColor out = c;
    out.setAlpha(alpha);
    return out;
}

bool hasLayerMime(const QMimeData* mime) {
    return mime && mime->hasFormat(QLatin1String(kLayerMimeType));
}

void drawCaret(QPainter& painter, const QRect& rect, const QColor& colour) {
    painter.setPen(Qt::NoPen);
    painter.setBrush(colour);
    QPolygonF triangle;
    const QPointF c(rect.right() - 7.0, rect.center().y() - 1.0);
    triangle << c << QPointF(c.x() + 7.0, c.y()) << QPointF(c.x() + 3.5, c.y() + 4.0);
    painter.drawPolygon(triangle);
}

} // namespace

LayerStrip::LayerStrip(int layer, QWidget* parent) : QWidget(parent), layer_(layer) {
    setFixedSize(metrics::kStripWidth, metrics::kStripControlHeight + 1 + metrics::kStripNameHeight);
    setAttribute(Qt::WA_Hover, true);
    setAcceptDrops(true);
    setMouseTracking(true);
    setCursor(Qt::PointingHandCursor);

    masterFader_ = new MiniFader(MiniFader::Role::Master, this);
    masterFader_->setGeometry(145, 0, 20, metrics::kStripControlHeight);
    audioFader_ = new MiniFader(MiniFader::Role::Audio, this);
    audioFader_->setGeometry(167, 0, 19, metrics::kStripControlHeight);
    videoFader_ = new MiniFader(MiniFader::Role::Video, this);
    videoFader_->setGeometry(188, 0, 19, metrics::kStripControlHeight);

    connect(masterFader_, &MiniFader::valueChanged, this, &LayerStrip::masterChanged);
    connect(audioFader_, &MiniFader::valueChanged, this, &LayerStrip::audioChanged);
    connect(videoFader_, &MiniFader::valueChanged, this, &LayerStrip::opacityChanged);
    for (MiniFader* fader : {masterFader_, audioFader_, videoFader_})
        connect(fader, &MiniFader::pressed, this, &LayerStrip::selectRequested);

    gear_ = new IconButton(IconButton::Icon::Gear, this);
    gear_->setGeometry(316, 27, 12, 12);
    connect(gear_, &IconButton::clicked, this, &LayerStrip::gearClicked);
    autopilot_ = new IconButton(IconButton::Icon::Shuffle, this);
    autopilot_->setGeometry(361, 27, 12, 12);
    connect(autopilot_, &IconButton::clicked, this, &LayerStrip::autopilotClicked);
    prev_ = new IconButton(IconButton::Icon::Previous, this);
    prev_->setGeometry(310, 50, 12, 12);
    connect(prev_, &IconButton::clicked, this, &LayerStrip::transportPrevious);
    playPause_ = new IconButton(IconButton::Icon::Play, this);
    playPause_->setGeometry(338, 50, 12, 12);
    connect(playPause_, &IconButton::clicked, this, &LayerStrip::transportPlayPause);
    next_ = new IconButton(IconButton::Icon::Next, this);
    next_->setGeometry(366, 50, 12, 12);
    gear_->setToolTip(QStringLiteral("Layer settings"));
    autopilot_->setToolTip(QStringLiteral("Autopilot"));
    prev_->setToolTip(QStringLiteral("Previous clip"));
    playPause_->setToolTip(QStringLiteral("Play / restart layer"));
    next_->setToolTip(QStringLiteral("Next clip"));
    connect(next_, &IconButton::clicked, this, &LayerStrip::transportNext);

    nameEdit_ = new QLineEdit(this);
    nameEdit_->setGeometry(kNameRect);
    ui::applyStoredStyle(nameEdit_, QStringLiteral(
        "QLineEdit{background:#111412;color:#FFFFFF;border:1px solid #80FFD2;"
        "font-size:12px;padding-left:4px;}"));
    nameEdit_->hide();
    nameEdit_->installEventFilter(this);
    connect(nameEdit_, &QLineEdit::editingFinished, this, [this] {
        if (!renaming_) return;
        renaming_ = false;
        const QString text = nameEdit_->text().trimmed();
        nameEdit_->hide();
        if (!text.isEmpty() && text != QString::fromStdString(model_.name))
            emit renameRequested(text);
    });
}

int LayerStrip::preferredWidth(bool showSliders, bool showLeftControls, bool showRightControls) {
    if (!showLeftControls && !showRightControls)
        return showSliders ? kCompactWidth : 0;
    int width = 0;
    if (showLeftControls) width += kLeftWidth;
    if (showSliders) width += kFaderSectionWidth;
    if (showRightControls) width += kRightWidth;
    if (showLeftControls && !showSliders && !showRightControls) width = 187; // name/lock/bus A-B
    return width;
}

int LayerStrip::rightBlockX() const {
    return (showLeft_ ? kLeftWidth : 0) + (showSliders_ ? kFaderSectionWidth : 0);
}

QRect LayerStrip::adjustedRect(const QRect& base) const {
    if (!showRight_ || base.left() < 209) return base;
    return base.translated(rightBlockX() - 209, 0);
}

void LayerStrip::setDisplayOptions(bool showSliders, bool showLeft, bool showRight) {
    if (showSliders_ == showSliders && showLeft_ == showLeft && showRight_ == showRight)
        return;
    showSliders_ = showSliders;
    showLeft_ = showLeft;
    showRight_ = showRight;
    const int totalHeight = metrics::kStripControlHeight + 1 + metrics::kStripNameHeight;
    const bool slidersOnly = showSliders && !showLeft && !showRight;
    if (slidersOnly) {
        setFixedSize(kCompactWidth, totalHeight);
        for (MiniFader* fader : {masterFader_, audioFader_, videoFader_}) {
            fader->setFixedHeight(totalHeight);
            fader->show();
        }
        masterFader_->setGeometry(2, 0, 20, totalHeight);
        audioFader_->setGeometry(24, 0, 20, totalHeight);
        videoFader_->setGeometry(46, 0, 20, totalHeight);
    } else {
        const int width = preferredWidth(showSliders, showLeft, showRight);
        setFixedSize(width, totalHeight);
        if (showSliders) {
            const int baseX = showLeft ? kLeftWidth : 0;
            for (MiniFader* fader : {masterFader_, audioFader_, videoFader_}) {
                fader->setFixedHeight(metrics::kStripControlHeight);
                fader->show();
            }
            masterFader_->setGeometry(baseX, 0, 20, metrics::kStripControlHeight);
            audioFader_->setGeometry(baseX + 22, 0, 19, metrics::kStripControlHeight);
            videoFader_->setGeometry(baseX + 43, 0, 19, metrics::kStripControlHeight);
        } else {
            for (MiniFader* fader : {masterFader_, audioFader_, videoFader_})
                fader->hide();
        }
    }
    for (IconButton* button : {gear_, autopilot_, prev_, playPause_, next_}) {
        if (showRight)
            button->show();
        else
            button->hide();
    }
    if (showRight) {
        const int dx = rightBlockX() - 209;
        gear_->setGeometry(316 + dx, 27, 12, 12);
        autopilot_->setGeometry(361 + dx, 27, 12, 12);
        prev_->setGeometry(310 + dx, 50, 12, 12);
        playPause_->setGeometry(338 + dx, 50, 12, 12);
        next_->setGeometry(366 + dx, 50, 12, 12);
    }
    if (!showLeft) {
        renaming_ = false;
        dragReady_ = false;
        suppressClick_ = false;
        nameEdit_->hide();
    } else if (!renaming_) {
        nameEdit_->hide();
    }
    hovered_ = Region::None;
    pressed_ = Region::None;
    update();
}

void LayerStrip::setModel(const core::Layer& layer, bool selected, bool active, bool anySolo) {
    // The grid refreshes every strip on every state change; only repaint when something the
    // strip shows actually changed.
    if (model_.name == layer.name && model_.master == layer.master &&
        model_.volume == layer.volume && model_.opacity == layer.opacity &&
        model_.blend == layer.blend && model_.bypass == layer.bypass &&
        model_.solo == layer.solo && model_.crossfade == layer.crossfade &&
        model_.color == layer.color && model_.transition_secs == layer.transition_secs &&
        model_.transition_blend == layer.transition_blend && selected_ == selected &&
        active_ == active && anySolo_ == anySolo)
        return;

    // Copy only the fields the strip draws; a Layer owns its clip list and effects and must
    // not be copied on every grid refresh.
    model_.name = layer.name;
    model_.master = layer.master;
    model_.volume = layer.volume;
    model_.opacity = layer.opacity;
    model_.blend = layer.blend;
    model_.bypass = layer.bypass;
    model_.solo = layer.solo;
    model_.crossfade = layer.crossfade;
    model_.color = layer.color;
    model_.transition_secs = layer.transition_secs;
    model_.transition_blend = layer.transition_blend;
    selected_ = selected;
    active_ = active;
    anySolo_ = anySolo;
    masterFader_->setValueSilent(static_cast<int>(std::lround(layer.master * 100.0f)));
    audioFader_->setValueSilent(static_cast<int>(std::lround(layer.volume * 100.0f)));
    videoFader_->setValueSilent(static_cast<int>(std::lround(layer.opacity * 100.0f)));
    if (!renaming_) nameEdit_->setText(QString::fromStdString(layer.name));
    update();
}

void LayerStrip::setTransportBadge(bool locked, const QString& badge,
                                   const QColor& badgeColor) {
    if (locked_ == locked && ownerBadge_ == badge && ownerBadgeColor_ == badgeColor) return;
    locked_ = locked;
    ownerBadge_ = badge;
    ownerBadgeColor_ = badgeColor;
    update();
}

void LayerStrip::setMonitorPixmap(const QPixmap& pixmap) {
    if (monitor_.cacheKey() == pixmap.cacheKey()) return;
    monitor_ = pixmap;
    if (!monitor_.isNull()) {
        scaledMonitor_ = monitor_.scaled(kMonitorRect.size(), Qt::KeepAspectRatio,
                                         Qt::SmoothTransformation);
    } else {
        scaledMonitor_ = QPixmap();
    }
    update();
}

LayerStrip::Region LayerStrip::regionAt(const QPoint& point) const {
    if (showLeft_) {
        if (kClearRect.contains(point)) return Region::Clear;
        if (kBypassRect.contains(point)) return Region::Bypass;
        if (kSoloRect.contains(point)) return Region::Solo;
        if (kBlendRect.contains(point)) return Region::Blend;
        if (kLockRect.contains(point)) return Region::Lock;
        if (kNameRect.contains(point)) return point.x() < 14 ? Region::Color : Region::Name;
        if (kBusARect.contains(point)) return Region::BusA;
        if (kBusBRect.contains(point)) return Region::BusB;
    }
    if (showRight_) {
        if (adjustedRect(kMonitorRect).contains(point)) return Region::Monitor;
        if (adjustedRect(kSyncRect).contains(point)) return Region::Sync;
        if (adjustedRect(kGearRect).contains(point)) return Region::Gear;
        if (adjustedRect(kAutopilotRect).contains(point)) return Region::Autopilot;
        if (adjustedRect(kTransportRect).contains(point)) return Region::Transport;
        if (adjustedRect(kTransitionRect).contains(point)) return Region::Transition;
        if (adjustedRect(kTransitionBlendRect).contains(point)) return Region::TransitionBlend;
    }
    return Region::None;
}

QString LayerStrip::tooltipFor(Region region) const {
    switch (region) {
        case Region::Clear: return QStringLiteral("Clear layer");
        case Region::Bypass: return QStringLiteral("Bypass layer");
        case Region::Solo: return QStringLiteral("Solo layer");
        case Region::Blend: return QStringLiteral("Layer blend mode");
        case Region::Monitor: return QStringLiteral("Layer monitor");
        case Region::Sync: return QStringLiteral("Sync layer to the transport");
        case Region::Lock:
            return locked_ ? QStringLiteral("Unlock layer (allow Session/Timeline triggers)")
                           : QStringLiteral("Lock layer (reject Session triggers & Timeline override)");
        case Region::Gear: return QStringLiteral("Layer settings");
        case Region::Autopilot: return QStringLiteral("Autopilot");
        case Region::Transport: return QStringLiteral("Layer transport");
        case Region::Transition: return QStringLiteral("Transition time");
        case Region::TransitionBlend: return QStringLiteral("Transition blend");
        case Region::Name: return QStringLiteral("Select layer (double-click to rename, drag to swap)");
        case Region::Color: return QStringLiteral("Layer color");
        case Region::BusA: return QStringLiteral("Crossfader bus A");
        case Region::BusB: return QStringLiteral("Crossfader bus B");
        default: return {};
    }
}

void LayerStrip::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QColor bg = token("bg.grid");
    const QColor accent = token("accent");
    const QColor text = token("text.primary");
    painter.fillRect(rect(), bg);
    if (!showLeft_ && !showRight_) return; // sliders only: child MiniFaders paint themselves

    // Black gaps between visible sections.
    if (showLeft_) {
        painter.fillRect(QRect(45, 0, 2, metrics::kStripControlHeight), Qt::black);
        painter.fillRect(QRect(94, 0, 2, metrics::kStripControlHeight), Qt::black);
        painter.fillRect(QRect(143, 0, 2, metrics::kStripControlHeight), Qt::black);
        painter.fillRect(QRect(0, 44, 143, 1), Qt::black);
    }
    if (showSliders_ && !(showSliders_ && !showLeft_ && !showRight_)) {
        const int baseX = showLeft_ ? kLeftWidth : 0;
        painter.fillRect(QRect(baseX + 20, 0, 2, metrics::kStripControlHeight), Qt::black);
        painter.fillRect(QRect(baseX + 41, 0, 2, metrics::kStripControlHeight), Qt::black);
        painter.fillRect(QRect(baseX + 62, 0, 2, metrics::kStripControlHeight), Qt::black);
    }
    if (showRight_) {
        const int rightX = rightBlockX();
        if (rightX > 0) painter.fillRect(QRect(rightX - 2, 0, 2, metrics::kStripControlHeight), Qt::black);
        painter.fillRect(adjustedRect(QRect(299, 0, 1, metrics::kStripControlHeight)), Qt::black);
        painter.fillRect(adjustedRect(QRect(389, 0, 2, metrics::kStripControlHeight)), Qt::black);
    }
    painter.fillRect(QRect(0, metrics::kStripControlHeight, width(), 1), Qt::black);

    QFont font = painter.font();
    font.setPixelSize(metrics::kFontMd);
    font.setWeight(QFont::Normal);
    painter.setFont(font);

    auto drawButton = [&](const QRect& r, const QString& label, bool checked, Region region) {
        QColor fill = bg;
        QColor fg = text;
        if (checked) {
            fill = tint(accent, 30);
            fg = accent;
        } else if (hovered_ == region) {
            fill = bg.lighter(112);
        }
        painter.fillRect(r, fill);
        if (checked) {
            painter.setPen(QPen(accent, 1.0));
            painter.drawRect(r.adjusted(0, 0, -1, -1));
        }
        painter.setPen(fg);
        painter.drawText(r, Qt::AlignCenter, label);
    };

    if (showLeft_) {
        drawButton(kClearRect, QStringLiteral("X"), false, Region::Clear);
        drawButton(kBypassRect, QStringLiteral("B"), model_.bypass, Region::Bypass);
        drawButton(kSoloRect, QStringLiteral("S"), model_.solo, Region::Solo);

        painter.fillRect(kBlendRect, hovered_ == Region::Blend ? bg.lighter(112) : bg);
        painter.setPen(text);
        painter.drawText(kBlendRect.adjusted(6, 0, -16, 0), Qt::AlignVCenter | Qt::AlignLeft,
                         QString::fromLatin1(kBlendNames[std::clamp(static_cast<int>(model_.blend), 0, 8)]));
        drawCaret(painter, kBlendRect, token("text.dim"));
    }

    if (showRight_) {
        const QRect monitorRect = adjustedRect(kMonitorRect);
        const QRect syncRect = adjustedRect(kSyncRect);
        const QRect gearRect = adjustedRect(kGearRect);
        const QRect autopilotRect = adjustedRect(kAutopilotRect);
        const QRect transportRect = adjustedRect(kTransportRect);
        const QRect transitionRect = adjustedRect(kTransitionRect);
        const QRect transitionBlendRect = adjustedRect(kTransitionBlendRect);

        painter.fillRect(monitorRect, token("bg.cell"));
        if (!scaledMonitor_.isNull()) {
            painter.drawPixmap(monitorRect.x() + (monitorRect.width() - scaledMonitor_.width()) / 2,
                               monitorRect.y() + (monitorRect.height() - scaledMonitor_.height()) / 2,
                               scaledMonitor_);
        }
        if (!ownerBadge_.isEmpty() || locked_) {
            const QString badge = !ownerBadge_.isEmpty() ? ownerBadge_
                                                          : QStringLiteral("LOCK");
            QFont badgeFont = font;
            badgeFont.setPixelSize(8);
            badgeFont.setBold(true);
            painter.setFont(badgeFont);
            const QFontMetrics bfm(badgeFont);
            const int bw = std::min(monitorRect.width() - 4, bfm.horizontalAdvance(badge) + 8);
            const QRect badgeRect(monitorRect.left() + 3, monitorRect.top() + 3, bw, 12);
            const QColor badgeColor = locked_ ? ui::themedColor("#FF9F0A") : ownerBadgeColor_;
            painter.setPen(Qt::NoPen);
            painter.setBrush(tint(badgeColor.isValid() ? badgeColor : accent, 210));
            painter.drawRoundedRect(badgeRect, 2.0, 2.0);
            painter.setPen(QColor("#101012"));
            painter.drawText(badgeRect, Qt::AlignCenter, badge);
            painter.setFont(font);
        }

        // Right block: sync / autopilot / transport.
        if (hovered_ == Region::Sync) painter.fillRect(syncRect, bg.lighter(112));
        QFont syncFont = font;
        syncFont.setPixelSize(metrics::kFontSm);
        syncFont.setBold(true);
        painter.setFont(syncFont);
        painter.setPen(hovered_ == Region::Sync ? accent : token("text.dim"));
        painter.drawText(syncRect, Qt::AlignCenter, QStringLiteral("SYNC"));
        painter.setFont(font);

        painter.fillRect(gearRect, hovered_ == Region::Gear ? bg.lighter(112) : bg);
        painter.fillRect(autopilotRect, hovered_ == Region::Autopilot ? bg.lighter(112) : bg);
        painter.fillRect(transportRect, bg);

        painter.fillRect(transitionRect, token("bg.cell"));
        painter.fillRect(transitionBlendRect, token("bg.cell"));
        painter.setPen(text);
        painter.drawText(transitionRect, Qt::AlignCenter, QStringLiteral("T"));
        QFont small = painter.font();
        small.setPixelSize(metrics::kFontSm);
        painter.setFont(small);
        QString transitionText = QStringLiteral("Alph");
        if (model_.transition_blend) {
            switch (*model_.transition_blend) {
                case core::BlendMode::Normal: transitionText = QStringLiteral("Alpha"); break;
                case core::BlendMode::Add: transitionText = QStringLiteral("Add"); break;
                case core::BlendMode::Screen: transitionText = QStringLiteral("Scr"); break;
                case core::BlendMode::Multiply: transitionText = QStringLiteral("Mul"); break;
                default: break;
            }
        }
        painter.drawText(transitionBlendRect, Qt::AlignCenter, transitionText);
        painter.setFont(font);
    }

    if (showLeft_) {
        // Bottom name bar, colour tag and crossfader bus.
        if (active_ && !selected_)
            painter.fillRect(QRect(kNameRect.left(), kNameRect.top(), kNameRect.width(), 2), accent);
        painter.fillRect(kNameRect,
                         selected_ ? accent : bg);
        painter.fillRect(kBusARect, model_.crossfade == core::CrossfadeSide::A ? accent : bg);
        painter.fillRect(kBusBRect, model_.crossfade == core::CrossfadeSide::B ? accent : bg);
        painter.fillRect(QRect(kBusARect.right() + 1, kBusARect.top(), 2, 20), Qt::black);
        painter.fillRect(QRect(kBusBRect.right() + 1, kBusBRect.top(), 2, 20), Qt::black);

        const int colourIndex = std::clamp(model_.color, 0, 5);
        painter.setPen(Qt::NoPen);
        painter.setBrush(ui::themedColor(kLayerColors[colourIndex]));
        painter.drawEllipse(QRectF(4.0, kNameRect.top() + 7.0, 6.0, 6.0));
        painter.setBrush(Qt::NoBrush);

        painter.setPen(selected_ ? token("text.onAccent") : token("text.primary"));
        const QString name = QString::fromStdString(model_.name);
        const QFontMetrics fm(font);
        const int nameRightReserve = kNameRect.right() - kLockRect.left() + 2;
        painter.drawText(kNameRect.adjusted(14, 0, -nameRightReserve, 0),
                         Qt::AlignVCenter | Qt::AlignLeft,
                         fm.elidedText(name, Qt::ElideRight,
                                       std::max(12, kNameRect.width() - 16 - nameRightReserve)));
        // Lock toggle (padlock) at the right edge of the name bar.
        {
            const QColor lockColor =
                locked_ ? ui::themedColor("#FF9F0A")
                        : (hovered_ == Region::Lock ? token("text.primary") : token("text.dim"));
            if (hovered_ == Region::Lock)
                painter.fillRect(kLockRect, bg.lighter(118));
            painter.setPen(QPen(lockColor, 1.4));
            painter.setBrush(Qt::NoBrush);
            const QPointF c = QRectF(kLockRect).center();
            // Shackle
            painter.drawArc(QRectF(c.x() - 3.5, c.y() - 6.0, 7.0, 8.0),
                            locked_ ? 0 : 20 * 16, 180 * 16);
            if (!locked_) {
                painter.drawLine(QPointF(c.x() + 3.5, c.y() - 2.0),
                                 QPointF(c.x() + 3.5, c.y() - 5.0));
            }
            // Body
            painter.setBrush(lockColor);
            painter.setPen(Qt::NoPen);
            painter.drawRoundedRect(QRectF(c.x() - 4.5, c.y() - 2.0, 9.0, 7.0), 1.2, 1.2);
            if (locked_) {
                painter.setBrush(bg);
                painter.drawEllipse(QPointF(c.x(), c.y() + 1.0), 1.0, 1.0);
            }
        }

        painter.setPen(model_.crossfade == core::CrossfadeSide::A ? token("text.onAccent") : token("text.dim"));
        painter.drawText(kBusARect, Qt::AlignCenter, QStringLiteral("A"));
        painter.setPen(model_.crossfade == core::CrossfadeSide::B ? token("text.onAccent") : token("text.dim"));
        painter.drawText(kBusBRect, Qt::AlignCenter, QStringLiteral("B"));
    }

    if (showLeft_ && model_.bypass) {
        painter.fillRect(QRect(0, 0, width(), metrics::kStripControlHeight),
                         ui::themedColor(QColor(0, 0, 0, 90)));
    }
    if (dropActive_) {
        painter.setPen(QPen(token("text.primary"), 2));
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(rect().adjusted(1, 1, -1, -1));
    }
}

void LayerStrip::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::RightButton) {
        emit layerMenuRequested(event->globalPosition().toPoint());
        return;
    }
    if (event->button() == Qt::LeftButton) {
        pressed_ = regionAt(event->pos());
        pressPos_ = event->pos();
        dragReady_ = pressed_ == Region::Name && layer_ >= 0 && !renaming_;
        suppressClick_ = false;
    }
}

void LayerStrip::mouseMoveEvent(QMouseEvent* event) {
    const Region region = regionAt(event->pos());
    if (region != hovered_) {
        hovered_ = region;
        update();
    }
    if (!dragReady_ || !(QGuiApplication::mouseButtons() & Qt::LeftButton)) return;
    if ((event->pos() - pressPos_).manhattanLength() < QApplication::startDragDistance()) return;

    dragReady_ = false;
    pressed_ = Region::None;
    if (layer_ < 0) return;

    auto* drag = new QDrag(this);
    auto* mime = new QMimeData();
    mime->setData(QLatin1String(kLayerMimeType), QByteArray::number(layer_));
    drag->setMimeData(mime);
    const QPixmap preview = grab();
    drag->setPixmap(preview);
    drag->setHotSpot(event->pos());
    suppressClick_ = true;
    drag->exec(Qt::MoveAction);
    suppressClick_ = true;
    pressed_ = Region::None;
    update();
}

void LayerStrip::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    if (suppressClick_) {
        suppressClick_ = false;
        dragReady_ = false;
        pressed_ = Region::None;
        return;
    }
    const Region region = regionAt(event->pos());
    const Region pressed = pressed_;
    pressed_ = Region::None;
    dragReady_ = false;
    if (region != pressed) return;
    if (region != Region::None && region != Region::Name) emit selectRequested();
    switch (region) {
        case Region::Clear: emit clearClicked(); break;
        case Region::Bypass: emit bypassChanged(!model_.bypass); break;
        case Region::Solo: emit soloChanged(!model_.solo); break;
        case Region::Blend: openBlendMenu(); break;
        case Region::Sync: emit syncToggled(true); break;
        case Region::Lock: emit lockToggled(!locked_); break;
        case Region::Gear: emit gearClicked(); break;
        case Region::Autopilot: emit autopilotClicked(); break;
        case Region::Transport: {
            const int offset = event->pos().x() - adjustedRect(kTransportRect).left();
            if (offset < 30)
                emit transportPrevious();
            else if (offset < 60)
                emit transportPlayPause();
            else
                emit transportNext();
            break;
        }
        case Region::Transition: {
            openTransitionTimeMenu();
            break;
        }
        case Region::TransitionBlend: openTransitionMenu(); break;
        case Region::Name: emit selectRequested(); break;
        case Region::Color: openColorMenu(event->globalPosition().toPoint()); break;
        case Region::BusA:
            emit crossfadeChanged(model_.crossfade == core::CrossfadeSide::A
                                      ? static_cast<int>(core::CrossfadeSide::None)
                                      : static_cast<int>(core::CrossfadeSide::A));
            break;
        case Region::BusB:
            emit crossfadeChanged(model_.crossfade == core::CrossfadeSide::B
                                      ? static_cast<int>(core::CrossfadeSide::None)
                                      : static_cast<int>(core::CrossfadeSide::B));
            break;
        default: break;
    }
}

void LayerStrip::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    const Region region = regionAt(event->pos());
    if (region == Region::Name) {
        startRename();
        return;
    }
    if (region == Region::Transition) {
        bool ok = false;
        const double value = QInputDialog::getDouble(
            this, QStringLiteral("Transition"), QStringLiteral("Transition time (seconds):"),
            model_.transition_secs, 0.0, 10.0, 2, &ok);
        if (ok) emit transitionSecsChanged(static_cast<float>(value));
    }
}

void LayerStrip::leaveEvent(QEvent* event) {
    hovered_ = Region::None;
    update();
    QWidget::leaveEvent(event);
}

void LayerStrip::dragEnterEvent(QDragEnterEvent* event) {
    if (!hasLayerMime(event->mimeData())) {
        event->ignore();
        return;
    }
    const int from = event->mimeData()->data(QLatin1String(kLayerMimeType)).toInt();
    if (from < 0 || from == layer_) {
        event->ignore();
        return;
    }
    dropActive_ = true;
    update();
    event->acceptProposedAction();
}

void LayerStrip::dragMoveEvent(QDragMoveEvent* event) {
    if (!hasLayerMime(event->mimeData())) {
        event->ignore();
        return;
    }
    const int from = event->mimeData()->data(QLatin1String(kLayerMimeType)).toInt();
    if (from < 0 || from == layer_) {
        event->ignore();
        dropActive_ = false;
        update();
        return;
    }
    dropActive_ = true;
    update();
    event->acceptProposedAction();
}

void LayerStrip::dragLeaveEvent(QDragLeaveEvent* event) {
    dropActive_ = false;
    update();
    QWidget::dragLeaveEvent(event);
}

void LayerStrip::dropEvent(QDropEvent* event) {
    dropActive_ = false;
    update();
    if (!hasLayerMime(event->mimeData())) {
        event->ignore();
        return;
    }
    bool ok = false;
    const int from = event->mimeData()->data(QLatin1String(kLayerMimeType)).toInt(&ok);
    if (!ok || from < 0 || from == layer_) {
        event->ignore();
        return;
    }
    event->setDropAction(Qt::MoveAction);
    event->accept();
    emit layerDropped(from, layer_);
}

bool LayerStrip::event(QEvent* event) {
    if (event->type() == QEvent::ToolTip) {
        auto* help = static_cast<QHelpEvent*>(event);
        const QString text = tooltipFor(regionAt(help->pos()));
        if (!text.isEmpty()) QToolTip::showText(help->globalPos(), text, this);
        return true;
    }
    return QWidget::event(event);
}

bool LayerStrip::eventFilter(QObject* watched, QEvent* event) {
    if (watched == nameEdit_ && event->type() == QEvent::KeyPress) {
        auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() == Qt::Key_Escape) {
            renaming_ = false;
            nameEdit_->hide();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void LayerStrip::openBlendMenu() {
    QMenu menu(this);
    for (int i = 0; i < 9; ++i) {
        QAction* action = menu.addAction(QString::fromLatin1(kBlendNames[i]));
        action->setCheckable(true);
        action->setChecked(static_cast<int>(model_.blend) == i);
        connect(action, &QAction::triggered, this, [this, i] { emit blendChanged(i); });
    }
    menu.exec(mapToGlobal(kBlendRect.bottomLeft()));
}

void LayerStrip::openTransitionTimeMenu() {
    static const struct {
        const char* label;
        float secs;
    } kTimes[] = {
        {"0.0 s (Cut)", 0.0f}, {"0.25 s", 0.25f}, {"0.5 s", 0.5f}, {"1.0 s", 1.0f},
        {"2.0 s", 2.0f},       {"4.0 s", 4.0f},   {"8.0 s", 8.0f},
    };
    QMenu menu(this);
    for (const auto& entry : kTimes) {
        QAction* action = menu.addAction(QString::fromLatin1(entry.label));
        action->setCheckable(true);
        action->setChecked(std::fabs(model_.transition_secs - entry.secs) < 0.01f);
        const float secs = entry.secs;
        connect(action, &QAction::triggered, this,
                [this, secs] { emit transitionSecsChanged(secs); });
    }
    menu.addSeparator();
    QAction* custom = menu.addAction(
        QStringLiteral("Custom (%1 s)...").arg(model_.transition_secs, 0, 'f', 2));
    connect(custom, &QAction::triggered, this, [this] {
        bool ok = false;
        const double value = QInputDialog::getDouble(
            this, QStringLiteral("Transition"),
            QStringLiteral("Transition time (seconds):"), model_.transition_secs, 0.0, 10.0,
            2, &ok);
        if (ok) emit transitionSecsChanged(static_cast<float>(value));
    });
    menu.exec(mapToGlobal(adjustedRect(kTransitionRect).bottomLeft()));
}

void LayerStrip::openTransitionMenu() {
    static const core::BlendMode kModes[] = {core::BlendMode::Normal, core::BlendMode::Normal,
                                             core::BlendMode::Add, core::BlendMode::Screen,
                                             core::BlendMode::Multiply};
    QMenu menu(this);
    for (int i = 0; i < 5; ++i) {
        QAction* action = menu.addAction(QString::fromLatin1(kTransitionNames[i]));
        action->setCheckable(true);
        const bool checked = (i == 0) ? !model_.transition_blend
                                      : (model_.transition_blend &&
                                         *model_.transition_blend == kModes[i]);
        action->setChecked(checked);
        connect(action, &QAction::triggered, this, [this, i] { emit transitionBlendChanged(i); });
    }
    menu.exec(mapToGlobal(adjustedRect(kTransitionBlendRect).bottomLeft()));
}

void LayerStrip::openColorMenu(const QPoint& globalPos) {
    QMenu menu(this);
    for (int i = 0; i < 6; ++i) {
        QAction* action = menu.addAction(QStringLiteral("Color %1").arg(i + 1));
        connect(action, &QAction::triggered, this, [this, i] { emit colorChanged(i); });
    }
    menu.exec(globalPos);
}

void LayerStrip::startRename() {
    if (renaming_) return;
    renaming_ = true;
    nameEdit_->setText(QString::fromStdString(model_.name));
    nameEdit_->setGeometry(kNameRect);
    nameEdit_->show();
    nameEdit_->raise();
    nameEdit_->setFocus();
    nameEdit_->selectAll();
}

void LayerStrip::finishRename() {
    if (!renaming_) return;
    renaming_ = false;
    nameEdit_->hide();
}

} // namespace rona::ui
