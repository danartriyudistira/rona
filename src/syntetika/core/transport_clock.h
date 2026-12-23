#pragma once

#include <algorithm>
#include <cmath>

namespace syntetika::core {

/// Playback clock modes for a media timeline window.
enum class ClockMode { Loop = 0, Bounce = 1, Random = 2, OnceHold = 3, OnceClear = 4 };

/// The single playhead a media deck's video and audio both read.
///
/// Pure maths: no I/O, no threading, no Qt, no libobs; unit-tested. `position` is media
/// time in seconds. The video sink seeks to `position`, the audio stretcher reads around
/// `position * sampleRate`, so neither can drift away from the other.
///
/// RONA's audio engine, native media source and trim/warp helpers all share this clock;
/// it is the first extracted piece of the Syntetika framework core.
struct TransportClock {
    double position = 0.0;
    double in = 0.0;
    double out = 0.0;   ///< <= in means "whole media"; callers pass the media duration
    double rate = 1.0;  ///< media seconds per wall second, magnitude only
    int direction = 1;  ///< +1 forward, -1 backwards (Bounce flips this)
    ClockMode mode = ClockMode::Loop;
    bool ended = false;

    double span() const { return std::max(0.0, out - in); }

    /// Trim range. Values outside [0, duration] are ignored by the caller; this only
    /// stores and re-clamps the playhead.
    void setRange(double begin, double end) {
        in = std::max(0.0, begin);
        out = end > in ? end : in;
        position = std::clamp(position, in, out);
    }

    void seek(double seconds) {
        position = std::clamp(seconds, in, out);
        ended = false;
    }

    /// Signed media seconds advanced per wall second.
    double velocity() const { return ended ? 0.0 : rate * static_cast<double>(direction); }

    /// Advances by `dt` wall seconds. Returns true when the playhead wrapped or ended.
    bool advance(double dt) {
        const double length = span();
        if (ended || length <= 0.0 || dt <= 0.0) return false;
        const double delta = dt * rate * static_cast<double>(direction);
        if (delta == 0.0) return false;

        position += delta;
        if (position < out) {
            if (position >= in) return false;
        }

        // A wrap or an overshoot: fold the playhead back into the trim range.
        if (position >= out) {
            const double over = position - out;
            switch (mode) {
            case ClockMode::Loop:
                position = in + std::fmod(over, length);
                break;
            case ClockMode::Bounce:
                direction = -direction;
                position = out - std::fmod(over, length);
                break;
            case ClockMode::Random:
                position = in;
                break;
            default:
                position = out;
                ended = true;
                break;
            }
        } else {
            const double under = in - position;
            switch (mode) {
            case ClockMode::Loop:
                position = out - std::fmod(under, length);
                break;
            case ClockMode::Bounce:
                direction = -direction;
                position = in + std::fmod(under, length);
                break;
            case ClockMode::Random:
                position = in;
                break;
            default:
                position = in;
                ended = true;
                break;
            }
        }
        position = std::clamp(position, in, out);
        return true;
    }
};

} // namespace syntetika::core
