#pragma once

#include <cstdint>
#include <string>

#include "rona/domain/modulation.h"

namespace rona {

/// Central lock-free / non-blocking external control hub for:
///  1. Hardware WinMM MIDI Control Change (`0xB0`, 16 channels × 128 CCs + 1-click MIDI CC Learn)
///  2. Open Sound Control (OSC 1.0) UDP listener (default port 7001, `RONA_OSC_PORT` override;
///     7000 is left free for Resolume's OSC input on the same machine)
///  3. Art-Net DMX512 (`OpDmx 0x5000`) UDP listener (default port 6454, `RONA_DMX_PORT` override)
class ExternalControlHub {
public:
    static ExternalControlHub& instance();

    /// Starts the non-blocking UDP OSC & Art-Net DMX listeners on the Qt main thread and
    /// registers `core::setExternalControlResolver`. Safe to call multiple times.
    void start();
    void stop();

    /// Called lock-free from WinMM MIDI callback (`0xB0`) or internal routing (`channel`: 0..15, `cc`: 0..127, `val7`: 0..127).
    void pushMidiCc(int channel, int cc, int val7);

    /// Updates an OSC float parameter (`0..1` clamped when modulating).
    void pushOscValue(const std::string& address, float value);

    /// Updates an Art-Net DMX512 channel (`channel1Based`: 1..512, `byteVal`: 0..255).
    void pushDmxChannel(int channel1Based, uint8_t byteVal);

    /// Monotonic counter incremented whenever a new hardware MIDI CC arrives (used for UI MIDI CC Learn!).
    uint64_t lastMidiCcEpoch() const;
    bool lastMidiCc(int& outChannel0Based, int& outCc, int& outVal7) const;

    /// Monotonic counter incremented whenever a new OSC message arrives (used for UI OSC Address Learn!).
    uint64_t lastOscEpoch() const;
    std::string lastOscAddress() const;

    float midiCcNormalized(int channel0Based, int cc) const;
    float oscNormalized(const std::string& address) const;
    float dmxNormalized(int channel1Based) const;

    /// Fast static resolver registered with `core::setExternalControlResolver`.
    static float resolve(const core::ModConfig& config);

private:
    ExternalControlHub();
    ~ExternalControlHub();

    struct Impl;
    Impl* impl_ = nullptr;
};

} // namespace rona
