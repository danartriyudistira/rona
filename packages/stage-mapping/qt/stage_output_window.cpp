#include "stage_output_window.h"

#include <QFont>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QPainter>
#include <QScreen>
#include <QStringList>
#include <QWindow>

#include <algorithm>
#include <chrono>

namespace rona::stage {

StageOutputWindow::StageOutputWindow(uint64_t displayId, QWidget* parent)
    : QWidget(parent, Qt::Window), displayId_(displayId) {
    setAttribute(Qt::WA_DeleteOnClose, false);
    setAttribute(Qt::WA_OpaquePaintEvent, true);
    setFocusPolicy(Qt::StrongFocus);
    setWindowTitle(QStringLiteral("Rona Stage Output"));
}

void StageOutputWindow::setStageFrame(Image frame) {
    if (!frame.valid()) return;
    const qint64 nowNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
                             std::chrono::steady_clock::now().time_since_epoch())
                             .count();
    frameTimesNs_.push_back(nowNs);
    while (frameTimesNs_.size() > 120 ||
           (!frameTimesNs_.empty() && nowNs - frameTimesNs_.front() > 2000000000LL))
        frameTimesNs_.pop_front();
    QImage converted(frame.width, frame.height, QImage::Format_RGBA8888);
    if (converted.isNull()) return;
    for (int y = 0; y < frame.height; ++y) {
        std::copy_n(frame.rgba.data() + static_cast<size_t>(y) * frame.width * 4, frame.width * 4,
                    converted.scanLine(y));
    }
    image_ = std::move(converted);
    update();
}

void StageOutputWindow::clearFrame() {
    image_ = QImage();
    frameTimesNs_.clear();
    update();
}

void StageOutputWindow::openOnScreen(QScreen* screen, bool fullscreen) {
    fullscreen_ = fullscreen;
    if (screen) {
        setGeometry(screen->geometry());
        if (fullscreen) {
            setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
            showFullScreen();
        } else {
            setWindowFlags(Qt::Window);
            const QRect geometry = screen->geometry();
            resize(std::max(320, geometry.width() / 2), std::max(180, geometry.height() / 2));
            show();
        }
    } else {
        resize(640, 360);
        show();
    }
}

void StageOutputWindow::setDisplayName(const QString& name) {
    setWindowTitle(QStringLiteral("Rona Stage Output - %1").arg(name));
}

void StageOutputWindow::setRenderInfo(bool enabled, const QString& caption) {
    renderInfo_ = enabled;
    renderInfoCaption_ = caption;
    update();
}

double StageOutputWindow::measuredFps() const {
    if (frameTimesNs_.size() < 2) return 0.0;
    const double span = static_cast<double>(frameTimesNs_.back() - frameTimesNs_.front()) / 1e9;
    if (span <= 0.0) return 0.0;
    return static_cast<double>(frameTimesNs_.size() - 1) / span;
}

void StageOutputWindow::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.fillRect(rect(), Qt::black);
    if (!image_.isNull()) {
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        painter.drawImage(rect(), image_);
    }
    if (!renderInfo_) return;
    QStringList lines;
    if (!renderInfoCaption_.isEmpty()) lines << renderInfoCaption_.split(QLatin1Char('\n'));
    lines << QStringLiteral("Resolution: %1 x %2")
                 .arg(image_.isNull() ? 0 : image_.width())
                 .arg(image_.isNull() ? 0 : image_.height());
    lines << QStringLiteral("Draw FPS: %1").arg(measuredFps(), 0, 'f', 1);
    lines << QStringLiteral("Output: %1").arg(windowTitle());
    QFont font(QStringLiteral("Consolas"));
    font.setPixelSize(14);
    painter.setFont(font);
    const QFontMetrics metrics(font);
    int maxW = 0;
    for (const QString& line : lines) maxW = std::max(maxW, metrics.horizontalAdvance(line));
    const int lineH = metrics.lineSpacing();
    const QRect box(12, 12, maxW + 20, lineH * lines.size() + 16);
    painter.fillRect(box, QColor(0, 0, 0, 175));
    painter.setPen(QColor(255, 255, 255));
    int y = box.top() + 8 + metrics.ascent();
    for (const QString& line : lines) {
        painter.drawText(box.left() + 10, y, line);
        y += lineH;
    }
}

void StageOutputWindow::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape) {
        if (fullscreen_) {
            fullscreen_ = false;
            setWindowFlags(Qt::Window);
            showNormal();
        } else {
            hide();
        }
        return;
    }
    QWidget::keyPressEvent(event);
}

void StageOutputWindow::mouseDoubleClickEvent(QMouseEvent*) {
    fullscreen_ = !fullscreen_;
    if (fullscreen_) {
        QScreen* target = this->screen();
        if (!target && windowHandle()) target = windowHandle()->screen();
        if (target) {
            setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
            setGeometry(target->geometry());
            showFullScreen();
        }
    } else {
        setWindowFlags(Qt::Window);
        showNormal();
    }
}

} // namespace rona::stage
