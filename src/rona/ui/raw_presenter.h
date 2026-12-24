#pragma once

#include <cstdint>

namespace rona::ui {

/// Presents a libobs GS texture into a normal Win32 child/top-level HWND through a
/// dedicated flip-model DXGI swap chain with Present(0, 0).
///
/// libobs' obs_display serializes every visible display on the graphics thread through
/// Present(1, 0); with two or more monitors (preview + composition + projector output) each
/// present waits for its own vblank and the whole video tick falls to 30/20 fps. Secondary
/// monitors therefore use this non-blocking presenter and are drawn from the one primary
/// libobs display callback while the graphics context is already active.
///
/// Every method except create() must be called while the libobs graphics context is locked
/// (inside a libobs display callback / obs_enter_graphics()).
class RawWindowPresenter {
public:
    RawWindowPresenter();
    ~RawWindowPresenter();

    RawWindowPresenter(const RawWindowPresenter&) = delete;
    RawWindowPresenter& operator=(const RawWindowPresenter&) = delete;

    bool create(void* hwnd, int width, int height);
    bool resize(int width, int height);
    void release();

    /// Draws `texture` into the pixel rectangle `region` (x, y, w, h in window pixels,
    /// top-left origin) over `backgroundArgb` (0xAARRGGBB) and presents without vsync.
    bool present(void* gsTexture, float regionX, float regionY, float regionW, float regionH,
                 int viewW, int viewH, uint32_t backgroundArgb);

    bool valid() const;
    int width() const;
    int height() const;

private:
    struct Impl;
    Impl* impl_ = nullptr;
};

} // namespace rona::ui
