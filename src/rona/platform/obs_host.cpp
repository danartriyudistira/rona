#include "rona/platform/obs_host.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

#include "rona/domain/exe_path.h"
#include "rona/platform/paths.h"

#if defined(RONA_HAVE_OBS)
#include <obs.h>
#include <util/base.h>
#if defined(__APPLE__)
#include <IOKit/pwr_mgt/IOPMLib.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#include <chrono>
#include <mutex>
#include <thread>
#include <QCoreApplication>
#include <QMetaObject>
#include <QThread>
#endif
#endif
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace rona {
namespace {

#if defined(__APPLE__) && defined(RONA_HAVE_OBS)
// Held for the lifetime of this process so a second Rona instance uses its own CEF
// profile directory instead of fighting over Chromium's SingletonLock.
int gObsModuleLockFd = -1;
#endif

#if defined(RONA_HAVE_OBS)
/// Optional diagnostic log: set RONA_OBS_LOG=<path> to append libobs warnings/errors.
void ronaObsLog(int level, const char* msg, va_list args, void* param) {
    (void)param;
    const bool debugLog = std::getenv("RONA_OBS_LOG_DEBUG") != nullptr;
    if (level > (debugLog ? LOG_DEBUG : LOG_WARNING)) return;
    const char* path = std::getenv("RONA_OBS_LOG");
    if (!path) return;
    std::FILE* file = std::fopen(path, "a");
    if (!file) return;
    std::vfprintf(file, msg, args);
    std::fputc('\n', file);
    std::fclose(file);
}
#endif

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
    const std::string exe = rona::executableDirString();
#if defined(_WIN32)
    if (!SetCurrentDirectoryW(std::filesystem::path(exe).wstring().c_str())) {
        std::fprintf(stderr, "rona: could not enter the executable directory\n");
    }
#endif

    if (std::getenv("RONA_OBS_LOG"))
        base_set_log_handler(ronaObsLog, nullptr);
#if defined(__APPLE__)
    // obs-browser stores its CEF profile through obs_module_config_path(). Passing null
    // leaves that relative to the process working directory (repo root, or "/" when
    // launched from Finder, where the profile/CEF cache cannot be created). Keep module
    // configuration inside Rona's cache directory on macOS. The first instance owns the
    // shared profile (persistent CEF cache); a second concurrent instance gets a PID
    // suffix so Chromium's SingletonLock cannot collide.
    const std::string cacheRoot = Paths::cacheDir().toStdString();
    std::string moduleConfig = cacheRoot + "/obs-modules";
    std::error_code configEc;
    std::filesystem::create_directories(cacheRoot, configEc);
    if (gObsModuleLockFd < 0) {
        const std::string lockPath = cacheRoot + "/.obs-modules.lock";
        const int fd = ::open(lockPath.c_str(), O_CREAT | O_RDWR, 0600);
        if (fd >= 0 && ::flock(fd, LOCK_EX | LOCK_NB) == 0) {
            gObsModuleLockFd = fd;
        } else {
            if (fd >= 0) ::close(fd);
            moduleConfig = cacheRoot + "/obs-modules-" + std::to_string(::getpid());
        }
    }
    std::filesystem::create_directories(moduleConfig, configEc);
    if (!obs_startup("en-US", moduleConfig.empty() ? nullptr : moduleConfig.c_str(), nullptr)) {
#else
    if (!obs_startup("en-US", nullptr, nullptr)) {
#endif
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
#if defined(__APPLE__)
    // macOS links OBS's Metal backend from the staged OBS Frameworks folder, which sits
    // beside the executable's parent directory (build/Frameworks or Contents/Frameworks).
    static std::string macGraphicsModule;
    {
        const std::filesystem::path frameworks =
            std::filesystem::path(exe).parent_path() / "Frameworks";
        std::error_code ec;
        const auto metal = frameworks / "libobs-metal.dylib";
        const auto gl = frameworks / "libobs-opengl.dylib";
        if (std::filesystem::exists(metal, ec)) macGraphicsModule = metal.string();
        else if (std::filesystem::exists(gl, ec)) macGraphicsModule = gl.string();
        else macGraphicsModule = "libobs-metal";
    }
    ovi.graphics_module = macGraphicsModule.c_str();
#else
    ovi.graphics_module = "libobs-d3d11";
#endif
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

#if defined(__APPLE__)
    // libobs-metal creates a CVDisplayLink while initialising the Metal device; that fails
    // (-6661) while the display is asleep, which made Rona refuse to start when launched
    // programmatically on a sleeping Mac. Declare user activity to wake the display first.
    {
        IOPMAssertionID wakeAssertion = 0;
        IOPMAssertionDeclareUserActivity(CFSTR("Rona startup"), kIOPMUserActiveLocal,
                                         &wakeAssertion);
        if (wakeAssertion) IOPMAssertionRelease(wakeAssertion);
    }
    int videoResult = OBS_VIDEO_FAIL;
    for (int attempt = 0; attempt < 8; ++attempt) {
        videoResult = obs_reset_video(&ovi);
        if (videoResult == OBS_VIDEO_SUCCESS) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(120));
    }
    if (videoResult != OBS_VIDEO_SUCCESS) {
        std::fprintf(stderr, "rona: obs_reset_video failed (Metal device unavailable)\n");
        obs_shutdown();
        return false;
    }
#else
    if (obs_reset_video(&ovi) != OBS_VIDEO_SUCCESS) {
        std::fprintf(stderr, "rona: obs_reset_video failed\n");
        obs_shutdown();
        return false;
    }
#endif

    obs_audio_info oai{};
    oai.samples_per_sec = 48000;
    oai.speakers = SPEAKERS_STEREO;

    if (!obs_reset_audio(&oai)) {
        std::fprintf(stderr, "rona: obs_reset_audio failed\n");
        obs_shutdown();
        return false;
    }

    // OBS's frontend enables hardware-accelerated browser sources (shared IOSurface
    // textures on macOS) through private data before obs-browser loads; without this the
    // browser stays on the legacy CPU paint path.
    if (obs_data_t* privateData = obs_get_private_data()) {
        obs_data_set_bool(privateData, "BrowserHWAccel", true);
        obs_data_release(privateData);
    }

#if defined(__APPLE__)
    // macOS ships each OBS plugin as a .plugin bundle under PlugIns/ next to the
    // executable's parent folder (build/PlugIns or Rona.app/Contents/PlugIns).
    static const char* const kMacCoreModules[] = {
        "mac-capture",    "mac-avcapture", "mac-syphon", "obs-ffmpeg", "obs-x264",
        "obs-filters",    "obs-transitions", "image-source", "text-freetype2",
        "rtmp-services",  "obs-browser",
    };
    const std::filesystem::path plugins =
        std::filesystem::path(exe).parent_path() / "PlugIns";
    for (const char* name : kMacCoreModules) {
        const std::filesystem::path bundle = plugins / (std::string(name) + ".plugin");
        const std::filesystem::path binary = bundle / "Contents" / "MacOS" / name;
        const std::filesystem::path data = bundle / "Contents" / "Resources";
        std::error_code ec;
        if (!std::filesystem::exists(binary, ec)) {
            std::fprintf(stderr, "rona: module '%s' not staged (%s)\n", name,
                         binary.string().c_str());
            continue;
        }
        obs_module_t* module = nullptr;
        if (obs_open_module(&module, binary.string().c_str(), data.string().c_str()) !=
            MODULE_SUCCESS) {
            std::fprintf(stderr, "rona: module '%s' failed to open\n", name);
            continue;
        }
        if (!obs_init_module(module)) {
            std::fprintf(stderr, "rona: module '%s' failed to initialize\n", name);
        }
    }
#else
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
#endif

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
#if defined(__APPLE__) && defined(RONA_HAVE_OBS)
    if (gObsModuleLockFd >= 0) {
        ::close(gObsModuleLockFd);
        gObsModuleLockFd = -1;
    }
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

void ObsHost::ensureBrowserReady() {
#if defined(__APPLE__) && defined(RONA_HAVE_OBS)
    static std::once_flag once;
    std::call_once(once, [] {
        const auto initialize = [] {
            const std::filesystem::path binary =
                std::filesystem::path(rona::executableDirString()).parent_path() /
                "PlugIns" / "obs-browser.plugin" / "Contents" / "MacOS" / "obs-browser";
            void* handle = dlopen(binary.string().c_str(), RTLD_NOW | RTLD_LOCAL);
            if (!handle) {
                std::fprintf(stderr, "rona: obs-browser module not available for CEF init\n");
                return;
            }
            using InitFn = void (*)();
            auto init = reinterpret_cast<InitFn>(dlsym(handle, "obs_browser_initialize"));
            if (init) init();
            dlclose(handle);
        };
        QCoreApplication* app = QCoreApplication::instance();
        if (!app || QThread::currentThread() == app->thread()) {
            initialize();
            return;
        }
        // Never block a non-main caller (the video thread may hold the OBS graphics lock
        // while CEF initialization calls obs_enter_graphics). UI paths call this on the
        // main thread before a browser source is shown; this is only a safety fallback.
        QMetaObject::invokeMethod(app, initialize, Qt::QueuedConnection);
    });
#endif
}

} // namespace rona
