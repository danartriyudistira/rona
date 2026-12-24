#include "rona/ui/preview_display.h"

#include <QFocusEvent>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QResizeEvent>
#include <QShowEvent>
#include <QWheelEvent>
#include <QTimer>
#include <QEvent>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "rona/domain/transform.h"
#include "rona/engine/composition_source.h"
#include "rona/ui/raw_presenter.h"

#if defined(RONA_HAVE_OBS)
#include <obs.h>
#include <obs-interaction.h>
#include <graphics/graphics.h>
#include <graphics/vec4.h>

namespace {

uint32_t obsModifiers(Qt::KeyboardModifiers modifiers) {
    uint32_t result = INTERACT_NONE;
    if (modifiers & Qt::ShiftModifier) result |= INTERACT_SHIFT_KEY;
    if (modifiers & Qt::ControlModifier) result |= INTERACT_CONTROL_KEY;
    if (modifiers & Qt::AltModifier) result |= INTERACT_ALT_KEY;
    return result;
}

} // namespace
#endif

namespace rona {

#if defined(RONA_HAVE_OBS)
namespace {
/// Every monitor window is presented by its own non-blocking flip-model swap chain. The
/// libobs video tick drives composition + presentation directly on the graphics thread, so
/// window focus, occlusion or multiple monitors can never serialize vblank waits.
std::vector<PreviewDisplay*> gRawDisplays;
bool gDriverRunning = false;

void renderAllRawDisplays() {
    obs_enter_graphics();
    for (PreviewDisplay* display : gRawDisplays) {
        if (display) display->renderRawFrame();
    }
    // Keep the live composition (and therefore Spout/output) advancing even when a monitor
    // dock is hidden or the UI only shows the clip Selection preview. This is a cache hit
    // whenever a visible monitor already asked for the Composition canvas this frame.
    render::renderCanvasTexture(render::CanvasKind::Composition);
    obs_leave_graphics();
}

void onObsTick(void*, float) {
    if (!gRawDisplays.empty()) renderAllRawDisplays();
}

void ensureDriverStarted() {
    if (gDriverRunning) return;
    gDriverRunning = true;
    obs_add_tick_callback(&onObsTick, nullptr);
}

void stopDriverIfIdle() {
    if (!gRawDisplays.empty() || !gDriverRunning) return;
    gDriverRunning = false;
    obs_remove_tick_callback(&onObsTick, nullptr);
}
} // namespace
#endif

PreviewDisplay::PreviewDisplay(QWidget* parent) : QWidget(parent) {
    // libobs owns the pixels of this window; Qt must not paint over them.
    setAttribute(Qt::WA_NativeWindow);
    setAttribute(Qt::WA_PaintOnScreen);
    setAttribute(Qt::WA_OpaquePaintEvent);
    setAttribute(Qt::WA_NoSystemBackground);
    setMinimumSize(160, 90);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

PreviewDisplay::~PreviewDisplay() { releaseRaw(); }

void PreviewDisplay::setSource(void* source) { source_ = source; }

void PreviewDisplay::setInteractionSource(void* source) {
#if defined(RONA_HAVE_OBS)
    if (interaction_ == source) return;
    auto* previous = static_cast<obs_source_t*>(interaction_);
    if (previous) obs_source_send_focus(previous, false);
#endif
    interaction_ = source;
    pointerInside_ = false;
    const bool interactive = source != nullptr;
    setMouseTracking(interactive);
    setFocusPolicy(interactive ? Qt::StrongFocus : Qt::NoFocus);
    setToolTip(interactive ? QStringLiteral("Interactive source — click and type here")
                           : QString());
}

bool PreviewDisplay::event(QEvent* event) {
    const bool handled = QWidget::event(event);
    // Qt recreates the native window when the widget is reparented or a dock is rebuilt.
    // The old libobs display would keep rendering into the destroyed window (offset/black),
    // so the swap chain is recreated on the next event-loop turn.
    if (event->type() == QEvent::WinIdChange && raw_) {
        QTimer::singleShot(0, this, [this] { restartDisplay(); });
    }
    return handled;
}

void PreviewDisplay::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    rawVisible_ = true;
    updateViewSize();
    ensureDisplay();
    if (raw_) {
        obs_enter_graphics();
        raw_->resize(viewW_, viewH_);
        obs_leave_graphics();
    }
}

void PreviewDisplay::hideEvent(QHideEvent* event) {
    // Hidden monitors skip presenting their swap chain; the shared composition pass keeps
    // running from the libobs tick callback so Spout/output stay live.
    rawVisible_ = false;
    QWidget::hideEvent(event);
}

void PreviewDisplay::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    updateViewSize();
    ensureDisplay();
    if (raw_) {
        bool ok = false;
        obs_enter_graphics();
        ok = raw_->resize(viewW_, viewH_);
        obs_leave_graphics();
        if (!ok) {
            releaseRaw();
            ensureRaw();
        }
    }
}

