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
#include "rona/domain/cook.h"
#include "rona/domain/dashboard.h"
#include "nodes/core/node_graph.h"
#include "nodes/modules/midi/midi_clip_data.h"
#include "rona/domain/modulation.h"
#include "rona/domain/timeline.h"
#include "rona/domain/types.h"
#include "syntetika/media/clip_runtime.h"
#include "syntetika/media/playback_policy.h"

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

/// Optional node-composition binding attached to a clip. Absent on every legacy clip, so
/// old projects keep their exact schema and playback path. When present, the graph is the
/// authoring source for the media wrapper node while the legacy Clip fields remain a
/// mirror so older RONA builds and the current engine can still read the clip.
struct ClipGraph {
    int version = 1;
    std::string kind = "media_clip";
    NodeGraph graph;

    bool operator==(const ClipGraph&) const = default;
};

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

    /// Node composition opt-in ("Convert to Node"). Nullopt = legacy clip pipeline.
    std::optional<ClipGraph> clip_graph;

    /// Derived Freeze/Cook cache metadata (baked file lives in the cache directory).
    CookMeta cook;

    bool operator==(const Clip&) const = default;
};

/// Builds the default AV node graph from a legacy clip (media.video + media.audio ->
/// clip_output). Old single-wrapper graphs (`kind == "media_clip"`) stay supported.
ClipGraph clipGraphFromClip(const Clip& clip);
/// Finds the legacy media wrapper node inside a clip graph (nullptr when absent).
const NodeGraphNode* clipGraphMediaNode(const ClipGraph& graph);
const NodeGraphNode* clipGraphVideoNode(const ClipGraph& graph);
const NodeGraphNode* clipGraphAudioNode(const ClipGraph& graph);
const NodeGraphNode* clipGraphOutputNode(const ClipGraph& graph);
/// True for the split AV graph representation (media.video/media.audio -> clip_output).
bool clipHasSplitMediaGraph(const Clip& clip);
/// Control-cable links `media.audio.timeline -> media.video.timeline` (audioNodeId, videoNodeId).
std::vector<std::pair<uint32_t, uint32_t>> clipGraphTimelineLinks(const Clip& clip);
/// audioNodeId driving `videoNodeId` through the timeline cable (0 = free-running).
uint32_t clipGraphTimelineDriverFor(const Clip& clip, uint32_t videoNodeId);
bool clipGraphHasVideoLane(const Clip& clip);
bool clipGraphHasAudioLane(const Clip& clip);
std::string clipGraphVideoFile(const Clip& clip);
std::string clipGraphAudioFile(const Clip& clip);
/// Asset path / audio-edit state for a specific media.audio node (nodeId 0 picks the first
/// audio node, matching clipGraphAudioFile / clipGraphAudioEdit).
std::string clipGraphAudioFileForNode(const Clip& clip, uint32_t nodeId);
bool clipGraphAudioEditForNode(const Clip& clip, uint32_t nodeId, ClipAudioEdit& out);
/// Audio file the playback engine should decode for this clip. For split graphs this is the
/// media.audio asset (empty when muted or absent); legacy clips return their media file.
std::string clipPlaybackAudioFile(const Clip& clip);
/// Split graphs silence the video source's embedded audio so only the audio lane speaks.
bool clipMuteNativeMediaAudio(const Clip& clip);
/// Compiles a split ClipGraph into headless Media Core lanes (shared clip transport).
bool clipGraphToLanes(const Clip& clip, float projectBpm,
                      std::vector<syntetika::media::MediaLaneConfig>& out);
/// One active audio lane compiled from a split ClipGraph media.audio node, including the
/// node-owned audio editor shape (ADSR/envelopes/warp map) used by AudioEngine.
struct ClipGraphAudioLane {
    uint32_t nodeId = 0;
    syntetika::media::MediaLaneConfig lane;
    ClipAudioEdit audioEdit;
};
/// Compiles file-backed media.audio nodes into a lane plan. Muted lanes are skipped by
/// default; `includeMuted` keeps them (as silent voices) so a muted audio node can still
/// drive the timeline cable for its linked media.video node.
bool clipGraphAudioLanes(const Clip& clip, float projectBpm,
                         std::vector<ClipGraphAudioLane>& out, bool includeMuted = false);
