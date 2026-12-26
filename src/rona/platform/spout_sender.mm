// macOS video-sharing backend: publishes the final composition frame with Syphon
// (SyphonMetalServer from the Syphon framework staged with OBS). Implements the same
// platform::SpoutSender facade that the Windows build backs with Spout2, so
// composition_source/main/preferences/mcp stay platform-neutral.

#include "rona/platform/spout_sender.h"

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <Syphon/SyphonMetalServer.h>

#if defined(RONA_HAVE_OBS) && defined(RONA_HAVE_SYPHON)
#include <graphics/graphics.h>
#endif

#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <utility>

namespace rona::platform {

struct SpoutSender::Impl {
    id<MTLDevice> device = nil;
    SyphonMetalServer* server = nil;
    id<MTLCommandQueue> queue = nil;
    bool open = false;
    std::string openName;
    int width = 0;
    int height = 0;
    unsigned long long frames = 0;
};

SpoutSender& SpoutSender::instance() {
    // Process-lifetime: static destruction would run after libobs tears down its Metal
    // device, and releasing Syphon/Metal resources then is unsafe.
    static SpoutSender* sender = new SpoutSender();
    return *sender;
}

bool SpoutSender::supported() {
#if defined(RONA_HAVE_OBS) && defined(RONA_HAVE_SYPHON)
    return NSClassFromString(@"SyphonMetalServer") != nil;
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
#if defined(RONA_HAVE_OBS) && defined(RONA_HAVE_SYPHON)
    if (!enabled_) {
        // Disabling while the composition is idle never reaches send(): retire the Syphon
        // server here so receivers see it disappear immediately.
        closeLocked();
    } else if (impl_ && impl_->open && impl_->openName != requestedName_ && impl_->device) {
        // Renaming while idle: recreate the server on the same Metal device so Syphon
        // clients see the new name without waiting for the next rendered frame.
        closeLocked();
        NSString* serverName = [NSString stringWithUTF8String:requestedName_.c_str()];
        if (!serverName) serverName = @"Rona Output";
        SyphonMetalServer* server = [[SyphonMetalServer alloc] initWithName:serverName
                                                                     device:impl_->device
                                                                    options:nil];
        id<MTLCommandQueue> queue = server ? [impl_->device newCommandQueue] : nil;
        if (server && queue) {
            impl_->server = server;
            impl_->queue = queue;
            impl_->open = true;
            impl_->openName = requestedName_;
            impl_->frames = 0;
            lastError_.clear();
        } else {
            if (server) [server stop];
            lastError_ = "Syphon could not rename the Metal server";
        }
    }
#endif
    // When enabled and not yet open, the server still opens on the next rendered frame.
}

void SpoutSender::stop() {
    std::lock_guard<std::mutex> lock(mutex_);
    enabled_ = false;
}

bool SpoutSender::send(gs_texture_t* texture, int width, int height) {
    std::lock_guard<std::mutex> lock(mutex_);
#if defined(RONA_HAVE_OBS) && defined(RONA_HAVE_SYPHON)
    if (!enabled_) {
        closeLocked();
        return false;
    }
    if (!texture || width <= 0 || height <= 0) return false;
    if (!impl_) impl_ = new Impl();

    // Both calls return unretained libobs-metal objects; the texture stays alive for the
    // duration of this render callback and Syphon copies out of it before we return.
    id<MTLTexture> source = (__bridge id<MTLTexture>)gs_texture_get_obj(texture);
    if (!source) {
        lastError_ = "Composition texture is not a Metal texture";
        if (std::getenv("RONA_SYPHON_DEBUG")) std::fprintf(stderr, "rona-syphon: %s\n", lastError_.c_str());
        return false;
    }
    id<MTLDevice> device = source.device;
    if (!device) device = (__bridge id<MTLDevice>)gs_get_device_obj();
    if (!device) {
        lastError_ = "No Metal device";
        closeLocked();
        return false;
    }

    if (!impl_->open || impl_->openName != requestedName_) {
        closeLocked();
        NSString* serverName = [NSString stringWithUTF8String:requestedName_.c_str()];
        if (!serverName) serverName = @"Rona Output";
        // ARC would normally keep a local strong reference, but explicit alloc/init into
        // the impl field makes ownership obvious across the C++ struct boundary.
        SyphonMetalServer* server = [[SyphonMetalServer alloc] initWithName:serverName
                                                                     device:device
                                                                    options:nil];
        if (!server) {
            lastError_ = "Syphon could not create the Metal server";
            if (std::getenv("RONA_SYPHON_DEBUG")) std::fprintf(stderr, "rona-syphon: %s\n", lastError_.c_str());
            return false;
        }
        id<MTLCommandQueue> queue = [device newCommandQueue];
        if (!queue) {
            [server stop];
            lastError_ = "Syphon could not create a Metal command queue";
            return false;
        }
        impl_->device = device;
        impl_->server = server;
        impl_->queue = queue;
        impl_->open = true;
        impl_->openName = requestedName_;
        impl_->frames = 0;
        if (std::getenv("RONA_SYPHON_DEBUG"))
            std::fprintf(stderr, "rona-syphon: server '%s' opened (pixelFormat=%lu)\n",
                         requestedName_.c_str(), (unsigned long)source.pixelFormat);
    }

    // OBS encodes the canvas render into its own deferred Metal command buffer and only
    // commits it at the end of the frame. Flush those pending commands first so the texture
    // we hand to Syphon contains this frame (not uninitialised GPU memory on the first
    // publish, which showed as magenta while idle).
    gs_flush();
    // gs_flush only submits the OBS command buffer; the GPU may still be rendering into the
    // canvas texture when Syphon's own MTLCommandQueue copies it, which showed as random
    // black frames in Syphon clients. Force completion of the OBS queue with a tiny 2x2
    // region copy + synchronous stage readback before publishing on the separate queue.
    static gs_texture_t* syncTex = nullptr;
    static gs_stagesurf_t* syncStage = nullptr;
    if (!syncTex) syncTex = gs_texture_create(2, 2, GS_RGBA, 1, nullptr, GS_RENDER_TARGET);
    if (!syncStage) syncStage = gs_stagesurface_create(2, 2, GS_RGBA);
    if (syncTex && syncStage) {
        gs_copy_texture_region(syncTex, 0, 0, texture, 0, 0, 1, 1);
        gs_stage_texture(syncStage, syncTex);
        uint8_t* syncPixels = nullptr;
        uint32_t syncLinesize = 0;
        if (gs_stagesurface_map(syncStage, &syncPixels, &syncLinesize))
            gs_stagesurface_unmap(syncStage);
    }
    id<MTLCommandBuffer> commandBuffer = [impl_->queue commandBuffer];
    if (!commandBuffer) {
        lastError_ = "Syphon could not create a Metal command buffer";
        return false;
    }
    // OBS canvas textures are stored top-row-first, which is what Metal and Syphon
    // clients expect, so the frame is published unflipped.
    [impl_->server publishFrameTexture:source
                       onCommandBuffer:commandBuffer
                           imageRegion:NSMakeRect(0, 0, width, height)
                               flipped:NO];
    [commandBuffer commit];

    impl_->width = width;
    impl_->height = height;
    ++impl_->frames;
    if (impl_->frames == 1 && std::getenv("RONA_SYPHON_DEBUG"))
        std::fprintf(stderr, "rona-syphon: first frame %dx%d published (source %lux%lu)\n", width,
                     height, (unsigned long)source.width, (unsigned long)source.height);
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
#if defined(RONA_HAVE_OBS) && defined(RONA_HAVE_SYPHON)
    if (impl_ && impl_->open) {
        [impl_->server stop];
        impl_->server = nil;
        impl_->queue = nil;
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
