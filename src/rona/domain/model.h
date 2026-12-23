#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "rona/domain/audio_edit.h"
#include "rona/domain/dashboard.h"
#include "nodes/modules/midi/midi_clip_data.h"
#include "rona/domain/modulation.h"
#include "rona/domain/types.h"

namespace rona::core {

using json = nlohmann::json;

struct Modulation {
    ModSource source = ModSource::Off;
    float amount = 1.0f;
    float beats = 1.0f;
    float phase = 0.0f;
    bool restart = false;
    uint32_t seed = 0;

    bool operator==(const Modulation&) const = default;
};

struct Param {
    float value = 0.0f;
    Modulation modulation{};
    ModConfig mod_config{};

    bool operator==(const Param&) const = default;
};

struct Effect {
    std::string kind;
    bool enabled = true;
    std::map<std::string, Param> params;
    Param mix{1.0f, {}};
    /// Optional mask file (SVG or raster image) for the `mask` effect. Kept empty for other
    /// effects so existing project files stay unchanged.
    std::string mask_path;
    /// UI-only: the effect card is collapsed in the inspector stack. Not serialized and
    /// ignored by equality so it never dirties undo/project comparisons.
    bool collapsed = false;

    bool operator==(const Effect& other) const {
        return kind == other.kind && enabled == other.enabled && params == other.params &&
               mix == other.mix && mask_path == other.mask_path;
    }
    bool is_default() const {
        return enabled && params.empty() && mix.value == 1.0f && mask_path.empty();
    }
};

Effect default_transform();
Effect default_look();

struct Clip {
    uint64_t id = 0;
    std::string name;
    json source = json::object(); ///< Tagged union, kept verbatim for compatibility.
    std::array<float, kParamCount> params{};
    /// Timeline playback rate (0.01–2.0 for OBS).
    float speed = 1.0f;
    /// BPM Sync multiplier: 0 = freeze, 0.0625 … 2.0 (OBS limit). 1 = normal.
    float bpm_multiplier = 1.0f;
    std::array<Modulation, kParamCount> mods{};
    PlayMode play_mode = PlayMode::Loop;
    PlayModeAway play_mode_away = PlayModeAway::Restart;
    std::optional<float> sync_beats;
    std::optional<float> sync_secs;
    std::optional<float> sync_start;
    std::optional<float> duration;
    std::optional<double> media_secs;
    Effect transform = default_transform();
    std::vector<Effect> effects;
    /// Number of leading `effects` entries that run BEFORE the clip transform
    /// (image -> pre-effects -> transform -> post-effects -> output). 0 keeps the legacy
    /// order where the transform runs first (image -> transform -> effects). Clamped to
    /// effects.size() whenever used.
    int pre_transform_count = 0;
    json macros = json::array();
    /// Recorded virtual-mouse automation for interactive sources (browser):
    /// {"enabled": bool, "loop": bool, "events": [{"t","type","x","y","button","delta"}]}
    json input_recording = json::object();
    Autopilot autopilot = Autopilot::Off;
    AutopilotDuration autopilot_duration_type = AutopilotDuration::OnEnd;
    float autopilot_duration = 4.0f; ///< beats or seconds, per duration type
    AutopilotRandom autopilot_random = AutopilotRandom::Any;
    bool autopilot_loop = false;
    TriggerStyle trigger = TriggerStyle::Normal;
    /// Per-clip launch quantisation override: 0 = follow composition, 1 = 1 beat,
    /// 2 = 1 bar, 3 = 2 bars, 4 = 4 bars, 5 = 1/2 bar, 6 = 1/4 bar, 7 = 8 bars,
    /// -1 = no quantise.
    int beat_snap = 0;
    /// Skip this clip when its column is triggered (Resolume's "ignore column").
    bool ignore_column = false;
    /// 0 = layer determined, 1 = on, 2 = off.
    int fader_start = 0;
    /// 0 = no tag, 1..8 = color tag.
    int color = 0;

    // --- video (Resolume clip panel "Video") ---
    float opacity = 1.0f;            ///< clip video opacity, 0..1
    int width = 0;                   ///< 0 = fit to output
    int height = 0;                  ///< 0 = fit to output
    std::optional<BlendMode> blend;  ///< nullopt = layer determined

