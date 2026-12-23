#include "rona/domain/types.h"

namespace rona::core {
namespace {

template <typename E, size_t N>
E from_name(std::string_view s, const std::pair<std::string_view, E> (&table)[N], E fallback) {
    for (const auto& [name, value] : table)
        if (name == s) return value;
    return fallback;
}

constexpr std::pair<std::string_view, BlendMode> kBlend[] = {
    {"normal", BlendMode::Normal},       {"add", BlendMode::Add},
    {"screen", BlendMode::Screen},       {"multiply", BlendMode::Multiply},
    {"overlay", BlendMode::Overlay},     {"difference", BlendMode::Difference},
    {"lighten", BlendMode::Lighten},     {"darken", BlendMode::Darken},
    {"subtract", BlendMode::Subtract},
};
constexpr std::pair<std::string_view, CrossfadeSide> kSide[] = {
    {"none", CrossfadeSide::None}, {"a", CrossfadeSide::A}, {"b", CrossfadeSide::B}};
constexpr std::pair<std::string_view, CrossfadeCurve> kCurve[] = {
    {"linear", CrossfadeCurve::Linear}, {"full_centre", CrossfadeCurve::FullCentre}};
constexpr std::pair<std::string_view, PlayMode> kPlay[] = {
    {"loop", PlayMode::Loop},       {"bounce", PlayMode::Bounce},
    {"random", PlayMode::Random},   {"once_clear", PlayMode::OnceClear},
    {"once_hold", PlayMode::OnceHold}};
constexpr std::pair<std::string_view, PlayModeAway> kPlayAway[] = {
    {"restart", PlayModeAway::Restart}, {"continue", PlayModeAway::Continue},
    {"relative", PlayModeAway::Relative}};
constexpr std::pair<std::string_view, LaunchQuantise> kQuantise[] = {
    {"off", LaunchQuantise::Off}, {"beat", LaunchQuantise::Beat}, {"bar", LaunchQuantise::Bar}};
constexpr std::pair<std::string_view, Autopilot> kAuto[] = {
    {"off", Autopilot::Off},         {"next", Autopilot::Next},
    {"previous", Autopilot::Previous}, {"random", Autopilot::Random},
    {"first", Autopilot::First},     {"last", Autopilot::Last}};
constexpr std::pair<std::string_view, AutopilotDuration> kAutoDuration[] = {
    {"on_end", AutopilotDuration::OnEnd},   {"beats", AutopilotDuration::Beats},
    {"seconds", AutopilotDuration::Seconds},
    {"transport_loops", AutopilotDuration::TransportLoops}};
constexpr std::pair<std::string_view, AutopilotRandom> kAutoRandom[] = {
    {"any", AutopilotRandom::Any}, {"other", AutopilotRandom::Other},
    {"bag", AutopilotRandom::Bag}};
constexpr std::pair<std::string_view, TriggerStyle> kTrigger[] = {
    {"normal", TriggerStyle::Normal}, {"toggle", TriggerStyle::Toggle}, {"piano", TriggerStyle::Piano}};
constexpr std::pair<std::string_view, GeneratorKind> kGenerator[] = {
    {"plasma", GeneratorKind::Plasma},   {"tunnel", GeneratorKind::Tunnel},
    {"bars", GeneratorKind::Bars},       {"rings", GeneratorKind::Rings},
    {"noise", GeneratorKind::Noise},     {"kaleido", GeneratorKind::Kaleido},
    {"gradient", GeneratorKind::Gradient}, {"strobe", GeneratorKind::Strobe},
    {"checker", GeneratorKind::Checker}};
constexpr std::pair<std::string_view, ModSource> kMod[] = {
    {"off", ModSource::Off},             {"bass", ModSource::Bass},
    {"low_mid", ModSource::LowMid},      {"high_mid", ModSource::HighMid},
    {"treble", ModSource::Treble},       {"level", ModSource::Level},
    {"bass_hits", ModSource::BassHits},  {"low_mid_hits", ModSource::LowMidHits},
    {"high_mid_hits", ModSource::HighMidHits}, {"treble_hits", ModSource::TrebleHits},
    {"hits", ModSource::Hits},           {"sine", ModSource::Sine},
    {"saw", ModSource::Saw},             {"ramp_down", ModSource::RampDown},
    {"triangle", ModSource::Triangle},   {"square", ModSource::Square},
    {"pulse", ModSource::Pulse},         {"random", ModSource::Random},
    {"smooth_random", ModSource::SmoothRandom}};

} // namespace

std::string_view to_string(BlendMode v) {
    for (const auto& [name, value] : kBlend)
        if (value == v) return name;
    return "normal";
}
std::string_view to_string(CrossfadeSide v) {
    for (const auto& [name, value] : kSide)
        if (value == v) return name;
    return "none";
}
std::string_view to_string(CrossfadeCurve v) {
    for (const auto& [name, value] : kCurve)
        if (value == v) return name;
    return "linear";
}
std::string_view to_string(PlayMode v) {
    for (const auto& [name, value] : kPlay)
        if (value == v) return name;
    return "loop";
}
std::string_view to_string(PlayModeAway v) {
    for (const auto& [name, value] : kPlayAway)
        if (value == v) return name;
    return "restart";
}
std::string_view to_string(LaunchQuantise v) {
    for (const auto& [name, value] : kQuantise)
        if (value == v) return name;
    return "off";
}
std::string_view to_string(Autopilot v) {
    for (const auto& [name, value] : kAuto)
        if (value == v) return name;
    return "off";
}
std::string_view to_string(AutopilotDuration v) {
    for (const auto& [name, value] : kAutoDuration)
        if (value == v) return name;
    return "on_end";
}
std::string_view to_string(AutopilotRandom v) {
    for (const auto& [name, value] : kAutoRandom)
        if (value == v) return name;
    return "any";
}
std::string_view to_string(TriggerStyle v) {
    for (const auto& [name, value] : kTrigger)
        if (value == v) return name;
    return "normal";
}
std::string_view to_string(GeneratorKind v) {
    for (const auto& [name, value] : kGenerator)
        if (value == v) return name;
    return "plasma";
}
std::string_view to_string(ModSource v) {
    for (const auto& [name, value] : kMod)
        if (value == v) return name;
    return "off";
}

BlendMode blend_mode_from(std::string_view s, BlendMode fallback) { return from_name(s, kBlend, fallback); }
CrossfadeSide crossfade_side_from(std::string_view s, CrossfadeSide fallback) { return from_name(s, kSide, fallback); }
CrossfadeCurve crossfade_curve_from(std::string_view s, CrossfadeCurve fallback) { return from_name(s, kCurve, fallback); }
PlayMode play_mode_from(std::string_view s, PlayMode fallback) { return from_name(s, kPlay, fallback); }
PlayModeAway play_mode_away_from(std::string_view s, PlayModeAway fallback) {
    return from_name(s, kPlayAway, fallback);
}
LaunchQuantise launch_quantise_from(std::string_view s, LaunchQuantise fallback) { return from_name(s, kQuantise, fallback); }
Autopilot autopilot_from(std::string_view s, Autopilot fallback) { return from_name(s, kAuto, fallback); }
AutopilotDuration autopilot_duration_from(std::string_view s,
                                           AutopilotDuration fallback) {
    return from_name(s, kAutoDuration, fallback);
}
AutopilotRandom autopilot_random_from(std::string_view s, AutopilotRandom fallback) {
    return from_name(s, kAutoRandom, fallback);
}
TriggerStyle trigger_style_from(std::string_view s, TriggerStyle fallback) { return from_name(s, kTrigger, fallback); }
GeneratorKind generator_kind_from(std::string_view s, GeneratorKind fallback) { return from_name(s, kGenerator, fallback); }
ModSource mod_source_from(std::string_view s, ModSource fallback) { return from_name(s, kMod, fallback); }

} // namespace rona::core
