#include "stage_editor_widget.h"

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDoubleSpinBox>
#include <QDropEvent>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFontMetrics>
#include <QFormLayout>
#include <QInputDialog>
#include <QKeyEvent>
#include <QMessageBox>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLineF>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPolygonF>
#include <QPushButton>
#include <QResizeEvent>
#include <QScreen>
#include <QShowEvent>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <limits>
#include <atomic>
#include <set>
#include <utility>

#include "media_receiver.h"
#include "ndi_receiver.h"
#include "qt_displays.h"
#include "spout_receiver.h"
#include "stage_gpu_display.h"
#include "stage_gpu_renderer.h"
#include "stage_mapping/defaults.h"
#include "stage_mapping/project.h"
#include "stage_mapping/soft_edge.h"
#include "stage_output_window.h"
#include "web_receiver.h"

namespace rona::stage {
namespace {

namespace d = rona::stage::defaults;

template <typename W, typename V>
void setSilently(W* widget, V value) {
    if (!widget) return;
    const QSignalBlocker block(widget);
    widget->setValue(value);
}

void setCheckedSilently(QCheckBox* box, bool value) {
    if (!box) return;
    const QSignalBlocker block(box);
    box->setChecked(value);
}

Point2f forwardOut(const OutputTransform& out, float u, float v) {
    const float dx = (u - 0.5f) * out.scaleX;
    const float dy = (v - 0.5f) * out.scaleY;
    const float rad = out.rotationDeg * 3.14159265358979323846f / 180.0f;
    const float c = std::cos(rad), s = std::sin(rad);
    return Point2f{dx * c - dy * s + 0.5f + out.x, dx * s + dy * c + 0.5f + out.y};
}

Point2f inverseOut(const OutputTransform& out, float u, float v) {
    const float dx = (u - 0.5f - out.x) / out.scaleX;
    const float dy = (v - 0.5f - out.y) / out.scaleY;
    const float rad = -out.rotationDeg * 3.14159265358979323846f / 180.0f;
    const float c = std::cos(rad), s = std::sin(rad);
    return Point2f{dx * c - dy * s + 0.5f, dx * s + dy * c + 0.5f};
}

bool pointInQuad(const std::array<Point2f, 4>& q, float x, float y) {
    bool inside = false;
    for (size_t i = 0, j = 3; i < 4; j = i++) {
        const Point2f& a = q[i];
        const Point2f& b = q[j];
        if (((a.y > y) != (b.y > y)) &&
            (x < (b.x - a.x) * (y - a.y) / (b.y - a.y + 1e-12f) + a.x))
            inside = !inside;
    }
    return inside;
}

bool pointInPoints(const std::vector<Point2f>& poly, float x, float y) {
    if (poly.size() < 3) return false;
    bool inside = false;
    for (size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
        const Point2f& a = poly[i];
        const Point2f& b = poly[j];
        if (((a.y > y) != (b.y > y)) &&
            (x < (b.x - a.x) * (y - a.y) / (b.y - a.y + 1e-12f) + a.x))
            inside = !inside;
    }
    return inside;
}

constexpr float kPi = 3.14159265358979323846f;

uint64_t monotonicNowMs() {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

/// Corners of a rectangular Input Selection in normalized Stage space, respecting
/// `rotationDeg` around the region center (matches compositor localToStageUv()).
std::array<Point2f, 4> inputRectCorners(const InputSelection& in) {
    const RectF& r = in.region;
    const float cx = r.x + r.w * 0.5f;
    const float cy = r.y + r.h * 0.5f;
    const float rad = in.rotationDeg * kPi / 180.0f;
    const float c = std::cos(rad), s = std::sin(rad);
    const float hw = r.w * 0.5f, hh = r.h * 0.5f;
    const std::array<Point2f, 4> local{{{ -hw, -hh }, { hw, -hh }, { hw, hh }, { -hw, hh }}};
    std::array<Point2f, 4> world;
    for (size_t i = 0; i < 4; ++i) {
        world[i] = Point2f{cx + local[i].x * c - local[i].y * s,
                           cy + local[i].x * s + local[i].y * c};
    }
    return world;
}

/// 8 handles (4 corners TL/TR/BR/BL + 4 edge midpoints T/R/B/L) for a Rect InputSelection.
std::array<Point2f, 8> inputRectHandles(const InputSelection& in) {
    const auto c = inputRectCorners(in);
    return {{c[0],
             c[1],
             c[2],
             c[3],
             {(c[0].x + c[1].x) * 0.5f, (c[0].y + c[1].y) * 0.5f},
             {(c[1].x + c[2].x) * 0.5f, (c[1].y + c[2].y) * 0.5f},
             {(c[2].x + c[3].x) * 0.5f, (c[2].y + c[3].y) * 0.5f},
             {(c[3].x + c[0].x) * 0.5f, (c[3].y + c[0].y) * 0.5f}}};
}

/// 8 handles (4 corners TL/TR/BR/BL + 4 edge midpoints T/R/B/L) for a Display on Stage.
std::array<Point2f, 8> screenStageHandles(const ScreenDef& screen, const StageDef& stage) {
    const auto c = screenStageCorners(screen, stage);
    return {{c[0],
             c[1],
             c[2],
             c[3],
             {(c[0].x + c[1].x) * 0.5f, (c[0].y + c[1].y) * 0.5f},
             {(c[1].x + c[2].x) * 0.5f, (c[1].y + c[2].y) * 0.5f},
             {(c[2].x + c[3].x) * 0.5f, (c[2].y + c[3].y) * 0.5f},
             {(c[3].x + c[0].x) * 0.5f, (c[3].y + c[0].y) * 0.5f}}};
}

double pointToSegmentDist(const QPointF& p, const QPointF& a, const QPointF& b) {
    const double vx = b.x() - a.x();
    const double vy = b.y() - a.y();
    const double len2 = vx * vx + vy * vy;
    if (len2 < 1e-6) return QLineF(p, a).length();
    const double t = std::clamp(((p.x() - a.x()) * vx + (p.y() - a.y()) * vy) / len2, 0.0, 1.0);
    return QLineF(p, QPointF(a.x() + t * vx, a.y() + t * vy)).length();
}

std::vector<Point2f> polygonFromRegion(const RectF& r) {
    return {{r.x, r.y},
            {r.x + r.w, r.y},
            {r.x + r.w, r.y + r.h},
            {r.x, r.y + r.h}};
}

void scaleStageProject(StageProject& project, int maxDim) {
    StageDef* stage = activeStage(project);
    if (!stage) return;
    const int longSide = std::max(stage->canvasWidth, stage->canvasHeight);
    if (longSide <= maxDim) return;
    const float scale = static_cast<float>(maxDim) / static_cast<float>(longSide);
    stage->canvasWidth = std::max(16, static_cast<int>(std::lround(stage->canvasWidth * scale)));
    stage->canvasHeight = std::max(16, static_cast<int>(std::lround(stage->canvasHeight * scale)));
}

ScreenDef scaledScreen(const ScreenDef& screen, int maxDim) {
    ScreenDef copy = screen;
    const int longSide = std::max(screen.width, screen.height);
    if (longSide > maxDim) {
        const float scale = static_cast<float>(maxDim) / static_cast<float>(longSide);
        copy.width = std::max(16, static_cast<int>(std::lround(screen.width * scale)));
        copy.height = std::max(16, static_cast<int>(std::lround(screen.height * scale)));
    }
    return copy;
}

std::array<Point2f, 8> rectHandles(const RectF& r) {
    const float mx = r.x + r.w * 0.5f;
    const float my = r.y + r.h * 0.5f;
    return {{{r.x, r.y},
             {r.x + r.w, r.y},
             {r.x + r.w, r.y + r.h},
             {r.x, r.y + r.h},
             {mx, r.y},
             {r.x + r.w, my},
             {mx, r.y + r.h},
             {r.x, my}}};
}

float sourceAspectForLayer(const LayerDef& layer, const StageDef& stage,
                           const SourceRuntime& runtime) {
    if (const Image* frame = runtime.effectiveFrame(layer.sourceId); frame && frame->valid())
        return static_cast<float>(frame->width) / static_cast<float>(frame->height);
    return (layer.dest.w * stage.canvasWidth) /
           std::max(1.0f, layer.dest.h * stage.canvasHeight);
}

void fitLayerToStage(LayerDef& layer, const StageDef& stage, const SourceRuntime& runtime) {
    const float aspect = sourceAspectForLayer(layer, stage, runtime);
    const float stageAspect = static_cast<float>(stage.canvasWidth) /
                              static_cast<float>(std::max(1, stage.canvasHeight));
    float w = 1.0f, h = 1.0f;
    if (aspect > stageAspect)
        h = stageAspect / aspect;
    else
        w = aspect / stageAspect;
    layer.dest = RectF{(1.0f - w) * 0.5f, (1.0f - h) * 0.5f, w, h};
}

void stretchLayerToStage(LayerDef& layer) {
    layer.dest = RectF{0.0f, 0.0f, 1.0f, 1.0f};
}

void centerLayerInStage(LayerDef& layer) {
    layer.dest.x = (1.0f - layer.dest.w) * 0.5f;
    layer.dest.y = (1.0f - layer.dest.h) * 0.5f;
}

const std::array<std::pair<const char*, double>, 6>& aspectPresets() {
    static const std::array<std::pair<const char*, double>, 6> presets{{
        {"16:9", 16.0 / 9.0},
        {"16:10", 16.0 / 10.0},
        {"4:3", 4.0 / 3.0},
        {"1:1", 1.0},
        {"21:9", 21.0 / 9.0},
        {"9:16", 9.0 / 16.0},
    }};
    return presets;
}

QString aspectLabel(double ratio) {
    for (const auto& [label, preset] : aspectPresets()) {
        if (std::abs(ratio - preset) < 0.005) return QString::fromLatin1(label);
    }
    return QString::number(ratio, 'f', 3);
}

bool parseAspectText(const QString& text, double& ratio) {
    QString normalized = text.trimmed();
    normalized.replace(QStringLiteral(","), QStringLiteral("."));
    if (normalized.isEmpty()) return false;
    auto parsePositive = [](const QString& part, double& value) {
        bool ok = false;
        value = part.trimmed().toDouble(&ok);
        return ok && value > 0.0;
    };
    if (normalized.contains(QLatin1Char(':')) || normalized.contains(QLatin1Char('/'))) {
        const QChar sep = normalized.contains(QLatin1Char(':')) ? QLatin1Char(':')
                                                                 : QLatin1Char('/');
        const QStringList parts = normalized.split(sep);
        if (parts.size() != 2) return false;
        double a = 0.0, b = 0.0;
        if (!parsePositive(parts[0], a) || !parsePositive(parts[1], b)) return false;
        ratio = a / b;
        return ratio >= 0.05 && ratio <= 20.0;
    }
    double value = 0.0;
    if (!parsePositive(normalized, value)) return false;
    if (value < 0.05 || value > 20.0) return false;
    ratio = value;
    return true;
}

} // namespace

// ===========================================================================
// Interactive canvas for the Stage / Input / Output tabs
// ===========================================================================
class StageCanvasWidget : public QWidget {
public:
    enum class Mode { Stage, Input, Output };
    explicit StageCanvasWidget(Mode mode, QWidget* parent = nullptr)
        : QWidget(parent), mode_(mode) {
        setMinimumSize(360, 220);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        setMouseTracking(true);
        setFocusPolicy(Qt::ClickFocus);
    }
    ~StageCanvasWidget() override { gpuDisplay_.detach(); }

    void setGpuBackend(std::shared_ptr<StageGpuRenderer> gpu, const std::string& key,
                       StageGpuView view) {
        gpu_ = std::move(gpu);
        gpuKey_ = key;
        gpuView_ = view;
        if (!gpu_) return;
        gpuDpr_.store(static_cast<float>(devicePixelRatioF()));
        // libobs renders into this native window; Qt only draws the overlay texture.
        setAttribute(Qt::WA_NativeWindow, true);
        setAttribute(Qt::WA_PaintOnScreen, true);
        setAttribute(Qt::WA_OpaquePaintEvent, true);
        setAttribute(Qt::WA_NoSystemBackground, true);
        gpuDisplay_.setDraw([this](int viewW, int viewH) {
            if (!gpu_) return;
            // Graphics-thread callback: only read snapshot values (never call Qt GUI APIs).
            gpu_->drawView(gpuKey_, gpuView_, gpuScreenId_.load(), viewW, viewH,
                           6.0f * gpuDpr_.load());
        });
        rebuildGpuOverlay();
    }
    bool gpuActive() const { return static_cast<bool>(gpu_); }
    void setGpuScreenId(uint64_t screenId) { gpuScreenId_.store(screenId); }
    void setAspect(int width, int height) {
        if (width <= 0 || height <= 0) return;
        if (aspectW_ == width && aspectH_ == height) return;
        aspectW_ = width;
        aspectH_ = height;
        if (gpu_) rebuildGpuOverlay();
    }

    // Hides QWidget::update() inside this class: GPU canvases only rebuild the overlay
    // texture (gizmos/handles), libobs renders the scene itself on its graphics thread.
    void update() {
        if (gpu_) {
            rebuildGpuOverlay();
            return;
        }
        QWidget::update();
    }

    void setProject(StageProject* project) { project_ = project; update(); }
    void setImages(const Image* stage, const Image* screen) {
        stage_ = stage;
        screen_ = screen;
        update();
    }
    void setOutputPreviews(const std::map<uint64_t, Image>* previews) {
        outputPreviews_ = previews;
        update();
    }
    void setSelection(uint64_t screenId, uint64_t sliceId) {
        if (screenId_ == screenId && sliceId_ == sliceId) return;
        const bool targetChanged =
            mode_ == Mode::Output
                ? (screenId_ != screenId || sliceId_ != sliceId)
                : (inputFocusScreen_ ? (screenId_ != screenId) : (sliceId_ != sliceId));
        screenId_ = screenId;
        sliceId_ = sliceId;
        if (targetChanged) {
            selectedPointIndex_ = -1;
            hoveredPointIndex_ = -1;
        }
        update();
    }
    void setInputFocusScreen(bool focusScreen) {
        if (inputFocusScreen_ == focusScreen) return;
        inputFocusScreen_ = focusScreen;
        selectedPointIndex_ = -1;
        hoveredPointIndex_ = -1;
        update();
    }
    bool inputFocusScreen() const { return inputFocusScreen_; }
    int selectedPointIndex() const { return selectedPointIndex_; }
    void setSelectedPointIndex(int index) {
        if (selectedPointIndex_ == index) return;
        selectedPointIndex_ = index;
        update();
        if (onSelectionDetailChanged) onSelectionDetailChanged();
    }
    void setSelectedLayer(uint64_t layerId) {
        if (selectedLayerId_ == layerId) return;
        selectedLayerId_ = layerId;
        selectedPointIndex_ = -1;
        hoveredPointIndex_ = -1;
        update();
    }
    void setCalibration(bool on) {
        if (calibration_ == on) return;
        calibration_ = on;
        update();
    }
    void setRenderInfo(bool enabled, const QString& text) {
        if (renderInfo_ == enabled && renderInfoText_ == text) return;
        renderInfo_ = enabled;
        renderInfoText_ = text;
        update();
    }

    void rebuildGpuOverlay() {
        if (!gpu_ || width() <= 0 || height() <= 0) return;
        const qreal dpr = devicePixelRatioF();
        gpuDpr_.store(static_cast<float>(dpr));
        const int physW = std::max(1, static_cast<int>(std::lround(width() * dpr)));
        const int physH = std::max(1, static_cast<int>(std::lround(height() * dpr)));
        if (gpuView_ == StageGpuView::ScreenOverview) {
            // Output overview: forward every screen shape's view-normalized rect so the
            // GPU draws all screen previews inside the same workspace as the Qt overlay.
            std::vector<StageGpuScreenRect> rects;
            const float vw = static_cast<float>(std::max(1, width()));
            const float vh = static_cast<float>(std::max(1, height()));
            for (const OutputShape& l : outputLayouts()) {
                const QRectF& r = l.rect;
                if (r.width() <= 0.0 || r.height() <= 0.0) continue;
                rects.push_back(StageGpuScreenRect{
                    l.screenId, static_cast<float>(r.x()) / vw,
                    static_cast<float>(r.y()) / vh, static_cast<float>(r.width()) / vw,
                    static_cast<float>(r.height()) / vh});
            }
            gpu_->setViewScreenRects(gpuKey_, rects);
        } else {
            // Every canvas forwards its current (zoomed/panned) Stage rectangle to the
            // libobs renderer so the GPU base texture lines up with the Qt overlay and
            // hit-testing.
            const QRectF sa = stageArea();
            const float vw = static_cast<float>(std::max(1, width()));
            const float vh = static_cast<float>(std::max(1, height()));
            gpu_->setViewCustomDest(gpuKey_, static_cast<float>(sa.x()) / vw,
                                    static_cast<float>(sa.y()) / vh,
                                    static_cast<float>(sa.width()) / vw,
                                    static_cast<float>(sa.height()) / vh);
        }
        if (overlayBuffer_.width() != physW || overlayBuffer_.height() != physH ||
            overlayBuffer_.format() != QImage::Format_RGBA8888) {
            overlayBuffer_ = QImage(physW, physH, QImage::Format_RGBA8888);
        }
        if (overlayBuffer_.isNull()) return;
        overlayBuffer_.fill(Qt::transparent);
        {
            QPainter painter(&overlayBuffer_);
            painter.scale(dpr, dpr);
            paintContent(painter);
        }
        std::vector<uint8_t> bytes(static_cast<size_t>(physW) * physH * 4);
        for (int y = 0; y < physH; ++y) {
            const uchar* src = overlayBuffer_.constScanLine(y);
            std::copy_n(src, static_cast<size_t>(physW) * 4,
                        bytes.data() + static_cast<size_t>(y) * physW * 4);
        }
        ++overlayVersion_;
        gpu_->setOverlay(gpuKey_, physW, physH, overlayVersion_, std::move(bytes));
    }

    double viewZoom() const { return viewZoom_; }
    QPointF viewPan() const { return viewPan_; }
    void resetView() {
        if (std::abs(viewZoom_ - 1.0) < 1e-6 && viewPan_.isNull()) return;
        viewZoom_ = 1.0;
        viewPan_ = QPointF(0.0, 0.0);
        update();
    }

