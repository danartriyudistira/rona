#include "rona/platform/obs_host.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

#if defined(RONA_HAVE_OBS)
#include <obs.h>
#include <util/base.h>
#endif
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace rona {
namespace {

#if defined(RONA_HAVE_OBS)
/// Optional diagnostic log: set RONA_OBS_LOG=<path> to append libobs warnings/errors.
void ronaObsLog(int level, const char* msg, va_list args, void* param) {
    (void)param;
    if (level > LOG_WARNING) return;
    const char* path = std::getenv("RONA_OBS_LOG");
    if (!path) return;
    std::FILE* file = std::fopen(path, "a");
    if (!file) return;
    std::vfprintf(file, msg, args);
    std::fputc('\n', file);
    std::fclose(file);
}
#endif

std::string executableDir() {
#if defined(_WIN32)
    wchar_t buf[MAX_PATH]{};
    const DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (n == 0 || n == MAX_PATH) return ".";
    return std::filesystem::path(buf).parent_path().string();
#else
    return ".";
#endif
}

// OBS installs core modules either next to the exe (flat layout) or two levels above
// it (bin/64bit/rona.exe + core/ at the install root). Probe both.
std::string coreRoot(const std::string& exe) {
    std::filesystem::path flat = std::filesystem::path(exe) / "core";
    if (std::filesystem::exists(flat)) return flat.generic_string();
    std::filesystem::path root = std::filesystem::path(exe).parent_path().parent_path() / "core";
    return root.generic_string();
}

} // namespace

ObsHost::~ObsHost() { stop(); }

bool ObsHost::start() {
    if (running_) return true;

#if defined(RONA_HAVE_OBS)
    // OBS resolves its graphics module and core modules relative to the working
    // directory (../../core/<module>). Pin it to the exe before anything loads.
    const std::string exe = executableDir();
#if defined(_WIN32)
    if (!SetCurrentDirectoryW(std::filesystem::path(exe).wstring().c_str())) {
        std::fprintf(stderr, "rona: could not enter the executable directory\n");
    }
#endif

    if (std::getenv("RONA_OBS_LOG"))
        base_set_log_handler(ronaObsLog, nullptr);
    if (!obs_startup("en-US", nullptr, nullptr)) {
        std::fprintf(stderr, "rona: obs_startup failed\n");
        return false;
    }

    // Register libobs data relative to the executable so both the build tree
    // (<root>/bin/64bit/rona.exe + <root>/data) and a flat portable package
    // (<root>/rona.exe + <root>/data) find the built-in effects/shaders.
    {
        std::filesystem::path exePath = std::filesystem::path(exe);
        std::filesystem::path candidates[] = {
            exePath / "data" / "libobs",
            exePath.parent_path().parent_path() / "data" / "libobs",
        };
        for (const auto& candidate : candidates) {
            std::error_code ec;
            if (std::filesystem::is_directory(candidate, ec)) {
                const std::string dataPath = candidate.generic_string() + "/";
                obs_add_data_path(dataPath.c_str());
                break;
            }
        }
    }

    obs_video_info ovi{};
    ovi.graphics_module = "libobs-d3d11";
    ovi.fps_num = 60;
    ovi.fps_den = 1;
    ovi.base_width = 1920;
    ovi.base_height = 1080;
    ovi.output_width = 1920;
    ovi.output_height = 1080;
    ovi.output_format = VIDEO_FORMAT_NV12;
    ovi.adapter = 0;
    ovi.gpu_conversion = true;
    ovi.colorspace = VIDEO_CS_709;
    ovi.range = VIDEO_RANGE_PARTIAL;
    // OBS_SCALE_BILINEAR halves pixel-shader texture taps vs BICUBIC on integrated GPUs
    // (Intel UHD Graphics shared DDR4 bandwidth) while keeping crisp 1080p60 layer scaling.
    ovi.scale_type = OBS_SCALE_BILINEAR;

    if (obs_reset_video(&ovi) != OBS_VIDEO_SUCCESS) {
        std::fprintf(stderr, "rona: obs_reset_video failed\n");
        obs_shutdown();
        return false;
    }

    obs_audio_info oai{};
    oai.samples_per_sec = 48000;
    oai.speakers = SPEAKERS_STEREO;

    if (!obs_reset_audio(&oai)) {
        std::fprintf(stderr, "rona: obs_reset_audio failed\n");
        obs_shutdown();
        return false;
    }

    // Load only the modules Rona uses. The full OBS core list also contains UI plugins
    // (browser, frontend-tools, AJA/DeckLink outputs) that need Qt or the frontend API,
    // which a standalone host deliberately does not ship.
    static const char* const kCoreModules[] = {
        "win-dshow",       "win-wasapi",    "obs-ffmpeg",   "obs-x264",
        "obs-nvenc",       "obs-qsv11",     "obs-outputs",  "obs-filters",
        "obs-text",        "obs-transitions", "image-source", "text-freetype2",
        "rtmp-services",   "win-capture",   "obs-browser",
    };

#if defined(_WIN32)
    wchar_t cudaPath[MAX_PATH]{};
    const bool hasNvidiaCuda = SearchPathW(nullptr, L"nvcuda.dll", nullptr, MAX_PATH, cudaPath, nullptr) != 0;
#else
    const bool hasNvidiaCuda = true;
#endif

    const std::string core = coreRoot(exe) + "/";
    for (const char* name : kCoreModules) {
        if (!hasNvidiaCuda && std::string(name) == "obs-nvenc") {
            continue; // Skip CUDA/NVENC probe on Intel/AMD integrated graphics laptops
        }
        const std::string dir = core + name;
        const std::string data = dir + "/data";
        obs_runtime_module_info info{};
        info.path_info.binary = dir.c_str();
        info.path_info.data = data.c_str();
        info.type = OBS_MODULE_TYPE_CORE;
        info.name = name;

        obs_module_failure_info failure{};
        obs_load_plugins(&info, &failure);
        if (failure.count > 0) {
            std::fprintf(stderr, "rona: module '%s' failed to load\n", name);
        }
        obs_module_failure_info_free(&failure);
    }
    obs_post_load_modules();

    running_ = true;
    return true;
#else
    std::fprintf(stderr, "rona: built without libobs (RONA_WITH_OBS=OFF)\n");
    return false;
#endif
}

void ObsHost::stop() {
    if (!running_) return;

#if defined(RONA_HAVE_OBS)
    obs_shutdown();
#endif

    running_ = false;
}

bool ObsHost::hasSource(const char* id) {
#if defined(RONA_HAVE_OBS)
    return obs_source_get_display_name(id) != nullptr;
#else
    (void)id;
    return false;
#endif
}

} // namespace rona
