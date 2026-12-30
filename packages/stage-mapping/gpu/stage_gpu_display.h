#pragma once

#include <functional>
#include <memory>

namespace rona::stage {

/// Thin wrapper around a libobs obs_display attached to a native Qt window handle.
/// The draw callback runs on the libobs graphics thread with the graphics context active,
/// mirroring RONA's PreviewDisplay.
class StageGpuDisplay {
public:
    using DrawFn = std::function<void(int width, int height)>;

    StageGpuDisplay();
    ~StageGpuDisplay();
    StageGpuDisplay(const StageGpuDisplay&) = delete;
    StageGpuDisplay& operator=(const StageGpuDisplay&) = delete;

    void setDraw(DrawFn fn);
    bool attach(unsigned long long nativeHandle, int width, int height,
                unsigned int backgroundArgb);
    void resize(int width, int height);
    void setBackground(unsigned int backgroundArgb);
    void setEnabled(bool enabled);
    void detach();
    bool valid() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace rona::stage