    std::function<void(uint64_t)> onSelectSlice;
    std::function<void(uint64_t)> onSelectScreen;
    std::function<void(uint64_t)> onSelectLayer;
    std::function<void(uint64_t)> onZoomToScreen;
    std::function<void(uint64_t)> onActivateScreen;
    std::function<void()> onSelectionDetailChanged;
    std::function<void()> onChanged;

protected:
    void paintEvent(QPaintEvent*) override {
        // GPU canvases are native libobs displays; Qt paints only the overlay texture.
        if (gpu_) return;
        QPainter painter(this);
        const QPalette pal = palette();
        painter.fillRect(rect(), pal.color(QPalette::Base));
        const QRectF area = stageArea();
        if (mode_ == Mode::Output) {
            // One shared canvas: every Screen is a shape inside the workspace, filled
            // with its own CPU preview raster when available.
            for (const OutputShape& l : outputLayouts()) {
                const QRectF shape = l.rect;
                if (shape.width() <= 0.0 || shape.height() <= 0.0) continue;
                painter.fillRect(shape, QColor(12, 14, 18));
                const Image* image = nullptr;
                if (outputPreviews_) {
                    auto it = outputPreviews_->find(l.screenId);
                    if (it != outputPreviews_->end() && it->second.valid())
                        image = &it->second;
                }
                if (image && image->valid()) {
                    QImage qi(image->width, image->height, QImage::Format_RGBA8888);
                    if (!qi.isNull()) {
                        for (int y = 0; y < image->height; ++y)
                            std::copy_n(image->rgba.data() +
                                            static_cast<size_t>(y) * image->width * 4,
                                        image->width * 4, qi.scanLine(y));
                        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
                        painter.drawImage(shape, qi);
                    }
                } else {
                    painter.setPen(pal.color(QPalette::Text));
                    painter.drawText(shape, Qt::AlignCenter,
                                     QStringLiteral("Screen preview"));
                }
                if (!l.enabled) painter.fillRect(shape, QColor(0, 0, 0, 110));
            }
        } else if (stage_ && stage_->valid()) {
            QImage qi(stage_->width, stage_->height, QImage::Format_RGBA8888);
            if (!qi.isNull()) {
                for (int y = 0; y < stage_->height; ++y)
                    std::copy_n(stage_->rgba.data() +
                                    static_cast<size_t>(y) * stage_->width * 4,
                                stage_->width * 4, qi.scanLine(y));
                painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
                painter.drawImage(area, qi);
            }
        } else {
            painter.setPen(pal.color(QPalette::Text));
            painter.drawText(rect(), Qt::AlignCenter,
                             mode_ == Mode::Stage ? QStringLiteral("Stage preview")
                                                  : QStringLiteral("Screen preview"));
        }
        paintContent(painter);
    }
    bool event(QEvent* e) override {
        const bool handled = QWidget::event(e);
        if (e->type() == QEvent::WinIdChange && gpu_ && isVisible()) {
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
    void showEvent(QShowEvent* e) override {
        QWidget::showEvent(e);
        if (!gpu_) return;
        ensureGpuDisplay();
        rebuildGpuOverlay();
    }
    void resizeEvent(QResizeEvent* e) override {
        QWidget::resizeEvent(e);
        if (!gpu_) return;
        ensureGpuDisplay();
        rebuildGpuOverlay();
    }
    void ensureGpuDisplay() {
        if (!gpu_ || !isVisible() || width() <= 0 || height() <= 0) return;
        const qreal dpr = devicePixelRatioF();
        gpuDpr_.store(static_cast<float>(dpr));
        const int physW = std::max(1, static_cast<int>(std::lround(width() * dpr)));
        const int physH = std::max(1, static_cast<int>(std::lround(height() * dpr)));
        const unsigned long long handle = static_cast<unsigned long long>(winId());
        if (gpuDisplay_.valid() && gpuWinId_ == handle) {
            gpuDisplay_.resize(physW, physH);
            return;
        }
        gpuWinId_ = handle;
        const QColor bg = palette().color(QPalette::Base);
        gpuDisplay_.attach(handle, physW, physH, static_cast<unsigned int>(bg.rgba()));
    }
    void paintContent(QPainter& painter) {
        const QPalette pal = palette();
        if (!project_) return;
        painter.setRenderHint(QPainter::Antialiasing, true);
        const QRectF area = stageArea();
        const QColor highlight = pal.color(QPalette::Highlight);
        const QColor dim = pal.color(QPalette::Mid);
        QColor accent = highlight;
        accent.setAlpha(255);
        if (accent.lightness() < 70) accent = QColor(0, 170, 255);

        auto drawPointHandle = [&](const QPointF& p, bool square, const QColor& baseColor,
                                   bool isSelectedPt, bool isHoveredPt,
                                   const QString& badge = QString()) {
            const QColor fill = isSelectedPt ? QColor(255, 184, 0)
                                             : (isHoveredPt ? QColor(140, 240, 255) : baseColor);
            const double half = isSelectedPt ? 6.5 : (isHoveredPt ? 6.0 : 5.0);
            if (isSelectedPt) {
                painter.setBrush(Qt::NoBrush);
                painter.setPen(QPen(QColor(255, 184, 0, 190), 2.0));
                if (square)
                    painter.drawRect(QRectF(p.x() - half - 3.0, p.y() - half - 3.0,
                                            (half + 3.0) * 2.0, (half + 3.0) * 2.0));
                else
                    painter.drawEllipse(p, half + 3.5, half + 3.5);
            }
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(QColor(0, 0, 0, 220), 2.2));
            if (square)
                painter.drawRect(
                    QRectF(p.x() - half - 1.0, p.y() - half - 1.0, (half + 1.0) * 2.0,
                           (half + 1.0) * 2.0));
            else
                painter.drawEllipse(p, half + 1.2, half + 1.2);
            painter.setBrush(fill);
            painter.setPen(QPen(isSelectedPt ? QColor(255, 255, 255) : QColor(255, 255, 255, 230),
                                isSelectedPt ? 1.6 : 1.2));
            if (square)
                painter.drawRect(QRectF(p.x() - half, p.y() - half, half * 2.0, half * 2.0));
            else
                painter.drawEllipse(p, half, half);
            if (!badge.isEmpty()) {
                QFont f = painter.font();
                f.setPixelSize(10);
                f.setBold(isSelectedPt);
                painter.setFont(f);
                const QFontMetrics fm(f);
                const QRect tr(static_cast<int>(p.x() + half + 4.0),
                               static_cast<int>(p.y() - fm.height() / 2),
                               fm.horizontalAdvance(badge) + 8, fm.height() + 2);
                painter.setPen(Qt::NoPen);
                painter.setBrush(isSelectedPt ? QColor(255, 184, 0, 230) : QColor(12, 16, 22, 195));
                painter.drawRoundedRect(tr, 3.0, 3.0);
                painter.setPen(isSelectedPt ? QColor(15, 15, 15) : QColor(235, 240, 245));
                painter.drawText(tr, Qt::AlignCenter, badge);
            }
        };

        if (mode_ == Mode::Stage) {
            const StageDef* stage = activeStage(*project_);
            if (!stage) return;
            const LayerDef* selectedLayer = nullptr;
            for (const LayerDef& l : stage->layers)
                if (l.id == selectedLayerId_) {
                    selectedLayer = &l;
                    break;
                }
            // Unselected source outlines first, with a dark+light dual stroke so the border
            // stays readable over both bright and dark media.
            for (const LayerDef& layer : stage->layers) {
                if (layer.id == selectedLayerId_) continue;
                QPolygonF poly;
                poly << layerHandlePoint(layer, *stage, 0, area)
                     << layerHandlePoint(layer, *stage, 1, area)
                     << layerHandlePoint(layer, *stage, 2, area)
                     << layerHandlePoint(layer, *stage, 3, area);
                const auto style = layer.visible ? Qt::SolidLine : Qt::DashLine;
                QColor halo(0, 0, 0, layer.visible ? 150 : 70);
                QColor light(240, 240, 240, layer.visible ? 200 : 80);
                painter.setBrush(Qt::NoBrush);
                painter.setPen(QPen(halo, 3.0, style));
                painter.drawPolygon(poly);
                painter.setPen(QPen(light, 1.25, style));
                painter.drawPolygon(poly);
            }
            if (selectedLayer) {
                const LayerDef& layer = *selectedLayer;
                QPolygonF poly;
                poly << layerHandlePoint(layer, *stage, 0, area)
                     << layerHandlePoint(layer, *stage, 1, area)
                     << layerHandlePoint(layer, *stage, 2, area)
                     << layerHandlePoint(layer, *stage, 3, area);
                const auto style = layer.visible ? Qt::SolidLine : Qt::DashLine;
                painter.setBrush(Qt::NoBrush);
                painter.setPen(QPen(QColor(0, 0, 0, 190), 4.5, style, Qt::RoundCap,
                                    Qt::RoundJoin));
                painter.drawPolygon(poly);
                painter.setBrush(QColor(accent.red(), accent.green(), accent.blue(), 28));
                painter.setPen(QPen(accent, 2.0, style, Qt::RoundCap, Qt::RoundJoin));
                painter.drawPolygon(poly);

                const QPointF topMid = layerHandlePoint(layer, *stage, 4, area);
                const QPointF knob = layerRotationHandlePoint(layer, *stage, area);
                painter.setPen(QPen(QColor(0, 0, 0, 180), 3.5));
                painter.drawLine(topMid, knob);
                painter.setPen(QPen(accent, 1.5));
                painter.drawLine(topMid, knob);
                drawPointHandle(knob, false, accent, selectedPointIndex_ == 8,
                                hoveredPointIndex_ == 8);

                for (int i = 0; i < 8; ++i) {
                    const QPointF p = layerHandlePoint(layer, *stage, i, area);
                    drawPointHandle(p, i < 4, accent, selectedPointIndex_ == i,
                                    hoveredPointIndex_ == i);
                }
            }
        } else if (mode_ == Mode::Input) {
            const StageDef* stage = activeStage(*project_);
            if (!stage) return;
            displayTagRects_.clear();

            // 1. Stage boundary guide (clearly marks the Stage canvas when Displays are
            //    larger or smaller than Stage).
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(QColor(0, 0, 0, 170), 2.5));
            painter.drawRect(area);
            painter.setPen(QPen(QColor(210, 215, 222, 165), 1.0, Qt::DashLine));
            painter.drawRect(area);
            {
                QFont f = painter.font();
                f.setPixelSize(10);
                painter.setFont(f);
                const QString stageTag = QStringLiteral("Stage %1x%2")
                                             .arg(stage->canvasWidth)
                                             .arg(stage->canvasHeight);
                const QFontMetrics fm(f);
                const QRect tagBox(static_cast<int>(area.left()) + 4,
                                   static_cast<int>(area.bottom()) - fm.height() - 6,
                                   fm.horizontalAdvance(stageTag) + 10, fm.height() + 4);
                painter.setPen(Qt::NoPen);
                painter.setBrush(QColor(10, 12, 16, 175));
                painter.drawRoundedRect(tagBox, 3.0, 3.0);
                painter.setPen(QColor(200, 206, 214));
                painter.drawText(tagBox, Qt::AlignCenter, stageTag);
            }

            // 2. Display frames (native resolution footprint on Stage).
            const QColor displayAccent(38, 198, 218);
            auto findScreenName = [&](uint64_t id) -> QString {
                for (const ScreenDef& s : project_->displays)
                    if (s.id == id) return QString::fromStdString(s.name);
                return QStringLiteral("Display");
            };
            for (const ScreenDef& sc : project_->displays) {
                if (!sc.enabled) continue;
                const auto corners = screenStageCorners(sc, *stage);
                QPolygonF poly;
                for (const Point2f& c : corners) poly << uvToWidget(c, area);
                const bool isActiveDisplay = inputFocusScreen_ && sc.id == screenId_;
                const bool isCurrentScreen = sc.id == screenId_;
                painter.setBrush(isActiveDisplay
                                     ? QBrush(QColor(displayAccent.red(), displayAccent.green(),
                                                     displayAccent.blue(), 26))
                                     : QBrush(Qt::NoBrush));
                painter.setPen(QPen(QColor(0, 0, 0, 185), isActiveDisplay ? 4.2 : 2.6,
                                    isActiveDisplay ? Qt::SolidLine : Qt::DashLine));
                painter.drawPolygon(poly);
                painter.setPen(QPen(isActiveDisplay
                                        ? displayAccent
                                        : (isCurrentScreen ? QColor(38, 198, 218, 195)
                                                           : QColor(175, 205, 215, 165)),
                                    isActiveDisplay ? 2.0 : 1.3,
                                    isActiveDisplay ? Qt::SolidLine : Qt::DashLine));
                painter.drawPolygon(poly);

                // Clickable Display header pill on top-left corner of the Display frame.
                QFont f = painter.font();
                f.setPixelSize(11);
                f.setBold(isActiveDisplay);
                painter.setFont(f);
                const QFontMetrics fm(f);
                const int effW = static_cast<int>(std::lround(sc.width * sc.stageScaleX));
                const int effH = static_cast<int>(std::lround(sc.height * sc.stageScaleY));
                const QString tag = (std::abs(sc.stageScaleX - 1.0f) < 0.005f &&
                                     std::abs(sc.stageScaleY - 1.0f) < 0.005f)
                                        ? QStringLiteral("%1  [%2x%3 Native]")
                                              .arg(QString::fromStdString(sc.name))
                                              .arg(sc.width)
                                              .arg(sc.height)
                                        : QStringLiteral("%1  [%2x%3 -> %4x%5]")
                                              .arg(QString::fromStdString(sc.name))
                                              .arg(sc.width)
                                              .arg(sc.height)
                                              .arg(effW)
                                              .arg(effH);
                const QPointF tl = poly.at(0);
                const QRectF pill(tl.x() + 4.0, tl.y() + 4.0,
                                  fm.horizontalAdvance(tag) + 12.0, fm.height() + 6.0);
                displayTagRects_.push_back({sc.id, pill});
                painter.setPen(QPen(isActiveDisplay ? displayAccent : QColor(60, 80, 90, 200), 1.0));
                painter.setBrush(isActiveDisplay ? QColor(12, 42, 52, 230)
                                                 : QColor(14, 18, 24, 205));
                painter.drawRoundedRect(pill, 3.0, 3.0);
                painter.setPen(isActiveDisplay ? QColor(160, 248, 255) : QColor(220, 232, 238));
                painter.drawText(pill, Qt::AlignCenter, tag);
            }

            // 3. Overlap / Edge Blending suggestion zones between Displays.
            const auto overlaps = detectDisplayOverlaps(*project_);
            for (const DisplayOverlapInfo& ov : overlaps) {
                const QPointF p0 = uvToWidget({ov.stageRect.x, ov.stageRect.y}, area);
                const QPointF p1 = uvToWidget(
                    {ov.stageRect.x + ov.stageRect.w, ov.stageRect.y + ov.stageRect.h}, area);
                const QRectF box = QRectF(p0, p1).normalized();
                const QColor zoneColor =
                    ov.blendConfigured ? QColor(46, 213, 152) : QColor(255, 176, 32);
                painter.setPen(Qt::NoPen);
                painter.setBrush(QColor(zoneColor.red(), zoneColor.green(), zoneColor.blue(), 42));
                painter.drawRect(box);
                QBrush hatch(QColor(zoneColor.red(), zoneColor.green(), zoneColor.blue(), 95),
                             Qt::BDiagPattern);
                painter.setBrush(hatch);
                painter.setPen(QPen(zoneColor, 1.75, Qt::DashLine));
                painter.drawRect(box);

                QFont f = painter.font();
                f.setPixelSize(10);
                f.setBold(true);
                painter.setFont(f);
                const QFontMetrics fm(f);
                const QString nameA = findScreenName(ov.screenA);
                const QString nameB = findScreenName(ov.screenB);
                QString label;
                if (ov.fullStack) {
                    label = QStringLiteral("%1 & %2 Menumpuk - Geser / Edge Blend")
                                .arg(nameA, nameB);
                } else {
                    const int px = static_cast<int>(std::lround(
                        ov.horizontal ? ov.overlapWidthPx : ov.overlapHeightPx));
                    const double pct =
                        static_cast<double>(std::max(ov.recommendedFractionA,
                                                     ov.recommendedFractionB)) *
                        100.0;
                    label = ov.blendConfigured
                                ? QStringLiteral("Edge Blend Aktif: %1 px (%2%)")
                                      .arg(px)
                                      .arg(pct, 0, 'f', 1)
                                : QStringLiteral("Overlap %1 px (%2%) - Saran: Edge Blend")
                                      .arg(px)
                                      .arg(pct, 0, 'f', 1);
                }
                const int bw = fm.horizontalAdvance(label) + 14;
                const int bh = fm.height() + 6;
                const double badgeCy =
                    box.height() > bh * 2.5 ? (box.top() + box.height() * 0.76) : box.center().y();
                const QRectF badge(box.center().x() - bw * 0.5, badgeCy - bh * 0.5, bw, bh);
                painter.setPen(QPen(zoneColor, 1.2));
                painter.setBrush(QColor(14, 16, 20, 228));
                painter.drawRoundedRect(badge, 4.0, 4.0);
                painter.setPen(ov.blendConfigured ? QColor(150, 255, 214)
                                                  : QColor(255, 220, 130));
                painter.drawText(badge, Qt::AlignCenter, label);
            }

            // 4. Slices (unselected first, active Slice or active Display gizmo on top).
            const SliceDef* activeSlice = nullptr;
            for (const SliceDef& slice : project_->slices) {
                if (!slice.enabled) continue;
                const bool isSelectedSlice = !inputFocusScreen_ && slice.id == sliceId_;
                if (isSelectedSlice) {
                    activeSlice = &slice;
                    continue;
                }
                QPolygonF poly;
                const bool polygonMode =
                    slice.input.mode == RegionMode::Polygon && slice.input.polygon.size() >= 3;
                if (polygonMode) {
                    for (const Point2f& p : slice.input.polygon) poly << uvToWidget(p, area);
                } else {
                    for (const Point2f& p : inputRectCorners(slice.input))
                        poly << uvToWidget(p, area);
                }
                painter.setBrush(Qt::NoBrush);
                painter.setPen(QPen(QColor(0, 0, 0, 150), 2.5));
                painter.drawPolygon(poly);
                painter.setPen(QPen(QColor(225, 230, 238, 175), 1.15));
                painter.drawPolygon(poly);
            }

            if (activeSlice) {
                const SliceDef& slice = *activeSlice;
                const bool polygonMode =
                    slice.input.mode == RegionMode::Polygon && slice.input.polygon.size() >= 3;
                QPolygonF poly;
                if (polygonMode) {
                    for (const Point2f& p : slice.input.polygon) poly << uvToWidget(p, area);
                } else {
                    for (const Point2f& p : inputRectCorners(slice.input))
                        poly << uvToWidget(p, area);
                }
                painter.setBrush(Qt::NoBrush);
                painter.setPen(QPen(QColor(0, 0, 0, 200), 4.5, Qt::SolidLine, Qt::RoundCap,
                                    Qt::RoundJoin));
                painter.drawPolygon(poly);
                painter.setBrush(QColor(accent.red(), accent.green(), accent.blue(), 26));
                painter.setPen(QPen(accent, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                painter.drawPolygon(poly);

                if (polygonMode) {
                    for (size_t i = 0; i < slice.input.polygon.size(); ++i) {
                        const int idx = static_cast<int>(i);
                        const QPointF p = uvToWidget(slice.input.polygon[i], area);
                        const bool isSel = selectedPointIndex_ == idx;
                        const bool isHov = hoveredPointIndex_ == idx;
                        const QString badge = (isSel || isHov || slice.input.polygon.size() <= 8)
                                                  ? QStringLiteral("P%1").arg(idx + 1)
                                                  : QString();
                        drawPointHandle(p, false, accent, isSel, isHov, badge);
                    }
                } else {
                    const auto handles = inputRectHandles(slice.input);
                    const QPointF topMid = uvToWidget(handles[4], area);
                    const QPointF knob = rectRotationKnobPoint(
                        uvToWidget({slice.input.region.x + slice.input.region.w * 0.5f,
                                    slice.input.region.y + slice.input.region.h * 0.5f},
                                   area),
                        topMid);
                    painter.setPen(QPen(QColor(0, 0, 0, 185), 3.5));
                    painter.drawLine(topMid, knob);
                    painter.setPen(QPen(accent, 1.5));
                    painter.drawLine(topMid, knob);
                    drawPointHandle(knob, false, accent, selectedPointIndex_ == 8,
                                    hoveredPointIndex_ == 8);
                    for (int i = 0; i < 8; ++i) {
                        drawPointHandle(uvToWidget(handles[static_cast<size_t>(i)], area), i < 4,
                                        accent, selectedPointIndex_ == i,
                                        hoveredPointIndex_ == i);
                    }
                }
            }

            if (inputFocusScreen_) {
                for (const ScreenDef& sc : project_->displays) {
                    if (!sc.enabled || sc.id != screenId_) continue;
                    const auto handles = screenStageHandles(sc, *stage);
                    const RectF r = screenStageRect(sc, *stage);
                    const QPointF topMid = uvToWidget(handles[4], area);
                    const QPointF knob = rectRotationKnobPoint(
                        uvToWidget({r.x + r.w * 0.5f, r.y + r.h * 0.5f}, area), topMid);
                    painter.setPen(QPen(QColor(0, 0, 0, 185), 3.5));
                    painter.drawLine(topMid, knob);
                    painter.setPen(QPen(displayAccent, 1.5));
                    painter.drawLine(topMid, knob);
                    drawPointHandle(knob, false, displayAccent, selectedPointIndex_ == 8,
                                    hoveredPointIndex_ == 8);
                    for (int i = 0; i < 8; ++i) {
                        drawPointHandle(uvToWidget(handles[static_cast<size_t>(i)], area), i < 4,
                                        displayAccent, selectedPointIndex_ == i,
                                        hoveredPointIndex_ == i);
                    }
                    break;
                }
            }
        } else if (mode_ == Mode::Output) {
            // One shared workspace: every Screen is a shape. Slice UVs are screen-local,
            // so each screen's shape rect is the mapping area for its own quads/handles.
            const auto layouts = outputLayouts();
            for (const OutputShape& shape : layouts) {
                const QRectF sr = shape.rect;
                const bool isActive = shape.screenId == screenId_;
                const ScreenDef* sc = findOutputScreen(shape.screenId);

                // Shape frame + selection highlight.
                painter.setBrush(Qt::NoBrush);
                painter.setPen(QPen(QColor(0, 0, 0, 200), isActive ? 4.6 : 2.4));
                painter.drawRect(sr);
                painter.setPen(QPen(isActive ? accent : QColor(150, 165, 178, 200),
                                    isActive ? 2.1 : 1.25,
                                    sc && !sc->enabled ? Qt::DashLine : Qt::SolidLine));
                painter.drawRect(sr);

                // Screen name / resolution pill attached to the top-left of the shape.
                QFont f = painter.font();
                f.setPixelSize(11);
                f.setBold(isActive);
                painter.setFont(f);
                const QFontMetrics fm(f);
                const QString title =
                    sc ? QStringLiteral("%1  [%2x%3]%4")
                             .arg(QString::fromStdString(sc->name))
                             .arg(sc->width)
                             .arg(sc->height)
                             .arg(sc->enabled ? QString() : QStringLiteral("  (off)"))
                       : QStringLiteral("Screen");
                const QRectF pill(sr.left() + 5.0, sr.top() + 5.0,
                                  fm.horizontalAdvance(title) + 12.0, fm.height() + 6.0);
                painter.setPen(QPen(isActive ? accent : QColor(70, 84, 96, 210), 1.0));
                painter.setBrush(isActive ? QColor(10, 34, 46, 232)
                                          : QColor(12, 16, 22, 205));
                painter.drawRoundedRect(pill, 3.0, 3.0);
                painter.setPen(isActive ? QColor(160, 248, 255) : QColor(222, 232, 240));
                painter.drawText(pill, Qt::AlignCenter, title);

                // Output quads for slices belonging to this screen.
                for (const SliceDef& slice : project_->slices) {
                    if (!slice.enabled || slice.screenId != shape.screenId) continue;
                    QPolygonF poly;
                    for (int i = 0; i < 4; ++i) {
                        const Point2f p = forwardOut(slice.output, slice.output.perspective[i].x,
                                                     slice.output.perspective[i].y);
                        poly << uvToWidget(p, sr);
                    }
                    const bool selected = slice.id == sliceId_;
                    painter.setBrush(Qt::NoBrush);
                    painter.setPen(QPen(QColor(0, 0, 0, 180), selected ? 4.0 : 2.2));
                    painter.drawPolygon(poly);
                    painter.setPen(QPen(selected ? accent : dim, selected ? 2.0 : 1.2));
                    painter.drawPolygon(poly);
                    if (selected) {
                        for (int i = 0; i < 4; ++i) {
                            const Point2f p =
                                forwardOut(slice.output, slice.output.perspective[i].x,
                                           slice.output.perspective[i].y);
                            const QPointF w = uvToWidget(p, sr);
                            drawPointHandle(w, false, accent, selectedPointIndex_ == i,
                                            hoveredPointIndex_ == i,
                                            QStringLiteral("C%1").arg(i + 1));
                        }
                    }
                }

                if (calibration_) {
                    // Calibration grid/mesh lives in this Qt overlay so the GPU Screen
                    // texture stays clean.
                    painter.setPen(QPen(QColor(56, 184, 158, 150), 1));
                    for (int g = 1; g < 4; ++g) {
                        const float t = static_cast<float>(g) / 4.0f;
                        painter.drawLine(uvToWidget({t, 0.0f}, sr),
                                         uvToWidget({t, 1.0f}, sr));
                        painter.drawLine(uvToWidget({0.0f, t}, sr),
                                         uvToWidget({1.0f, t}, sr));
                    }
                    for (const SliceDef& slice : project_->slices) {
                        if (!slice.enabled || slice.screenId != shape.screenId) continue;
                        const WarpMesh& mesh = slice.output.mesh;
                        if (mesh.cols < 2 || mesh.rows < 2) continue;
                        if (mesh.offsets.size() !=
                            static_cast<size_t>(mesh.cols) * static_cast<size_t>(mesh.rows))
                            continue;
                        const std::vector<QPointF> nodes = outputMeshNodePositions(slice, sr);
                        if (nodes.empty()) continue;
                        painter.setPen(QPen(QColor(89, 158, 255), 1));
                        for (int r = 0; r < mesh.rows; ++r) {
                            for (int c = 0; c < mesh.cols; ++c) {
                                const QPointF& here =
                                    nodes[static_cast<size_t>(r) * mesh.cols + c];
                                if (c + 1 < mesh.cols)
                                    painter.drawLine(
                                        here,
                                        nodes[static_cast<size_t>(r) * mesh.cols + c + 1]);
                                if (r + 1 < mesh.rows)
                                    painter.drawLine(
                                        here,
                                        nodes[static_cast<size_t>(r + 1) * mesh.cols + c]);
                            }
                        }
                        // Point handles on interior/subdivision nodes. The four grid corners
                        // coincide with the perspective C1..C4 handles drawn separately, so skip
                        // them. Bezier control grids are non-1:1 surface controls and get dim,
                        // non-interactive dots.
                        const bool draggableMesh = !mesh.bezier;
                        for (int r = 0; r < mesh.rows; ++r) {
                            for (int c = 0; c < mesh.cols; ++c) {
                                const int idx = r * mesh.cols + c;
                                const bool cornerNode =
                                    (r == 0 || r == mesh.rows - 1) &&
                                    (c == 0 || c == mesh.cols - 1);
                                if (cornerNode) continue;
                                const QPointF& np = nodes[static_cast<size_t>(idx)];
                                const bool active =
                                    draggableMesh &&
                                    ((slice.id == sliceId_ && idx == selectedMeshNode_) ||
                                     (slice.id == hoverMeshSlice_ && idx == hoverMeshNode_));
                                const qreal rad = active ? 4.4 : (draggableMesh ? 2.7 : 2.2);
                                painter.setPen(
                                    QPen(QColor(6, 10, 16, 225), active ? 1.6 : 1.0));
                                painter.setBrush(
                                    active ? accent
                                           : (draggableMesh ? QColor(122, 184, 255)
                                                            : QColor(110, 124, 138)));
                                painter.drawEllipse(np, rad, rad);
                            }
                        }
                    }
                }
            }
        }
        // WATCHOUT-style Render Info overlay on the selected screen preview.
        if (renderInfo_ && !renderInfoText_.isEmpty()) {
            QFont font(QStringLiteral("Consolas"));
            font.setPixelSize(11);
            painter.setFont(font);
            const QFontMetrics metrics(font);
            const QStringList lines = renderInfoText_.split(QLatin1Char('\n'));
            int maxW = 0;
            for (const QString& line : lines) maxW = std::max(maxW, metrics.horizontalAdvance(line));
            const QRect box(8, 8, maxW + 14, metrics.lineSpacing() * lines.size() + 10);
            painter.fillRect(box, QColor(0, 0, 0, 170));
            painter.setPen(QColor(255, 255, 255));
            int y = box.top() + 5 + metrics.ascent();
            for (const QString& line : lines) {
                painter.drawText(box.left() + 7, y, line);
                y += metrics.lineSpacing();
            }
        }
    }

    void wheelEvent(QWheelEvent* event) override {
        if (!project_ || event->angleDelta().y() == 0) {
            QWidget::wheelEvent(event);
            return;
        }
        if (dragKind_ != 0 || hasFrozenStageArea_) {
            event->accept();
            return;
        }
        const double delta = static_cast<double>(event->angleDelta().y());
        zoomAt(event->position(), viewZoom_ * std::pow(1.0015, delta));
        event->accept();
    }

    void contextMenuEvent(QContextMenuEvent* event) override {
        if (!project_) {
            QWidget::contextMenuEvent(event);
            return;
        }
        QMenu menu(this);
        QAction* zoomSelectedAction = nullptr;
        QAction* showAllAction = nullptr;
        QAction* resetAction = nullptr;
        if (mode_ == Mode::Output) {
            // Right-click on a shape first selects that screen, so "Zoom to Selected
            // Screen" always targets the shape under the cursor.
            const uint64_t hitScreen = outputScreenAt(event->pos());
            if (hitScreen != 0 && hitScreen != screenId_) {
                screenId_ = hitScreen;
                selectedPointIndex_ = -1;
                if (onSelectScreen) onSelectScreen(hitScreen);
                update();
            }
            zoomSelectedAction =
                menu.addAction(QStringLiteral("Zoom to Selected Screen"));
            zoomSelectedAction->setEnabled(screenId_ != 0);
            showAllAction = menu.addAction(QStringLiteral("Show All (Zoom Out)"));
        } else {
            resetAction = menu.addAction(QStringLiteral("Reset View"));
        }
        QAction* chosen = menu.exec(event->globalPos());
        if (!chosen) return;
        if (zoomSelectedAction && chosen == zoomSelectedAction) {
            zoomToOutputScreen(screenId_);
        } else if (showAllAction && chosen == showAllAction) {
            showAllOutputScreens();
        } else if (resetAction && chosen == resetAction) {
            resetView();
        }
    }

    void mousePressEvent(QMouseEvent* event) override {
        if (!project_) return;
        if (event->button() == Qt::MiddleButton) {
            panning_ = true;
            panStartMouse_ = event->position();
            panStartPan_ = viewPan_;
            setCursor(Qt::ClosedHandCursor);
            event->accept();
            return;
        }
        if (event->button() != Qt::LeftButton) return;
        setFocus(Qt::MouseFocusReason);
        const QRectF area = stageArea();
        frozenStageArea_ = area;
        hasFrozenStageArea_ = true;
        const Point2f uv = widgetToUv(event->position(), area);
        constexpr double kGrabRadius = 16.0;
        constexpr double kEdgeRadius = 8.0;

        auto notifyPointChanged = [&]() {
            if (onSelectionDetailChanged) onSelectionDetailChanged();
        };

        if (mode_ == Mode::Stage) {
            StageDef* stage = activeStage(*project_);
            if (!stage) return;
            auto hitHandle = [&](const LayerDef* layer, int& handle) {
                if (!layer) return false;
                double best = kGrabRadius;
                handle = -1;
                const QPointF rot = layerRotationHandlePoint(*layer, *stage, area);
                const double rd = QLineF(rot, event->position()).length();
                if (rd < best) {
                    best = rd;
                    handle = 8;
                }
                for (int i = 0; i < 8; ++i) {
                    const QPointF h = layerHandlePoint(*layer, *stage, i, area);
                    const double hd = QLineF(h, event->position()).length();
                    if (hd < best) {
                        best = hd;
                        handle = i;
                    }
                }
                return handle >= 0;
            };
            auto beginHandleDrag = [&](LayerDef* layer, int handle) {
                if (onSelectLayer) onSelectLayer(layer->id);
                selectedLayerId_ = layer->id;
                selectedPointIndex_ = handle;
                dragKind_ = handle == 8 ? 3 : 2;
                dragCorner_ = handle;
                dragStartUv_ = uv;
                dragStartRegion_ = layer->dest;
                dragStartCrop_ = layer->crop;
                dragStartRotation_ = layer->rotationDeg;
                dragCrop_ = (event->modifiers() & Qt::AltModifier) != 0;
                if (handle == 8) {
                    const float sw = static_cast<float>(std::max(1, stage->canvasWidth));
                    const float sh = static_cast<float>(std::max(1, stage->canvasHeight));
                    const float cx = (layer->dest.x + layer->dest.w * 0.5f) * sw;
                    const float cy = (layer->dest.y + layer->dest.h * 0.5f) * sh;
                    dragStartAngle_ = std::atan2(uv.y * sh - cy, uv.x * sw - cx);
                }
                update();
                notifyPointChanged();
            };
            LayerDef* selected = nullptr;
            for (LayerDef& l : stage->layers)
                if (l.id == selectedLayerId_) selected = &l;
            int handle = -1;
            if (hitHandle(selected, handle)) {
                beginHandleDrag(selected, handle);
                return;
            }
            LayerDef* found = nullptr;
            for (auto it = stage->layers.rbegin(); it != stage->layers.rend(); ++it) {
                float lxPx = 0.0f, lyPx = 0.0f, halfW = 0.0f, halfH = 0.0f;
                if (stageLayerHit(*it, *stage, uv, lxPx, lyPx, halfW, halfH)) {
                    found = &*it;
                    break;
                }
            }
            if (found) {
                if (hitHandle(found, handle)) {
                    beginHandleDrag(found, handle);
                    return;
                }
                if (onSelectLayer) onSelectLayer(found->id);
                selectedLayerId_ = found->id;
                selectedPointIndex_ = -1;
                dragKind_ = 1;
                dragStartUv_ = uv;
                dragStartRegion_ = found->dest;
                dragStartCrop_ = found->crop;
                dragStartRotation_ = found->rotationDeg;
                dragCrop_ = false;
                update();
                notifyPointChanged();
            } else {
                selectedPointIndex_ = -1;
                update();
                notifyPointChanged();
            }
            return;
        }

        if (mode_ == Mode::Input) {
            StageDef* stage = activeStage(*project_);
            if (!stage) return;

            auto hitSliceHandle = [&](const SliceDef& s, int& outIdx, double& outDist) {
                outIdx = -1;
                outDist = kGrabRadius;
                if (!s.enabled) return false;
                const bool polyMode =
                    s.input.mode == RegionMode::Polygon && s.input.polygon.size() >= 3;
                if (polyMode) {
                    for (size_t i = 0; i < s.input.polygon.size(); ++i) {
                        const double d =
                            QLineF(uvToWidget(s.input.polygon[i], area), event->position())
                                .length();
                        if (d < outDist) {
                            outDist = d;
                            outIdx = static_cast<int>(i);
                        }
                    }
                } else {
                    const auto handles = inputRectHandles(s.input);
                    const QPointF knob = rectRotationKnobPoint(
                        uvToWidget({s.input.region.x + s.input.region.w * 0.5f,
                                    s.input.region.y + s.input.region.h * 0.5f},
                                   area),
                        uvToWidget(handles[4], area));
                    const double rd = QLineF(knob, event->position()).length();
                    if (rd < outDist) {
                        outDist = rd;
                        outIdx = 8;
                    }
                    for (int i = 0; i < 8; ++i) {
                        const double d =
                            QLineF(uvToWidget(handles[static_cast<size_t>(i)], area),
                                   event->position())
                                .length();
                        if (d < outDist) {
                            outDist = d;
                            outIdx = i;
                        }
                    }
                }
                return outIdx >= 0;
            };

            auto hitScreenHandle = [&](const ScreenDef& sc, int& outIdx, double& outDist) {
                outIdx = -1;
                outDist = kGrabRadius;
                if (!sc.enabled) return false;
                const auto handles = screenStageHandles(sc, *stage);
                const RectF r = screenStageRect(sc, *stage);
                const QPointF knob = rectRotationKnobPoint(
                    uvToWidget({r.x + r.w * 0.5f, r.y + r.h * 0.5f}, area),
                    uvToWidget(handles[4], area));
                const double rd = QLineF(knob, event->position()).length();
                if (rd < outDist) {
                    outDist = rd;
                    outIdx = 8;
                }
                for (int i = 0; i < 8; ++i) {
                    const double d =
                        QLineF(uvToWidget(handles[static_cast<size_t>(i)], area),
                               event->position())
                            .length();
                    if (d < outDist) {
                        outDist = d;
                        outIdx = i;
                    }
                }
                return outIdx >= 0;
            };

            auto hitContourOrInside = [&](const std::vector<Point2f>& pts) {
                if (pts.size() < 3) return false;
                if (pointInPoints(pts, uv.x, uv.y)) return true;
                for (size_t i = 0; i < pts.size(); ++i) {
                    const QPointF a = uvToWidget(pts[i], area);
                    const QPointF b = uvToWidget(pts[(i + 1) % pts.size()], area);
                    if (pointToSegmentDist(event->position(), a, b) < kEdgeRadius) return true;
                }
                return false;
            };

            auto beginSliceDrag = [&](const SliceDef& s, int handleIdx) {
                inputFocusScreen_ = false;
                dragTargetDisplay_ = false;
                sliceId_ = s.id;
                screenId_ = s.screenId;
                if (onSelectSlice) onSelectSlice(s.id);
                selectedPointIndex_ = handleIdx;
                dragCorner_ = handleIdx;
                dragStartUv_ = uv;
                dragStartRegion_ = s.input.region;
                dragStartPolygon_ = s.input.polygon;
                dragStartRotation_ = s.input.rotationDeg;
                const bool polyMode =
                    s.input.mode == RegionMode::Polygon && s.input.polygon.size() >= 3;
                if (handleIdx < 0) {
                    dragKind_ = 1;
                } else if (polyMode) {
                    dragKind_ = 3;
                } else if (handleIdx == 8) {
                    dragKind_ = 4;
                    const float cx = s.input.region.x + s.input.region.w * 0.5f;
                    const float cy = s.input.region.y + s.input.region.h * 0.5f;
                    dragStartAngle_ = std::atan2(uv.y - cy, uv.x - cx);
                } else {
                    dragKind_ = 2;
                }
                update();
                notifyPointChanged();
            };

            auto beginScreenDrag = [&](const ScreenDef& sc, int handleIdx) {
                inputFocusScreen_ = true;
                dragTargetDisplay_ = true;
                screenId_ = sc.id;
                if (onSelectScreen) onSelectScreen(sc.id);
                selectedPointIndex_ = handleIdx;
                dragCorner_ = handleIdx;
                dragStartUv_ = uv;
                dragStartRegion_ = screenStageRect(sc, *stage);
                dragStartScreenX_ = sc.stageX;
                dragStartScreenY_ = sc.stageY;
                dragStartScreenScaleX_ = sc.stageScaleX;
                dragStartScreenScaleY_ = sc.stageScaleY;
                dragStartRotation_ = sc.stageRotationDeg;
                if (handleIdx < 0) {
                    dragKind_ = 1;
                } else if (handleIdx == 8) {
                    dragKind_ = 4;
                    const float cx = dragStartRegion_.x + dragStartRegion_.w * 0.5f;
                    const float cy = dragStartRegion_.y + dragStartRegion_.h * 0.5f;
                    dragStartAngle_ = std::atan2(uv.y - cy, uv.x - cx);
                } else {
                    dragKind_ = 2;
                }
                update();
                notifyPointChanged();
            };

            // 1. Active item handles ALWAYS win first (never blocked by pointInPoints!).
            if (inputFocusScreen_) {
                for (const ScreenDef& sc : project_->displays) {
                    if (sc.id != screenId_ || !sc.enabled) continue;
                    int h = -1;
                    double d = 0.0;
                    if (hitScreenHandle(sc, h, d)) {
                        beginScreenDrag(sc, h);
                        return;
                    }
                }
            } else {
                for (const SliceDef& s : project_->slices) {
                    if (s.id != sliceId_ || !s.enabled) continue;
                    int h = -1;
                    double d = 0.0;
                    if (hitSliceHandle(s, h, d)) {
                        beginSliceDrag(s, h);
                        return;
                    }
                }
            }

            // 2. Clicking a Display header badge pill always selects & drags that Display.
            for (auto it = displayTagRects_.rbegin(); it != displayTagRects_.rend(); ++it) {
                if (it->second.contains(event->position())) {
                    for (const ScreenDef& sc : project_->displays) {
                        if (sc.id == it->first && sc.enabled) {
                            beginScreenDrag(sc, -1);
                            return;
                        }
                    }
                }
            }

            // 3. Other handles: test current focus class first, then the other class.
            auto tryAnySliceHandle = [&]() -> bool {
                const SliceDef* bestSlice = nullptr;
                int bestIdx = -1;
                double bestDist = kGrabRadius;
                for (auto it = project_->slices.rbegin(); it != project_->slices.rend(); ++it) {
                    int h = -1;
                    double d = 0.0;
                    if (hitSliceHandle(*it, h, d) && d < bestDist) {
                        bestDist = d;
                        bestIdx = h;
                        bestSlice = &*it;
                    }
                }
                if (bestSlice) {
                    beginSliceDrag(*bestSlice, bestIdx);
                    return true;
                }
                return false;
            };
            auto tryAnyScreenHandle = [&]() -> bool {
                const ScreenDef* bestScreen = nullptr;
                int bestIdx = -1;
                double bestDist = kGrabRadius;
                for (auto it = project_->displays.rbegin(); it != project_->displays.rend();
                     ++it) {
                    int h = -1;
                    double d = 0.0;
                    if (hitScreenHandle(*it, h, d) && d < bestDist) {
                        bestDist = d;
                        bestIdx = h;
                        bestScreen = &*it;
                    }
                }
                if (bestScreen) {
                    beginScreenDrag(*bestScreen, bestIdx);
                    return true;
                }
                return false;
            };

            if (inputFocusScreen_) {
                if (tryAnyScreenHandle()) return;
                if (tryAnySliceHandle()) return;
            } else {
                if (tryAnySliceHandle()) return;
                if (tryAnyScreenHandle()) return;
            }

            // 4. Contour / body hit: respect current focus mode so Display & Slice sharing
            //    the same rectangle never fight each other.
            auto tryScreenBody = [&]() -> bool {
                for (auto it = project_->displays.rbegin(); it != project_->displays.rend();
                     ++it) {
                    if (!it->enabled) continue;
                    const auto c = screenStageCorners(*it, *stage);
                    if (hitContourOrInside(std::vector<Point2f>(c.begin(), c.end()))) {
                        beginScreenDrag(*it, -1);
                        return true;
                    }
                }
                return false;
            };
            auto trySliceBody = [&]() -> bool {
                for (auto it = project_->slices.rbegin(); it != project_->slices.rend(); ++it) {
                    if (!it->enabled) continue;
                    const bool polyMode =
                        it->input.mode == RegionMode::Polygon && it->input.polygon.size() >= 3;
                    std::vector<Point2f> pts;
                    if (polyMode) {
                        pts = it->input.polygon;
                    } else {
                        const auto c = inputRectCorners(it->input);
                        pts.assign(c.begin(), c.end());
                    }
                    if (hitContourOrInside(pts)) {
                        beginSliceDrag(*it, -1);
                        return true;
                    }
                }
                return false;
            };

            if (inputFocusScreen_) {
                if (tryScreenBody()) return;
                if (trySliceBody()) return;
            } else {
                if (trySliceBody()) return;
                if (tryScreenBody()) return;
            }

            selectedPointIndex_ = -1;
            update();
            notifyPointChanged();
            return;
        }

        if (mode_ == Mode::Output) {
            const auto layouts = outputLayouts();
            selectedMeshNode_ = -1;
            auto shapeForScreen = [&](uint64_t sid) -> QRectF {
                for (const OutputShape& sh : layouts)
                    if (sh.screenId == sid) return sh.rect;
                return QRectF();
            };
            // Screen-local UV of the pointer inside a screen's shape rect.
            auto localUv = [&](uint64_t sid) -> Point2f {
                const QRectF sr = shapeForScreen(sid);
                if (sr.width() <= 0.0 || sr.height() <= 0.0) return uv;
                return widgetToUv(event->position(), sr);
            };
            // Handle-first hit test on the selected slice so corners outside the quad are
            // effortless to grab.
            auto hitOutputCorner = [&](const SliceDef& s, int& corner, double& dist) {
                corner = -1;
                dist = kGrabRadius;
                if (!s.enabled) return false;
                const QRectF sr = shapeForScreen(s.screenId);
                if (sr.width() <= 0.0 || sr.height() <= 0.0) return false;
                for (int i = 0; i < 4; ++i) {
                    const Point2f c = forwardOut(s.output, s.output.perspective[i].x,
                                                 s.output.perspective[i].y);
                    const double d = QLineF(uvToWidget(c, sr), event->position()).length();
                    if (d < dist) {
                        dist = d;
                        corner = i;
                    }
                }
                return corner >= 0;
            };
            // 1. Handles of the currently selected slice win first.
            for (const SliceDef& s : project_->slices) {
                if (s.id != sliceId_) continue;
                int c = -1;
                double d = 0.0;
                if (hitOutputCorner(s, c, d)) {
                    selectedPointIndex_ = c;
                    dragStartUv_ = localUv(s.screenId);
                    dragKind_ = 2;
                    dragCorner_ = c;
                    update();
                    notifyPointChanged();
                    return;
                }
            }
            // 1b. Warp-mesh node handles (calibration overlay). The 4 perspective corners
            //     above take priority; this grabs interior/subdivision nodes.
            if (calibration_) {
                const MeshNodeHit mh = outputMeshNodeAt(event->position());
                if (mh.node >= 0) {
                    const SliceDef* ms = nullptr;
                    for (const SliceDef& s : project_->slices)
                        if (s.id == mh.sliceId) {
                            ms = &s;
                            break;
                        }
                    if (ms) {
                        if (ms->screenId != screenId_) {
                            screenId_ = ms->screenId;
                            if (onSelectScreen) onSelectScreen(ms->screenId);
                        }
                        if (onSelectSlice) onSelectSlice(ms->id);
                        sliceId_ = ms->id;
                        selectedPointIndex_ = -1;
                        selectedMeshNode_ = mh.node;
                        hoverMeshNode_ = mh.node;
                        hoverMeshSlice_ = ms->id;
                        hoverMeshDrag_ = !mh.bezier;
                        dragStartUv_ = localUv(ms->screenId);
                        if (mh.bezier) {
                            // Bezier cage point: select only. Never fall through to a
                            // body translate — that is the accidental "screen transform".
                            dragKind_ = 0;
                            dragMeshNode_ = -1;
                        } else {
                            dragKind_ = 5;
                            dragMeshNode_ = mh.node;
                        }
                        update();
                        notifyPointChanged();
                        return;
                    }
                }
            }
            // 2. Nearest perspective corner across ALL slices: a point handle must win over
            //    the body translate sitting underneath it, whichever slice is on top.
            const SliceDef* found = nullptr;
            int foundCorner = -1;
            double bestCornerDist = kGrabRadius;
            for (const SliceDef& s : project_->slices) {
                if (!s.enabled) continue;
                int c = -1;
                double d = 0.0;
                if (hitOutputCorner(s, c, d) && d < bestCornerDist) {
                    bestCornerDist = d;
                    found = &s;
                    foundCorner = c;
                }
            }
            if (found) {
                if (found->screenId != screenId_) {
                    screenId_ = found->screenId;
                    if (onSelectScreen) onSelectScreen(found->screenId);
                }
                if (onSelectSlice) onSelectSlice(found->id);
                sliceId_ = found->id;
                dragStartUv_ = localUv(found->screenId);
                selectedPointIndex_ = foundCorner;
                dragCorner_ = foundCorner;
                dragKind_ = 2;
                update();
                notifyPointChanged();
                return;
            }
            // 3. Slice body across all screen shapes (topmost first) -> translate the
            //    output placement (the "screen transform").
            found = nullptr;
            for (auto it = project_->slices.rbegin(); it != project_->slices.rend(); ++it) {
                const SliceDef& s = *it;
                if (!s.enabled) continue;
                const QRectF sr = shapeForScreen(s.screenId);
                if (sr.width() <= 0.0 || sr.height() <= 0.0) continue;
                const Point2f luv = widgetToUv(event->position(), sr);
                std::array<Point2f, 4> corners;
                for (int i = 0; i < 4; ++i)
                    corners[static_cast<size_t>(i)] =
                        forwardOut(s.output, s.output.perspective[i].x,
                                   s.output.perspective[i].y);
                if (pointInQuad(corners, luv.x, luv.y)) {
                    found = &s;
                    break;
                }
            }
            if (found) {
                if (found->screenId != screenId_) {
                    screenId_ = found->screenId;
                    if (onSelectScreen) onSelectScreen(found->screenId);
                }
                if (onSelectSlice) onSelectSlice(found->id);
                sliceId_ = found->id;
                dragStartUv_ = localUv(found->screenId);
                dragStartOutX_ = found->output.x;
                dragStartOutY_ = found->output.y;
                selectedPointIndex_ = -1;
                dragCorner_ = -1;
                dragKind_ = 1;
                update();
                notifyPointChanged();
                return;
            }
            // 4. Click on a screen shape body selects that screen (no slice drag).
            const uint64_t hitScreen = outputScreenAt(event->position());
            if (hitScreen != 0) {
                if (hitScreen != screenId_) {
                    screenId_ = hitScreen;
                    selectedPointIndex_ = -1;
                    if (onSelectScreen) onSelectScreen(hitScreen);
                }
                update();
                notifyPointChanged();
                return;
            }
            selectedPointIndex_ = -1;
            update();
            notifyPointChanged();
        }
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if (!project_) return;
        if (panning_) {
            viewPan_ = panStartPan_ + (event->position() - panStartMouse_);
            update();
            event->accept();
            return;
        }
        const QRectF area = stageArea();

        // Hover feedback when not dragging: highlight handle under cursor & set cursor shape.
        if (dragKind_ == 0 || !(event->buttons() & Qt::LeftButton)) {
            constexpr double kHoverRadius = 16.0;
            int newHover = -1;
            bool overBody = false;
            bool meshHoverChanged = false;
            const Point2f uv = widgetToUv(event->position(), area);
            if (mode_ == Mode::Stage) {
                if (const StageDef* stage = activeStage(*project_)) {
                    for (const LayerDef& l : stage->layers) {
                        if (l.id != selectedLayerId_) continue;
                        double best = kHoverRadius;
                        const double rd =
                            QLineF(layerRotationHandlePoint(l, *stage, area), event->position())
                                .length();
                        if (rd < best) {
                            best = rd;
                            newHover = 8;
                        }
                        for (int i = 0; i < 8; ++i) {
                            const double d =
                                QLineF(layerHandlePoint(l, *stage, i, area), event->position())
                                    .length();
                            if (d < best) {
                                best = d;
                                newHover = i;
                            }
                        }
                        float lx = 0, ly = 0, hw = 0, hh = 0;
                        overBody = stageLayerHit(l, *stage, uv, lx, ly, hw, hh);
                        break;
                    }
                }
            } else if (mode_ == Mode::Input) {
                if (const StageDef* stage = activeStage(*project_)) {
                    double best = kHoverRadius;
                    if (inputFocusScreen_) {
                        for (const ScreenDef& sc : project_->displays) {
                            if (!sc.enabled || sc.id != screenId_) continue;
                            const auto handles = screenStageHandles(sc, *stage);
                            const RectF r = screenStageRect(sc, *stage);
                            const QPointF knob = rectRotationKnobPoint(
                                uvToWidget({r.x + r.w * 0.5f, r.y + r.h * 0.5f}, area),
                                uvToWidget(handles[4], area));
                            const double rd = QLineF(knob, event->position()).length();
                            if (rd < best) {
                                best = rd;
                                newHover = 8;
                            }
                            for (int i = 0; i < 8; ++i) {
                                const double d =
                                    QLineF(uvToWidget(handles[static_cast<size_t>(i)], area),
                                           event->position())
                                        .length();
                                if (d < best) {
                                    best = d;
                                    newHover = i;
                                }
                            }
                            const auto c = screenStageCorners(sc, *stage);
                            overBody = pointInPoints(std::vector<Point2f>(c.begin(), c.end()),
                                                     uv.x, uv.y);
                            break;
                        }
                    } else {
                        for (const SliceDef& s : project_->slices) {
                            if (!s.enabled || s.id != sliceId_) continue;
                            const bool polyMode = s.input.mode == RegionMode::Polygon &&
                                                  s.input.polygon.size() >= 3;
                            if (polyMode) {
                                for (size_t i = 0; i < s.input.polygon.size(); ++i) {
                                    const double d = QLineF(uvToWidget(s.input.polygon[i], area),
                                                            event->position())
                                                         .length();
                                    if (d < best) {
                                        best = d;
                                        newHover = static_cast<int>(i);
                                    }
                                }
                                overBody = pointInPoints(s.input.polygon, uv.x, uv.y);
                            } else {
                                const auto handles = inputRectHandles(s.input);
                                const QPointF knob = rectRotationKnobPoint(
                                    uvToWidget({s.input.region.x + s.input.region.w * 0.5f,
                                                s.input.region.y + s.input.region.h * 0.5f},
                                               area),
                                    uvToWidget(handles[4], area));
                                const double rd = QLineF(knob, event->position()).length();
                                if (rd < best) {
                                    best = rd;
                                    newHover = 8;
                                }
                                for (int i = 0; i < 8; ++i) {
                                    const double d = QLineF(
                                        uvToWidget(handles[static_cast<size_t>(i)], area),
                                        event->position())
                                                         .length();
                                    if (d < best) {
                                        best = d;
                                        newHover = i;
                                    }
                                }
                                const auto c = inputRectCorners(s.input);
                                overBody = pointInPoints(
                                    std::vector<Point2f>(c.begin(), c.end()), uv.x, uv.y);
                            }
                            break;
                        }
                    }
                }
                for (const auto& tag : displayTagRects_) {
                    if (tag.second.contains(event->position())) overBody = true;
                }
            } else if (mode_ == Mode::Output) {
                const auto layouts = outputLayouts();
                QRectF activeShape;
                for (const OutputShape& sh : layouts)
                    if (sh.screenId == screenId_) activeShape = sh.rect;
                double best = kHoverRadius;
                for (const SliceDef& s : project_->slices) {
                    if (!s.enabled || s.id != sliceId_) continue;
                    QRectF sr;
                    for (const OutputShape& sh : layouts)
                        if (sh.screenId == s.screenId) sr = sh.rect;
                    if (sr.width() <= 0.0) continue;
                    for (int i = 0; i < 4; ++i) {
                        const Point2f c = forwardOut(s.output, s.output.perspective[i].x,
                                                     s.output.perspective[i].y);
                        const double d = QLineF(uvToWidget(c, sr), event->position()).length();
                        if (d < best) {
                            best = d;
                            newHover = i;
                        }
                    }
                    break;
                }
                int meshHoverNode = -1;
                uint64_t meshHoverSlice = 0;
                bool meshHoverDrag = false;
                if (calibration_ && newHover < 0) {
                    const MeshNodeHit mh = outputMeshNodeAt(event->position());
                    if (mh.node >= 0) {
                        meshHoverNode = mh.node;
                        meshHoverSlice = mh.sliceId;
                        meshHoverDrag = !mh.bezier;
                    }
                }
                if (newHover < 0 && meshHoverNode < 0 &&
                    activeShape.contains(event->position()))
                    overBody = true;
                meshHoverChanged = meshHoverNode != hoverMeshNode_ ||
                                   meshHoverSlice != hoverMeshSlice_ ||
                                   meshHoverDrag != hoverMeshDrag_;
                hoverMeshNode_ = meshHoverNode;
                hoverMeshSlice_ = meshHoverSlice;
                hoverMeshDrag_ = meshHoverDrag;
            }
            const bool overMeshNode = mode_ == Mode::Output && hoverMeshNode_ >= 0;
            setCursor(newHover >= 0
                          ? Qt::CrossCursor
                          : (overMeshNode && hoverMeshDrag_ ? Qt::PointingHandCursor
                                                            : (overBody ? Qt::SizeAllCursor
                                                                        : Qt::ArrowCursor)));
            if (newHover != hoveredPointIndex_) {
                hoveredPointIndex_ = newHover;
                update();
            }
            if (meshHoverChanged) update();
            return;
        }

        const Point2f uv = widgetToUv(event->position(), area);
        if (mode_ == Mode::Stage) {
            StageDef* stage = activeStage(*project_);
            if (!stage) return;
            LayerDef* layer = nullptr;
            for (LayerDef& l : stage->layers)
                if (l.id == selectedLayerId_) layer = &l;
            if (!layer) return;
            if (dragKind_ == 3) {
                const float sw = static_cast<float>(std::max(1, stage->canvasWidth));
                const float sh = static_cast<float>(std::max(1, stage->canvasHeight));
                const float cx = (dragStartRegion_.x + dragStartRegion_.w * 0.5f) * sw;
                const float cy = (dragStartRegion_.y + dragStartRegion_.h * 0.5f) * sh;
                const float angle = std::atan2(uv.y * sh - cy, uv.x * sw - cx);
                float deltaDeg = (angle - dragStartAngle_) * 180.0f / kPi;
                while (deltaDeg > 180.0f) deltaDeg -= 360.0f;
                while (deltaDeg < -180.0f) deltaDeg += 360.0f;
                float deg = dragStartRotation_ + deltaDeg;
                if ((event->modifiers() & Qt::ShiftModifier) != 0)
                    deg = std::round(deg / 15.0f) * 15.0f;
                layer->rotationDeg = std::remainder(deg, 360.0f);
            } else {
                applyStageLayerDrag(layer, *stage, uv,
                                    (event->modifiers() & Qt::ShiftModifier) != 0);
            }
            update();
            if (onChanged) onChanged();
            return;
        }

        if (mode_ == Mode::Input && dragTargetDisplay_) {
            StageDef* stage = activeStage(*project_);
            if (!stage) return;
            ScreenDef* screen = nullptr;
            for (ScreenDef& sc : project_->displays)
                if (sc.id == screenId_) screen = &sc;
            if (!screen) return;
            const RectF prevRect = screenStageRect(*screen, *stage);
            const float prevRot = screen->stageRotationDeg;
            const float sw = static_cast<float>(std::max(1, stage->canvasWidth));
            const float sh = static_cast<float>(std::max(1, stage->canvasHeight));
            const float natW = static_cast<float>(std::max(1, screen->width));
            const float natH = static_cast<float>(std::max(1, screen->height));

            if (dragKind_ == 1) {
                screen->stageX = dragStartScreenX_ + (uv.x - dragStartUv_.x) * sw;
                screen->stageY = dragStartScreenY_ + (uv.y - dragStartUv_.y) * sh;
            } else if (dragKind_ == 4) {
                const float cx = dragStartRegion_.x + dragStartRegion_.w * 0.5f;
                const float cy = dragStartRegion_.y + dragStartRegion_.h * 0.5f;
                const float angle = std::atan2(uv.y - cy, uv.x - cx);
                float deltaDeg = (angle - dragStartAngle_) * 180.0f / kPi;
                while (deltaDeg > 180.0f) deltaDeg -= 360.0f;
                while (deltaDeg < -180.0f) deltaDeg += 360.0f;
                float deg = dragStartRotation_ + deltaDeg;
                if ((event->modifiers() & Qt::ShiftModifier) != 0)
                    deg = std::round(deg / 15.0f) * 15.0f;
                screen->stageRotationDeg = std::remainder(deg, 360.0f);
            } else if (dragKind_ == 2) {
                // Corner handles lock native aspect ratio by default; Shift allows free stretch.
                const bool isCorner = dragCorner_ >= 0 && dragCorner_ < 4;
                const bool shift = (event->modifiers() & Qt::ShiftModifier) != 0;
                const bool keepAspect = isCorner ? !shift : shift;
                const RectF nr = resizeRotatedUvRect(dragStartRegion_, dragStartRotation_,
                                                     dragCorner_, uv, keepAspect);
                screen->stageX = nr.x * sw;
                screen->stageY = nr.y * sh;
                screen->stageScaleX =
                    std::clamp((nr.w * sw) / natW, d::kMinScale, d::kMaxScale);
                screen->stageScaleY =
                    std::clamp((nr.h * sh) / natH, d::kMinScale, d::kMaxScale);
            }
            syncScreenSlicesToStageTransform(*project_, screen->id, prevRect, prevRot);
            update();
            if (onChanged) onChanged();
            return;
        }

        SliceDef* slice = nullptr;
        for (SliceDef& s : project_->slices)
            if (s.id == sliceId_) slice = &s;
        if (!slice) return;
        if (mode_ == Mode::Input && slice->input.mode == RegionMode::Rect) {
            if (dragKind_ == 4) {
                const float cx = dragStartRegion_.x + dragStartRegion_.w * 0.5f;
                const float cy = dragStartRegion_.y + dragStartRegion_.h * 0.5f;
                const float angle = std::atan2(uv.y - cy, uv.x - cx);
                float deltaDeg = (angle - dragStartAngle_) * 180.0f / kPi;
                while (deltaDeg > 180.0f) deltaDeg -= 360.0f;
                while (deltaDeg < -180.0f) deltaDeg += 360.0f;
                float deg = dragStartRotation_ + deltaDeg;
                if ((event->modifiers() & Qt::ShiftModifier) != 0)
                    deg = std::round(deg / 15.0f) * 15.0f;
                slice->input.rotationDeg = std::remainder(deg, 360.0f);
            } else if (dragKind_ == 2) {
                const bool keepAspect = (event->modifiers() & Qt::ShiftModifier) != 0;
                slice->input.region =
                    resizeRotatedUvRect(dragStartRegion_, slice->input.rotationDeg, dragCorner_,
                                        uv, keepAspect);
            } else {
                slice->input.region.x =
                    std::clamp(dragStartRegion_.x + (uv.x - dragStartUv_.x), -4.0f, 5.0f);
                slice->input.region.y =
                    std::clamp(dragStartRegion_.y + (uv.y - dragStartUv_.y), -4.0f, 5.0f);
            }
        } else if (mode_ == Mode::Input && dragKind_ == 3 &&
                   slice->input.mode == RegionMode::Polygon) {
            if (dragCorner_ >= 0 &&
                static_cast<size_t>(dragCorner_) < slice->input.polygon.size()) {
                slice->input.polygon[static_cast<size_t>(dragCorner_)] =
                    Point2f{std::clamp(uv.x, -4.0f, 5.0f), std::clamp(uv.y, -4.0f, 5.0f)};
            }
        } else if (mode_ == Mode::Input && dragKind_ == 1) {
            const float dx = uv.x - dragStartUv_.x;
            const float dy = uv.y - dragStartUv_.y;
            for (size_t i = 0; i < slice->input.polygon.size() &&
                               i < dragStartPolygon_.size();
                 ++i) {
                slice->input.polygon[i].x = dragStartPolygon_[i].x + dx;
                slice->input.polygon[i].y = dragStartPolygon_[i].y + dy;
            }
        } else if (mode_ == Mode::Output) {
            // Output transforms are screen-local UV; map the pointer through the dragged
            // slice's own screen shape rect in the shared workspace.
            QRectF sr;
            for (const OutputShape& sh : outputLayouts())
                if (sh.screenId == slice->screenId) sr = sh.rect;
            const Point2f local =
                sr.width() > 0.0 ? widgetToUv(event->position(), sr) : uv;
            if (dragKind_ == 5) {
                WarpMesh& mesh = slice->output.mesh;
                if (dragMeshNode_ >= 0 &&
                    static_cast<size_t>(dragMeshNode_) < mesh.offsets.size() &&
                    mesh.cols >= 2 && mesh.rows >= 2) {
                    // Pointer screen UV -> output placement space -> perspective-quad space
                    // -> canonical unit square (grid UV + node offset). The node offset is the
                    // difference between that canonical point and the node's base grid UV.
                    const Point2f quad = inverseOut(slice->output, local.x, local.y);
                    const auto H = computeHomographyForQuad(slice->output.perspective);
                    const Point2f domain =
                        applyHomography3x3(invertHomography3x3(H), quad.x, quad.y);
                    const int cc = dragMeshNode_ % mesh.cols;
                    const int rr = dragMeshNode_ / mesh.cols;
                    const float gu =
                        static_cast<float>(cc) / static_cast<float>(mesh.cols - 1);
                    const float gv =
                        static_cast<float>(rr) / static_cast<float>(mesh.rows - 1);
                    mesh.offsets[static_cast<size_t>(dragMeshNode_)] = Point2f{
                        std::clamp(domain.x, 0.0f, 1.0f) - gu,
                        std::clamp(domain.y, 0.0f, 1.0f) - gv};
                }
            } else if (dragKind_ == 2) {
                const Point2f warp = inverseOut(slice->output, local.x, local.y);
                slice->output.perspective[static_cast<size_t>(dragCorner_)] = warp;
            } else {
                slice->output.x = dragStartOutX_ + (local.x - dragStartUv_.x);
                slice->output.y = dragStartOutY_ + (local.y - dragStartUv_.y);
            }
        }
        update();
        if (onChanged) onChanged();
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() == Qt::MiddleButton && panning_) {
            panning_ = false;
            setCursor(Qt::ArrowCursor);
            event->accept();
            return;
        }
        if (event->button() != Qt::LeftButton) return;
        dragKind_ = 0;
        dragCorner_ = -1;
        dragMeshNode_ = -1;
        dragTargetDisplay_ = false;
        if (hasFrozenStageArea_) {
            hasFrozenStageArea_ = false;
            update();
        }
    }

    bool focusNextPrevChild(bool) override {
        // Keep Tab / Shift+Tab inside the canvas to cycle active contour/corner points.
        return false;
    }

    void keyPressEvent(QKeyEvent* event) override {
        if (!project_) {
            QWidget::keyPressEvent(event);
            return;
        }
        if (event->key() == Qt::Key_Escape) {
            if (selectedPointIndex_ >= 0) {
                selectedPointIndex_ = -1;
                update();
                if (onSelectionDetailChanged) onSelectionDetailChanged();
                event->accept();
                return;
            }
            QWidget::keyPressEvent(event);
            return;
        }
        if (event->key() == Qt::Key_Tab || event->key() == Qt::Key_Backtab) {
            int count = 0;
            if (mode_ == Mode::Stage) {
                count = 8;
            } else if (mode_ == Mode::Input) {
                if (inputFocusScreen_) {
                    count = 8;
                } else {
                    for (const SliceDef& s : project_->slices) {
                        if (s.id != sliceId_) continue;
                        count = (s.input.mode == RegionMode::Polygon &&
                                 s.input.polygon.size() >= 3)
                                    ? static_cast<int>(s.input.polygon.size())
                                    : 8;
                        break;
                    }
                }
            } else if (mode_ == Mode::Output) {
                count = 4;
            }
            if (count > 0) {
                const bool back = event->key() == Qt::Key_Backtab ||
                                  (event->modifiers() & Qt::ShiftModifier) != 0;
                if (selectedPointIndex_ < 0)
                    selectedPointIndex_ = back ? (count - 1) : 0;
                else
                    selectedPointIndex_ = (selectedPointIndex_ + (back ? count - 1 : 1)) % count;
                update();
                if (onSelectionDetailChanged) onSelectionDetailChanged();
                event->accept();
                return;
            }
        }

        int ax = 0, ay = 0;
        switch (event->key()) {
        case Qt::Key_Left: ax = -1; break;
        case Qt::Key_Right: ax = 1; break;
        case Qt::Key_Up: ay = -1; break;
        case Qt::Key_Down: ay = 1; break;
        default:
            QWidget::keyPressEvent(event);
            return;
        }
        const float stepPx = (event->modifiers() & Qt::ShiftModifier)
                                 ? 10.0f
                                 : ((event->modifiers() & Qt::AltModifier) ? 0.25f : 1.0f);
        const float dxPx = static_cast<float>(ax) * stepPx;
        const float dyPx = static_cast<float>(ay) * stepPx;
        StageDef* stage = activeStage(*project_);
        const float sw = static_cast<float>(stage ? std::max(1, stage->canvasWidth) : 1920);
        const float sh = static_cast<float>(stage ? std::max(1, stage->canvasHeight) : 1080);
        const float du = dxPx / sw;
        const float dv = dyPx / sh;

        bool changed = false;
        if (mode_ == Mode::Stage && stage) {
            for (LayerDef& l : stage->layers) {
                if (l.id != selectedLayerId_) continue;
                if (selectedPointIndex_ >= 0 && selectedPointIndex_ < 8) {
                    const auto handles = layerHandleSigns();
                    const Point2f sgn = handles[static_cast<size_t>(selectedPointIndex_)];
                    const QPointF hp = layerHandlePoint(l, *stage, selectedPointIndex_,
                                                        QRectF(0, 0, sw, sh));
                    dragKind_ = 2;
                    dragCorner_ = selectedPointIndex_;
                    dragCrop_ = false;
                    dragStartRegion_ = l.dest;
                    dragStartRotation_ = l.rotationDeg;
                    (void)sgn;
                    applyStageLayerDrag(&l, *stage,
                                        Point2f{static_cast<float>(hp.x() + dxPx) / sw,
                                                static_cast<float>(hp.y() + dyPx) / sh},
                                        false);
                    dragKind_ = 0;
                } else {
                    l.dest.x += du;
                    l.dest.y += dv;
                }
                changed = true;
                break;
            }
        } else if (mode_ == Mode::Input && stage) {
            if (inputFocusScreen_) {
                for (ScreenDef& sc : project_->displays) {
                    if (sc.id != screenId_) continue;
                    const RectF prevRect = screenStageRect(sc, *stage);
                    const float prevRot = sc.stageRotationDeg;
                    if (selectedPointIndex_ >= 0 && selectedPointIndex_ < 8) {
                        const auto handles = screenStageHandles(sc, *stage);
                        const Point2f target{
                            handles[static_cast<size_t>(selectedPointIndex_)].x + du,
                            handles[static_cast<size_t>(selectedPointIndex_)].y + dv};
                        const RectF nr = resizeRotatedUvRect(prevRect, sc.stageRotationDeg,
                                                             selectedPointIndex_, target, false);
                        const float natW = static_cast<float>(std::max(1, sc.width));
                        const float natH = static_cast<float>(std::max(1, sc.height));
                        sc.stageX = nr.x * sw;
                        sc.stageY = nr.y * sh;
                        sc.stageScaleX =
                            std::clamp((nr.w * sw) / natW, d::kMinScale, d::kMaxScale);
                        sc.stageScaleY =
                            std::clamp((nr.h * sh) / natH, d::kMinScale, d::kMaxScale);
                    } else {
                        sc.stageX += dxPx;
                        sc.stageY += dyPx;
                    }
                    syncScreenSlicesToStageTransform(*project_, sc.id, prevRect, prevRot);
                    changed = true;
                    break;
                }
            } else {
                for (SliceDef& s : project_->slices) {
                    if (s.id != sliceId_) continue;
                    const bool polyMode =
                        s.input.mode == RegionMode::Polygon && s.input.polygon.size() >= 3;
                    if (polyMode) {
                        if (selectedPointIndex_ >= 0 &&
                            static_cast<size_t>(selectedPointIndex_) < s.input.polygon.size()) {
                            Point2f& pt =
                                s.input.polygon[static_cast<size_t>(selectedPointIndex_)];
                            pt.x = std::clamp(pt.x + du, -4.0f, 5.0f);
                            pt.y = std::clamp(pt.y + dv, -4.0f, 5.0f);
                        } else {
                            for (Point2f& pt : s.input.polygon) {
                                pt.x = std::clamp(pt.x + du, -4.0f, 5.0f);
                                pt.y = std::clamp(pt.y + dv, -4.0f, 5.0f);
                            }
                        }
                    } else {
                        if (selectedPointIndex_ >= 0 && selectedPointIndex_ < 8) {
                            const auto handles = inputRectHandles(s.input);
                            const Point2f target{
                                handles[static_cast<size_t>(selectedPointIndex_)].x + du,
                                handles[static_cast<size_t>(selectedPointIndex_)].y + dv};
                            s.input.region = resizeRotatedUvRect(
                                s.input.region, s.input.rotationDeg, selectedPointIndex_, target,
                                false);
                        } else {
                            s.input.region.x = std::clamp(s.input.region.x + du, -4.0f, 5.0f);
                            s.input.region.y = std::clamp(s.input.region.y + dv, -4.0f, 5.0f);
                        }
                    }
                    changed = true;
                    break;
                }
            }
        } else if (mode_ == Mode::Output) {
            float outW = 1920.0f, outH = 1080.0f;
            for (const ScreenDef& sc : project_->displays) {
                if (sc.id == screenId_) {
                    outW = static_cast<float>(std::max(1, sc.width));
                    outH = static_cast<float>(std::max(1, sc.height));
                    break;
                }
            }
            const float odu = dxPx / outW;
            const float odv = dyPx / outH;
            for (SliceDef& s : project_->slices) {
                if (s.id != sliceId_) continue;
                if (selectedPointIndex_ >= 0 && selectedPointIndex_ < 4) {
                    const size_t idx = static_cast<size_t>(selectedPointIndex_);
                    const Point2f cur = forwardOut(s.output, s.output.perspective[idx].x,
                                                   s.output.perspective[idx].y);
                    s.output.perspective[idx] = inverseOut(s.output, cur.x + odu, cur.y + odv);
                } else {
                    s.output.x += odu;
                    s.output.y += odv;
                }
                changed = true;
                break;
            }
        }

        if (changed) {
            update();
            if (onChanged) onChanged();
            if (onSelectionDetailChanged) onSelectionDetailChanged();
            event->accept();
            return;
        }
        QWidget::keyPressEvent(event);
    }

private:
    QRectF fittedRect() const {
        const float aspect = static_cast<float>(aspectW_) / static_cast<float>(aspectH_);
        const QRectF avail = QRectF(rect()).adjusted(6, 6, -6, -6);
        float w = static_cast<float>(avail.width());
        float h = w / aspect;
        if (h > avail.height()) {
            h = static_cast<float>(avail.height());
            w = h * aspect;
        }
        return QRectF(avail.left() + (avail.width() - w) * 0.5,
                      avail.top() + (avail.height() - h) * 0.5, w, h);
    }

    // --- Output overview workspace ---------------------------------------
    // All Screens live as aspect-correct shapes inside one shared normalized
    // [0..1] workspace laid out as a simple grid. Each Screen's own UV space is
    // its shape rect, so slice/perspective math stays screen-local.
    struct OutputShape {
        uint64_t screenId = 0;
        bool enabled = true;
        QRectF norm; // workspace-normalized rect [0..1]
        QRectF rect; // current widget rect (after zoom/pan)
    };
    struct OutputGridMetrics {
        int count = 0;
        int cols = 1;
        int rows = 1;
        double worldW = 1.0;
        double worldH = 1.0;
    };
    OutputGridMetrics outputGridMetrics() const {
        OutputGridMetrics m;
        if (!project_) return m;
        m.count = static_cast<int>(project_->displays.size());
        if (m.count <= 0) return m;
        constexpr double kCellW = 16.0;
        constexpr double kCellH = 9.0;
        constexpr double kGapX = 2.0;
        constexpr double kGapY = 2.0;
        constexpr double kMargin = 2.0;
        // Pick the column count that maximizes the smallest on-screen shape dimension
        // for the current canvas aspect (e.g. two screens stack vertically in a near-square
        // canvas but sit side by side in a wide one).
        const double availW = std::max(1.0, static_cast<double>(width()) - 16.0);
        const double availH = std::max(1.0, static_cast<double>(height()) - 16.0);
        int bestCols = 1;
        double bestScore = -1.0;
        for (int c = 1; c <= m.count; ++c) {
            const int r = (m.count + c - 1) / c;
            const double wW = kMargin * 2.0 + c * kCellW + (c - 1) * kGapX;
            const double wH = kMargin * 2.0 + r * kCellH + (r - 1) * kGapY;
            const double scale = std::min(availW / wW, availH / wH);
            const double score = std::min(kCellW * scale, kCellH * scale);
            if (score > bestScore + 1e-6) {
                bestScore = score;
                bestCols = c;
            }
        }
        m.cols = bestCols;
        m.rows = (m.count + m.cols - 1) / m.cols;
        m.worldW = kMargin * 2.0 + m.cols * kCellW + (m.cols - 1) * kGapX;
        m.worldH = kMargin * 2.0 + m.rows * kCellH + (m.rows - 1) * kGapY;
        return m;
    }
    double outputWorkspaceAspect() const {
        const OutputGridMetrics m = outputGridMetrics();
        return m.worldW / std::max(1.0, m.worldH);
    }
    QRectF outputFittedRect() const {
        const double aspect = outputWorkspaceAspect();
        const QRectF avail = QRectF(rect()).adjusted(8, 8, -8, -8);
        double w = avail.width();
        double h = w / aspect;
        if (h > avail.height()) {
            h = avail.height();
            w = h * aspect;
        }
        return QRectF(avail.left() + (avail.width() - w) * 0.5,
                      avail.top() + (avail.height() - h) * 0.5, w, h);
    }
    std::vector<OutputShape> outputLayouts() const {
        std::vector<OutputShape> out;
        if (!project_) return out;
        const OutputGridMetrics gm = outputGridMetrics();
        if (gm.count <= 0) return out;
        constexpr double kCellW = 16.0;
        constexpr double kCellH = 9.0;
        constexpr double kGapX = 2.0;
        constexpr double kGapY = 2.0;
        constexpr double kMargin = 2.0;
        const QRectF area = stageArea();
        int idx = 0;
        for (const ScreenDef& sc : project_->displays) {
            const int col = idx % gm.cols;
            const int row = idx / gm.cols;
            const double cellX = kMargin + col * (kCellW + kGapX);
            const double cellY = kMargin + row * (kCellH + kGapY);
            const int sw = std::clamp(sc.width, d::kMinCanvasSize, d::kMaxScreenDim);
            const int sh = std::clamp(sc.height, d::kMinCanvasSize, d::kMaxScreenDim);
            const double screenAspect = static_cast<double>(sw) / std::max(1, sh);
            double fw = kCellW;
            double fh = fw / screenAspect;
            if (fh > kCellH) {
                fh = kCellH;
                fw = fh * screenAspect;
            }
            const double fx = cellX + (kCellW - fw) * 0.5;
            const double fy = cellY + (kCellH - fh) * 0.5;
            OutputShape shape;
            shape.screenId = sc.id;
            shape.enabled = sc.enabled;
            shape.norm = QRectF(fx / gm.worldW, fy / gm.worldH, fw / gm.worldW,
                                fh / gm.worldH);
            const QPointF tl =
                uvToWidget({static_cast<float>(shape.norm.left()),
                            static_cast<float>(shape.norm.top())},
                           area);
            const QPointF br =
                uvToWidget({static_cast<float>(shape.norm.right()),
                            static_cast<float>(shape.norm.bottom())},
                           area);
            shape.rect = QRectF(tl, br).normalized();
            out.push_back(shape);
            ++idx;
        }
        return out;
    }
    const ScreenDef* findOutputScreen(uint64_t id) const {
        if (!project_) return nullptr;
        for (const ScreenDef& s : project_->displays)
            if (s.id == id) return &s;
        return nullptr;
    }
    uint64_t outputScreenAt(const QPointF& pos) const {
        const std::vector<OutputShape> shapes = outputLayouts();
        for (auto it = shapes.rbegin(); it != shapes.rend(); ++it)
            if (it->rect.contains(pos)) return it->screenId;
        return 0;
    }
    /// Zoom/pan so one screen shape fills most of the canvas (right-click action).
    void zoomToOutputScreen(uint64_t screenId) {
        if (!project_ || screenId == 0) return;
        const QRectF base = baseStageArea();
        QRectF sb;
        for (const OutputShape& sh : outputLayouts()) {
            if (sh.screenId != screenId) continue;
            const QPointF tl =
                uvToWidget({static_cast<float>(sh.norm.left()),
                            static_cast<float>(sh.norm.top())},
                           base);
            const QPointF br =
                uvToWidget({static_cast<float>(sh.norm.right()),
                            static_cast<float>(sh.norm.bottom())},
                           base);
            sb = QRectF(tl, br).normalized();
            break;
        }
        if (sb.width() <= 1.0 || sb.height() <= 1.0) return;
        const QRectF target = rect().adjusted(28, 28, -28, -28);
        const double z = std::clamp(std::min(target.width() / sb.width(),
                                             target.height() / sb.height()),
                                    kMinViewZoom, kMaxViewZoom);
        const QPointF baseCenter = base.center();
        const QPointF shapeCenter = sb.center();
        viewZoom_ = z;
        viewPan_ = target.center() - baseCenter - (shapeCenter - baseCenter) * z;
        update();
    }
    void showAllOutputScreens() { resetView(); }

    // --- Output warp-mesh node handles ------------------------------------
    /// Widget-space grab radius for mesh point handles on the Output canvas.
    static constexpr double kNodeGrabRadius = 14.0;
    // Widget-space position of every warp node for one slice inside its screen shape rect.
    // Single source of truth shared by painting, hit-testing and dragging.
    std::vector<QPointF> outputMeshNodePositions(const SliceDef& slice,
                                                 const QRectF& shapeRect) const {
        std::vector<QPointF> pts;
        const WarpMesh& mesh = slice.output.mesh;
        if (shapeRect.width() <= 0.0 || shapeRect.height() <= 0.0) return pts;
        if (mesh.cols < 2 || mesh.rows < 2) return pts;
        if (mesh.offsets.size() !=
            static_cast<size_t>(mesh.cols) * static_cast<size_t>(mesh.rows))
            return pts;
        const auto H = computeHomographyForQuad(slice.output.perspective);
        pts.resize(static_cast<size_t>(mesh.cols) * static_cast<size_t>(mesh.rows));
        for (int r = 0; r < mesh.rows; ++r) {
            for (int c = 0; c < mesh.cols; ++c) {
                const float u = static_cast<float>(c) / static_cast<float>(mesh.cols - 1);
                const float v = static_cast<float>(r) / static_cast<float>(mesh.rows - 1);
                const Point2f off = evaluateWarpOffset(mesh, u, v);
                const float cu = std::clamp(u + off.x, 0.0f, 1.0f);
                const float cv = std::clamp(v + off.y, 0.0f, 1.0f);
                const Point2f local = applyHomography3x3(H, cu, cv);
                const Point2f out = forwardOut(slice.output, local.x, local.y);
                pts[static_cast<size_t>(r) * mesh.cols + c] = uvToWidget(out, shapeRect);
            }
        }
        return pts;
    }
    struct MeshNodeHit {
        uint64_t sliceId = 0;
        int node = -1;
        QPointF pos;
        /// Bezier cage points are not 1:1 surface handles: selectable, never draggable.
        bool bezier = false;
    };
    /// Nearest warp-mesh node across all screen shapes. Bezier control grids are included
    /// so clicking a dim cage point selects the slice instead of falling through to a body
    /// (screen) translate; only linear grids are direct-draggable.
    MeshNodeHit outputMeshNodeAt(const QPointF& pos, double radius = kNodeGrabRadius) const {
        MeshNodeHit best;
        double bestDist = radius;
        if (!project_) return best;
        const std::vector<OutputShape> shapes = outputLayouts();
        for (const SliceDef& s : project_->slices) {
            if (!s.enabled) continue;
            QRectF sr;
            for (const OutputShape& sh : shapes)
                if (sh.screenId == s.screenId) {
                    sr = sh.rect;
                    break;
                }
            if (sr.width() <= 0.0) continue;
            const std::vector<QPointF> nodes = outputMeshNodePositions(s, sr);
            for (int i = 0; i < static_cast<int>(nodes.size()); ++i) {
                // The selected node is easier to re-grab than an untouched neighbour.
                const double r =
                    (s.id == sliceId_ && i == selectedMeshNode_) ? radius + 8.0 : radius;
                const double d = QLineF(nodes[static_cast<size_t>(i)], pos).length();
                if (d < r && d < bestDist) {
                    bestDist = d;
                    best = MeshNodeHit{s.id, i, nodes[static_cast<size_t>(i)],
                                       s.output.mesh.bezier};
                }
            }
        }
        return best;
    }

    /// Base Stage [0..1]x[0..1] rectangle in widget coordinates before user zoom/pan.
    /// In Mode::Input this automatically zooms out when a native Display or Slice extends
    /// beyond the Stage canvas so Displays larger than Stage remain fully visible and
    /// draggable.
    QRectF baseStageArea() const {
        if (mode_ == Mode::Output) {
            if (hasFrozenStageArea_) return frozenStageArea_;
            return outputFittedRect();
        }
        if (mode_ != Mode::Input || !project_) return fittedRect();
        if (hasFrozenStageArea_) return frozenStageArea_;
        const StageDef* stage = activeStage(*project_);
        if (!stage) return fittedRect();
        float minU = 0.0f, minV = 0.0f, maxU = 1.0f, maxV = 1.0f;
        auto include = [&](Point2f p) {
            minU = std::min(minU, p.x);
            minV = std::min(minV, p.y);
            maxU = std::max(maxU, p.x);
            maxV = std::max(maxV, p.y);
        };
        for (const ScreenDef& sc : project_->displays) {
            if (!sc.enabled) continue;
            for (const Point2f& c : screenStageCorners(sc, *stage)) include(c);
        }
        for (const SliceDef& s : project_->slices) {
            if (!s.enabled) continue;
            if (s.input.mode == RegionMode::Polygon && s.input.polygon.size() >= 3) {
                for (const Point2f& p : s.input.polygon) include(p);
            } else {
                for (const Point2f& c : inputRectCorners(s.input)) include(c);
            }
        }
        const bool outside =
            minU < -0.001f || minV < -0.001f || maxU > 1.001f || maxV > 1.001f;
        if (!outside) return fittedRect();
        const float padU = (maxU - minU) * 0.05f;
        const float padV = (maxV - minV) * 0.05f;
        minU -= padU;
        maxU += padU;
        minV -= padV;
        maxV += padV;
        const float spanU = std::max(0.1f, maxU - minU);
        const float spanV = std::max(0.1f, maxV - minV);
        const float sw = static_cast<float>(std::max(1, stage->canvasWidth));
        const float sh = static_cast<float>(std::max(1, stage->canvasHeight));
        const float worldAspect = (spanU * sw) / std::max(1.0f, spanV * sh);
        const QRectF avail = QRectF(rect()).adjusted(12, 12, -12, -12);
        float w = static_cast<float>(avail.width());
        float h = w / worldAspect;
        if (h > avail.height()) {
            h = static_cast<float>(avail.height());
            w = h * worldAspect;
        }
        const QRectF world(avail.left() + (avail.width() - w) * 0.5,
                           avail.top() + (avail.height() - h) * 0.5, w, h);
        return QRectF(world.left() + (-minU / spanU) * world.width(),
                      world.top() + (-minV / spanV) * world.height(),
                      (1.0 / spanU) * world.width(),
                      (1.0 / spanV) * world.height());
    }
    /// Returns the Stage [0..1]x[0..1] rectangle in widget coordinates after the user's
    /// scroll-wheel zoom and middle-button pan. While a drag is active the area is frozen
    /// so the dragged element tracks the pointer 1:1.
    QRectF stageArea() const {
        if (hasFrozenStageArea_) return frozenStageArea_;
        const QRectF base = baseStageArea();
        if (std::abs(viewZoom_ - 1.0) < 1e-6 && viewPan_.isNull()) return base;
        const QPointF c = base.center();
        const double w = base.width() * viewZoom_;
        const double h = base.height() * viewZoom_;
        return QRectF(c.x() - w * 0.5 + viewPan_.x(), c.y() - h * 0.5 + viewPan_.y(), w,
                      h);
    }
    void zoomAt(const QPointF& anchor, double targetZoom) {
        const double newZoom = std::clamp(targetZoom, kMinViewZoom, kMaxViewZoom);
        const QRectF oldArea = stageArea();
        if (oldArea.width() <= 0.0 || oldArea.height() <= 0.0) return;
        if (std::abs(newZoom - viewZoom_) < 1e-9) return;
        const double u = (anchor.x() - oldArea.left()) / oldArea.width();
        const double v = (anchor.y() - oldArea.top()) / oldArea.height();
        const QRectF base = baseStageArea();
        viewZoom_ = newZoom;
        const QPointF c = base.center();
        const double newW = base.width() * viewZoom_;
        const double newH = base.height() * viewZoom_;
        viewPan_.setX(anchor.x() - u * newW - (c.x() - newW * 0.5));
        viewPan_.setY(anchor.y() - v * newH - (c.y() - newH * 0.5));
        update();
    }
    static QPointF rectRotationKnobPoint(const QPointF& center, const QPointF& topMid) {
        const QPointF v = topMid - center;
        const double len = std::hypot(v.x(), v.y());
        if (len < 1.0) return topMid + QPointF(0.0, -26.0);
        return topMid + v * (26.0 / len);
    }
    static RectF resizeRotatedUvRect(const RectF& start, float rotDeg, int handle,
                                     const Point2f& uv, bool keepAspect) {
        const Point2f signs = layerHandleSigns()[static_cast<size_t>(std::clamp(handle, 0, 7))];
        const float cx = start.x + start.w * 0.5f;
        const float cy = start.y + start.h * 0.5f;
        const float rad = rotDeg * kPi / 180.0f;
        const float c = std::cos(rad), s = std::sin(rad);
        const float dx = uv.x - cx, dy = uv.y - cy;
        const float lx = dx * c + dy * s;
        const float ly = -dx * s + dy * c;
        const float minSpan = 0.005f;
        float lx0 = -start.w * 0.5f, lx1 = start.w * 0.5f;
        float ly0 = -start.h * 0.5f, ly1 = start.h * 0.5f;
        const float px = std::clamp(lx, -8.0f, 8.0f);
        const float py = std::clamp(ly, -8.0f, 8.0f);
        if (signs.x < 0.0f) lx0 = std::min(px, lx1 - minSpan);
        if (signs.x > 0.0f) lx1 = std::max(px, lx0 + minSpan);
        if (signs.y < 0.0f) ly0 = std::min(py, ly1 - minSpan);
        if (signs.y > 0.0f) ly1 = std::max(py, ly0 + minSpan);
        if (keepAspect) {
            const float aspect = std::max(0.001f, start.w / std::max(0.001f, start.h));
            float nw = lx1 - lx0;
            float nh = ly1 - ly0;
            if (signs.x != 0.0f && signs.y != 0.0f) {
                if (nw / nh > aspect)
                    nh = nw / aspect;
                else
                    nw = nh * aspect;
                if (signs.x < 0.0f)
                    lx0 = lx1 - nw;
                else
                    lx1 = lx0 + nw;
                if (signs.y < 0.0f)
                    ly0 = ly1 - nh;
                else
                    ly1 = ly0 + nh;
            } else if (signs.x != 0.0f) {
                nh = std::max(minSpan, nw / aspect);
                const float midY = (ly0 + ly1) * 0.5f;
                ly0 = midY - nh * 0.5f;
                ly1 = midY + nh * 0.5f;
            } else if (signs.y != 0.0f) {
                nw = std::max(minSpan, nh * aspect);
                const float midX = (lx0 + lx1) * 0.5f;
                lx0 = midX - nw * 0.5f;
                lx1 = midX + nw * 0.5f;
            }
        }
        const float lcx = (lx0 + lx1) * 0.5f;
        const float lcy = (ly0 + ly1) * 0.5f;
        const float ncx = cx + lcx * c - lcy * s;
        const float ncy = cy + lcx * s + lcy * c;
        RectF r;
        r.w = lx1 - lx0;
        r.h = ly1 - ly0;
        r.x = ncx - r.w * 0.5f;
        r.y = ncy - r.h * 0.5f;
        return r;
    }
    QPointF uvToWidget(Point2f uv, const QRectF& area) const {
        return QPointF(area.left() + uv.x * area.width(), area.top() + uv.y * area.height());
    }
    Point2f widgetToUv(QPointF p, const QRectF& area) const {
        return Point2f{static_cast<float>((p.x() - area.left()) / area.width()),
                       static_cast<float>((p.y() - area.top()) / area.height())};
    }
    static std::array<Point2f, 8> layerHandleSigns() {
        // TL, TR, BR, BL corners then Top, Right, Bottom, Left edge midpoints.
        return {{{-1.0f, -1.0f}, {1.0f, -1.0f}, {1.0f, 1.0f}, {-1.0f, 1.0f},
                 {0.0f, -1.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}, {-1.0f, 0.0f}}};
    }
    /// Maps a point in layer-local signs (-1..1 along dest width/height) through the
    /// layer's rotation to the Stage canvas widget. This is the actual visible source
    /// outline (dest rect rotated around its center), not the axis-aligned bounding box.
    QPointF layerHandlePoint(const LayerDef& layer, const StageDef& stage, int handle,
                             const QRectF& area) const {
        static const auto signs = layerHandleSigns();
        const Point2f s = signs[static_cast<size_t>(handle)];
        const float sw = static_cast<float>(std::max(1, stage.canvasWidth));
        const float sh = static_cast<float>(std::max(1, stage.canvasHeight));
        const float cx = layer.dest.x + layer.dest.w * 0.5f;
        const float cy = layer.dest.y + layer.dest.h * 0.5f;
        const float hw = layer.dest.w * sw * 0.5f;
        const float hh = layer.dest.h * sh * 0.5f;
        const float rot = layer.rotationDeg * kPi / 180.0f;
        const float c = std::cos(rot), sn = std::sin(rot);
        const float ox = s.x * hw, oy = s.y * hh;
        const float rx = ox * c - oy * sn;
        const float ry = ox * sn + oy * c;
        return uvToWidget({cx + rx / sw, cy + ry / sh}, area);
    }
    /// Rotation knob sits 26 px outside the rotated top edge midpoint (widget space).
    QPointF layerRotationHandlePoint(const LayerDef& layer, const StageDef& stage,
                                     const QRectF& area) const {
        const QPointF top = layerHandlePoint(layer, stage, 4, area);
        const QPointF center = uvToWidget({layer.dest.x + layer.dest.w * 0.5f,
                                           layer.dest.y + layer.dest.h * 0.5f}, area);
        const QPointF v = top - center;
        const float len = std::hypot(static_cast<float>(v.x()), static_cast<float>(v.y()));
        if (len < 1.0f) return top + QPointF(0.0, -26.0);
        return top + v * (26.0 / static_cast<double>(len));
    }
    /// Inverse of the rendered layer transform: pointer UV -> layer local pixel offset
    /// from the layer center (rotation removed). Returns true when inside the source quad.
    bool stageLayerHit(const LayerDef& layer, const StageDef& stage, const Point2f& uv,
                       float& lxPx, float& lyPx, float& halfWpx, float& halfHpx) const {
        const float sw = static_cast<float>(std::max(1, stage.canvasWidth));
        const float sh = static_cast<float>(std::max(1, stage.canvasHeight));
        const float cx = layer.dest.x + layer.dest.w * 0.5f;
        const float cy = layer.dest.y + layer.dest.h * 0.5f;
        halfWpx = layer.dest.w * sw * 0.5f;
        halfHpx = layer.dest.h * sh * 0.5f;
        const float dx = uv.x * sw - cx * sw;
        const float dy = uv.y * sh - cy * sh;
        const float rot = layer.rotationDeg * kPi / 180.0f;
        const float c = std::cos(rot), sn = std::sin(rot);
        lxPx = dx * c + dy * sn;
        lyPx = -dx * sn + dy * c;
        return std::abs(lxPx) <= halfWpx && std::abs(lyPx) <= halfHpx;
    }
    void applyStageLayerDrag(LayerDef* layer, const StageDef& stage, const Point2f& uv,
                             bool keepAspect) {
        if (!layer) return;
        const float sw = static_cast<float>(std::max(1, stage.canvasWidth));
        const float sh = static_cast<float>(std::max(1, stage.canvasHeight));
        const RectF start = dragStartRegion_;
        if (dragKind_ != 2) {
            layer->dest.x = start.x + (uv.x - dragStartUv_.x);
            layer->dest.y = start.y + (uv.y - dragStartUv_.y);
            return;
        }
        const float startHalfW = std::max(0.5f, start.w * sw * 0.5f);
        const float startHalfH = std::max(0.5f, start.h * sh * 0.5f);
        const float cxPx = (start.x + start.w * 0.5f) * sw;
        const float cyPx = (start.y + start.h * 0.5f) * sh;
        const float rot = dragStartRotation_ * kPi / 180.0f;
        const float c = std::cos(rot), sn = std::sin(rot);
        const float dx = uv.x * sw - cxPx;
        const float dy = uv.y * sh - cyPx;
        const float lxPx = dx * c + dy * sn;
        const float lyPx = -dx * sn + dy * c;
        const Point2f signs = layerHandleSigns()[static_cast<size_t>(
            std::clamp(dragCorner_, 0, 7))];
        const float sx = signs.x, sy = signs.y;
        const float minSize = 2.0f; // minimum 2 px side
        const float maxHalf = 16.0f * std::max(sw, sh);

        auto clampAxis = [&](float candidate, float fixed, float sign) {
            // Keep at least minSize on the moving side of the fixed (opposite) edge.
            if (sign > 0.0f)
                return std::clamp(candidate, fixed + minSize, fixed + maxHalf);
            return std::clamp(candidate, fixed - maxHalf, fixed - minSize);
        };

        if (dragCrop_) {
            // OBS workflow: Alt + drag an edge/corner crops source pixels and shrinks the
            // box inward while keeping the remaining content at the same scale. Computed
            // in the layer's rotated local frame.
            const float visibleW0 =
                std::max(0.01f, 1.0f - dragStartCrop_.left - dragStartCrop_.right);
            const float visibleH0 =
                std::max(0.01f, 1.0f - dragStartCrop_.top - dragStartCrop_.bottom);
            float left = -startHalfW, right = startHalfW;
            float top = -startHalfH, bottom = startHalfH;
            CropDef crop = dragStartCrop_;
            if (sx < 0.0f) {
                const float maxFrac = std::max(
                    0.0f, (d::kMaxCropDrag - dragStartCrop_.left) / visibleW0);
                const float rawFrac =
                    (std::clamp(lxPx, -startHalfW, startHalfW - minSize) + startHalfW) /
                    (2.0f * startHalfW);
                const float frac = std::clamp(rawFrac, 0.0f, maxFrac);
                crop.left = std::clamp(dragStartCrop_.left + visibleW0 * frac, 0.0f,
                                       d::kMaxCropDrag);
                left = -startHalfW + 2.0f * startHalfW * frac;
            } else if (sx > 0.0f) {
                const float maxFrac = std::max(
                    0.0f, (d::kMaxCropDrag - dragStartCrop_.right) / visibleW0);
                const float rawFrac =
                    (startHalfW - std::clamp(lxPx, -startHalfW + minSize, startHalfW)) /
                    (2.0f * startHalfW);
                const float frac = std::clamp(rawFrac, 0.0f, maxFrac);
                crop.right = std::clamp(dragStartCrop_.right + visibleW0 * frac, 0.0f,
                                        d::kMaxCropDrag);
                right = startHalfW - 2.0f * startHalfW * frac;
            }
            if (sy < 0.0f) {
                const float maxFrac =
                    std::max(0.0f, (d::kMaxCropDrag - dragStartCrop_.top) / visibleH0);
                const float rawFrac =
                    (std::clamp(lyPx, -startHalfH, startHalfH - minSize) + startHalfH) /
                    (2.0f * startHalfH);
                const float frac = std::clamp(rawFrac, 0.0f, maxFrac);
                crop.top = std::clamp(dragStartCrop_.top + visibleH0 * frac, 0.0f,
                                      d::kMaxCropDrag);
                top = -startHalfH + 2.0f * startHalfH * frac;
            } else if (sy > 0.0f) {
                const float maxFrac =
                    std::max(0.0f, (d::kMaxCropDrag - dragStartCrop_.bottom) / visibleH0);
                const float rawFrac =
                    (startHalfH - std::clamp(lyPx, -startHalfH + minSize, startHalfH)) /
                    (2.0f * startHalfH);
                const float frac = std::clamp(rawFrac, 0.0f, maxFrac);
                crop.bottom = std::clamp(dragStartCrop_.bottom + visibleH0 * frac, 0.0f,
                                         d::kMaxCropDrag);
                bottom = startHalfH - 2.0f * startHalfH * frac;
            }
            const float newHalfW = std::max(0.5f, (right - left) * 0.5f);
            const float newHalfH = std::max(0.5f, (bottom - top) * 0.5f);
            const float offX = (right + left) * 0.5f;
            const float offY = (bottom + top) * 0.5f;
            const float ncx = cxPx + offX * c - offY * sn;
            const float ncy = cyPx + offX * sn + offY * c;
            RectF r;
            r.w = (2.0f * newHalfW) / sw;
            r.h = (2.0f * newHalfH) / sh;
            r.x = ncx / sw - r.w * 0.5f;
            r.y = ncy / sh - r.h * 0.5f;
            layer->dest = r;
            layer->crop = crop;
            return;
        }

        float newHalfW = startHalfW;
        float newHalfH = startHalfH;
        float offX = 0.0f, offY = 0.0f;
        const float aspect = startHalfW / std::max(0.001f, startHalfH);
        if (!keepAspect) {
            if (sx != 0.0f) {
                const float fixed = -sx * startHalfW;
                const float p = clampAxis(lxPx, fixed, sx);
                newHalfW = std::max(0.5f, std::abs(p - fixed) * 0.5f);
                offX = (p + fixed) * 0.5f;
            }
            if (sy != 0.0f) {
                const float fixed = -sy * startHalfH;
                const float p = clampAxis(lyPx, fixed, sy);
                newHalfH = std::max(0.5f, std::abs(p - fixed) * 0.5f);
                offY = (p + fixed) * 0.5f;
            }
        } else {
            // Shift-drag: lock the source aspect ratio while scaling (pixel proportions,
            // works for rotated layers too).
            if (sx != 0.0f && sy != 0.0f) {
                const float fixedX = -sx * startHalfW;
                const float fixedY = -sy * startHalfH;
                const float px = clampAxis(lxPx, fixedX, sx);
                const float py = clampAxis(lyPx, fixedY, sy);
                const float w = std::max(minSize, std::abs(px - fixedX));
                const float h = std::max(minSize, std::abs(py - fixedY));
                float nw = w, nh = h;
                if (nw / nh > aspect)
                    nh = nw / aspect;
                else
                    nw = nh * aspect;
                if (nw < minSize) {
                    nw = minSize;
                    nh = nw / aspect;
                }
                if (nh < minSize) {
                    nh = minSize;
                    nw = nh * aspect;
                }
                newHalfW = nw * 0.5f;
                newHalfH = nh * 0.5f;
                const float cornerX = fixedX + sx * nw;
                const float cornerY = fixedY + sy * nh;
                offX = (cornerX + fixedX) * 0.5f;
                offY = (cornerY + fixedY) * 0.5f;
            } else if (sx != 0.0f) {
                const float fixedX = -sx * startHalfW;
                const float px = clampAxis(lxPx, fixedX, sx);
                const float nw = std::max(minSize, std::abs(px - fixedX));
                newHalfW = nw * 0.5f;
                newHalfH = std::max(minSize * 0.5f, newHalfW / aspect);
                offX = (px + fixedX) * 0.5f;
                offY = 0.0f;
            } else if (sy != 0.0f) {
                const float fixedY = -sy * startHalfH;
                const float py = clampAxis(lyPx, fixedY, sy);
                const float nh = std::max(minSize, std::abs(py - fixedY));
                newHalfH = nh * 0.5f;
                newHalfW = std::max(minSize * 0.5f, newHalfH * aspect);
                offX = 0.0f;
                offY = (py + fixedY) * 0.5f;
            }
        }
        const float ncx = cxPx + offX * c - offY * sn;
        const float ncy = cyPx + offX * sn + offY * c;
        RectF r;
        r.w = (2.0f * newHalfW) / sw;
        r.h = (2.0f * newHalfH) / sh;
        r.x = ncx / sw - r.w * 0.5f;
        r.y = ncy / sh - r.h * 0.5f;
        layer->dest = r;
    }

    Mode mode_;
    StageProject* project_ = nullptr;
    const Image* stage_ = nullptr;
    const Image* screen_ = nullptr;
    /// Output overview CPU previews keyed by screen id (owned by StageEditorWidget).
    const std::map<uint64_t, Image>* outputPreviews_ = nullptr;
    uint64_t screenId_ = 0;
    uint64_t sliceId_ = 0;
    uint64_t selectedLayerId_ = 0;
    bool calibration_ = true;
    bool renderInfo_ = false;
    QString renderInfoText_;
    int dragKind_ = 0;
    int dragCorner_ = -1;
    Point2f dragStartUv_{};
    RectF dragStartRegion_{};
    CropDef dragStartCrop_{};
    bool dragCrop_ = false;
    std::vector<Point2f> dragStartPolygon_;
    float dragStartOutX_ = 0.0f;
    float dragStartOutY_ = 0.0f;
    float dragStartScreenX_ = 0.0f;
    float dragStartScreenY_ = 0.0f;
    float dragStartScreenScaleX_ = 1.0f;
    float dragStartScreenScaleY_ = 1.0f;
    float dragStartRotation_ = 0.0f;
    float dragStartAngle_ = 0.0f;
    bool inputFocusScreen_ = true;
    bool dragTargetDisplay_ = false;
    int selectedPointIndex_ = -1;
    int hoveredPointIndex_ = -1;
    // Output warp-mesh node handle interaction (dragKind_ == 5).
    int dragMeshNode_ = -1;
    int hoverMeshNode_ = -1;
    uint64_t hoverMeshSlice_ = 0;
    bool hoverMeshDrag_ = false;
    int selectedMeshNode_ = -1;
    bool hasFrozenStageArea_ = false;
    QRectF frozenStageArea_;
    static constexpr double kMinViewZoom = 0.1;
    static constexpr double kMaxViewZoom = 16.0;
    double viewZoom_ = 1.0;
    QPointF viewPan_{0.0, 0.0};
    bool panning_ = false;
    QPointF panStartMouse_{0.0, 0.0};
    QPointF panStartPan_{0.0, 0.0};
    std::vector<std::pair<uint64_t, QRectF>> displayTagRects_;
    std::shared_ptr<StageGpuRenderer> gpu_;
    StageGpuDisplay gpuDisplay_;
    std::string gpuKey_;
    StageGpuView gpuView_ = StageGpuView::Stage;
    std::atomic<uint64_t> gpuScreenId_{0};
    std::atomic<float> gpuDpr_{1.0f};
    unsigned long long gpuWinId_ = 0;
    uint64_t overlayVersion_ = 0;
    QImage overlayBuffer_;
    int aspectW_ = 16;
    int aspectH_ = 9;
};

/// OBS-style layer list: internal drag/drop reorders layers (drag to swap/stack).
class LayerListWidget : public QListWidget {
public:
    explicit LayerListWidget(QWidget* parent = nullptr) : QListWidget(parent) {}
    std::function<void()> onReorder;

protected:
    void dropEvent(QDropEvent* event) override {
        QListWidget::dropEvent(event);
        if (event->isAccepted() && onReorder) onReorder();
    }
};

// ===========================================================================
// StageEditorWidget
// ===========================================================================

StageEditorWidget::StageEditorWidget(QWidget* parent) : QWidget(parent) {
    project_ = makeDefaultProject();
    buildUi();
    // GPU pipeline: RONA's libobs graphics path (Windows D3D11 / macOS Metal). A build
    // without libobs, a failed OBS startup, or RONA_STAGE_GPU=0 keeps the CPU fallback.
    if (qgetenv("RONA_STAGE_GPU") != "0") {
        gpu_ = std::make_shared<StageGpuRenderer>();
        std::string gpuError;
        gpuActive_ = gpu_->start(&gpuError) && gpu_->available();
        if (gpuActive_) {
            if (stageCanvas_) stageCanvas_->setGpuBackend(gpu_, "stage", StageGpuView::Stage);
            if (inputCanvas_) inputCanvas_->setGpuBackend(gpu_, "input", StageGpuView::Stage);
            if (outputCanvas_)
                outputCanvas_->setGpuBackend(gpu_, "output-overview",
                                             StageGpuView::ScreenOverview);
        } else {
            if (infoLabel_)
                infoLabel_->setText(QStringLiteral("GPU pipeline unavailable: %1")
                                        .arg(QString::fromStdString(gpuError)));
            gpu_.reset();
        }
    }
    refreshDisplays();
    syncRuntime();
    refreshAllLists();
    startUpdates();
}

StageEditorWidget::~StageEditorWidget() {
    stopUpdates();
    shutdownOutputs();
    if (publishRonaOutput_) RonaOutputPublisher::instance().configure(false);
    if (gpu_) {
        // Native libobs displays must be destroyed before the GPU renderer.
        if (stageCanvas_) {
            delete stageCanvas_;
            stageCanvas_ = nullptr;
        }
        if (inputCanvas_) {
            delete inputCanvas_;
            inputCanvas_ = nullptr;
        }
        if (outputCanvas_) {
            delete outputCanvas_;
            outputCanvas_ = nullptr;
        }
        gpu_.reset();
    }
}

QDoubleSpinBox* makeSpin(QWidget* parent, double lo, double hi, double step, int decimals = 3) {
    auto* spin = new QDoubleSpinBox(parent);
    spin->setRange(lo, hi);
    spin->setSingleStep(step);
    spin->setDecimals(decimals);
    return spin;
}

void StageEditorWidget::buildUi() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(8, 8, 8, 6);
    root->setSpacing(6);