void PreviewDisplay::updateViewSize() {
    const qreal dpr = devicePixelRatioF();
    viewW_ = std::max(1, static_cast<int>(std::lround(width() * dpr)));
    viewH_ = std::max(1, static_cast<int>(std::lround(height() * dpr)));
}

core::FitRegion PreviewDisplay::canvasRegion(float viewW, float viewH) const {
    const core::FitRegion base =
        core::fitRegion(static_cast<float>(std::max(compW_, 0)),
                        static_cast<float>(std::max(compH_, 0)), viewW, viewH, fitMode_);
    if (!base.valid()) return base;
    core::FitRegion zoomed;
    zoomed.w = base.w * zoom_;
    zoomed.h = base.h * zoom_;
    // The fit region is centred in the view; zoom and pan keep that centre as the anchor.
    zoomed.x = viewW * 0.5f + panX_ - zoomed.w * 0.5f;
    zoomed.y = viewH * 0.5f + panY_ - zoomed.h * 0.5f;
    return zoomed;
}

void PreviewDisplay::setZoom(float zoom, float panX, float panY) {
    const float clamped = std::clamp(zoom, 0.1f, 10.0f);
    if (std::fabs(clamped - zoom_) < 0.0001f && std::fabs(panX - panX_) < 0.5f &&
        std::fabs(panY - panY_) < 0.5f)
        return;
    zoom_ = clamped;
    panX_ = panX;
    panY_ = panY;
    update();
}

void PreviewDisplay::resetZoom() { setZoom(1.0f, 0.0f, 0.0f); }

void PreviewDisplay::setFitMode(core::FitMode mode) {
    if (fitMode_ == mode) return;
    fitMode_ = mode;
    zoom_ = 1.0f;
    panX_ = 0.0f;
    panY_ = 0.0f;
    if (fitModeChanged_) fitModeChanged_();
    update();
}

void PreviewDisplay::setShowSafeArea(bool on) {
    if (showSafeArea_ == on) return;
    showSafeArea_ = on;
    update();
}

void PreviewDisplay::contextMenuEvent(QContextMenuEvent* event) {
    QMenu menu(this);
    auto addMode = [&](const QString& text, core::FitMode mode) {
        QAction* action = menu.addAction(text);
        action->setCheckable(true);
        action->setChecked(fitMode_ == mode);
        connect(action, &QAction::triggered, this, [this, mode] { setFitMode(mode); });
    };
    if (clipTransformMenu_) {
        menu.addSection(QStringLiteral("Clip resize"));
        const core::FitMode current = clipFitProvider_ ? clipFitProvider_() : core::FitMode::Fit;
        auto addClipMode = [&](const QString& text, core::FitMode mode) {
            QAction* action = menu.addAction(text);
            action->setCheckable(true);
            action->setChecked(current == mode);
            connect(action, &QAction::triggered, this, [this, mode] {
                if (clipFitSetter_) clipFitSetter_(mode);
            });
        };
        addClipMode(QStringLiteral("Fit (contain)"), core::FitMode::Fit);
        addClipMode(QStringLiteral("Fill (cover)"), core::FitMode::Fill);
        addClipMode(QStringLiteral("1:1 (original)"), core::FitMode::OneToOne);
        addClipMode(QStringLiteral("Stretch (canvas)"), core::FitMode::Stretch);
    } else if (monitorFitMenu_) {
        menu.addSection(QStringLiteral("Monitor view"));
        addMode(QStringLiteral("Fit (letterbox)"), core::FitMode::Fit);
        addMode(QStringLiteral("Fill (crop)"), core::FitMode::Fill);
        addMode(QStringLiteral("1:1 pixels"), core::FitMode::OneToOne);
        addMode(QStringLiteral("Stretch"), core::FitMode::Stretch);
    }
    menu.addSeparator();
    QAction* resetZoomAction = menu.addAction(
        QStringLiteral("Reset zoom/pan (100%) \u00b7 now %1%").arg(qRound(zoom_ * 100.0f)));
    resetZoomAction->setEnabled(std::fabs(zoom_ - 1.0f) > 0.001f ||
                                std::fabs(panX_) > 0.5f || std::fabs(panY_) > 0.5f);
    connect(resetZoomAction, &QAction::triggered, this, [this] { resetZoom(); });
    if (transformEditing_) {
        menu.addSeparator();
        QAction* safe = menu.addAction(QStringLiteral("Safe area (90%)"));
        safe->setCheckable(true);
        safe->setChecked(showSafeArea_);
        connect(safe, &QAction::triggered, this, [this](bool on) { setShowSafeArea(on); });
    }
    menu.exec(event->globalPos());
}

