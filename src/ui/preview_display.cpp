#include "ui/preview_display.h"

#include <QResizeEvent>
#include <QShowEvent>

#include "render/mix_state.h"

#if defined(RONA_HAVE_OBS)
#include <obs.h>
#include <graphics/graphics.h>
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

void PreviewDisplay::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    ensureDisplay();
    const qreal dpr = devicePixelRatioF();
    render::setOutputSize(static_cast<uint32_t>(width() * dpr), static_cast<uint32_t>(height() * dpr));
}

void PreviewDisplay::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    ensureDisplay();
    const qreal dpr = devicePixelRatioF();
    render::setOutputSize(static_cast<uint32_t>(width() * dpr), static_cast<uint32_t>(height() * dpr));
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

} // namespace rona