    auto* fileRow = new QHBoxLayout();
    auto* openButton = new QPushButton(QStringLiteral("Open .rsm"), this);
    auto* saveButton = new QPushButton(QStringLiteral("Save"), this);
    auto* saveAsButton = new QPushButton(QStringLiteral("Save As..."), this);
    auto* refreshButton = new QPushButton(QStringLiteral("Refresh Displays"), this);
    calibrationCheck_ = new QCheckBox(QStringLiteral("Calibration Overlay"), this);
    calibrationCheck_->setChecked(project_.showCalibration);
    ronaDefaultCheck_ = new QCheckBox(QStringLiteral("Rona (default)"), this);
    ronaDefaultCheck_->setToolTip(QStringLiteral(
        "Input default dari RONA Output; di-stretch mengikuti canvas Stage. "
        "Uncheck untuk memakai Add Source."));
    ronaDefaultCheck_->setChecked(project_.useRonaDefault);
    testCardCheck_ = new QCheckBox(QStringLiteral("Test Card (Dummy)"), this);
    testCardCheck_->setToolTip(QStringLiteral(
        "Tampilkan test card bawaan bila belum ada source."));
    testCardCheck_->setChecked(project_.useTestCard);
    demoCheck_ = new QCheckBox(QStringLiteral("Simulate Rona Output"), this);
    publishCheck_ = new QCheckBox(QStringLiteral("Publish Rona Output"), this);
    fileRow->addWidget(openButton);
    fileRow->addWidget(saveButton);
    fileRow->addWidget(saveAsButton);
    fileRow->addWidget(refreshButton);
    fileRow->addStretch(1);
    fileRow->addWidget(calibrationCheck_);
    fileRow->addWidget(ronaDefaultCheck_);
    fileRow->addWidget(testCardCheck_);
    fileRow->addWidget(demoCheck_);
    fileRow->addWidget(publishCheck_);
    root->addLayout(fileRow);