/// Cheap content fingerprint for the audio-lane compiler output: changes whenever an
/// audio lane's asset, params, audio edit or clip fallback values change. Used to cache
/// compiled ClipPlans per clip across ticks.
uint64_t clipGraphAudioPlanFingerprint(const Clip& clip, float projectBpm);
/// Returns the active (unmuted, file-backed) audio lane of a split ClipGraph, if any.
bool clipGraphAudioLane(const Clip& clip, float projectBpm,
                        syntetika::media::MediaLaneConfig& out);
/// True when this clip's audio should be played by AudioEngine (legacy file media or
/// split ClipGraph audio lane). Muted split audio lanes return false.
bool clipNeedsEngineAudio(const Clip& clip);
/// Audio-editor state belonging to the media.audio lane (split ClipGraphs keep their own
/// audio edit on the node; replaces should not inherit the video's warp markers).
bool clipGraphAudioEdit(const Clip& clip, ClipAudioEdit& out);
/// Video file the renderer should open. For split ClipGraphs this comes straight from the
/// media.video node asset (legacy clips return their clip source file).
std::string clipEngineVideoFile(const Clip& clip);
/// True when the clip's media.video node is marked `data["rona_hw_decode"]=true` by Batch
/// Optimize Media (H.264 short-GOP preset). Such clips use the hardware video path
/// (`ffmpeg_source` with hw_decode=true) while audio stays on the engine lane; plain media
/// and HAP/HAP Alpha clips keep the native rona_media path.
bool clipUsesHardwareVideoPath(const Clip& clip);
/// False for audio-only split ClipGraphs (or clips whose video cable is disconnected from
/// Clip Output) so the renderer skips creating an empty video slot.
bool clipEngineHasVideoLane(const Clip& clip);
/// True when at least one node is wired upstream of Clip Output's video input.
bool clipGraphVideoRouteActive(const Clip& clip);
/// True when `nodeId` feeds the given Clip Output port ("video", "audio", "midi") through
/// the graph cables. Used by runtime routing so disconnecting a cable immediately removes
/// the corresponding lane from rendering/playback.
bool clipGraphNodeRoutesToOutput(const Clip& clip, uint32_t nodeId, const char* outputPort);
/// True when a split ClipGraph contains visual effect/source nodes beyond the plain
/// media.video -> clip_output lane, so the video lane must render through the node graph
/// renderer instead of the direct native media source.
bool clipGraphUsesNodeVisuals(const Clip& clip);
/// Derived visual NodeGraph JSON for NodeGraphSource: clip_output becomes output and its
/// video cable feeds the output texture input; the audio lane is handled by AudioEngine.
json clipGraphNodeVisualJson(const Clip& clip);
/// Graph editing commands used by drop targets and Clip Panel cards. They require (or
/// auto-create via Convert) a split media_graph clip and sync the legacy mirror.
bool clipGraphSetMediaAsset(Clip& clip, bool audio, const std::string& assetPath);
/// Replace the video + audio media of a split media ClipGraph in place while preserving
/// every non-media node (visual effects, MIDI, output) and clip property (effects chain,
/// transform, modulation, blend, opacity, audio mix...). Both the media.video lane and the
/// paired media.audio lane(s) move to assetPath; a missing audio lane is created when the
/// new file has audio. When the new file has no audio the old paired audio lane is removed
/// so the video runs free. Warp/cue metadata from the previous file is cleared and the
/// probed duration is stored on the lanes. Returns false for non-media clips.
bool clipGraphReplaceMediaAsset(Clip& clip, const std::string& assetPath, bool hasAudio,
                                double durationSeconds = 0.0);
