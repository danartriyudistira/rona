#include "rona/ui/clip_cell.h"

#include <QApplication>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFileInfo>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QUrl>

#include <algorithm>
#include <cstdio>
#include "rona/ui/layout_metrics.h"
#include "rona/ui/theme.h"

namespace rona::ui {
namespace {

QStringList localFiles(const QMimeData* mime) {
    QStringList files;
    if (!mime || !mime->hasUrls()) return files;
    for (const QUrl& url : mime->urls()) {
        if (!url.isLocalFile()) continue;
        const QString path = url.toLocalFile();
        if (QFileInfo(path).isFile()) files.append(path);
    }
    return files;
}

bool acceptsFiles(const QMimeData* mime) {
    if (!mime || !mime->hasUrls()) return false;
    for (const QUrl& url : mime->urls())
        if (url.isLocalFile() && QFileInfo(url.toLocalFile()).isFile()) return true;
    return false;
}

bool hasSourceMime(const QMimeData* mime) {
    return mime && mime->hasFormat(QLatin1String(kSourceMimeType));
}

bool hasEffectMime(const QMimeData* mime) {
    return mime && mime->hasFormat(QLatin1String(kEffectMimeType));
}

bool hasClipMime(const QMimeData* mime) {
    return mime && mime->hasFormat(QLatin1String(kClipMimeType));
}

QColor kindColor(const QString& kind) {
    if (kind == QStringLiteral("MIDI")) return ui::themedColor("#80FFD2");
    if (kind == QStringLiteral("GEN")) return ui::themedColor("#BF5AF2");
    if (kind == QStringLiteral("IMG")) return ui::themedColor("#FF375F");
    if (kind == QStringLiteral("VID")) return ui::themedColor("#FF9F0A");
    if (kind == QStringLiteral("CAM")) return ui::themedColor("#FF6961");
    if (kind == QStringLiteral("SYP")) return ui::themedColor("#5E5CE6");
    if (kind == QStringLiteral("RTR")) return ui::themedColor("#30D158");
    if (kind == QStringLiteral("RND")) return ui::themedColor("#80FFD2");
    return ui::themedColor("#C8C8C8");
}

} // namespace

ClipCell::ClipCell(QWidget* parent) : QWidget(parent) {
    setFixedSize(metrics::kCellWidth, metrics::kCellHeight);
    setAttribute(Qt::WA_Hover, true);
    setAcceptDrops(true);
    setCursor(Qt::PointingHandCursor);

    nameEdit_ = new QLineEdit(this);
    nameEdit_->setGeometry(0, metrics::kThumbHeight, metrics::kCellWidth,
                           metrics::kTitleHeight);
    ui::applyStoredStyle(nameEdit_, QStringLiteral(
        "QLineEdit{background:#101210;color:#FFFFFF;border:1px solid #80FFD2;"
        "font-size:12px;padding-left:4px;}"));
    nameEdit_->hide();
    nameEdit_->installEventFilter(this);
    connect(nameEdit_, &QLineEdit::editingFinished, this, [this] {
        if (!renaming_) return;
        renaming_ = false;
        const QString text = nameEdit_->text().trimmed();
        nameEdit_->hide();
        if (!text.isEmpty() && text != name_) emit renameSubmitted(text);
    });
}

void ClipCell::setGridPosition(int layer, int column) {
    layer_ = layer;
    column_ = column;
}

void ClipCell::setClip(bool hasClip, const QString& name, const QString& kind,
                       const QPixmap& thumbnail) {
    // The grid refreshes every cell on every state change; skipping identical writes avoids
    // repainting the whole grid for a single trigger or thumbnail.
    if (hasClip_ == hasClip && name_ == name && kind_ == kind &&
        thumbnail_.cacheKey() == thumbnail.cacheKey() &&
        (hasClip || (!preview_ && !selected_ && !error_)))
        return;
    hasClip_ = hasClip;
    name_ = name;
    kind_ = kind;
    thumbnail_ = thumbnail;
    if (hasClip_ && !thumbnail_.isNull()) {
        scaledThumbnail_ = thumbnail_.scaled(QSize(metrics::kCellWidth, metrics::kThumbHeight),
                                             Qt::KeepAspectRatio, Qt::SmoothTransformation);
    } else {
        scaledThumbnail_ = QPixmap();
    }
    if (!hasClip_) {
        preview_ = false;
        selected_ = false;
        error_ = false;
    }
    updateTooltip();
    update();
}

void ClipCell::setThumbnail(const QPixmap& thumbnail) {
    if (thumbnail_.cacheKey() == thumbnail.cacheKey()) return;
    thumbnail_ = thumbnail;
    if (hasClip_ && !thumbnail_.isNull()) {
        scaledThumbnail_ = thumbnail_.scaled(QSize(metrics::kCellWidth, metrics::kThumbHeight),
                                             Qt::KeepAspectRatio, Qt::SmoothTransformation);
    } else {
        scaledThumbnail_ = QPixmap();
    }
    update();
}

void ClipCell::setState(bool active, bool queued, bool preview, bool selected, bool error) {
    if (active_ == active && queued_ == queued && preview_ == preview &&
        selected_ == selected && error_ == error)
        return;
    active_ = active;
    queued_ = queued;
    preview_ = preview;
    selected_ = selected;
    error_ = error;
    updateTooltip();
    update();
}

void ClipCell::setDimmed(bool dimmed) {
    if (dimmed_ == dimmed) return;
    dimmed_ = dimmed;
    update();
}

void ClipCell::setColorTag(int color) {
    if (colorTag_ == color) return;
    colorTag_ = color;
    update();
}

void ClipCell::updateTooltip() {
    if (!hasClip_) {
        setToolTip(QStringLiteral("Empty slot"));
        return;
    }
    QString state = QStringLiteral("loaded");
    if (error_) state = QStringLiteral("error");
    else if (queued_) state = QStringLiteral("queued");
    else if (active_) state = QStringLiteral("playing");
    else if (preview_ || selected_) state = QStringLiteral("selected");
    setToolTip(QStringLiteral("%1 - %2").arg(name_, state));
}

ClipCell::Region ClipCell::regionAt(const QPoint& point) const {
    if (point.y() < metrics::kThumbHeight) return Region::Thumbnail;
    if (point.y() < metrics::kCellHeight) return Region::Title;
    return Region::None;
}

void ClipCell::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, false);
    if (dimmed_) painter.setOpacity(0.45);

    const QRect thumb(0, 0, metrics::kCellWidth, metrics::kThumbHeight);
    const QRect title(0, metrics::kThumbHeight, metrics::kCellWidth, metrics::kTitleHeight);
    const QColor accent = token("accent");

    painter.fillRect(thumb, token("bg.cell"));

    if (hasClip_ && !scaledThumbnail_.isNull()) {
        const QPoint topLeft(thumb.x() + (thumb.width() - scaledThumbnail_.width()) / 2,
                             thumb.y() + (thumb.height() - scaledThumbnail_.height()) / 2);
        painter.drawPixmap(topLeft, scaledThumbnail_);
    }

    if (colorTag_ > 0) {
        static const char* kTagColors[] = {"#FF453A", "#FF9F0A", "#FFD60A", "#30D158",
                                           "#80FFD2", "#0A84FF", "#BF5AF2", "#FF375F"};
        painter.fillRect(QRect(4, 3, metrics::kCellWidth - 8, 2),
                         ui::themedColor(kTagColors[std::clamp(colorTag_ - 1, 0, 7)]));
    }

    if (dropActive_) painter.fillRect(thumb, ui::themedColor("#10201E"));
    else if (hover_) painter.fillRect(thumb, ui::themedColor(QColor(255, 255, 255, 10)));

    // Borders: error > queued > playing; selected adds a white outline when it is not
    // already the preview (the preview uses the green title bar).
    if (error_) {
        painter.setPen(QPen(token("error"), 2));
        painter.drawRect(thumb.adjusted(1, 1, -1, -1));
    } else if (queued_) {
        painter.setPen(QPen(token("queue"), 2));
        painter.drawRect(thumb.adjusted(1, 1, -1, -1));
    } else if (active_) {
        painter.setPen(QPen(accent, 2));
        painter.drawRect(thumb.adjusted(1, 1, -1, -1));
    } else if (selected_ && !preview_) {
        painter.setPen(QPen(token("text.primary"), 1));
        painter.drawRect(thumb.adjusted(1, 1, -1, -1));
    } else if (hover_) {
        painter.setPen(QPen(token("line.subtle"), 1));
        painter.drawRect(thumb.adjusted(1, 1, -1, -1));
    }
    if (dropActive_) {
        QPen pen(dropSwap_ ? token("text.primary") : accent, 2);
        pen.setStyle(dropSwap_ ? Qt::SolidLine : Qt::DashLine);
        painter.setPen(pen);
        painter.drawRect(thumb.adjusted(1, 1, -1, -1));
    }

    const bool previewTitle = preview_ && hasClip_;
    painter.fillRect(title, previewTitle ? accent : token("bg.grid"));
    if (previewTitle) painter.fillRect(QRect(0, title.top() - 2, title.width(), 2), accent);

    QFont font = painter.font();
    font.setPixelSize(metrics::kFontMd);
    font.setWeight(QFont::Normal);
    painter.setFont(font);
    painter.setPen(previewTitle ? token("text.onAccent") : token("text.primary"));
    const QFontMetrics fm(font);
    const QString text = fm.elidedText(name_, Qt::ElideRight, title.width() - 10);
    painter.drawText(title.adjusted(6, 0, -4, 0), Qt::AlignVCenter | Qt::AlignLeft, text);

    if (hasClip_) {
        QFont badgeFont = font;
        badgeFont.setPixelSize(metrics::kFontXs);
        badgeFont.setBold(true);
        painter.setFont(badgeFont);
        const QFontMetrics bfm(badgeFont);
        const int badgeWidth = bfm.horizontalAdvance(kind_) + 6;
        const QRect badge(thumb.x() + 4, thumb.y() + 3, badgeWidth, 12);
        painter.fillRect(badge, ui::themedColor(QColor(0, 0, 0, 158)));
        painter.setPen(kindColor(kind_));
        painter.drawText(badge, Qt::AlignCenter, kind_);
    }

    if (queued_) {
        const QRect badge(thumb.right() - 15, thumb.top() + 3, 12, 12);
        painter.fillRect(badge, token("queue"));
        QFont qf = font;
        qf.setPixelSize(metrics::kFontXs);
        qf.setBold(true);
        painter.setFont(qf);
        painter.setPen(token("text.onAccent"));
        painter.drawText(badge, Qt::AlignCenter, QStringLiteral("Q"));
    }
    if (error_) {
        const QRect badge(thumb.right() - 15, thumb.top() + 3, 12, 12);
        painter.fillRect(badge, token("error"));
        painter.setPen(token("text.primary"));
        painter.drawText(badge, Qt::AlignCenter, QStringLiteral("!"));
    }
}

