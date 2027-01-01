#include "stage_output_window.h"

#include <QEvent>
#include <QFont>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QScreen>
#include <QShowEvent>
#include <QStringList>
#include <QTimer>
#include <QWindow>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

#include "stage_gpu_renderer.h"

namespace rona::stage {

StageOutputWindow::StageOutputWindow(uint64_t displayId, QWidget* parent)
    : QWidget(parent, Qt::Window), displayId_(displayId) {
    setAttribute(Qt::WA_DeleteOnClose, false);
    setAttribute(Qt::WA_OpaquePaintEvent, true);
    setFocusPolicy(Qt::StrongFocus);
    setWindowTitle(QStringLiteral("Rona Display Output"));
}

StageOutputWindow::~StageOutputWindow() { gpuDisplay_.detach(); }

void StageOutputWindow::setGpuBackend(std::shared_ptr<StageGpuRenderer> gpu, uint64_t screenId) {
    gpu_ = std::move(gpu);
    gpuScreenId_ = screenId;
    if (!gpu_) return;
    // libobs owns the pixels of this native window; Qt must not paint over them.
    setAttribute(Qt::WA_NativeWindow, true);
    setAttribute(Qt::WA_PaintOnScreen, true);
    setAttribute(Qt::WA_OpaquePaintEvent, true);
    setAttribute(Qt::WA_NoSystemBackground, true);
    gpuOverlayKey_ = "stage-output-window:" + std::to_string(displayId_);
    gpuDisplay_.setDraw([this](int viewW, int viewH) {
        const qint64 nowNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                 std::chrono::steady_clock::now().time_since_epoch())
                                 .count();
        {
            std::lock_guard<std::mutex> lock(frameTimesMutex_);
            frameTimesNs_.push_back(nowNs);
            while (frameTimesNs_.size() > 120 ||
                   (!frameTimesNs_.empty() && nowNs - frameTimesNs_.front() > 2000000000LL))
                frameTimesNs_.pop_front();
        }
        if (!gpu_) return;
        gpu_->drawView(gpuOverlayKey_, StageGpuView::ScreenOutput, gpuScreenId_, viewW, viewH,
                       0.0f);
    });
    rebuildGpuOverlay();
}

void StageOutputWindow::update() {
    if (gpu_) {
        rebuildGpuOverlay();
        return;
    }
    QWidget::update();
}

void StageOutputWindow::setStageFrame(Image frame) {
    if (gpu_ || !frame.valid()) return;
    const qint64 nowNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
                             std::chrono::steady_clock::now().time_since_epoch())
                             .count();
    {
        std::lock_guard<std::mutex> lock(frameTimesMutex_);
        frameTimesNs_.push_back(nowNs);
        while (frameTimesNs_.size() > 120 ||
               (!frameTimesNs_.empty() && nowNs - frameTimesNs_.front() > 2000000000LL))
            frameTimesNs_.pop_front();
    }
    QImage converted(frame.width, frame.height, QImage::Format_RGBA8888);
    if (converted.isNull()) return;
    for (int y = 0; y < frame.height; ++y) {
        std::copy_n(frame.rgba.data() + static_cast<size_t>(y) * frame.width * 4,
                    frame.width * 4, converted.scanLine(y));
    }
    image_ = std::move(converted);
    QWidget::update();
}

void StageOutputWindow::clearFrame() {
    {
        std::lock_guard<std::mutex> lock(frameTimesMutex_);
        frameTimesNs_.clear();
    }
    if (gpu_) return;
    image_ = QImage();
    QWidget::update();
}

void StageOutputWindow::paintEvent(QPaintEvent*) {
    if (gpu_) return; // libobs renders directly into this native window
    QPainter painter(this);
    painter.fillRect(rect(), Qt::black);
    if (!image_.isNull()) {
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        painter.drawImage(rect(), image_);
    }
    if (!renderInfo_) return;
    QStringList lines;
    if (!renderInfoCaption_.isEmpty()) lines << renderInfoCaption_.split(QLatin1Char('\n'));
    const int resW = resolutionW_ > 0 ? resolutionW_ : (image_.isNull() ? 0 : image_.width());
    const int resH = resolutionH_ > 0 ? resolutionH_ : (image_.isNull() ? 0 : image_.height());
    lines << QStringLiteral("Resolution: %1 x %2").arg(resW).arg(resH);
    lines << QStringLiteral("Draw FPS: %1").arg(measuredFps(), 0, 'f', 1);
    lines << QStringLiteral("Output: %1").arg(windowTitle());
    QFont font(QStringLiteral("Consolas"));
    font.setPixelSize(14);
    painter.setFont(font);
    const QFontMetrics metrics(font);
    int maxW = 0;
    for (const QString& line : lines) maxW = std::max(maxW, metrics.horizontalAdvance(line));
    const int lineH = metrics.lineSpacing();
    const QRect box(12, 12, maxW + 20, lineH * static_cast<int>(lines.size()) + 16);
    painter.fillRect(box, QColor(0, 0, 0, 175));
    painter.setPen(QColor(255, 255, 255));
    int y = box.top() + 8 + metrics.ascent();
    for (const QString& line : lines) {
        painter.drawText(box.left() + 10, y, line);
        y += lineH;
    }
}

