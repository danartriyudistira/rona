#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace rona::platform {

struct AsioDeviceInfo {
    std::string name;
};

/// Minimal ASIO 2.3 host wrapper. The SDK remains external and is enabled only when
/// RONA_ASIO_SDK is configured. The callback is intentionally a raw function pointer:
/// the ASIO driver may call it from an interrupt/high-priority thread and must never
/// encounter std::function allocation or a Qt call.
class AsioBackend {
public:
    using RenderCallback = void (*)(void* user, float* const* outputs, int channels,
                                    int frames) noexcept;

    // Definition is private to the implementation file; public declaration keeps the
    // pImpl allocation independent from the external SDK headers.
    struct Impl;

    AsioBackend();
    ~AsioBackend();

    AsioBackend(const AsioBackend&) = delete;
    AsioBackend& operator=(const AsioBackend&) = delete;

    static bool available();
    static std::vector<AsioDeviceInfo> devices();

    bool open(const std::string& deviceName, double sampleRate, int requestedBufferFrames,
              RenderCallback callback, void* user);
    void close();
    bool start();
    void stop();
    bool running() const { return running_; }

    double sampleRate() const { return sampleRate_; }
    int bufferFrames() const { return bufferFrames_; }
    int outputChannels() const { return outputChannels_; }
    const std::string& deviceName() const { return deviceName_; }

private:
    Impl* impl_ = nullptr;
    bool running_ = false;
    double sampleRate_ = 0.0;
    int bufferFrames_ = 0;
    int outputChannels_ = 0;
    std::string deviceName_;
};

} // namespace rona::platform