    tabs_ = new QTabWidget(this);
    tabs_->addTab(buildStageTab(), QStringLiteral("Stage"));
    tabs_->addTab(buildInputTab(), QStringLiteral("Input"));
    tabs_->addTab(buildOutputTab(), QStringLiteral("Output"));
    root->addWidget(tabs_, 1);

    auto* footer = new QHBoxLayout();
    summaryLabel_ = new QLabel(this);
    infoLabel_ = new QLabel(this);
    infoLabel_->setWordWrap(true);
    footer->addWidget(summaryLabel_);
    footer->addStretch(1);
    footer->addWidget(infoLabel_);
    root->addLayout(footer);

    timer_ = new QTimer(this);
    timer_->setTimerType(Qt::PreciseTimer);
    timer_->setInterval(d::kUiTickMs);
    connect(timer_, &QTimer::timeout, this, [this] { tick(); });
    connect(openButton, &QPushButton::clicked, this, [this] { onOpenFile(); });
    connect(saveButton, &QPushButton::clicked, this, [this] { onSaveFile(false); });
    connect(saveAsButton, &QPushButton::clicked, this, [this] { onSaveFile(true); });
    connect(refreshButton, &QPushButton::clicked, this, [this] { refreshDisplays(); });
    connect(calibrationCheck_, &QCheckBox::toggled, this, [this](bool on) {
        project_.showCalibration = on;
        if (inputCanvas_) inputCanvas_->setCalibration(on);
        if (outputCanvas_) outputCanvas_->setCalibration(on);
    });
    connect(ronaDefaultCheck_, &QCheckBox::toggled, this, [this](bool on) {
        project_.useRonaDefault = on;
        if (on && project_.useTestCard) {
            project_.useTestCard = false;
            setCheckedSilently(testCardCheck_, false);
        }
        refreshStageList();
        refreshSummary();
    });
    connect(testCardCheck_, &QCheckBox::toggled, this, [this](bool on) {
        project_.useTestCard = on;
        if (on && project_.useRonaDefault) {
            project_.useRonaDefault = false;
            setCheckedSilently(ronaDefaultCheck_, false);
        }
        refreshStageList();
        refreshSummary();
    });
    connect(demoCheck_, &QCheckBox::toggled, this, [this](bool on) {
        demoPattern_ = on;
        if (on) {
            demoWriter_ = std::make_unique<SharedFrameWriter>();
            if (!demoWriter_->open(defaultRonaOutputChannel(), 320, 180)) demoWriter_.reset();
        } else {
            demoWriter_.reset();
        }
    });
    connect(publishCheck_, &QCheckBox::toggled, this,
            [this](bool on) { setPublishRonaOutput(on); });
}

QWidget* StageEditorWidget::buildStageTab() {
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(6, 6, 6, 6);
    layout->setSpacing(6);

    // Row 1 — OBS-style Scene/Stage switcher.
    auto* stageRow = new QHBoxLayout();
    stageRow->addWidget(new QLabel(QStringLiteral("Stage:"), page));
    stageCombo_ = new QComboBox(page);
    stageCombo_->setEditable(true);
    stageCombo_->setInsertPolicy(QComboBox::NoInsert);
    stageCombo_->setMinimumWidth(170);
    stageCombo_->setToolTip(QStringLiteral(
        "Switch Stage (Scene). Edit nama untuk rename Stage aktif."));
    auto* addStage = new QPushButton(QStringLiteral("Add Stage"), page);
    auto* dupStage = new QPushButton(QStringLiteral("Duplicate Stage"), page);
    auto* delStage = new QPushButton(QStringLiteral("Delete Stage"), page);
    stageRow->addWidget(stageCombo_);
    stageRow->addWidget(addStage);
    stageRow->addWidget(dupStage);
    stageRow->addWidget(delStage);
    stageRow->addStretch(1);
    layout->addLayout(stageRow);

    // Row 2 — canvas size / aspect + Add Source.
    auto* row = new QHBoxLayout();
    row->addWidget(new QLabel(QStringLiteral("Stage Canvas:"), page));
    aspectCombo_ = new QComboBox(page);
    aspectCombo_->setEditable(true);
    aspectCombo_->setInsertPolicy(QComboBox::NoInsert);
    // "Auto" unlocks the W/H ratio so the user can type a fully manual resolution. It stays
    // the first row in the dropdown; the preset rows below keep the locked-ratio workflow.
    aspectCombo_->addItem(QStringLiteral("Auto"), 0.0);
    for (const auto& [label, ratio] : aspectPresets()) {
        aspectCombo_->addItem(QString::fromLatin1(label), ratio);
    }
    aspectCombo_->setToolTip(QStringLiteral(
        "Aspect ratio Stage. Pilih preset (16:9, 4:3, ...) atau ketik rasio (mis. 1.777 atau "
        "16:9) untuk mengunci rasio: mengubah W atau H akan mengisi dimensi lainnya. Pilih Auto "
        "agar W dan H bebas - keduanya resolusi manual dan aspect mengikuti W x H."));
    aspectCombo_->setMinimumWidth(82);
    const StageDef* initialStage = activeStage(project_);
    const int initialW = initialStage ? initialStage->canvasWidth : d::kCanvasWidth;
    const int initialH = initialStage ? initialStage->canvasHeight : d::kCanvasHeight;
    canvasAspect_ = static_cast<double>(initialW) / static_cast<double>(std::max(1, initialH));
    aspectCombo_->setEditText(aspectLabel(canvasAspect_));
    canvasWidthSpin_ = new QSpinBox(page);
    canvasWidthSpin_->setRange(d::kMinCanvasSize, d::kMaxCanvasSize);
    canvasWidthSpin_->setKeyboardTracking(false);
    canvasWidthSpin_->setValue(initialW);
    canvasWidthSpin_->setToolTip(QStringLiteral(
        "Stage width. Saat aspect terkunci, height menyesuaikan; pada mode Auto keduanya bebas."));
    canvasHeightSpin_ = new QSpinBox(page);
    canvasHeightSpin_->setRange(d::kMinCanvasSize, d::kMaxCanvasSize);
    canvasHeightSpin_->setKeyboardTracking(false);
    canvasHeightSpin_->setValue(initialH);
    canvasHeightSpin_->setToolTip(QStringLiteral(
        "Stage height. Saat aspect terkunci, width menyesuaikan; pada mode Auto keduanya bebas."));
    row->addWidget(new QLabel(QStringLiteral("Aspect:"), page));
    row->addWidget(aspectCombo_);
    row->addWidget(new QLabel(QStringLiteral("W"), page));
    row->addWidget(canvasWidthSpin_);
    row->addWidget(new QLabel(QStringLiteral("x H"), page));
    row->addWidget(canvasHeightSpin_);
    row->addStretch(1);
    layout->addLayout(row);

    auto* body = new QHBoxLayout();
    auto* leftPanel = new QVBoxLayout();
    auto* layerList = new LayerListWidget(page);
    stageList_ = layerList;
    stageList_->setMinimumWidth(230);
    stageList_->setMaximumWidth(300);
    stageList_->setSelectionMode(QAbstractItemView::SingleSelection);
    stageList_->setDragEnabled(true);
    stageList_->setAcceptDrops(true);
    stageList_->setDropIndicatorShown(true);
    stageList_->setDragDropMode(QAbstractItemView::InternalMove);
    stageList_->setDefaultDropAction(Qt::MoveAction);
    stageList_->setToolTip(QStringLiteral(
        "Drag layer ke atas/bawah untuk mengubah urutan stack (atas = paling depan). "
        "Klik kanan layer: Replace Source / Duplicate Layer."));
    layerList->onReorder = [this] {
        StageDef* stage = activeStagePtr();
        if (!stage) return;
        std::vector<uint64_t> ordered;
        for (int i = 0; i < stageList_->count(); ++i) {
            const uint64_t id = stageList_->item(i)->data(Qt::UserRole).toULongLong();
            if (id != 0) ordered.push_back(id);
        }
        if (ordered.empty()) return;
        const int count = static_cast<int>(ordered.size());
        // List top = front (like OBS). Renderer draws ascending zOrder, so top gets the
        // highest zOrder value.
        for (int i = 0; i < count; ++i) {
            for (LayerDef& layer : stage->layers) {
                if (layer.id != ordered[static_cast<size_t>(i)]) continue;
                layer.zOrder = count - 1 - i;
            }
        }
        normalizeProject(project_);
        refreshStageList();
        refreshLayerProperties();
        refreshSummary();
        if (stageCanvas_) stageCanvas_->update();
        pushGpuScene();
    };
    leftPanel->addWidget(stageList_, 1);
    // OBS-style source controls: Add Source at the bottom-left under the layer list.
    auto* addSourceButton = new QPushButton(QStringLiteral("+ Add Source"), page);
    addSourceButton->setToolTip(QStringLiteral(
        "Pilih jenis source (Rona, Spout, NDI, Media, Web) lalu tambahkan ke Stage aktif."));
    auto* addInstance = new QPushButton(QStringLiteral("Add Instance"), page);
    auto* deleteLayer = new QPushButton(QStringLiteral("Delete Layer"), page);
    auto* leftButtonsRow1 = new QHBoxLayout();
    leftButtonsRow1->addWidget(addSourceButton);
    leftPanel->addLayout(leftButtonsRow1);
    auto* leftButtonsRow2 = new QHBoxLayout();
    leftButtonsRow2->addWidget(addInstance);
    leftButtonsRow2->addWidget(deleteLayer);
    leftPanel->addLayout(leftButtonsRow2);
    body->addLayout(leftPanel);
    stageCanvas_ = new StageCanvasWidget(StageCanvasWidget::Mode::Stage, page);
    stageCanvas_->setProject(&project_);
    body->addWidget(stageCanvas_, 1);

    auto* layerProps = new QGroupBox(QStringLiteral("Stage Layer - Transform"), page);
    layerProps->setMinimumWidth(250);
    layerProps->setMaximumWidth(310);
    auto* form = new QFormLayout(layerProps);
    layerLabel_ = new QLabel(QStringLiteral("No layer selected"), layerProps);
    layerLabel_->setWordWrap(true);
    form->addRow(layerLabel_);
    // OBS Transform uses canvas pixels for Position/Size.
    layerX_ = makeSpin(layerProps, d::kPositionMinPx, d::kPositionMaxPx, 1.0, 0);
    layerY_ = makeSpin(layerProps, d::kPositionMinPx, d::kPositionMaxPx, 1.0, 0);
    layerW_ = makeSpin(layerProps, d::kSizeMinPx, d::kSizeMaxPx, 1.0, 0);
    layerH_ = makeSpin(layerProps, d::kSizeMinPx, d::kSizeMaxPx, 1.0, 0);
    layerOpacity_ = makeSpin(layerProps, 0.0, 1.0, 0.05);
    layerRotation_ = makeSpin(layerProps, -360.0, 360.0, 1.0, 1);
    layerBlend_ = new QComboBox(layerProps);
    layerBlend_->addItem(QStringLiteral("Normal"), static_cast<int>(BlendMode::Normal));
    layerBlend_->addItem(QStringLiteral("Add"), static_cast<int>(BlendMode::Add));
    layerBlend_->addItem(QStringLiteral("Multiply"), static_cast<int>(BlendMode::Multiply));
    layerBlend_->addItem(QStringLiteral("Screen"), static_cast<int>(BlendMode::Screen));
    layerVisible_ = new QCheckBox(QStringLiteral("Visible"), layerProps);
    form->addRow(QStringLiteral("Position X (px)"), layerX_);
    form->addRow(QStringLiteral("Position Y (px)"), layerY_);
    form->addRow(QStringLiteral("Width (px)"), layerW_);
    form->addRow(QStringLiteral("Height (px)"), layerH_);
    form->addRow(QStringLiteral("Opacity"), layerOpacity_);
    form->addRow(QStringLiteral("Rotation"), layerRotation_);
    form->addRow(QStringLiteral("Blend"), layerBlend_);
    form->addRow(layerVisible_);
    // OBS-style Crop section (percent of source frame).
    layerCropL_ = makeSpin(layerProps, d::kMinCropPercent, d::kMaxCropPercent, 1.0, 1);
    layerCropR_ = makeSpin(layerProps, d::kMinCropPercent, d::kMaxCropPercent, 1.0, 1);
    layerCropT_ = makeSpin(layerProps, d::kMinCropPercent, d::kMaxCropPercent, 1.0, 1);
    layerCropB_ = makeSpin(layerProps, d::kMinCropPercent, d::kMaxCropPercent, 1.0, 1);
    for (QDoubleSpinBox* spin : {layerCropL_, layerCropR_, layerCropT_, layerCropB_})
        spin->setSuffix(QStringLiteral(" %"));
    form->addRow(QStringLiteral("Crop Left"), layerCropL_);
    form->addRow(QStringLiteral("Crop Right"), layerCropR_);
    form->addRow(QStringLiteral("Crop Top"), layerCropT_);
    form->addRow(QStringLiteral("Crop Bottom"), layerCropB_);
    auto* transformButtons = new QHBoxLayout();
    auto* fitButton = new QPushButton(QStringLiteral("Fit"), layerProps);
    auto* stretchButton = new QPushButton(QStringLiteral("Stretch"), layerProps);
    auto* centerButton = new QPushButton(QStringLiteral("Center"), layerProps);
    transformButtons->addWidget(fitButton);
    transformButtons->addWidget(stretchButton);
    transformButtons->addWidget(centerButton);
    form->addRow(transformButtons);
    auto* editButtons = new QHBoxLayout();
    auto* rotateButton = new QPushButton(QStringLiteral("Rotate 90°"), layerProps);
    auto* flipHButton = new QPushButton(QStringLiteral("Flip H"), layerProps);
    auto* resetCropButton = new QPushButton(QStringLiteral("Reset Crop"), layerProps);
    editButtons->addWidget(rotateButton);
    editButtons->addWidget(flipHButton);
    editButtons->addWidget(resetCropButton);
    form->addRow(editButtons);
    body->addWidget(layerProps);
    layout->addLayout(body, 1);

    connect(stageCombo_, QOverload<int>::of(&QComboBox::activated), this, [this](int index) {
        if (index >= 0) switchStage(stageCombo_->itemData(index).toULongLong());
    });
    if (stageCombo_->lineEdit()) {
        connect(stageCombo_->lineEdit(), &QLineEdit::editingFinished, this, [this] {
            if (StageDef* stage = activeStagePtr()) {
                const QString name = stageCombo_->currentText().trimmed();
                if (!name.isEmpty() && name.toStdString() != stage->name) {
                    stage->name = name.toStdString();
                    refreshStageCombo();
                    refreshStageList();
                }
            }
        });
    }
    connect(addStage, &QPushButton::clicked, this, [this] { onAddStage(); });
    connect(dupStage, &QPushButton::clicked, this, [this] { onDuplicateStage(); });
    connect(delStage, &QPushButton::clicked, this, [this] { onDeleteStage(); });

    auto captureDisplayStageRects = [this](const StageDef& st) {
        std::map<uint64_t, std::pair<RectF, float>> out;
        for (const ScreenDef& sc : project_.displays)
            out[sc.id] = {screenStageRect(sc, st), sc.stageRotationDeg};
        return out;
    };
    auto applyDisplayStageRectsAfterResize =
        [this](const std::map<uint64_t, std::pair<RectF, float>>& prev) {
            for (const auto& [id, entry] : prev)
                syncScreenSlicesToStageTransform(project_, id, entry.first, entry.second);
        };

    connect(canvasWidthSpin_, QOverload<int>::of(&QSpinBox::valueChanged), this,
            [this, captureDisplayStageRects, applyDisplayStageRectsAfterResize](int v) {
                StageDef* stage = activeStagePtr();
                if (!stage) return;
                const auto prev = captureDisplayStageRects(*stage);
                const int width = std::clamp(v, d::kMinCanvasSize, d::kMaxCanvasSize);
                stage->canvasWidth = width;
                if (!updatingCanvasSize_) {
                    updatingCanvasSize_ = true;
                    if (canvasRatioLocked_) {
                        const int height = std::clamp(
                            static_cast<int>(
                                std::lround(static_cast<double>(width) / canvasAspect_)),
                            d::kMinCanvasSize, d::kMaxCanvasSize);
                        stage->canvasHeight = height;
                        setSilently(canvasHeightSpin_, height);
                    } else {
                        // Auto: leave Height untouched and derive the ratio from W x H.
                        canvasAspect_ = static_cast<double>(stage->canvasWidth) /
                                        static_cast<double>(std::max(1, stage->canvasHeight));
                    }
                    updatingCanvasSize_ = false;
                }
                applyDisplayStageRectsAfterResize(prev);
                if (stageCanvas_) stageCanvas_->setAspect(stage->canvasWidth, stage->canvasHeight);
                if (inputCanvas_) {
                    inputCanvas_->setAspect(stage->canvasWidth, stage->canvasHeight);
                    inputCanvas_->update();
                }
                refreshLayerProperties();
                refreshProperties();
                pushGpuScene();
            });
    connect(canvasHeightSpin_, QOverload<int>::of(&QSpinBox::valueChanged), this,
            [this, captureDisplayStageRects, applyDisplayStageRectsAfterResize](int v) {
                StageDef* stage = activeStagePtr();
                if (!stage) return;
                const auto prev = captureDisplayStageRects(*stage);
                const int height = std::clamp(v, d::kMinCanvasSize, d::kMaxCanvasSize);
                stage->canvasHeight = height;
                if (!updatingCanvasSize_) {
                    updatingCanvasSize_ = true;
                    if (canvasRatioLocked_) {
                        const int width = std::clamp(
                            static_cast<int>(
                                std::lround(static_cast<double>(height) * canvasAspect_)),
                            d::kMinCanvasSize, d::kMaxCanvasSize);
                        stage->canvasWidth = width;
                        setSilently(canvasWidthSpin_, width);
                    } else {
                        // Auto: leave Width untouched and derive the ratio from W x H.
                        canvasAspect_ = static_cast<double>(stage->canvasWidth) /
                                        static_cast<double>(std::max(1, stage->canvasHeight));
                    }
                    updatingCanvasSize_ = false;
                }
                applyDisplayStageRectsAfterResize(prev);
                if (stageCanvas_) stageCanvas_->setAspect(stage->canvasWidth, stage->canvasHeight);
                if (inputCanvas_) {
                    inputCanvas_->setAspect(stage->canvasWidth, stage->canvasHeight);
                    inputCanvas_->update();
                }
                refreshLayerProperties();
                refreshProperties();
                pushGpuScene();
            });
    auto applyAspectFromCombo = [this, captureDisplayStageRects,
                                 applyDisplayStageRectsAfterResize]() {
        const QString typed = aspectCombo_->currentText().trimmed();
        if (typed.compare(QStringLiteral("Auto"), Qt::CaseInsensitive) == 0) {
            // Auto = free manual resolution: W and H are independent, and the aspect ratio is
            // derived from whatever the user types. No dimension is resized when entering Auto.
            canvasRatioLocked_ = false;
            if (const StageDef* current = activeStagePtr()) {
                canvasAspect_ = static_cast<double>(current->canvasWidth) /
                                static_cast<double>(std::max(1, current->canvasHeight));
            }
            aspectCombo_->setEditText(QStringLiteral("Auto"));
            if (canvasWidthSpin_)
                canvasWidthSpin_->setToolTip(QStringLiteral(
                    "Stage width (Auto): bebas, Height tidak diubah. Aspect mengikuti W x H."));
            if (canvasHeightSpin_)
                canvasHeightSpin_->setToolTip(QStringLiteral(
                    "Stage height (Auto): bebas, Width tidak diubah. Aspect mengikuti W x H."));
            return;
        }
        double ratio = 0.0;
        if (!parseAspectText(typed, ratio)) {
            aspectCombo_->setEditText(canvasRatioLocked_ ? aspectLabel(canvasAspect_)
                                                         : QStringLiteral("Auto"));
            return;
        }
        canvasRatioLocked_ = true;
        canvasAspect_ = ratio;
        if (StageDef* stage = activeStagePtr()) {
            const auto prev = captureDisplayStageRects(*stage);
            updatingCanvasSize_ = true;
            const int height = std::clamp(stage->canvasHeight, d::kMinCanvasSize, d::kMaxCanvasSize);
            const int width = std::clamp(
                static_cast<int>(std::lround(static_cast<double>(height) * canvasAspect_)),
                d::kMinCanvasSize, d::kMaxCanvasSize);
            stage->canvasWidth = width;
            setSilently(canvasWidthSpin_, width);
            setSilently(canvasHeightSpin_, height);
            updatingCanvasSize_ = false;
            applyDisplayStageRectsAfterResize(prev);
            if (stageCanvas_) stageCanvas_->setAspect(stage->canvasWidth, stage->canvasHeight);
            if (inputCanvas_) {
                inputCanvas_->setAspect(stage->canvasWidth, stage->canvasHeight);
                inputCanvas_->update();
            }
            refreshLayerProperties();
            refreshProperties();
            pushGpuScene();
        }
        if (canvasWidthSpin_)
            canvasWidthSpin_->setToolTip(QStringLiteral(
                "Stage width - Height mengikuti aspect ratio. Pilih Auto untuk W/H bebas."));
        if (canvasHeightSpin_)
            canvasHeightSpin_->setToolTip(QStringLiteral(
                "Stage height - Width mengikuti aspect ratio. Pilih Auto untuk W/H bebas."));
        aspectCombo_->setEditText(aspectLabel(canvasAspect_));
    };
    connect(aspectCombo_, QOverload<int>::of(&QComboBox::activated), this,
            [applyAspectFromCombo](int) { applyAspectFromCombo(); });
    if (aspectCombo_->lineEdit()) {
        connect(aspectCombo_->lineEdit(), &QLineEdit::editingFinished, this,
                [applyAspectFromCombo]() { applyAspectFromCombo(); });
    }
    connect(addSourceButton, &QPushButton::clicked, this, [this] { onAddSource(); });
    connect(addInstance, &QPushButton::clicked, this, [this] { onAddInstance(); });

    stageList_->setProperty("layerSelect", true);
    connect(stageList_, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        if (!item) return;
        const uint64_t layerId = item->data(Qt::UserRole).toULongLong();
        if (layerId != 0) selectLayer(layerId);
    });
    stageList_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(stageList_, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        QListWidgetItem* item = stageList_->itemAt(pos);
        if (!item) return;
        const uint64_t layerId = item->data(Qt::UserRole).toULongLong();
        if (layerId == 0) return; // source status item, not a Stage layer
        selectLayer(layerId);
        QMenu menu(this);
        QMenu* transformMenu = menu.addMenu(QStringLiteral("Transform"));
        QAction* fitAction = transformMenu->addAction(QStringLiteral("Fit to Screen"));
        QAction* stretchAction = transformMenu->addAction(QStringLiteral("Stretch to Screen"));
        QAction* centerAction = transformMenu->addAction(QStringLiteral("Center to Screen"));
        transformMenu->addSeparator();
        QAction* rotateAction = transformMenu->addAction(QStringLiteral("Rotate 90°"));
        QAction* flipHAction = transformMenu->addAction(QStringLiteral("Flip Horizontal"));
        QAction* flipVAction = transformMenu->addAction(QStringLiteral("Flip Vertical"));
        QMenu* cropMenu = menu.addMenu(QStringLiteral("Crop"));
        QAction* resetCropAction = cropMenu->addAction(QStringLiteral("Reset Crop"));
        QMenu* orderMenu = menu.addMenu(QStringLiteral("Order"));
        QAction* bringFrontAction = orderMenu->addAction(QStringLiteral("Bring to Front"));
        QAction* forwardAction = orderMenu->addAction(QStringLiteral("Bring Forward"));
        QAction* backwardAction = orderMenu->addAction(QStringLiteral("Send Backward"));
        QAction* backAction = orderMenu->addAction(QStringLiteral("Send to Back"));
        menu.addSeparator();
        QAction* replaceSource = menu.addAction(QStringLiteral("Replace Source..."));
        QAction* duplicateLayer =
            menu.addAction(QStringLiteral("Duplicate Layer (Instance)"));
        QAction* renameAction = menu.addAction(QStringLiteral("Rename..."));
        menu.addSeparator();
        QAction* deleteLayer = menu.addAction(QStringLiteral("Delete Layer"));
        QAction* chosen = menu.exec(stageList_->viewport()->mapToGlobal(pos));
        if (chosen == fitAction || chosen == stretchAction || chosen == centerAction ||
            chosen == rotateAction || chosen == flipHAction || chosen == flipVAction ||
            chosen == resetCropAction) {
            StageDef* stage = activeStagePtr();
            LayerDef* layer = selectedLayer();
            if (!stage || !layer) return;
            if (chosen == fitAction)
                fitLayerToStage(*layer, *stage, runtime_);
            else if (chosen == stretchAction)
                stretchLayerToStage(*layer);
            else if (chosen == centerAction)
                centerLayerInStage(*layer);
            else if (chosen == rotateAction)
                layer->rotationDeg = std::fmod(layer->rotationDeg + 90.0f, 360.0f);
            else if (chosen == flipHAction)
                layer->flipH = !layer->flipH;
            else if (chosen == flipVAction)
                layer->flipV = !layer->flipV;
            else if (chosen == resetCropAction)
                layer->crop = CropDef{};
            refreshLayerProperties();
            if (stageCanvas_) stageCanvas_->update();
            pushGpuScene();
        } else if (chosen == bringFrontAction || chosen == forwardAction ||
                   chosen == backwardAction || chosen == backAction) {
            StageDef* stage = activeStagePtr();
            LayerDef* layer = selectedLayer();
            if (!stage || !layer) return;
            std::vector<LayerDef*> sorted;
            for (LayerDef& l : stage->layers) sorted.push_back(&l);
            std::stable_sort(sorted.begin(), sorted.end(),
                             [](const LayerDef* a, const LayerDef* b) {
                                 return a->zOrder < b->zOrder;
                             });
            auto it = std::find(sorted.begin(), sorted.end(), layer);
            if (it == sorted.end()) return;
            int index = static_cast<int>(it - sorted.begin());
            int target = index;
            if (chosen == bringFrontAction)
                target = static_cast<int>(sorted.size()) - 1;
            else if (chosen == backAction)
                target = 0;
            else if (chosen == forwardAction)
                target = std::min(static_cast<int>(sorted.size()) - 1, index + 1);
            else if (chosen == backwardAction)
                target = std::max(0, index - 1);
            if (target != index) {
                sorted.erase(it);
                sorted.insert(sorted.begin() + target, layer);
                for (int i = 0; i < static_cast<int>(sorted.size()); ++i)
                    sorted[static_cast<size_t>(i)]->zOrder = i;
                normalizeProject(project_);
                refreshStageList();
                refreshLayerProperties();
                refreshSummary();
                if (stageCanvas_) stageCanvas_->update();
                pushGpuScene();
            }
        } else if (chosen == renameAction) {
            LayerDef* layer = selectedLayer();
            if (!layer) return;
            bool ok = false;
            const QString name = QInputDialog::getText(
                this, QStringLiteral("Rename Layer"), QStringLiteral("Nama layer:"),
                QLineEdit::Normal, QString::fromStdString(layer->name), &ok);
            if (!ok || name.trimmed().isEmpty()) return;
            layer->name = name.trimmed().toStdString();
            refreshStageList();
            refreshLayerProperties();
        } else if (chosen == replaceSource) {
            StageDef* stage = activeStagePtr();
            LayerDef* layer = selectedLayer();
            if (!stage || !layer) return;
            QStringList labels;
            std::vector<uint64_t> sourceIds;
            for (const SourceDef& src : project_.sources) {
                labels << QStringLiteral("%1  [#%2, %3]")
                              .arg(QString::fromStdString(src.name))
                              .arg(src.id)
                              .arg(QString::fromLatin1(sourceKindLabel(src.kind)));
                sourceIds.push_back(src.id);
            }
            if (labels.isEmpty()) return;
            bool ok = false;
            const QString pick = QInputDialog::getItem(
                this, QStringLiteral("Replace Source"),
                QStringLiteral("Pilih source pengganti untuk layer \"%1\":")
                    .arg(QString::fromStdString(layer->name)),
                labels, 0, false, &ok);
            if (!ok) return;
            const int index = labels.indexOf(pick);
            if (index < 0 || index >= static_cast<int>(sourceIds.size())) return;
            const uint64_t oldSourceId = layer->sourceId;
            const uint64_t newSourceId = sourceIds[static_cast<size_t>(index)];
            layer->sourceId = newSourceId;
            // Keep item name in sync if it still used the old source's display name.
            for (const SourceDef& src : project_.sources) {
                if (src.id == oldSourceId && layer->name == src.name) {
                    for (const SourceDef& fresh : project_.sources) {
                        if (fresh.id == newSourceId) {
                            layer->name = fresh.name;
                            break;
                        }
                    }
                    break;
                }
            }
            refreshStageList();
            refreshLayerProperties();
            refreshSummary();
            pushGpuScene();
        } else if (chosen == duplicateLayer) {
            StageDef* stage = activeStagePtr();
            LayerDef* layer = selectedLayer();
            if (!stage || !layer) return;
            LayerDef copy = *layer;
            copy.id = project_.nextId++;
            copy.name = layer->name + QStringLiteral(" Copy").toStdString();
            copy.zOrder = 0;
            for (const LayerDef& existing : stage->layers)
                copy.zOrder = std::max(copy.zOrder, existing.zOrder + 1);
            copy.dest.x += d::kDuplicateLayerOffset;
            copy.dest.y += d::kDuplicateLayerOffset;
            stage->layers.push_back(copy);
            normalizeProject(project_);
            selectedLayerId_ = copy.id;
            refreshStageList();
            refreshLayerProperties();
            refreshSummary();
            if (stageCanvas_) {
                stageCanvas_->setSelectedLayer(selectedLayerId_);
                stageCanvas_->update();
            }
            pushGpuScene();
        } else if (chosen == deleteLayer) {
            onDeleteLayer();
        }
    });
    stageCanvas_->onSelectLayer = [this](uint64_t id) { selectLayer(id); };
    stageCanvas_->onChanged = [this] {
        refreshLayerProperties();
        pushGpuScene();
    };

