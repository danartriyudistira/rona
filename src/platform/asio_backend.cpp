#include "platform/asio_backend.h"

#if defined(RONA_HAVE_ASIO) && defined(_WIN32)

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <algorithm>
#include <array>
#include <cstring>
#include <mutex>

#include "host/ginclude.h"
#include "common/asio.h"
#include "host/asiodrivers.h"

// Defined by the Steinberg host helper in the global namespace.
extern AsioDrivers* asioDrivers;

namespace rona::platform {

struct AsioBackend::Impl {
    ASIOCallbacks callbacks{};
    ASIOBufferInfo buffers[64]{};
    ASIOChannelInfo channelInfo[64]{};
    ASIOInt32 inputChannels = 0;
    ASIOInt32 outputChannels = 0;
    ASIOInt32 minBuffer = 0;
    ASIOInt32 maxBuffer = 0;
    ASIOInt32 preferredBuffer = 0;
    ASIOInt32 granularity = 0;
    ASIOSampleRate rate = 48000.0;
    AsioBackend::RenderCallback render = nullptr;
    void* user = nullptr;
    int activeOutputChannels = 0;
    int activeBufferFrames = 0;

    static Impl* current;

    static void bufferSwitch(ASIOInt32 index, ASIOBool directProcess) {
        (void)directProcess;
        if (current) current->process(index);
    }

    static void sampleRateDidChange(ASIOSampleRate rate) {
        if (current) current->rate = rate;
    }

    static ASIOInt32 asioMessage(ASIOInt32 selector, ASIOInt32 value, void* message,
                                 double* opt) {
        (void)value;
        (void)message;
        (void)opt;
        if (selector == kAsioEngineVersion) return 2;
        if (selector == kAsioSelectorSupported) return 1;
        if (selector == kAsioSupportsTimeInfo) return 1;
        return 0;
    }

    static ASIOTime* bufferSwitchTimeInfo(ASIOTime* info, ASIOInt32 index,
                                          ASIOBool directProcess) {
        (void)info;
        (void)directProcess;
        if (current) current->process(index);
        return nullptr;
    }

    void process(ASIOInt32 index) noexcept {
        if (!render || activeOutputChannels <= 0) return;
        std::array<float*, 64> outputs{};
        int floatChannels = 0;
        for (int i = 0; i < activeOutputChannels; ++i) {
            ASIOChannelInfo& info = channelInfo[i];
            if (info.type != ASIOSTFloat32LSB) return;
            outputs[static_cast<size_t>(floatChannels++)] =
                static_cast<float*>(buffers[i].buffers[index]);
        }
        render(user, outputs.data(), floatChannels, activeBufferFrames);
    }
};

AsioBackend::Impl* AsioBackend::Impl::current = nullptr;

namespace {

class AsioRuntime {
public:
    static AsioRuntime& instance() {
        static AsioRuntime runtime;
        return runtime;
    }

