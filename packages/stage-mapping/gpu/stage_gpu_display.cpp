#include "stage_gpu_display.h"

#include "stage_gpu_host.h"

#if defined(RONA_HAVE_OBS)
#include <obs.h>
#include <graphics/graphics.h>
#endif

#include <algorithm>

namespace rona::stage {

struct StageGpuDisplay::Impl {
#if defined(RONA_HAVE_OBS)
    obs_display_t* display = nullptr;
    unsigned long long handle = 0;
    DrawFn draw;
    bool enabled = true;

    static void drawCallback(void* param, uint32_t cx, uint32_t cy) {
        auto* self = static_cast<Impl*>(param);
        if (self && self->draw && cx > 0 && cy > 0)
            self->draw(static_cast<int>(cx), static_cast<int>(cy));
    }
#endif
};

StageGpuDisplay::StageGpuDisplay() : impl_(std::make_unique<Impl>()) {}

StageGpuDisplay::~StageGpuDisplay() { detach(); }

void StageGpuDisplay::setDraw(DrawFn fn) {
#if defined(RONA_HAVE_OBS)
    impl_->draw = std::move(fn);
#else
    (void)fn;
#endif
}

bool StageGpuDisplay::attach(unsigned long long nativeHandle, int width, int height,
                             unsigned int backgroundArgb) {
#if defined(RONA_HAVE_OBS)
    if (nativeHandle == 0 || width <= 0 || height <= 0) return false;
    if (!StageGpuHost::running()) return false;
    if (impl_->display && impl_->handle == nativeHandle) {
        obs_display_resize(impl_->display, static_cast<uint32_t>(width),
                           static_cast<uint32_t>(height));
        return true;
    }
    detach();
    gs_init_data info{};
#if defined(__APPLE__)
    info.window.view = reinterpret_cast<id>(nativeHandle);
#else
    info.window.hwnd = reinterpret_cast<void*>(nativeHandle);
#endif
    info.cx = static_cast<uint32_t>(width);
    info.cy = static_cast<uint32_t>(height);
    info.num_backbuffers = 1;
    info.format = GS_BGRA;
    info.zsformat = GS_ZS_NONE;
    info.adapter = 0;
    impl_->display = obs_display_create(&info, backgroundArgb);
    if (!impl_->display) return false;
    impl_->handle = nativeHandle;
    obs_display_add_draw_callback(impl_->display, &Impl::drawCallback, impl_.get());
    obs_display_set_enabled(impl_->display, impl_->enabled);
    return true;
#else
    (void)nativeHandle;
    (void)width;
    (void)height;
    (void)backgroundArgb;
    return false;
#endif
}

void StageGpuDisplay::resize(int width, int height) {
#if defined(RONA_HAVE_OBS)
    if (!impl_->display || width <= 0 || height <= 0) return;
    obs_display_resize(impl_->display, static_cast<uint32_t>(width),
                       static_cast<uint32_t>(height));
#else
    (void)width;
    (void)height;
#endif
}

void StageGpuDisplay::setBackground(unsigned int backgroundArgb) {
#if defined(RONA_HAVE_OBS)
    if (impl_->display) obs_display_set_background_color(impl_->display, backgroundArgb);
#else
    (void)backgroundArgb;
#endif
}

void StageGpuDisplay::setEnabled(bool enabled) {
#if defined(RONA_HAVE_OBS)
    impl_->enabled = enabled;
    if (impl_->display) obs_display_set_enabled(impl_->display, enabled);
#else
    (void)enabled;
#endif
}

void StageGpuDisplay::detach() {
#if defined(RONA_HAVE_OBS)
    if (!impl_->display) return;
    obs_display_remove_draw_callback(impl_->display, &Impl::drawCallback, impl_.get());
    obs_display_destroy(impl_->display);
    impl_->display = nullptr;
    impl_->handle = 0;
#endif
}

bool StageGpuDisplay::valid() const {
#if defined(RONA_HAVE_OBS)
    return impl_->display != nullptr;
#else
    return false;
#endif
}

} // namespace rona::stage
