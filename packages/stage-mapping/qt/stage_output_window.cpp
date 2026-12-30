#include "stage_output_window.h"

#include <QKeyEvent>
#include <QPainter>
#include <QScreen>
#include <QWindow>

#include <algorithm>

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

void StageOutputWindow::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.fillRect(rect(), Qt::black);
    if (!image_.isNull()) {
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        painter.drawImage(rect(), image_);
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