    // --- transition ("Layer default" when negative / nullopt) ---
    float transition_secs = -1.0f;
    std::optional<BlendMode> transition_blend;

    /// Per-parameter modulation keyed by parameter path (e.g. "video/opacity").
    std::map<std::string, ModConfig> modulation;

    // --- transform / video presentation (2D renderer uses pos/scale/rotationZ) ---
    float pos_x = 0.0f;
    float pos_y = 0.0f;
    float scale_x = 100.0f;
    float scale_y = 100.0f;
    float rotation_x = 0.0f;
    float rotation_y = 0.0f;
    float rotation_z = 0.0f;
    float anchor_x = 0.0f;
    float anchor_y = 0.0f;
    float anchor_z = 0.0f;
    bool flip_h = false;
    bool flip_v = false;
    int resize_mode = 1; ///< 0 Fill, 1 Fit, 2 Stretch, 3 Original
    std::array<bool, 4> channels{true, true, true, true};

    // --- audio (clip track) ---
    float volume_db = 0.0f;      ///< Clip volume (also scales the layer audio path)
    /// Sample/audio-clip gain in dB. Applies only to this clip's own audio playback (and
    /// never to the layer fader or a MIDI instrument on the same layer).
    float sample_gain_db = 0.0f;
    float pan = 0.0f;
    /// Pitch multiplier applied by the audio time-stretcher. 1.0 locks pitch to the
    /// source, so changing speed/tempo never shifts the pitch.
    float pitch = 1.0f;
    /// 0 = auto (stretch only when rate or pitch differs from 1), 1 = off (native
    /// playback), 2 = always (run the stretcher even at 1x).
    int stretch_mode = 0;
    /// A/V calibration in milliseconds, -200..200. Positive delays audio relative to
    /// the video so buffer latency can be compensated.
    float av_offset_ms = 0.0f;

    // --- trigger / transport selectors ---
    int clip_target = 0;   ///< 0 Composition, 1 Active Layer, 2 Own Layer, 3 Free Layer
    int transport_mode = 0; ///< 0 Timeline, 1 BPM, 2 Manual
    int direction = 0;     ///< 0 Forward, 1 Reverse, 2 Pause, 3 Random
    int beat_loop = 0;     ///< 0 Off .. 5 = 1/16
    float beats = 4.0f;    ///< BPM transport cycle length

    // --- trim: seconds; negative means "media start/end" ---
    float in_point = -1.0f;
    float out_point = -1.0f;
    /// Playback start ("cue") in source-media seconds, independent of the In/Out trim.
    /// Negative means "start at In". The loop still runs over the whole [In, Out] window;
    /// the start point is clamped into that window and only applies when the clip starts.
    float cue_point = -1.0f;
    std::vector<float> cue_points;
    double playhead = 0.0;

    // --- DAW MIDI Clip data (edited via MIDI Clip Panel, feeds Layer Instrument or Node MIDI In) ---
    MidiClipData midi_clip;

    // --- Audio editor state (frame/beat region, warp markers, ADSR, clip envelopes) ---
    ClipAudioEdit audio_edit;

