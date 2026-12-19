#pragma once

// OBS source ids that differ between Windows and macOS. Rona's project format stores the
// OBS source id, so helpers here accept both spellings where a project may travel between
// platforms.

#include <string>

namespace rona::platform_sources {

#if defined(__APPLE__)
inline constexpr const char* kCamera = "macos-avcapture";
inline constexpr const char* kAudioInput = "coreaudio_input_capture";
inline constexpr const char* kAudioOutput = "coreaudio_output_capture";
inline constexpr const char* kMonitorCapture = "screen_capture";
// obs-browser (CEF) is not part of the macOS staging yet.
inline constexpr bool kHasBrowser = false;
inline constexpr bool kHasWindowCapture = false;
inline constexpr bool kHasGameCapture = false;
#else
inline constexpr const char* kCamera = "dshow_input";
inline constexpr const char* kAudioInput = "wasapi_input_capture";
inline constexpr const char* kAudioOutput = "wasapi_output_capture";
inline constexpr const char* kMonitorCapture = "monitor_capture";
inline constexpr bool kHasBrowser = true;
inline constexpr bool kHasWindowCapture = true;
inline constexpr bool kHasGameCapture = true;
#endif

inline bool isCamera(const std::string& id) {
    return id == "dshow_input" || id == "macos-avcapture";
}

inline bool isAudioInput(const std::string& id) {
    return id == "wasapi_input_capture" || id == "coreaudio_input_capture";
}

inline bool isMonitorCapture(const std::string& id) {
    return id == "monitor_capture" || id == "screen_capture" || id == "display_capture";
}

} // namespace rona::platform_sources
