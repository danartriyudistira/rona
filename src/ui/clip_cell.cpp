#include "ui/clip_cell.h"

#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFileInfo>
#include <QFontMetrics>
#include <QIcon>
#include <QLabel>
#include <QMimeData>
#include <QPainter>
#include <QPushButton>
#include <QResizeEvent>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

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

QColor kindColor(const QString& kind) {
    if (kind == QStringLiteral("GEN")) return QColor("#BF5AF2");
    if (kind == QStringLiteral("IMG")) return QColor("#FF375F");
    if (kind == QStringLiteral("VID")) return QColor("#FF9F0A");
    if (kind == QStringLiteral("CAM")) return QColor("#FF6961");
    if (kind == QStringLiteral("SYP")) return QColor("#5E5CE6");
    if (kind == QStringLiteral("RTR")) return QColor("#30D158");
    return QColor("#8E8E93");
}

QString clipNameText(const QPushButton* title, const QString& name) {
    const int width = title->width() - 46;
    return QFontMetrics(title->font()).elidedText(name, Qt::ElideRight, qMax(10, width));
}

} // namespace

ClipCell::ClipCell(QWidget* parent) : QWidget(parent) {
    setFixedSize(132, 96);
    setAttribute(Qt::WA_Hover, true);
    setAcceptDrops(true);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(2, 2, 2, 2);
    layout->setSpacing(1);

    thumb_ = new QPushButton(this);
    thumb_->setFlat(true);
    thumb_->setCursor(Qt::PointingHandCursor);
    thumb_->setIconSize(QSize(128, 72));
    thumb_->setStyleSheet(QStringLiteral(
        "QPushButton{background:#0D0D0E;border:none;border-radius:3px;color:#6E6E73;"
        "font-size:18px;} QPushButton:hover{background:#141416;}"));
    thumb_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(thumb_, &QPushButton::clicked, this, &ClipCell::playClicked);
    connect(thumb_, &QPushButton::pressed, this, &ClipCell::triggerPressed);
    connect(thumb_, &QPushButton::released, this, &ClipCell::triggerReleased);
    connect(thumb_, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        emit menuRequested(thumb_->mapToGlobal(pos));
    });
    layout->addWidget(thumb_, 76);

    title_ = new QPushButton(this);
    title_->setFlat(true);
    title_->setCursor(Qt::PointingHandCursor);
    title_->setStyleSheet(QStringLiteral(
        "QPushButton{background:#161618;border:none;border-radius:0px;color:#F2F2F7;"
        "font-size:9px;text-align:left;padding:0 4px;} QPushButton:hover{background:#232326;}"));
    title_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(title_, &QPushButton::clicked, this, &ClipCell::playClicked);
    connect(title_, &QPushButton::pressed, this, &ClipCell::triggerPressed);
    connect(title_, &QPushButton::released, this, &ClipCell::triggerReleased);
    connect(title_, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        emit menuRequested(title_->mapToGlobal(pos));
    });
    layout->addWidget(title_, 18);

    badge_ = new QLabel(thumb_);
    badge_->setStyleSheet(QStringLiteral(
        "background:rgba(0,0,0,0.62);border-radius:2px;padding:1px 3px;font-size:7px;"
        "font-weight:700;letter-spacing:0.5px;"));
    badge_->hide();

    dot_ = new QLabel(thumb_);
    dot_->setFixedSize(7, 7);
    dot_->setStyleSheet(QStringLiteral("background:#4FE6DA;border-radius:3px;"));
    dot_->hide();

    queueBadge_ = new QLabel(QStringLiteral("Q"), thumb_);
    queueBadge_->setStyleSheet(QStringLiteral(
        "background:#FF9F0A;color:#0E0E10;border-radius:2px;padding:0 3px;font-size:8px;"
        "font-weight:700;"));
    queueBadge_->hide();

    previewHint_ = new QLabel(QStringLiteral("PREVIEW"), title_);
    previewHint_->setStyleSheet(
        QStringLiteral("color:#8E8E93;font-size:7px;letter-spacing:0.5px;background:transparent;"));
    previewHint_->setAttribute(Qt::WA_TransparentForMouseEvents);
    previewHint_->hide();
}

void ClipCell::setClip(bool hasClip, const QString& name, const QString& kind,
                       const QPixmap& thumbnail) {
    hasClip_ = hasClip;
    kind_ = kind;
    title_->setText(QString());
    if (!hasClip) {
        thumb_->setIcon(QIcon());
        thumb_->setText(QStringLiteral("+"));
        badge_->hide();
        dot_->hide();
        queueBadge_->hide();
        previewHint_->hide();
        applyStyle();
        return;
    }

    thumb_->setText(QString());
    if (!thumbnail.isNull()) {
        QPixmap scaled = thumbnail.scaled(128, 72, Qt::KeepAspectRatioByExpanding,
                                          Qt::SmoothTransformation);
        const QRect crop((scaled.width() - 128) / 2, (scaled.height() - 72) / 2, 128, 72);
        thumb_->setIcon(QIcon(scaled.copy(crop)));
    } else {
        thumb_->setIcon(QIcon());
        thumb_->setText(QString());
    }
    title_->setText(clipNameText(title_, name));
    previewHint_->show();

    badge_->setText(kind);
    badge_->setStyleSheet(QStringLiteral(
                              "background:rgba(0,0,0,0.62);border-radius:2px;padding:1px 3px;"
                              "font-size:7px;font-weight:700;letter-spacing:0.5px;color:%1;")
                              .arg(kindColor(kind).name()));
    badge_->show();
    applyStyle();
}