void ClipCell::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::RightButton) {
        emit menuRequested(event->globalPosition().toPoint());
        return;
    }
    if (event->button() != Qt::LeftButton) return;
    pressed_ = true;
    suppressClick_ = false;
    triggerHeld_ = false;
    pressPos_ = event->pos();
    const Region region = regionAt(event->pos());
    dragReady_ = hasClip_ && layer_ >= 0 && column_ >= 0 && region == Region::Title;
    if (region == Region::Thumbnail) {
        triggerHeld_ = true;
        emit triggerPressed();
    }
}

void ClipCell::mouseMoveEvent(QMouseEvent* event) {
    if (!dragReady_ || !(QGuiApplication::mouseButtons() & Qt::LeftButton)) return;
    if ((event->pos() - pressPos_).manhattanLength() < QApplication::startDragDistance()) return;

    dragReady_ = false;
    pressed_ = false;
    if (!hasClip_ || layer_ < 0 || column_ < 0) return;

    auto* drag = new QDrag(this);
    auto* mime = new QMimeData();
    mime->setData(QLatin1String(kClipMimeType),
                  QByteArray::number(layer_) + "," + QByteArray::number(column_));
    drag->setMimeData(mime);
    const QPixmap preview = grab();
    drag->setPixmap(preview);
    drag->setHotSpot(event->pos());
    suppressClick_ = true;
    drag->exec(Qt::MoveAction);
    suppressClick_ = true;
    pressed_ = false;
    update();
}

