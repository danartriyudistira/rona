#include "spout_receiver.h"

#include "stage_mapping/defaults.h"

#include <vector>

#if defined(RONA_STAGE_HAVE_SPOUT) && defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11.h>
#include <d3dcompiler.h>
#include "SpoutDX.h"
#endif

namespace rona::stage {

#if defined(RONA_STAGE_HAVE_SPOUT) && defined(_WIN32)

struct SpoutReceiver::Impl {
    spoutDX dx;
    std::vector<uint8_t> pixels;
    unsigned int width = 0;
    unsigned int height = 0;
    long lastFrame = 0;
    bool hasFrameNumber = false;
    bool opened = false;
};

bool SpoutReceiver::available() { return true; }

std::vector<std::string> SpoutReceiver::enumerateSenders() {
    std::vector<std::string> names;
    spoutDX dx;
    if (!dx.OpenDirectX11()) return names;
    const int count = dx.GetSenderCount();
    for (int i = 0; i < count; ++i) {
        char name[256] = {};
        if (dx.GetSender(i, name, 256) && name[0]) names.emplace_back(name);
    }
    dx.CloseDirectX11();
    return names;
}

SpoutReceiver::SpoutReceiver(const std::string& senderName) : senderName_(senderName) {
    auto impl = std::make_unique<Impl>();
    if (!impl->dx.OpenDirectX11()) {
        status_ = "Spout: Direct3D 11 unavailable";
        return;
    }
    impl->dx.SetReceiverName(senderName_.empty() ? nullptr : senderName_.c_str());
    impl->opened = true;
    status_ = "Spout: waiting for sender";
    impl_ = std::move(impl);
}

SpoutReceiver::~SpoutReceiver() { close(); }

void SpoutReceiver::close() {
    if (impl_) {
        impl_->dx.ReleaseReceiver();
        impl_->dx.CloseDirectX11();
        impl_.reset();
    }
}

bool SpoutReceiver::receive(Image& out) {
    if (!impl_) return false;
    // First pass discovers the sender dimensions / allocates staging textures; subsequent
    // passes copy a new frame into the CPU buffer.
    if (impl_->pixels.empty() || impl_->width == 0 || impl_->height == 0) {
        impl_->dx.ReceiveImage(nullptr, 0, 0, false, false);
        const unsigned int w = impl_->dx.GetSenderWidth();
        const unsigned int h = impl_->dx.GetSenderHeight();
        if (w == 0 || h == 0 || w > static_cast<unsigned int>(defaults::kMaxFrameWidth) ||
            h > static_cast<unsigned int>(defaults::kMaxFrameHeight)) {
            status_ = "Spout: waiting for sender";
            return false;
        }
        impl_->width = w;
        impl_->height = h;
        impl_->pixels.resize(static_cast<size_t>(w) * h * 4);
        status_ = "Spout: connected (receiving)";
        return false;
    }
    if (!impl_->dx.ReceiveImage(impl_->pixels.data(), impl_->width, impl_->height, false, false)) {
        impl_->pixels.clear();
        impl_->width = 0;
        impl_->height = 0;
        impl_->hasFrameNumber = false;
        status_ = "Spout: sender closed / not found";
        return false;
    }
    const long frame = impl_->dx.GetSenderFrame();
    if (impl_->hasFrameNumber && frame == impl_->lastFrame) return false;
    impl_->lastFrame = frame;
    impl_->hasFrameNumber = true;
    out.width = static_cast<int>(impl_->width);
    out.height = static_cast<int>(impl_->height);
    out.rgba = impl_->pixels;
    status_ = "Spout: live";
    return true;
}

#else

struct SpoutReceiver::Impl {};

bool SpoutReceiver::available() { return false; }

std::vector<std::string> SpoutReceiver::enumerateSenders() { return {}; }

SpoutReceiver::SpoutReceiver(const std::string& senderName) : senderName_(senderName) {
    status_ = "Spout SDK not built (use shared-memory bridge or Dummy Pattern)";
}

SpoutReceiver::~SpoutReceiver() = default;

void SpoutReceiver::close() { impl_.reset(); }

bool SpoutReceiver::receive(Image&) { return false; }

#endif

} // namespace rona::stage