    std::mutex mutex;
};

} // namespace

AsioBackend::AsioBackend() : impl_(new Impl()) {}

AsioBackend::~AsioBackend() {
    close();
    delete impl_;
    impl_ = nullptr;
}

bool AsioBackend::available() {
    return true; // Driver availability is determined at runtime by devices().
}

std::vector<AsioDeviceInfo> AsioBackend::devices() {
    std::vector<AsioDeviceInfo> result;
    std::lock_guard<std::mutex> lock(AsioRuntime::instance().mutex);
    if (!asioDrivers) asioDrivers = new AsioDrivers();
    if (!asioDrivers) return result;
    char names[64][256]{};
    char* ptrs[64]{};
    for (auto& name : names) ptrs[&name - names] = name;
    const int count = asioDrivers->getDriverNames(ptrs, 64);
    for (int i = 0; i < count; ++i) {
        if (ptrs[i] && *ptrs[i]) result.push_back({ptrs[i]});
    }
    return result;
}

bool AsioBackend::open(const std::string& deviceName, double requestedRate,
                       int requestedBufferFrames, RenderCallback callback, void* user) {
    close();
    std::lock_guard<std::mutex> lock(AsioRuntime::instance().mutex);
    if (!asioDrivers) asioDrivers = new AsioDrivers();
    if (!asioDrivers || deviceName.empty()) return false;

    char name[256]{};
    std::strncpy(name, deviceName.c_str(), sizeof(name) - 1);
    if (!asioDrivers->loadDriver(name)) return false;

    ASIODriverInfo driverInfo{};
    driverInfo.asioVersion = 2;
    driverInfo.sysRef = nullptr;
    if (ASIOInit(&driverInfo) != ASE_OK) {
        asioDrivers->removeCurrentDriver();
        return false;
    }

    auto fail = [&] {
        ASIOExit();
        asioDrivers->removeCurrentDriver();
        return false;
    };

    if (ASIOGetChannels(&impl_->inputChannels, &impl_->outputChannels) != ASE_OK ||
        impl_->outputChannels <= 0 ||
        ASIOGetBufferSize(&impl_->minBuffer, &impl_->maxBuffer, &impl_->preferredBuffer,
                          &impl_->granularity) != ASE_OK) {
        return fail();
    }

    ASIOSampleRate currentRate = 0.0;
    if (ASIOGetSampleRate(&currentRate) != ASE_OK || currentRate <= 0.0) currentRate = requestedRate;
    if (requestedRate > 0.0 && ASIOCanSampleRate(requestedRate) == ASE_OK) {
        if (ASIOSetSampleRate(requestedRate) == ASE_OK) currentRate = requestedRate;
    }
    impl_->rate = currentRate;
    sampleRate_ = currentRate;

    bufferFrames_ = std::clamp(requestedBufferFrames > 0 ? requestedBufferFrames
                                                         : impl_->preferredBuffer,
                               static_cast<int>(impl_->minBuffer),
                               static_cast<int>(impl_->maxBuffer));
    if (impl_->granularity > 0) {
        bufferFrames_ = std::max(static_cast<int>(impl_->minBuffer),
                                 bufferFrames_ - (bufferFrames_ % impl_->granularity));
    }
    impl_->activeBufferFrames = bufferFrames_;

    impl_->activeOutputChannels = std::min<int>(impl_->outputChannels, 64);
    for (int i = 0; i < impl_->activeOutputChannels; ++i) {
        impl_->buffers[i] = {};
        impl_->buffers[i].isInput = ASIOFalse;
        impl_->buffers[i].channelNum = i;
        impl_->channelInfo[i] = {};
        impl_->channelInfo[i].channel = i;
        impl_->channelInfo[i].isInput = ASIOFalse;
        if (ASIOGetChannelInfo(&impl_->channelInfo[i]) != ASE_OK) return fail();
    }

    impl_->callbacks.bufferSwitch = &Impl::bufferSwitch;
    impl_->callbacks.sampleRateDidChange = &Impl::sampleRateDidChange;
    impl_->callbacks.asioMessage = &Impl::asioMessage;
    impl_->callbacks.bufferSwitchTimeInfo = &Impl::bufferSwitchTimeInfo;
    impl_->render = callback;
    impl_->user = user;
    Impl::current = impl_;

    if (ASIOCreateBuffers(impl_->buffers, impl_->activeOutputChannels, bufferFrames_,
                          &impl_->callbacks) != ASE_OK) {
        Impl::current = nullptr;
        return fail();
    }

    outputChannels_ = impl_->activeOutputChannels;
    deviceName_ = deviceName;
    return true;
}

bool AsioBackend::start() {
    if (!impl_ || deviceName_.empty()) return false;
    if (ASIOStart() != ASE_OK) return false;
    running_ = true;
    return true;
}

void AsioBackend::stop() {
    if (!running_) return;
    ASIOStop();
    running_ = false;
}

void AsioBackend::close() {
    stop();
    if (!impl_ || deviceName_.empty()) return;
    std::lock_guard<std::mutex> lock(AsioRuntime::instance().mutex);
    ASIODisposeBuffers();
    ASIOExit();
    Impl::current = nullptr;
    if (asioDrivers) asioDrivers->removeCurrentDriver();
    deviceName_.clear();
    outputChannels_ = 0;
    bufferFrames_ = 0;
}

} // namespace rona::platform

#else

namespace rona::platform {
AsioBackend::AsioBackend() = default;
AsioBackend::~AsioBackend() = default;
bool AsioBackend::available() { return false; }
std::vector<AsioDeviceInfo> AsioBackend::devices() { return {}; }
bool AsioBackend::open(const std::string&, double, int, RenderCallback, void*) { return false; }
void AsioBackend::close() {}
bool AsioBackend::start() { return false; }
void AsioBackend::stop() {}
}

#endif