void ClipCell::setState(bool active, bool queued, bool preview, bool selected, bool error) {
    active_ = active;
    queued_ = queued;
    preview_ = preview;
    selected_ = selected;
    error_ = error;
    dot_->setVisible(active);
    queueBadge_->setVisible(queued);
    applyStyle();
}

void ClipCell::setColorTag(int color) {
    if (colorTag_ == color) return;
    colorTag_ = color;
    update();
}

void ClipCell::applyStyle() {
    QString titleColor = QStringLiteral("#F2F2F7");
    QString titleBackground = QStringLiteral("#161618");
    if (active_) {
        titleColor = QStringLiteral("#4FE6DA");
        titleBackground = QStringLiteral("rgba(79,230,218,0.16)");
    } else if (selected_) {
        titleBackground = QStringLiteral("#232326");
    }
    title_->setStyleSheet(
        QStringLiteral("QPushButton{background:%1;border:none;color:%2;font-size:9px;"
                       "text-align:left;padding:0 4px;} QPushButton:hover{background:#232326;}")
            .arg(titleBackground, titleColor));
    update();
}

void ClipCell::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    QColor border("#353538");
    qreal width = 1.0;
    Qt::PenStyle style = Qt::SolidLine;
    if (dropActive_) {
        border = QColor("#4FE6DA");
        width = 2.0;
        style = Qt::DashLine;
    } else if (error_) {
        border = QColor("#FF453A");
        width = 2.0;
    } else if (queued_) {
        border = QColor("#FF9F0A");
        width = 2.0;
    } else if (active_) {
        border = QColor("#4FE6DA");
        width = 2.0;
    } else if (selected_) {
        border = QColor("#FFFFFF");
        width = 2.0;
    } else if (preview_) {
        border = QColor("#FF9AD5");
        width = 2.0;
        style = Qt::DashLine;
    }

    QPen pen(border, width);
    pen.setStyle(style);
    painter.setPen(pen);
    painter.setBrush(dropActive_ ? QColor("#10201E") : QColor("#161618"));
    painter.drawRoundedRect(rect().adjusted(1, 1, -1, -1), 5, 5);

    if (colorTag_ > 0) {
        static const char* kTagColors[] = {"#FF453A", "#FF9F0A", "#FFD60A", "#30D158",
                                           "#4FE6DA", "#0A84FF", "#BF5AF2", "#FF375F"};
        const int index = std::clamp(colorTag_ - 1, 0, 7);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(kTagColors[index]));
        painter.drawRoundedRect(QRectF(4.0, 3.0, rect().width() - 8.0, 3.0), 1.5, 1.5);
    }
}

void ClipCell::dragEnterEvent(QDragEnterEvent* event) {
    const bool source = hasSourceMime(event->mimeData());
    // A dragged source only lands on an empty cell; files may replace a clip.
    const bool accepted = source ? !hasClip_ : acceptsFiles(event->mimeData());
    if (!accepted) {
        event->ignore();
        return;
    }
    dropActive_ = true;
    update();
    event->acceptProposedAction();
}

void ClipCell::dragMoveEvent(QDragMoveEvent* event) {
    const bool source = hasSourceMime(event->mimeData());
    const bool accepted = source ? !hasClip_ : acceptsFiles(event->mimeData());
    if (!accepted) {
        event->ignore();
        return;
    }
    event->acceptProposedAction();
}

void ClipCell::dragLeaveEvent(QDragLeaveEvent* event) {
    dropActive_ = false;
    update();
    event->accept();
}

void ClipCell::dropEvent(QDropEvent* event) {
    dropActive_ = false;
    update();

    const QString sourceId =
        QString::fromUtf8(event->mimeData()->data(QLatin1String(kSourceMimeType)));
    if (!sourceId.isEmpty()) {
        if (hasClip_) {
            event->ignore();
            return;
        }
        event->acceptProposedAction();
        emit sourceDropped(sourceId);
        return;
    }

    const QStringList files = localFiles(event->mimeData());
    if (files.isEmpty()) {
        event->ignore();
        return;
    }
    event->acceptProposedAction();
    emit filesDropped(files);
}

void ClipCell::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    const int thumbWidth = thumb_->width();
    badge_->move(4, 3);
    badge_->adjustSize();
    dot_->move(thumbWidth - 12, 5);
    queueBadge_->move(thumbWidth - 18, 3);
    queueBadge_->adjustSize();
    previewHint_->move(title_->width() - 46, (title_->height() - 12) / 2);
    previewHint_->adjustSize();
}

} // namespace rona::ui