    auto syncStageLayerEdit = [this]() {
        if (stageCanvas_) {
            stageCanvas_->setSelectedLayer(selectedLayerId_);
            stageCanvas_->update();
        }
        pushGpuScene();
    };
    auto bindLayerSpin = [this, syncStageLayerEdit](
                             QDoubleSpinBox* spin, std::function<void(LayerDef&, float)> apply) {
        connect(spin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                [this, apply, syncStageLayerEdit](double v) {
                    if (LayerDef* layer = selectedLayer()) {
                        apply(*layer, static_cast<float>(v));
                        syncStageLayerEdit();
                    }
                });
    };
    connect(layerX_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
            [this, syncStageLayerEdit](double v) {
                StageDef* stage = activeStagePtr();
                LayerDef* layer = selectedLayer();
                if (stage && layer) {
                    layer->dest.x = static_cast<float>(v) / std::max(1, stage->canvasWidth);
                    syncStageLayerEdit();
                }
            });
    connect(layerY_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
            [this, syncStageLayerEdit](double v) {
                StageDef* stage = activeStagePtr();
                LayerDef* layer = selectedLayer();
                if (stage && layer) {
                    layer->dest.y = static_cast<float>(v) / std::max(1, stage->canvasHeight);
                    syncStageLayerEdit();
                }
            });
    connect(layerW_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
            [this, syncStageLayerEdit](double v) {
                StageDef* stage = activeStagePtr();
                LayerDef* layer = selectedLayer();
                if (stage && layer) {
                    layer->dest.w = std::max(
                        0.005f, static_cast<float>(v) / std::max(1, stage->canvasWidth));
                    syncStageLayerEdit();
                }
            });
    connect(layerH_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
            [this, syncStageLayerEdit](double v) {
                StageDef* stage = activeStagePtr();
                LayerDef* layer = selectedLayer();
                if (stage && layer) {
                    layer->dest.h = std::max(
                        0.005f, static_cast<float>(v) / std::max(1, stage->canvasHeight));
                    syncStageLayerEdit();
                }
            });
    bindLayerSpin(layerOpacity_, [](LayerDef& l, float v) { l.opacity = std::clamp(v, 0.0f, 1.0f); });
    bindLayerSpin(layerRotation_, [](LayerDef& l, float v) { l.rotationDeg = v; });
    auto bindCropSpin = [this, syncStageLayerEdit](
                            QDoubleSpinBox* spin, float CropDef::*field, float CropDef::*other) {
        connect(spin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                [this, field, other, syncStageLayerEdit](double v) {
                    if (LayerDef* layer = selectedLayer()) {
                        const float maxValue =
                            std::max(0.0f, d::kMaxCrop - layer->crop.*other);
                        layer->crop.*field =
                            std::clamp(static_cast<float>(v) / 100.0f, 0.0f, maxValue);
                        syncStageLayerEdit();
                    }
                });
    };
    bindCropSpin(layerCropL_, &CropDef::left, &CropDef::right);
    bindCropSpin(layerCropR_, &CropDef::right, &CropDef::left);
    bindCropSpin(layerCropT_, &CropDef::top, &CropDef::bottom);
    bindCropSpin(layerCropB_, &CropDef::bottom, &CropDef::top);
    connect(fitButton, &QPushButton::clicked, this, [this, syncStageLayerEdit] {
        StageDef* stage = activeStagePtr();
        LayerDef* layer = selectedLayer();
        if (!stage || !layer) return;
        fitLayerToStage(*layer, *stage, runtime_);
        refreshLayerProperties();
        syncStageLayerEdit();
    });
    connect(stretchButton, &QPushButton::clicked, this, [this, syncStageLayerEdit] {
        if (LayerDef* layer = selectedLayer()) {
            stretchLayerToStage(*layer);
            refreshLayerProperties();
            syncStageLayerEdit();
        }
    });
    connect(centerButton, &QPushButton::clicked, this, [this, syncStageLayerEdit] {
        if (LayerDef* layer = selectedLayer()) {
            centerLayerInStage(*layer);
            refreshLayerProperties();
            syncStageLayerEdit();
        }
    });
    connect(rotateButton, &QPushButton::clicked, this, [this, syncStageLayerEdit] {
        if (LayerDef* layer = selectedLayer()) {
            layer->rotationDeg = std::fmod(layer->rotationDeg + 90.0f, 360.0f);
            refreshLayerProperties();
            syncStageLayerEdit();
        }
    });
    connect(flipHButton, &QPushButton::clicked, this, [this, syncStageLayerEdit] {
        if (LayerDef* layer = selectedLayer()) {
            layer->flipH = !layer->flipH;
            refreshLayerProperties();
            syncStageLayerEdit();
        }
    });
    connect(resetCropButton, &QPushButton::clicked, this, [this, syncStageLayerEdit] {
        if (LayerDef* layer = selectedLayer()) {
            layer->crop = CropDef{};
            refreshLayerProperties();
            syncStageLayerEdit();
        }
    });
    connect(layerBlend_, QOverload<int>::of(&QComboBox::activated), this,
            [this, syncStageLayerEdit](int) {
                if (LayerDef* layer = selectedLayer()) {
                    layer->blend = static_cast<BlendMode>(layerBlend_->currentData().toInt());
                    syncStageLayerEdit();
                }
            });
    connect(layerVisible_, &QCheckBox::toggled, this, [this, syncStageLayerEdit](bool on) {
        if (LayerDef* layer = selectedLayer()) {
            layer->visible = on;
            refreshStageList();
            syncStageLayerEdit();
        }
    });
    connect(deleteLayer, &QPushButton::clicked, this, [this] { onDeleteLayer(); });
    return page;
}

QWidget* StageEditorWidget::buildInputTab() {
    auto* page = new QWidget(this);
    auto* layout = new QHBoxLayout(page);
    layout->setContentsMargins(6, 6, 6, 6);
    layout->setSpacing(6);

    auto* left = new QVBoxLayout();
    inputList_ = new QListWidget(page);
    inputList_->setMinimumWidth(230);
    inputList_->setMaximumWidth(300);
    left->addWidget(inputList_, 1);
    auto* buttons = new QHBoxLayout();
    auto* addScreenBtn = new QPushButton(QStringLiteral("Add Screen"), page);
    auto* addSliceBtn = new QPushButton(QStringLiteral("Add Slice"), page);
    auto* delSliceBtn = new QPushButton(QStringLiteral("Delete Slice"), page);
    buttons->addWidget(addScreenBtn);
    buttons->addWidget(addSliceBtn);
    buttons->addWidget(delSliceBtn);
    left->addLayout(buttons);
    layout->addLayout(left);

    inputCanvas_ = new StageCanvasWidget(StageCanvasWidget::Mode::Input, page);
    inputCanvas_->setProject(&project_);
    inputCanvas_->setCalibration(project_.showCalibration);
    inputCanvas_->setInputFocusScreen(inputFocusScreen_);
    layout->addWidget(inputCanvas_, 1);

    auto* rightScroll = new QScrollArea(page);
    rightScroll->setWidgetResizable(true);
    rightScroll->setMinimumWidth(285);
    rightScroll->setMaximumWidth(345);
    auto* rightHost = new QWidget(rightScroll);
    auto* rightCol = new QVBoxLayout(rightHost);
    rightCol->setContentsMargins(4, 4, 4, 4);
    rightCol->setSpacing(6);

    // Edge Blending suggestion banner (visible whenever 2+ Displays overlap on Stage).
    inOverlapBox_ = new QGroupBox(QStringLiteral("Edge Blending Suggestion"), rightHost);
    auto* overlapLayout = new QVBoxLayout(inOverlapBox_);
    overlapLayout->setContentsMargins(8, 8, 8, 8);
    overlapLayout->setSpacing(6);
    inOverlapLabel_ = new QLabel(inOverlapBox_);
    inOverlapLabel_->setWordWrap(true);
    inApplyOverlapBlendBtn_ =
        new QPushButton(QStringLiteral("Aktifkan Auto Edge Blend"), inOverlapBox_);
    overlapLayout->addWidget(inOverlapLabel_);
    overlapLayout->addWidget(inApplyOverlapBlendBtn_);
    inOverlapBox_->setVisible(false);
    rightCol->addWidget(inOverlapBox_);

    inputInspectorStack_ = new QStackedWidget(rightHost);

    // Page 0: Selected Display (Input) — native resolution & Stage transform
    auto* displayGroup = new QGroupBox(QStringLiteral("Display Terpilih (Input)"), rightHost);
    auto* dispForm = new QFormLayout(displayGroup);
    inDisplayTitleLabel_ = new QLabel(QStringLiteral("No display selected"), displayGroup);
    inDisplayTitleLabel_->setWordWrap(true);
    dispForm->addRow(inDisplayTitleLabel_);
    inDisplayName_ = new QLineEdit(displayGroup);
    dispForm->addRow(QStringLiteral("Nama Display"), inDisplayName_);
    inDisplayEnabled_ = new QCheckBox(QStringLiteral("Enabled"), displayGroup);
    dispForm->addRow(inDisplayEnabled_);
    inDisplayDeviceLabel_ = new QLabel(displayGroup);
    inDisplayDeviceLabel_->setWordWrap(true);
    dispForm->addRow(QStringLiteral("Output Patch"), inDisplayDeviceLabel_);
    inDisplayNativeW_ = new QSpinBox(displayGroup);
    inDisplayNativeW_->setRange(d::kMinCanvasSize, d::kMaxScreenDim);
    inDisplayNativeW_->setSuffix(QStringLiteral(" px"));
    inDisplayNativeH_ = new QSpinBox(displayGroup);
    inDisplayNativeH_->setRange(d::kMinCanvasSize, d::kMaxScreenDim);
    inDisplayNativeH_->setSuffix(QStringLiteral(" px"));
    dispForm->addRow(QStringLiteral("Native Width"), inDisplayNativeW_);
    dispForm->addRow(QStringLiteral("Native Height"), inDisplayNativeH_);
    inDisplayVsStageLabel_ = new QLabel(displayGroup);
    inDisplayVsStageLabel_->setWordWrap(true);
    dispForm->addRow(QStringLiteral("Vs Stage"), inDisplayVsStageLabel_);
    inDisplayStageX_ = makeSpin(displayGroup, d::kPositionMinPx, d::kPositionMaxPx, 1.0, 1);
    inDisplayStageY_ = makeSpin(displayGroup, d::kPositionMinPx, d::kPositionMaxPx, 1.0, 1);
    inDisplayStageW_ = makeSpin(displayGroup, d::kSizeMinPx, d::kSizeMaxPx, 1.0, 1);
    inDisplayStageH_ = makeSpin(displayGroup, d::kSizeMinPx, d::kSizeMaxPx, 1.0, 1);
    inDisplayScaleX_ = makeSpin(displayGroup, d::kMinScale, d::kMaxScale, 0.05, 3);
    inDisplayScaleY_ = makeSpin(displayGroup, d::kMinScale, d::kMaxScale, 0.05, 3);
    inDisplayRotation_ = makeSpin(displayGroup, -360.0, 360.0, 1.0, 1);
    dispForm->addRow(QStringLiteral("Stage X (px)"), inDisplayStageX_);
    dispForm->addRow(QStringLiteral("Stage Y (px)"), inDisplayStageY_);
    dispForm->addRow(QStringLiteral("Stage W (px)"), inDisplayStageW_);
    dispForm->addRow(QStringLiteral("Stage H (px)"), inDisplayStageH_);
    dispForm->addRow(QStringLiteral("Scale X"), inDisplayScaleX_);
    dispForm->addRow(QStringLiteral("Scale Y"), inDisplayScaleY_);
    dispForm->addRow(QStringLiteral("Rotation (°)"), inDisplayRotation_);
    auto* dispBtnRow1 = new QHBoxLayout();
    auto* dispNativeBtn = new QPushButton(QStringLiteral("Native 1:1"), displayGroup);
    auto* dispFitStageBtn = new QPushButton(QStringLiteral("Fit Stage"), displayGroup);
    auto* dispCenterBtn = new QPushButton(QStringLiteral("Center"), displayGroup);
    dispBtnRow1->addWidget(dispNativeBtn);
    dispBtnRow1->addWidget(dispFitStageBtn);
    dispBtnRow1->addWidget(dispCenterBtn);
    dispForm->addRow(dispBtnRow1);
    auto* dispBtnRow2 = new QHBoxLayout();
    auto* dispSyncSliceBtn = new QPushButton(QStringLiteral("Sync Slice"), displayGroup);
    auto* dispEditSliceBtn = new QPushButton(QStringLiteral("Edit Slice"), displayGroup);
    dispBtnRow2->addWidget(dispSyncSliceBtn);
    dispBtnRow2->addWidget(dispEditSliceBtn);
    dispForm->addRow(dispBtnRow2);
    inDisplaySlicesLabel_ = new QLabel(displayGroup);
    inDisplaySlicesLabel_->setWordWrap(true);
    dispForm->addRow(inDisplaySlicesLabel_);
    inputInspectorStack_->addWidget(displayGroup);

    // Page 1: Selected Slice (Input Selection from Stage)
    auto* props = new QGroupBox(QStringLiteral("Input Selection (Slice)"), rightHost);
    auto* form = new QFormLayout(props);
    inputSliceLabel_ = new QLabel(QStringLiteral("No slice selected"), props);
    form->addRow(inputSliceLabel_);
    inSelectedPointLabel_ = new QLabel(props);
    inSelectedPointLabel_->setWordWrap(true);
    form->addRow(inSelectedPointLabel_);
    inMode_ = new QComboBox(props);
    inMode_->addItem(QStringLiteral("Rect"), static_cast<int>(RegionMode::Rect));
    inMode_->addItem(QStringLiteral("Polygon"), static_cast<int>(RegionMode::Polygon));
    form->addRow(QStringLiteral("Region Mode"), inMode_);
    inX_ = makeSpin(props, -4.0, 5.0, 0.01);
    inY_ = makeSpin(props, -4.0, 5.0, 0.01);
    inW_ = makeSpin(props, 0.005, 8.0, 0.01);
    inH_ = makeSpin(props, 0.005, 8.0, 0.01);
    inRotation_ = makeSpin(props, -360.0, 360.0, 1.0, 1);
    form->addRow(QStringLiteral("Stage X"), inX_);
    form->addRow(QStringLiteral("Stage Y"), inY_);
    form->addRow(QStringLiteral("Width"), inW_);
    form->addRow(QStringLiteral("Height"), inH_);
    form->addRow(QStringLiteral("Rotation"), inRotation_);
    inBypass_ = new QCheckBox(QStringLiteral("Bypass"), props);
    inSolo_ = new QCheckBox(QStringLiteral("Solo"), props);
    form->addRow(inBypass_, inSolo_);
    inUseStageLayer_ = new QCheckBox(QStringLiteral("Take directly from Stage layer"), props);
    inUseStageLayer_->setToolTip(QStringLiteral(
        "Bypass Stage composition: sample this slice from one isolated Stage layer."));
    inStageLayer_ = new QComboBox(props);
    form->addRow(inUseStageLayer_);
    form->addRow(QStringLiteral("Stage Layer"), inStageLayer_);
    inMaskPreset_ = new QComboBox(props);
    inMaskPreset_->addItem(QStringLiteral("Mask: None"), QStringLiteral("none"));
    inMaskPreset_->addItem(QStringLiteral("Full"), QStringLiteral("full"));
    inMaskPreset_->addItem(QStringLiteral("Inset 10%"), QStringLiteral("inset_10"));
    inMaskPreset_->addItem(QStringLiteral("Circle"), QStringLiteral("circle"));
    inMaskPreset_->addItem(QStringLiteral("Diamond"), QStringLiteral("diamond"));
    inMaskPreset_->addItem(QStringLiteral("Triangle"), QStringLiteral("triangle"));
    inMaskBezier_ = new QCheckBox(QStringLiteral("Bezier"), props);
    inMaskInvert_ = new QCheckBox(QStringLiteral("Invert Mask"), props);
    form->addRow(QStringLiteral("Input Mask"), inMaskPreset_);
    form->addRow(inMaskBezier_, inMaskInvert_);
    auto* applyMask = new QPushButton(QStringLiteral("Apply Input Mask"), props);
    form->addRow(applyMask);
    auto* resetToDisplay = new QPushButton(QStringLiteral("Match Slice ke Display"), props);
    form->addRow(resetToDisplay);
    auto* resetRegion = new QPushButton(QStringLiteral("Reset Region (Full Stage)"), props);
    form->addRow(resetRegion);
    inputInspectorStack_->addWidget(props);

    rightCol->addWidget(inputInspectorStack_);
    rightCol->addStretch(1);
    rightScroll->setWidget(rightHost);
    layout->addWidget(rightScroll);

    connect(inputList_, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        if (!item) return;
        const uint64_t screenId = item->data(Qt::UserRole).toULongLong();
        const uint64_t sliceId = item->data(Qt::UserRole + 1).toULongLong();
        if (sliceId != 0)
            selectSlice(sliceId);
        else
            selectScreen(screenId);
    });
    inputList_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(inputList_, &QWidget::customContextMenuRequested, this,
            [this](const QPoint& pos) { showScreenPatchMenu(inputList_, pos); });
    inputCanvas_->onSelectSlice = [this](uint64_t id) { selectSlice(id); };
    inputCanvas_->onSelectScreen = [this](uint64_t id) { selectScreen(id); };
    inputCanvas_->onSelectionDetailChanged = [this] { refreshProperties(); };
    inputCanvas_->onChanged = [this] {
        refreshProperties();
        pushGpuScene();
    };

    connect(inApplyOverlapBlendBtn_, &QPushButton::clicked, this, [this] {
        if (applyRecommendedEdgeBlend(project_, 0)) {
            refreshProperties();
            if (inputCanvas_) inputCanvas_->update();
            updateOutputCanvases();
            pushGpuScene();
        }
    });

    auto syncInputDisplayEdit = [this](bool refreshLists = false) {
        if (refreshLists) refreshSliceLists();
        refreshProperties();
        if (inputCanvas_) inputCanvas_->update();
        updateOutputCanvases();
        pushGpuScene();
    };
    connect(inDisplayName_, &QLineEdit::editingFinished, this, [this, syncInputDisplayEdit] {
        ScreenDef* sc = selectedScreen();
        if (!sc) return;
        const QString name = inDisplayName_->text().trimmed();
        if (!name.isEmpty() && name.toStdString() != sc->name) {
            const bool sameOutput = sc->outputName == sc->name;
            sc->name = name.toStdString();
            if (sameOutput && sc->outputType != ScreenOutputType::Display)
                sc->outputName = sc->name;
            syncInputDisplayEdit(true);
        }
    });
    connect(inDisplayEnabled_, &QCheckBox::toggled, this, [this, syncInputDisplayEdit](bool on) {
        if (ScreenDef* sc = selectedScreen()) {
            sc->enabled = on;
            syncInputDisplayEdit(true);
        }
    });
    connect(inDisplayNativeW_, QOverload<int>::of(&QSpinBox::valueChanged), this,
            [this, syncInputDisplayEdit](int v) {
                ScreenDef* sc = selectedScreen();
                const StageDef* st = activeStage(project_);
                if (!sc || !st) return;
                const RectF prev = screenStageRect(*sc, *st);
                sc->width = std::clamp(v, d::kMinCanvasSize, d::kMaxScreenDim);
                syncScreenSlicesToStageTransform(project_, sc->id, prev, sc->stageRotationDeg);
                syncInputDisplayEdit(true);
            });
    connect(inDisplayNativeH_, QOverload<int>::of(&QSpinBox::valueChanged), this,
            [this, syncInputDisplayEdit](int v) {
                ScreenDef* sc = selectedScreen();
                const StageDef* st = activeStage(project_);
                if (!sc || !st) return;
                const RectF prev = screenStageRect(*sc, *st);
                sc->height = std::clamp(v, d::kMinCanvasSize, d::kMaxScreenDim);
                syncScreenSlicesToStageTransform(project_, sc->id, prev, sc->stageRotationDeg);
                syncInputDisplayEdit(true);
            });
    auto bindDisplayTransform =
        [this, syncInputDisplayEdit](QDoubleSpinBox* spin,
                                     std::function<void(ScreenDef&, float)> fn) {
            connect(spin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                    [this, fn, syncInputDisplayEdit](double v) {
                        ScreenDef* sc = selectedScreen();
                        const StageDef* st = activeStage(project_);
                        if (!sc || !st) return;
                        const RectF prev = screenStageRect(*sc, *st);
                        const float prevRot = sc->stageRotationDeg;
                        fn(*sc, static_cast<float>(v));
                        syncScreenSlicesToStageTransform(project_, sc->id, prev, prevRot);
                        syncInputDisplayEdit(false);
                    });
        };
    bindDisplayTransform(inDisplayStageX_, [](ScreenDef& sc, float v) { sc.stageX = v; });
    bindDisplayTransform(inDisplayStageY_, [](ScreenDef& sc, float v) { sc.stageY = v; });
    bindDisplayTransform(inDisplayStageW_, [](ScreenDef& sc, float v) {
        sc.stageScaleX = std::clamp(v / static_cast<float>(std::max(1, sc.width)),
                                    d::kMinScale, d::kMaxScale);
    });
    bindDisplayTransform(inDisplayStageH_, [](ScreenDef& sc, float v) {
        sc.stageScaleY = std::clamp(v / static_cast<float>(std::max(1, sc.height)),
                                    d::kMinScale, d::kMaxScale);
    });
    bindDisplayTransform(inDisplayScaleX_, [](ScreenDef& sc, float v) {
        sc.stageScaleX = std::clamp(v, d::kMinScale, d::kMaxScale);
    });
    bindDisplayTransform(inDisplayScaleY_, [](ScreenDef& sc, float v) {
        sc.stageScaleY = std::clamp(v, d::kMinScale, d::kMaxScale);
    });
    bindDisplayTransform(inDisplayRotation_,
                         [](ScreenDef& sc, float v) { sc.stageRotationDeg = v; });

    connect(dispNativeBtn, &QPushButton::clicked, this, [this, syncInputDisplayEdit] {
        ScreenDef* sc = selectedScreen();
        const StageDef* st = activeStage(project_);
        if (!sc || !st) return;
        const RectF prev = screenStageRect(*sc, *st);
        const float prevRot = sc->stageRotationDeg;
        sc->stageScaleX = 1.0f;
        sc->stageScaleY = 1.0f;
        sc->stageRotationDeg = 0.0f;
        syncScreenSlicesToStageTransform(project_, sc->id, prev, prevRot);
        syncInputDisplayEdit(false);
    });
    connect(dispFitStageBtn, &QPushButton::clicked, this, [this, syncInputDisplayEdit] {
        ScreenDef* sc = selectedScreen();
        const StageDef* st = activeStage(project_);
        if (!sc || !st) return;
        const RectF prev = screenStageRect(*sc, *st);
        const float prevRot = sc->stageRotationDeg;
        const float sx = static_cast<float>(st->canvasWidth) / std::max(1, sc->width);
        const float sy = static_cast<float>(st->canvasHeight) / std::max(1, sc->height);
        const float s = std::clamp(std::min(sx, sy), d::kMinScale, d::kMaxScale);
        sc->stageScaleX = s;
        sc->stageScaleY = s;
        sc->stageRotationDeg = 0.0f;
        sc->stageX = (st->canvasWidth - sc->width * s) * 0.5f;
        sc->stageY = (st->canvasHeight - sc->height * s) * 0.5f;
        syncScreenSlicesToStageTransform(project_, sc->id, prev, prevRot);
        syncInputDisplayEdit(false);
    });
    connect(dispCenterBtn, &QPushButton::clicked, this, [this, syncInputDisplayEdit] {
        ScreenDef* sc = selectedScreen();
        const StageDef* st = activeStage(project_);
        if (!sc || !st) return;
        const RectF prev = screenStageRect(*sc, *st);
        sc->stageX = (st->canvasWidth - sc->width * sc->stageScaleX) * 0.5f;
        sc->stageY = (st->canvasHeight - sc->height * sc->stageScaleY) * 0.5f;
        syncScreenSlicesToStageTransform(project_, sc->id, prev, sc->stageRotationDeg);
        syncInputDisplayEdit(false);
    });
    connect(dispSyncSliceBtn, &QPushButton::clicked, this, [this, syncInputDisplayEdit] {
        if (ScreenDef* sc = selectedScreen()) {
            matchScreenSlicesToDisplay(project_, sc->id);
            syncInputDisplayEdit(true);
        }
    });
    connect(dispEditSliceBtn, &QPushButton::clicked, this, [this] {
        ScreenDef* sc = selectedScreen();
        if (!sc) return;
        for (const SliceDef& s : project_.slices) {
            if (s.screenId == sc->id) {
                selectSlice(s.id);
                return;
            }
        }
        onAddSlice();
    });

    auto bindInputSpin = [this](QDoubleSpinBox* spin, std::function<void(InputSelection&, float)> apply) {
        connect(spin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                [this, apply](double v) {
                    if (SliceDef* s = selectedSlice()) {
                        apply(s->input, static_cast<float>(v));
                        if (inputCanvas_) inputCanvas_->update();
                        pushGpuScene();
                    }
                });
    };
    connect(inMode_, QOverload<int>::of(&QComboBox::activated), this, [this](int) {
        SliceDef* s = selectedSlice();
        if (!s || !inMode_) return;
        const auto mode = static_cast<RegionMode>(inMode_->currentData().toInt());
        if (mode == RegionMode::Polygon && s->input.polygon.size() < 3)
            s->input.polygon = polygonFromRegion(s->input.region);
        s->input.mode = mode;
        if (inputCanvas_) inputCanvas_->setSelectedPointIndex(-1);
        refreshProperties();
        if (inputCanvas_) inputCanvas_->update();
        pushGpuScene();
    });
    connect(inUseStageLayer_, &QCheckBox::toggled, this, [this](bool on) {
        SliceDef* s = selectedSlice();
        if (!s) return;
        s->input.useStageLayer = on;
        if (on && s->input.stageLayerId == 0) {
            if (const StageDef* stage = activeStage(project_)) {
                if (!stage->layers.empty()) s->input.stageLayerId = stage->layers.front().id;
            }
        }
        refreshProperties();
        if (inputCanvas_) inputCanvas_->update();
        pushGpuScene();
    });
    connect(inStageLayer_, QOverload<int>::of(&QComboBox::activated), this, [this](int) {
        SliceDef* s = selectedSlice();
        if (!s || !inStageLayer_) return;
        s->input.stageLayerId = inStageLayer_->currentData().toULongLong();
        refreshProperties();
        if (inputCanvas_) inputCanvas_->update();
        pushGpuScene();
    });
    bindInputSpin(inX_, [](InputSelection& in, float v) { in.region.x = v; });
    bindInputSpin(inY_, [](InputSelection& in, float v) { in.region.y = v; });
    bindInputSpin(inW_, [](InputSelection& in, float v) { in.region.w = std::max(0.005f, v); });
    bindInputSpin(inH_, [](InputSelection& in, float v) { in.region.h = std::max(0.005f, v); });
    bindInputSpin(inRotation_, [](InputSelection& in, float v) { in.rotationDeg = v; });
    connect(inBypass_, &QCheckBox::toggled, this, [this](bool on) {
        if (SliceDef* s = selectedSlice()) s->input.bypass = on;
        refreshProperties();
        refreshSummary();
        pushGpuScene();
    });
    connect(inSolo_, &QCheckBox::toggled, this, [this](bool on) {
        if (SliceDef* s = selectedSlice()) s->input.solo = on;
        refreshProperties();
        refreshSummary();
        pushGpuScene();
    });
    connect(addScreenBtn, &QPushButton::clicked, this, [this] { onAddScreen(); });
    connect(addSliceBtn, &QPushButton::clicked, this, [this] { onAddSlice(); });
    connect(delSliceBtn, &QPushButton::clicked, this, [this] { onDeleteSlice(); });
    connect(applyMask, &QPushButton::clicked, this, [this] {
        SliceDef* s = selectedSlice();
        if (!s) return;
        const QString preset = inMaskPreset_->currentData().toString();
        if (preset == QStringLiteral("none")) {
            s->input.mask = MaskDef{};
        } else {
            s->input.mask = makeMaskPreset(preset.toStdString());
            s->input.mask.bezier = inMaskBezier_->isChecked();
            s->input.mask.invert = inMaskInvert_->isChecked();
        }
        refreshProperties();
        pushGpuScene();
    });
    connect(resetToDisplay, &QPushButton::clicked, this, [this] {
        SliceDef* s = selectedSlice();
        const StageDef* st = activeStage(project_);
        if (!s || !st) return;
        for (const ScreenDef& sc : project_.displays) {
            if (sc.id != s->screenId) continue;
            s->input.region = screenStageRect(sc, *st);
            s->input.rotationDeg = sc.stageRotationDeg;
            if (s->input.mode == RegionMode::Polygon) {
                const auto c = screenStageCorners(sc, *st);
                s->input.polygon.assign(c.begin(), c.end());
            }
            break;
        }
        refreshProperties();
        if (inputCanvas_) inputCanvas_->update();
        pushGpuScene();
    });
    connect(resetRegion, &QPushButton::clicked, this, [this] {
        SliceDef* s = selectedSlice();
        if (!s) return;
        s->input.mode = RegionMode::Rect;
        s->input.region = RectF{0.0f, 0.0f, 1.0f, 1.0f};
        s->input.polygon.clear();
        s->input.rotationDeg = 0.0f;
        refreshProperties();
        if (inputCanvas_) inputCanvas_->update();
        pushGpuScene();
    });
    return page;
}