void PreviewDisplay::paintEvent(QPaintEvent*) {
    // Nothing: the swap chain attached to this HWND is painted by libobs.
}

void PreviewDisplay::setBackgroundColor(uint32_t argb) { background_ = argb; }

void PreviewDisplay::ensureDisplay() {
#if defined(RONA_HAVE_OBS)
    ensureRaw();
#endif
}

void PreviewDisplay::ensureRaw() {
#if defined(RONA_HAVE_OBS)
    if (raw_ || !isVisible() || width() <= 0 || height() <= 0) return;
    obs_enter_graphics();
    auto* presenter = new ui::RawWindowPresenter();
    const bool created = presenter->create(reinterpret_cast<void*>(winId()), viewW_, viewH_);
    if (created) {
        raw_ = presenter;
        gRawDisplays.push_back(this);
    } else {
        delete presenter;
    }
    obs_leave_graphics();
    if (created) ensureDriverStarted();
#endif
}

void PreviewDisplay::releaseRaw() {
    if (!raw_) return;
#if defined(RONA_HAVE_OBS)
    obs_enter_graphics();
    gRawDisplays.erase(std::remove(gRawDisplays.begin(), gRawDisplays.end(), this),
                       gRawDisplays.end());
    raw_->release();
    delete raw_;
    raw_ = nullptr;
    if (rawViewTr_) {
        gs_texrender_destroy(static_cast<gs_texrender_t*>(rawViewTr_));
        rawViewTr_ = nullptr;
    }
    const bool empty = gRawDisplays.empty();
    obs_leave_graphics();
    if (empty) stopDriverIfIdle();
#else
    delete raw_;
    raw_ = nullptr;
#endif
}

void PreviewDisplay::restartDisplay() {
    releaseRaw();
    rawVisible_ = isVisible();
    updateViewSize();
    ensureDisplay();
}

