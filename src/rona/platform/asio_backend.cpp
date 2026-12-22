#include "rona/platform/asio_backend.h"

#if defined(RONA_HAVE_ASIO) && defined(_WIN32)

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <algorithm>
#include <array>
#include <cstring>
#include <cstdio>
#include <mutex>

#include "host/ginclude.h"
#include "common/asio.h"
#include "host/asiodrivers.h"

// Defined by the Steinberg host helper in the global namespace.
extern AsioDrivers* asioDrivers;

namespace rona::platform {

struct AsioBackend::Impl {
    static constexpr int kMaxRenderFrames = 4096;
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
    int activeInputChannels = 0;
    int activeBufferFrames = 0;
    std::array<int, 64> physicalOutputChannels{};
    std::array<std::array<float, kMaxRenderFrames>, 64> renderScratch{};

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
        for (int i = 0; i < activeOutputChannels; ++i) {
            const int slot = activeInputChannels + i;
            const int physical = buffers[slot].channelNum;
            outputs[static_cast<size_t>(physical)] =
                renderScratch[static_cast<size_t>(physical)].data();
        }
        render(user, outputs.data(), 64, activeBufferFrames);

        // ASIO drivers are allowed to expose integer PCM or float64 buffers. RONA's internal
        // mixer stays float32; convert here in the backend without allocating or locking.
        for (int channel = 0; channel < activeOutputChannels; ++channel) {
            const int bufferSlot = activeInputChannels + channel;
            const int physical = buffers[bufferSlot].channelNum;
            const float* source = renderScratch[static_cast<size_t>(physical)].data();
            void* destination = buffers[bufferSlot].buffers[index];
            switch (channelInfo[bufferSlot].type) {
            case ASIOSTFloat32LSB:
                std::memcpy(destination, source,
                            static_cast<size_t>(activeBufferFrames) * sizeof(float));
                break;
            case ASIOSTFloat64LSB: {
                auto* out = static_cast<double*>(destination);
                for (int i = 0; i < activeBufferFrames; ++i) out[i] = source[i];
                break;
            }
            case ASIOSTInt16LSB: {
                auto* out = static_cast<int16_t*>(destination);
                for (int i = 0; i < activeBufferFrames; ++i)
                    out[i] = static_cast<int16_t>(std::clamp(source[i], -1.0f, 1.0f) * 32767.0f);
                break;
            }
            case ASIOSTInt24LSB: {
                auto* out = static_cast<uint8_t*>(destination);
                for (int i = 0; i < activeBufferFrames; ++i) {
                    const int32_t sample = static_cast<int32_t>(
                        std::clamp(source[i], -1.0f, 1.0f) * 8388607.0f);
                    out[i * 3] = static_cast<uint8_t>(sample & 0xff);
                    out[i * 3 + 1] = static_cast<uint8_t>((sample >> 8) & 0xff);
                    out[i * 3 + 2] = static_cast<uint8_t>((sample >> 16) & 0xff);
                }
                break;
            }
            case ASIOSTInt32LSB: {
                auto* out = static_cast<int32_t*>(destination);
                for (int i = 0; i < activeBufferFrames; ++i)
                    out[i] = static_cast<int32_t>(std::clamp(source[i], -1.0f, 1.0f) *
                                                  2147483647.0f);
                break;
            }
            default:
                std::memset(destination, 0, static_cast<size_t>(activeBufferFrames) * 4);
                break;
            }
        }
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
                       int requestedBufferFrames, RenderCallback callback, void* user,
                       const std::vector<int>& requestedOutputs,
                       const std::vector<int>& requestedInputs) {
    close();
    std::lock_guard<std::mutex> lock(AsioRuntime::instance().mutex);
    if (!asioDrivers) asioDrivers = new AsioDrivers();
    if (!asioDrivers || deviceName.empty()) return false;

    char name[256]{};
    std::strncpy(name, deviceName.c_str(), sizeof(name) - 1);
    if (!asioDrivers->loadDriver(name)) {
        std::fprintf(stderr, "rona-asio: failed to load driver '%s'\n", name);
        return false;
    }

    ASIODriverInfo driverInfo{};
    driverInfo.asioVersion = 2;
    driverInfo.sysRef = nullptr;
    if (ASIOInit(&driverInfo) != ASE_OK) {
        std::fprintf(stderr, "rona-asio: ASIOInit failed for '%s'\n", name);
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
        std::fprintf(stderr, "rona-asio: driver inquiry failed for '%s'\n", name);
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
    if (bufferFrames_ > Impl::kMaxRenderFrames) {
        std::fprintf(stderr, "rona-asio: buffer %d exceeds backend limit %d\n", bufferFrames_,
                     Impl::kMaxRenderFrames);
        return fail();
    }
    if (impl_->granularity > 0) {
        bufferFrames_ = std::max(static_cast<int>(impl_->minBuffer),
                                 bufferFrames_ - (bufferFrames_ % impl_->granularity));
    }
    impl_->activeBufferFrames = bufferFrames_;

    std::vector<int> selectedInputs;
    const bool disableAllInputs =
        std::find(requestedInputs.begin(), requestedInputs.end(), -1) != requestedInputs.end();
    for (int channel : requestedInputs) {
        if (channel >= 0 && channel < impl_->inputChannels &&
            std::find(selectedInputs.begin(), selectedInputs.end(), channel) ==
            selectedInputs.end())
            selectedInputs.push_back(channel);
    }
    if (selectedInputs.empty() && !disableAllInputs) {
        const int count = std::min<int>(impl_->inputChannels, 64);
        for (int channel = 0; channel < count; ++channel) selectedInputs.push_back(channel);
    }
    impl_->activeInputChannels = static_cast<int>(selectedInputs.size());
    inputInfo_.clear();
    for (int i = 0; i < impl_->activeInputChannels; ++i) {
        const int physical = selectedInputs[static_cast<size_t>(i)];
        impl_->buffers[i] = {};
        impl_->buffers[i].isInput = ASIOTrue;
        impl_->buffers[i].channelNum = physical;
        impl_->channelInfo[i] = {};
        impl_->channelInfo[i].channel = physical;
        impl_->channelInfo[i].isInput = ASIOTrue;
        if (ASIOGetChannelInfo(&impl_->channelInfo[i]) != ASE_OK) return fail();
        inputInfo_.push_back({physical, true, true, impl_->channelInfo[i].name,
                              impl_->channelInfo[i].type});
    }

    std::vector<int> selectedOutputs;
    const bool disableAllOutputs =
        std::find(requestedOutputs.begin(), requestedOutputs.end(), -1) != requestedOutputs.end();
    for (int channel : requestedOutputs) {
        if (channel >= 0 && channel < impl_->outputChannels &&
            std::find(selectedOutputs.begin(), selectedOutputs.end(), channel) ==
                selectedOutputs.end())
            selectedOutputs.push_back(channel);
    }
    if (selectedOutputs.empty() && !disableAllOutputs) {
        const int count = std::min<int>(impl_->outputChannels, 64);
        for (int channel = 0; channel < count; ++channel) selectedOutputs.push_back(channel);
    }
    if (selectedOutputs.empty()) {
        std::fprintf(stderr, "rona-asio: no output channels enabled\n");
        return fail();
    }
    impl_->activeOutputChannels = static_cast<int>(selectedOutputs.size());
    outputInfo_.clear();
    outputInfo_.reserve(selectedOutputs.size());
    inputInfo_.clear();
    for (int channel = 0; channel < std::min<int>(impl_->inputChannels, 64); ++channel) {
        ASIOChannelInfo info{};
        info.channel = channel;
        info.isInput = ASIOTrue;
        if (ASIOGetChannelInfo(&info) == ASE_OK)
            inputInfo_.push_back({channel, true, true, info.name, info.type});
    }
    for (int i = 0; i < impl_->activeOutputChannels; ++i) {
        const int physical = selectedOutputs[static_cast<size_t>(i)];
        impl_->physicalOutputChannels[i] = physical;
        const int slot = impl_->activeInputChannels + i;
        impl_->buffers[slot] = {};
        impl_->buffers[slot].isInput = ASIOFalse;
        impl_->buffers[slot].channelNum = physical;
        impl_->channelInfo[slot] = {};
        impl_->channelInfo[slot].channel = physical;
        impl_->channelInfo[slot].isInput = ASIOFalse;
        if (ASIOGetChannelInfo(&impl_->channelInfo[slot]) != ASE_OK) return fail();
        outputInfo_.push_back({physical, false, true, impl_->channelInfo[slot].name,
                               impl_->channelInfo[slot].type});
    }

    impl_->callbacks.bufferSwitch = &Impl::bufferSwitch;
    impl_->callbacks.sampleRateDidChange = &Impl::sampleRateDidChange;
    impl_->callbacks.asioMessage = &Impl::asioMessage;
    impl_->callbacks.bufferSwitchTimeInfo = &Impl::bufferSwitchTimeInfo;
    impl_->render = callback;
    impl_->user = user;
    Impl::current = impl_;

    if (ASIOCreateBuffers(impl_->buffers,
                          impl_->activeInputChannels + impl_->activeOutputChannels, bufferFrames_,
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
    if (ASIOStart() != ASE_OK) {
        std::fprintf(stderr, "rona-asio: ASIOStart failed\n");
        return false;
    }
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
    outputInfo_.clear();
    inputInfo_.clear();
}

} // namespace rona::platform

#else

namespace rona::platform {
AsioBackend::AsioBackend() = default;
AsioBackend::~AsioBackend() = default;
bool AsioBackend::available() { return false; }
std::vector<AsioDeviceInfo> AsioBackend::devices() { return {}; }
bool AsioBackend::open(const std::string&, double, int, RenderCallback, void*,
                       const std::vector<int>&, const std::vector<int>&) { return false; }
void AsioBackend::close() {}
bool AsioBackend::start() { return false; }
void AsioBackend::stop() {}
}

#endif
