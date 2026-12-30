#include "ndi_receiver.h"

#include "stage_mapping/defaults.h"

#include <cstring>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mutex>
#endif

namespace rona::stage {

#if defined(_WIN32)

namespace {

struct NdiSource {
    const char* p_ndi_name;
    const char* p_url_address;
};

struct NdiFindCreate {
    bool show_local_sources;
    const char* p_groups;
    const char* p_extra_ips;
};

struct NdiRecvCreateV3 {
    NdiSource source_to_connect_to;
    int color_format; // 2 = RGBX_RGBA
    int bandwidth;    // 100 = highest
    bool allow_video_fields;
    const char* p_ndi_recv_name;
};

struct NdiVideoFrameV2 {
    int xres;
    int yres;
    int fourcc;
    int frame_rate_N;
    int frame_rate_D;
    float picture_aspect_ratio;
    int frame_format_type;
    int64_t timecode;
    uint8_t* p_data;
    int line_stride_in_bytes;
    const char* p_metadata;
    int64_t timestamp;
};

struct NdiRuntime {
    HMODULE module = nullptr;
    bool ready = false;
    bool (*initialize)() = nullptr;
    void* (*recv_create_v3)(const NdiRecvCreateV3*) = nullptr;
    void (*recv_destroy)(void*) = nullptr;
    int (*recv_capture_v3)(void*, NdiVideoFrameV2*, void*, void*, unsigned int) = nullptr;
    void (*recv_free_video_v2)(void*, NdiVideoFrameV2*) = nullptr;
    void* (*find_create_v2)(const NdiFindCreate*) = nullptr;
    const NdiSource* (*find_get_current_sources)(void*, unsigned int*) = nullptr;
    void (*find_destroy)(void*) = nullptr;
};

std::wstring widen(const std::string& text) {
    if (text.empty()) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
    if (needed <= 0) return {};
    std::wstring wide(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, wide.data(), needed);
    if (!wide.empty() && wide.back() == L'\0') wide.pop_back();
    return wide;
}

NdiRuntime& runtime() {
    static NdiRuntime rt;
    static std::once_flag once;
    std::call_once(once, [] {
        std::vector<std::wstring> candidates;
        wchar_t envBuf[MAX_PATH] = {};
        if (GetEnvironmentVariableW(L"NDI_RUNTIME_DIR", envBuf, MAX_PATH) > 0) {
            std::wstring dir(envBuf);
            if (!dir.empty() && dir.back() != L'\\' && dir.back() != L'/') dir += L'\\';
            candidates.push_back(dir + L"Processing.NDI.Lib.x64.dll");
        }
        wchar_t exePath[MAX_PATH] = {};
        if (GetModuleFileNameW(nullptr, exePath, MAX_PATH) > 0) {
            std::wstring exe(exePath);
            const size_t slash = exe.find_last_of(L"\\/");
            if (slash != std::wstring::npos)
                candidates.push_back(exe.substr(0, slash + 1) + L"Processing.NDI.Lib.x64.dll");
        }
        candidates.push_back(L"Processing.NDI.Lib.x64.dll");
        const wchar_t* common[] = {
            L"C:\\Program Files\\NDI\\NDI 6 Tools\\Runtime\\Processing.NDI.Lib.x64.dll",
            L"C:\\Program Files\\NDI\\NDI 5 Tools\\Runtime\\Processing.NDI.Lib.x64.dll",
            L"C:\\Program Files\\Resolume Arena\\Processing.NDI.Lib.x64.dll",
            L"C:\\Program Files\\Resolume Wire\\Processing.NDI.Lib.x64.dll",
            L"C:\\Program Files\\Derivative\\TouchDesigner\\bin\\Processing.NDI.Lib.x64.dll",
        };
        for (const wchar_t* path : common) candidates.push_back(path);
        for (const std::wstring& candidate : candidates) {
            HMODULE mod = LoadLibraryW(candidate.c_str());
            if (!mod) continue;
            rt.module = mod;
            rt.initialize = reinterpret_cast<bool (*)()>(GetProcAddress(mod, "NDIlib_initialize"));
            rt.recv_create_v3 = reinterpret_cast<void* (*)(const NdiRecvCreateV3*)>(
                GetProcAddress(mod, "NDIlib_recv_create_v3"));
            rt.recv_destroy =
                reinterpret_cast<void (*)(void*)>(GetProcAddress(mod, "NDIlib_recv_destroy"));
            rt.recv_capture_v3 = reinterpret_cast<int (*)(void*, NdiVideoFrameV2*, void*, void*,
                                                         unsigned int)>(
                GetProcAddress(mod, "NDIlib_recv_capture_v3"));
            rt.recv_free_video_v2 = reinterpret_cast<void (*)(void*, NdiVideoFrameV2*)>(
                GetProcAddress(mod, "NDIlib_recv_free_video_v2"));
            rt.find_create_v2 = reinterpret_cast<void* (*)(const NdiFindCreate*)>(
                GetProcAddress(mod, "NDIlib_find_create_v2"));
            rt.find_get_current_sources =
                reinterpret_cast<const NdiSource* (*)(void*, unsigned int*)>(
                    GetProcAddress(mod, "NDIlib_find_get_current_sources"));
            rt.find_destroy = reinterpret_cast<void (*)(void*)>(
                GetProcAddress(mod, "NDIlib_find_destroy"));
            if (rt.recv_create_v3 && rt.recv_destroy && rt.recv_capture_v3 &&
                rt.recv_free_video_v2 && rt.find_create_v2 && rt.find_get_current_sources &&
                rt.find_destroy && rt.initialize) {
                rt.initialize();
                rt.ready = true;
                break;
            }
            FreeLibrary(mod);
            rt = NdiRuntime{};
        }
    });
    return rt;
}

} // namespace

struct NdiReceiver::Impl {
    void* recv = nullptr;
};

bool NdiReceiver::runtimeAvailable() {
    const NdiRuntime& rt = runtime();
    return rt.ready;
}

std::vector<std::string> NdiReceiver::enumerateSources() {
    std::vector<std::string> names;
    NdiRuntime& rt = runtime();
    if (!rt.ready) return names;
    NdiFindCreate settings{true, nullptr, nullptr};
    void* finder = rt.find_create_v2(&settings);
    if (!finder) return names;
    unsigned int count = 0;
    const NdiSource* sources = rt.find_get_current_sources(finder, &count);
    for (unsigned int i = 0; i < count; ++i) {
        if (sources && sources[i].p_ndi_name && sources[i].p_ndi_name[0])
            names.emplace_back(sources[i].p_ndi_name);
    }
    rt.find_destroy(finder);
    return names;
}

NdiReceiver::NdiReceiver(const std::string& sourceName) : sourceName_(sourceName) {
    NdiRuntime& rt = runtime();
    if (!rt.ready) {
        status_ = "NDI runtime not found (install NDI Tools or use shm: bridge)";
        return;
    }
    std::string resolved = sourceName_;
    if (resolved.rfind(defaults::kSharedMemoryPrefix, 0) == 0) {
        status_ = "NDI: using shared-memory bridge";
        return;
    }
    if (resolved.empty()) {
        const auto discovered = enumerateSources();
        if (!discovered.empty()) resolved = discovered.front();
    }
    if (resolved.empty()) {
        status_ = "NDI: no source discovered";
        return;
    }
    NdiRecvCreateV3 settings{};
    settings.source_to_connect_to.p_ndi_name = resolved.c_str();
    settings.source_to_connect_to.p_url_address = nullptr;
    settings.color_format = 2; // RGBX_RGBA
    settings.bandwidth = 100;  // highest
    settings.allow_video_fields = true;
    settings.p_ndi_recv_name = "Rona Stage Mapping";
    auto impl = std::make_unique<Impl>();
    impl->recv = rt.recv_create_v3(&settings);
    if (!impl->recv) {
        status_ = "NDI: could not create receiver for " + resolved;
        return;
    }
    impl_ = std::move(impl);
    status_ = "NDI: connected to " + resolved;
}

NdiReceiver::~NdiReceiver() { close(); }

void NdiReceiver::close() {
    if (impl_) {
        NdiRuntime& rt = runtime();
        if (rt.ready && impl_->recv && rt.recv_destroy) rt.recv_destroy(impl_->recv);
        impl_.reset();
    }
}

bool NdiReceiver::receive(Image& out) {
    if (!impl_ || !impl_->recv) return false;
    NdiRuntime& rt = runtime();
    if (!rt.ready) return false;
    NdiVideoFrameV2 video{};
    const int type = rt.recv_capture_v3(impl_->recv, &video, nullptr, nullptr, 0);
    if (type != 1 || !video.p_data) {
        if (type == 4) status_ = "NDI: receive error";
        return false;
    }
    const int w = video.xres;
    const int h = video.yres;
    const int stride = video.line_stride_in_bytes;
    if (w <= 0 || h <= 0 || w > defaults::kMaxFrameWidth ||
        h > defaults::kMaxFrameHeight || stride <= 0) {
        rt.recv_free_video_v2(impl_->recv, &video);
        return false;
    }
    Image frame;
    frame.allocate(w, h);
    const size_t rowBytes = static_cast<size_t>(w) * 4;
    for (int y = 0; y < h; ++y) {
        const uint8_t* src = video.p_data + static_cast<size_t>(y) * stride;
        std::memcpy(frame.rgba.data() + static_cast<size_t>(y) * rowBytes, src, rowBytes);
    }
    rt.recv_free_video_v2(impl_->recv, &video);
    out = std::move(frame);
    status_ = "NDI: live";
    return true;
}

bool NdiReceiver::active() const { return impl_ && impl_->recv; }

#else

struct NdiReceiver::Impl {};
bool NdiReceiver::runtimeAvailable() { return false; }
std::vector<std::string> NdiReceiver::enumerateSources() { return {}; }
NdiReceiver::NdiReceiver(const std::string& sourceName) : sourceName_(sourceName) {
    status_ = "NDI runtime unavailable on this platform";
}
NdiReceiver::~NdiReceiver() = default;
void NdiReceiver::close() { impl_.reset(); }
bool NdiReceiver::receive(Image&) { return false; }
bool NdiReceiver::active() const { return false; }

#endif

} // namespace rona::stage
