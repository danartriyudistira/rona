#pragma once

#include <string>

namespace rona {

/// Global, machine-local settings. Project data stays in the project file; this file only
/// holds things that belong to the installation (audio device, future MIDI/plugin paths).
struct AudioPreferences {
    std::string monitorDeviceId;
    std::string monitorDeviceName;
    std::string inputDeviceId;
    std::string inputDeviceName;
    /// Audio-input sources are not monitored by default (feedback protection).
    bool monitorInputs = false;
};

class Preferences {
public:
    static Preferences& instance();

    /// Reads `preferences.json`; missing or invalid files keep the defaults.
    void load();
    /// Writes atomically; returns false when the file cannot be replaced.
    bool save() const;

    int version = 1;
    AudioPreferences audio;

    static std::string filePath();
};

} // namespace rona
