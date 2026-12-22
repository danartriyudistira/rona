#include "rona/domain/playback.h"

#include <algorithm>
#include <cmath>

namespace rona::core {

double next_launch_beat(double beat, LaunchQuantise quantise, double beats_per_bar) {
    if (quantise == LaunchQuantise::Off) return beat;
    if (beats_per_bar <= 0.0) beats_per_bar = 4.0;
    if (quantise == LaunchQuantise::Beat) return std::floor(beat) + 1.0;
    return (std::floor(beat / beats_per_bar) + 1.0) * beats_per_bar;
}

std::optional<size_t> autopilot_column(const std::vector<bool>& has_clip, size_t current,
                                       Autopilot mode, double random01) {
    if (mode == Autopilot::Off) return std::nullopt;

    const size_t n = has_clip.size();
    if (n == 0) return std::nullopt;

    std::vector<size_t> occupied;
    occupied.reserve(n);
    for (size_t i = 0; i < n; ++i)
        if (has_clip[i]) occupied.push_back(i);
    if (occupied.empty()) return std::nullopt;

    switch (mode) {
    case Autopilot::Next:
        for (size_t step = 1; step <= n; ++step) {
            const size_t c = (current + step) % n;
            if (has_clip[c]) return c;
        }
        return std::nullopt;
    case Autopilot::Previous:
        for (size_t step = 1; step <= n; ++step) {
            const size_t c = (current + n - (step % n)) % n;
            if (has_clip[c]) return c;
        }
        return std::nullopt;
    case Autopilot::First:
        return occupied.front();
    case Autopilot::Last:
        return occupied.back();
    case Autopilot::Random: {
        const double r = std::clamp(random01, 0.0, 0.999999);
        const size_t pick = static_cast<size_t>(r * static_cast<double>(occupied.size()));
        return occupied[std::min(pick, occupied.size() - 1)];
    }
    default:
        return std::nullopt;
    }
}

} // namespace rona::core