void ClipCell::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    if (suppressClick_) {
        suppressClick_ = false;
        pressed_ = false;
        dragReady_ = false;
        if (triggerHeld_) {
            triggerHeld_ = false;
            emit triggerReleased();
        }
        return;
    }
    const bool wasPressed = pressed_;
    pressed_ = false;
    dragReady_ = false;
    if (triggerHeld_) {
        triggerHeld_ = false;
        emit triggerReleased();
    }
    if (!wasPressed || !rect().contains(event->pos())) return;
    switch (regionAt(event->pos())) {
        case Region::Thumbnail:
            if (QGuiApplication::keyboardModifiers() & Qt::ShiftModifier)
                emit previewClicked();
            else
                emit playClicked();
            break;
        case Region::Title:
            emit previewClicked();
            break;
        default:
            break;
    }
}

void ClipCell::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    switch (regionAt(event->pos())) {
        case Region::Thumbnail: emit openRequested(); break;
        case Region::Title: startRename(); break;
        default: break;
    }
}

void ClipCell::enterEvent(QEnterEvent* event) {
    hover_ = true;
    update();
    QWidget::enterEvent(event);
}

void ClipCell::leaveEvent(QEvent* event) {
    hover_ = false;
    if (pressed_) {
        pressed_ = false;
        if (triggerHeld_) {
            triggerHeld_ = false;
            emit triggerReleased();
        }
    }
    update();
    QWidget::leaveEvent(event);
}

