#include "rona/domain/model.h"
#include "rona/domain/platform_sources.h"
#include "rona/domain/clip_index.h"
#include "rona/domain/timeline.h"

#include <cstdio>
#include <unordered_set>
#include <utility>

namespace rona::core {
namespace {

template <typename T>
T value_or(const json& j, const char* key, T fallback) {
    const auto it = j.find(key);
    if (it == j.end() || it->is_null()) return fallback;
    return it->get<T>();
}

std::optional<float> opt_float(const json& j, const char* key) {
    const auto it = j.find(key);
    if (it == j.end() || it->is_null()) return std::nullopt;
    return it->get<float>();
}

std::optional<double> opt_double(const json& j, const char* key) {
    const auto it = j.find(key);
    if (it == j.end() || it->is_null()) return std::nullopt;
    return it->get<double>();
}

json opt_to_json(const std::optional<float>& v) { return v ? json(*v) : json(nullptr); }
json opt_to_json(const std::optional<double>& v) { return v ? json(*v) : json(nullptr); }

/// Legacy `.syntetika` sources used `{type:"video"|"image"|"camera", path}`.
/// Normalise them to the single OBS-backed schema so the renderer and Clip panel
/// only deal with one shape.
void migrateSource(json& source) {
    if (!source.is_object()) return;
    const std::string type = source.value("type", std::string());
    if (type != "video" && type != "image" && type != "camera") return;

    json settings = (source.contains("settings") && source["settings"].is_object())
                        ? source["settings"]
                        : json::object();
    const std::string path = source.value("path", std::string());

    json migrated = json{{"type", "obs"}};
    if (type == "video") {
        migrated["id"] = "ffmpeg_source";
        settings["is_local_file"] = true;
        settings["local_file"] = path;
        if (!settings.contains("looping")) settings["looping"] = true;
        if (!settings.contains("hw_decode")) settings["hw_decode"] = true;
    } else if (type == "image") {
        migrated["id"] = "image_source";
        settings["file"] = path;
    } else {
        migrated["id"] = platform_sources::kCamera;
    }
    migrated["settings"] = settings;
    source = std::move(migrated);
}

} // namespace

Effect default_transform() { return Effect{"clip_transform", true, {}, Param{1.0f, {}}}; }
Effect default_look() { return Effect{"layer_look", true, {}, Param{1.0f, {}}}; }

// --- Modulation -----------------------------------------------------------

void to_json(json& j, const Modulation& v) {
    j = json{{"source", std::string(to_string(v.source))},
             {"amount", v.amount},
             {"beats", v.beats},
             {"phase", v.phase},
             {"restart", v.restart},
             {"seed", v.seed}};
}

void from_json(const json& j, Modulation& v) {
    v = Modulation{};
    if (!j.is_object()) return;
    v.source = mod_source_from(value_or<std::string>(j, "source", "off"));
    v.amount = value_or<float>(j, "amount", 1.0f);
    v.beats = value_or<float>(j, "beats", 1.0f);
    v.phase = value_or<float>(j, "phase", 0.0f);
    v.restart = value_or<bool>(j, "restart", false);
    v.seed = value_or<uint32_t>(j, "seed", 0);
}

// --- Param ----------------------------------------------------------------

void to_json(json& j, const Param& v) {
    j = json{{"value", v.value}, {"modulation", v.modulation}};
    if (v.mod_config.mode != ModMode::Basic || v.mod_config.drawer_open)
        j["mod_config"] = v.mod_config;
}

void from_json(const json& j, Param& v) {
    v = Param{};
    if (!j.is_object()) return;
    v.value = value_or<float>(j, "value", 0.0f);
    if (const auto it = j.find("modulation"); it != j.end() && it->is_object())
        v.modulation = it->get<Modulation>();
    if (const auto it = j.find("mod_config"); it != j.end() && it->is_object()) {
        v.mod_config = it->get<ModConfig>();
        v.mod_config.base = v.value;
    }
}

// --- Effect ---------------------------------------------------------------

void to_json(json& j, const Effect& v) {
    j = json{{"kind", v.kind}, {"enabled", v.enabled}, {"params", v.params}, {"mix", v.mix}};
    if (!v.mask_path.empty()) j["mask_path"] = v.mask_path;
}

void from_json(const json& j, Effect& v) {
    v = Effect{};
    if (!j.is_object()) return;
    v.kind = value_or<std::string>(j, "kind", "");
    v.enabled = value_or<bool>(j, "enabled", true);
    if (const auto it = j.find("params"); it != j.end() && it->is_object())
        v.params = it->get<std::map<std::string, Param>>();
    if (const auto it = j.find("mix"); it != j.end() && it->is_object())
        v.mix = it->get<Param>();
    else
        v.mix = Param{1.0f, {}};
    if (const auto it = j.find("mask_path");
        it != j.end() && it->is_string())
        v.mask_path = it->get<std::string>();
}

// --- Audio editor state ---------------------------------------------------

void to_json(json& j, const AudioWarpMarker& v) {
    j = json{{"source_frame", v.source_frame}, {"beat", v.beat}};
}

void from_json(const json& j, AudioWarpMarker& v) {
    v = AudioWarpMarker{};
    if (!j.is_object()) return;
    v.source_frame = value_or<double>(j, "source_frame", 0.0);
    v.beat = value_or<double>(j, "beat", 0.0);
}

void to_json(json& j, const AudioEnvelopePoint& v) {
    j = json{{"beat", v.beat}, {"value", v.value}, {"curve", v.curve}};
}

void from_json(const json& j, AudioEnvelopePoint& v) {
    v = AudioEnvelopePoint{};
    if (!j.is_object()) return;
    v.beat = value_or<double>(j, "beat", 0.0);
    v.value = value_or<float>(j, "value", 0.0f);
    v.curve = value_or<float>(j, "curve", 0.0f);
}

void to_json(json& j, const AudioAdsr& v) {
    j = json{{"attack_beats", v.attack_beats},
             {"decay_beats", v.decay_beats},
             {"release_beats", v.release_beats},
             {"sustain", v.sustain}};
}

void from_json(const json& j, AudioAdsr& v) {
    v = AudioAdsr{};
    if (!j.is_object()) return;
    v.attack_beats = value_or<double>(j, "attack_beats", 0.0);
    v.decay_beats = value_or<double>(j, "decay_beats", 0.0);
    v.release_beats = value_or<double>(j, "release_beats", 0.0);
    v.sustain = value_or<float>(j, "sustain", 1.0f);
}

void to_json(json& j, const ClipAudioEdit& v) {
    j = json{{"source_sample_rate", v.source_sample_rate},
             {"source_frames", v.source_frames},
             {"source_offset_frames", v.source_offset_frames},
             {"source_length_frames", v.source_length_frames},
             {"clip_length_beats", v.clip_length_beats},
             {"warp_enabled", v.warp_enabled},
             {"warp_mode", v.warp_mode},
             {"warp_bpm", v.warp_bpm},
             {"warp_beats", v.warp_beats},
             {"warp_play_start", v.warp_play_start},
             {"warp_play_end", v.warp_play_end},
             {"warp_loop_beats", v.warp_loop_beats},
             {"warp_markers", v.warp_markers},
             {"adsr", v.adsr},
             {"volume_envelope", v.volume_envelope},
             {"pan_envelope", v.pan_envelope}};
}

void from_json(const json& j, ClipAudioEdit& v) {
    v = ClipAudioEdit{};
    if (!j.is_object()) return;
    v.source_sample_rate = value_or<double>(j, "source_sample_rate", 0.0);
    v.source_frames = value_or<int64_t>(j, "source_frames", 0);
    v.source_offset_frames = value_or<double>(j, "source_offset_frames", 0.0);
    v.source_length_frames = value_or<int64_t>(j, "source_length_frames", 0);
    v.clip_length_beats = value_or<double>(j, "clip_length_beats", 0.0);
    v.warp_enabled = value_or<bool>(j, "warp_enabled", false);
    v.warp_mode = value_or<std::string>(j, "warp_mode", "stretch");
    v.warp_bpm = value_or<double>(j, "warp_bpm", 0.0);
    v.warp_beats = value_or<double>(j, "warp_beats", 0.0);
    v.warp_play_start = value_or<double>(j, "warp_play_start", 0.0);
    v.warp_play_end = value_or<double>(j, "warp_play_end", 0.0);
    v.warp_loop_beats = value_or<double>(j, "warp_loop_beats", 0.0);
    if (const auto it = j.find("warp_markers"); it != j.end() && it->is_array()) {
        for (const auto& marker : *it) {
            if (marker.is_object()) v.warp_markers.push_back(marker.get<AudioWarpMarker>());
        }
    }
    if (const auto it = j.find("adsr"); it != j.end() && it->is_object())
        v.adsr = it->get<AudioAdsr>();
    if (const auto it = j.find("volume_envelope"); it != j.end() && it->is_array()) {
        for (const auto& point : *it) {
            if (point.is_object()) v.volume_envelope.push_back(point.get<AudioEnvelopePoint>());
        }
    }
    if (const auto it = j.find("pan_envelope"); it != j.end() && it->is_array()) {
        for (const auto& point : *it) {
            if (point.is_object()) v.pan_envelope.push_back(point.get<AudioEnvelopePoint>());
        }
    }
    normalizeClipAudioEdit(v);
}

// --- Clip -----------------------------------------------------------------

void to_json(json& j, const Clip& v) {
    j = json{{"id", v.id},
             {"name", v.name},
             {"source", v.source},
             {"params", v.params},
             {"speed", v.speed},
             {"bpm_multiplier", v.bpm_multiplier},
             {"mods", v.mods},
             {"play_mode", std::string(to_string(v.play_mode))},
             {"play_mode_away", std::string(to_string(v.play_mode_away))},
             {"sync_beats", opt_to_json(v.sync_beats)},
             {"sync_secs", opt_to_json(v.sync_secs)},
             {"sync_start", opt_to_json(v.sync_start)},
             {"duration", opt_to_json(v.duration)},
             {"media_secs", opt_to_json(v.media_secs)},
             {"transform", v.transform},
             {"effects", v.effects},
             {"macros", v.macros},
             {"input_recording", v.input_recording},
             {"autopilot", std::string(to_string(v.autopilot))},
             {"autopilot_duration_type", std::string(to_string(v.autopilot_duration_type))},
             {"autopilot_duration", v.autopilot_duration},
             {"autopilot_random", std::string(to_string(v.autopilot_random))},
             {"autopilot_loop", v.autopilot_loop},
             {"trigger", std::string(to_string(v.trigger))},
             {"beat_snap", v.beat_snap},
             {"ignore_column", v.ignore_column},
             {"fader_start", v.fader_start},
             {"color", v.color},
             {"opacity", v.opacity},
             {"width", v.width},
             {"height", v.height},
             {"blend", v.blend ? json(std::string(to_string(*v.blend))) : json(nullptr)},
             {"transition_secs", v.transition_secs},
             {"transition_blend",
              v.transition_blend ? json(std::string(to_string(*v.transition_blend)))
                                 : json(nullptr)},
             {"modulation", v.modulation},
             {"pos_x", v.pos_x},
             {"pos_y", v.pos_y},
             {"scale_x", v.scale_x},
             {"scale_y", v.scale_y},
             {"rotation_x", v.rotation_x},
             {"rotation_y", v.rotation_y},
             {"rotation_z", v.rotation_z},
             {"anchor_x", v.anchor_x},
             {"anchor_y", v.anchor_y},
             {"anchor_z", v.anchor_z},
             {"flip_h", v.flip_h},
             {"flip_v", v.flip_v},
             {"resize_mode", v.resize_mode},
             {"channels", v.channels},
             {"volume_db", v.volume_db},
             {"sample_gain_db", v.sample_gain_db},
             {"pan", v.pan},
             {"pitch", v.pitch},
             {"stretch_mode", v.stretch_mode},
             {"av_offset_ms", v.av_offset_ms},
             {"clip_target", v.clip_target},
             {"transport_mode", v.transport_mode},
             {"direction", v.direction},
             {"beat_loop", v.beat_loop},
             {"beats", v.beats},
             {"in_point", v.in_point},
             {"out_point", v.out_point},
             {"cue_point", v.cue_point},
             {"cue_points", v.cue_points},
             {"playhead", v.playhead},
             {"midi_clip", v.midi_clip}};
    if (v.pre_transform_count > 0 && !v.effects.empty())
        j["pre_transform_count"] = std::clamp(
            v.pre_transform_count, 0, static_cast<int>(v.effects.size()));
    if (!(v.audio_edit == ClipAudioEdit{})) j["audio_edit"] = v.audio_edit;
    // Additive only: legacy clips never get this key, so old project files stay byte-for-
    // byte schema compatible and older RONA builds simply ignore it on converted clips.
    if (v.clip_graph) j["clip_graph"] = *v.clip_graph;
    // Derived cook cache metadata: omitted for live clips so legacy JSON is unchanged.
    if (!(v.cook == CookMeta{})) j["cook"] = v.cook;
}

void from_json(const json& j, Clip& v) {
    v = Clip{};
    if (!j.is_object()) return;
    v.id = value_or<uint64_t>(j, "id", 0);
    v.name = value_or<std::string>(j, "name", "");
    if (const auto it = j.find("source"); it != j.end()) v.source = *it;
    migrateSource(v.source);
    v.params = value_or<std::array<float, kParamCount>>(j, "params", {});
    v.speed = value_or<float>(j, "speed", 1.0f);
    v.bpm_multiplier =
        std::clamp(value_or<float>(j, "bpm_multiplier", 1.0f), 0.0f, 2.0f);
    v.mods = value_or<std::array<Modulation, kParamCount>>(j, "mods", {});
    v.play_mode = play_mode_from(value_or<std::string>(j, "play_mode", "loop"));
    v.play_mode_away =
        play_mode_away_from(value_or<std::string>(j, "play_mode_away", "restart"));
    v.sync_beats = opt_float(j, "sync_beats");
    v.sync_secs = opt_float(j, "sync_secs");
    v.sync_start = opt_float(j, "sync_start");
    v.duration = opt_float(j, "duration");
    v.media_secs = opt_double(j, "media_secs");
    if (const auto it = j.find("transform"); it != j.end() && it->is_object())
        v.transform = it->get<Effect>();
    if (const auto it = j.find("effects"); it != j.end() && it->is_array())
        v.effects = it->get<std::vector<Effect>>();
    v.pre_transform_count = std::clamp(
        value_or<int>(j, "pre_transform_count", 0), 0,
        static_cast<int>(v.effects.size()));
    if (const auto it = j.find("macros"); it != j.end()) v.macros = *it;
    if (const auto it = j.find("input_recording"); it != j.end() && it->is_object())
        v.input_recording = *it;
    v.autopilot = autopilot_from(value_or<std::string>(j, "autopilot", "off"));
    v.autopilot_duration_type = autopilot_duration_from(
        value_or<std::string>(j, "autopilot_duration_type", "on_end"));
    v.autopilot_duration = value_or<float>(j, "autopilot_duration", 4.0f);
    v.autopilot_random =
        autopilot_random_from(value_or<std::string>(j, "autopilot_random", "any"));
    v.autopilot_loop = value_or<bool>(j, "autopilot_loop", false);
    v.trigger = trigger_style_from(value_or<std::string>(j, "trigger", "normal"));
    v.beat_snap = value_or<int>(j, "beat_snap", 0);
    v.ignore_column = value_or<bool>(j, "ignore_column", false);
    v.fader_start = value_or<int>(j, "fader_start", 0);
    v.color = value_or<int>(j, "color", 0);
    v.opacity = value_or<float>(j, "opacity", 1.0f);
    v.width = value_or<int>(j, "width", 0);
    v.height = value_or<int>(j, "height", 0);
    if (const auto it = j.find("blend"); it != j.end() && it->is_string())
        v.blend = blend_mode_from(it->get<std::string>());
    v.transition_secs = value_or<float>(j, "transition_secs", -1.0f);
    if (const auto it = j.find("transition_blend"); it != j.end() && it->is_string())
        v.transition_blend = blend_mode_from(it->get<std::string>());
    if (const auto it = j.find("modulation"); it != j.end() && it->is_object())
        v.modulation = it->get<std::map<std::string, ModConfig>>();
    v.pos_x = value_or<float>(j, "pos_x", 0.0f);
    v.pos_y = value_or<float>(j, "pos_y", 0.0f);
    v.scale_x = value_or<float>(j, "scale_x", 100.0f);
    v.scale_y = value_or<float>(j, "scale_y", 100.0f);
    v.rotation_x = value_or<float>(j, "rotation_x", 0.0f);
    v.rotation_y = value_or<float>(j, "rotation_y", 0.0f);
    v.rotation_z = value_or<float>(j, "rotation_z", 0.0f);
    v.anchor_x = value_or<float>(j, "anchor_x", 0.0f);
    v.anchor_y = value_or<float>(j, "anchor_y", 0.0f);
    v.anchor_z = value_or<float>(j, "anchor_z", 0.0f);
    v.flip_h = value_or<bool>(j, "flip_h", false);
    v.flip_v = value_or<bool>(j, "flip_v", false);
    v.resize_mode = value_or<int>(j, "resize_mode", 1);
    v.channels = value_or<std::array<bool, 4>>(j, "channels", {true, true, true, true});
    v.volume_db = value_or<float>(j, "volume_db", 0.0f);
    v.sample_gain_db =
        std::clamp(value_or<float>(j, "sample_gain_db", 0.0f), -60.0f, 24.0f);
    v.pan = std::clamp(value_or<float>(j, "pan", 0.0f), -1.0f, 1.0f);
    v.pitch = std::clamp(value_or<float>(j, "pitch", 1.0f), 0.25f, 4.0f);
    v.stretch_mode = std::clamp(value_or<int>(j, "stretch_mode", 0), 0, 2);
    v.av_offset_ms =
        std::clamp(value_or<float>(j, "av_offset_ms", 0.0f), -200.0f, 200.0f);
    v.clip_target = value_or<int>(j, "clip_target", 0);
    v.transport_mode = value_or<int>(j, "transport_mode", 0);
    v.direction = value_or<int>(j, "direction", 0);
    v.beat_loop = value_or<int>(j, "beat_loop", 0);
    v.beats = value_or<float>(j, "beats", 4.0f);
    v.in_point = value_or<float>(j, "in_point", -1.0f);
    v.out_point = value_or<float>(j, "out_point", -1.0f);
    v.cue_point = value_or<float>(j, "cue_point", -1.0f);
    if (!std::isfinite(v.cue_point)) v.cue_point = -1.0f;
    v.cue_points = value_or<std::vector<float>>(j, "cue_points", {});
    v.playhead = value_or<double>(j, "playhead", 0.0);
    if (const auto it = j.find("midi_clip"); it != j.end() && it->is_object())
        v.midi_clip = it->get<MidiClipData>();
    if (const auto it = j.find("audio_edit"); it != j.end() && it->is_object())
        v.audio_edit = it->get<ClipAudioEdit>();
    if (const auto it = j.find("clip_graph"); it != j.end() && it->is_object())
        v.clip_graph = it->get<ClipGraph>();
    if (const auto it = j.find("cook"); it != j.end() && it->is_object())
        v.cook = it->get<CookMeta>();
}

// --- Column / Deck --------------------------------------------------------

void to_json(json& j, const Column& v) { j = json{{"name", v.name}}; }
void from_json(const json& j, Column& v) { v.name = value_or<std::string>(j, "name", ""); }

void to_json(json& j, const Deck& v) {
    json rows = json::array();
    for (const auto& row : v.clips) {
        json slots = json::array();
        for (const auto& slot : row) slots.push_back(slot ? json(*slot) : json(nullptr));
        rows.push_back(std::move(slots));
    }
    j = json{{"name", v.name}, {"columns", v.columns}, {"clips", std::move(rows)}};
}

void from_json(const json& j, Deck& v) {
    v = Deck{};
    v.name = value_or<std::string>(j, "name", "");
    if (const auto it = j.find("columns"); it != j.end() && it->is_array())
        v.columns = it->get<std::vector<Column>>();
    if (const auto it = j.find("clips"); it != j.end() && it->is_array()) {
        for (const auto& row : *it) {
            std::vector<std::optional<Clip>> slots;
            if (row.is_array()) {
                for (const auto& slot : row)
                    slots.push_back(slot.is_object() ? std::optional<Clip>(slot.get<Clip>()) : std::nullopt);
            }
            v.clips.push_back(std::move(slots));
        }
    }
}

// --- LayerGroup -----------------------------------------------------------

void to_json(json& j, const LayerGroup& v) {
    j = json{{"name", v.name},      {"opacity", v.opacity}, {"opacity_mod", v.opacity_mod},
             {"blend", std::string(to_string(v.blend))},     {"bypass", v.bypass},
             {"solo", v.solo},      {"effects", v.effects}};
}

void from_json(const json& j, LayerGroup& v) {
    v = LayerGroup{};
    v.name = value_or<std::string>(j, "name", "");
    v.opacity = value_or<float>(j, "opacity", 1.0f);
    if (const auto it = j.find("opacity_mod"); it != j.end() && it->is_object())
        v.opacity_mod = it->get<Modulation>();
    v.blend = blend_mode_from(value_or<std::string>(j, "blend", "normal"));
    v.bypass = value_or<bool>(j, "bypass", false);
    v.solo = value_or<bool>(j, "solo", false);
    if (const auto it = j.find("effects"); it != j.end() && it->is_array())
        v.effects = it->get<std::vector<Effect>>();
}

// --- Crossfader -----------------------------------------------------------

void to_json(json& j, const Crossfader& v) {
    j = json{{"position", v.position},
             {"position_mod", v.position_mod},
             {"curve", std::string(to_string(v.curve))}};
}

void from_json(const json& j, Crossfader& v) {
    v = Crossfader{};
    v.position = value_or<float>(j, "position", 0.5f);
    if (const auto it = j.find("position_mod"); it != j.end() && it->is_object())
        v.position_mod = it->get<Modulation>();
    v.curve = crossfade_curve_from(value_or<std::string>(j, "curve", "linear"));
}

// --- AudioBus -------------------------------------------------------------

void to_json(json& j, const AudioBus& v) {
    j = json{{"name", v.name}, {"volume", v.volume}, {"pan", v.pan}, {"mute", v.mute}};
}

void from_json(const json& j, AudioBus& v) {
    v = AudioBus{};
    v.name = value_or<std::string>(j, "name", "Bus");
    v.volume = value_or<float>(j, "volume", 1.0f);
    v.pan = value_or<float>(j, "pan", 0.0f);
    v.mute = value_or<bool>(j, "mute", false);
}

// --- Layer ----------------------------------------------------------------

void to_json(json& j, const Layer& v) {
    json slots = json::array();
    for (const auto& slot : v.clips) slots.push_back(slot ? json(*slot) : json(nullptr));

    j = json{{"name", v.name},
             {"opacity", v.opacity},
             {"blend", std::string(to_string(v.blend))},
             {"bypass", v.bypass},
             {"solo", v.solo},
             {"transition_secs", v.transition_secs},
             {"master", v.master},
             {"volume", v.volume},
             {"pan", v.pan},
             {"transition_blend",
              v.transition_blend ? json(std::string(to_string(*v.transition_blend)))
                                 : json(nullptr)},
             {"ignore_column", v.ignore_column},
             {"audio_output", v.audio_output},
             {"color", v.color},
             {"opacity_mod", v.opacity_mod},
             {"transform", v.transform},
             {"effects", v.effects},
             {"look", v.look},
             {"overlay", v.overlay},
             {"group", v.group ? json(*v.group) : json(nullptr)},
             {"crossfade", std::string(to_string(v.crossfade))},
             {"instrument", v.instrument},
             {"audio_effects", v.audio_effects},
             {"clips", std::move(slots)}};
    if (v.id != 0) j["id"] = v.id;
}

void from_json(const json& j, Layer& v) {
    v = Layer{};
    v.id = value_or<uint64_t>(j, "id", 0);
    v.name = value_or<std::string>(j, "name", "");
    v.opacity = value_or<float>(j, "opacity", 1.0f);
    v.blend = blend_mode_from(value_or<std::string>(j, "blend", "normal"));
    v.bypass = value_or<bool>(j, "bypass", false);
    v.solo = value_or<bool>(j, "solo", false);
    v.transition_secs = value_or<float>(j, "transition_secs", 0.0f);
    if (const auto it = j.find("transition_blend"); it != j.end() && it->is_string())
        v.transition_blend = blend_mode_from(it->get<std::string>());
    v.ignore_column = value_or<int>(j, "ignore_column", 0);
    v.audio_output = value_or<size_t>(j, "audio_output", 0);
    v.color = value_or<int>(j, "color", 0);
    // M/A/V were added after the first project format, so old projects default to unity.
    v.master = value_or<float>(j, "master", 1.0f);
    v.volume = value_or<float>(j, "volume", 1.0f);
    v.pan = value_or<float>(j, "pan", 0.0f);
    if (const auto it = j.find("opacity_mod"); it != j.end() && it->is_object())
        v.opacity_mod = it->get<Modulation>();
    if (const auto it = j.find("transform"); it != j.end() && it->is_object())
        v.transform = it->get<Effect>();
    if (const auto it = j.find("effects"); it != j.end() && it->is_array())
        v.effects = it->get<std::vector<Effect>>();
    if (const auto it = j.find("look"); it != j.end() && it->is_object())
        v.look = it->get<Effect>();
    if (const auto it = j.find("overlay"); it != j.end()) v.overlay = *it;
    if (const auto it = j.find("group"); it != j.end() && !it->is_null())
        v.group = it->get<size_t>();
    v.crossfade = crossfade_side_from(value_or<std::string>(j, "crossfade", "none"));
    if (const auto it = j.find("instrument"); it != j.end() && it->is_object())
        v.instrument = it->get<LayerInstrumentSpec>();
    if (const auto it = j.find("audio_effects"); it != j.end() && it->is_array())
        v.audio_effects = it->get<std::vector<LayerAudioFxSpec>>();
    if (const auto it = j.find("clips"); it != j.end() && it->is_array()) {
        for (const auto& slot : *it)
            v.clips.push_back(slot.is_object() ? std::optional<Clip>(slot.get<Clip>()) : std::nullopt);
    }
}

// --- Composition ----------------------------------------------------------

void to_json(json& j, const Composition& v) {
    j = json{{"version", v.version},
             {"name", v.name},
             {"width", v.width},
             {"height", v.height},
             {"master", v.master},
             {"master_output_pair", v.master_output_pair},
             {"master_mod", v.master_mod},
             {"bpm", v.bpm},
             {"columns", v.columns},
             {"layers", v.layers},
             {"effects", v.effects},
             {"midi", v.midi},
             {"decks", v.decks},
             {"current_deck", v.current_deck},
             {"groups", v.groups},
             {"crossfader", v.crossfader},
             {"audio_buses", v.audio_buses},
             {"audio_effects", v.audio_effects},
             {"reactivity", v.reactivity},
             {"launch_quantise", std::string(to_string(v.launch_quantise))},
             {"dashboard", v.dashboard},
             {"dashboard_panel", dashboardConfigToJson(v.dashboard_panel)},
             {"next_id", v.next_id}};
    if (!v.clips.empty()) {
        json pool = json::object();
        for (const auto& [id, clip] : v.clips) pool[std::to_string(id)] = clip;
        j["clips"] = std::move(pool);
    }
    if (!v.timeline.empty()) j["timeline"] = v.timeline;
    if (!v.timeline_pages.empty()) {
        j["timelinePages"] = v.timeline_pages;
        j["activeTimelineId"] = v.active_timeline_id;
    }
    if (!v.stage_mapping.projectPath.empty() || v.stage_mapping.advancedDisplay) {
        j["stage_mapping"] = {{"project", v.stage_mapping.projectPath},
                              {"advanced_display", v.stage_mapping.advancedDisplay},
                              {"auto_connect", v.stage_mapping.autoConnect}};
    }
}

void from_json(const json& j, Composition& v) {
    v = Composition{};
    v.version = value_or<uint32_t>(j, "version", 1);
    v.name = value_or<std::string>(j, "name", "Untitled");
    v.width = value_or<uint32_t>(j, "width", 1280);
    v.height = value_or<uint32_t>(j, "height", 720);
    v.master = value_or<float>(j, "master", 1.0f);
    v.master_output_pair = std::clamp(value_or<int>(j, "master_output_pair", 0), 0, 31);
    if (const auto it = j.find("master_mod"); it != j.end() && it->is_object())
        v.master_mod = it->get<Modulation>();
    v.bpm = value_or<float>(j, "bpm", 120.0f);
    if (const auto it = j.find("columns"); it != j.end() && it->is_array())
        v.columns = it->get<std::vector<Column>>();
    if (const auto it = j.find("layers"); it != j.end() && it->is_array())
        v.layers = it->get<std::vector<Layer>>();
    if (const auto it = j.find("effects"); it != j.end() && it->is_array())
        v.effects = it->get<std::vector<Effect>>();
    if (const auto it = j.find("midi"); it != j.end()) v.midi = *it;
    if (const auto it = j.find("decks"); it != j.end() && it->is_array())
        v.decks = it->get<std::vector<Deck>>();
    v.current_deck = value_or<size_t>(j, "current_deck", 0);
    if (const auto it = j.find("groups"); it != j.end() && it->is_array())
        v.groups = it->get<std::vector<LayerGroup>>();
    if (const auto it = j.find("crossfader"); it != j.end() && it->is_object())
        v.crossfader = it->get<Crossfader>();
    if (const auto it = j.find("audio_buses"); it != j.end() && it->is_array())
        v.audio_buses = it->get<std::vector<AudioBus>>();
    for (Layer& layer : v.layers)
        if (layer.audio_output > v.audio_buses.size() &&
            !isDirectAudioOutput(layer.audio_output))
            layer.audio_output = 0;
    if (const auto it = j.find("audio_effects"); it != j.end() && it->is_array())
        v.audio_effects = it->get<std::vector<LayerAudioFxSpec>>();
    v.reactivity = value_or<float>(j, "reactivity", 1.0f);
    v.launch_quantise =
        launch_quantise_from(value_or<std::string>(j, "launch_quantise", "off"));
    v.dashboard = value_or<std::array<float, 8>>(j, "dashboard", {});
    if (const auto it = j.find("dashboard_panel"); it != j.end() && it->is_object())
        v.dashboard_panel = dashboardConfigFromJson(*it);
    else
        v.dashboard_panel = DashboardConfig{};
    normalizeDashboardConfig(v.dashboard_panel);
    v.stage_mapping = StageMappingRef{};
    if (const auto it = j.find("stage_mapping"); it != j.end() && it->is_object()) {
        v.stage_mapping.projectPath = value_or<std::string>(*it, "project", "");
        v.stage_mapping.advancedDisplay = value_or<bool>(*it, "advanced_display", false);
        v.stage_mapping.autoConnect = value_or<bool>(*it, "auto_connect", true);
    }
    v.next_id = value_or<uint64_t>(j, "next_id", 1);

    bool hasPool = false;
    if (const auto it = j.find("clips"); it != j.end() && it->is_object()) {
        hasPool = true;
        for (auto poolIt = it->begin(); poolIt != it->end(); ++poolIt) {
            if (!poolIt.value().is_object()) continue;
            Clip clip = poolIt.value().get<Clip>();
            uint64_t id = 0;
            try {
                id = std::stoull(poolIt.key());
            } catch (...) {
                id = 0;
            }
            if (id == 0) id = clip.id;
            if (id == 0) continue;
            clip.id = id;
            v.clips[id] = std::move(clip);
        }
    }
    bool hasTimeline = false;
    if (const auto it = j.find("timeline"); it != j.end() && it->is_object()) {
        hasTimeline = true;
        v.timeline = it->get<Timeline>();
    }
    bool hasTimelinePages = false;
    if (const auto it = j.find("timelinePages"); it != j.end() && it->is_array()) {
        for (const json& item : *it)
            if (item.is_object()) v.timeline_pages.push_back(item.get<TimelinePage>());
        if (!v.timeline_pages.empty()) hasTimelinePages = true;
    }
    if (const auto it = j.find("activeTimelineId"); it != j.end() && !it->is_null()) {
        if (it->is_number_unsigned()) {
            v.active_timeline_id = it->get<uint64_t>();
        } else if (it->is_number_integer()) {
            const auto value = it->get<int64_t>();
            if (value > 0) v.active_timeline_id = static_cast<uint64_t>(value);
        } else if (it->is_string()) {
            try {
                v.active_timeline_id = std::stoull(it->get<std::string>());
            } catch (...) {
                v.active_timeline_id = 0;
            }
        }
    }
    if (hasTimelinePages) {
        // Multi-page JSON is canonical; old readers only see the mirrored `timeline`.
        bool activeFound = false;
        for (const TimelinePage& page : v.timeline_pages) {
            if (v.active_timeline_id != 0 && page.id == v.active_timeline_id) {
                activeFound = true;
                break;
            }
        }
        if (!activeFound) v.active_timeline_id = v.timeline_pages.front().id;
        for (const TimelinePage& page : v.timeline_pages) {
            if (page.id == v.active_timeline_id) {
                v.timeline = page.timeline;
                hasTimeline = true;
                break;
            }
        }
    }

    // Repair clip ids: must be unique and non-zero because the renderer keys its source
    // cache by clip id.
    uint64_t maxId = v.next_id > 0 ? v.next_id - 1 : 0;
    auto bump = [&](const Clip& clip) {
        if (clip.id > maxId) maxId = clip.id;
    };
    for (const auto& layer : v.layers)
        for (const auto& slot : layer.clips)
            if (slot) bump(*slot);
    for (const auto& deck : v.decks)
        for (const auto& row : deck.clips)
            for (const auto& slot : row)
                if (slot) bump(*slot);
    // Pool ids participate in the same id space as grid/deck clips: include them before
    // repairing missing/duplicate grid ids so a repaired id can never collide with a pool
    // clip that is kept by buildClipPool().
    for (const auto& [id, clip] : v.clips) {
        (void)clip;
        if (id > maxId) maxId = id;
    }

    std::unordered_set<uint64_t> seen;
    auto repair = [&](Clip& clip) {
        if (clip.id == 0 || !seen.insert(clip.id).second) clip.id = ++maxId;
        seen.insert(clip.id);
    };
    for (auto& layer : v.layers)
        for (auto& slot : layer.clips)
            if (slot) repair(*slot);
    for (auto& deck : v.decks)
        for (auto& row : deck.clips)
            for (auto& slot : row)
                if (slot) repair(*slot);
    v.next_id = maxId + 1;

    // v3 additive sections. Legacy v2 projects (no clips/timeline keys) stay untouched so
    // save/load roundtrip JSON and equality remain identical.
    if (hasPool || hasTimeline || hasTimelinePages) {
        if (hasTimelinePages) {
            std::vector<std::string> repairLog;
            repairTimelinePages(v, &repairLog);
            for (const std::string& line : repairLog)
                std::fprintf(stderr, "rona: %s\n", line.c_str());
        } else if (hasTimeline) {
            std::vector<std::string> repairLog;
            repairTimeline(v.timeline, v, &repairLog);
            for (const std::string& line : repairLog)
                std::fprintf(stderr, "rona: %s\n", line.c_str());
        } else {
            ensureLayerIds(v);
        }
    }
}

Composition Composition::create_default() {
    Composition comp;
    comp.name = "Untitled";
    comp.width = 1280;
    comp.height = 720;
    comp.bpm = 120.0f;
    comp.decks.push_back(Deck{"Deck 1", {}, {}});

    for (int c = 0; c < 8; ++c) comp.columns.push_back(Column{"Column " + std::to_string(c + 1)});
    for (int l = 0; l < 3; ++l) {
        Layer layer;
        layer.name = "Layer " + std::to_string(l + 1);
        layer.clips.resize(comp.columns.size());
        comp.layers.push_back(std::move(layer));
    }
    return comp;
}

} // namespace rona::core