bool clipGraphRemoveMediaLane(Clip& clip, bool audio);
bool clipGraphSetAudioMuted(Clip& clip, bool muted);
/// Refreshes the media node params/data from the legacy clip mirror (Clip -> graph).
void syncClipGraphFromClip(Clip& clip);
/// Applies the primary media node params/data into the legacy clip mirror (graph -> Clip).
/// Returns true when at least one field changed.
bool syncClipFromClipGraph(Clip& clip);

// --- Clip Transform node (source -> transform -> output) -----------------------
/// True for the visual `transform` node that stores the Clip panel transform in a clip
/// graph. Marked with node.data["clip_transform"]=true so the graph renderer bypasses the
/// node itself: the renderer keeps applying the clip-level transform (including
/// modulation/scale W/H/anchor), and the node is the editable source of truth in the
/// Node Editor. Default clip graphs are `source -> transform -> output`.
bool clipGraphNodeIsClipTransform(const NodeGraphNode& node);
/// Finds the canonical clip-transform node inside `graph` (nullptr when absent).
const NodeGraphNode* clipGraphClipTransformNode(const NodeGraph& graph);
/// Ensures `graph` has one canonical clip-transform node feeding the visual output.
/// Inserts one (seeded from the given transform values) when missing, or adopts an
/// existing plain transform node that directly feeds output. Returns true when changed.
bool ensureClipTransformNodeInGraph(NodeGraph& graph, float posX, float posY, float scaleX,
                                    float scaleY, float rotation, float anchorX, float anchorY);
/// Ensures the clip's visual graph (split ClipGraph or rona_nodes source graph) carries
/// the canonical transform node and mirrors it into the Clip transform fields.
bool ensureClipTransformNode(Clip& clip);
/// Reads the canonical Transform node's id and raw params JSON from the clip's visible
/// graph (split ClipGraph or rona_nodes source graph). Returns false when absent.
bool clipTransformNodeParams(const Clip& clip, uint32_t& nodeId, json& params);
/// Copies the canonical Transform node params into the Clip transform mirror (Node Editor
/// is the source of truth). Returns true when any clip transform field changed.
bool syncClipTransformFromNode(Clip& clip);
/// Writes the Clip transform mirror into the canonical Transform node params. Returns true
/// when the node/graph changed.
bool syncClipTransformNodeFromClip(Clip& clip);
/// Applies a clip Resize mode (0 Fill, 1 Fit, 2 Stretch, 3 Original) as the clip's sole
/// sizing rule: clears the explicit Resize box and manual scale/position/anchor, resets the
/// bases of transform modulation channels (legacy `transform/*` and canonical Transform
/// node `param/<nodeId>:*` channels), and syncs the ClipGraph / Transform node mirror so the
/// node renderer sees the same fit.
void applyClipFitMode(Clip& clip, int resizeMode);

// --- Clip Graph v3 (canonical media + MIDI clip graph) -------------------------
/// True when this clip kind is auto-represented by a ClipGraph: media video/audio clips
/// and MIDI clips (pure or hybrid). Other source kinds keep the legacy pipeline for now.
bool clipSupportsNodeGraph(const Clip& clip);
/// Synthesizes/upgrades the canonical ClipGraph (`kind == "clip_graph"`, version 5)
/// from the legacy Clip fields when the clip supports it. Returns true when a graph was
/// created or upgraded.
bool ensureClipGraph(Clip& clip);
/// Builds a fresh v3 ClipGraph from legacy Clip fields (media and/or MIDI nodes).
ClipGraph makeClipGraphFromClip(const Clip& clip);
/// Finds the canonical MIDI Clip node inside a clip graph (nullptr when absent).
const NodeGraphNode* clipGraphMidiNode(const ClipGraph& graph);
/// Reads/writes the canonical MIDI Clip data stored on the `midi_clip` node
/// (`data["midi_clip"]` plus the node-editor preview mirror `data["notes"]`).
bool clipGraphMidiData(const Clip& clip, MidiClipData& out);
bool clipGraphSetMidiData(Clip& clip, const MidiClipData& data);
/// Stores Warp / audio-editor state on the media.audio lane node and mirrors it on Clip.
bool clipGraphSetAudioEdit(Clip& clip, const ClipAudioEdit& edit);
/// Audio Clip / Warp panel write-back: updates the media.audio lane node from the clip
/// mirror fields the editor owns (trim, cue, gain, pitch, direction, warp/envelope edit).
bool clipGraphSetAudioLaneState(Clip& clip, const ClipAudioEdit& edit, float inPoint,
                                float outPoint, float cuePoint,
                                const std::vector<float>& cuePoints, float sampleGainDb,
                                float pitch, int direction, uint32_t audioNodeId = 0);