void StageOutputWindow::ensureGpuDisplay() {
    if (!gpu_ || !isVisible() || width() <= 0 || height() <= 0) return;
    const qreal dpr = devicePixelRatioF();
    const int physW = std::max(1, static_cast<int>(std::lround(width() * dpr)));
    const int physH = std::max(1, static_cast<int>(std::lround(height() * dpr)));
    const unsigned long long handle = static_cast<unsigned long long>(winId());
    if (gpuDisplay_.valid() && gpuWinId_ == handle) {
        gpuDisplay_.resize(physW, physH);
        return;
    }
    gpuWinId_ = handle;
    gpuDisplay_.attach(handle, physW, physH, 0xFF000000u);
}

void StageOutputWindow::rebuildGpuOverlay() {
    if (!gpu_) return;
    if (!renderInfo_ || width() <= 0 || height() <= 0) {
        ++overlayVersion_;
        gpu_->clearOverlay(gpuOverlayKey_);
        return;
    }
    const qreal dpr = devicePixelRatioF();
    const int physW = std::max(1, static_cast<int>(std::lround(width() * dpr)));
    const int physH = std::max(1, static_cast<int>(std::lround(height() * dpr)));
    QImage img(physW, physH, QImage::Format_ARGB32_Premultiplied);
    if (img.isNull()) return;
    img.fill(Qt::transparent);
    {
        QPainter painter(&img);
        painter.scale(dpr, dpr);
        QStringList lines;
        if (!renderInfoCaption_.isEmpty()) lines << renderInfoCaption_.split(QLatin1Char('\n'));
        const int resW = resolutionW_;
        const int resH = resolutionH_;
        lines << QStringLiteral("Resolution: %1 x %2").arg(resW).arg(resH);
        lines << QStringLiteral("Draw FPS: %1").arg(measuredFps(), 0, 'f', 1);
        lines << QStringLiteral("Output: %1").arg(windowTitle());
        QFont font(QStringLiteral("Consolas"));
        font.setPixelSize(14);
        painter.setFont(font);
        const QFontMetrics metrics(font);
        int maxW = 0;
        for (const QString& line : lines)
            maxW = std::max(maxW, metrics.horizontalAdvance(line));
        const int lineH = metrics.lineSpacing();
        const QRect box(12, 12, maxW + 20, lineH * static_cast<int>(lines.size()) + 16);
        painter.fillRect(box, QColor(0, 0, 0, 175));
        painter.setPen(QColor(255, 255, 255));
        int y = box.top() + 8 + metrics.ascent();
        for (const QString& line : lines) {
            painter.drawText(box.left() + 10, y, line);
            y += lineH;
        }
    }
    const QImage rgba = img.convertToFormat(QImage::Format_RGBA8888);
    if (rgba.isNull()) return;
    std::vector<uint8_t> bytes(static_cast<size_t>(physW) * physH * 4);
    for (int y = 0; y < physH; ++y) {
        const uchar* src = rgba.constScanLine(y);
        std::copy_n(src, static_cast<size_t>(physW) * 4,
                    bytes.data() + static_cast<size_t>(y) * physW * 4);
    }
    ++overlayVersion_;
    gpu_->setOverlay(gpuOverlayKey_, physW, physH, overlayVersion_, std::move(bytes));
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
    if (gpu_) {
        ensureGpuDisplay();
        rebuildGpuOverlay();
    }
}

void StageOutputWindow::setDisplayName(const QString& name) {
    if (windowTitle() == QStringLiteral("Rona Display Output - %1").arg(name)) return;
    setWindowTitle(QStringLiteral("Rona Display Output - %1").arg(name));
    if (gpu_ && renderInfo_) rebuildGpuOverlay();
}

void StageOutputWindow::setGpuResolution(int width, int height) {
    if (resolutionW_ == width && resolutionH_ == height) return;
    resolutionW_ = width;
    resolutionH_ = height;
    if (gpu_ && renderInfo_) rebuildGpuOverlay();
}

void StageOutputWindow::setRenderInfo(bool enabled, const QString& caption) {
    if (renderInfo_ == enabled && renderInfoCaption_ == caption) return;
    renderInfo_ = enabled;
    renderInfoCaption_ = caption;
    if (gpu_) {
        rebuildGpuOverlay();
        return;
    }
    QWidget::update();
}

double StageOutputWindow::measuredFps() const {
    std::lock_guard<std::mutex> lock(frameTimesMutex_);
    if (frameTimesNs_.size() < 2) return 0.0;
    const double span = static_cast<double>(frameTimesNs_.back() - frameTimesNs_.front()) / 1e9;
    if (span <= 0.0) return 0.0;
    return static_cast<double>(frameTimesNs_.size() - 1) / span;
}

bool StageOutputWindow::event(QEvent* event) {
    const bool handled = QWidget::event(event);
    if (event->type() == QEvent::WinIdChange && gpu_ && isVisible()) {
        const unsigned long long current = static_cast<unsigned long long>(winId());
        if (current != 0 && current != gpuWinId_) {
            QTimer::singleShot(0, this, [this] {
                if (!gpu_) return;
                gpuDisplay_.detach();
                gpuWinId_ = 0;
                ensureGpuDisplay();
            });
        }
    }
    return handled;
}

void StageOutputWindow::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    ensureGpuDisplay();
    if (gpu_) rebuildGpuOverlay();
}

void StageOutputWindow::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    if (!gpu_) return;
    ensureGpuDisplay();
    rebuildGpuOverlay();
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
