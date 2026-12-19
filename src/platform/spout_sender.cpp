#include "platform/spout_sender.h"

#include <utility>

#if defined(RONA_HAVE_SPOUT) && defined(_WIN32)
#include <d3d11.h>
#include <graphics/graphics.h>
#include "SpoutDX.h"
#endif

namespace rona::platform {

struct SpoutSender::Impl {
#if defined(RONA_HAVE_SPOUT) && defined(_WIN32)
    spoutDX sender;
#endif
    bool open = false;
    std::string openName;
    int width = 0;
    int height = 0;
    unsigned long long frames = 0;
};

SpoutSender& SpoutSender::instance() {
    static SpoutSender sender;
    return sender;
}

bool SpoutSender::supported() {
#if defined(RONA_HAVE_SPOUT) && defined(_WIN32)
    return true;
#else
    return false;
#endif
}

SpoutSender::~SpoutSender() {
    std::lock_guard<std::mutex> lock(mutex_);
    closeLocked();
    delete impl_;
    impl_ = nullptr;
}

void SpoutSender::configure(bool enabled, const std::string& name) {
    std::lock_guard<std::mutex> lock(mutex_);
    enabled_ = enabled;
    std::string trimmed = name;
    const auto first = trimmed.find_first_not_of(" \t\r\n");
    const auto last = trimmed.find_last_not_of(" \t\r\n");
    if (first == std::string::npos) {
        trimmed.clear();
    } else {
        trimmed = trimmed.substr(first, last - first + 1);
    }
    requestedName_ = trimmed.empty() ? std::string("Rona Output") : std::move(trimmed);
    lastError_.clear();
    // The actual release happens on the render thread in send() when !enabled_.
}

void SpoutSender::stop() {
    std::lock_guard<std::mutex> lock(mutex_);
    enabled_ = false;
    lastError_.clear();
}

bool SpoutSender::send(gs_texture_t* texture, int width, int height) {
    std::lock_guard<std::mutex> lock(mutex_);
#if defined(RONA_HAVE_SPOUT) && defined(_WIN32)
    if (!enabled_) {
        closeLocked();
        return false;
    }
    if (!texture || width <= 0 || height <= 0) return false;
    if (!impl_) impl_ = new Impl();
    auto* device = static_cast<ID3D11Device*>(gs_get_device_obj());
    if (!device) {
        lastError_ = "No DirectX 11 device";
        closeLocked();
        return false;
    }
    if (!impl_->open || impl_->openName != requestedName_) {
        closeLocked();
        if (!impl_->sender.OpenDirectX11(device)) {
            lastError_ = "Spout could not open the DirectX 11 device";
            return false;
        }
        if (!impl_->sender.SetSenderName(requestedName_.c_str())) {
            impl_->sender.CloseDirectX11();
            lastError_ = "Spout rejected the sender name";
            return false;
        }
        impl_->open = true;
        impl_->openName = requestedName_;
    }
    auto* source = static_cast<ID3D11Texture2D*>(gs_texture_get_obj(texture));
    if (!source) {
        lastError_ = "Composition texture is not a DirectX 11 texture";
        return false;
    }
    if (!impl_->sender.SendTexture(source)) {
        lastError_ = "Spout SendTexture failed";
        return false;
    }
    impl_->width = width;
    impl_->height = height;
    ++impl_->frames;
    lastError_.clear();
    return true;
#else
    (void)texture;
    (void)width;
    (void)height;
    closeLocked();
    return false;
#endif
}

void SpoutSender::closeLocked() {
#if defined(RONA_HAVE_SPOUT) && defined(_WIN32)
    if (impl_ && impl_->open) {
        impl_->sender.ReleaseSender();
        impl_->sender.CloseDirectX11();
    }
#endif
    if (impl_) {
        impl_->open = false;
        impl_->openName.clear();
    }
}

SpoutSender::Status SpoutSender::status() const {
    std::lock_guard<std::mutex> lock(mutex_);
    Status result;
    result.supported = supported();
    result.enabled = enabled_;
    result.name = requestedName_;
    result.error = lastError_;
    if (impl_) {
        result.active = impl_->open && enabled_;
        if (result.active) {
            result.name = impl_->openName;
            result.width = impl_->width;
            result.height = impl_->height;
            result.frames = impl_->frames;
        }
    }
    return result;
}

} // namespace rona::platform