QWidget* StageEditorWidget::buildOutputTab() {
    auto* page = new QWidget(this);
    auto* layout = new QHBoxLayout(page);
    layout->setContentsMargins(6, 6, 6, 6);
    layout->setSpacing(6);

    auto* left = new QVBoxLayout();
    outputList_ = new QListWidget(page);
    outputList_->setMinimumWidth(230);
    outputList_->setMaximumWidth(300);
    left->addWidget(outputList_, 1);
    auto* openOutput = new QPushButton(QStringLiteral("Open Output Window"), page);
    left->addWidget(openOutput);
    layout->addLayout(left);

    auto* center = new QVBoxLayout();
    center->setContentsMargins(0, 0, 0, 0);
    center->setSpacing(4);
    auto* outputHint = new QLabel(
        QStringLiteral("Scroll: zoom  •  Middle drag: pan  •  Klik kanan pada screen: "
                       "Zoom to Selected Screen / Show All (Zoom Out)"),
        page);
    outputHint->setWordWrap(true);
    center->addWidget(outputHint);
    // Satu canvas/panel bersama: semua Screen tampil sebagai shape di dalamnya.
    auto* outputPanel = new QFrame(page);
    outputPanel->setFrameShape(QFrame::StyledPanel);
    auto* outputPanelLayout = new QVBoxLayout(outputPanel);
    outputPanelLayout->setContentsMargins(2, 2, 2, 2);
    outputCanvas_ = new StageCanvasWidget(StageCanvasWidget::Mode::Output, outputPanel);
    outputCanvas_->setProject(&project_);
    outputCanvas_->setCalibration(project_.showCalibration);
    outputCanvas_->onSelectSlice = [this](uint64_t id) { selectSlice(id); };
    outputCanvas_->onSelectScreen = [this](uint64_t id) { selectScreen(id); };
    outputCanvas_->onChanged = [this] {
        refreshProperties();
        pushGpuScene();
    };
    outputPanelLayout->addWidget(outputCanvas_);
    center->addWidget(outputPanel, 1);
    layout->addLayout(center, 1);

    auto* scroll = new QScrollArea(page);
    scroll->setWidgetResizable(true);
    scroll->setMinimumWidth(290);
    scroll->setMaximumWidth(350);
    auto* propsHost = new QWidget(scroll);
    auto* propsLayout = new QVBoxLayout(propsHost);
    propsLayout->setContentsMargins(4, 4, 4, 4);
    propsLayout->setSpacing(6);

    auto* screenGroup = new QGroupBox(QStringLiteral("Screen (Output)"), propsHost);
    auto* screenForm = new QFormLayout(screenGroup);
    screenCombo_ = new QComboBox(screenGroup);
    screenForm->addRow(QStringLiteral("Screen"), screenCombo_);
    screenOutputType_ = new QComboBox(screenGroup);
    screenOutputType_->addItem(QStringLiteral("Display"), static_cast<int>(ScreenOutputType::Display));
    screenOutputType_->addItem(QStringLiteral("Spout"), static_cast<int>(ScreenOutputType::Spout));
    screenOutputType_->addItem(QStringLiteral("NDI"), static_cast<int>(ScreenOutputType::Ndi));
    screenOutputType_->addItem(QStringLiteral("Virtual Output"), static_cast<int>(ScreenOutputType::Virtual));
    screenForm->addRow(QStringLiteral("Output Type"), screenOutputType_);
    screenOutputName_ = new QLineEdit(screenGroup);
    screenForm->addRow(QStringLiteral("Device / Sender"), screenOutputName_);
    screenWidth_ = new QSpinBox(screenGroup);
    screenWidth_->setRange(d::kMinCanvasSize, d::kMaxScreenDim);
    screenHeight_ = new QSpinBox(screenGroup);
    screenHeight_->setRange(d::kMinCanvasSize, d::kMaxScreenDim);
    screenForm->addRow(QStringLiteral("Width"), screenWidth_);
    screenForm->addRow(QStringLiteral("Height"), screenHeight_);
    screenEnabled_ = new QCheckBox(QStringLiteral("Enabled"), screenGroup);
    screenForm->addRow(screenEnabled_);
    screenTestMode_ = new QComboBox(screenGroup);
    screenTestMode_->addItem(QStringLiteral("None"), static_cast<int>(TestPatternMode::None));
    screenTestMode_->addItem(QStringLiteral("Muted (black)"),
                             static_cast<int>(TestPatternMode::Muted));
    screenTestMode_->addItem(QStringLiteral("White (bypass warp/mask)"),
                             static_cast<int>(TestPatternMode::White));
    screenTestMode_->addItem(QStringLiteral("Masked (warp/mask white)"),
                             static_cast<int>(TestPatternMode::Masked));
    screenTestMode_->addItem(QStringLiteral("Pattern (alignment grid)"),
                             static_cast<int>(TestPatternMode::Pattern));
    screenTestMode_->setToolTip(QStringLiteral(
        "WATCHOUT-style per-display diagnostic mode (runtime only, tidak disimpan di .rsm)."));
    screenForm->addRow(QStringLiteral("Test Pattern"), screenTestMode_);
    renderInfoCheck_ = new QCheckBox(QStringLiteral("Render Info Overlay"), screenGroup);
    renderInfoCheck_->setToolTip(QStringLiteral(
        "Overlay diagnostik (nama display, resolusi, mode, draw FPS) di atas output aktif."));
    screenForm->addRow(renderInfoCheck_);
    screenOpacity_ = makeSpin(screenGroup, 0.0, 1.0, 0.05);
    screenBrightness_ = makeSpin(screenGroup, 0.0, 4.0, 0.05);
    screenContrast_ = makeSpin(screenGroup, 0.0, 4.0, 0.05);
    screenR_ = makeSpin(screenGroup, 0.0, 4.0, 0.05);
    screenG_ = makeSpin(screenGroup, 0.0, 4.0, 0.05);
    screenB_ = makeSpin(screenGroup, 0.0, 4.0, 0.05);
    screenDelay_ = new QSpinBox(screenGroup);
    screenDelay_->setRange(d::kMinDelayMs, d::kMaxDelayMs);
    screenDelay_->setSuffix(QStringLiteral(" ms"));
    screenForm->addRow(QStringLiteral("Opacity"), screenOpacity_);
    screenForm->addRow(QStringLiteral("Brightness"), screenBrightness_);
    screenForm->addRow(QStringLiteral("Contrast"), screenContrast_);
    screenForm->addRow(QStringLiteral("Red"), screenR_);
    screenForm->addRow(QStringLiteral("Green"), screenG_);
    screenForm->addRow(QStringLiteral("Blue"), screenB_);
    screenForm->addRow(QStringLiteral("Delay"), screenDelay_);
    propsLayout->addWidget(screenGroup);

    auto* sliceGroup = new QGroupBox(QStringLiteral("Output Transformation (Slice)"), propsHost);
    auto* sliceForm = new QFormLayout(sliceGroup);
    outputSliceLabel_ = new QLabel(QStringLiteral("No slice selected"), sliceGroup);
    sliceForm->addRow(outputSliceLabel_);
    outX_ = makeSpin(sliceGroup, -4.0, 4.0, 0.01);
    outY_ = makeSpin(sliceGroup, -4.0, 4.0, 0.01);
    outScaleX_ = makeSpin(sliceGroup, 0.02, 8.0, 0.05, 2);
    outScaleY_ = makeSpin(sliceGroup, 0.02, 8.0, 0.05, 2);
    outRotation_ = makeSpin(sliceGroup, -360.0, 360.0, 1.0, 1);
    sliceForm->addRow(QStringLiteral("X"), outX_);
    sliceForm->addRow(QStringLiteral("Y"), outY_);
    sliceForm->addRow(QStringLiteral("Scale X"), outScaleX_);
    sliceForm->addRow(QStringLiteral("Scale Y"), outScaleY_);
    sliceForm->addRow(QStringLiteral("Rotation"), outRotation_);
    outFlipH_ = new QCheckBox(QStringLiteral("Flip H"), sliceGroup);
    outFlipV_ = new QCheckBox(QStringLiteral("Flip V"), sliceGroup);
    sliceForm->addRow(outFlipH_, outFlipV_);
    outBlackBg_ = new QCheckBox(QStringLiteral("Black BG"), sliceGroup);
    outIsKey_ = new QCheckBox(QStringLiteral("Is Key"), sliceGroup);
    sliceForm->addRow(outBlackBg_, outIsKey_);
    outColorBrightness_ = makeSpin(sliceGroup, 0.0, 4.0, 0.05);
    outColorContrast_ = makeSpin(sliceGroup, 0.0, 4.0, 0.05);
    outColorR_ = makeSpin(sliceGroup, 0.0, 4.0, 0.05);
    outColorG_ = makeSpin(sliceGroup, 0.0, 4.0, 0.05);
    outColorB_ = makeSpin(sliceGroup, 0.0, 4.0, 0.05);
    sliceForm->addRow(QStringLiteral("Color Brightness"), outColorBrightness_);
    sliceForm->addRow(QStringLiteral("Color Contrast"), outColorContrast_);
    sliceForm->addRow(QStringLiteral("Color R"), outColorR_);
    sliceForm->addRow(QStringLiteral("Color G"), outColorG_);
    sliceForm->addRow(QStringLiteral("Color B"), outColorB_);
    blendLeft_ = makeSpin(sliceGroup, 0.0, 0.5, 0.01);
    blendRight_ = makeSpin(sliceGroup, 0.0, 0.5, 0.01);
    blendTop_ = makeSpin(sliceGroup, 0.0, 0.5, 0.01);
    blendBottom_ = makeSpin(sliceGroup, 0.0, 0.5, 0.01);
    blendGamma_ = makeSpin(sliceGroup, 0.1, 8.0, 0.1, 2);
    blendPower_ = makeSpin(sliceGroup, 0.1, 8.0, 0.1, 2);
    blendLuminance_ = makeSpin(sliceGroup, 0.0, 2.0, 0.05);
    sliceForm->addRow(QStringLiteral("Blend Left"), blendLeft_);
    sliceForm->addRow(QStringLiteral("Blend Right"), blendRight_);
    sliceForm->addRow(QStringLiteral("Blend Top"), blendTop_);
    sliceForm->addRow(QStringLiteral("Blend Bottom"), blendBottom_);
    sliceForm->addRow(QStringLiteral("Blend Gamma"), blendGamma_);
    sliceForm->addRow(QStringLiteral("Blend Power"), blendPower_);
    sliceForm->addRow(QStringLiteral("Blend Luminance"), blendLuminance_);
    blendAuto_ = new QCheckBox(QStringLiteral("Soft Edge (Auto Overlap)"), sliceGroup);
    blendAuto_->setToolTip(QStringLiteral(
        "Seperti Resolume/openVJ Soft Edge: lebar fade dihitung otomatis dari overlap "
        "region Input slice ini dengan slice lain (abaikan lebar manual)."));
    sliceForm->addRow(blendAuto_);
    meshCols_ = new QSpinBox(sliceGroup);
    meshCols_->setRange(0, 32);
    meshRows_ = new QSpinBox(sliceGroup);
    meshRows_->setRange(0, 32);
    meshBezier_ = new QCheckBox(QStringLiteral("Bezier Mesh"), sliceGroup);
    meshBezier_->setToolTip(QStringLiteral(
        "Grid warp cubic Bezier (4/7/10... node) atau Catmull-Rom; port dari openVJ PointMode."));
    sliceForm->addRow(QStringLiteral("Mesh Cols"), meshCols_);
    sliceForm->addRow(QStringLiteral("Mesh Rows"), meshRows_);
    auto* meshSubdivide = new QPushButton(QStringLiteral("Subdivide Mesh"), sliceGroup);
    meshSubdivide->setToolTip(QStringLiteral(
        "Subdivide grid warp Output: sisipkan satu titik tengah di setiap sel (jumlah node per "
        "sumbu menjadi 2x-1) sambil mempertahankan offset warp yang sudah ada. Klik berulang "
        "untuk mesh yang lebih rapat (maks. 32 node/sumbu)."));
    sliceForm->addRow(meshSubdivide);
    sliceForm->addRow(meshBezier_);
    auto* meshReset = new QPushButton(QStringLiteral("Apply/Reset Mesh"), sliceGroup);
    sliceForm->addRow(meshReset);
    auto* perspReset = new QPushButton(QStringLiteral("Reset Perspective (Full Screen)"), sliceGroup);
    sliceForm->addRow(perspReset);
    outMaskPreset_ = new QComboBox(sliceGroup);
    outMaskPreset_->addItem(QStringLiteral("Mask: None"), QStringLiteral("none"));
    outMaskPreset_->addItem(QStringLiteral("Full"), QStringLiteral("full"));
    outMaskPreset_->addItem(QStringLiteral("Inset 10%"), QStringLiteral("inset_10"));
    outMaskPreset_->addItem(QStringLiteral("Circle"), QStringLiteral("circle"));
    outMaskPreset_->addItem(QStringLiteral("Diamond"), QStringLiteral("diamond"));
    outMaskPreset_->addItem(QStringLiteral("Triangle"), QStringLiteral("triangle"));
    outMaskBezier_ = new QCheckBox(QStringLiteral("Bezier"), sliceGroup);
    outMaskInvert_ = new QCheckBox(QStringLiteral("Invert Mask"), sliceGroup);
    sliceForm->addRow(QStringLiteral("Output Mask"), outMaskPreset_);
    sliceForm->addRow(outMaskBezier_, outMaskInvert_);
    auto* outMaskApply = new QPushButton(QStringLiteral("Apply Output Mask"), sliceGroup);
    sliceForm->addRow(outMaskApply);
    propsLayout->addWidget(sliceGroup);
    propsLayout->addStretch(1);
    scroll->setWidget(propsHost);
    layout->addWidget(scroll);

    connect(outputList_, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        if (!item) return;
        const uint64_t screenId = item->data(Qt::UserRole).toULongLong();
        const uint64_t sliceId = item->data(Qt::UserRole + 1).toULongLong();
        if (sliceId != 0)
            selectSlice(sliceId);
        else
            selectScreen(screenId);
    });
    outputList_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(outputList_, &QWidget::customContextMenuRequested, this,
            [this](const QPoint& pos) { showScreenPatchMenu(outputList_, pos); });
    connect(screenCombo_, QOverload<int>::of(&QComboBox::activated), this, [this](int index) {
        if (index >= 0)
            selectScreen(screenCombo_->itemData(index).toULongLong());
    });
    connect(openOutput, &QPushButton::clicked, this, [this] { onOpenOutput(); });

    auto bindScreenSpin = [this](QDoubleSpinBox* spin, std::function<void(ScreenAdjustments&, float)> apply) {
        connect(spin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                [this, apply](double v) {
                    if (ScreenDef* s = selectedScreen()) apply(s->adjustments, static_cast<float>(v));
                });
    };
    auto bindOutSpin = [this](QDoubleSpinBox* spin, std::function<void(OutputTransform&, float)> apply) {
        connect(spin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                [this, apply](double v) {
                    if (SliceDef* s = selectedSlice()) {
                        apply(s->output, static_cast<float>(v));
                        updateOutputCanvases();
                    }
                });
    };
    connect(screenOutputType_, QOverload<int>::of(&QComboBox::activated), this, [this](int) {
        if (ScreenDef* s = selectedScreen())
            s->outputType = static_cast<ScreenOutputType>(screenOutputType_->currentData().toInt());
        refreshSliceLists();
        refreshProperties();
    });
    connect(screenOutputName_, &QLineEdit::editingFinished, this, [this] {
        if (ScreenDef* s = selectedScreen())
            s->outputName = screenOutputName_->text().trimmed().toStdString();
    });
    connect(screenWidth_, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int v) {
        ScreenDef* s = selectedScreen();
        const StageDef* st = activeStage(project_);
        if (!s || !st) return;
        const RectF prev = screenStageRect(*s, *st);
        s->width = std::max(16, v);
        syncScreenSlicesToStageTransform(project_, s->id, prev, s->stageRotationDeg);
        refreshSliceLists();
        refreshProperties();
        if (inputCanvas_) inputCanvas_->update();
        updateOutputCanvases();
        pushGpuScene();
    });
    connect(screenHeight_, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int v) {
        ScreenDef* s = selectedScreen();
        const StageDef* st = activeStage(project_);
        if (!s || !st) return;
        const RectF prev = screenStageRect(*s, *st);
        s->height = std::max(16, v);
        syncScreenSlicesToStageTransform(project_, s->id, prev, s->stageRotationDeg);
        refreshSliceLists();
        refreshProperties();
        if (inputCanvas_) inputCanvas_->update();
        updateOutputCanvases();
        pushGpuScene();
    });
    connect(screenEnabled_, &QCheckBox::toggled, this, [this](bool on) {
        if (ScreenDef* s = selectedScreen()) {
            s->enabled = on;
            refreshSliceLists();
            refreshProperties();
            if (inputCanvas_) inputCanvas_->update();
            updateOutputCanvases();
            pushGpuScene();
        }
    });
    connect(screenTestMode_, QOverload<int>::of(&QComboBox::activated), this, [this](int) {
        if (ScreenDef* s = selectedScreen()) {
            screenDiagnostics_[s->id].mode =
                static_cast<TestPatternMode>(screenTestMode_->currentData().toInt());
            updateOutputCanvases();
        }
    });
    connect(renderInfoCheck_, &QCheckBox::toggled, this, [this](bool on) {
        if (ScreenDef* s = selectedScreen()) {
            screenDiagnostics_[s->id].renderInfo = on;
            updateOutputCanvases();
        }
    });
    bindScreenSpin(screenOpacity_, [](ScreenAdjustments& a, float v) { a.opacity = v; });
    bindScreenSpin(screenBrightness_, [](ScreenAdjustments& a, float v) { a.brightness = v; });
    bindScreenSpin(screenContrast_, [](ScreenAdjustments& a, float v) { a.contrast = v; });
    bindScreenSpin(screenR_, [](ScreenAdjustments& a, float v) { a.r = v; });
    bindScreenSpin(screenG_, [](ScreenAdjustments& a, float v) { a.g = v; });
    bindScreenSpin(screenB_, [](ScreenAdjustments& a, float v) { a.b = v; });
    connect(screenDelay_, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int v) {
        if (ScreenDef* s = selectedScreen()) s->delayMs = v;
    });

    bindOutSpin(outX_, [](OutputTransform& o, float v) { o.x = v; });
    bindOutSpin(outY_, [](OutputTransform& o, float v) { o.y = v; });
    bindOutSpin(outScaleX_, [](OutputTransform& o, float v) { o.scaleX = std::max(0.02f, v); });
    bindOutSpin(outScaleY_, [](OutputTransform& o, float v) { o.scaleY = std::max(0.02f, v); });
    bindOutSpin(outRotation_, [](OutputTransform& o, float v) { o.rotationDeg = v; });
    connect(outFlipH_, &QCheckBox::toggled, this, [this](bool on) {
        if (SliceDef* s = selectedSlice()) s->output.flipH = on;
    });
    connect(outFlipV_, &QCheckBox::toggled, this, [this](bool on) {
        if (SliceDef* s = selectedSlice()) s->output.flipV = on;
    });
    connect(outBlackBg_, &QCheckBox::toggled, this, [this](bool on) {
        if (SliceDef* s = selectedSlice()) s->output.blackBg = on;
    });
    connect(outIsKey_, &QCheckBox::toggled, this, [this](bool on) {
        if (SliceDef* s = selectedSlice()) s->output.isKey = on;
    });
    bindOutSpin(outColorBrightness_, [](OutputTransform& o, float v) { o.color.brightness = v; });
    bindOutSpin(outColorContrast_, [](OutputTransform& o, float v) { o.color.contrast = v; });
    bindOutSpin(outColorR_, [](OutputTransform& o, float v) { o.color.r = v; });
    bindOutSpin(outColorG_, [](OutputTransform& o, float v) { o.color.g = v; });
    bindOutSpin(outColorB_, [](OutputTransform& o, float v) { o.color.b = v; });
    bindOutSpin(blendLeft_, [](OutputTransform& o, float v) { o.blend.left = v; });
    bindOutSpin(blendRight_, [](OutputTransform& o, float v) { o.blend.right = v; });
    bindOutSpin(blendTop_, [](OutputTransform& o, float v) { o.blend.top = v; });
    bindOutSpin(blendBottom_, [](OutputTransform& o, float v) { o.blend.bottom = v; });
    bindOutSpin(blendGamma_, [](OutputTransform& o, float v) { o.blend.gamma = v; });
    bindOutSpin(blendPower_, [](OutputTransform& o, float v) { o.blend.power = v; });
    bindOutSpin(blendLuminance_, [](OutputTransform& o, float v) { o.blend.luminance = v; });
    connect(blendAuto_, &QCheckBox::toggled, this, [this](bool on) {
        if (SliceDef* s = selectedSlice()) {
            s->output.blend.autoOverlap = on;
            refreshProperties();
            updateOutputCanvases();
        }
    });
    connect(meshBezier_, &QCheckBox::toggled, this, [this](bool on) {
        if (SliceDef* s = selectedSlice()) {
            s->output.mesh.bezier = on;
            updateOutputCanvases();
        }
    });
    connect(meshReset, &QPushButton::clicked, this, [this] {
        SliceDef* s = selectedSlice();
        if (!s) return;
        const int cols = meshCols_->value();
        const int rows = meshRows_->value();
        if (cols >= 2 && rows >= 2) {
            s->output.mesh.cols = cols;
            s->output.mesh.rows = rows;
            s->output.mesh.offsets.assign(static_cast<size_t>(cols) * rows, Point2f{0, 0});
        } else {
            s->output.mesh = WarpMesh{};
        }
        refreshProperties();
    });
    connect(meshSubdivide, &QPushButton::clicked, this, [this] {
        SliceDef* s = selectedSlice();
        if (!s) {
            setInfoText(QStringLiteral("Pilih slice Output terlebih dahulu untuk subdivide mesh."));
            return;
        }
        if (subdivideWarpMesh(s->output.mesh, 32)) {
            refreshProperties();
            updateOutputCanvases();
            pushGpuScene();
            syncGpuOverlays();
            setInfoText(QStringLiteral(
                "Mesh Output disubdivide menjadi %1 x %2 node (offset warp dipertahankan).")
                            .arg(s->output.mesh.cols)
                            .arg(s->output.mesh.rows));
        } else {
            setInfoText(QStringLiteral(
                "Subdivide Mesh: grid sudah pada batas 32 node per sumbu."));
        }
    });
    connect(perspReset, &QPushButton::clicked, this, [this] {
        SliceDef* s = selectedSlice();
        if (!s) return;
        s->output.perspective = {Point2f{0, 0}, Point2f{1, 0}, Point2f{1, 1}, Point2f{0, 1}};
        refreshProperties();
    });
    connect(outMaskApply, &QPushButton::clicked, this, [this] {
        SliceDef* s = selectedSlice();
        if (!s) return;
        const QString preset = outMaskPreset_->currentData().toString();
        s->output.masks.clear();
        if (preset != QStringLiteral("none")) {
            MaskDef m = makeMaskPreset(preset.toStdString());
            m.bezier = outMaskBezier_->isChecked();
            m.invert = outMaskInvert_->isChecked();
            s->output.masks.push_back(m);
        }
        refreshProperties();
    });
    return page;
}

void StageEditorWidget::setEmbeddedMode(bool embedded) {
    embeddedMode_ = embedded;
    if (demoCheck_) demoCheck_->setVisible(!embedded);
    if (publishCheck_) publishCheck_->setVisible(embedded);
    if (!embedded && publishRonaOutput_) setPublishRonaOutput(false);
}

void StageEditorWidget::setProject(StageProject project) {
    normalizeProject(project);
    // Close output windows belonging to the previous project; screen ids may collide but
    // point at different displays/settings after loading a new .rsm.
    shutdownOutputs();
    // Diagnostic modes / Render Info / measured FPS are runtime-only and must reset when
    // another project is opened (screen ids may be reused with different meanings).
    screenDiagnostics_.clear();
    previewFrameTimesMs_.clear();
    previewFps_ = 0.0;
    project_ = std::move(project);
    gpuSourceCache_.clear();
    gpuRonaBase_.reset();
    gpuRonaBaseRevision_ = 0;
    gpuOverlayFingerprint_ = 0;
    gpuSceneHash_ = 0;
    gpuSceneKnown_ = false;
    stagePreview_ = Image{};
    stageRaster_ = Image{};
    selectedScreenId_ = project_.displays.empty() ? 0 : project_.displays.front().id;
    selectedSliceId_ = 0;
    for (const SliceDef& s : project_.slices)
        if (s.screenId == selectedScreenId_) {
            selectedSliceId_ = s.id;
            break;
        }
    inputFocusScreen_ = true;
    selectedLayerId_ = 0;
    if (const StageDef* stage = activeStage(project_)) {
        if (!stage->layers.empty()) selectedLayerId_ = stage->layers.front().id;
        if (canvasWidthSpin_) setSilently(canvasWidthSpin_, stage->canvasWidth);
        if (canvasHeightSpin_) setSilently(canvasHeightSpin_, stage->canvasHeight);
        canvasAspect_ = static_cast<double>(stage->canvasWidth) /
                        static_cast<double>(std::max(1, stage->canvasHeight));
        if (aspectCombo_) {
            const QSignalBlocker block(aspectCombo_);
            aspectCombo_->setEditText(canvasRatioLocked_ ? aspectLabel(canvasAspect_)
                                                         : QStringLiteral("Auto"));
        }
    }
    if (stageCanvas_) {
        stageCanvas_->setProject(&project_);
        stageCanvas_->setSelectedLayer(selectedLayerId_);
    }
    if (inputCanvas_) {
        inputCanvas_->setProject(&project_);
        inputCanvas_->setInputFocusScreen(inputFocusScreen_);
        inputCanvas_->setSelection(selectedScreenId_, selectedSliceId_);
    }
    screenPreviews_.clear();
    if (outputCanvas_) {
        outputCanvas_->setOutputPreviews(nullptr);
        outputCanvas_->setImages(nullptr, nullptr);
        outputCanvas_->setSelection(selectedScreenId_, selectedSliceId_);
        outputCanvas_->update();
    }
    if (calibrationCheck_) setCheckedSilently(calibrationCheck_, project_.showCalibration);
    if (ronaDefaultCheck_) setCheckedSilently(ronaDefaultCheck_, project_.useRonaDefault);
    if (testCardCheck_) setCheckedSilently(testCardCheck_, project_.useTestCard);
    refreshDisplays();
    syncRuntime();
    refreshAllLists();
}

bool StageEditorWidget::loadProjectFile(const QString& path, QString* error) {
    StageProject loaded;
    const ProjectResult result = loadRsm(path.toStdString(), loaded);
    if (!result.ok) {
        if (error) *error = QString::fromStdString(result.error);
        if (infoLabel_) infoLabel_->setText(QStringLiteral("Load failed: %1").arg(*error));
        return false;
    }
    rsmPath_ = path.toStdString();
    setProject(std::move(loaded));
    if (infoLabel_) infoLabel_->setText(QStringLiteral("Loaded %1").arg(path));
    if (projectPathCallback_) projectPathCallback_(rsmPath_);
    return true;
}

bool StageEditorWidget::saveProjectFile(const QString& path, QString* error) {
    const ProjectResult result = saveRsm(path.toStdString(), project_);
    if (!result.ok) {
        if (error) *error = QString::fromStdString(result.error);
        if (infoLabel_) infoLabel_->setText(QStringLiteral("Save failed: %1").arg(*error));
        return false;
    }
    rsmPath_ = path.toStdString();
    if (infoLabel_) infoLabel_->setText(QStringLiteral("Saved %1").arg(path));
    if (projectPathCallback_) projectPathCallback_(rsmPath_);
    return true;
}

void StageEditorWidget::refreshDisplays() {
    refreshProjectDisplaysFromQt(project_);
    refreshSliceLists();
    refreshProperties();
}

void StageEditorWidget::startUpdates() {
    if (timer_ && !timer_->isActive()) timer_->start();
}
void StageEditorWidget::stopUpdates() {
    if (timer_ && timer_->isActive()) timer_->stop();
}

void StageEditorWidget::shutdownOutputs() {
    for (auto& [id, window] : outputs_) {
        if (window) {
            window->hide();
            delete window;
        }
    }
    outputs_.clear();
    delayedOutputs_.clear();
}

void StageEditorWidget::setPublishRonaOutput(bool enabled) {
    publishRonaOutput_ = enabled;
    const StageDef* stage = activeStage(project_);
    RonaOutputPublisher::instance().configure(enabled, defaultRonaOutputChannel(),
                                              stage ? stage->canvasWidth : d::kCanvasWidth,
                                              stage ? stage->canvasHeight : d::kCanvasHeight);
    if (publishCheck_ && publishCheck_->isChecked() != enabled) {
        const QSignalBlocker block(publishCheck_);
        publishCheck_->setChecked(enabled);
    }
}

void StageEditorWidget::setInfoText(const QString& text) {
    if (infoLabel_) infoLabel_->setText(text);
}

void StageEditorWidget::syncRuntime() {
    spoutReceivers_.clear();
    ndiReceivers_.clear();
    mediaReceivers_.clear();
    webReceivers_.clear();
    if (!ronaDefaultReader_) ronaDefaultReader_ = std::make_unique<SharedFrameReader>();
    runtime_.configure(project_);
    for (const SourceDef& source : project_.sources) {
        if (!source.enabled) continue;
        // Explicit shared-memory bridge channel bypasses native receivers.
        if (source.locator.rfind(d::kSharedMemoryPrefix, 0) == 0) continue;
        switch (source.kind) {
        case SourceKind::Spout:
            spoutReceivers_[source.id] = std::make_unique<SpoutReceiver>(source.locator);
            break;
        case SourceKind::Ndi:
            ndiReceivers_[source.id] = std::make_unique<NdiReceiver>(source.locator);
            break;
        case SourceKind::Media:
            mediaReceivers_[source.id] = std::make_unique<MediaReceiver>(source.locator);
            break;
        case SourceKind::WebRtmp:
            webReceivers_[source.id] = std::make_unique<WebReceiver>(source.locator);
            break;
        default:
            break;
        }
    }
}

void StageEditorWidget::refreshAllLists() {
    refreshStageCombo();
    refreshStageList();
    refreshSliceLists();
    refreshProperties();
    refreshLayerProperties();
    refreshSummary();
}

void StageEditorWidget::refreshStageCombo() {
    if (!stageCombo_) return;
    const QSignalBlocker block(stageCombo_);
    stageCombo_->clear();
    for (const StageDef& stage : project_.stages) {
        stageCombo_->addItem(QString::fromStdString(stage.name),
                             static_cast<qulonglong>(stage.id));
        if (stage.id == project_.activeStageId) stageCombo_->setCurrentIndex(stageCombo_->count() - 1);
    }
}