void ClipCell::startRename() {
    if (!hasClip_ || renaming_) return;
    renaming_ = true;
    nameEdit_->setText(name_);
    nameEdit_->setGeometry(0, metrics::kThumbHeight, metrics::kCellWidth,
                           metrics::kTitleHeight);
    nameEdit_->show();
    nameEdit_->raise();
    nameEdit_->setFocus();
    nameEdit_->selectAll();
}

bool ClipCell::eventFilter(QObject* watched, QEvent* event) {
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

void ClipCell::dragEnterEvent(QDragEnterEvent* event) {
    const bool clip = hasClipMime(event->mimeData());
    const bool source = hasSourceMime(event->mimeData());
    const bool effect = hasEffectMime(event->mimeData());
    const bool accepted =
        clip ? true : source ? true : effect ? hasClip_ : acceptsFiles(event->mimeData());
    if (!accepted) {
        event->ignore();
        return;
    }
    dropActive_ = true;
    dropSwap_ = clip && hasClip_;
    update();
    event->acceptProposedAction();
}

void ClipCell::dragMoveEvent(QDragMoveEvent* event) {
    const bool clip = hasClipMime(event->mimeData());
    const bool source = hasSourceMime(event->mimeData());
    const bool effect = hasEffectMime(event->mimeData());
    const bool accepted =
        clip ? true : source ? true : effect ? hasClip_ : acceptsFiles(event->mimeData());
    if (!accepted) {
        event->ignore();
        return;
    }
    dropSwap_ = clip && hasClip_;
    event->acceptProposedAction();
}

void ClipCell::dragLeaveEvent(QDragLeaveEvent* event) {
    dropActive_ = false;
    dropSwap_ = false;
    update();
    QWidget::dragLeaveEvent(event);
}

void ClipCell::dropEvent(QDropEvent* event) {
    dropActive_ = false;
    dropSwap_ = false;
    update();
    if (hasClipMime(event->mimeData())) {
        const QByteArray payload = event->mimeData()->data(QLatin1String(kClipMimeType));
        const QList<QByteArray> parts = payload.split(',');
        if (parts.size() == 2) {
            bool okFrom = false;
            bool okTo = false;
            const int fromLayer = parts[0].toInt(&okFrom);
            const int fromColumn = parts[1].toInt(&okTo);
            if (okFrom && okTo && layer_ >= 0 && column_ >= 0) {
                event->setDropAction(Qt::MoveAction);
                event->accept();
                emit clipDropped(fromLayer, fromColumn, layer_, column_);
                return;
            }
        }
        event->ignore();
        return;
    }
    if (hasEffectMime(event->mimeData())) {
        const QString fxToken =
            QString::fromUtf8(event->mimeData()->data(QLatin1String(kEffectMimeType)));
        if (!fxToken.isEmpty() && hasClip_) {
            event->acceptProposedAction();
            emit effectDropped(fxToken);
        }
        return;
    }
    if (hasSourceMime(event->mimeData())) {
        const QString id = QString::fromUtf8(event->mimeData()->data(QLatin1String(kSourceMimeType)));
        if (!id.isEmpty()) {
            event->acceptProposedAction();
            emit sourceDropped(id);
        }
        return;
    }
    const QStringList files = localFiles(event->mimeData());
    if (!files.isEmpty()) {
        event->acceptProposedAction();
        emit filesDropped(files);
    }
}

} // namespace rona::ui