void PreviewDisplay::renderRawFrame() {
#if defined(RONA_HAVE_OBS)
    if (!raw_ || !raw_->valid() || !source_ || !rawVisible_) return;
    if (viewW_ <= 0 || viewH_ <= 0) return;

    // Interactive source view and transform guides are drawn with libobs into an offscreen
    // view-sized target, then copied to the window like any other frame.
    if (drawSourceOnly_ || transformEditing_) {
        if (!rawViewTr_) rawViewTr_ = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
        auto* viewTr = static_cast<gs_texrender_t*>(rawViewTr_);
        if (!viewTr) return;
        gs_texrender_reset(viewTr);
        if (!gs_texrender_begin(viewTr, viewW_, viewH_)) return;
        vec4 bg;
        vec4_set(&bg, static_cast<float>((background_ >> 16) & 0xFFu) / 255.0f,
                 static_cast<float>((background_ >> 8) & 0xFFu) / 255.0f,
                 static_cast<float>(background_ & 0xFFu) / 255.0f, 1.0f);
        gs_clear(GS_CLEAR_COLOR, &bg, 1.0f, 0);
        gs_ortho(0.0f, static_cast<float>(viewW_), 0.0f, static_cast<float>(viewH_), -100.0f,
                 100.0f);
        if (drawSourceOnly_) {
            auto* source = static_cast<obs_source_t*>(source_);
            const int sourceW = std::max(1, static_cast<int>(obs_source_get_width(source)));
            const int sourceH = std::max(1, static_cast<int>(obs_source_get_height(source)));
            const core::FitRegion region = core::fitRegion(
                static_cast<float>(sourceW), static_cast<float>(sourceH),
                static_cast<float>(viewW_), static_cast<float>(viewH_), core::FitMode::Fit);
            if (region.valid()) render::drawSourceFrame(source, region, viewW_, viewH_);
        } else if (compW_ > 0 && compH_ > 0) {
            const core::FitRegion region =
                canvasRegion(static_cast<float>(viewW_), static_cast<float>(viewH_));
            if (region.valid()) {
                const render::CanvasKind kind =
                    selectionCanvas_
                        ? render::CanvasKind::Selection
                        : (programCanvas_ ? render::CanvasKind::Program
                                          : render::CanvasKind::Composition);
                if (render::drawCompositionFrame(region, viewW_, viewH_, kind)) {
                    render::drawCanvasGuide(region, viewW_, viewH_, showSafeArea_);
                    render::drawTransformOverlay(region, viewW_, viewH_, false);
                }
            }
        }
        gs_texrender_end(viewTr);
        gs_texture_t* viewTex = gs_texrender_get_texture(viewTr);
        if (viewTex) {
            raw_->present(viewTex, 0.0f, 0.0f, static_cast<float>(viewW_),
                          static_cast<float>(viewH_), viewW_, viewH_, background_);
        }
        return;
    }

    if (compW_ <= 0 || compH_ <= 0) return;
    const core::FitRegion region =
        canvasRegion(static_cast<float>(viewW_), static_cast<float>(viewH_));
    if (!region.valid()) return;
    const render::CanvasKind kind =
        selectionCanvas_ ? render::CanvasKind::Selection
                         : (programCanvas_ ? render::CanvasKind::Program
                                           : render::CanvasKind::Composition);
    void* texture = render::renderCanvasTexture(
        kind, kind == render::CanvasKind::Selection ? viewW_ : 0);
    if (!texture) return;
    raw_->present(texture, region.x, region.y, region.w, region.h, viewW_, viewH_, background_);
#endif
}

bool PreviewDisplay::mapToSource(const QPoint& point, int32_t& x, int32_t& y) const {
#if defined(RONA_HAVE_OBS)
    auto* source = static_cast<obs_source_t*>(interaction_);
    if (!source) return false;
    const double sourceW = obs_source_get_width(source);
    const double sourceH = obs_source_get_height(source);
    if (sourceW <= 0.0 || sourceH <= 0.0 || width() <= 0 || height() <= 0) return false;

    double offsetX = 0.0;
    double offsetY = 0.0;
    double scaleX = sourceW / width();
    double scaleY = sourceH / height();

    if (interactionFitted_) {
        const double scale = std::min(width() / sourceW, height() / sourceH);
        const double drawW = sourceW * scale;
        const double drawH = sourceH * scale;
        offsetX = (width() - drawW) * 0.5;
        offsetY = (height() - drawH) * 0.5;
        scaleX = 1.0 / scale;
        scaleY = 1.0 / scale;
    }

    const double sx = (point.x() - offsetX) * scaleX;
    const double sy = (point.y() - offsetY) * scaleY;
    if (sx < 0.0 || sy < 0.0 || sx >= sourceW || sy >= sourceH) return false;
    x = static_cast<int32_t>(sx);
    y = static_cast<int32_t>(sy);
    return true;
#else
    (void)point;
    (void)x;
    (void)y;
    return false;
#endif
}

void PreviewDisplay::sendButton(QMouseEvent* event, bool up) {
#if defined(RONA_HAVE_OBS)
    auto* source = static_cast<obs_source_t*>(interaction_);
    if (!source) return;

    // Clicking the preview focuses it so subsequent typing reaches the source.
    if (!up) setFocus(Qt::MouseFocusReason);

    int32_t x = 0;
    int32_t y = 0;
    if (!mapToSource(event->position().toPoint(), x, y)) return;

    int32_t type = MOUSE_LEFT;
    if (event->button() == Qt::MiddleButton) type = MOUSE_MIDDLE;
    else if (event->button() == Qt::RightButton) type = MOUSE_RIGHT;

    obs_mouse_event obsEvent{};
    obsEvent.modifiers = obsModifiers(event->modifiers());
    obsEvent.x = x;
    obsEvent.y = y;
    obs_source_send_mouse_click(source, &obsEvent, type, up, 1);
    if (recorder_) recorder_(up ? "up" : "down", x, y, type, 0);
    event->accept();
#else
    (void)event;
    (void)up;
#endif
}