/// True when the clip graph contains a `midi_clip` node wired to `clip_output.midi`.
bool clipGraphMidiRoutesToLayer(const Clip& clip);
/// True when a clip-level instrument node is wired from MIDI to `clip_output.audio`.
bool clipGraphHasClipInstrument(const Clip& clip);
/// Compiles the connected clip-level instrument node into a LayerInstrumentSpec
/// (LayerSynthEngine runs it just like a layer instrument, without touching the audio
/// thread with graph JSON).
bool clipGraphClipInstrument(const Clip& clip, LayerInstrumentSpec& out);
/// Cheap alloc-free fingerprint of the graph routing + instrument-node params/data
/// used to cache clip instrument specs across UI ticks.
uint64_t clipGraphClipInstrumentFingerprint(const Clip& clip);
/// Adds an instrument node inside the clip graph, wires MIDI -> instrument ->
/// clip_output.audio and (by default) detaches the automatic route to the layer
/// instrument so the MIDI clip is not double-triggered.
bool clipGraphAddClipInstrument(Clip& clip, const std::string& nodeType = "synth");
/// Graph-level variant used by the Node Editor before it notifies the host.
bool addClipInstrumentToGraph(NodeGraph& graph, const std::string& nodeType,
                              const MidiClipData* initialMidi = nullptr);
/// Reconciles a graph edit: when an instrument becomes connected for the first time, the
/// MIDI -> clip_output.midi cable is detached (manual re-add still enables split routing).
bool clipGraphReconcileAfterEdit(Clip& clip, const NodeGraph& previousGraph);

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

