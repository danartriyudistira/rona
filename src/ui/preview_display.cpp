#include "ui/preview_display.h"

#include <QFocusEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QResizeEvent>
#include <QShowEvent>
#include <QWheelEvent>

#include <algorithm>

#include "render/mix_state.h"

#if defined(RONA_HAVE_OBS)
#include <obs.h>
#include <obs-interaction.h>
#include <graphics/graphics.h>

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

PreviewDisplay::PreviewDisplay(QWidget* parent) : QWidget(parent) {
    // libobs owns the pixels of this window; Qt must not paint over them.
    setAttribute(Qt::WA_NativeWindow);
    setAttribute(Qt::WA_PaintOnScreen);
    setAttribute(Qt::WA_OpaquePaintEvent);
    setAttribute(Qt::WA_NoSystemBackground);
    setMinimumSize(160, 90);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

PreviewDisplay::~PreviewDisplay() { releaseDisplay(); }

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

void PreviewDisplay::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    ensureDisplay();
    const qreal dpr = devicePixelRatioF();
}

void PreviewDisplay::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    ensureDisplay();
    const qreal dpr = devicePixelRatioF();
#if defined(RONA_HAVE_OBS)
    if (display_) {
        obs_display_resize(display_, static_cast<uint32_t>(width() * dpr),
                           static_cast<uint32_t>(height() * dpr));
    }
#endif
}

void PreviewDisplay::paintEvent(QPaintEvent*) {
    // Nothing: the swap chain attached to this HWND is painted by libobs.
}

void PreviewDisplay::ensureDisplay() {
#if defined(RONA_HAVE_OBS)
    if (display_ || !isVisible() || width() <= 0 || height() <= 0) return;

    const qreal dpr = devicePixelRatioF();

    gs_init_data info{};
    info.window.hwnd = reinterpret_cast<void*>(winId());
    info.cx = static_cast<uint32_t>(width() * dpr);
    info.cy = static_cast<uint32_t>(height() * dpr);
    info.num_backbuffers = 1;
    info.format = GS_BGRA;
    info.zsformat = GS_ZS_NONE;
    info.adapter = 0;

    display_ = obs_display_create(&info, 0xFF101014);
    if (display_) {
        obs_display_add_draw_callback(display_, &PreviewDisplay::drawCallback, this);
    }
#endif
}

void PreviewDisplay::releaseDisplay() {
#if defined(RONA_HAVE_OBS)
    if (!display_) return;
    obs_display_remove_draw_callback(display_, &PreviewDisplay::drawCallback, this);
    obs_display_destroy(display_);
#endif
    display_ = nullptr;
}

void PreviewDisplay::drawCallback(void* param, uint32_t, uint32_t) {
#if defined(RONA_HAVE_OBS)
    auto* self = static_cast<PreviewDisplay*>(param);
    if (!self->source_) return;
    obs_source_video_render(static_cast<obs_source_t*>(self->source_));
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
    const double compAspect = static_cast<double>(compW_) / compH_;
    const double viewAspect = static_cast<double>(width()) / height();
    double drawW = width();
    double drawH = height();
    double offsetX = 0.0;
    double offsetY = 0.0;
    if (viewAspect > compAspect) {
        drawW = height() * compAspect;
        offsetX = (width() - drawW) * 0.5;
    } else {
        drawH = width() / compAspect;
        offsetY = (height() - drawH) * 0.5;
    }
    if (drawW <= 0.0 || drawH <= 0.0) return false;
    x = static_cast<float>((point.x() - offsetX) * compW_ / drawW);
    y = static_cast<float>((point.y() - offsetY) * compH_ / drawH);
    return true;
}

void PreviewDisplay::mousePressEvent(QMouseEvent* event) {
    if (transformEditing_ && !interaction_ && transformPress_) {
        setFocus(Qt::MouseFocusReason);
        transformPress_(event->position(), event->modifiers(), event->button());
        event->accept();
        return;
    }
    sendButton(event, false);
}

void PreviewDisplay::mouseReleaseEvent(QMouseEvent* event) {
    if (transformEditing_ && !interaction_ && transformRelease_) {
        transformRelease_(event->position(), event->modifiers(), event->button());
        event->accept();
        return;
    }
    sendButton(event, true);
}

void PreviewDisplay::mouseMoveEvent(QMouseEvent* event) {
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
        QWidget::wheelEvent(event);
        return;
    }
    int32_t x = 0;
    int32_t y = 0;
    if (mapToSource(event->position().toPoint(), x, y)) {
        obs_mouse_event obsEvent{};
        obsEvent.modifiers = obsModifiers(event->modifiers());
        obsEvent.x = x;
        obsEvent.y = y;
        obs_source_send_mouse_wheel(source, &obsEvent, 0, event->angleDelta().y());
        if (recorder_) recorder_("wheel", x, y, 0, event->angleDelta().y());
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
