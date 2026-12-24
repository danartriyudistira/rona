#pragma once

#include <algorithm>

namespace rona::core {

/// Beat clock and tap tempo. Pure maths, no Qt, no OBS; unit-tested.
class BeatClock {
public:
    void set_bpm(float bpm) { bpm_ = std::clamp(bpm, 20.0f, 300.0f); }
    float bpm() const { return bpm_; }

    /// Advances the beat by `seconds` at the current tempo.
    void advance(double seconds) {
        if (seconds > 0.0) beat_ += seconds * bpm_ / 60.0;
    }

    double beat() const { return beat_; }
    /// Anchors the phase to an external sample-accurate transport clock.
    void setBeat(double beat) { beat_ = std::max(0.0, beat); }

    /// Records a tap at `now` (seconds, monotonic). Returns the updated BPM.
    float tap(double now) {
        if (last_tap_ >= 0.0) {
            const double dt = now - last_tap_;
            if (dt > 0.05 && dt < 2.0) {
                interval_ = interval_ > 0.0 ? interval_ * 0.7 + dt * 0.3 : dt;
                set_bpm(static_cast<float>(60.0 / interval_));
            }
        }
        last_tap_ = now;
        return bpm_;
    }

private:
    float bpm_ = 120.0f;
    double beat_ = 0.0;
    double last_tap_ = -1.0;
    double interval_ = 0.0;
};

} // namespace rona::core
