#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace rona {

/// Small WinMM MIDI-output service. Nodes push short messages with a delivery delay; one
/// worker thread per device owns the OS handle, so the audio render thread never calls
/// WinMM directly.
class MidiOutput {
public:
    static MidiOutput& instance();

    /// MIDI output device names currently installed (WinMM order).
    std::vector<std::string> devices() const;
    /// Queues a short message (1–3 bytes) for `deviceName`, `delaySeconds` from now.
    bool send(const std::string& deviceName, const uint8_t* bytes, size_t length,
              double delaySeconds = 0.0);
    void shutdown();
};

} // namespace rona
