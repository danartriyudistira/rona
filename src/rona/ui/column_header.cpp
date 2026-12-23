#include "rona/ui/column_header.h"

#include <QFontMetrics>
#include <QMouseEvent>
#include <QPainter>
#include <QPolygonF>

#include "rona/ui/layout_metrics.h"
#include "rona/ui/theme.h"

namespace rona::ui {

ColumnHeader::ColumnHeader(int column, QWidget* parent) : QWidget(parent), column_(column) {
    setFixedSize(metrics::kCellWidth, metrics::kHeaderHeight);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover, true);
    name_ = QStringLiteral("Column %1").arg(column + 1);
    setToolTip(QStringLiteral("Trigger %1 (right-click for column menu)").arg(name_));
}

void ColumnHeader::setState(bool active, bool queued, bool selected) {
    if (active_ == active && queued_ == queued && selected_ == selected) return;
    active_ = active;
    queued_ = queued;
    selected_ = selected;
    update();
}

void ColumnHeader::setName(const QString& name) {
    QString display = name.trimmed().isEmpty()
                          ? QStringLiteral("Column %1").arg(column_ + 1)
                          : name;
    display.replace(QLatin1Char('#'), QString::number(column_ + 1));
    if (name_ == display) return;
    name_ = display;
    setToolTip(QStringLiteral("Trigger %1 (right-click for column menu)").arg(name_));
    update();
}

void ColumnHeader::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const QRect trigger(0, 0, width(), metrics::kHeaderTriggerHeight);
    const QRect name(0, metrics::kHeaderTriggerHeight, width(), metrics::kHeaderNameHeight);
    const QColor accent = token("accent");
    const QColor queue = token("queue");

    QColor triggerBg = token("bg.headerTrigger");
    if (hover_) triggerBg = triggerBg.lighter(115);
    painter.fillRect(trigger, triggerBg);

    QColor nameBg = token("bg.grid");
    QColor nameFg = token("text.primary");
    if (active_) {
        nameBg = accent;
        nameFg = token("text.onAccent");
    } else if (queued_) {
        nameBg = queue;
        nameFg = token("text.onAccent");
    } else if (selected_) {
        nameBg = token("bg.grid").lighter(108);
    }
    if (pressed_) nameBg = nameBg.lighter(92);
    painter.fillRect(name, nameBg);
    painter.fillRect(QRect(0, metrics::kHeaderTriggerHeight, width(), 1), Qt::black);

    painter.setPen(Qt::NoPen);
    if (active_) {
        painter.setBrush(accent);
        QPolygonF triangle;
        triangle << QPointF(width() / 2.0 - 4.0, trigger.center().y() - 4.0)
                 << QPointF(width() / 2.0 - 4.0, trigger.center().y() + 4.0)
                 << QPointF(width() / 2.0 + 4.0, trigger.center().y());
        painter.drawPolygon(triangle);
    } else {
        painter.setBrush(token("text.primary"));
        painter.drawRect(QRectF(width() / 2.0 - 2.5, trigger.center().y() - 2.5, 5.0, 5.0));
    }

    QFont font = painter.font();
    font.setPixelSize(metrics::kFontMd);
    painter.setFont(font);
    painter.setPen(nameFg);
    const QFontMetrics fm(font);
    const QString label = name_.isEmpty() ? QStringLiteral("Column %1").arg(column_ + 1) : name_;
    const QString text = fm.elidedText(label, Qt::ElideRight, width() - 8);
    painter.drawText(name, Qt::AlignCenter, text);
}

void ColumnHeader::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::RightButton) {
        emit selected();
        emit menuRequested(event->globalPosition().toPoint());
        event->accept();
        return;
    }
    if (event->button() != Qt::LeftButton) return;
    pressed_ = true;
    update();
}

void ColumnHeader::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    pressed_ = false;
    update();
    if (rect().contains(event->pos())) {
        emit selected();
        emit triggered();
    }
}

void ColumnHeader::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && event->position().y() >= metrics::kHeaderTriggerHeight) {
        emit selected();
        emit renameRequested();
        event->accept();
        return;
    }
    QWidget::mouseDoubleClickEvent(event);
}

void ColumnHeader::enterEvent(QEnterEvent* event) {
    hover_ = true;
    update();
    QWidget::enterEvent(event);
}

void ColumnHeader::leaveEvent(QEvent* event) {
    hover_ = false;
    pressed_ = false;
    update();
    QWidget::leaveEvent(event);
}

} // namespace rona::ui