/// True when this clip can be converted into the first node-composition bridge (media
/// clips with a file/source path). Non-media sources keep their legacy pipeline for now.
inline bool clipCanConvertToNode(const Clip& clip) {
    const std::string sid = clip.source.value("id", std::string());
    const std::string type = clip.source.value("type", std::string());
    const bool media = sid == "ffmpeg_source" || sid == "vlc_source" ||
                       sid == "rona_media" || type == "video";
    return media && !clipSourceMediaFile(clip).empty();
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
inline constexpr float kBpmSyncReference = syntetika::media::kBpmSyncReference;

inline syntetika::media::PlayMode toMediaPlayMode(PlayMode mode) {
    switch (mode) {
    case PlayMode::Loop:
        return syntetika::media::PlayMode::Loop;
    case PlayMode::Bounce:
        return syntetika::media::PlayMode::Bounce;
    case PlayMode::Random:
        return syntetika::media::PlayMode::Random;
    case PlayMode::OnceClear:
        return syntetika::media::PlayMode::OnceClear;
    case PlayMode::OnceHold:
        return syntetika::media::PlayMode::OnceHold;
    }
    return syntetika::media::PlayMode::Loop;
}

/// Adapter from RONA's Clip presentation model to the framework's plain playback policy.
/// Media semantics live in syntetika-media-core; RONA keeps source JSON and UI-only fields.
/// The timing-only variant avoids touching source JSON/paths on hot per-frame calls.
inline syntetika::media::PlaybackPolicy clipTimingPolicy(const Clip& clip) {
    syntetika::media::PlaybackPolicy policy;
    policy.speed = clip.speed;
    policy.bpm_multiplier = clip.bpm_multiplier;
    policy.transport_mode = clip.transport_mode;
    policy.direction = clip.direction;
    policy.play_mode = toMediaPlayMode(clip.play_mode);
    policy.in_point = clip.in_point;
    policy.out_point = clip.out_point;
    policy.cue_point = clip.cue_point;
    policy.pitch = clip.pitch;
    policy.stretch_mode = clip.stretch_mode;
    return policy;
}

inline syntetika::media::PlaybackPolicy clipPlaybackPolicy(const Clip& clip) {
    syntetika::media::PlaybackPolicy policy = clipTimingPolicy(clip);
    const std::string sid = clip.source.value("id", std::string());
    const std::string type = clip.source.value("type", std::string());
    policy.media_source = sid == "ffmpeg_source" || sid == "vlc_source" ||
                          sid == "rona_media" || type == "video";
    policy.audio_only = isAudioOnlyMediaFile(clipSourceMediaFile(clip));
    policy.warp_valid = audioWarpValid(clip.audio_edit);
    return policy;
}

/// Rate sent to the media source. Timeline uses speed. BPM Sync follows RONA's tempo:
/// multiplier 1 is native speed at 120 BPM, and changing the project BPM scales audio and
/// video together (clamped to the OBS 0.01x..2x range so both stay in lock-step).
/// Zero means freeze (handled by pausing the source).
inline float clipPlaybackRate(const Clip& clip, float bpm = kBpmSyncReference) {
    return syntetika::media::playbackRate(clipTimingPolicy(clip), bpm);
}

/// Trim window in source-media seconds. `duration` <= 0 means "unknown": an open Out
/// falls back to the explicit out_point (or the In when there is none).
inline double clipTrimInSeconds(const Clip& clip, double duration = 0.0) {
    return syntetika::media::trimInSeconds(clipTimingPolicy(clip), duration);
}

inline double clipTrimOutSeconds(const Clip& clip, double duration) {
    return syntetika::media::trimOutSeconds(clipTimingPolicy(clip), duration);
}

/// Where playback begins when the clip is triggered (or restarted): the explicit cue when
/// set, otherwise the trim In. Always clamped into the active trim window so trimming
/// In/Out can never leave a stale start outside the playable region.
inline double clipPlayStartSeconds(const Clip& clip, double duration = 0.0) {
    return syntetika::media::playStartSeconds(clipTimingPolicy(clip), duration);
}

/// OBS media source speed_percent. A freeze (rate 0) uses 100% and is paused by the UI.
inline int clipSpeedPercent(const Clip& clip, float bpm = kBpmSyncReference) {
    return syntetika::media::speedPercent(clipTimingPolicy(clip), bpm);
}

/// Media seconds occupied by one project beat in the clip's source timeline at its current
/// playback rate. Trimming a loop to a whole number of these keeps every repeat locked to
/// the beat grid when it plays.
inline double clipBeatSeconds(const Clip& clip, float projectBpm = kBpmSyncReference) {
    return syntetika::media::beatSeconds(clipTimingPolicy(clip), projectBpm);
}

/// True for a forward Loop media clip playing a trimmed range (In/Out set). Those repeats
/// must stay beat-accurate, so they are driven by the engine clock + native rona_media
/// decoder instead of OBS's ffmpeg_source.
inline bool clipNeedsPreciseTrimLoop(const Clip& clip) {
    return syntetika::media::needsPreciseTrimLoop(clipPlaybackPolicy(clip));
}

/// Engine loop clips with a picture render through rona_media; audio-only files just need
/// the engine clock (no video decoder swap).
inline bool clipUsesEngineLoopVideo(const Clip& clip) {
    return syntetika::media::usesEngineLoopVideo(clipPlaybackPolicy(clip));
}

/// True when the clip's audio has to be time-stretched (pitch preserved) instead of
/// played at its native rate. Stretch mode 0 keeps the stretcher lazy: nothing is
/// allocated while the clip plays at 1x with locked pitch.
inline bool clipNeedsStretch(const Clip& clip, float bpm = kBpmSyncReference) {
    return syntetika::media::needsStretch(clipTimingPolicy(clip), bpm);
}

/// Warped clips always follow the project tempo: BPM transport with a native 1x rate.
/// Returns true when the clip was updated. Legacy projects with a valid warp map are
/// normalized on load; edits call this whenever audio_edit changes.
inline bool applyWarpTransportRule(Clip& clip) {
    if (!audioWarpValid(clip.audio_edit)) return false;
    bool changed = false;
    if (clip.transport_mode != 1) {
        clip.transport_mode = 1;
        changed = true;
    }
    if (std::fabs(clip.bpm_multiplier - 1.0f) > 1e-4f) {
        clip.bpm_multiplier = 1.0f;
        changed = true;
    }
    return changed;
}

/// Applies a warp loop cycle selection (beats; <= 0 = whole warp) to a clip and syncs the
/// warped played window back to the canonical sample trim frames plus the legacy seconds
/// trim mirror. The played window stays on the whole-beat grid.
inline bool applyWarpLoopToClip(Clip& clip, double requestedBeats) {
    ClipAudioEdit& edit = clip.audio_edit;
    if (!audioWarpSetLoopBeats(edit, requestedBeats)) return false;
    audioWarpSyncTrimToWindow(edit);
    const double sr = edit.source_sample_rate > 0.0 ? edit.source_sample_rate : 48000.0;
    if (edit.source_frames > 0 && edit.source_length_frames > 0) {
        const double startSec = edit.source_offset_frames / sr;
        const double endSec =
            (edit.source_offset_frames + static_cast<double>(edit.source_length_frames)) / sr;
        const double totalSec = static_cast<double>(edit.source_frames) / sr;
        clip.in_point = startSec > 0.005 ? static_cast<float>(startSec) : -1.0f;
        clip.out_point = endSec < totalSec - 0.005 ? static_cast<float>(endSec) : -1.0f;
        if (clip.cue_point >= 0.0f)
            clip.cue_point = static_cast<float>(
                std::clamp(static_cast<double>(clip.cue_point), startSec, endSec));
    }
    edit.clip_length_beats = audioWarpPlayLen(edit);
    return true;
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
    /// Stable layer identity for Timeline/Placement references (added additively; assigned
    /// in memory by ensureLayerIds for now, serialized when format v3 is enabled).
    uint64_t id = 0;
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

/// Reference from a `.rona` project to a Rona Stage Mapping `.rsm` document. Purely
/// additive: legacy projects omit the field and keep the empty default.
struct StageMappingRef {
    /// Path to the `.rsm` file. Relative paths resolve against the `.rona` directory.
    std::string projectPath;
    bool advancedDisplay = false;
    bool autoConnect = true;
    bool operator==(const StageMappingRef&) const = default;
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
    /// Format v3 clip pool (keyed by clip id). Session grid/deck clips stay embedded while
    /// v0.3 M1/M2 migrate references; Timeline placements reference pool clips.
    std::map<uint64_t, Clip> clips;
    /// Active composition-level Timeline mirror (v0.3). Empty for legacy v2 projects and
    /// omitted from legacy serialization so old project JSON stays unchanged. When
    /// timeline_pages is non-empty this mirrors the active page.
    Timeline timeline;
    /// Multi-timeline pages (additive v3 field "timelinePages"). Empty = legacy single page.
    std::vector<TimelinePage> timeline_pages;
    /// Active page id when timeline_pages is non-empty; 0 for legacy single timeline.
    uint64_t active_timeline_id = 0;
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
    /// Optional Rona Stage Mapping reference (`.rsm`) used by Advanced Display.
    StageMappingRef stage_mapping{};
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
void to_json(json& j, const ClipGraph& v);
void from_json(const json& j, ClipGraph& v);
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
