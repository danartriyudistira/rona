#include "rona/domain/model.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace rona::core {
namespace {

constexpr const char* kLegacyMediaNodeType = "media_clip";
constexpr const char* kVideoNodeType = "media.video";
constexpr const char* kAudioNodeType = "media.audio";
constexpr const char* kClipOutputType = "clip_output";
constexpr const char* kLegacyOutputType = "output";

float nodeFloat(const NodeGraphNode& node, const char* key, float fallback) {
    if (!node.params.is_object()) return fallback;
    const auto it = node.params.find(key);
    if (it == node.params.end() || !it->is_number()) return fallback;
    const float value = it->get<float>();
    return std::isfinite(value) ? value : fallback;
}

bool nodeBool(const NodeGraphNode& node, const char* key, bool fallback) {
    if (!node.params.is_object()) return fallback;
    const auto it = node.params.find(key);
    if (it == node.params.end() || !it->is_boolean()) return fallback;
    return it->get<bool>();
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

std::string playModeName(PlayMode mode) { return std::string(to_string(mode)); }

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

json sourceWithAsset(const json& base, const std::string& asset) {
    json source = base.is_object() ? base : json::object();
    if (asset.empty()) return source;
    if (source.contains("settings") && source["settings"].is_object())
        source["settings"]["local_file"] = asset;
    else
        source["path"] = asset;
    return source;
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

NodeGraphNode makeNode(uint32_t id, const char* type, float x, float y) {
    NodeGraphNode node;
    node.id = id;
    node.type = type;
    node.x = x;
    node.y = y;
    if (const NodeTypeSpec* spec = findNodeType(type)) node.params = defaultParams(*spec);
    node.data = json::object();
    return node;
}

void fillMediaParams(NodeGraphNode& node, const Clip& clip, const std::string& asset,
                     bool audioNode) {
    if (!node.params.is_object()) node.params = json::object();
    node.params["asset"] = asset;
    node.params["in_point"] = clip.in_point;
    node.params["out_point"] = clip.out_point;
    node.params["cue_point"] = clip.cue_point;
    node.params["play_mode"] = playModeName(clip.play_mode);
    node.params["direction"] = kDirectionNames[std::clamp(clip.direction, 0, 3)];
    node.params["transport_mode"] = kTransportNames[std::clamp(clip.transport_mode, 0, 2)];
    node.params["speed"] = clip.speed;
    node.params["bpm_multiplier"] = clip.bpm_multiplier;
    node.params["beat_loop"] = static_cast<float>(clip.beat_loop);
    node.params["beats"] = clip.beats;
    node.params["pitch"] = clip.pitch;
    node.params["stretch_mode"] = static_cast<float>(clip.stretch_mode);
    node.params["av_offset_ms"] = clip.av_offset_ms;
    if (audioNode) {
        node.params["volume_db"] = clip.volume_db;
        node.params["sample_gain_db"] = clip.sample_gain_db;
        node.params["pan"] = clip.pan;
        node.params["muted"] = false;
    } else {
        node.params["opacity"] = clip.opacity;
    }
    if (!node.params.contains("offset_seconds")) node.params["offset_seconds"] = 0.0f;
}

void fillSharedMediaParams(NodeGraphNode& node, const Clip& clip) {
    if (!node.params.is_object()) node.params = json::object();
    node.params["play_mode"] = playModeName(clip.play_mode);
    node.params["direction"] = kDirectionNames[std::clamp(clip.direction, 0, 3)];
    node.params["transport_mode"] = kTransportNames[std::clamp(clip.transport_mode, 0, 2)];
    node.params["speed"] = clip.speed;
    node.params["bpm_multiplier"] = clip.bpm_multiplier;
    node.params["beat_loop"] = static_cast<float>(clip.beat_loop);
    node.params["beats"] = clip.beats;
    node.params["pitch"] = clip.pitch;
    node.params["stretch_mode"] = static_cast<float>(clip.stretch_mode);
    node.params["av_offset_ms"] = clip.av_offset_ms;
}

void fillNodeData(NodeGraphNode& node, const Clip& clip, const json& source) {
    if (!node.data.is_object()) node.data = json::object();
    node.data["source"] = source;
    node.data["cue_points"] = clip.cue_points;
    node.data["audio_edit"] = clip.audio_edit;
    node.data["media_secs"] = clip.media_secs ? json(*clip.media_secs) : json(nullptr);
    node.data["view"] = true; // show the media preview card in the Node Editor by default
}

void applyNodeToClip(const NodeGraphNode& node, Clip& clip, bool& changed) {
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

    const std::string playMode = nodeText(node, "play_mode", playModeName(clip.play_mode));
    assignChanged(clip.play_mode, play_mode_from(playMode, clip.play_mode), changed);

    const int direction =
        nodeChoice(node, "direction", kDirectionNames, 4, std::clamp(clip.direction, 0, 3));
    assignChanged(clip.direction, direction, changed);

    const int transport = nodeChoice(node, "transport_mode", kTransportNames, 3,
                                     std::clamp(clip.transport_mode, 0, 2));
    assignChanged(clip.transport_mode, transport, changed);

    if (node.data.is_object()) {
        json nextSource = clip.source;
        if (const auto it = node.data.find("source"); it != node.data.end() && it->is_object())
            nextSource = *it;
        const std::string asset = nodeText(node, "asset", sourceAssetPath(nextSource));
        if (!asset.empty() && asset != sourceAssetPath(nextSource))
            nextSource = sourceWithAsset(nextSource, asset);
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

ClipAudioEdit audioEditForNode(const NodeGraphNode& node) {
    ClipAudioEdit edit;
    if (node.data.is_object()) {
        const auto it = node.data.find("audio_edit");
        if (it != node.data.end() && it->is_object()) {
            edit = it->get<ClipAudioEdit>();
            normalizeClipAudioEdit(edit);
        }
    }
    return edit;
}

syntetika::media::PlaybackPolicy policyFromNode(const NodeGraphNode& node, const Clip& clip) {
    syntetika::media::PlaybackPolicy policy;
    policy.speed = std::clamp(nodeFloat(node, "speed", clip.speed), 0.01f, 2.0f);
    policy.bpm_multiplier =
        std::clamp(nodeFloat(node, "bpm_multiplier", clip.bpm_multiplier), 0.0f, 2.0f);
    policy.transport_mode =
        nodeChoice(node, "transport_mode", kTransportNames, 3, clip.transport_mode);
    policy.direction = nodeChoice(node, "direction", kDirectionNames, 4, clip.direction);
    policy.play_mode = toMediaPlayMode(
        play_mode_from(nodeText(node, "play_mode", playModeName(clip.play_mode)),
                       clip.play_mode));
    policy.in_point = nodeFloat(node, "in_point", clip.in_point);
    policy.out_point = nodeFloat(node, "out_point", clip.out_point);
    policy.cue_point = nodeFloat(node, "cue_point", clip.cue_point);
    policy.media_source = !nodeText(node, "asset", {}).empty();
    policy.audio_only = node.type == kAudioNodeType;
    policy.warp_valid = audioWarpValid(node.type == kAudioNodeType
                                          ? audioEditForNode(node)
                                          : clip.audio_edit);
    policy.pitch = std::clamp(nodeFloat(node, "pitch", clip.pitch), 0.25f, 4.0f);
    policy.stretch_mode =
        std::clamp(static_cast<int>(std::lround(nodeFloat(node, "stretch_mode", 0.0f))), 0, 2);
    return policy;
}

} // namespace

void to_json(json& j, const ClipGraph& v) {
    j = json{{"version", v.version}, {"kind", v.kind}, {"graph", v.graph.toJson()}};
}

void from_json(const json& j, ClipGraph& v) {
    v = ClipGraph{};
    if (!j.is_object()) return;
    v.version = j.value("version", 1);
    v.kind = j.value("kind", std::string("media_graph"));
    if (const auto it = j.find("graph"); it != j.end() && it->is_object())
        v.graph = NodeGraph::fromJson(*it);
}

const NodeGraphNode* clipGraphMediaNode(const ClipGraph& graph) {
    for (const NodeGraphNode& node : graph.graph.nodes)
        if (node.type == kLegacyMediaNodeType) return &node;
    return nullptr;
}

const NodeGraphNode* clipGraphVideoNode(const ClipGraph& graph) {
    for (const NodeGraphNode& node : graph.graph.nodes)
        if (node.type == kVideoNodeType) return &node;
    return nullptr;
}

const NodeGraphNode* clipGraphAudioNode(const ClipGraph& graph) {
    for (const NodeGraphNode& node : graph.graph.nodes)
        if (node.type == kAudioNodeType) return &node;
    return nullptr;
}

const NodeGraphNode* clipGraphOutputNode(const ClipGraph& graph) {
    for (const NodeGraphNode& node : graph.graph.nodes) {
        if (node.type == kClipOutputType || node.type == kLegacyOutputType) return &node;
    }
    return nullptr;
}

bool clipHasSplitMediaGraph(const Clip& clip) {
    return clip.clip_graph && clip.clip_graph->kind == "media_graph";
}

bool clipGraphHasVideoLane(const Clip& clip) {
    if (!clipHasSplitMediaGraph(clip)) return false;
    const NodeGraphNode* video = clipGraphVideoNode(*clip.clip_graph);
    return video && !nodeText(*video, "asset", {}).empty();
}

bool clipGraphHasAudioLane(const Clip& clip) {
    if (!clipHasSplitMediaGraph(clip)) return false;
    for (const NodeGraphNode& node : clip.clip_graph->graph.nodes) {
        if (node.type != kAudioNodeType) continue;
        if (nodeText(node, "asset", {}).empty()) continue;
        if (!nodeBool(node, "muted", false)) return true;
    }
    return false;
}

std::string clipGraphVideoFile(const Clip& clip) {
    if (!clipHasSplitMediaGraph(clip)) return {};
    const NodeGraphNode* node = clipGraphVideoNode(*clip.clip_graph);
    return node ? nodeText(*node, "asset", {}) : std::string();
}

std::string clipGraphAudioFile(const Clip& clip) {
    if (!clipHasSplitMediaGraph(clip)) return {};
    const NodeGraphNode* node = clipGraphAudioNode(*clip.clip_graph);
    return node ? nodeText(*node, "asset", {}) : std::string();
}

std::string clipPlaybackAudioFile(const Clip& clip) {
    if (clipHasSplitMediaGraph(clip)) {
        for (const NodeGraphNode& node : clip.clip_graph->graph.nodes) {
            if (node.type != kAudioNodeType) continue;
            const std::string asset = nodeText(node, "asset", {});
            if (asset.empty()) continue;
            if (!nodeBool(node, "muted", false)) return asset;
        }
        return {};
    }
    return clipSourceMediaFile(clip);
}

bool clipMuteNativeMediaAudio(const Clip& clip) {
    return clipHasSplitMediaGraph(clip);
}

bool clipGraphToLanes(const Clip& clip, float projectBpm,
                      std::vector<syntetika::media::MediaLaneConfig>& out) {
    out.clear();
    if (!clipHasSplitMediaGraph(clip)) return false;
    auto addLane = [&](const NodeGraphNode& node, syntetika::media::MediaLaneKind kind) {
        const std::string assetPath = nodeText(node, "asset", {});
        if (assetPath.empty()) return;
        syntetika::media::MediaLaneConfig lane;
        lane.nodeId = node.id;
        lane.kind = kind;
        lane.asset.id = node.id;
        lane.asset.path = assetPath;
        lane.asset.durationSeconds = clip.media_secs.value_or(0.0);
        lane.asset.hasVideo = kind == syntetika::media::MediaLaneKind::Video;
        lane.asset.hasAudio = kind == syntetika::media::MediaLaneKind::Audio;
        lane.policy = policyFromNode(node, clip);
        lane.muted = nodeBool(node, "muted", false);
        lane.offsetSeconds = std::max(0.0, static_cast<double>(nodeFloat(node, "offset_seconds", 0.0f)));
        lane.volumeDb = nodeFloat(node, "volume_db", clip.volume_db);
        lane.sampleGainDb = nodeFloat(node, "sample_gain_db", clip.sample_gain_db);
        lane.pan = std::clamp(nodeFloat(node, "pan", clip.pan), -1.0f, 1.0f);
        lane.avOffsetMs = std::clamp(nodeFloat(node, "av_offset_ms", clip.av_offset_ms), -200.0f, 200.0f);
        if (kind == syntetika::media::MediaLaneKind::Audio) {
            const ClipAudioEdit edit = audioEditForNode(node);
            lane.policy.warp_valid = audioWarpValid(edit);
            lane.metadata.trimInSeconds = lane.policy.in_point >= 0.0f ? lane.policy.in_point : 0.0;
            lane.metadata.trimOutSeconds = lane.policy.out_point > 0.0f ? lane.policy.out_point : -1.0;
            for (const AudioWarpMarker& marker : edit.warp_markers)
                lane.metadata.warpMarkers.push_back(
                    syntetika::media::WarpMarker{marker.source_frame /
                                                     std::max(1.0, edit.source_sample_rate),
                                                 marker.beat});
        }
        out.push_back(std::move(lane));
    };
    if (const NodeGraphNode* video = clipGraphVideoNode(*clip.clip_graph))
        addLane(*video, syntetika::media::MediaLaneKind::Video);
    // Every media.audio node is a separate mixer lane; node order is stable in the graph.
    for (const NodeGraphNode& node : clip.clip_graph->graph.nodes)
        if (node.type == kAudioNodeType) addLane(node, syntetika::media::MediaLaneKind::Audio);
    (void)projectBpm;
    return !out.empty();
}

bool clipGraphAudioLanes(const Clip& clip, float projectBpm,
                         std::vector<ClipGraphAudioLane>& out) {
    out.clear();
    if (!clipHasSplitMediaGraph(clip)) return false;
    std::vector<syntetika::media::MediaLaneConfig> lanes;
    if (!clipGraphToLanes(clip, projectBpm, lanes)) return false;
    for (syntetika::media::MediaLaneConfig& lane : lanes) {
        if (lane.kind != syntetika::media::MediaLaneKind::Audio) continue;
        if (lane.muted || lane.asset.path.empty()) continue;
        ClipGraphAudioLane entry;
        entry.nodeId = lane.nodeId;
        entry.lane = std::move(lane);
        for (const NodeGraphNode& node : clip.clip_graph->graph.nodes) {
            if (node.type == kAudioNodeType && node.id == entry.nodeId) {
                entry.audioEdit = audioEditForNode(node);
                break;
            }
        }
        out.push_back(std::move(entry));
    }
    return !out.empty();
}

namespace {
void hashPlanValue(uint64_t& h, const json& value) {
    auto mix = [&h](uint64_t v) {
        h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
    };
    if (value.is_null()) {
        mix(0);
    } else if (value.is_boolean()) {
        mix(value.get<bool>() ? 2 : 1);
    } else if (value.is_number_integer()) {
        mix(static_cast<uint64_t>(value.get<long long>()) ^ 0x100000001b3ULL);
    } else if (value.is_number_unsigned()) {
        mix(value.get<unsigned long long>() ^ 0x100000001b3ULL);
    } else if (value.is_number_float()) {
        const double d = value.get<double>();
        uint64_t bits = 0;
        std::memcpy(&bits, &d, sizeof(bits));
        mix(bits ^ 0x9e3779b97f4a7c15ULL);
    } else if (value.is_string()) {
        const std::string s = value.get<std::string>();
        uint64_t sh = 1469598103934665603ULL;
        for (unsigned char c : s) {
            sh ^= c;
            sh *= 1099511628211ULL;
        }
        mix(sh);
    } else if (value.is_array()) {
        mix(0xA1);
        for (const json& item : value) hashPlanValue(h, item);
    } else if (value.is_object()) {
        mix(0xA2);
        for (auto it = value.begin(); it != value.end(); ++it) {
            hashPlanValue(h, json(it.key()));
            hashPlanValue(h, it.value());
        }
    }
}
} // namespace

uint64_t clipGraphAudioPlanFingerprint(const Clip& clip, float projectBpm) {
    uint64_t h = 1469598103934665603ULL;
    auto mix = [&h](uint64_t v) {
        h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
    };
    auto mixFloat = [&](float f) {
        uint32_t bits = 0;
        std::memcpy(&bits, &f, sizeof(bits));
        mix(bits);
    };
    mixFloat(projectBpm);
    mixFloat(clip.speed);
    mixFloat(clip.bpm_multiplier);
    mix(static_cast<uint64_t>(clip.transport_mode));
    mix(static_cast<uint64_t>(clip.direction));
    mix(static_cast<uint64_t>(clip.play_mode));
    mixFloat(clip.in_point);
    mixFloat(clip.out_point);
    mixFloat(clip.cue_point);
    mixFloat(clip.pitch);
    mix(static_cast<uint64_t>(clip.stretch_mode));
    mixFloat(clip.volume_db);
    mixFloat(clip.sample_gain_db);
    mixFloat(clip.pan);
    mixFloat(clip.av_offset_ms);
    if (clip.media_secs) {
        mix(1);
        mixFloat(static_cast<float>(*clip.media_secs));
    } else {
        mix(0);
    }
    if (!clipHasSplitMediaGraph(clip)) return h;
    for (const NodeGraphNode& node : clip.clip_graph->graph.nodes) {
        if (node.type != kAudioNodeType) continue;
        mix(0x51);
        mix(static_cast<uint64_t>(node.id));
        hashPlanValue(h, node.params);
        if (node.data.is_object()) {
            const auto edit = node.data.find("audio_edit");
            if (edit != node.data.end()) hashPlanValue(h, *edit);
            const auto cues = node.data.find("cue_points");
            if (cues != node.data.end()) hashPlanValue(h, *cues);
            const auto secs = node.data.find("media_secs");
            if (secs != node.data.end()) hashPlanValue(h, *secs);
        }
    }
    return h;
}

bool clipGraphAudioLane(const Clip& clip, float projectBpm,
                        syntetika::media::MediaLaneConfig& out) {
    std::vector<ClipGraphAudioLane> lanes;
    if (!clipGraphAudioLanes(clip, projectBpm, lanes)) return false;
    out = lanes.front().lane;
    return true;
}

bool clipGraphAudioEdit(const Clip& clip, ClipAudioEdit& out) {
    out = ClipAudioEdit{};
    if (!clipHasSplitMediaGraph(clip)) return false;
    const NodeGraphNode* node = clipGraphAudioNode(*clip.clip_graph);
    if (!node) return false;
    out = audioEditForNode(*node);
    return true;
}

std::string clipEngineVideoFile(const Clip& clip) {
    if (clipHasSplitMediaGraph(clip)) return clipGraphVideoFile(clip);
    return clipSourceMediaFile(clip);
}

bool clipEngineHasVideoLane(const Clip& clip) {
    if (clipHasSplitMediaGraph(clip)) {
        if (clipGraphHasVideoLane(clip)) return true;
        return clipGraphUsesNodeVisuals(clip);
    }
    return true;
}

bool clipGraphUsesNodeVisuals(const Clip& clip) {
    if (!clipHasSplitMediaGraph(clip)) return false;
    for (const NodeGraphNode& node : clip.clip_graph->graph.nodes) {
        if (node.type == kVideoNodeType || node.type == kLegacyMediaNodeType ||
            node.type == kAudioNodeType || node.type == kClipOutputType ||
            node.type == kLegacyOutputType || node.type == "frame")
            continue;
        const NodeTypeSpec* spec = findNodeType(node.type);
        if (spec && spec->domain == NodeDomain::Visual) return true;
    }
    return false;
}

json clipGraphNodeVisualJson(const Clip& clip) {
    if (!clipHasSplitMediaGraph(clip)) return json::object();
    NodeGraph graph = clip.clip_graph->graph;
    uint32_t outputId = 0;
    for (NodeGraphNode& node : graph.nodes) {
        if (node.type == kClipOutputType) {
            node.type = kLegacyOutputType;
            outputId = node.id;
        } else if (node.type == kLegacyOutputType && outputId == 0) {
            outputId = node.id;
        }
    }
    if (outputId != 0) {
        std::vector<NodeGraphCable> kept;
        kept.reserve(graph.cables.size());
        for (NodeGraphCable& cable : graph.cables) {
            if (cable.to == outputId) {
                if (cable.to_port == "audio") continue;
                if (cable.to_port == "video" || cable.to_port == "in")
                    cable.to_port = "in";
                else
                    continue;
            }
            kept.push_back(cable);
        }
        graph.cables = std::move(kept);
    }
    return graph.toJson();
}

bool clipNeedsEngineAudio(const Clip& clip) {
    if (clipHasSplitMediaGraph(clip)) return clipGraphHasAudioLane(clip);
    if (clipPlaybackAudioFile(clip).empty()) return false;
    const std::string sid = clip.source.value("id", std::string());
    const std::string type = clip.source.value("type", std::string());
    return sid == "ffmpeg_source" || sid == "vlc_source" || sid == "rona_media" ||
           type == "video";
}

bool clipGraphSetMediaAsset(Clip& clip, bool audio, const std::string& assetPath) {
    if (assetPath.empty()) return false;
    if (!clip.clip_graph) {
        if (!clipCanConvertToNode(clip)) return false;
        clip.clip_graph = clipGraphFromClip(clip);
    }
    if (!clipHasSplitMediaGraph(clip)) return false; // legacy media_clip wrapper untouched
    NodeGraph& graph = clip.clip_graph->graph;
    const char* nodeType = audio ? kAudioNodeType : kVideoNodeType;
    const char* portName = audio ? "audio" : "video";
    NodeGraphNode* node = nullptr;
    for (NodeGraphNode& candidate : graph.nodes)
        if (candidate.type == nodeType) {
            node = &candidate;
            break;
        }
    NodeGraphNode* output = nullptr;
    for (NodeGraphNode& candidate : graph.nodes)
        if (candidate.type == kClipOutputType) {
            output = &candidate;
            break;
        }
    if (!output) {
        NodeGraphNode sink = makeNode(graph.nextNodeId(), kClipOutputType, 360.0f, 60.0f);
        output = &sink;
        graph.nodes.push_back(std::move(sink));
        output = &graph.nodes.back();
    }
    if (!node) {
        NodeGraphNode created = makeNode(graph.nextNodeId(), nodeType, 20.0f,
                                         audio ? 160.0f : 0.0f);
        fillMediaParams(created, clip, assetPath, audio);
        fillNodeData(created, clip, sourceWithAsset(clip.source, assetPath));
        const uint32_t id = created.id;
        const uint32_t outputId = output->id;
        graph.nodes.push_back(std::move(created));
        node = &graph.nodes.back();
        bool cableExists = false;
        for (const NodeGraphCable& cable : graph.cables)
            if (cable.from == id && cable.to == outputId && cable.to_port == portName)
                cableExists = true;
        if (!cableExists)
            graph.cables.push_back(NodeGraphCable{id, "out", outputId, portName});
    } else {
        const std::string oldAsset = nodeText(*node, "asset", {});
        if (!node->params.is_object()) node->params = json::object();
        node->params["asset"] = assetPath;
        if (audio) node->params["muted"] = false;
        json base = clip.source;
        if (node->data.is_object()) {
            const auto src = node->data.find("source");
            if (src != node->data.end() && src->is_object()) base = *src;
        }
        if (!node->data.is_object()) node->data = json::object();
        node->data["source"] = sourceWithAsset(base, assetPath);
        if (audio && oldAsset != assetPath) {
            // New audio file: discard warp markers/shape inherited from the previous file
            // (they would retime the replacement with the wrong beat map).
            node->data["audio_edit"] = ClipAudioEdit{};
        }
    }
    syncClipFromClipGraph(clip);
    return true;
}

bool clipGraphRemoveMediaLane(Clip& clip, bool audio) {
    if (!clipHasSplitMediaGraph(clip)) return false;
    NodeGraph& graph = clip.clip_graph->graph;
    const char* nodeType = audio ? kAudioNodeType : kVideoNodeType;
    const char* otherType = audio ? kVideoNodeType : kAudioNodeType;
    uint32_t removeId = 0;
    bool hasOther = false;
    for (const NodeGraphNode& node : graph.nodes) {
        if (node.type == nodeType) removeId = node.id;
        else if (node.type == otherType && !nodeText(node, "asset", {}).empty()) hasOther = true;
    }
    if (removeId == 0 || !hasOther) return false; // never remove the last remaining media lane
    graph.nodes.erase(std::remove_if(graph.nodes.begin(), graph.nodes.end(),
                                     [removeId](const NodeGraphNode& node) {
                                         return node.id == removeId;
                                     }),
                      graph.nodes.end());
    graph.cables.erase(std::remove_if(graph.cables.begin(), graph.cables.end(),
                                      [removeId](const NodeGraphCable& cable) {
                                          return cable.from == removeId || cable.to == removeId;
                                      }),
                       graph.cables.end());
    syncClipFromClipGraph(clip);
    return true;
}

bool clipGraphSetAudioMuted(Clip& clip, bool muted) {
    if (!clipHasSplitMediaGraph(clip)) return false;
    for (NodeGraphNode& node : clip.clip_graph->graph.nodes) {
        if (node.type != kAudioNodeType) continue;
        if (!node.params.is_object()) node.params = json::object();
        node.params["muted"] = muted;
        return true;
    }
    return false;
}

ClipGraph clipGraphFromClip(const Clip& clip) {
    ClipGraph out;
    out.version = 2;
    out.kind = "media_graph";
    const std::string asset = clipSourceMediaFile(clip);
    const bool audioOnly = isAudioOnlyMediaFile(asset);

    NodeGraphNode sink = makeNode(2, kClipOutputType, 360.0f, 60.0f);
    out.graph.nodes.push_back(sink);
    size_t sinkIndex = out.graph.nodes.size() - 1;

    if (audioOnly) {
        NodeGraphNode audio = makeNode(1, kAudioNodeType, 20.0f, 0.0f);
        fillMediaParams(audio, clip, asset, true);
        fillNodeData(audio, clip, clip.source);
        const uint32_t audioId = audio.id;
        out.graph.nodes.insert(out.graph.nodes.begin() + static_cast<long>(sinkIndex),
                               std::move(audio));
        ++sinkIndex;
        out.graph.cables.push_back(NodeGraphCable{audioId, "out", 2, "audio"});
        return out;
    }

    NodeGraphNode video = makeNode(1, kVideoNodeType, 20.0f, 0.0f);
    fillMediaParams(video, clip, asset, false);
    fillNodeData(video, clip, clip.source);
    const uint32_t videoId = video.id;
    NodeGraphNode audio = makeNode(3, kAudioNodeType, 20.0f, 160.0f);
    fillMediaParams(audio, clip, asset, true);
    fillNodeData(audio, clip, clip.source);
    const uint32_t audioId = audio.id;

    out.graph.nodes.insert(out.graph.nodes.begin() + static_cast<long>(sinkIndex),
                           std::move(video));
    ++sinkIndex;
    out.graph.nodes.insert(out.graph.nodes.begin() + static_cast<long>(sinkIndex),
                           std::move(audio));
    out.graph.cables.push_back(NodeGraphCable{videoId, "out", 2, "video"});
    out.graph.cables.push_back(NodeGraphCable{audioId, "out", 2, "audio"});
    return out;
}

void syncClipGraphFromClip(Clip& clip) {
    if (!clip.clip_graph) return;
    ClipGraph& cg = *clip.clip_graph;
    if (cg.kind == "media_graph") {
        NodeGraphNode* video = nullptr;
        NodeGraphNode* audio = nullptr;
        for (NodeGraphNode& node : cg.graph.nodes) {
            if (node.type == kVideoNodeType) video = &node;
            else if (node.type == kAudioNodeType) audio = &node;
        }
        if (!video && !audio) return;
        const std::string newAsset = clipSourceMediaFile(clip);
        const std::string oldVideoAsset = video ? nodeText(*video, "asset", {}) : std::string();
        const std::string oldAudioAsset = audio ? nodeText(*audio, "asset", {}) : std::string();
        if (video) {
            fillMediaParams(*video, clip, newAsset, false);
            fillNodeData(*video, clip, clip.source);
        }
        if (audio) {
            const bool audioOnlyGraph = !video;
            const bool sharedAsset = audioOnlyGraph || oldAudioAsset.empty() ||
                                     oldAudioAsset == oldVideoAsset;
            if (sharedAsset) {
                fillMediaParams(*audio, clip, newAsset, true);
                fillNodeData(*audio, clip, clip.source);
            } else {
                // Distinct audio source: keep its asset/trim/gain, audio edit/cues and
                // source settings; update only shared transport fields and source path.
                fillSharedMediaParams(*audio, clip);
                json base = json::object();
                if (audio->data.is_object()) {
                    const auto src = audio->data.find("source");
                    if (src != audio->data.end() && src->is_object()) base = *src;
                }
                const std::string audioAsset = nodeText(*audio, "asset", oldAudioAsset);
                if (!audio->data.is_object()) audio->data = json::object();
                audio->data["source"] = sourceWithAsset(base, audioAsset);
                audio->data["media_secs"] = clip.media_secs ? json(*clip.media_secs) : json(nullptr);
            }
        }
        return;
    }

    NodeGraphNode* node = nullptr;
    for (NodeGraphNode& candidate : cg.graph.nodes) {
        if (candidate.type == kLegacyMediaNodeType) {
            node = &candidate;
            break;
        }
    }
    if (!node) return;
    if (!node->params.is_object()) node->params = json::object();
    fillMediaParams(*node, clip, clipSourceMediaFile(clip), true);
    if (!node->params.contains("opacity")) node->params["opacity"] = clip.opacity;
    fillNodeData(*node, clip, clip.source);
}

bool syncClipFromClipGraph(Clip& clip) {
    if (!clip.clip_graph) return false;
    const ClipGraph& cg = *clip.clip_graph;
    if (cg.kind == "media_graph") {
        const NodeGraphNode* primary = clipGraphVideoNode(cg);
        if (!primary) primary = clipGraphAudioNode(cg);
        if (!primary) return false;
        bool changed = false;
        applyNodeToClip(*primary, clip, changed);
        return changed;
    }
    const NodeGraphNode* node = clipGraphMediaNode(cg);
    if (!node) return false;
    bool changed = false;
    applyNodeToClip(*node, clip, changed);
    return changed;
}

} // namespace rona::core
