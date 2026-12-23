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

/// Default UI / text-rendering font: Windows ships Segoe UI, macOS uses Helvetica Neue so
/// Qt never has to populate missing-font aliases (which logs a warning and costs ~50 ms).
#if defined(__APPLE__)
inline constexpr const char* kDefaultUiFont = "Helvetica Neue";
inline constexpr const char* kDefaultMonoFont = "Menlo";
#else
inline constexpr const char* kDefaultUiFont = "Segoe UI";
inline constexpr const char* kDefaultMonoFont = "Consolas";
#endif

/// Maps common Windows-only font names saved in projects/templates to macOS system fonts
/// so imported projects render text instead of making Qt populate missing-font aliases
/// (which logs a warning and costs ~50 ms on first use). Non-Apple builds keep the name.
inline std::string platformFontFamily(const std::string& requested) {
#if defined(__APPLE__)
    auto lower = requested;
    for (char& c : lower) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    auto has = [&](const char* part) { return lower.find(part) != std::string::npos; };
    if (has("helvetica") || has("arial") || has("sans-serif") || has("segoe") || has("calibri") ||
        has("tahoma") || has("verdana") || has("roboto"))
        return kDefaultUiFont;
    if (has("consolas") || has("cascadia") || has("courier") || has("mono"))
        return kDefaultMonoFont;
    return requested;
#else
    return requested;
#endif
}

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