void PreviewDisplay::setTransformEditing(bool enabled) {
    transformEditing_ = enabled;
    if (enabled) {
        setMouseTracking(true);
        setFocusPolicy(Qt::StrongFocus);
        setCursor(Qt::ArrowCursor);
        setToolTip(QStringLiteral("Transform: drag to move, handles to scale"));
    } else {
        setCursor(Qt::ArrowCursor);
        setToolTip(QString());
    }
}

void PreviewDisplay::setCompositionSize(int width, int height) {
    compW_ = width;
    compH_ = height;
}

void PreviewDisplay::setTransformHandlers(TransformHandler press, TransformHandler move,
                                          TransformHandler release) {
    transformPress_ = std::move(press);
    transformMove_ = std::move(move);
    transformRelease_ = std::move(release);
}

bool PreviewDisplay::mapToComposition(const QPoint& point, float& x, float& y) const {
    if (compW_ <= 0 || compH_ <= 0 || width() <= 0 || height() <= 0) return false;
    // Same fit math as the renderer, so the gizmo and the pointer always agree.
    const core::FitRegion region =
        canvasRegion(static_cast<float>(width()), static_cast<float>(height()));
    if (!region.valid()) return false;
    x = static_cast<float>((point.x() - region.x) * compW_ / region.w);
    y = static_cast<float>((point.y() - region.y) * compH_ / region.h);
    return true;
}

void PreviewDisplay::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::MiddleButton && !interaction_) {
        // Middle-drag pans the monitor view (on top of zoom); the composition is untouched.
        panning_ = true;
        panStartPos_ = event->position().toPoint();
        panStartX_ = panX_;
        panStartY_ = panY_;
        setCursor(Qt::ClosedHandCursor);
        event->accept();
        return;
    }
    if (transformEditing_ && !interaction_ && transformPress_) {
        setFocus(Qt::MouseFocusReason);
        transformPress_(event->position(), event->modifiers(), event->button());
        event->accept();
        return;
    }
    sendButton(event, false);
}

void PreviewDisplay::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() == Qt::MiddleButton && !interaction_) {
        resetZoom();
        event->accept();
        return;
    }
    QWidget::mouseDoubleClickEvent(event);
}

void PreviewDisplay::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::MiddleButton && panning_) {
        panning_ = false;
        unsetCursor();
        event->accept();
        return;
    }
    if (transformEditing_ && !interaction_ && transformRelease_) {
        transformRelease_(event->position(), event->modifiers(), event->button());
        event->accept();
        return;
    }
    sendButton(event, true);
}

void PreviewDisplay::mouseMoveEvent(QMouseEvent* event) {
    if (panning_) {
        const QPoint delta = event->position().toPoint() - panStartPos_;
        setZoom(zoom_, panStartX_ + static_cast<float>(delta.x()),
                panStartY_ + static_cast<float>(delta.y()));
        event->accept();
        return;
    }
    if (transformEditing_ && !interaction_ && transformMove_) {
        transformMove_(event->position(), event->modifiers(), event->button());
        event->accept();
        return;
    }
#if defined(RONA_HAVE_OBS)
    auto* source = static_cast<obs_source_t*>(interaction_);
    if (!source) {
        QWidget::mouseMoveEvent(event);
        return;
    }

    int32_t x = 0;
    int32_t y = 0;
    if (mapToSource(event->position().toPoint(), x, y)) {
        obs_mouse_event obsEvent{};
        obsEvent.modifiers = obsModifiers(event->modifiers());
        obsEvent.x = x;
        obsEvent.y = y;
        obs_source_send_mouse_move(source, &obsEvent, false);
        if (recorder_) recorder_("move", x, y, 0, 0);
        pointerInside_ = true;
    } else if (pointerInside_) {
        obs_mouse_event obsEvent{};
        obs_source_send_mouse_move(source, &obsEvent, true);
        pointerInside_ = false;
    }
    event->accept();
#else
    QWidget::mouseMoveEvent(event);
#endif
}

void PreviewDisplay::leaveEvent(QEvent* event) {
#if defined(RONA_HAVE_OBS)
    auto* source = static_cast<obs_source_t*>(interaction_);
    if (source && pointerInside_) {
        obs_mouse_event obsEvent{};
        obs_source_send_mouse_move(source, &obsEvent, true);
        pointerInside_ = false;
    }
#endif
    QWidget::leaveEvent(event);
}