void StageEditorWidget::refreshStageList() {
    if (!stageList_) return;
    const QSignalBlocker block(stageList_);
    stageList_->clear();
    const StageDef* stage = activeStage(project_);
    if (!stage) return;
    // OBS Sources dock: only layers of the active Stage are listed (one entry per layer).
    // Source pool status is shown inline on the layer row, never as a second duplicate row.
    std::vector<const LayerDef*> ordered;
    for (const LayerDef& layer : stage->layers) ordered.push_back(&layer);
    std::stable_sort(ordered.begin(), ordered.end(),
                     [](const LayerDef* a, const LayerDef* b) { return a->zOrder > b->zOrder; });
    for (const LayerDef* layer : ordered) {
        const SourceState* sourceState = runtime_.state(layer->sourceId);
        const QString sourceInfo =
            sourceState ? QStringLiteral(" [%1 %2]")
                              .arg(QString::fromLatin1(sourceKindLabel(sourceState->def.kind)))
                              .arg(QString::fromLatin1(sourceStatusLabel(sourceState->status)))
                        : QString();
        auto* item = new QListWidgetItem(
            QStringLiteral("Layer: %1%2  (source #%3, z%4, op %5%6)")
                .arg(QString::fromStdString(layer->name))
                .arg(sourceInfo)
                .arg(layer->sourceId)
                .arg(layer->zOrder)
                .arg(layer->opacity, 0, 'f', 2)
                .arg(layer->visible ? QString() : QStringLiteral(", hidden")));
        item->setData(Qt::UserRole, static_cast<qulonglong>(layer->id));
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled |
                       Qt::ItemIsDropEnabled);
        stageList_->addItem(item);
        if (layer->id == selectedLayerId_) stageList_->setCurrentItem(item);
    }
}

void StageEditorWidget::refreshLayerProperties() {
    LayerDef* layer = selectedLayer();
    if (!layerLabel_) return;
    const StageDef* stage = activeStage(project_);
    const float stageW =
        static_cast<float>(stage ? std::max(1, stage->canvasWidth) : d::kCanvasWidth);
    const float stageH =
        static_cast<float>(stage ? std::max(1, stage->canvasHeight) : d::kCanvasHeight);
    const std::initializer_list<QWidget*> widgets = {
        static_cast<QWidget*>(layerX_),          static_cast<QWidget*>(layerY_),
        static_cast<QWidget*>(layerW_),          static_cast<QWidget*>(layerH_),
        static_cast<QWidget*>(layerOpacity_),    static_cast<QWidget*>(layerRotation_),
        static_cast<QWidget*>(layerCropL_),      static_cast<QWidget*>(layerCropR_),
        static_cast<QWidget*>(layerCropT_),      static_cast<QWidget*>(layerCropB_),
        static_cast<QWidget*>(layerBlend_),      static_cast<QWidget*>(layerVisible_)};
    if (!layer) {
        layerLabel_->setText(QStringLiteral("No layer selected"));
        for (QWidget* w : widgets)
            if (w) w->setEnabled(false);
        return;
    }
    layerLabel_->setText(
        QStringLiteral("%1  —  source #%2").arg(QString::fromStdString(layer->name)).arg(layer->sourceId));
    setSilently(layerX_, static_cast<double>(layer->dest.x * stageW));
    setSilently(layerY_, static_cast<double>(layer->dest.y * stageH));
    setSilently(layerW_, static_cast<double>(layer->dest.w * stageW));
    setSilently(layerH_, static_cast<double>(layer->dest.h * stageH));
    setSilently(layerOpacity_, static_cast<double>(layer->opacity));
    setSilently(layerRotation_, static_cast<double>(layer->rotationDeg));
    setSilently(layerCropL_, static_cast<double>(layer->crop.left * 100.0f));
    setSilently(layerCropR_, static_cast<double>(layer->crop.right * 100.0f));
    setSilently(layerCropT_, static_cast<double>(layer->crop.top * 100.0f));
    setSilently(layerCropB_, static_cast<double>(layer->crop.bottom * 100.0f));
    if (layerBlend_) {
        const QSignalBlocker blendBlock(layerBlend_);
        layerBlend_->setCurrentIndex(layerBlend_->findData(static_cast<int>(layer->blend)));
    }
    setCheckedSilently(layerVisible_, layer->visible);
    for (QWidget* w : widgets)
        if (w) w->setEnabled(true);
}

void StageEditorWidget::switchStage(uint64_t stageId) {
    bool found = false;
    for (const StageDef& stage : project_.stages)
        if (stage.id == stageId) found = true;
    if (!found) return;
    project_.activeStageId = stageId;
    selectedLayerId_ = 0;
    if (const StageDef* stage = activeStage(project_)) {
        if (!stage->layers.empty()) selectedLayerId_ = stage->layers.front().id;
        if (canvasWidthSpin_) setSilently(canvasWidthSpin_, stage->canvasWidth);
        if (canvasHeightSpin_) setSilently(canvasHeightSpin_, stage->canvasHeight);
        canvasAspect_ = static_cast<double>(stage->canvasWidth) /
                        static_cast<double>(std::max(1, stage->canvasHeight));
        if (aspectCombo_) {
            const QSignalBlocker block(aspectCombo_);
            aspectCombo_->setEditText(canvasRatioLocked_ ? aspectLabel(canvasAspect_)
                                                         : QStringLiteral("Auto"));
        }
    }
    if (stageCanvas_) stageCanvas_->setSelectedLayer(selectedLayerId_);
    refreshStageCombo();
    refreshStageList();
    refreshLayerProperties();
    refreshProperties();
    refreshSummary();
}

void StageEditorWidget::showScreenPatchMenu(QListWidget* list, const QPoint& pos) {
    if (!list) return;
    QListWidgetItem* item = list->itemAt(pos);
    if (!item) return;
    const uint64_t screenId = item->data(Qt::UserRole).toULongLong();
    const uint64_t sliceId = item->data(Qt::UserRole + 1).toULongLong();
    if (screenId == 0 || sliceId != 0) return; // patch menu is for Screen rows only
    selectScreen(screenId);
    ScreenDef* screen = selectedScreen();
    if (!screen) return;

    QMenu menu(this);
    QAction* virtualAction = menu.addAction(QStringLiteral("Virtual Output"));
    virtualAction->setCheckable(true);
    virtualAction->setChecked(screen->outputType == ScreenOutputType::Virtual);
    QAction* spoutAction = menu.addAction(QStringLiteral("Spout"));
    spoutAction->setCheckable(true);
    spoutAction->setChecked(screen->outputType == ScreenOutputType::Spout);
    QAction* ndiAction = menu.addAction(QStringLiteral("NDI"));
    ndiAction->setCheckable(true);
    ndiAction->setChecked(screen->outputType == ScreenOutputType::Ndi);
    menu.addSeparator();
    const std::vector<DisplayDef> displays = enumerateQtDisplays();
    std::vector<QAction*> displayActions;
    displayActions.reserve(displays.size());
    for (const DisplayDef& display : displays) {
        const QString label =
            QStringLiteral("%1  (%2x%3)")
                .arg(QString::fromStdString(display.name))
                .arg(display.width)
                .arg(display.height);
        QAction* act = menu.addAction(label);
        act->setCheckable(true);
        act->setChecked(screen->outputType == ScreenOutputType::Display &&
                        screen->index == display.index);
        displayActions.push_back(act);
    }
    menu.addSeparator();
    QAction* refreshAction = menu.addAction(QStringLiteral("Refresh Displays"));
    QAction* chosen = menu.exec(list->viewport()->mapToGlobal(pos));
    if (!chosen) return;
    bool changed = false;
    if (chosen == refreshAction) {
        refreshDisplays();
        return;
    }
    const StageDef* patchStage = activeStage(project_);
    const RectF prevStageRect =
        patchStage ? screenStageRect(*screen, *patchStage) : RectF{0.0f, 0.0f, 1.0f, 1.0f};
    const float prevStageRot = screen->stageRotationDeg;
    if (chosen == virtualAction)
        changed = patchScreenVirtual(project_, screenId);
    else if (chosen == spoutAction)
        changed = patchScreenStream(project_, screenId, ScreenOutputType::Spout, screen->name);
    else if (chosen == ndiAction)
        changed = patchScreenStream(project_, screenId, ScreenOutputType::Ndi, screen->name);
    else {
        for (size_t i = 0; i < displayActions.size(); ++i) {
            if (chosen == displayActions[i]) {
                changed = patchScreenDisplay(project_, screenId, displays[i]);
                if (changed && patchStage) {
                    syncScreenSlicesToStageTransform(project_, screenId, prevStageRect,
                                                     prevStageRot);
                }
                break;
            }
        }
    }
    if (!changed) return;
    refreshSliceLists();
    refreshProperties();
    refreshSummary();
    if (inputCanvas_) inputCanvas_->update();
    updateOutputCanvases();
    pushGpuScene();
}

void StageEditorWidget::selectLayer(uint64_t layerId) {
    selectedLayerId_ = layerId;
    if (stageCanvas_) {
        stageCanvas_->setSelectedLayer(layerId);
        // Force an overlay refresh even when the canvas already held this id (e.g. after
        // project reload / list refresh) so the transform guide always appears.
        stageCanvas_->update();
    }
    refreshStageList();
    refreshLayerProperties();
}

void StageEditorWidget::refreshSliceLists() {
    if (!project_.displays.empty()) {
        bool screenOk = false;
        for (const ScreenDef& s : project_.displays)
            if (s.id == selectedScreenId_) screenOk = true;
        if (!screenOk) selectedScreenId_ = project_.displays.front().id;
    }
    bool sliceOk = false;
    for (const SliceDef& s : project_.slices)
        if (s.id == selectedSliceId_) sliceOk = true;
    if (!sliceOk) {
        selectedSliceId_ = 0;
        for (const SliceDef& s : project_.slices)
            if (s.screenId == selectedScreenId_) {
                selectedSliceId_ = s.id;
                break;
            }
    }

    auto fillList = [this](QListWidget* list, bool isInputList) {
        if (!list) return;
        const QSignalBlocker block(list);
        list->clear();
        for (const ScreenDef& screen : project_.displays) {
            auto* screenItem = new QListWidgetItem(
                QStringLiteral("Display: %1  [%2]  %3x%4%5")
                    .arg(QString::fromStdString(screen.name))
                    .arg(QString::fromLatin1(screenOutputLabel(screen.outputType)))
                    .arg(screen.width)
                    .arg(screen.height)
                    .arg(screen.enabled ? QString() : QStringLiteral(" (off)")));
            screenItem->setData(Qt::UserRole, static_cast<qulonglong>(screen.id));
            screenItem->setData(Qt::UserRole + 1, static_cast<qulonglong>(0));
            list->addItem(screenItem);
            if (isInputList && inputFocusScreen_ && screen.id == selectedScreenId_)
                list->setCurrentItem(screenItem);
            else if (!isInputList && selectedSliceId_ == 0 && screen.id == selectedScreenId_)
                list->setCurrentItem(screenItem);
            for (const SliceDef& slice : project_.slices) {
                if (slice.screenId != screen.id) continue;
                auto* sliceItem = new QListWidgetItem(
                    QStringLiteral("    Slice: %1%2")
                        .arg(QString::fromStdString(slice.name))
                        .arg(slice.enabled ? QString() : QStringLiteral(" (off)")));
                sliceItem->setData(Qt::UserRole, static_cast<qulonglong>(screen.id));
                sliceItem->setData(Qt::UserRole + 1, static_cast<qulonglong>(slice.id));
                list->addItem(sliceItem);
                if (isInputList) {
                    if (!inputFocusScreen_ && slice.id == selectedSliceId_)
                        list->setCurrentItem(sliceItem);
                } else if (slice.id == selectedSliceId_) {
                    list->setCurrentItem(sliceItem);
                }
            }
        }
    };
    fillList(inputList_, true);
    fillList(outputList_, false);

    if (screenCombo_) {
        const QSignalBlocker block(screenCombo_);
        screenCombo_->clear();
        for (const ScreenDef& screen : project_.displays) {
            screenCombo_->addItem(
                QStringLiteral("%1  [%2] %3x%4")
                    .arg(QString::fromStdString(screen.name))
                    .arg(QString::fromLatin1(screenOutputLabel(screen.outputType)))
                    .arg(screen.width)
                    .arg(screen.height),
                static_cast<qulonglong>(screen.id));
        }
        const int idx = screenCombo_->findData(static_cast<qulonglong>(selectedScreenId_));
        if (idx >= 0) screenCombo_->setCurrentIndex(idx);
    }
    if (outputCanvas_) {
        outputCanvas_->setCalibration(project_.showCalibration);
        outputCanvas_->setSelection(selectedScreenId_, selectedSliceId_);
        outputCanvas_->update();
    }
}

void StageEditorWidget::updateOutputCanvases() {
    if (outputCanvas_) outputCanvas_->update();
}

void StageEditorWidget::syncCanvasSelections() {
    if (inputCanvas_) inputCanvas_->setSelection(selectedScreenId_, selectedSliceId_);
    if (outputCanvas_) outputCanvas_->setSelection(selectedScreenId_, selectedSliceId_);
}

void StageEditorWidget::selectSlice(uint64_t sliceId) {
    inputFocusScreen_ = false;
    for (const SliceDef& slice : project_.slices) {
        if (slice.id != sliceId) continue;
        selectedSliceId_ = sliceId;
        selectedScreenId_ = slice.screenId;
        break;
    }
    if (inputCanvas_) {
        inputCanvas_->setInputFocusScreen(false);
        inputCanvas_->setSelection(selectedScreenId_, selectedSliceId_);
        inputCanvas_->update();
    }
    syncCanvasSelections();
    updateOutputCanvases();
    refreshSliceLists();
    refreshProperties();
}

void StageEditorWidget::selectScreen(uint64_t screenId) {
    inputFocusScreen_ = true;
    selectedScreenId_ = screenId;
    bool found = false;
    for (const SliceDef& slice : project_.slices)
        if (slice.id == selectedSliceId_ && slice.screenId == screenId) found = true;
    if (!found) {
        selectedSliceId_ = 0;
        for (const SliceDef& slice : project_.slices)
            if (slice.screenId == screenId) {
                selectedSliceId_ = slice.id;
                break;
            }
    }
    if (inputCanvas_) {
        inputCanvas_->setInputFocusScreen(true);
        inputCanvas_->setSelection(selectedScreenId_, selectedSliceId_);
        inputCanvas_->update();
    }
    syncCanvasSelections();
    updateOutputCanvases();
    refreshSliceLists();
    refreshProperties();
}

void StageEditorWidget::refreshInputLayerCombo() {
    if (!inStageLayer_) return;
    const QSignalBlocker block(inStageLayer_);
    inStageLayer_->clear();
    const SliceDef* slice = selectedSlice();
    const uint64_t wanted = slice ? slice->input.stageLayerId : 0;
    if (const StageDef* stage = activeStage(project_)) {
        for (const LayerDef& layer : stage->layers) {
            inStageLayer_->addItem(
                QStringLiteral("%1  [#%2]").arg(QString::fromStdString(layer.name)).arg(layer.id),
                static_cast<qulonglong>(layer.id));
        }
    }
    int idx = inStageLayer_->findData(static_cast<qulonglong>(wanted));
    if (idx < 0 && wanted != 0) {
        // Reference may point to a layer of another Stage; keep it visible instead of
        // silently switching to a different layer when the combo is refreshed.
        inStageLayer_->addItem(QStringLiteral("Layer #%1 (other/missing Stage)").arg(wanted),
                               static_cast<qulonglong>(wanted));
        idx = inStageLayer_->count() - 1;
    }
    if (idx >= 0) inStageLayer_->setCurrentIndex(idx);
    const bool enabled = slice && slice->input.useStageLayer;
    inStageLayer_->setEnabled(enabled);
    if (slice && slice->input.useStageLayer && wanted == 0 && inStageLayer_->count() > 0)
        inStageLayer_->setEnabled(true);
}

void StageEditorWidget::refreshProperties() {
    SliceDef* slice = selectedSlice();
    ScreenDef* screen = selectedScreen();
    const StageDef* stage = activeStage(project_);

    // Input tab — Switch right-hand inspector between Selected Display and Selected Slice
    if (inputInspectorStack_) {
        inputInspectorStack_->setCurrentIndex(inputFocusScreen_ ? 0 : 1);
    }

    // Input tab — Edge Blending suggestion banner whenever 2+ Displays overlap on Stage
    if (inOverlapBox_ && inOverlapLabel_ && inApplyOverlapBlendBtn_) {
        const auto overlaps = detectDisplayOverlaps(project_);
        if (overlaps.empty()) {
            inOverlapBox_->setVisible(false);
        } else {
            auto findName = [&](uint64_t id) {
                for (const ScreenDef& s : project_.displays)
                    if (s.id == id) return QString::fromStdString(s.name);
                return QStringLiteral("Display");
            };
            QStringList lines;
            bool anyUnblendedPartial = false;
            for (const DisplayOverlapInfo& ov : overlaps) {
                const QString a = findName(ov.screenA);
                const QString b = findName(ov.screenB);
                if (ov.fullStack) {
                    lines << QStringLiteral("• %1 & %2 menumpuk penuh — geser posisi display "
                                            "agar berdampingan untuk Edge Blend.")
                                 .arg(a, b);
                } else {
                    const int px = static_cast<int>(std::lround(
                        ov.horizontal ? ov.overlapWidthPx : ov.overlapHeightPx));
                    const double pct =
                        static_cast<double>(std::max(ov.recommendedFractionA,
                                                     ov.recommendedFractionB)) *
                        100.0;
                    if (ov.blendConfigured) {
                        lines << QStringLiteral("✓ %1 ↔ %2: overlap %3 px (%4%) — Edge Blend aktif.")
                                     .arg(a, b)
                                     .arg(px)
                                     .arg(pct, 0, 'f', 1);
                    } else {
                        anyUnblendedPartial = true;
                        lines << QStringLiteral("⚠ %1 ↔ %2: overlap %3 px (%4%) — disarankan "
                                                "mengaktifkan Edge Blending.")
                                     .arg(a, b)
                                     .arg(px)
                                     .arg(pct, 0, 'f', 1);
                    }
                }
            }
            inOverlapLabel_->setText(lines.join(QLatin1Char('\n')));
            inApplyOverlapBlendBtn_->setVisible(anyUnblendedPartial);
            inOverlapBox_->setVisible(true);
        }
    }

    // Input tab — Selected Display page
    if (inDisplayTitleLabel_) {
        const bool hasScreen = screen != nullptr;
        inDisplayTitleLabel_->setText(
            hasScreen ? QStringLiteral("Display: %1  [#%2]")
                            .arg(QString::fromStdString(screen->name))
                            .arg(screen->id)
                      : QStringLiteral("No display selected"));
        if (inDisplayName_) {
            const QSignalBlocker block(inDisplayName_);
            inDisplayName_->setText(hasScreen ? QString::fromStdString(screen->name) : QString());
            inDisplayName_->setEnabled(hasScreen);
        }
        setCheckedSilently(inDisplayEnabled_, hasScreen ? screen->enabled : false);
        if (inDisplayEnabled_) inDisplayEnabled_->setEnabled(hasScreen);
        if (inDisplayDeviceLabel_) {
            if (!hasScreen) {
                inDisplayDeviceLabel_->setText(QStringLiteral("-"));
            } else {
                const QString dev = screen->outputName.empty()
                                        ? QString::fromStdString(screen->name)
                                        : QString::fromStdString(screen->outputName);
                inDisplayDeviceLabel_->setText(
                    QStringLiteral("%1 (%2)\nKlik kanan di list untuk Patch Device")
                        .arg(QString::fromLatin1(screenOutputLabel(screen->outputType)), dev));
            }
        }
        const int natW = hasScreen ? screen->width : d::kScreenWidth;
        const int natH = hasScreen ? screen->height : d::kScreenHeight;
        const bool editableRes = hasScreen && screen->outputType != ScreenOutputType::Display;
        setSilently(inDisplayNativeW_, natW);
        setSilently(inDisplayNativeH_, natH);
        if (inDisplayNativeW_) inDisplayNativeW_->setEnabled(editableRes);
        if (inDisplayNativeH_) inDisplayNativeH_->setEnabled(editableRes);

        const int stW = stage ? std::max(1, stage->canvasWidth) : d::kCanvasWidth;
        const int stH = stage ? std::max(1, stage->canvasHeight) : d::kCanvasHeight;
        if (inDisplayVsStageLabel_) {
            if (!hasScreen) {
                inDisplayVsStageLabel_->setText(QStringLiteral("-"));
            } else {
                const double pctW = (static_cast<double>(natW) * screen->stageScaleX * 100.0) / stW;
                const double pctH = (static_cast<double>(natH) * screen->stageScaleY * 100.0) / stH;
                const QString cmp = (natW > stW || natH > stH)
                                        ? QStringLiteral("Display > Stage")
                                        : ((natW < stW || natH < stH)
                                               ? QStringLiteral("Display < Stage")
                                               : QStringLiteral("Display = Stage"));
                inDisplayVsStageLabel_->setText(
                    QStringLiteral("%1 (%2% x %3% dari Stage %4x%5)")
                        .arg(cmp)
                        .arg(pctW, 0, 'f', 1)
                        .arg(pctH, 0, 'f', 1)
                        .arg(stW)
                        .arg(stH));
            }
        }
        setSilently(inDisplayStageX_, hasScreen ? static_cast<double>(screen->stageX) : 0.0);
        setSilently(inDisplayStageY_, hasScreen ? static_cast<double>(screen->stageY) : 0.0);
        setSilently(inDisplayStageW_,
                    hasScreen ? static_cast<double>(natW * screen->stageScaleX) : 0.0);
        setSilently(inDisplayStageH_,
                    hasScreen ? static_cast<double>(natH * screen->stageScaleY) : 0.0);
        setSilently(inDisplayScaleX_, hasScreen ? static_cast<double>(screen->stageScaleX) : 1.0);
        setSilently(inDisplayScaleY_, hasScreen ? static_cast<double>(screen->stageScaleY) : 1.0);
        setSilently(inDisplayRotation_,
                    hasScreen ? static_cast<double>(screen->stageRotationDeg) : 0.0);
        for (QWidget* w :
             {static_cast<QWidget*>(inDisplayStageX_), static_cast<QWidget*>(inDisplayStageY_),
              static_cast<QWidget*>(inDisplayStageW_), static_cast<QWidget*>(inDisplayStageH_),
              static_cast<QWidget*>(inDisplayScaleX_), static_cast<QWidget*>(inDisplayScaleY_),
              static_cast<QWidget*>(inDisplayRotation_)}) {
            if (w) w->setEnabled(hasScreen);
        }
        if (inDisplaySlicesLabel_) {
            int sliceCount = 0;
            if (hasScreen) {
                for (const SliceDef& s : project_.slices)
                    if (s.screenId == screen->id) ++sliceCount;
            }
            const int pt = inputCanvas_ ? inputCanvas_->selectedPointIndex() : -1;
            const QString ptHint =
                pt >= 0 ? QStringLiteral("Titik aktif: #%1 (Arrow=1px, Shift=10px, Alt=0.25px)")
                              .arg(pt + 1)
                        : QStringLiteral("Drag / Arrow di kanvas untuk geser Display "
                                         "(Tab = pilih titik)");
            inDisplaySlicesLabel_->setText(
                QStringLiteral("Slices: %1  |  %2").arg(sliceCount).arg(ptHint));
        }
    }

    // Input tab — Selected Slice page
    if (inputSliceLabel_) {
        inputSliceLabel_->setText(slice ? QStringLiteral("Slice: %1")
                                              .arg(QString::fromStdString(slice->name))
                                        : QStringLiteral("No slice selected"));
        const InputSelection in = slice ? slice->input : InputSelection{};
        if (inSelectedPointLabel_) {
            const int pt = inputCanvas_ ? inputCanvas_->selectedPointIndex() : -1;
            if (!slice) {
                inSelectedPointLabel_->setText(QString());
            } else if (in.mode == RegionMode::Polygon && in.polygon.size() >= 3) {
                if (pt >= 0 && static_cast<size_t>(pt) < in.polygon.size()) {
                    const Point2f p = in.polygon[static_cast<size_t>(pt)];
                    inSelectedPointLabel_->setText(
                        QStringLiteral("Titik aktif: Vertex P%1 (%2, %3)\n"
                                       "Arrow=1px • Shift+Arrow=10px • Tab=ganti titik • Esc=lepas")
                            .arg(pt + 1)
                            .arg(p.x, 0, 'f', 3)
                            .arg(p.y, 0, 'f', 3));
                } else {
                    inSelectedPointLabel_->setText(
                        QStringLiteral("Seluruh Polygon aktif — klik titik P1..P%1 atau tekan Tab "
                                       "untuk menggeser per titik dengan Arrow.")
                            .arg(in.polygon.size()));
                }
            } else {
                static const char* kRectNames[9] = {"Corner TL", "Corner TR", "Corner BR",
                                                    "Corner BL", "Edge Top",  "Edge Right",
                                                    "Edge Bottom", "Edge Left", "Rotation"};
                if (pt >= 0 && pt <= 8) {
                    inSelectedPointLabel_->setText(
                        QStringLiteral("Titik aktif: %1 (#%2)\n"
                                       "Arrow=1px • Shift+Arrow=10px • Tab=ganti titik • Esc=lepas")
                            .arg(QLatin1String(kRectNames[pt]))
                            .arg(pt + 1));
                } else {
                    inSelectedPointLabel_->setText(
                        QStringLiteral("Seluruh Rect aktif — klik titik sudut/sisi atau tekan Tab "
                                       "untuk kontrol dengan Arrow."));
                }
            }
        }
        if (inMode_) {
            const QSignalBlocker blockMode(inMode_);
            const int modeIdx = inMode_->findData(static_cast<int>(in.mode));
            if (modeIdx >= 0) inMode_->setCurrentIndex(modeIdx);
        }
        setSilently(inX_, static_cast<double>(in.region.x));
        setSilently(inY_, static_cast<double>(in.region.y));
        setSilently(inW_, static_cast<double>(in.region.w));
        setSilently(inH_, static_cast<double>(in.region.h));
        setSilently(inRotation_, static_cast<double>(in.rotationDeg));
        setCheckedSilently(inBypass_, in.bypass);
        setCheckedSilently(inSolo_, in.solo);
        setCheckedSilently(inUseStageLayer_, in.useStageLayer);
        setCheckedSilently(inMaskBezier_, in.mask.bezier);
        setCheckedSilently(inMaskInvert_, in.mask.invert);
        refreshInputLayerCombo();
        const bool enabled = slice != nullptr;
        for (QWidget* w : {static_cast<QWidget*>(inMode_), static_cast<QWidget*>(inX_),
                           static_cast<QWidget*>(inY_), static_cast<QWidget*>(inW_),
                           static_cast<QWidget*>(inH_), static_cast<QWidget*>(inRotation_),
                           static_cast<QWidget*>(inBypass_), static_cast<QWidget*>(inSolo_),
                           static_cast<QWidget*>(inUseStageLayer_)})
            if (w) w->setEnabled(enabled);
        if (inStageLayer_) inStageLayer_->setEnabled(enabled && in.useStageLayer);
        // Polygon vertices are edited directly on the canvas; the rect X/Y/W/H and
        // rotation controls only apply in Rect mode.
        const bool rectControls = enabled && in.mode == RegionMode::Rect;
        for (QWidget* w : {static_cast<QWidget*>(inX_), static_cast<QWidget*>(inY_),
                           static_cast<QWidget*>(inW_), static_cast<QWidget*>(inH_),
                           static_cast<QWidget*>(inRotation_)})
            if (w) w->setEnabled(rectControls);
    }

    // Output tab screen properties
    if (screenCombo_) {
        const QSignalBlocker block(screenCombo_);
        const int idx = screenCombo_->findData(static_cast<qulonglong>(selectedScreenId_));
        if (idx >= 0) screenCombo_->setCurrentIndex(idx);
    }
    if (screen) {
        const QSignalBlocker blockType(screenOutputType_);
        screenOutputType_->setCurrentIndex(
            screenOutputType_->findData(static_cast<int>(screen->outputType)));
        const auto diagIt = screenDiagnostics_.find(screen->id);
        const TestPatternMode diagMode =
            diagIt == screenDiagnostics_.end() ? TestPatternMode::None : diagIt->second.mode;
        const bool diagInfo =
            diagIt == screenDiagnostics_.end() ? false : diagIt->second.renderInfo;
        if (screenTestMode_) {
            const QSignalBlocker modeBlock(screenTestMode_);
            const int idx = screenTestMode_->findData(static_cast<int>(diagMode));
            if (idx >= 0) screenTestMode_->setCurrentIndex(idx);
        }
        setCheckedSilently(renderInfoCheck_, diagInfo);
        if (screenOutputName_) {
            const QSignalBlocker blockName(screenOutputName_);
            screenOutputName_->setText(QString::fromStdString(screen->outputName));
        }
        setSilently(screenWidth_, screen->width);
        setSilently(screenHeight_, screen->height);
        setCheckedSilently(screenEnabled_, screen->enabled);
        setSilently(screenOpacity_, static_cast<double>(screen->adjustments.opacity));
        setSilently(screenBrightness_, static_cast<double>(screen->adjustments.brightness));
        setSilently(screenContrast_, static_cast<double>(screen->adjustments.contrast));
        setSilently(screenR_, static_cast<double>(screen->adjustments.r));
        setSilently(screenG_, static_cast<double>(screen->adjustments.g));
        setSilently(screenB_, static_cast<double>(screen->adjustments.b));
        setSilently(screenDelay_, screen->delayMs);
    }

    // Output tab slice properties
    if (outputSliceLabel_) {
        outputSliceLabel_->setText(slice ? QStringLiteral("Slice: %1")
                                               .arg(QString::fromStdString(slice->name))
                                         : QStringLiteral("No slice selected"));
        const OutputTransform out = slice ? slice->output : OutputTransform{};
        setSilently(outX_, static_cast<double>(out.x));
        setSilently(outY_, static_cast<double>(out.y));
        setSilently(outScaleX_, static_cast<double>(out.scaleX));
        setSilently(outScaleY_, static_cast<double>(out.scaleY));
        setSilently(outRotation_, static_cast<double>(out.rotationDeg));
        setCheckedSilently(outFlipH_, out.flipH);
        setCheckedSilently(outFlipV_, out.flipV);
        setCheckedSilently(outBlackBg_, out.blackBg);
        setCheckedSilently(outIsKey_, out.isKey);
        setSilently(outColorBrightness_, static_cast<double>(out.color.brightness));
        setSilently(outColorContrast_, static_cast<double>(out.color.contrast));
        setSilently(outColorR_, static_cast<double>(out.color.r));
        setSilently(outColorG_, static_cast<double>(out.color.g));
        setSilently(outColorB_, static_cast<double>(out.color.b));
        setSilently(blendLeft_, static_cast<double>(out.blend.left));
        setSilently(blendRight_, static_cast<double>(out.blend.right));
        setSilently(blendTop_, static_cast<double>(out.blend.top));
        setSilently(blendBottom_, static_cast<double>(out.blend.bottom));
        setSilently(blendGamma_, static_cast<double>(out.blend.gamma));
        setSilently(blendPower_, static_cast<double>(out.blend.power));
        setSilently(blendLuminance_, static_cast<double>(out.blend.luminance));
        setCheckedSilently(blendAuto_, out.blend.autoOverlap);
        setSilently(meshCols_, out.mesh.cols);
        setSilently(meshRows_, out.mesh.rows);
        setCheckedSilently(meshBezier_, out.mesh.bezier);
        const MaskDef lastMask = out.masks.empty() ? MaskDef{} : out.masks.back();
        setCheckedSilently(outMaskBezier_, lastMask.bezier);
        setCheckedSilently(outMaskInvert_, lastMask.invert);
        const bool enabled = slice != nullptr;
        const bool manualBlendWidths = enabled && !out.blend.autoOverlap;
        for (QWidget* w : {static_cast<QWidget*>(outX_), static_cast<QWidget*>(outY_),
                           static_cast<QWidget*>(outScaleX_), static_cast<QWidget*>(outScaleY_),
                           static_cast<QWidget*>(outRotation_), static_cast<QWidget*>(outFlipH_),
                           static_cast<QWidget*>(outFlipV_), static_cast<QWidget*>(outBlackBg_),
                           static_cast<QWidget*>(outIsKey_),
                           static_cast<QWidget*>(outColorBrightness_),
                           static_cast<QWidget*>(outColorContrast_),
                           static_cast<QWidget*>(outColorR_), static_cast<QWidget*>(outColorG_),
                           static_cast<QWidget*>(outColorB_),
                           static_cast<QWidget*>(blendGamma_), static_cast<QWidget*>(blendPower_),
                           static_cast<QWidget*>(blendLuminance_),
                           static_cast<QWidget*>(blendAuto_),
                           static_cast<QWidget*>(meshCols_), static_cast<QWidget*>(meshRows_),
                           static_cast<QWidget*>(meshBezier_)})
            if (w) w->setEnabled(enabled);
        for (QWidget* w : {static_cast<QWidget*>(blendLeft_), static_cast<QWidget*>(blendRight_),
                           static_cast<QWidget*>(blendTop_), static_cast<QWidget*>(blendBottom_)})
            if (w) w->setEnabled(manualBlendWidths);
    }
}

void StageEditorWidget::refreshSummary() {
    if (!summaryLabel_) return;
    const CompositeStats stats = gpuActive_ && gpu_ ? gpu_->stats() : compositor_.lastStats();
    const StageDef* stage = activeStage(project_);
    const QString stageName =
        stage ? QString::fromStdString(stage->name) : QStringLiteral("Stage");
    const QString summaryText =
        QStringLiteral("Stage [%1] %2x%3 | layers %4  instances %5  unique sources %6  "
                       "frameCopies %7 | screens %8  slices %9 | %10")
            .arg(stageName)
            .arg(stage ? stage->canvasWidth : 0)
            .arg(stage ? stage->canvasHeight : 0)
            .arg(stats.layersDrawn)
            .arg(stats.instances)
            .arg(stats.uniqueSources)
            .arg(stats.frameCopies)
            .arg(project_.displays.size())
            .arg(project_.slices.size())
            .arg(project_.useTestCard
                     ? QStringLiteral("TEST CARD (DUMMY)")
                     : (project_.useRonaDefault
                            ? (ronaDefaultFrame_.valid() ? QStringLiteral("RONA (LIVE)")
                                                         : QStringLiteral("RONA (WAITING)"))
                            : QStringLiteral("sources/layers")));
    summaryLabel_->setText((gpuActive_ ? QStringLiteral("[GPU] ") : QStringLiteral("[CPU] ")) +
                           summaryText);
}

StageDef* StageEditorWidget::activeStagePtr() { return activeStage(project_); }

TestPatternMode StageEditorWidget::screenRuntimeMode(uint64_t screenId) const {
    const auto it = screenDiagnostics_.find(screenId);
    return it == screenDiagnostics_.end() ? TestPatternMode::None : it->second.mode;
}

bool StageEditorWidget::screenRuntimeRenderInfo(uint64_t screenId) const {
    const auto it = screenDiagnostics_.find(screenId);
    return it != screenDiagnostics_.end() && it->second.renderInfo;
}

LayerDef* StageEditorWidget::selectedLayer() {
    StageDef* stage = activeStage(project_);
    if (!stage) return nullptr;
    for (LayerDef& layer : stage->layers)
        if (layer.id == selectedLayerId_) return &layer;
    return nullptr;
}

SliceDef* StageEditorWidget::selectedSlice() {
    for (SliceDef& slice : project_.slices)
        if (slice.id == selectedSliceId_) return &slice;
    return nullptr;
}

ScreenDef* StageEditorWidget::selectedScreen() {
    for (ScreenDef& screen : project_.displays)
        if (screen.id == selectedScreenId_) return &screen;
    return nullptr;
}

