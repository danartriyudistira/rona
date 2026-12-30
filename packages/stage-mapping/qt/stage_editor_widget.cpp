#include "stage_editor_widget.h"

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFontMetrics>
#include <QFormLayout>
#include <QInputDialog>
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
#include <QScreen>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <limits>
#include <utility>

#include "media_receiver.h"
#include "ndi_receiver.h"
#include "qt_displays.h"
#include "spout_receiver.h"
#include "stage_mapping/defaults.h"
#include "stage_mapping/project.h"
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
    }

    void setProject(StageProject* project) { project_ = project; update(); }
    void setImages(const Image* stage, const Image* screen) {
        stage_ = stage;
        screen_ = screen;
        update();
    }
    void setSelection(uint64_t screenId, uint64_t sliceId) {
        screenId_ = screenId;
        sliceId_ = sliceId;
        update();
    }
    void setSelectedLayer(uint64_t layerId) {
        selectedLayerId_ = layerId;
        update();
    }
    void setCalibration(bool on) {
        calibration_ = on;
        update();
    }
    void setRenderInfo(bool enabled, const QString& text) {
        renderInfo_ = enabled;
        renderInfoText_ = text;
        update();
    }

    std::function<void(uint64_t)> onSelectSlice;
    std::function<void(uint64_t)> onSelectLayer;
    std::function<void()> onChanged;

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        const QPalette pal = palette();
        painter.fillRect(rect(), pal.color(QPalette::Base));
        const Image* image = mode_ == Mode::Output ? screen_ : stage_;
        const QRectF area = fittedRect();
        if (image && image->valid()) {
            QImage qi(image->width, image->height, QImage::Format_RGBA8888);
            for (int y = 0; y < image->height; ++y)
                std::copy_n(image->rgba.data() + static_cast<size_t>(y) * image->width * 4,
                            image->width * 4, qi.scanLine(y));
            painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
            painter.drawImage(area, qi);
        } else {
            painter.setPen(pal.color(QPalette::Text));
            painter.drawText(rect(), Qt::AlignCenter,
                             mode_ == Mode::Stage ? QStringLiteral("Stage preview")
                                                  : QStringLiteral("Screen preview"));
        }
        if (!project_) return;
        painter.setRenderHint(QPainter::Antialiasing, true);
        const QColor highlight = pal.color(QPalette::Highlight);
        const QColor text = pal.color(QPalette::Text);
        const QColor dim = pal.color(QPalette::Mid);
        if (mode_ == Mode::Stage) {
            const StageDef* stage = activeStage(*project_);
            if (!stage) return;
            for (const LayerDef& layer : stage->layers) {
                const RectF& r = layer.dest;
                QPolygonF poly;
                poly << uvToWidget({r.x, r.y}, area)
                     << uvToWidget({r.x + r.w, r.y}, area)
                     << uvToWidget({r.x + r.w, r.y + r.h}, area)
                     << uvToWidget({r.x, r.y + r.h}, area);
                const bool selected = layer.id == selectedLayerId_;
                QColor base = selected ? highlight : dim;
                if (!layer.visible) base.setAlpha(90);
                painter.setPen(QPen(base, selected ? 2 : 1,
                                    layer.visible ? Qt::SolidLine : Qt::DashLine));
                painter.setBrush(selected ? QColor(highlight.red(), highlight.green(),
                                                    highlight.blue(), 26)
                                           : Qt::NoBrush);
                painter.drawPolygon(poly);
                if (selected) {
                    // OBS-style 8 transform handles (4 corners + 4 edge midpoints).
                    painter.setBrush(highlight);
                    const auto handles = rectHandles(r);
                    for (int i = 0; i < 8; ++i) {
                        const QPointF p = uvToWidget(handles[static_cast<size_t>(i)], area);
                        if (i < 4)
                            painter.drawRect(QRectF(p.x() - 4, p.y() - 4, 8, 8));
                        else
                            painter.drawEllipse(QPointF(p.x(), p.y()), 4, 4);
                    }
                }
            }
        } else if (mode_ == Mode::Input) {
            for (const SliceDef& slice : project_->slices) {
                if (!slice.enabled) continue;
                QPolygonF poly;
                const bool polygonMode =
                    slice.input.mode == RegionMode::Polygon && slice.input.polygon.size() >= 3;
                if (polygonMode) {
                    for (const Point2f& p : slice.input.polygon)
                        poly << uvToWidget(p, area);
                } else {
                    for (const Point2f& p : inputRectCorners(slice.input))
                        poly << uvToWidget(p, area);
                }
                const bool selected = slice.id == sliceId_;
                painter.setPen(QPen(selected ? highlight : dim, selected ? 2 : 1));
                painter.setBrush(selected ? QColor(highlight.red(), highlight.green(),
                                                    highlight.blue(), 28)
                                           : Qt::NoBrush);
                painter.drawPolygon(poly);
                if (selected) {
                    painter.setBrush(highlight);
                    if (polygonMode) {
                        for (const Point2f& c : slice.input.polygon) {
                            const QPointF p = uvToWidget(c, area);
                            painter.drawEllipse(QPointF(p.x(), p.y()), 4, 4);
                        }
                    } else {
                        for (const Point2f& c : inputRectCorners(slice.input)) {
                            const QPointF p = uvToWidget(c, area);
                            painter.drawRect(QRectF(p.x() - 4, p.y() - 4, 8, 8));
                        }
                    }
                }
            }
        } else if (mode_ == Mode::Output) {
            for (const SliceDef& slice : project_->slices) {
                if (!slice.enabled || slice.screenId != screenId_) continue;
                QPolygonF poly;
                for (int i = 0; i < 4; ++i) {
                    const Point2f p = forwardOut(slice.output, slice.output.perspective[i].x,
                                                 slice.output.perspective[i].y);
                    poly << uvToWidget(p, area);
                }
                const bool selected = slice.id == sliceId_;
                painter.setPen(QPen(selected ? highlight : dim, selected ? 2 : 1));
                painter.setBrush(Qt::NoBrush);
                painter.drawPolygon(poly);
                if (selected) {
                    painter.setBrush(highlight);
                    for (int i = 0; i < 4; ++i) {
                        const Point2f p = forwardOut(slice.output, slice.output.perspective[i].x,
                                                     slice.output.perspective[i].y);
                        const QPointF w = uvToWidget(p, area);
                        painter.drawEllipse(QPointF(w.x(), w.y()), 5, 5);
                    }
                }
            }
            if (calibration_) {
                painter.setPen(QPen(text, 1, Qt::DashLine));
                painter.drawRect(area);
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

    void mousePressEvent(QMouseEvent* event) override {
        if (!project_ || event->button() != Qt::LeftButton) return;
        const QRectF area = fittedRect();
        const Point2f uv = widgetToUv(event->position(), area);
        if (mode_ == Mode::Stage) {
            const StageDef* stage = activeStage(*project_);
            if (!stage) return;
            const LayerDef* found = nullptr;
            for (auto it = stage->layers.rbegin(); it != stage->layers.rend(); ++it) {
                const RectF& r = it->dest;
                if (uv.x >= r.x && uv.x <= r.x + r.w && uv.y >= r.y && uv.y <= r.y + r.h) {
                    found = &*it;
                    break;
                }
            }
            if (found) {
                if (onSelectLayer) onSelectLayer(found->id);
                selectedLayerId_ = found->id;
                dragKind_ = 1;
                dragStartUv_ = uv;
                dragStartRegion_ = found->dest;
                dragStartCrop_ = found->crop;
                dragCrop_ = false;
                dragKeepAspect_ = (event->modifiers() & Qt::ShiftModifier) != 0;
                const auto handles = rectHandles(found->dest);
                for (int i = 0; i < 8; ++i) {
                    const QPointF h = uvToWidget(handles[static_cast<size_t>(i)], area);
                    if (QLineF(h, event->position()).length() < 11.0) {
                        dragKind_ = 2;
                        dragCorner_ = i;
                        dragCrop_ = (event->modifiers() & Qt::AltModifier) != 0;
                        break;
                    }
                }
                update();
            }
            return;
        }
        if (mode_ == Mode::Input) {
            const SliceDef* found = nullptr;
            for (auto it = project_->slices.rbegin(); it != project_->slices.rend(); ++it) {
                const SliceDef& s = *it;
                if (!s.enabled) continue;
                bool hit = false;
                const bool polygonMode =
                    s.input.mode == RegionMode::Polygon && s.input.polygon.size() >= 3;
                if (polygonMode) {
                    hit = pointInPoints(s.input.polygon, uv.x, uv.y);
                } else {
                    const auto corners = inputRectCorners(s.input);
                    hit = pointInPoints(
                        std::vector<Point2f>(corners.begin(), corners.end()), uv.x, uv.y);
                }
                if (hit) {
                    found = &s;
                    break;
                }
            }
            if (found) {
                if (onSelectSlice) onSelectSlice(found->id);
                const SliceDef& s = *found;
                dragKind_ = 1;
                dragStartUv_ = uv;
                dragStartRegion_ = s.input.region;
                dragStartPolygon_ = s.input.polygon;
                if (s.input.mode == RegionMode::Polygon && s.input.polygon.size() >= 3) {
                    for (size_t i = 0; i < s.input.polygon.size(); ++i) {
                        const QPointF c = uvToWidget(s.input.polygon[i], area);
                        if (QLineF(c, event->position()).length() < 11.0) {
                            dragKind_ = 3;
                            dragCorner_ = static_cast<int>(i);
                            break;
                        }
                    }
                } else {
                    const auto corners = inputRectCorners(s.input);
                    for (int i = 0; i < 4; ++i) {
                        const QPointF c = uvToWidget(corners[static_cast<size_t>(i)], area);
                        if (QLineF(c, event->position()).length() < 12.0) {
                            dragKind_ = 2;
                            dragCorner_ = i;
                            break;
                        }
                    }
                }
                update();
            }
            return;
        }
        if (mode_ == Mode::Output) {
            const SliceDef* found = nullptr;
            for (auto it = project_->slices.rbegin(); it != project_->slices.rend(); ++it) {
                const SliceDef& s = *it;
                if (!s.enabled || s.screenId != screenId_) continue;
                std::array<Point2f, 4> corners;
                for (int i = 0; i < 4; ++i)
                    corners[static_cast<size_t>(i)] =
                        forwardOut(s.output, s.output.perspective[i].x,
                                   s.output.perspective[i].y);
                if (pointInQuad(corners, uv.x, uv.y)) {
                    found = &s;
                    break;
                }
            }
            if (found) {
                if (onSelectSlice) onSelectSlice(found->id);
                const SliceDef& s = *found;
                dragStartUv_ = uv;
                dragStartOutX_ = s.output.x;
                dragStartOutY_ = s.output.y;
                dragKind_ = 1;
                for (int i = 0; i < 4; ++i) {
                    const Point2f c = forwardOut(s.output, s.output.perspective[i].x,
                                                 s.output.perspective[i].y);
                    if (QLineF(uvToWidget(c, area), event->position()).length() < 12.0) {
                        dragKind_ = 2;
                        dragCorner_ = i;
                        break;
                    }
                }
                update();
            }
        }
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if (!project_ || dragKind_ == 0 || !(event->buttons() & Qt::LeftButton)) return;
        const QRectF area = fittedRect();
        const Point2f uv = widgetToUv(event->position(), area);
        if (mode_ == Mode::Stage) {
            StageDef* stage = activeStage(*project_);
            if (!stage) return;
            LayerDef* layer = nullptr;
            for (LayerDef& l : stage->layers)
                if (l.id == selectedLayerId_) layer = &l;
            if (!layer) return;
            const RectF start = dragStartRegion_;
            const float r0x0 = start.x, r0y0 = start.y;
            const float r0x1 = start.x + start.w, r0y1 = start.y + start.h;
            if (dragKind_ == 2 && dragCrop_) {
                // OBS workflow: Alt + drag an edge/corner crops source pixels and shrinks
                // the box inward while keeping the remaining content at the same scale.
                RectF r = start;
                CropDef crop = dragStartCrop_;
                const float visibleW0 = std::max(0.01f, 1.0f - crop.left - crop.right);
                const float visibleH0 = std::max(0.01f, 1.0f - crop.top - crop.bottom);
                const bool affectsLeft = dragCorner_ == 0 || dragCorner_ == 3 || dragCorner_ == 7;
                const bool affectsRight = dragCorner_ == 1 || dragCorner_ == 2 || dragCorner_ == 5;
                const bool affectsTop = dragCorner_ == 0 || dragCorner_ == 1 || dragCorner_ == 4;
                const bool affectsBottom = dragCorner_ == 2 || dragCorner_ == 3 || dragCorner_ == 6;
                if (affectsLeft) {
                    const float nx = std::clamp(uv.x, r0x0, r0x1 - 0.01f);
                    const float delta = nx - r0x0;
                    crop.left = std::clamp(dragStartCrop_.left +
                                               visibleW0 * (delta / std::max(0.001f, start.w)),
                                           0.0f, d::kMaxCropDrag);
                    r.x = nx;
                    r.w = r0x1 - nx;
                } else if (affectsRight) {
                    const float nx = std::clamp(uv.x, r0x0 + 0.01f, r0x1);
                    const float delta = r0x1 - nx;
                    crop.right = std::clamp(dragStartCrop_.right +
                                                visibleW0 * (delta / std::max(0.001f, start.w)),
                                            0.0f, d::kMaxCropDrag);
                    r.w = nx - r0x0;
                }
                if (affectsTop) {
                    const float ny = std::clamp(uv.y, r0y0, r0y1 - 0.01f);
                    const float delta = ny - r0y0;
                    crop.top = std::clamp(dragStartCrop_.top +
                                              visibleH0 * (delta / std::max(0.001f, start.h)),
                                          0.0f, d::kMaxCropDrag);
                    r.y = ny;
                    r.h = r0y1 - ny;
                } else if (affectsBottom) {
                    const float ny = std::clamp(uv.y, r0y0 + 0.01f, r0y1);
                    const float delta = r0y1 - ny;
                    crop.bottom = std::clamp(dragStartCrop_.bottom +
                                                 visibleH0 * (delta / std::max(0.001f, start.h)),
                                             0.0f, d::kMaxCropDrag);
                    r.h = ny - r0y0;
                }
                layer->dest = r;
                layer->crop = crop;
            } else if (dragKind_ == 2) {
                const bool affectsLeft = dragCorner_ == 0 || dragCorner_ == 3 || dragCorner_ == 7;
                const bool affectsRight = dragCorner_ == 1 || dragCorner_ == 2 || dragCorner_ == 5;
                const bool affectsTop = dragCorner_ == 0 || dragCorner_ == 1 || dragCorner_ == 4;
                const bool affectsBottom = dragCorner_ == 2 || dragCorner_ == 3 || dragCorner_ == 6;
                float x0 = r0x0, y0 = r0y0, x1 = r0x1, y1 = r0y1;
                if (dragCorner_ < 4 && dragKeepAspect_) {
                    // Shift + corner: preserve aspect ratio anchored at opposite corner.
                    const float aspect = std::max(0.001f, start.w / std::max(0.001f, start.h));
                    const bool cornerTL = dragCorner_ == 0;
                    const bool cornerTR = dragCorner_ == 1;
                    const bool cornerBR = dragCorner_ == 2;
                    const float anchorX = (cornerTL || dragCorner_ == 3) ? r0x1 : r0x0;
                    const float anchorY = (cornerTL || cornerTR) ? r0y1 : r0y0;
                    float w = std::clamp(std::abs(uv.x - anchorX), 0.01f, 4.0f);
                    float h = std::clamp(std::abs(uv.y - anchorY), 0.01f, 4.0f);
                    if (w / h > aspect)
                        h = std::clamp(w / aspect, 0.01f, 4.0f);
                    else
                        w = std::clamp(h * aspect, 0.01f, 4.0f);
                    RectF fitted;
                    if (cornerTL) fitted = RectF{anchorX - w, anchorY - h, w, h};
                    else if (cornerTR) fitted = RectF{anchorX, anchorY - h, w, h};
                    else if (cornerBR) fitted = RectF{anchorX, anchorY, w, h};
                    else fitted = RectF{anchorX - w, anchorY, w, h};
                    layer->dest = fitted;
                } else {
                    if (affectsLeft) x0 = uv.x;
                    if (affectsRight) x1 = uv.x;
                    if (affectsTop) y0 = uv.y;
                    if (affectsBottom) y1 = uv.y;
                    x0 = std::clamp(x0, -1.0f, 2.0f);
                    y0 = std::clamp(y0, -1.0f, 2.0f);
                    x1 = std::clamp(x1, -1.0f, 2.0f);
                    y1 = std::clamp(y1, -1.0f, 2.0f);
                    RectF r;
                    r.x = std::min(x0, x1);
                    r.y = std::min(y0, y1);
                    r.w = std::max(0.01f, std::abs(x1 - x0));
                    r.h = std::max(0.01f, std::abs(y1 - y0));
                    layer->dest = r;
                }
            } else {
                layer->dest.x = start.x + (uv.x - dragStartUv_.x);
                layer->dest.y = start.y + (uv.y - dragStartUv_.y);
            }
            update();
            if (onChanged) onChanged();
            return;
        }
        SliceDef* slice = nullptr;
        for (SliceDef& s : project_->slices)
            if (s.id == sliceId_) slice = &s;
        if (!slice) return;
        if (mode_ == Mode::Input && slice->input.mode == RegionMode::Rect) {
            RectF r = dragStartRegion_;
            if (dragKind_ == 2) {
                // Resize in the rectangle's local (unrotated) frame, then rotate the new
                // center back into Stage space so rotated selections keep their anchor.
                const float cx = dragStartRegion_.x + dragStartRegion_.w * 0.5f;
                const float cy = dragStartRegion_.y + dragStartRegion_.h * 0.5f;
                const float rad = slice->input.rotationDeg * kPi / 180.0f;
                const float c = std::cos(rad), s = std::sin(rad);
                const float dx = uv.x - cx, dy = uv.y - cy;
                const float lx = dx * c + dy * s;
                const float ly = -dx * s + dy * c;
                float lx0 = -dragStartRegion_.w * 0.5f, lx1 = dragStartRegion_.w * 0.5f;
                float ly0 = -dragStartRegion_.h * 0.5f, ly1 = dragStartRegion_.h * 0.5f;
                const float px = std::clamp(lx, -2.0f, 2.0f);
                const float py = std::clamp(ly, -2.0f, 2.0f);
                if (dragCorner_ == 0) { lx0 = std::min(px, lx1 - 0.01f); ly0 = std::min(py, ly1 - 0.01f); }
                else if (dragCorner_ == 1) { lx1 = std::max(px, lx0 + 0.01f); ly0 = std::min(py, ly1 - 0.01f); }
                else if (dragCorner_ == 2) { lx1 = std::max(px, lx0 + 0.01f); ly1 = std::max(py, ly0 + 0.01f); }
                else { lx0 = std::min(px, lx1 - 0.01f); ly1 = std::max(py, ly0 + 0.01f); }
                const float lcx = (lx0 + lx1) * 0.5f;
                const float lcy = (ly0 + ly1) * 0.5f;
                const float ncx = cx + lcx * c - lcy * s;
                const float ncy = cy + lcx * s + lcy * c;
                r.w = lx1 - lx0;
                r.h = ly1 - ly0;
                r.x = ncx - r.w * 0.5f;
                r.y = ncy - r.h * 0.5f;
            } else {
                r.x = std::clamp(dragStartRegion_.x + (uv.x - dragStartUv_.x), 0.0f,
                                 1.0f - dragStartRegion_.w);
                r.y = std::clamp(dragStartRegion_.y + (uv.y - dragStartUv_.y), 0.0f,
                                 1.0f - dragStartRegion_.h);
            }
            slice->input.region = r;
        } else if (mode_ == Mode::Input && dragKind_ == 3 &&
                   slice->input.mode == RegionMode::Polygon) {
            if (dragCorner_ >= 0 &&
                static_cast<size_t>(dragCorner_) < slice->input.polygon.size()) {
                slice->input.polygon[static_cast<size_t>(dragCorner_)] =
                    Point2f{std::clamp(uv.x, -2.0f, 3.0f), std::clamp(uv.y, -2.0f, 3.0f)};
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
            if (dragKind_ == 2) {
                const Point2f warp = inverseOut(slice->output, uv.x, uv.y);
                slice->output.perspective[static_cast<size_t>(dragCorner_)] = warp;
            } else {
                slice->output.x = dragStartOutX_ + (uv.x - dragStartUv_.x);
                slice->output.y = dragStartOutY_ + (uv.y - dragStartUv_.y);
            }
        }
        update();
        if (onChanged) onChanged();
    }

    void mouseReleaseEvent(QMouseEvent*) override { dragKind_ = 0; }

private:
    QRectF fittedRect() const {
        const Image* image = mode_ == Mode::Output ? screen_ : stage_;
        const float aspect = image && image->valid()
                                 ? static_cast<float>(image->width) / image->height
                                 : 16.0f / 9.0f;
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
    QPointF uvToWidget(Point2f uv, const QRectF& area) const {
        return QPointF(area.left() + uv.x * area.width(), area.top() + uv.y * area.height());
    }
    Point2f widgetToUv(QPointF p, const QRectF& area) const {
        return Point2f{static_cast<float>((p.x() - area.left()) / area.width()),
                       static_cast<float>((p.y() - area.top()) / area.height())};
    }

    Mode mode_;
    StageProject* project_ = nullptr;
    const Image* stage_ = nullptr;
    const Image* screen_ = nullptr;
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
    bool dragKeepAspect_ = false;
    std::vector<Point2f> dragStartPolygon_;
    float dragStartOutX_ = 0.0f;
    float dragStartOutY_ = 0.0f;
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
    refreshDisplays();
    syncRuntime();
    refreshAllLists();
    startUpdates();
}

StageEditorWidget::~StageEditorWidget() {
    stopUpdates();
    shutdownOutputs();
    if (publishRonaOutput_) RonaOutputPublisher::instance().configure(false);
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
        "Switch Stage (seperti Scene OBS). Edit nama untuk rename Stage aktif."));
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
    for (const auto& [label, ratio] : aspectPresets()) {
        aspectCombo_->addItem(QString::fromLatin1(label), ratio);
    }
    aspectCombo_->setToolTip(QStringLiteral(
        "Aspect ratio Stage (mis. 16:9 atau 1.777). Ubah Width atau Height saja; "
        "dimensi lainnya terisi otomatis sesuai aspect ratio."));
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
    canvasWidthSpin_->setToolTip(QStringLiteral("Stage width — height mengikuti aspect ratio"));
    canvasHeightSpin_ = new QSpinBox(page);
    canvasHeightSpin_->setRange(d::kMinCanvasSize, d::kMaxCanvasSize);
    canvasHeightSpin_->setKeyboardTracking(false);
    canvasHeightSpin_->setValue(initialH);
    canvasHeightSpin_->setToolTip(QStringLiteral("Stage height — width mengikuti aspect ratio"));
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
    };
    leftPanel->addWidget(stageList_, 1);
    // OBS-style source controls: Add Source at the bottom-left under the layer list.
    auto* addSourceButton = new QPushButton(QStringLiteral("+ Add Source"), page);
    addSourceButton->setToolTip(QStringLiteral(
        "Seperti OBS: pilih jenis source (Rona, Spout, NDI, Media, Web) lalu tambahkan "
        "ke Stage aktif."));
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

    auto* layerProps = new QGroupBox(QStringLiteral("Stage Layer — Transform (OBS)"), page);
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

    connect(canvasWidthSpin_, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int v) {
        StageDef* stage = activeStagePtr();
        if (!stage) return;
        const int width = std::clamp(v, d::kMinCanvasSize, d::kMaxCanvasSize);
        stage->canvasWidth = width;
        if (updatingCanvasSize_) return;
        updatingCanvasSize_ = true;
        const int height = std::clamp(
            static_cast<int>(std::lround(static_cast<double>(width) / canvasAspect_)),
            d::kMinCanvasSize, d::kMaxCanvasSize);
        stage->canvasHeight = height;
        setSilently(canvasHeightSpin_, height);
        updatingCanvasSize_ = false;
    });
    connect(canvasHeightSpin_, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int v) {
        StageDef* stage = activeStagePtr();
        if (!stage) return;
        const int height = std::clamp(v, d::kMinCanvasSize, d::kMaxCanvasSize);
        stage->canvasHeight = height;
        if (updatingCanvasSize_) return;
        updatingCanvasSize_ = true;
        const int width = std::clamp(
            static_cast<int>(std::lround(static_cast<double>(height) * canvasAspect_)),
            d::kMinCanvasSize, d::kMaxCanvasSize);
        stage->canvasWidth = width;
        setSilently(canvasWidthSpin_, width);
        updatingCanvasSize_ = false;
    });
    auto applyAspectFromCombo = [this]() {
        double ratio = 0.0;
        if (!parseAspectText(aspectCombo_->currentText(), ratio)) {
            aspectCombo_->setEditText(aspectLabel(canvasAspect_));
            return;
        }
        canvasAspect_ = ratio;
        if (StageDef* stage = activeStagePtr()) {
            updatingCanvasSize_ = true;
            const int height = std::clamp(stage->canvasHeight, d::kMinCanvasSize, d::kMaxCanvasSize);
            const int width = std::clamp(
                static_cast<int>(std::lround(static_cast<double>(height) * canvasAspect_)),
                d::kMinCanvasSize, d::kMaxCanvasSize);
            stage->canvasWidth = width;
            setSilently(canvasWidthSpin_, width);
            setSilently(canvasHeightSpin_, height);
            updatingCanvasSize_ = false;
        }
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
            if (stageCanvas_) stageCanvas_->setSelectedLayer(selectedLayerId_);
        } else if (chosen == deleteLayer) {
            onDeleteLayer();
        }
    });
    stageCanvas_->onSelectLayer = [this](uint64_t id) { selectLayer(id); };
    stageCanvas_->onChanged = [this] { refreshLayerProperties(); };

    auto bindLayerSpin = [this](QDoubleSpinBox* spin, std::function<void(LayerDef&, float)> apply) {
        connect(spin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                [this, apply](double v) {
                    if (LayerDef* layer = selectedLayer()) {
                        apply(*layer, static_cast<float>(v));
                        if (stageCanvas_) {
                            stageCanvas_->setSelectedLayer(selectedLayerId_);
                        }
                    }
                });
    };
    connect(layerX_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double v) {
        StageDef* stage = activeStagePtr();
        LayerDef* layer = selectedLayer();
        if (stage && layer)
            layer->dest.x = static_cast<float>(v) / std::max(1, stage->canvasWidth);
    });
    connect(layerY_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double v) {
        StageDef* stage = activeStagePtr();
        LayerDef* layer = selectedLayer();
        if (stage && layer)
            layer->dest.y = static_cast<float>(v) / std::max(1, stage->canvasHeight);
    });
    connect(layerW_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double v) {
        StageDef* stage = activeStagePtr();
        LayerDef* layer = selectedLayer();
        if (stage && layer)
            layer->dest.w = std::max(0.005f, static_cast<float>(v) /
                                                std::max(1, stage->canvasWidth));
    });
    connect(layerH_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double v) {
        StageDef* stage = activeStagePtr();
        LayerDef* layer = selectedLayer();
        if (stage && layer)
            layer->dest.h = std::max(0.005f, static_cast<float>(v) /
                                                std::max(1, stage->canvasHeight));
    });
    bindLayerSpin(layerOpacity_, [](LayerDef& l, float v) { l.opacity = std::clamp(v, 0.0f, 1.0f); });
    bindLayerSpin(layerRotation_, [](LayerDef& l, float v) { l.rotationDeg = v; });
    auto bindCropSpin = [this](QDoubleSpinBox* spin, float CropDef::*field,
                               float CropDef::*other) {
        connect(spin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                [this, field, other](double v) {
                    if (LayerDef* layer = selectedLayer()) {
                        const float maxValue =
                            std::max(0.0f, d::kMaxCrop - layer->crop.*other);
                        layer->crop.*field =
                            std::clamp(static_cast<float>(v) / 100.0f, 0.0f, maxValue);
                        if (stageCanvas_) {
                            stageCanvas_->setSelectedLayer(selectedLayerId_);
                            stageCanvas_->update();
                        }
                    }
                });
    };
    bindCropSpin(layerCropL_, &CropDef::left, &CropDef::right);
    bindCropSpin(layerCropR_, &CropDef::right, &CropDef::left);
    bindCropSpin(layerCropT_, &CropDef::top, &CropDef::bottom);
    bindCropSpin(layerCropB_, &CropDef::bottom, &CropDef::top);
    connect(fitButton, &QPushButton::clicked, this, [this] {
        StageDef* stage = activeStagePtr();
        LayerDef* layer = selectedLayer();
        if (!stage || !layer) return;
        fitLayerToStage(*layer, *stage, runtime_);
        refreshLayerProperties();
        if (stageCanvas_) stageCanvas_->update();
    });
    connect(stretchButton, &QPushButton::clicked, this, [this] {
        if (LayerDef* layer = selectedLayer()) {
            stretchLayerToStage(*layer);
            refreshLayerProperties();
            if (stageCanvas_) stageCanvas_->update();
        }
    });
    connect(centerButton, &QPushButton::clicked, this, [this] {
        if (LayerDef* layer = selectedLayer()) {
            centerLayerInStage(*layer);
            refreshLayerProperties();
            if (stageCanvas_) stageCanvas_->update();
        }
    });
    connect(rotateButton, &QPushButton::clicked, this, [this] {
        if (LayerDef* layer = selectedLayer()) {
            layer->rotationDeg = std::fmod(layer->rotationDeg + 90.0f, 360.0f);
            refreshLayerProperties();
            if (stageCanvas_) stageCanvas_->update();
        }
    });
    connect(flipHButton, &QPushButton::clicked, this, [this] {
        if (LayerDef* layer = selectedLayer()) {
            layer->flipH = !layer->flipH;
            refreshLayerProperties();
            if (stageCanvas_) stageCanvas_->update();
        }
    });
    connect(resetCropButton, &QPushButton::clicked, this, [this] {
        if (LayerDef* layer = selectedLayer()) {
            layer->crop = CropDef{};
            refreshLayerProperties();
            if (stageCanvas_) stageCanvas_->update();
        }
    });
    connect(layerBlend_, QOverload<int>::of(&QComboBox::activated), this, [this](int) {
        if (LayerDef* layer = selectedLayer())
            layer->blend = static_cast<BlendMode>(layerBlend_->currentData().toInt());
    });
    connect(layerVisible_, &QCheckBox::toggled, this, [this](bool on) {
        if (LayerDef* layer = selectedLayer()) layer->visible = on;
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
    layout->addWidget(inputCanvas_, 1);

    auto* props = new QGroupBox(QStringLiteral("Input Selection (from Stage)"), page);
    props->setMinimumWidth(260);
    props->setMaximumWidth(320);
    auto* form = new QFormLayout(props);
    inputSliceLabel_ = new QLabel(QStringLiteral("No slice selected"), props);
    form->addRow(inputSliceLabel_);
    inMode_ = new QComboBox(props);
    inMode_->addItem(QStringLiteral("Rect"), static_cast<int>(RegionMode::Rect));
    inMode_->addItem(QStringLiteral("Polygon"), static_cast<int>(RegionMode::Polygon));
    form->addRow(QStringLiteral("Region Mode"), inMode_);
    inX_ = makeSpin(props, -2.0, 3.0, 0.01);
    inY_ = makeSpin(props, -2.0, 3.0, 0.01);
    inW_ = makeSpin(props, 0.01, 4.0, 0.01);
    inH_ = makeSpin(props, 0.01, 4.0, 0.01);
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
    auto* resetRegion = new QPushButton(QStringLiteral("Reset Region (Full Stage)"), props);
    form->addRow(resetRegion);
    layout->addWidget(props);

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
    inputCanvas_->onChanged = [this] { refreshProperties(); };

    auto bindInputSpin = [this](QDoubleSpinBox* spin, std::function<void(InputSelection&, float)> apply) {
        connect(spin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                [this, apply](double v) {
                    if (SliceDef* s = selectedSlice()) {
                        apply(s->input, static_cast<float>(v));
                        if (inputCanvas_) inputCanvas_->update();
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
        refreshProperties();
        if (inputCanvas_) inputCanvas_->update();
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
    });
    connect(inStageLayer_, QOverload<int>::of(&QComboBox::activated), this, [this](int) {
        SliceDef* s = selectedSlice();
        if (!s || !inStageLayer_) return;
        s->input.stageLayerId = inStageLayer_->currentData().toULongLong();
        refreshProperties();
        if (inputCanvas_) inputCanvas_->update();
    });
    bindInputSpin(inX_, [](InputSelection& in, float v) { in.region.x = v; });
    bindInputSpin(inY_, [](InputSelection& in, float v) { in.region.y = v; });
    bindInputSpin(inW_, [](InputSelection& in, float v) { in.region.w = std::max(0.01f, v); });
    bindInputSpin(inH_, [](InputSelection& in, float v) { in.region.h = std::max(0.01f, v); });
    bindInputSpin(inRotation_, [](InputSelection& in, float v) { in.rotationDeg = v; });
    connect(inBypass_, &QCheckBox::toggled, this, [this](bool on) {
        if (SliceDef* s = selectedSlice()) s->input.bypass = on;
        refreshSummary();
    });
    connect(inSolo_, &QCheckBox::toggled, this, [this](bool on) {
        if (SliceDef* s = selectedSlice()) s->input.solo = on;
        refreshSummary();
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
    });
    connect(resetRegion, &QPushButton::clicked, this, [this] {
        SliceDef* s = selectedSlice();
        if (!s) return;
        s->input.mode = RegionMode::Rect;
        s->input.region = RectF{0.0f, 0.0f, 1.0f, 1.0f};
        s->input.polygon.clear();
        s->input.rotationDeg = 0.0f;
        refreshProperties();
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

    outputCanvas_ = new StageCanvasWidget(StageCanvasWidget::Mode::Output, page);
    outputCanvas_->setProject(&project_);
    outputCanvas_->setCalibration(project_.showCalibration);
    layout->addWidget(outputCanvas_, 1);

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
    outputCanvas_->onSelectSlice = [this](uint64_t id) { selectSlice(id); };
    outputCanvas_->onChanged = [this] { refreshProperties(); };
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
                        if (outputCanvas_) outputCanvas_->update();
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
        if (ScreenDef* s = selectedScreen()) s->width = std::max(16, v);
    });
    connect(screenHeight_, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int v) {
        if (ScreenDef* s = selectedScreen()) s->height = std::max(16, v);
    });
    connect(screenEnabled_, &QCheckBox::toggled, this, [this](bool on) {
        if (ScreenDef* s = selectedScreen()) s->enabled = on;
    });
    connect(screenTestMode_, QOverload<int>::of(&QComboBox::activated), this, [this](int) {
        if (ScreenDef* s = selectedScreen()) {
            screenDiagnostics_[s->id].mode =
                static_cast<TestPatternMode>(screenTestMode_->currentData().toInt());
            if (outputCanvas_) outputCanvas_->update();
        }
    });
    connect(renderInfoCheck_, &QCheckBox::toggled, this, [this](bool on) {
        if (ScreenDef* s = selectedScreen()) {
            screenDiagnostics_[s->id].renderInfo = on;
            if (outputCanvas_) outputCanvas_->update();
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
            if (outputCanvas_) outputCanvas_->update();
        }
    });
    connect(meshBezier_, &QCheckBox::toggled, this, [this](bool on) {
        if (SliceDef* s = selectedSlice()) {
            s->output.mesh.bezier = on;
            if (outputCanvas_) outputCanvas_->update();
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
    selectedScreenId_ = project_.displays.empty() ? 0 : project_.displays.front().id;
    selectedSliceId_ = 0;
    for (const SliceDef& s : project_.slices)
        if (s.screenId == selectedScreenId_) {
            selectedSliceId_ = s.id;
            break;
        }
    selectedLayerId_ = 0;
    if (const StageDef* stage = activeStage(project_)) {
        if (!stage->layers.empty()) selectedLayerId_ = stage->layers.front().id;
        if (canvasWidthSpin_) setSilently(canvasWidthSpin_, stage->canvasWidth);
        if (canvasHeightSpin_) setSilently(canvasHeightSpin_, stage->canvasHeight);
        canvasAspect_ = static_cast<double>(stage->canvasWidth) /
                        static_cast<double>(std::max(1, stage->canvasHeight));
        if (aspectCombo_) {
            const QSignalBlocker block(aspectCombo_);
            aspectCombo_->setEditText(aspectLabel(canvasAspect_));
        }
    }
    if (stageCanvas_) {
        stageCanvas_->setProject(&project_);
        stageCanvas_->setSelectedLayer(selectedLayerId_);
    }
    if (inputCanvas_) inputCanvas_->setProject(&project_);
    if (outputCanvas_) outputCanvas_->setProject(&project_);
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
            aspectCombo_->setEditText(aspectLabel(canvasAspect_));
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
                break;
            }
        }
    }
    if (!changed) return;
    refreshSliceLists();
    refreshProperties();
    refreshSummary();
    if (outputCanvas_) outputCanvas_->update();
}

void StageEditorWidget::selectLayer(uint64_t layerId) {
    selectedLayerId_ = layerId;
    if (stageCanvas_) stageCanvas_->setSelectedLayer(layerId);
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

    auto fillList = [this](QListWidget* list) {
        if (!list) return;
        const QSignalBlocker block(list);
        list->clear();
        for (const ScreenDef& screen : project_.displays) {
            auto* screenItem = new QListWidgetItem(
                QStringLiteral("Screen: %1  [%2]  %3x%4")
                    .arg(QString::fromStdString(screen.name))
                    .arg(QString::fromLatin1(screenOutputLabel(screen.outputType)))
                    .arg(screen.width)
                    .arg(screen.height));
            screenItem->setData(Qt::UserRole, static_cast<qulonglong>(screen.id));
            screenItem->setData(Qt::UserRole + 1, static_cast<qulonglong>(0));
            list->addItem(screenItem);
            for (const SliceDef& slice : project_.slices) {
                if (slice.screenId != screen.id) continue;
                auto* sliceItem = new QListWidgetItem(
                    QStringLiteral("    Slice: %1%2")
                        .arg(QString::fromStdString(slice.name))
                        .arg(slice.enabled ? QString() : QStringLiteral(" (off)")));
                sliceItem->setData(Qt::UserRole, static_cast<qulonglong>(screen.id));
                sliceItem->setData(Qt::UserRole + 1, static_cast<qulonglong>(slice.id));
                list->addItem(sliceItem);
                if (slice.id == selectedSliceId_) list->setCurrentItem(sliceItem);
            }
        }
    };
    fillList(inputList_);
    fillList(outputList_);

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
}

void StageEditorWidget::selectSlice(uint64_t sliceId) {
    for (const SliceDef& slice : project_.slices) {
        if (slice.id != sliceId) continue;
        selectedSliceId_ = sliceId;
        selectedScreenId_ = slice.screenId;
        break;
    }
    if (inputCanvas_) {
        inputCanvas_->setSelection(selectedScreenId_, selectedSliceId_);
        inputCanvas_->update();
    }
    if (outputCanvas_) {
        outputCanvas_->setSelection(selectedScreenId_, selectedSliceId_);
        outputCanvas_->update();
    }
    refreshSliceLists();
    refreshProperties();
}

void StageEditorWidget::selectScreen(uint64_t screenId) {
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
    if (inputCanvas_) inputCanvas_->update();
    if (outputCanvas_) {
        outputCanvas_->setSelection(selectedScreenId_, selectedSliceId_);
        outputCanvas_->update();
    }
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

    // Input tab
    if (inputSliceLabel_) {
        inputSliceLabel_->setText(slice ? QStringLiteral("Slice: %1")
                                              .arg(QString::fromStdString(slice->name))
                                        : QStringLiteral("No slice selected"));
        const InputSelection in = slice ? slice->input : InputSelection{};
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
    const CompositeStats& stats = compositor_.lastStats();
    const StageDef* stage = activeStage(project_);
    const QString stageName =
        stage ? QString::fromStdString(stage->name) : QStringLiteral("Stage");
    summaryLabel_->setText(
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
                            : QStringLiteral("sources/layers"))));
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
            if (ronaDefaultReader_->poll(fresh, sequence, stamp))
                ronaDefaultFrame_ = std::move(fresh);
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

    // Tab 1 preview (downscaled for responsive CPU editing; normalized layers unaffected).
    StageProject previewProject = project_;
    scaleStageProject(previewProject, d::kPreviewStageMaxDim);
    const StageDef* previewStage = activeStage(previewProject);
    Image previewTestCard;
    const Image* previewBase = nullptr;
    if (project_.useTestCard) {
        previewTestCard =
            makeTestCard(previewStage ? previewStage->canvasWidth : d::kPreviewStageMaxDim,
                         previewStage ? previewStage->canvasHeight : d::kPreviewStageMaxDim * 9 / 16);
        previewBase = &previewTestCard;
    } else if (project_.useRonaDefault && ronaDefaultFrame_.valid()) {
        // Rona default is stretched by renderStage to the Stage canvas dimensions.
        previewBase = &ronaDefaultFrame_;
    }
    stagePreview_ = compositor_.renderStage(previewProject, runtime_, previewBase);

    // Tab 2 preview shows the Stage raster.
    if (inputCanvas_) {
        inputCanvas_->setImages(&stagePreview_, nullptr);
        inputCanvas_->setSelection(selectedScreenId_, selectedSliceId_);
    }
    if (stageCanvas_) {
        stageCanvas_->setImages(&stagePreview_, nullptr);
        stageCanvas_->setSelectedLayer(selectedLayerId_);
    }

    // Input routing: slices that take directly from one Stage layer need isolated layer
    // rasters; render each referenced layer once per tick.
    std::map<uint64_t, Image> previewLayerRasters;
    for (const SliceDef& slice : project_.slices) {
        if (!slice.input.useStageLayer || slice.input.stageLayerId == 0) continue;
        if (previewLayerRasters.count(slice.input.stageLayerId)) continue;
        previewLayerRasters[slice.input.stageLayerId] =
            compositor_.renderStageLayer(previewProject, runtime_, slice.input.stageLayerId);
    }

    // Tab 3 preview shows the selected Screen raster (downscaled preview).
    ScreenDef* screen = selectedScreen();
    if (screen) {
        const ScreenDef previewScreen = scaledScreen(*screen, d::kPreviewScreenMaxDim);
        const TestPatternMode previewMode = screenRuntimeMode(selectedScreenId_);
        screenPreview_ = compositor_.renderScreen(
            previewProject, stagePreview_, previewScreen, project_.showCalibration,
            previewLayerRasters.empty() ? nullptr : &previewLayerRasters, previewMode);
        if (outputCanvas_) {
            outputCanvas_->setImages(nullptr, &screenPreview_);
            outputCanvas_->setSelection(selectedScreenId_, selectedSliceId_);
            const bool infoOn = screenRuntimeRenderInfo(selectedScreenId_);
            const QString infoText =
                infoOn ? QStringLiteral("%1  [%2x%3]\nMode: %4\nDraw FPS: %5")
                             .arg(QString::fromStdString(screen->name))
                             .arg(screen->width)
                             .arg(screen->height)
                             .arg(QString::fromLatin1(testPatternModeLabel(previewMode)))
                             .arg(previewFps_, 0, 'f', 1)
                       : QString();
            outputCanvas_->setRenderInfo(infoOn, infoText);
        }
    }

    // Clean output windows (actual raster, throttled to keep the CPU renderer usable).
    if (!outputs_.empty() &&
        (tickCount_ % static_cast<uint64_t>(d::kOutputThrottleTicks) == 0))
        updateOutputWindows();

    if (nowMs - lastListUpdateMs_ >= static_cast<uint64_t>(d::kStatusRefreshMs)) {
        lastListUpdateMs_ = nowMs;
        refreshStageList();
        refreshSummary();
    }
}

void StageEditorWidget::updateOutputWindows() {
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
            // Disabled/deleted screens must not keep showing a stale last frame.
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
            // Delay in ScreenDef is a real output delay: keep recent frames and present
            // the newest one that is at least delayMs old (bounded history).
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
    const StageDef* stage = activeStage(project_);
    ScreenDef screen;
    screen.id = project_.nextId++;
    screen.name = QStringLiteral("Screen %1").arg(project_.displays.size() + 1).toStdString();
    screen.outputType = ScreenOutputType::Virtual;
    screen.outputName = screen.name;
    screen.width = stage ? stage->canvasWidth : d::kCanvasWidth;
    screen.height = stage ? stage->canvasHeight : d::kCanvasHeight;
    screen.index = static_cast<int>(project_.displays.size());
    project_.displays.push_back(screen);
    normalizeProject(project_);
    selectedScreenId_ = screen.id;
    selectedSliceId_ = 0;
    refreshSliceLists();
    refreshProperties();
    refreshSummary();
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
    project_.slices.push_back(slice);
    normalizeProject(project_);
    selectedSliceId_ = slice.id;
    refreshSliceLists();
    refreshProperties();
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
        outputs_[displayId] = window;
    } else {
        window->setDisplayName(QString::fromStdString(screen->name));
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
        this, QStringLiteral("Open Rona Stage Mapping"), QString(),
        QStringLiteral("Rona Stage Mapping (*.rsm)"));
    if (path.isEmpty()) return;
    loadProjectFile(path);
}

void StageEditorWidget::onSaveFile(bool saveAs) {
    QString path = QString::fromStdString(rsmPath_);
    if (saveAs || path.isEmpty()) {
        path = QFileDialog::getSaveFileName(this, QStringLiteral("Save Rona Stage Mapping"),
                                            QStringLiteral("Untitled.rsm"),
                                            QStringLiteral("Rona Stage Mapping (*.rsm)"));
        if (path.isEmpty()) return;
        if (!path.endsWith(QStringLiteral(".rsm"), Qt::CaseInsensitive))
            path += QStringLiteral(".rsm");
    }
    saveProjectFile(path);
}

} // namespace rona::stage
