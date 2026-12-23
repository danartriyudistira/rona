#include "rona/domain/model.h"

#include <algorithm>
#include <cmath>

namespace rona::core {
namespace {

constexpr const char* kMediaNodeType = "media_clip";
constexpr const char* kOutputNodeType = "output";

float nodeFloat(const NodeGraphNode& node, const char* key, float fallback) {
    if (!node.params.is_object()) return fallback;
    const auto it = node.params.find(key);
    if (it == node.params.end() || !it->is_number()) return fallback;
    const float value = it->get<float>();
    return std::isfinite(value) ? value : fallback;
}

std::string nodeText(const NodeGraphNode& node, const char* key, const std::string& fallback) {
    if (!node.params.is_object()) return fallback;
    const auto it = node.params.find(key);
    if (it == node.params.end() || !it->is_string()) return fallback;
    return it->get<std::string>();
}

const char* kPlayModeNames[] = {"loop", "bounce", "random", "once_clear", "once_hold"};
const char* kDirectionNames[] = {"forward", "reverse", "pause", "random_direction"};
const char* kTransportNames[] = {"timeline", "bpm", "manual"};

int choiceIndex(const std::string& text, const char* const* names, int count, int fallback) {
    for (int i = 0; i < count; ++i)
        if (text == names[i]) return i;
    return fallback;
}

int nodeChoice(const NodeGraphNode& node, const char* key, const char* const* names, int count,
               int fallback) {
    if (!node.params.is_object()) return fallback;
    const auto it = node.params.find(key);
    if (it == node.params.end()) return fallback;
    if (it->is_string()) return choiceIndex(it->get<std::string>(), names, count, fallback);
    if (it->is_number_integer()) return std::clamp(it->get<int>(), 0, count - 1);
    return fallback;
}

std::string playModeName(PlayMode mode) {
    return std::string(to_string(mode));
}

std::string sourceAssetPath(const json& source) {
    if (!source.is_object()) return {};
    const auto settings = source.find("settings");
    if (settings != source.end() && settings->is_object()) {
        const auto file = settings->find("local_file");
        if (file != settings->end() && file->is_string()) return file->get<std::string>();
    }
    const auto path = source.find("path");
    if (path != source.end() && path->is_string()) return path->get<std::string>();
    return {};
}

void setSourceAssetPath(json& source, const std::string& path) {
    if (path.empty()) return;
    if (!source.is_object()) source = json::object();
    if (source.contains("settings") && source["settings"].is_object())
        source["settings"]["local_file"] = path;
    else
        source["path"] = path;
}

template <typename T>
void assignChanged(T& target, const T& value, bool& changed) {
    if (target == value) return;
    target = value;
    changed = true;
}

void applyNodeToClip(const NodeGraphNode& node, Clip& clip, bool& changed) {
    // Media wrapper scalar parameters.
    assignChanged(clip.in_point, nodeFloat(node, "in_point", clip.in_point), changed);
    assignChanged(clip.out_point, nodeFloat(node, "out_point", clip.out_point), changed);
    assignChanged(clip.cue_point, nodeFloat(node, "cue_point", clip.cue_point), changed);
    assignChanged(clip.speed, std::clamp(nodeFloat(node, "speed", clip.speed), 0.01f, 2.0f),
                  changed);
    assignChanged(clip.bpm_multiplier,
                  std::clamp(nodeFloat(node, "bpm_multiplier", clip.bpm_multiplier), 0.0f,
                             2.0f),
                  changed);
    assignChanged(clip.beat_loop,
                  std::clamp(static_cast<int>(std::lround(
                                 nodeFloat(node, "beat_loop", static_cast<float>(clip.beat_loop)))),
                             0, 5),
                  changed);
    assignChanged(clip.beats, std::max(0.25f, nodeFloat(node, "beats", clip.beats)), changed);
    assignChanged(clip.opacity, std::clamp(nodeFloat(node, "opacity", clip.opacity), 0.0f, 1.0f),
                  changed);
    assignChanged(clip.volume_db,
                  std::clamp(nodeFloat(node, "volume_db", clip.volume_db), -60.0f, 12.0f),
                  changed);
    assignChanged(clip.sample_gain_db,
                  std::clamp(nodeFloat(node, "sample_gain_db", clip.sample_gain_db), -60.0f,
                             24.0f),
                  changed);
    assignChanged(clip.pan, std::clamp(nodeFloat(node, "pan", clip.pan), -1.0f, 1.0f), changed);
    assignChanged(clip.pitch, std::clamp(nodeFloat(node, "pitch", clip.pitch), 0.25f, 4.0f),
                  changed);
    assignChanged(clip.stretch_mode,
                  std::clamp(static_cast<int>(std::lround(
                                 nodeFloat(node, "stretch_mode", static_cast<float>(clip.stretch_mode)))),
                             0, 2),
                  changed);
    assignChanged(clip.av_offset_ms,
                  std::clamp(nodeFloat(node, "av_offset_ms", clip.av_offset_ms), -200.0f,
                             200.0f),
                  changed);

    const std::string playMode =
        nodeText(node, "play_mode", playModeName(clip.play_mode));
    const PlayMode parsedMode = play_mode_from(playMode, clip.play_mode);
    assignChanged(clip.play_mode, parsedMode, changed);

    const int direction =
        nodeChoice(node, "direction", kDirectionNames, 4, std::clamp(clip.direction, 0, 3));
    assignChanged(clip.direction, direction, changed);

    const int transport =
        nodeChoice(node, "transport_mode", kTransportNames, 3, std::clamp(clip.transport_mode, 0, 2));
    assignChanged(clip.transport_mode, transport, changed);

    // Asset/source and payload fields carried in the node's data object.
    if (node.data.is_object()) {
        // Resolve source + asset override into one value before comparing, so repeating
        // the sync after changing only `asset` is idempotent (the serialized source blob
        // may still point at the previous file).
        json nextSource = clip.source;
        if (const auto it = node.data.find("source"); it != node.data.end() && it->is_object())
            nextSource = *it;
        const std::string asset = nodeText(node, "asset", sourceAssetPath(nextSource));
        if (!asset.empty() && asset != sourceAssetPath(nextSource))
            setSourceAssetPath(nextSource, asset);
        if (clip.source != nextSource) {
            clip.source = std::move(nextSource);
            changed = true;
        }
        if (const auto it = node.data.find("cue_points");
            it != node.data.end() && it->is_array()) {
            std::vector<float> cues;
            cues.reserve(it->size());
            for (const json& value : *it)
                if (value.is_number()) cues.push_back(value.get<float>());
            assignChanged(clip.cue_points, cues, changed);
        }
        if (const auto it = node.data.find("media_secs"); it != node.data.end()) {
            if (it->is_number()) {
                const std::optional<double> secs = it->get<double>();
                assignChanged(clip.media_secs, secs, changed);
            } else if (it->is_null()) {
                assignChanged(clip.media_secs, std::optional<double>{}, changed);
            }
        }
        if (const auto it = node.data.find("audio_edit");
            it != node.data.end() && it->is_object()) {
            ClipAudioEdit edit = it->get<ClipAudioEdit>();
            normalizeClipAudioEdit(edit);
            assignChanged(clip.audio_edit, edit, changed);
        }
    }
}

} // namespace

void to_json(json& j, const ClipGraph& v) {
    j = json{{"version", v.version}, {"kind", v.kind}, {"graph", v.graph.toJson()}};
}

void from_json(const json& j, ClipGraph& v) {
    v = ClipGraph{};
    if (!j.is_object()) return;
    v.version = j.value("version", 1);
    v.kind = j.value("kind", std::string("media_clip"));
    if (const auto it = j.find("graph"); it != j.end() && it->is_object())
        v.graph = NodeGraph::fromJson(*it);
}

const NodeGraphNode* clipGraphMediaNode(const ClipGraph& graph) {
    for (const NodeGraphNode& node : graph.graph.nodes)
        if (node.type == kMediaNodeType) return &node;
    return nullptr;
}

ClipGraph clipGraphFromClip(const Clip& clip) {
    ClipGraph out;
    out.version = 1;
    out.kind = "media_clip";

    NodeGraphNode media;
    media.id = 1;
    media.type = kMediaNodeType;
    media.x = 20.0f;
    media.y = 0.0f;
    if (const NodeTypeSpec* spec = findNodeType(kMediaNodeType))
        media.params = defaultParams(*spec);
    media.params["asset"] = clipSourceMediaFile(clip);
    media.params["in_point"] = clip.in_point;
    media.params["out_point"] = clip.out_point;
    media.params["cue_point"] = clip.cue_point;
    media.params["play_mode"] = playModeName(clip.play_mode);
    media.params["direction"] = kDirectionNames[std::clamp(clip.direction, 0, 3)];
    media.params["transport_mode"] =
        kTransportNames[std::clamp(clip.transport_mode, 0, 2)];
    media.params["speed"] = clip.speed;
    media.params["bpm_multiplier"] = clip.bpm_multiplier;
    media.params["beat_loop"] = static_cast<float>(clip.beat_loop);
    media.params["beats"] = clip.beats;
    media.params["opacity"] = clip.opacity;
    media.params["volume_db"] = clip.volume_db;
    media.params["sample_gain_db"] = clip.sample_gain_db;
    media.params["pan"] = clip.pan;
    media.params["pitch"] = clip.pitch;
    media.params["stretch_mode"] = static_cast<float>(clip.stretch_mode);
    media.params["av_offset_ms"] = clip.av_offset_ms;

    media.data = json::object();
    media.data["source"] = clip.source;
    media.data["cue_points"] = clip.cue_points;
    media.data["audio_edit"] = clip.audio_edit;
    media.data["media_secs"] = clip.media_secs ? json(*clip.media_secs) : json(nullptr);

    NodeGraphNode sink;
    sink.id = 2;
    sink.type = kOutputNodeType;
    sink.x = 300.0f;
    sink.y = 0.0f;
    if (const NodeTypeSpec* spec = findNodeType(kOutputNodeType))
        sink.params = defaultParams(*spec);

    out.graph.nodes.push_back(std::move(media));
    out.graph.nodes.push_back(std::move(sink));
    out.graph.cables.push_back(NodeGraphCable{1, "out", 2, "in"});
    return out;
}

void syncClipGraphFromClip(Clip& clip) {
    if (!clip.clip_graph) return;
    NodeGraphNode* node = nullptr;
    for (NodeGraphNode& candidate : clip.clip_graph->graph.nodes) {
        if (candidate.type == kMediaNodeType) {
            node = &candidate;
            break;
        }
    }
    if (!node) {
        // The user may have removed the media wrapper in the Node Editor; leave their graph
        // untouched rather than recreating a node behind their back.
        return;
    }
    if (!node->params.is_object()) node->params = json::object();
    node->params["asset"] = clipSourceMediaFile(clip);
    node->params["in_point"] = clip.in_point;
    node->params["out_point"] = clip.out_point;
    node->params["cue_point"] = clip.cue_point;
    node->params["play_mode"] = playModeName(clip.play_mode);
    node->params["direction"] = kDirectionNames[std::clamp(clip.direction, 0, 3)];
    node->params["transport_mode"] =
        kTransportNames[std::clamp(clip.transport_mode, 0, 2)];
    node->params["speed"] = clip.speed;
    node->params["bpm_multiplier"] = clip.bpm_multiplier;
    node->params["beat_loop"] = static_cast<float>(clip.beat_loop);
    node->params["beats"] = clip.beats;
    node->params["opacity"] = clip.opacity;
    node->params["volume_db"] = clip.volume_db;
    node->params["sample_gain_db"] = clip.sample_gain_db;
    node->params["pan"] = clip.pan;
    node->params["pitch"] = clip.pitch;
    node->params["stretch_mode"] = static_cast<float>(clip.stretch_mode);
    node->params["av_offset_ms"] = clip.av_offset_ms;

    if (!node->data.is_object()) node->data = json::object();
    node->data["source"] = clip.source;
    node->data["cue_points"] = clip.cue_points;
    node->data["audio_edit"] = clip.audio_edit;
    node->data["media_secs"] = clip.media_secs ? json(*clip.media_secs) : json(nullptr);
}

bool syncClipFromClipGraph(Clip& clip) {
    if (!clip.clip_graph) return false;
    const NodeGraphNode* node = clipGraphMediaNode(*clip.clip_graph);
    if (!node) return false;
    bool changed = false;
    applyNodeToClip(*node, clip, changed);
    return changed;
}

} // namespace rona::core