void PreviewDisplay::wheelEvent(QWheelEvent* event) {
#if defined(RONA_HAVE_OBS)
    auto* source = static_cast<obs_source_t*>(interaction_);
    if (!source) {
        // Monitor view zoom: keep the point under the cursor fixed while the canvas is
        // scaled on top of the current fit mode.
        const float viewW = static_cast<float>(width());
        const float viewH = static_cast<float>(height());
        if (viewW <= 0.0f || viewH <= 0.0f || compW_ <= 0 || compH_ <= 0) {
            QWidget::wheelEvent(event);
            return;
        }
        const core::FitRegion before = canvasRegion(viewW, viewH);
        if (!before.valid()) {
            QWidget::wheelEvent(event);
            return;
        }
        const float steps = static_cast<float>(event->angleDelta().y()) / 120.0f;
        const float requested = zoom_ * std::pow(1.15f, steps);
        const float next = std::clamp(requested, 0.1f, 10.0f);
        const float factor = next / zoom_;
        const QPointF cursor = event->position();
        const float centerX = before.x + before.w * 0.5f;
        const float centerY = before.y + before.h * 0.5f;
        const float newCenterX =
            static_cast<float>(cursor.x()) + (centerX - static_cast<float>(cursor.x())) * factor;
        const float newCenterY =
            static_cast<float>(cursor.y()) + (centerY - static_cast<float>(cursor.y())) * factor;
        setZoom(next, newCenterX - viewW * 0.5f, newCenterY - viewH * 0.5f);
        event->accept();
        return;
    }
    int wheelY = event->angleDelta().y();
    if (wheelY == 0) wheelY = event->pixelDelta().y();
    int32_t x = 0;
    int32_t y = 0;
    if (mapToSource(event->position().toPoint(), x, y)) {
        if (!wheelHandler_ || !wheelHandler_(wheelY)) {
            obs_mouse_event obsEvent{};
            obsEvent.modifiers = obsModifiers(event->modifiers());
            obsEvent.x = x;
            obsEvent.y = y;
            obs_source_send_mouse_wheel(source, &obsEvent, 0, event->angleDelta().y());
            if (recorder_) recorder_("wheel", x, y, 0, event->angleDelta().y());
        } else if (recorder_) {
            recorder_("wheel", x, y, 0, event->angleDelta().y());
        }
    }
    event->accept();
#else
    QWidget::wheelEvent(event);
#endif
}

void PreviewDisplay::sendKey(QKeyEvent* event, bool up) {
#if defined(RONA_HAVE_OBS)
    auto* source = static_cast<obs_source_t*>(interaction_);
    if (!source) return;

    const QByteArray text = event->text().toUtf8();
    obs_key_event obsEvent{};
    obsEvent.modifiers = obsModifiers(event->modifiers());
    obsEvent.native_modifiers = obsEvent.modifiers;
    obsEvent.text = text.isEmpty() ? nullptr : const_cast<char*>(text.constData());
    obsEvent.native_vkey = static_cast<uint32_t>(event->nativeVirtualKey());
    obsEvent.native_scancode = static_cast<uint32_t>(event->nativeScanCode());
    obs_source_send_key_click(source, &obsEvent, up);
    event->accept();
#else
    (void)event;
    (void)up;
#endif
}

void PreviewDisplay::keyPressEvent(QKeyEvent* event) { sendKey(event, false); }

void PreviewDisplay::keyReleaseEvent(QKeyEvent* event) {
    if (interaction_) {
        sendKey(event, true);
        return;
    }
    QWidget::keyReleaseEvent(event);
}

void PreviewDisplay::focusInEvent(QFocusEvent* event) {
#if defined(RONA_HAVE_OBS)
    auto* source = static_cast<obs_source_t*>(interaction_);
    if (source) obs_source_send_focus(source, true);
#endif
    QWidget::focusInEvent(event);
}

void PreviewDisplay::focusOutEvent(QFocusEvent* event) {
#if defined(RONA_HAVE_OBS)
    auto* source = static_cast<obs_source_t*>(interaction_);
    if (source) obs_source_send_focus(source, false);
#endif
    QWidget::focusOutEvent(event);
}

} // namespace rona
