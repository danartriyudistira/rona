#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace rona {

struct HardwareMidiMessage {
    uint8_t status = 0; ///< e.g. 0x90 NoteOn, 0x80 NoteOff, 0xB0 CC (includes channel 0..15)
    uint8_t data1 = 0;  ///< pitch or CC number (0..127)
    uint8_t data2 = 0;  ///< velocity or CC value (0..127)
    uint8_t deviceIndex = 0;
};

/// WinMM Hardware MIDI Input service. Opens connected MIDI controllers and publishes incoming
/// short messages into a lock-free broadcast ring buffer so multiple real-time consumers
/// (DAW Layer Instrument track + Node Graph `MIDI In` nodes) can read without locking or stealing.
class MidiInput {
public:
    static MidiInput& instance();

    /// Installed MIDI input device names (WinMM order).
    std::vector<std::string> devices() const;

    /// Ensures all currently connected WinMM MIDI input devices are open for listening.
    /// Safe to call periodically from the UI thread (e.g. once every few seconds).
    void pollDevices();

    /// Current write cursor (use to initialize a new consumer's `cursor` to "now").
    uint64_t currentCursor() const;

    /// Reads any new messages published since `ioCursor` (lock-free, real-time safe).
    /// Returns number of messages written into `outBuf` (up to `maxOut`).
    size_t readMessages(uint64_t& ioCursor, HardwareMidiMessage* outBuf, size_t maxOut) const;

    /// Injects a virtual MIDI message (e.g. computer keyboard / UI pad test) into the stream.
    void injectMessage(uint8_t status, uint8_t data1, uint8_t data2);

    void shutdown();
};

} // namespace rona
