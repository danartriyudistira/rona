#pragma once

#include <string_view>

namespace rona::core {

/// Number of generator parameters per clip (matches the Rust model).
constexpr int kParamCount = 4;

enum class BlendMode { Normal, Add, Screen, Multiply, Overlay, Difference, Lighten, Darken, Subtract };
enum class CrossfadeSide { None, A, B };
enum class CrossfadeCurve { Linear, FullCentre };
enum class PlayMode { Loop, Bounce, Random, OnceClear, OnceHold };
enum class PlayModeAway { Restart, Continue, Relative };
enum class LaunchQuantise { Off, Beat, Bar };
enum class Autopilot { Off, Next, Previous, Random, First, Last };
enum class AutopilotDuration { OnEnd, Beats, Seconds, TransportLoops };
enum class AutopilotRandom { Any, Other, Bag };
enum class TriggerStyle { Normal, Toggle, Piano };
enum class GeneratorKind { Plasma, Tunnel, Bars, Rings, Noise, Kaleido, Gradient, Strobe, Checker };
enum class ModSource {
    Off,
    Bass,
    LowMid,
    HighMid,
    Treble,
    Level,
    BassHits,
    LowMidHits,
    HighMidHits,
    TrebleHits,
    Hits,
    Sine,
    Saw,
    RampDown,
    Triangle,
    Square,
    Pulse,
    Random,
    SmoothRandom,
};

// Snake-case names, matching serde's `rename_all = "snake_case"` in the Rust model.
std::string_view to_string(BlendMode v);
std::string_view to_string(CrossfadeSide v);
std::string_view to_string(CrossfadeCurve v);
std::string_view to_string(PlayMode v);
std::string_view to_string(PlayModeAway v);
std::string_view to_string(LaunchQuantise v);
std::string_view to_string(Autopilot v);
std::string_view to_string(AutopilotDuration v);
std::string_view to_string(AutopilotRandom v);
std::string_view to_string(TriggerStyle v);
std::string_view to_string(GeneratorKind v);
std::string_view to_string(ModSource v);

BlendMode blend_mode_from(std::string_view s, BlendMode fallback = BlendMode::Normal);
CrossfadeSide crossfade_side_from(std::string_view s, CrossfadeSide fallback = CrossfadeSide::None);
CrossfadeCurve crossfade_curve_from(std::string_view s, CrossfadeCurve fallback = CrossfadeCurve::Linear);
PlayMode play_mode_from(std::string_view s, PlayMode fallback = PlayMode::Loop);
PlayModeAway play_mode_away_from(std::string_view s, PlayModeAway fallback = PlayModeAway::Restart);
LaunchQuantise launch_quantise_from(std::string_view s, LaunchQuantise fallback = LaunchQuantise::Off);
Autopilot autopilot_from(std::string_view s, Autopilot fallback = Autopilot::Off);
AutopilotDuration autopilot_duration_from(std::string_view s,
                                           AutopilotDuration fallback = AutopilotDuration::OnEnd);
AutopilotRandom autopilot_random_from(std::string_view s,
                                      AutopilotRandom fallback = AutopilotRandom::Any);
TriggerStyle trigger_style_from(std::string_view s, TriggerStyle fallback = TriggerStyle::Normal);
GeneratorKind generator_kind_from(std::string_view s, GeneratorKind fallback = GeneratorKind::Plasma);
ModSource mod_source_from(std::string_view s, ModSource fallback = ModSource::Off);

} // namespace rona::core
