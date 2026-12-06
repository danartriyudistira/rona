#include "platform/obs_host.h"

#include <cstdio>
#include <filesystem>
#include <string>

#if defined(RONA_HAVE_OBS)
#include <obs.h>
#if defined(_WIN32)
#include <windows.h>
#endif
#endif

namespace rona {
namespace {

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

} // namespace

ObsHost::~ObsHost() { stop(); }

bool ObsHost::start() {
    if (running_) return true;

#if defined(RONA_HAVE_OBS)
    if (!obs_startup("en-US", nullptr, nullptr)) {
        std::fprintf(stderr, "rona: obs_startup failed\n");
        return false;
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
    ovi.scale_type = OBS_SCALE_BICUBIC;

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

    // TODO(phase 0): switch to obs_load_all_modules2() with a failure callback so a
    // missing module is reported instead of silently skipped.
    // Modules live next to rona.exe: \obs-plugins\64bit and \data\obs-plugins.
    const std::string exe = executableDir();
    const std::string moduleBin = exe + "\\obs-plugins\\64bit";
    const std::string moduleData = exe + "\\data\\obs-plugins";
    obs_add_module_path(moduleBin.c_str(), moduleData.c_str());

    obs_load_all_modules();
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

} // namespace rona