    bool operator==(const Clip&) const = default;
};

/// Number of leading clip effects that execute before the clip transform (clamped).
inline int clipPreTransformCount(const Clip& clip) {
    const int count = static_cast<int>(clip.effects.size());
    return clip.pre_transform_count < 0          ? 0
           : clip.pre_transform_count > count    ? count
                                                 : clip.pre_transform_count;
}

/// Media file behind a clip's source settings (local_file or legacy path), or empty.
inline std::string clipSourceMediaFile(const Clip& clip) {
    if (!clip.source.is_object()) return {};
    const auto settings = clip.source.find("settings");
    if (settings != clip.source.end() && settings->is_object()) {
        const auto file = settings->find("local_file");
        if (file != settings->end() && file->is_string()) return file->get<std::string>();
    }
    const auto path = clip.source.find("path");
    if (path != clip.source.end() && path->is_string()) return path->get<std::string>();
    return {};
}

/// True for containers that only carry audio, so no video decoder is required.
inline bool isAudioOnlyMediaFile(const std::string& path) {
    const auto dot = path.find_last_of('.');
    if (dot == std::string::npos) return false;
    std::string ext = path.substr(dot + 1);
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext == "mp3" || ext == "wav" || ext == "ogg" || ext == "aac" || ext == "flac" ||
           ext == "m4a" || ext == "opus" || ext == "wma" || ext == "aiff";
}

/// True when a media/video clip with a warp map should render its picture through the
/// native `rona_media` decoder: that source follows the engine playhead per frame, so it
/// can retime to the warped audio (beat -> source frame) instead of its own ffmpeg clock.
inline bool clipVideoFollowsWarp(const Clip& clip) {
    const std::string sid = clip.source.value("id", std::string());
    const std::string type = clip.source.value("type", std::string());
    const bool media = sid == "ffmpeg_source" || sid == "vlc_source" ||
                       sid == "rona_media" || type == "video";
    if (!media || !audioWarpValid(clip.audio_edit)) return false;
    // Audio-only media never needs the video decoder (its audio still uses the warp cache).
    return !isAudioOnlyMediaFile(clipSourceMediaFile(clip));
}

/// Reference tempo for the BPM Sync clock: at 120 BPM a multiplier of 1 plays at 1x.
inline constexpr float kBpmSyncReference = 120.0f;

/// Rate sent to the media source. Timeline uses speed. BPM Sync follows RONA's tempo:
/// multiplier 1 is native speed at 120 BPM, and changing the project BPM scales audio and
/// video together (clamped to the OBS 0.01x..2x range so both stay in lock-step).
/// Zero means freeze (handled by pausing the source).
inline float clipPlaybackRate(const Clip& clip, float bpm = kBpmSyncReference) {
    if (clip.transport_mode == 1) {
        if (clip.bpm_multiplier <= 0.0f) return 0.0f;
        const float syncBpm = std::clamp(bpm, 1.0f, 400.0f);
        return std::clamp(clip.bpm_multiplier * (syncBpm / kBpmSyncReference), 0.01f, 2.0f);
    }
    return std::clamp(clip.speed, 0.01f, 2.0f);
}

/// Trim window in source-media seconds. `duration` <= 0 means "unknown": an open Out
/// falls back to the explicit out_point (or the In when there is none).
inline double clipTrimInSeconds(const Clip& clip, double duration = 0.0) {
    double in = clip.in_point >= 0.0f ? static_cast<double>(clip.in_point) : 0.0;
    if (!std::isfinite(in)) in = 0.0;
    in = std::max(0.0, in);
    if (duration > 0.0) in = std::clamp(in, 0.0, duration);
    return in;
}

inline double clipTrimOutSeconds(const Clip& clip, double duration) {
    const double in = clipTrimInSeconds(clip, duration);
    double out = clip.out_point > 0.0f ? static_cast<double>(clip.out_point)
                                       : (duration > 0.0 ? duration : in);
    if (!std::isfinite(out)) out = duration > 0.0 ? duration : in;
    if (duration > 0.0) out = std::clamp(out, 0.0, duration);
    return std::max(in, out);
}

/// Where playback begins when the clip is triggered (or restarted): the explicit cue when
/// set, otherwise the trim In. Always clamped into the active trim window so trimming
/// In/Out can never leave a stale start outside the playable region.
inline double clipPlayStartSeconds(const Clip& clip, double duration = 0.0) {
    const double in = clipTrimInSeconds(clip, duration);
    const double out = clipTrimOutSeconds(clip, duration);
    double start = clip.cue_point >= 0.0f ? static_cast<double>(clip.cue_point) : in;
    if (!std::isfinite(start)) start = in;
    return std::clamp(start, in, std::max(in, out));
}

/// OBS media source speed_percent. A freeze (rate 0) uses 100% and is paused by the UI.
inline int clipSpeedPercent(const Clip& clip, float bpm = kBpmSyncReference) {
    const float rate = clipPlaybackRate(clip, bpm);
    if (rate <= 0.0f) return 100;
    return std::clamp(static_cast<int>(std::lround(rate * 100.0f)), 1, 200);
}

/// True when the clip's audio has to be time-stretched (pitch preserved) instead of
/// played at its native rate. Stretch mode 0 keeps the stretcher lazy: nothing is
/// allocated while the clip plays at 1x with locked pitch.
/// Media seconds occupied by one project beat in the clip's source timeline at its current
/// playback rate (Timeline: speed; BPM: multiplier x project BPM / 120). Trimming a loop to
/// a whole number of these keeps every repeat locked to the beat grid when it plays.
inline double clipBeatSeconds(const Clip& clip, float projectBpm = kBpmSyncReference) {
    const double rate =
        std::clamp(static_cast<double>(clipPlaybackRate(clip, projectBpm)), 0.01, 2.0);
    const double bpm = std::clamp(static_cast<double>(projectBpm), 1.0, 400.0);
    return rate * 60.0 / bpm;
}

/// True for a forward Loop media clip playing a trimmed range (In/Out set). Those repeats
/// must stay beat-accurate, so they are driven by the engine clock + native rona_media
/// decoder instead of OBS's ffmpeg_source, whose In/Out boundary is chased by UI-thread
/// seeks on every wrap (each seek adds latency and keyframe snapping, drifting off-beat
/// over several loops). Warped clips and untrimmed native loops keep their existing paths.
inline bool clipNeedsPreciseTrimLoop(const Clip& clip) {
    if (clip.play_mode != PlayMode::Loop || clip.direction != 0) return false;
    if (clip.transport_mode == 2) return false; // Manual scrub / frozen
    const std::string sid = clip.source.value("id", std::string());
    const std::string type = clip.source.value("type", std::string());
    const bool media = sid == "ffmpeg_source" || sid == "vlc_source" ||
                       sid == "rona_media" || type == "video";
    if (!media) return false;
    if (clip.in_point <= 0.015f && clip.out_point <= 0.0f) return false;
    if (clip.transport_mode == 1 && clip.bpm_multiplier <= 0.0f) return false;
    if (audioWarpValid(clip.audio_edit)) return false; // warp cache already engine-driven
    return true;
}

/// Engine loop clips with a picture render through rona_media; audio-only files just need
/// the engine clock (no video decoder swap).
inline bool clipUsesEngineLoopVideo(const Clip& clip) {
    return clipNeedsPreciseTrimLoop(clip) && !isAudioOnlyMediaFile(clipSourceMediaFile(clip));
}

inline bool clipNeedsStretch(const Clip& clip, float bpm = kBpmSyncReference) {
    if (clip.stretch_mode == 1) return false;
    if (clip.stretch_mode == 2) return true;
    const float rate = clipPlaybackRate(clip, bpm);
    return std::fabs(rate - 1.0f) > 0.001f ||
           std::fabs(clip.pitch - 1.0f) > 0.001f;
}

struct Column {
    std::string name;
    bool operator==(const Column&) const = default;
};

struct Deck {
    std::string name;
    std::vector<Column> columns;
    std::vector<std::vector<std::optional<Clip>>> clips;
    bool operator==(const Deck&) const = default;
};

struct LayerGroup {
    std::string name;
    float opacity = 1.0f;
    Modulation opacity_mod{};
    BlendMode blend = BlendMode::Normal;
    bool bypass = false;
    bool solo = false;
    std::vector<Effect> effects;
    bool operator==(const LayerGroup&) const = default;
};

struct Crossfader {
    float position = 0.5f;
    Modulation position_mod{};
    CrossfadeCurve curve = CrossfadeCurve::Linear;
    bool operator==(const Crossfader&) const = default;
};

/// An internal audio bus (Ableton-style group channel). Layers route their audio here and
/// the bus sums into the composition master. Master itself is implicit (output index 0) and
/// is not stored as a bus.
struct AudioBus {
    std::string name = "Bus";
    float volume = 1.0f;
    float pan = 0.0f;
    bool mute = false;
    bool operator==(const AudioBus&) const = default;
};

/// Extended values for Layer::audio_output. Values below this range remain the legacy
/// Master(0)/Bus(1..N) routing and therefore remain compatible with older projects.
constexpr size_t kDirectAudioOutputBase = 1000;
inline bool isDirectAudioOutput(size_t output) {
    return output >= kDirectAudioOutputBase && output < kDirectAudioOutputBase + 32;
}
inline int directAudioOutputPair(size_t output) {
    return isDirectAudioOutput(output)
               ? static_cast<int>(output - kDirectAudioOutputBase)
               : -1;
}

struct Layer {
    std::string name;
    float opacity = 1.0f; ///< V: video opacity
    BlendMode blend = BlendMode::Normal;
    bool bypass = false;
    bool solo = false;
    float transition_secs = 0.0f;
    /// Layer control (Resolume-style): M is post-fader for video and audio, A is audio only.
    float master = 1.0f;
    float volume = 1.0f;
    float pan = 0.0f;
    /// nullopt = use the layer's compositing blend during the transition.
    std::optional<BlendMode> transition_blend;
    int ignore_column = 0; ///< 0 layer determined, 1 ignore, 2 never ignore
    /// Audio routing: 0 = master, 1..N = Composition::audio_buses[n - 1].
    size_t audio_output = 0;
    int color = 0;         ///< 0..5 colour tag
    Modulation opacity_mod{};
    Effect transform = default_transform();
    std::vector<Effect> effects;
    Effect look = default_look();
    json overlay = nullptr;
    std::optional<size_t> group;
    CrossfadeSide crossfade = CrossfadeSide::None;
    /// DAW Track Instrument shared across all MIDI Clips on this layer (Built-in or VST).
    LayerInstrumentSpec instrument;
    /// Optional Layer Audio FX chain processing both the Layer Instrument and clip media audio.
    std::vector<LayerAudioFxSpec> audio_effects;
    std::vector<std::optional<Clip>> clips;
    bool operator==(const Layer&) const = default;
};

struct Composition {
    uint32_t version = 1;
    std::string name = "Untitled";
    uint32_t width = 1280;
    uint32_t height = 720;
    float master = 1.0f;
    /// Physical ASIO stereo pair used by the Composition Master output (0 = channels 1/2).
    int master_output_pair = 0;
    Modulation master_mod{};
    float bpm = 120.0f;
    std::vector<Column> columns;
    std::vector<Layer> layers;
    std::vector<Effect> effects;
    json midi = json::object();
    std::vector<Deck> decks;
    size_t current_deck = 0;
    std::vector<LayerGroup> groups;
    Crossfader crossfader{};
    /// Internal audio buses. Layers route to one with Layer::audio_output (1-based).
    std::vector<AudioBus> audio_buses;
    /// Composition Master Audio FX chain processing the summed master output.
    std::vector<LayerAudioFxSpec> audio_effects;
    float reactivity = 1.0f;
    LaunchQuantise launch_quantise = LaunchQuantise::Off;
    /// Eight global dashboard macros, 0..1, usable as modulation sources.
    std::array<float, 8> dashboard{};
    /// User-designed Dashboard Panel layouts and control definitions.
    DashboardConfig dashboard_panel{};
    uint64_t next_id = 1;

    bool operator==(const Composition&) const = default;

    /// The Rust model's `Composition::default()`: 1280x720, 4 layers, 8 columns.
    static Composition create_default();
};

void to_json(json& j, const Modulation& v);
void from_json(const json& j, Modulation& v);
void to_json(json& j, const Param& v);
void from_json(const json& j, Param& v);
void to_json(json& j, const Effect& v);
void from_json(const json& j, Effect& v);
void to_json(json& j, const Clip& v);
void from_json(const json& j, Clip& v);
void to_json(json& j, const Column& v);
void from_json(const json& j, Column& v);
void to_json(json& j, const Deck& v);
void from_json(const json& j, Deck& v);
void to_json(json& j, const LayerGroup& v);
void from_json(const json& j, LayerGroup& v);
void to_json(json& j, const Crossfader& v);
void from_json(const json& j, Crossfader& v);
void to_json(json& j, const AudioBus& v);
void from_json(const json& j, AudioBus& v);
void to_json(json& j, const Layer& v);
void from_json(const json& j, Layer& v);
void to_json(json& j, const Composition& v);
void from_json(const json& j, Composition& v);

} // namespace rona::core