void StageEditorWidget::tick() {
    ++tickCount_;
    if (demoPattern_ && demoWriter_) {
        Image frame;
        frame.allocate(320, 180);
        ++demoFrame_;
        for (int y = 0; y < 180; ++y) {
            for (int x = 0; x < 320; ++x) {
                uint8_t* px = &frame.rgba[(static_cast<size_t>(y) * 320 + x) * 4];
                const bool bar = ((x + static_cast<int>(demoFrame_ * 4)) / 20) % 2 == 0;
                px[0] = bar ? 235 : 35;
                px[1] = static_cast<uint8_t>((x * 255) / 319);
                px[2] = static_cast<uint8_t>((y * 255) / 179);
                px[3] = 255;
            }
        }
        demoWriter_->publish(frame);
    }
    const uint64_t nowMs = SourceRuntime::epochNowMs();
    const uint64_t frameMs = monotonicNowMs();
    previewFrameTimesMs_.push_back(frameMs);
    while (previewFrameTimesMs_.size() > 90 ||
           (!previewFrameTimesMs_.empty() && frameMs > previewFrameTimesMs_.front() &&
            frameMs - previewFrameTimesMs_.front() > 1000))
        previewFrameTimesMs_.pop_front();
    if (previewFrameTimesMs_.size() >= 2 &&
        previewFrameTimesMs_.back() > previewFrameTimesMs_.front()) {
        previewFps_ = static_cast<double>(previewFrameTimesMs_.size() - 1) * 1000.0 /
                      static_cast<double>(previewFrameTimesMs_.back() -
                                          previewFrameTimesMs_.front());
    } else {
        previewFps_ = 0.0;
    }
    // Default Rona input: poll RONA Output IPC independently from the explicit source list.
    if (project_.useRonaDefault && ronaDefaultReader_) {
        if (!ronaDefaultReader_->isOpen())
            ronaDefaultReader_->open(defaultRonaOutputChannel());
        if (ronaDefaultReader_->isOpen()) {
            Image fresh;
            uint64_t sequence = 0;
            uint64_t stamp = 0;
            if (ronaDefaultReader_->poll(fresh, sequence, stamp)) {
                ronaDefaultFrame_ = std::move(fresh);
                ronaDefaultSequence_ = sequence;
                ++ronaDefaultRevision_;
            }
        }
    }
    for (auto& [sourceId, receiver] : spoutReceivers_) {
        if (!receiver) continue;
        Image frame;
        if (receiver->receive(frame))
            runtime_.ingestFrame(sourceId, std::move(frame), nowMs);
    }
    for (auto& [sourceId, receiver] : ndiReceivers_) {
        if (!receiver) continue;
        Image frame;
        if (receiver->receive(frame))
            runtime_.ingestFrame(sourceId, std::move(frame), nowMs);
    }
    for (auto& [sourceId, receiver] : mediaReceivers_) {
        if (!receiver) continue;
        Image frame;
        if (receiver->receive(frame, nowMs)) {
            runtime_.ingestFrame(sourceId, std::move(frame), nowMs);
        } else if (receiver->active()) {
            runtime_.touchSource(sourceId, nowMs);
        }
    }
    for (auto& [sourceId, receiver] : webReceivers_) {
        if (!receiver) continue;
        Image frame;
        if (receiver->receive(frame, nowMs)) {
            runtime_.ingestFrame(sourceId, std::move(frame), nowMs);
        } else if (receiver->active()) {
            runtime_.touchSource(sourceId, nowMs);
        }
    }
    runtime_.poll();

    if (gpuActive_) {
        pushGpuScene();
        const StageDef* gpuStage = activeStage(project_);
        const int stageAspectW = gpuStage ? gpuStage->canvasWidth : d::kCanvasWidth;
        const int stageAspectH = gpuStage ? gpuStage->canvasHeight : d::kCanvasHeight;
        if (stageCanvas_) {
            stageCanvas_->setAspect(stageAspectW, stageAspectH);
            stageCanvas_->setSelectedLayer(selectedLayerId_);
        }
        if (inputCanvas_) {
            inputCanvas_->setAspect(stageAspectW, stageAspectH);
            inputCanvas_->setSelection(selectedScreenId_, selectedSliceId_);
        }
        if (outputCanvas_) {
            outputCanvas_->setSelection(selectedScreenId_, selectedSliceId_);
            const ScreenDef* gpuScreen = nullptr;
            for (const ScreenDef& s : project_.displays)
                if (s.id == selectedScreenId_) {
                    gpuScreen = &s;
                    break;
                }
            if (!gpuScreen) {
                outputCanvas_->setRenderInfo(false, QString());
            } else {
                const TestPatternMode previewMode = screenRuntimeMode(selectedScreenId_);
                const bool infoOn = screenRuntimeRenderInfo(selectedScreenId_);
                const QString infoText =
                    infoOn ? QStringLiteral("%1  [%2x%3]\nMode: %4\nDraw FPS: %5")
                                 .arg(QString::fromStdString(gpuScreen->name))
                                 .arg(gpuScreen->width)
                                 .arg(gpuScreen->height)
                                 .arg(QString::fromLatin1(testPatternModeLabel(previewMode)))
                                 .arg(previewFps_, 0, 'f', 1)
                           : QString();
                outputCanvas_->setRenderInfo(infoOn, infoText);
            }
        }
        syncGpuOverlays();
        const uint64_t monoNow = monotonicNowMs();
        const bool refreshInfo = monoNow - gpuInfoLastMs_ >= 500;
        if (refreshInfo) gpuInfoLastMs_ = monoNow;
        updateGpuOutputWindows();
        if (refreshInfo) {
            for (auto& [id, window] : outputs_)
                if (window && window->isVisible() && screenRuntimeRenderInfo(id))
                    window->update();
        }
    } else {
        // CPU fallback (RONA_STAGE_GPU=0, build without libobs, or runtime start failure).
        StageProject previewProject = project_;
        scaleStageProject(previewProject, d::kPreviewStageMaxDim);
        const StageDef* previewStage = activeStage(previewProject);
        Image previewTestCard;
        const Image* previewBase = nullptr;
        if (project_.useTestCard) {
            previewTestCard = makeTestCard(
                previewStage ? previewStage->canvasWidth : d::kPreviewStageMaxDim,
                previewStage ? previewStage->canvasHeight : d::kPreviewStageMaxDim * 9 / 16);
            previewBase = &previewTestCard;
        } else if (project_.useRonaDefault && ronaDefaultFrame_.valid()) {
            previewBase = &ronaDefaultFrame_;
        }
        stagePreview_ = compositor_.renderStage(previewProject, runtime_, previewBase);
        const StageDef* realStage = activeStage(project_);
        const int stageAspectW = realStage ? realStage->canvasWidth : d::kCanvasWidth;
        const int stageAspectH = realStage ? realStage->canvasHeight : d::kCanvasHeight;
        if (stageCanvas_) {
            stageCanvas_->setAspect(stageAspectW, stageAspectH);
            stageCanvas_->setImages(&stagePreview_, nullptr);
            stageCanvas_->setSelectedLayer(selectedLayerId_);
        }
        if (inputCanvas_) {
            inputCanvas_->setAspect(stageAspectW, stageAspectH);
            inputCanvas_->setImages(&stagePreview_, nullptr);
            inputCanvas_->setSelection(selectedScreenId_, selectedSliceId_);
        }
        std::map<uint64_t, Image> previewLayerRasters;
        for (const SliceDef& slice : project_.slices) {
            if (!slice.input.useStageLayer || slice.input.stageLayerId == 0) continue;
            if (previewLayerRasters.count(slice.input.stageLayerId)) continue;
            previewLayerRasters[slice.input.stageLayerId] =
                compositor_.renderStageLayer(previewProject, runtime_, slice.input.stageLayerId);
        }
        // Render every Screen preview; the single Output canvas draws them as shapes.
        for (const ScreenDef& screen : project_.displays) {
            const ScreenDef previewScreen = scaledScreen(screen, d::kPreviewScreenMaxDim);
            const TestPatternMode previewMode = screenRuntimeMode(screen.id);
            // CPU preview keeps the raster clean; calibration guides are painted by
            // paintContent() as the Qt overlay (same as the GPU preview path).
            Image& screenPreview = screenPreviews_[screen.id];
            screenPreview = compositor_.renderScreen(
                previewProject, stagePreview_, previewScreen, false,
                previewLayerRasters.empty() ? nullptr : &previewLayerRasters, previewMode);
        }
        for (auto it = screenPreviews_.begin(); it != screenPreviews_.end();) {
            bool live = false;
            for (const ScreenDef& s : project_.displays)
                if (s.id == it->first) { live = true; break; }
            if (!live)
                it = screenPreviews_.erase(it);
            else
                ++it;
        }
        if (outputCanvas_) {
            outputCanvas_->setOutputPreviews(&screenPreviews_);
            outputCanvas_->setSelection(selectedScreenId_, selectedSliceId_);
            const ScreenDef* infoScreen = selectedScreen();
            const bool infoOn = infoScreen && screenRuntimeRenderInfo(infoScreen->id);
            const TestPatternMode infoMode =
                infoScreen ? screenRuntimeMode(infoScreen->id) : TestPatternMode::None;
            const QString infoText =
                infoOn && infoScreen
                    ? QStringLiteral("%1  [%2x%3]\nMode: %4\nDraw FPS: %5")
                          .arg(QString::fromStdString(infoScreen->name))
                          .arg(infoScreen->width)
                          .arg(infoScreen->height)
                          .arg(QString::fromLatin1(testPatternModeLabel(infoMode)))
                          .arg(previewFps_, 0, 'f', 1)
                    : QString();
            outputCanvas_->setRenderInfo(infoOn, infoText);
        }
        if (!outputs_.empty() &&
            tickCount_ % static_cast<uint64_t>(d::kOutputThrottleTicks) == 0)
            updateCpuOutputWindows();
    }

    if (nowMs - lastListUpdateMs_ >= static_cast<uint64_t>(d::kStatusRefreshMs)) {
        lastListUpdateMs_ = nowMs;
        refreshStageList();
        refreshSummary();
    }
}

uint64_t StageEditorWidget::gpuProjectFingerprint() const {
    uint64_t h = 1469598103934665603ull;
    auto mix = [&h](const void* data, size_t size) {
        const auto* p = static_cast<const uint8_t*>(data);
        for (size_t k = 0; k < size; ++k) {
            h ^= p[k];
            h *= 1099511628211ull;
        }
    };
    auto f = [&](float v) { mix(&v, sizeof(v)); };
    auto i = [&](int64_t v) { mix(&v, sizeof(v)); };
    auto u = [&](uint64_t v) { mix(&v, sizeof(v)); };
    u(selectedScreenId_);
    u(selectedSliceId_);
    u(selectedLayerId_);
    i(inputFocusScreen_ ? 1 : 0);
    i(inputCanvas_ ? inputCanvas_->selectedPointIndex() : -1);
    if (inputCanvas_) {
        f(static_cast<float>(inputCanvas_->viewZoom()));
        f(static_cast<float>(inputCanvas_->viewPan().x()));
        f(static_cast<float>(inputCanvas_->viewPan().y()));
    }
    if (stageCanvas_) {
        f(static_cast<float>(stageCanvas_->viewZoom()));
        f(static_cast<float>(stageCanvas_->viewPan().x()));
        f(static_cast<float>(stageCanvas_->viewPan().y()));
    }
    if (outputCanvas_) {
        i(outputCanvas_->selectedPointIndex());
        f(static_cast<float>(outputCanvas_->viewZoom()));
        f(static_cast<float>(outputCanvas_->viewPan().x()));
        f(static_cast<float>(outputCanvas_->viewPan().y()));
    }
    i(project_.showCalibration ? 1 : 0);
    u(project_.activeStageId);
    const StageDef* stage = activeStage(project_);
    if (stage) {
        u(stage->id);
        i(stage->canvasWidth);
        i(stage->canvasHeight);
        for (const LayerDef& l : stage->layers) {
            u(l.id);
            i(l.zOrder);
            f(l.dest.x);
            f(l.dest.y);
            f(l.dest.w);
            f(l.dest.h);
            f(l.rotationDeg);
            f(l.crop.left);
            f(l.crop.right);
            f(l.crop.top);
            f(l.crop.bottom);
            i(l.visible ? 1 : 0);
            i(l.flipH ? 1 : 0);
            i(l.flipV ? 1 : 0);
        }
    }
    for (const SliceDef& s : project_.slices) {
        u(s.id);
        u(s.screenId);
        i(s.enabled ? 1 : 0);
        i(static_cast<int>(s.input.mode));
        f(s.input.region.x);
        f(s.input.region.y);
        f(s.input.region.w);
        f(s.input.region.h);
        f(s.input.rotationDeg);
        i(static_cast<int64_t>(s.input.polygon.size()));
        for (const Point2f& p : s.input.polygon) {
            f(p.x);
            f(p.y);
        }
        f(s.output.x);
        f(s.output.y);
        f(s.output.scaleX);
        f(s.output.scaleY);
        f(s.output.rotationDeg);
        for (const Point2f& p : s.output.perspective) {
            f(p.x);
            f(p.y);
        }
        // Mesh nodes are drawn in the Output tab overlay; include them so editing a mesh
        // (JSON load, spin/reset, etc.) refreshes the GPU overlay even when nothing dragged.
        i(s.output.mesh.cols);
        i(s.output.mesh.rows);
        i(s.output.mesh.bezier ? 1 : 0);
        for (const Point2f& p : s.output.mesh.offsets) {
            f(p.x);
            f(p.y);
        }
        i(s.output.blend.autoOverlap ? 1 : 0);
        f(s.output.blend.left);
        f(s.output.blend.right);
        f(s.output.blend.top);
        f(s.output.blend.bottom);
    }
    for (const ScreenDef& sc : project_.displays) {
        u(sc.id);
        i(sc.width);
        i(sc.height);
        i(sc.enabled ? 1 : 0);
        f(sc.stageX);
        f(sc.stageY);
        f(sc.stageScaleX);
        f(sc.stageScaleY);
        f(sc.stageRotationDeg);
    }
    return h;
}

void StageEditorWidget::syncGpuOverlays(bool force) {
    if (!gpuActive_) return;
    const uint64_t fp = gpuProjectFingerprint();
    if (!force && fp == gpuOverlayFingerprint_) return;
    gpuOverlayFingerprint_ = fp;
    if (stageCanvas_) stageCanvas_->rebuildGpuOverlay();
    if (inputCanvas_) inputCanvas_->rebuildGpuOverlay();
    if (outputCanvas_) outputCanvas_->rebuildGpuOverlay();
}

void StageEditorWidget::pushGpuScene() {
    if (!gpu_ || !gpuActive_) return;
    std::map<uint64_t, std::shared_ptr<const Image>> frames;
    std::set<uint64_t> liveIds;
    for (const SourceDef& def : project_.sources) {
        const SourceState* st = runtime_.state(def.id);
        const Image* img = runtime_.effectiveFrame(def.id);
        if (!st || !img || !img->valid()) {
            gpuSourceCache_.erase(def.id);
            continue;
        }
        auto it = gpuSourceCache_.find(def.id);
        if (it == gpuSourceCache_.end() || it->second.revision != st->frameRevision ||
            !it->second.frame || it->second.frame->width != img->width ||
            it->second.frame->height != img->height) {
            GpuSourceCacheEntry entry;
            entry.revision = st->frameRevision;
            entry.frame = std::make_shared<Image>(*img);
            gpuSourceCache_[def.id] = std::move(entry);
        }
        frames[def.id] = gpuSourceCache_[def.id].frame;
        liveIds.insert(def.id);
    }
    for (auto it = gpuSourceCache_.begin(); it != gpuSourceCache_.end();) {
        if (!liveIds.count(it->first))
            it = gpuSourceCache_.erase(it);
        else
            ++it;
    }
    std::shared_ptr<const Image> base;
    if (project_.useRonaDefault && !project_.useTestCard && ronaDefaultFrame_.valid()) {
        if (!gpuRonaBase_ || gpuRonaBaseRevision_ != ronaDefaultRevision_ ||
            gpuRonaBase_->width != ronaDefaultFrame_.width ||
            gpuRonaBase_->height != ronaDefaultFrame_.height) {
            gpuRonaBase_ = std::make_shared<Image>(ronaDefaultFrame_);
            gpuRonaBaseRevision_ = ronaDefaultRevision_;
        }
        base = gpuRonaBase_;
    } else {
        gpuRonaBase_.reset();
        gpuRonaBaseRevision_ = 0;
    }
    std::map<uint64_t, TestPatternMode> modes;
    for (const auto& [id, diag] : screenDiagnostics_) modes[id] = diag.mode;

    // Skip republishing identical scenes: the GPU renderer resets stage/screen/delay
    // caches whenever a new scene serial arrives, so pushing every UI tick would defeat
    // its revision cache and churn delay texrenders at 30 Hz.
    uint64_t h = 1469598103934665603ull;
    auto mix = [&h](const void* data, size_t size) {
        const auto* p = static_cast<const uint8_t*>(data);
        for (size_t k = 0; k < size; ++k) {
            h ^= p[k];
            h *= 1099511628211ull;
        }
    };
    auto mixU64 = [&](uint64_t v) { mix(&v, sizeof(v)); };
    const std::string projectJson = projectToJson(project_).dump();
    mix(projectJson.data(), projectJson.size());
    mixU64(project_.activeStageId);
    for (const auto& [id, frame] : frames) {
        mixU64(id);
        mixU64(frame ? reinterpret_cast<uintptr_t>(frame.get()) : 0);
        if (frame) {
            mix(&frame->width, sizeof(frame->width));
            mix(&frame->height, sizeof(frame->height));
        }
    }
    mixU64(base ? reinterpret_cast<uintptr_t>(base.get()) : 0);
    mixU64(ronaDefaultRevision_);
    for (const auto& [id, mode] : modes) {
        mixU64(id);
        mixU64(static_cast<uint64_t>(mode));
    }
    if (!gpuSceneKnown_ || h != gpuSceneHash_) {
        gpuSceneKnown_ = true;
        gpuSceneHash_ = h;
        gpu_->setScene(project_, std::move(frames), base, std::move(modes));
    }
}

void StageEditorWidget::updateCpuOutputWindows() {
    bool anyVisible = false;
    for (auto& [id, window] : outputs_)
        if (window && window->isVisible()) anyVisible = true;
    if (!anyVisible) return;
    const StageDef* stageDef = activeStage(project_);
    Image actualTestCard;
    const Image* actualBase = nullptr;
    if (project_.useTestCard) {
        actualTestCard =
            makeTestCard(stageDef ? stageDef->canvasWidth : d::kCanvasWidth,
                         stageDef ? stageDef->canvasHeight : d::kCanvasHeight);
        actualBase = &actualTestCard;
    } else if (project_.useRonaDefault && ronaDefaultFrame_.valid()) {
        actualBase = &ronaDefaultFrame_;
    }
    Image actualStage = compositor_.renderStage(project_, runtime_, actualBase);
    std::map<uint64_t, Image> actualLayerRasters;
    for (const SliceDef& slice : project_.slices) {
        if (!slice.input.useStageLayer || slice.input.stageLayerId == 0) continue;
        if (actualLayerRasters.count(slice.input.stageLayerId)) continue;
        actualLayerRasters[slice.input.stageLayerId] =
            compositor_.renderStageLayer(project_, runtime_, slice.input.stageLayerId);
    }
    const uint64_t nowMs = monotonicNowMs();
    for (auto& [displayId, window] : outputs_) {
        if (!window || !window->isVisible()) continue;
        const ScreenDef* screen = nullptr;
        for (const ScreenDef& def : project_.displays)
            if (def.id == displayId) screen = &def;
        if (!screen || !screen->enabled) {
            window->clearFrame();
            window->setRenderInfo(false);
            delayedOutputs_.erase(displayId);
            continue;
        }
        const TestPatternMode outMode = screenRuntimeMode(displayId);
        const bool infoOn = screenRuntimeRenderInfo(displayId);
        window->setRenderInfo(
            infoOn, infoOn ? QStringLiteral("Display: %1  (%2x%3)\nMode: %4")
                                 .arg(QString::fromStdString(screen->name))
                                 .arg(screen->width)
                                 .arg(screen->height)
                                 .arg(QString::fromLatin1(testPatternModeLabel(outMode)))
                           : QString());
        Image frame = compositor_.renderScreen(
            project_, actualStage, *screen, false,
            actualLayerRasters.empty() ? nullptr : &actualLayerRasters, outMode);
        if (screen->delayMs > 0) {
            auto& queue = delayedOutputs_[displayId];
            queue.push_back(DelayedOutputFrame{nowMs, std::move(frame)});
            const uint64_t delay = static_cast<uint64_t>(std::max(0, screen->delayMs));
            const uint64_t cutoff = nowMs > delay ? nowMs - delay : 0;
            while (queue.size() >= 2 && queue[1].timestampMs <= cutoff) queue.pop_front();
            while (queue.size() > 24) queue.pop_front();
            if (!queue.empty() && queue.front().timestampMs <= cutoff)
                window->setStageFrame(queue.front().frame);
            else
                window->clearFrame();
        } else {
            delayedOutputs_.erase(displayId);
            window->setStageFrame(std::move(frame));
        }
    }
}

void StageEditorWidget::updateGpuOutputWindows() {
    for (auto& [id, window] : outputs_) {
        if (!window) continue;
        const ScreenDef* screen = nullptr;
        for (const ScreenDef& s : project_.displays)
            if (s.id == id) screen = &s;
        if (!screen || !screen->enabled) {
            window->setRenderInfo(false);
            continue;
        }
        window->setDisplayName(QString::fromStdString(screen->name));
        window->setGpuResolution(screen->width, screen->height);
        const TestPatternMode mode = screenRuntimeMode(id);
        const bool infoOn = screenRuntimeRenderInfo(id);
        window->setRenderInfo(
            infoOn, infoOn ? QStringLiteral("Display: %1  (%2x%3)\nMode: %4")
                                 .arg(QString::fromStdString(screen->name))
                                 .arg(screen->width)
                                 .arg(screen->height)
                                 .arg(QString::fromLatin1(testPatternModeLabel(mode)))
                           : QString());
    }
}

void StageEditorWidget::addSourceToActiveStage(SourceDef source) {
    source.id = project_.nextId++;
    if (source.name.empty()) source.name = sourceKindLabel(source.kind);
    project_.sources.push_back(source);
    StageDef& stage = ensureActiveStage(project_);
    LayerDef layer;
    layer.id = project_.nextId++;
    layer.name = source.name;
    layer.sourceId = source.id;
    layer.zOrder = 0;
    for (const LayerDef& existing : stage.layers)
        layer.zOrder = std::max(layer.zOrder, existing.zOrder + 1);
    // OBS-like default: new source appears centered (default 80% of the Stage); then the
    // user moves/resizes/crops it on canvas or via Transform actions.
    layer.dest = RectF{d::kNewLayerInset, d::kNewLayerInset, d::kNewLayerSize, d::kNewLayerSize};
    layer.opacity = 1.0f;
    stage.layers.push_back(layer);
    normalizeProject(project_);
    selectedLayerId_ = layer.id;
    syncRuntime();
    refreshAllLists();
    if (stageCanvas_) stageCanvas_->setSelectedLayer(selectedLayerId_);
}

void StageEditorWidget::onAddSource() {
    const QStringList choices = {
        QStringLiteral("Rona (default)"),
        QStringLiteral("Spout"),
        QStringLiteral("NDI"),
        QStringLiteral("Media (Video/Image)"),
        QStringLiteral("Web"),
    };
    bool ok = false;
    const QString choice = QInputDialog::getItem(
        this, QStringLiteral("Add Source"),
        QStringLiteral("Pilih jenis source:"), choices, 0, false, &ok);
    if (!ok) return;

    SourceDef source;
    if (choice.startsWith(QStringLiteral("Rona"))) {
        source.kind = SourceKind::RonaOutput;
        source.name = QStringLiteral("Rona Output %1").arg(project_.sources.size() + 1).toStdString();
        source.locator.clear(); // default shared-memory channel
        addSourceToActiveStage(std::move(source));
        return;
    }
    if (choice == QStringLiteral("Spout")) {
        QStringList senders;
        for (const std::string& name : SpoutReceiver::enumerateSenders())
            senders << QString::fromStdString(name);
        const QString manual = QStringLiteral("<ketik nama sender manual>");
        QString chosen;
        if (senders.isEmpty()) {
            bool textOk = false;
            chosen = QInputDialog::getText(
                this, QStringLiteral("Add Source - Spout"),
                QStringLiteral("Nama sender Spout (kosong = sender aktif):"),
                QLineEdit::Normal, QString(), &textOk);
            if (!textOk) return;
        } else {
            senders << manual;
            bool pickOk = false;
            chosen = QInputDialog::getItem(
                this, QStringLiteral("Add Source - Spout"),
                QStringLiteral("Pilih sender Spout:"), senders, 0, false, &pickOk);
            if (!pickOk) return;
            if (chosen == manual) {
                bool textOk = false;
                chosen = QInputDialog::getText(
                    this, QStringLiteral("Add Source - Spout"),
                    QStringLiteral("Nama sender Spout:"), QLineEdit::Normal, QString(), &textOk);
                if (!textOk) return;
            }
        }
        source.kind = SourceKind::Spout;
        source.locator = chosen.trimmed().toStdString();
        source.name = source.locator.empty()
                          ? QStringLiteral("Spout %1").arg(project_.sources.size() + 1).toStdString()
                          : source.locator;
        addSourceToActiveStage(std::move(source));
        return;
    }
    if (choice == QStringLiteral("NDI")) {
        QStringList sources;
        for (const std::string& name : NdiReceiver::enumerateSources())
            sources << QString::fromStdString(name);
        const QString manual = QStringLiteral("<ketik nama sumber NDI manual>");
        QString chosen;
        if (!NdiReceiver::runtimeAvailable()) {
            QMessageBox::information(
                this, QStringLiteral("Add Source - NDI"),
                QStringLiteral("NDI runtime (Processing.NDI.Lib.x64.dll) tidak ditemukan.\n"
                               "Anda tetap bisa mengetik nama sumber; gunakan locator "
                               "shm:<channel> untuk bridge."));
            bool textOk = false;
            chosen = QInputDialog::getText(
                this, QStringLiteral("Add Source - NDI"),
                QStringLiteral("Nama sumber NDI:"), QLineEdit::Normal, QString(), &textOk);
            if (!textOk) return;
        } else if (sources.isEmpty()) {
            bool textOk = false;
            chosen = QInputDialog::getText(
                this, QStringLiteral("Add Source - NDI"),
                QStringLiteral("Tidak ada sumber terdeteksi. Nama sumber NDI manual:"),
                QLineEdit::Normal, QString(), &textOk);
            if (!textOk) return;
        } else {
            sources << manual;
            bool pickOk = false;
            chosen = QInputDialog::getItem(
                this, QStringLiteral("Add Source - NDI"),
                QStringLiteral("Pilih sumber NDI:"), sources, 0, false, &pickOk);
            if (!pickOk) return;
            if (chosen == manual) {
                bool textOk = false;
                chosen = QInputDialog::getText(
                    this, QStringLiteral("Add Source - NDI"),
                    QStringLiteral("Nama sumber NDI:"), QLineEdit::Normal, QString(), &textOk);
                if (!textOk) return;
            }
        }
        source.kind = SourceKind::Ndi;
        source.locator = chosen.trimmed().toStdString();
        source.name = source.locator.empty()
                          ? QStringLiteral("NDI %1").arg(project_.sources.size() + 1).toStdString()
                          : source.locator;
        addSourceToActiveStage(std::move(source));
        return;
    }
    if (choice.startsWith(QStringLiteral("Media"))) {
        const QString path = QFileDialog::getOpenFileName(
            this, QStringLiteral("Add Source - Media (Video/Image)"), QString(),
            QStringLiteral("Media (*.mp4 *.mov *.mkv *.avi *.webm *.m4v *.wmv *.gif "
                           "*.png *.jpg *.jpeg *.bmp *.webp *.tif *.tiff);;"
                           "Video (*.mp4 *.mov *.mkv *.avi *.webm *.m4v *.wmv);;"
                           "Image (*.gif *.png *.jpg *.jpeg *.bmp *.webp *.tif *.tiff);;"
                           "All Files (*)"));
        if (path.isEmpty()) return;
        source.kind = SourceKind::Media;
        source.locator = path.toStdString();
        source.name = QFileInfo(path).fileName().toStdString();
        addSourceToActiveStage(std::move(source));
        return;
    }
    if (choice == QStringLiteral("Web")) {
        bool textOk = false;
        const QString url = QInputDialog::getText(
            this, QStringLiteral("Add Source - Web"),
            QStringLiteral("URL gambar/snapshot atau stream MJPEG (http/https):"),
            QLineEdit::Normal, QStringLiteral("http://"), &textOk);
        if (!textOk || url.trimmed().isEmpty()) return;
        source.kind = SourceKind::WebRtmp;
        source.locator = url.trimmed().toStdString();
        source.name = QStringLiteral("Web %1").arg(project_.sources.size() + 1).toStdString();
        addSourceToActiveStage(std::move(source));
        return;
    }
}

void StageEditorWidget::onAddInstance() {
    StageDef* stage = activeStagePtr();
    if (!stage) return;
    LayerDef* selected = selectedLayer();
    uint64_t sourceId = selected ? selected->sourceId
                                 : (project_.sources.empty() ? 0 : project_.sources.front().id);
    if (sourceId == 0) return;
    LayerDef layer;
    layer.id = project_.nextId++;
    layer.name = QStringLiteral("Instance %1").arg(stage->layers.size() + 1).toStdString();
    layer.sourceId = sourceId;
    layer.zOrder = 0;
    for (const LayerDef& existing : stage->layers)
        layer.zOrder = std::max(layer.zOrder, existing.zOrder + 1);
    layer.dest = selected ? selected->dest
                          : RectF{d::kNewLayerInset, d::kNewLayerInset,
                                  d::kNewLayerSize, d::kNewLayerSize};
    layer.dest.x += d::kDuplicateLayerOffset;
    layer.dest.y += d::kDuplicateLayerOffset;
    layer.opacity = 0.75f;
    stage->layers.push_back(layer);
    normalizeProject(project_);
    selectedLayerId_ = layer.id;
    refreshAllLists();
    if (stageCanvas_) stageCanvas_->setSelectedLayer(selectedLayerId_);
}

void StageEditorWidget::onAddStage() {
    const StageDef* current = activeStage(project_);
    StageDef stage;
    stage.id = project_.nextId++;
    stage.name = QStringLiteral("Stage %1").arg(project_.stages.size() + 1).toStdString();
    stage.canvasWidth = current ? current->canvasWidth : d::kCanvasWidth;
    stage.canvasHeight = current ? current->canvasHeight : d::kCanvasHeight;
    stage.background = current ? current->background : Rgba{0, 0, 0, 255};
    project_.stages.push_back(stage);
    normalizeProject(project_);
    switchStage(stage.id);
}

void StageEditorWidget::onDuplicateStage() {
    const StageDef* current = activeStage(project_);
    if (!current) return;
    StageDef copy = *current;
    copy.id = project_.nextId++;
    copy.name = current->name + " Copy";
    for (LayerDef& layer : copy.layers) layer.id = project_.nextId++;
    project_.stages.push_back(copy);
    normalizeProject(project_);
    switchStage(copy.id);
}

void StageEditorWidget::onDeleteStage() {
    if (project_.stages.size() <= 1) return;
    const uint64_t active = project_.activeStageId;
    project_.stages.erase(
        std::remove_if(project_.stages.begin(), project_.stages.end(),
                       [active](const StageDef& s) { return s.id == active; }),
        project_.stages.end());
    if (project_.stages.empty()) {
        project_.activeStageId = 0;
        ensureActiveStage(project_);
    } else {
        project_.activeStageId = project_.stages.front().id;
    }
    normalizeProject(project_);
    switchStage(project_.activeStageId);
}

void StageEditorWidget::onDeleteLayer() {
    StageDef* stage = activeStagePtr();
    if (!stage || selectedLayerId_ == 0) return;
    const uint64_t id = selectedLayerId_;
    stage->layers.erase(
        std::remove_if(stage->layers.begin(), stage->layers.end(),
                       [id](const LayerDef& l) { return l.id == id; }),
        stage->layers.end());
    selectedLayerId_ = stage->layers.empty() ? 0 : stage->layers.front().id;
    normalizeProject(project_);
    refreshStageList();
    refreshLayerProperties();
    refreshProperties();
    refreshSummary();
}

void StageEditorWidget::onAddScreen() {
    ScreenDef screen;
    screen.id = project_.nextId++;
    screen.name = QStringLiteral("Screen %1").arg(project_.displays.size() + 1).toStdString();
    screen.outputType = ScreenOutputType::Virtual;
    screen.outputName = screen.name;
    // Native display resolution (independent of Stage canvas size so Stage can be larger/smaller).
    screen.width = d::kScreenWidth;
    screen.height = d::kScreenHeight;
    screen.index = static_cast<int>(project_.displays.size());
    project_.displays.push_back(screen);
    matchScreenSlicesToDisplay(project_, screen.id);
    normalizeProject(project_);
    selectedScreenId_ = screen.id;
    selectedSliceId_ = 0;
    for (const SliceDef& s : project_.slices) {
        if (s.screenId == screen.id) {
            selectedSliceId_ = s.id;
            break;
        }
    }
    inputFocusScreen_ = true;
    if (inputCanvas_) {
        inputCanvas_->setInputFocusScreen(true);
        inputCanvas_->setSelection(selectedScreenId_, selectedSliceId_);
        inputCanvas_->update();
    }
    refreshSliceLists();
    refreshProperties();
    refreshSummary();
    pushGpuScene();
}

void StageEditorWidget::onAddSlice() {
    uint64_t screenId = selectedScreenId_;
    if (screenId == 0 && !project_.displays.empty()) screenId = project_.displays.front().id;
    if (screenId == 0) return;
    SliceDef slice;
    slice.id = project_.nextId++;
    slice.name = QStringLiteral("Slice %1").arg(project_.slices.size() + 1).toStdString();
    slice.screenId = screenId;
    slice.zOrder = 0;
    for (const SliceDef& existing : project_.slices)
        slice.zOrder = std::max(slice.zOrder, existing.zOrder + 1);
    slice.input.mode = RegionMode::Rect;
    slice.input.region = RectF{0.0f, 0.0f, 1.0f, 1.0f};
    if (const StageDef* stage = activeStage(project_)) {
        for (const ScreenDef& sc : project_.displays) {
            if (sc.id == screenId) {
                slice.input.region = screenStageRect(sc, *stage);
                slice.input.rotationDeg = sc.stageRotationDeg;
                break;
            }
        }
    }
    project_.slices.push_back(slice);
    normalizeProject(project_);
    selectedSliceId_ = slice.id;
    inputFocusScreen_ = false;
    if (inputCanvas_) {
        inputCanvas_->setInputFocusScreen(false);
        inputCanvas_->setSelection(selectedScreenId_, selectedSliceId_);
        inputCanvas_->update();
    }
    refreshSliceLists();
    refreshProperties();
    pushGpuScene();
}

void StageEditorWidget::onDeleteSlice() {
    if (selectedSliceId_ == 0) return;
    const uint64_t id = selectedSliceId_;
    project_.slices.erase(
        std::remove_if(project_.slices.begin(), project_.slices.end(),
                       [id](const SliceDef& s) { return s.id == id; }),
        project_.slices.end());
    selectedSliceId_ = 0;
    refreshSliceLists();
    refreshProperties();
    refreshSummary();
}

void StageEditorWidget::onOpenOutput() {
    ScreenDef* screen = selectedScreen();
    if (!screen) return;
    const uint64_t displayId = screen->id;
    auto it = outputs_.find(displayId);
    StageOutputWindow* window = it == outputs_.end() ? nullptr : it->second;
    if (!window) {
        window = new StageOutputWindow(displayId, nullptr);
        window->setDisplayName(QString::fromStdString(screen->name));
        if (gpuActive_) window->setGpuBackend(gpu_, displayId);
        outputs_[displayId] = window;
    } else {
        window->setDisplayName(QString::fromStdString(screen->name));
        if (gpuActive_ && !window->gpuActive()) window->setGpuBackend(gpu_, displayId);
    }
    QScreen* qtScreen = nullptr;
    const QList<QScreen*> screens = QGuiApplication::screens();
    if (screen->outputType == ScreenOutputType::Display && screen->index >= 0 &&
        screen->index < screens.size())
        qtScreen = screens[screen->index];
    const bool fullscreen =
        qtScreen != nullptr && screen->outputType == ScreenOutputType::Display && screen->index > 0;
    window->openOnScreen(qtScreen, fullscreen);
    window->raise();
    window->activateWindow();
}

void StageEditorWidget::onOpenFile() {
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Open Rona Display"), QString(),
        QStringLiteral("Rona Display (*.rsm)"));
    if (path.isEmpty()) return;
    loadProjectFile(path);
}

void StageEditorWidget::onSaveFile(bool saveAs) {
    QString path = QString::fromStdString(rsmPath_);
    if (saveAs || path.isEmpty()) {
        path = QFileDialog::getSaveFileName(this, QStringLiteral("Save Rona Display"),
                                            QStringLiteral("Untitled.rsm"),
                                            QStringLiteral("Rona Display (*.rsm)"));
        if (path.isEmpty()) return;
        if (!path.endsWith(QStringLiteral(".rsm"), Qt::CaseInsensitive))
            path += QStringLiteral(".rsm");
    }
    saveProjectFile(path);
}

} // namespace rona::stage
