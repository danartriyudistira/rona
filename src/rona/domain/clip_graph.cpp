#include "rona/domain/model.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>
#include <queue>
#include <unordered_set>

namespace rona::core {
namespace {

constexpr const char* kLegacyMediaNodeType = "media_clip";
constexpr const char* kVideoNodeType = "media.video";
constexpr const char* kAudioNodeType = "media.audio";
constexpr const char* kClipOutputType = "clip_output";
constexpr const char* kLegacyOutputType = "output";
constexpr const char* kMidiNodeType = "midi_clip";
constexpr const char* kClipGraphKind = "clip_graph";
constexpr int kClipGraphVersion = 5;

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
        // Mute is owned by the audio lane node (Node Editor / Audio panel M button), not
        // mirrored on Clip. Preserve an existing node edit instead of resetting it on every
        // Clip Panel property sync.
        if (!node.params.contains("muted")) node.params["muted"] = false;
    } else {
        node.params["opacity"] = clip.opacity;
        // Clip-level base size for node-rendered media.video lanes (Fill/Fit/Stretch/Original
        // plus the optional explicit Resize box). Kept on the node so the graph renderer
        // honours the Clip panel Fit/Resize controls when visual effect nodes are present.
        node.params["resize_mode"] = clip.resize_mode;
        node.params["box_width"] = clip.width;
        node.params["box_height"] = clip.height;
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

void applyNodeToClip(const NodeGraphNode& node, Clip& clip, bool& changed,
                     bool applyAudioEdit = true, bool applyMediaIdentity = true) {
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
    if (applyMediaIdentity)
        assignChanged(clip.opacity,
                      std::clamp(nodeFloat(node, "opacity", clip.opacity), 0.0f, 1.0f),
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
        if (applyMediaIdentity) {
            json nextSource = clip.source;
            if (const auto it = node.data.find("source");
                it != node.data.end() && it->is_object())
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
        }
        if (applyAudioEdit) {
            if (const auto it = node.data.find("audio_edit");
                it != node.data.end() && it->is_object()) {
                ClipAudioEdit edit = it->get<ClipAudioEdit>();
                normalizeClipAudioEdit(edit);
                assignChanged(clip.audio_edit, edit, changed);
            }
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


json midiNotesJson(const MidiClipData& mc) {
    json out = json::array();
    for (const MidiClipNote& n : mc.notes) {
        out.push_back(json{{"pitch", n.pitch},
                           {"start", n.start},
                           {"length", n.length},
                           {"velocity", n.velocity},
                           {"chance", n.chance}});
    }
    return out;
}

void fillMidiNodeFromData(NodeGraphNode& node, const MidiClipData& mc) {
    if (!node.params.is_object()) node.params = json::object();
    node.params["length_beats"] = std::clamp(mc.length_beats, 1.0f, 128.0f);
    if (!node.data.is_object()) node.data = json::object();
    node.data["midi_clip"] = mc;
    node.data["notes"] = midiNotesJson(mc);
    node.data["view"] = true;
}

MidiClipData midiDataFromNode(const NodeGraphNode& node) {
    MidiClipData mc;
    if (node.data.is_object()) {
        const auto clipIt = node.data.find("midi_clip");
        if (clipIt != node.data.end() && clipIt->is_object()) {
            try {
                mc = clipIt->get<MidiClipData>();
            } catch (...) {
            }
        }
        const auto notesIt = node.data.find("notes");
        if (notesIt != node.data.end() && notesIt->is_array()) {
            std::vector<MidiClipNote> notes;
            notes.reserve(notesIt->size());
            for (const json& item : *notesIt) {
                if (!item.is_object()) continue;
                MidiClipNote n;
                n.pitch = std::clamp(item.value("pitch", 60), 0, 127);
                n.start = std::max(0.0, item.value("start", 0.0));
                n.length = std::max(0.03125, item.value("length", 0.25));
                n.velocity = std::clamp(item.value("velocity", 0.8f), 0.01f, 1.0f);
                n.chance = std::clamp(item.value("chance", 1.0f), 0.0f, 1.0f);
                notes.push_back(n);
            }
            mc.notes = std::move(notes);
        }
    }
    if (node.params.is_object()) {
        const auto lenIt = node.params.find("length_beats");
        if (lenIt != node.params.end() && lenIt->is_number()) {
            mc.length_beats = std::clamp(lenIt->get<float>(), 1.0f, 128.0f);
        }
    }
    return mc;
}

bool nodeIsInstrumentType(const std::string& type) {
    return type == "clip_instrument" || type == "synth" || type == "drum_player" ||
           type == "drum_synth" || type == "model_d" || type == "wavetable" ||
           type == "karplus_strong" || type == "metallic";
}

bool graphPathExistsToPort(const NodeGraph& graph, uint32_t from, uint32_t to,
                           const char* toPort) {
    if (from == 0 || to == 0) return false;
    std::queue<uint32_t> queue;
    std::unordered_set<uint32_t> seen;
    queue.push(from);
    seen.insert(from);
    while (!queue.empty()) {
        const uint32_t cur = queue.front();
        queue.pop();
        for (const NodeGraphCable& cable : graph.cables) {
            if (cable.from != cur) continue;
            if (cable.to == to && (!toPort || cable.to_port == toPort)) return true;
            if (seen.insert(cable.to).second) queue.push(cable.to);
        }
    }
    return false;
}

bool graphPathExists(const NodeGraph& graph, uint32_t from, uint32_t to) {
    return graphPathExistsToPort(graph, from, to, nullptr);
}

const NodeGraphNode* findOutputNodeConst(const NodeGraph& graph) {
    const NodeGraphNode* legacy = nullptr;
    for (const NodeGraphNode& node : graph.nodes) {
        if (node.type == kClipOutputType) return &node;
        if (node.type == kLegacyOutputType && !legacy) legacy = &node;
    }
    return legacy;
}

bool outputPortMatches(const std::string& outputType, const char* wantedPort,
                       const std::string& cablePort) {
    if (!wantedPort || !wantedPort[0]) return true;
    const std::string wanted(wantedPort);
    if (cablePort == wanted) return true;
    if (outputType != kLegacyOutputType) return false;
    // Legacy single-output wrapper graphs use the `in` input (older fixtures sometimes
    // named it `video`/`audio`); accept those spellings on the legacy output node only.
    if (wanted == "video")
        return cablePort == "in" || cablePort == "video" || cablePort.empty();
    if (wanted == "audio") return cablePort == "audio" || cablePort == "in";
    return false;
}

/// Every node with a cable path into `output`'s requested input port, traversed backwards.
/// An intermediate node is considered active when any of its inputs is consumed by an
/// active node, so chains like media.audio -> audio FX -> clip_output.audio stay routed.
std::unordered_set<uint32_t> upstreamNodesForOutputPort(const NodeGraph& graph,
                                                       const NodeGraphNode* output,
                                                       const char* port) {
    std::unordered_set<uint32_t> upstream;
    if (!output) return upstream;
    std::queue<uint32_t> queue;
    auto add = [&](uint32_t id) {
        if (id == 0 || !graph.findNode(id)) return;
        if (upstream.insert(id).second) queue.push(id);
    };
    for (const NodeGraphCable& cable : graph.cables) {
        if (cable.to == output->id && outputPortMatches(output->type, port, cable.to_port))
            add(cable.from);
    }
    while (!queue.empty()) {
        const uint32_t current = queue.front();
        queue.pop();
        for (const NodeGraphCable& cable : graph.cables) {
            if (cable.to == current) add(cable.from);
        }
    }
    return upstream;
}

bool instrumentSpecFromNode(const NodeGraphNode& node, LayerInstrumentSpec& out) {
    out = LayerInstrumentSpec{};
    std::string kind;
    if (node.type == "clip_instrument") {
        if (node.data.is_object()) {
            const auto it = node.data.find("instrument");
            if (it != node.data.end() && it->is_object()) {
                try {
                    out = it->get<LayerInstrumentSpec>();
                } catch (...) {
                }
            }
        }
        if (out.kind.empty() || out.kind == "none") {
            kind = nodeText(node, "kind", "poly_synth");
            out.kind = kind;
            out.params = node.params.is_object() ? node.params : json::object();
            if (out.params.is_object()) {
                out.params.erase("kind");
                out.params.erase("gain");
            }
            out.gain = std::clamp(nodeFloat(node, "gain", 1.0f), 0.0f, 2.0f);
        }
    } else if (node.type == "synth") {
        out.kind = "poly_synth";
        out.params = node.params;
    } else if (node.type == "drum_player" || node.type == "drum_synth" ||
               node.type == "model_d" || node.type == "wavetable" ||
               node.type == "karplus_strong" || node.type == "metallic") {
        out.kind = node.type;
        out.params = node.params;
    } else {
        return false;
    }
    if (node.data.is_object() && node.data.value("bypass", false)) out.bypass = true;
    return out.active();
}

struct ConnectedInstrument {
    uint32_t midiId = 0;
    uint32_t instrumentId = 0;
    uint32_t outputId = 0;
    LayerInstrumentSpec spec;
};

std::optional<ConnectedInstrument> findConnectedClipInstrument(const NodeGraph& graph) {
    const NodeGraphNode* midi = nullptr;
    const NodeGraphNode* output = nullptr;
    for (const NodeGraphNode& node : graph.nodes) {
        if (node.type == kMidiNodeType && !midi) midi = &node;
        if ((node.type == kClipOutputType || node.type == kLegacyOutputType) && !output)
            output = &node;
    }
    if (!midi || !output) return std::nullopt;
    for (const NodeGraphNode& node : graph.nodes) {
        if (!nodeIsInstrumentType(node.type)) continue;
        if (!graphPathExists(graph, midi->id, node.id)) continue;
        if (!graphPathExistsToPort(graph, node.id, output->id, "audio")) continue;
        LayerInstrumentSpec spec;
        if (!instrumentSpecFromNode(node, spec)) continue;
        return ConnectedInstrument{midi->id, node.id, output->id, std::move(spec)};
    }
    return std::nullopt;
}

NodeGraphNode* findOutputNode(NodeGraph& graph) {
    for (NodeGraphNode& node : graph.nodes)
        if (node.type == kClipOutputType) return &node;
    for (NodeGraphNode& node : graph.nodes)
        if (node.type == kLegacyOutputType) return &node;
    return nullptr;
}

NodeGraphNode& ensureOutputNode(NodeGraph& graph) {
    if (NodeGraphNode* existing = findOutputNode(graph)) return *existing;
    NodeGraphNode sink = makeNode(2, kClipOutputType, 520.0f, 60.0f);
    if (graph.findNode(2)) sink.id = graph.nextNodeId();
    graph.nodes.push_back(std::move(sink));
    return graph.nodes.back();
}

NodeGraphNode& ensureMidiNodeInGraph(NodeGraph& graph, const MidiClipData* initialData) {
    for (NodeGraphNode& node : graph.nodes)
        if (node.type == kMidiNodeType) return node;
    NodeGraphNode midi = makeNode(graph.nextNodeId(), kMidiNodeType, 20.0f, 0.0f);
    if (initialData) fillMidiNodeFromData(midi, *initialData);
    else fillMidiNodeFromData(midi, MidiClipData{});
    const uint32_t id = midi.id;
    graph.nodes.push_back(std::move(midi));
    NodeGraphNode& output = ensureOutputNode(graph);
    const bool occupied = std::any_of(
        graph.cables.begin(), graph.cables.end(), [&](const NodeGraphCable& c) {
            return c.to == output.id && c.to_port == "midi";
        });
    if (!occupied) graph.cables.push_back(NodeGraphCable{id, "midi", output.id, "midi"});
    return *graph.findNode(id);
}

bool connectAudioToOutput(NodeGraph& graph, uint32_t sourceId, const std::string& sourcePort,
                          uint32_t outputId) {
    const auto existingIt = std::find_if(graph.cables.begin(), graph.cables.end(),
                                         [&](const NodeGraphCable& c) {
                                             return c.to == outputId && c.to_port == "audio";
                                         });
    if (existingIt == graph.cables.end()) {
        graph.cables.push_back(NodeGraphCable{sourceId, sourcePort, outputId, "audio"});
        return true;
    }
    if (existingIt->from == sourceId) return true;
    const NodeGraphCable existing = *existingIt;
    // Both media audio and a clip instrument exist: sum them with an Audio Mix node.
    const NodeTypeSpec* mixSpec = findNodeType("audio_mix");
    NodeGraphNode mix = makeNode(graph.nextNodeId(), "audio_mix", 380.0f, 140.0f);
    if (!mixSpec) return false;
    const uint32_t mixId = mix.id;
    graph.cables.erase(existingIt);
    graph.nodes.push_back(std::move(mix));
    graph.cables.push_back(NodeGraphCable{existing.from, existing.from_port, mixId, "a"});
    graph.cables.push_back(NodeGraphCable{sourceId, sourcePort, mixId, "b"});
    graph.cables.push_back(NodeGraphCable{mixId, "out", outputId, "audio"});
    return true;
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
    const int beatLoop = std::clamp(
        static_cast<int>(std::lround(
            nodeFloat(node, "beat_loop", static_cast<float>(clip.beat_loop)))),
        0, 5);
    static const float kBeatDivs[6] = {1.0f, 1.0f, 0.5f, 0.25f, 0.125f, 0.0625f};
    if (beatLoop > 0) {
        const float beats = std::max(0.25f, nodeFloat(node, "beats", clip.beats));
        policy.beat_loop_beats = beats * kBeatDivs[beatLoop];
    }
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
    return clip.clip_graph && (clip.clip_graph->kind == "media_graph" ||
                               clip.clip_graph->kind == kClipGraphKind);
}

std::vector<std::pair<uint32_t, uint32_t>> clipGraphTimelineLinks(const Clip& clip) {
    std::vector<std::pair<uint32_t, uint32_t>> out;
    if (!clipHasSplitMediaGraph(clip)) return out;
    const NodeGraph& graph = clip.clip_graph->graph;
    const NodeGraphNode* output = findOutputNodeConst(graph);
    const std::unordered_set<uint32_t> audioRouted =
        upstreamNodesForOutputPort(graph, output, "audio");
    const std::unordered_set<uint32_t> videoRouted =
        upstreamNodesForOutputPort(graph, output, "video");
    std::unordered_set<uint32_t> seenVideos;
    for (const NodeGraphCable& cable : graph.cables) {
        if (cable.from_port != "timeline" || cable.to_port != "timeline") continue;
        const NodeGraphNode* from = graph.findNode(cable.from);
        const NodeGraphNode* to = graph.findNode(cable.to);
        if (!from || !to || from->type != kAudioNodeType || to->type != kVideoNodeType)
            continue;
        // A timeline cable only controls a rendered video when its audio driver is routed
        // to Clip Output and the video node is part of the active video route.
        if (audioRouted.count(from->id) == 0 || videoRouted.count(to->id) == 0) continue;
        if (!seenVideos.insert(to->id).second) continue; // one timeline driver per video
        out.emplace_back(from->id, to->id);
    }
    return out;
}

uint32_t clipGraphTimelineDriverFor(const Clip& clip, uint32_t videoNodeId) {
    for (const auto& [audioId, videoId] : clipGraphTimelineLinks(clip))
        if (videoId == videoNodeId) return audioId;
    return 0;
}

bool clipGraphNodeRoutesToOutput(const Clip& clip, uint32_t nodeId, const char* outputPort) {
    if (!clipHasSplitMediaGraph(clip) || nodeId == 0) return false;
    const NodeGraph& graph = clip.clip_graph->graph;
    const NodeGraphNode* output = findOutputNodeConst(graph);
    if (!output) return false;
    return upstreamNodesForOutputPort(graph, output, outputPort).count(nodeId) > 0;
}

bool clipGraphVideoRouteActive(const Clip& clip) {
    if (!clipHasSplitMediaGraph(clip)) return false;
    const NodeGraph& graph = clip.clip_graph->graph;
    const NodeGraphNode* output = findOutputNodeConst(graph);
    if (!output) return false;
    return !upstreamNodesForOutputPort(graph, output, "video").empty();
}

bool clipGraphHasVideoLane(const Clip& clip) {
    if (!clipHasSplitMediaGraph(clip)) return false;
    const NodeGraphNode* video = clipGraphVideoNode(*clip.clip_graph);
    if (!video || nodeText(*video, "asset", {}).empty()) return false;
    return clipGraphNodeRoutesToOutput(clip, video->id, "video");
}

bool clipGraphHasAudioLane(const Clip& clip) {
    if (!clipHasSplitMediaGraph(clip)) return false;
    for (const NodeGraphNode& node : clip.clip_graph->graph.nodes) {
        if (node.type != kAudioNodeType) continue;
        if (nodeText(node, "asset", {}).empty()) continue;
        if (nodeBool(node, "muted", false)) continue;
        if (clipGraphNodeRoutesToOutput(clip, node.id, "audio")) return true;
    }
    return false;
}

std::string clipGraphVideoFile(const Clip& clip) {
    if (!clipHasSplitMediaGraph(clip)) return {};
    const NodeGraphNode* node = clipGraphVideoNode(*clip.clip_graph);
    return node ? nodeText(*node, "asset", {}) : std::string();
}

namespace {
const NodeGraphNode* clipGraphAudioNodeForId(const ClipGraph& graph, uint32_t nodeId) {
    const NodeGraphNode* first = nullptr;
    for (const NodeGraphNode& node : graph.graph.nodes) {
        if (node.type != kAudioNodeType) continue;
        if (nodeId != 0 && node.id == nodeId) return &node;
        if (!first) first = &node;
    }
    return nodeId == 0 ? first : nullptr;
}
} // namespace

std::string clipGraphAudioFile(const Clip& clip) {
    if (!clipHasSplitMediaGraph(clip)) return {};
    const NodeGraphNode* node = clipGraphAudioNode(*clip.clip_graph);
    return node ? nodeText(*node, "asset", {}) : std::string();
}

std::string clipGraphAudioFileForNode(const Clip& clip, uint32_t nodeId) {
    if (!clipHasSplitMediaGraph(clip)) return {};
    const NodeGraphNode* node = clipGraphAudioNodeForId(*clip.clip_graph, nodeId);
    return node ? nodeText(*node, "asset", {}) : std::string();
}

std::string clipPlaybackAudioFile(const Clip& clip) {
    if (clipHasSplitMediaGraph(clip)) {
        for (const NodeGraphNode& node : clip.clip_graph->graph.nodes) {
            if (node.type != kAudioNodeType) continue;
            const std::string asset = nodeText(node, "asset", {});
            if (asset.empty()) continue;
            if (nodeBool(node, "muted", false)) continue;
            if (clipGraphNodeRoutesToOutput(clip, node.id, "audio")) return asset;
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
        // Each lane may carry its own probed duration (set when its asset is replaced from
        // the Node Editor); fall back to the clip-level duration mirror otherwise.
        double laneSeconds = clip.media_secs.value_or(0.0);
        if (kind == syntetika::media::MediaLaneKind::Audio && node.data.is_object()) {
            const auto secs = node.data.find("media_secs");
            if (secs != node.data.end() && secs->is_number()) {
                const double nodeSeconds = secs->get<double>();
                if (nodeSeconds > 0.0) laneSeconds = nodeSeconds;
            }
        }
        lane.asset.durationSeconds = laneSeconds;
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
    const NodeGraph& graph = clip.clip_graph->graph;
    const NodeGraphNode* output = findOutputNodeConst(graph);
    const std::unordered_set<uint32_t> videoRouted =
        upstreamNodesForOutputPort(graph, output, "video");
    const std::unordered_set<uint32_t> audioRouted =
        upstreamNodesForOutputPort(graph, output, "audio");
    if (const NodeGraphNode* video = clipGraphVideoNode(*clip.clip_graph)) {
        if (videoRouted.count(video->id) > 0)
            addLane(*video, syntetika::media::MediaLaneKind::Video);
    }
    // Every routed media.audio node is a separate mixer lane; node order is stable.
    for (const NodeGraphNode& node : graph.nodes) {
        if (node.type != kAudioNodeType) continue;
        if (audioRouted.count(node.id) == 0) continue;
        addLane(node, syntetika::media::MediaLaneKind::Audio);
    }
    (void)projectBpm;
    return !out.empty();
}

bool clipGraphAudioLanes(const Clip& clip, float projectBpm,
                         std::vector<ClipGraphAudioLane>& out, bool includeMuted) {
    out.clear();
    if (!clipHasSplitMediaGraph(clip)) return false;
    std::vector<syntetika::media::MediaLaneConfig> lanes;
    if (!clipGraphToLanes(clip, projectBpm, lanes)) return false;
    for (syntetika::media::MediaLaneConfig& lane : lanes) {
        if (lane.kind != syntetika::media::MediaLaneKind::Audio) continue;
        if (lane.asset.path.empty()) continue;
        if (lane.muted && !includeMuted) continue;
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
    auto mixString = [&](const char* data, size_t size) {
        uint64_t sh = 1469598103934665603ULL;
        for (size_t i = 0; i < size; ++i) {
            sh ^= static_cast<unsigned char>(data[i]);
            sh *= 1099511628211ULL;
        }
        mix(sh);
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
        const std::string& s = value.get_ref<const std::string&>();
        mixString(s.data(), s.size());
    } else if (value.is_array()) {
        mix(0xA1);
        for (const json& item : value) hashPlanValue(h, item);
    } else if (value.is_object()) {
        mix(0xA2);
        for (auto it = value.begin(); it != value.end(); ++it) {
            mixString(it.key().data(), it.key().size());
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
    const NodeGraph& graph = clip.clip_graph->graph;
    const std::unordered_set<uint32_t> routedAudio = upstreamNodesForOutputPort(
        graph, findOutputNodeConst(graph), "audio");
    for (const NodeGraphNode& node : graph.nodes) {
        if (node.type != kAudioNodeType) continue;
        mix(0x51);
        mix(static_cast<uint64_t>(node.id));
        mix(routedAudio.count(node.id) > 0 ? 1ULL : 0ULL);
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

uint64_t clipGraphClipInstrumentFingerprint(const Clip& clip) {
    uint64_t h = 1469598103934665603ULL;
    if (!clip.clip_graph) return h;
    auto mix = [&h](uint64_t v) {
        h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
    };
    auto mixString = [&](const char* data, size_t size) {
        uint64_t sh = 1469598103934665603ULL;
        for (size_t i = 0; i < size; ++i) {
            sh ^= static_cast<unsigned char>(data[i]);
            sh *= 1099511628211ULL;
        }
        mix(sh);
    };
    mix(static_cast<uint64_t>(clip.clip_graph->version));
    mixString(clip.clip_graph->kind.data(), clip.clip_graph->kind.size());
    const NodeGraph& graph = clip.clip_graph->graph;
    for (const NodeGraphNode& node : graph.nodes) {
        mix(node.id);
        mixString(node.type.data(), node.type.size());
        mix(node.data.is_object() && node.data.value("bypass", false) ? 1ULL : 0ULL);
        if (nodeIsInstrumentType(node.type)) {
            hashPlanValue(h, node.params);
            if (node.data.is_object()) {
                const auto inst = node.data.find("instrument");
                if (inst != node.data.end() && inst->is_object()) {
                    for (auto it = inst->begin(); it != inst->end(); ++it) {
                        mixString(it.key().data(), it.key().size());
                        if (it.key() == "state_b64" && it.value().is_string()) {
                            // VST state chunks can be large; hash size + bounded edges
                            // instead of scanning megabytes on every UI tick.
                            const std::string& state =
                                it.value().get_ref<const std::string&>();
                            mix(state.size());
                            const size_t head = std::min<size_t>(state.size(), 128);
                            mixString(state.data(), head);
                            if (state.size() > head) {
                                const size_t tail = std::min<size_t>(128, state.size() - head);
                                mixString(state.data() + state.size() - tail, tail);
                            }
                        } else {
                            hashPlanValue(h, it.value());
                        }
                    }
                } else if (inst != node.data.end()) {
                    hashPlanValue(h, *inst);
                }
                mix(node.data.value("clip_instrument", false) ? 1ULL : 0ULL);
            }
        }
    }
    for (const NodeGraphCable& cable : graph.cables) {
        mix(cable.from);
        mixString(cable.from_port.data(), cable.from_port.size());
        mix(cable.to);
        mixString(cable.to_port.data(), cable.to_port.size());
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

bool clipGraphAudioEditForNode(const Clip& clip, uint32_t nodeId, ClipAudioEdit& out) {
    out = ClipAudioEdit{};
    if (!clipHasSplitMediaGraph(clip)) return false;
    const NodeGraphNode* node = clipGraphAudioNodeForId(*clip.clip_graph, nodeId);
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
            node.type == kLegacyOutputType || node.type == "frame" ||
            clipGraphNodeIsClipTransform(node))
            continue;
        const NodeTypeSpec* spec = findNodeType(node.type);
        if (spec && spec->domain == NodeDomain::Visual) return true;
    }
    return false;
}

bool clipUsesHardwareVideoPath(const Clip& clip) {
    if (!clip.clip_graph || !clipHasSplitMediaGraph(clip)) return false;
    if (clipGraphUsesNodeVisuals(clip)) return false;
    const NodeGraphNode* video = clipGraphVideoNode(*clip.clip_graph);
    if (!video || !video->data.is_object()) return false;
    const auto it = video->data.find("rona_hw_decode");
    return it != video->data.end() && it->is_boolean() && it->get<bool>();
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

namespace {
bool ensureClipGraphTimelineCable(NodeGraph& graph);

bool hasNumberParam(const NodeGraphNode& node, const char* key) {
    if (!node.params.is_object()) return false;
    const auto it = node.params.find(key);
    return it != node.params.end() && it->is_number();
}

bool nearFloat(float a, float b) { return std::fabs(a - b) < 1e-4f; }

/// Schema 2 transform params: `scale` is a uniform master multiplier (%) and `scale_x`/
/// `scale_y` are the per-axis absolute scales (%). Effective scale = scale_x * scale / 100.
/// Older nodes (no schema) stored `scale` as the absolute scale; normalised once on load.
bool normalizeClipTransformNodeSchema(NodeGraphNode& node) {
    if (node.type != "transform") return false;
    if (!node.params.is_object()) node.params = json::object();
    if (!node.data.is_object()) node.data = json::object();
    if (node.data.value("clip_transform_schema", 1) >= 2) return false;
    const bool hasX = hasNumberParam(node, "scale_x");
    const bool hasY = hasNumberParam(node, "scale_y");
    const float scale = nodeFloat(node, "scale", 100.0f);
    if (!hasX && !hasY) {
        // Legacy transform node: `scale` stays the master multiplier (old absolute value),
        // per-axis sliders default to 100% so the effective scale is unchanged.
        node.params["scale"] = scale;
        node.params["scale_x"] = 100.0f;
        node.params["scale_y"] = 100.0f;
    } else {
        node.params["scale"] = 100.0f;
        node.params["scale_x"] = hasX ? nodeFloat(node, "scale_x", scale) : scale;
        node.params["scale_y"] = hasY ? nodeFloat(node, "scale_y", scale) : scale;
    }
    node.data["clip_transform_schema"] = 2;
    return true;
}

NodeGraphNode makeClipTransformNode(uint32_t id, float x, float y, float posX, float posY,
                                    float scaleX, float scaleY, float rotation,
                                    float anchorX, float anchorY) {
    NodeGraphNode node = makeNode(id, "transform", x, y);
    if (!node.params.is_object()) node.params = json::object();
    node.params["pos_x"] = posX;
    node.params["pos_y"] = posY;
    node.params["scale"] = 100.0f; // uniform master multiplier
    node.params["scale_x"] = scaleX;
    node.params["scale_y"] = scaleY;
    node.params["rotation"] = rotation;
    node.params["anchor_x"] = anchorX;
    node.params["anchor_y"] = anchorY;
    if (!node.data.is_object()) node.data = json::object();
    node.data["clip_transform"] = true;
    node.data["clip_transform_schema"] = 2;
    return node;
}

/// Reads a transform node's params into the Clip transform mirror. Legacy transform nodes
/// without scale_x/scale_y/anchor_* fall back to uniform `scale` and the clip values.
bool applyClipTransformNodeToClip(const NodeGraphNode& node, Clip& clip, bool& changed) {
    if (node.type != "transform") return false;
    const float scaleParam = nodeFloat(node, "scale", 100.0f);
    const float posX = nodeFloat(node, "pos_x", clip.pos_x);
    const float posY = nodeFloat(node, "pos_y", clip.pos_y);
    const float rotation = nodeFloat(node, "rotation", clip.rotation_z);
    const bool schema2 = node.data.is_object() &&
                         node.data.value("clip_transform_schema", 1) >= 2;
    float scaleX = 100.0f;
    float scaleY = 100.0f;
    if (schema2) {
        const float master = scaleParam / 100.0f;
        scaleX = nodeFloat(node, "scale_x", 100.0f) * master;
        scaleY = nodeFloat(node, "scale_y", 100.0f) * master;
    } else {
        const float fallback = nodeFloat(node, "scale", clip.scale_x);
        scaleX = hasNumberParam(node, "scale_x") ? nodeFloat(node, "scale_x", fallback)
                                                 : fallback;
        scaleY = hasNumberParam(node, "scale_y") ? nodeFloat(node, "scale_y", fallback)
                                                 : fallback;
    }
    const float anchorX =
        hasNumberParam(node, "anchor_x") ? nodeFloat(node, "anchor_x", clip.anchor_x)
                                         : clip.anchor_x;
    const float anchorY =
        hasNumberParam(node, "anchor_y") ? nodeFloat(node, "anchor_y", clip.anchor_y)
                                         : clip.anchor_y;
    auto setF = [&](float& dst, float value) {
        if (!nearFloat(dst, value)) {
            dst = value;
            changed = true;
        }
    };
    setF(clip.pos_x, posX);
    setF(clip.pos_y, posY);
    setF(clip.scale_x, scaleX);
    setF(clip.scale_y, scaleY);
    setF(clip.rotation_z, rotation);
    setF(clip.anchor_x, std::clamp(anchorX, -1.0f, 1.0f));
    setF(clip.anchor_y, std::clamp(anchorY, -1.0f, 1.0f));
    // Modulated transform sliders read their base from clip.modulation; keep those bases
    // in step with the canonical node so an edit in the Node Editor takes effect even when
    // a modulation mode is attached to the slider.
    auto syncModBase = [&](const char* key, float value) {
        const auto it = clip.modulation.find(key);
        if (it == clip.modulation.end()) return;
        if (!nearFloat(it->second.base, value)) {
            it->second.base = value;
            changed = true;
        }
    };
    syncModBase("transform/pos_x", clip.pos_x);
    syncModBase("transform/pos_y", clip.pos_y);
    syncModBase("transform/scale", clip.scale_x);
    syncModBase("transform/scale_x", clip.scale_x);
    syncModBase("transform/scale_y", clip.scale_y);
    syncModBase("transform/rotation", clip.rotation_z);
    // Pinned Node Editor parameter sliders use param/<nodeId>:<key> channels. Keep their
    // base equal to the node params so a Node Editor edit / gizmo drag is what they evaluate.
    const std::string prefix = "param/" + std::to_string(node.id) + ":";
    auto syncParamBase = [&](const char* key, float value) {
        const auto it = clip.modulation.find(prefix + key);
        if (it == clip.modulation.end()) return;
        if (!nearFloat(it->second.base, value)) {
            it->second.base = value;
            changed = true;
        }
    };
    syncParamBase("pos_x", nodeFloat(node, "pos_x", 0.0f));
    syncParamBase("pos_y", nodeFloat(node, "pos_y", 0.0f));
    syncParamBase("scale", nodeFloat(node, "scale", 100.0f));
    syncParamBase("scale_x", nodeFloat(node, "scale_x", 100.0f));
    syncParamBase("scale_y", nodeFloat(node, "scale_y", 100.0f));
    syncParamBase("rotation", nodeFloat(node, "rotation", 0.0f));
    syncParamBase("anchor_x", nodeFloat(node, "anchor_x", 0.0f));
    syncParamBase("anchor_y", nodeFloat(node, "anchor_y", 0.0f));
    return true;
}

/// Writes the Clip transform mirror into a transform node's params (uniform Scale mirrors
/// scale_x so the Node Editor's Scale slider reads as the same percentage).
bool writeClipTransformToNode(NodeGraphNode& node, const Clip& clip) {
    if (node.type != "transform") return false;
    if (!node.params.is_object()) node.params = json::object();
    if (!node.data.is_object()) node.data = json::object();
    bool changed = normalizeClipTransformNodeSchema(node);
    auto setP = [&](const char* key, float value) {
        const auto it = node.params.find(key);
        if (it == node.params.end() || !it->is_number() || !nearFloat(it->get<float>(), value)) {
            node.params[key] = value;
            changed = true;
        }
    };
    setP("pos_x", clip.pos_x);
    setP("pos_y", clip.pos_y);
    // Keep the node's master multiplier (and per-axis split) when its effective scale
    // already matches the clip mirror; otherwise flatten to absolute W/H with master 100.
    const float master = nodeFloat(node, "scale", 100.0f) / 100.0f;
    const float effX = nodeFloat(node, "scale_x", 100.0f) * master;
    const float effY = nodeFloat(node, "scale_y", 100.0f) * master;
    if (!nearFloat(effX, clip.scale_x) || !nearFloat(effY, clip.scale_y)) {
        setP("scale", 100.0f);
        setP("scale_x", clip.scale_x);
        setP("scale_y", clip.scale_y);
    }
    setP("rotation", clip.rotation_z);
    setP("anchor_x", clip.anchor_x);
    setP("anchor_y", clip.anchor_y);
    if (!node.data.contains("clip_transform") ||
        !node.data["clip_transform"].is_boolean() || !node.data["clip_transform"].get<bool>()) {
        node.data["clip_transform"] = true;
        changed = true;
    }
    if (node.data.value("clip_transform_schema", 1) < 2) {
        node.data["clip_transform_schema"] = 2;
        changed = true;
    }
    return changed;
}

bool readSourceGraph(const Clip& clip, NodeGraph& out, bool* wasString = nullptr) {
    if (wasString) *wasString = false;
    if (!clip.source.is_object()) return false;
    if (clip.source.value("id", std::string()) != "rona_nodes") return false;
    const auto settingsIt = clip.source.find("settings");
    if (settingsIt == clip.source.end() || !settingsIt->is_object()) return false;
    const auto graphIt = settingsIt->find("graph");
    if (graphIt == settingsIt->end()) return false;
    if (graphIt->is_object()) {
        out = NodeGraph::fromJson(*graphIt);
        return !out.nodes.empty();
    }
    if (graphIt->is_string()) {
        if (wasString) *wasString = true;
        const json parsed = json::parse(graphIt->get<std::string>(), nullptr, false);
        if (parsed.is_discarded() || !parsed.is_object()) return false;
        out = NodeGraph::fromJson(parsed);
        return !out.nodes.empty();
    }
    return false;
}

void writeSourceGraph(Clip& clip, const NodeGraph& graph, bool asString) {
    if (!clip.source.is_object()) clip.source = json::object();
    if (!clip.source.contains("settings") || !clip.source["settings"].is_object())
        clip.source["settings"] = json::object();
    clip.source["settings"]["graph"] = asString ? json(graph.toJson().dump()) : graph.toJson();
}
} // namespace

bool clipGraphNodeIsClipTransform(const NodeGraphNode& node) {
    return node.type == "transform" && node.data.is_object() &&
           node.data.value("clip_transform", false);
}

const NodeGraphNode* clipGraphClipTransformNode(const NodeGraph& graph) {
    for (const NodeGraphNode& node : graph.nodes)
        if (clipGraphNodeIsClipTransform(node)) return &node;
    return nullptr;
}

bool ensureClipTransformNodeInGraph(NodeGraph& graph, float posX, float posY, float scaleX,
                                    float scaleY, float rotation, float anchorX, float anchorY) {
    if (clipGraphClipTransformNode(graph)) return false;
    NodeGraphNode* output = nullptr;
    for (NodeGraphNode& node : graph.nodes) {
        if (node.type == kClipOutputType || node.type == kLegacyOutputType) {
            output = &node;
            break;
        }
    }
    if (!output) return false;
    const bool clipSink = output->type == kClipOutputType;
    size_t cableIndex = graph.cables.size();
    for (size_t i = 0; i < graph.cables.size(); ++i) {
        const NodeGraphCable& cable = graph.cables[i];
        if (cable.to != output->id) continue;
        if (cable.to_port == (clipSink ? "video" : "in") ||
            (clipSink && cable.to_port == "in")) {
            cableIndex = i;
            break;
        }
    }
    if (cableIndex == graph.cables.size()) return false; // no visual source wired
    const NodeGraphCable outCable = graph.cables[cableIndex];
    NodeGraphNode* upstream = nullptr;
    for (NodeGraphNode& node : graph.nodes)
        if (node.id == outCable.from) {
            upstream = &node;
            break;
        }
    if (!upstream || upstream->id == output->id) return false;
    // Adopt an existing plain Transform directly feeding output: it becomes the clip
    // transform node, and the clip mirror takes its values so the Node Editor and Clip panel
    // agree. A transform carrying float modulation cables stays an ordinary effect node.
    if (upstream->type == "transform") {
        const bool bypassed =
            upstream->data.is_object() && upstream->data.value("bypass", false);
        bool hasFloatInput = false;
        for (const NodeGraphCable& cable : graph.cables) {
            if (cable.to == upstream->id && cable.to_port != "in") {
                hasFloatInput = true;
                break;
            }
        }
        if (!bypassed && !hasFloatInput) {
            if (!upstream->data.is_object()) upstream->data = json::object();
            upstream->data["clip_transform"] = true;
            normalizeClipTransformNodeSchema(*upstream);
            return true;
        }
    }
    const float x = (upstream->x + output->x) * 0.5f;
    const float y = (upstream->y + output->y) * 0.5f;
    const uint32_t outputId = output->id;
    const std::string visualPort = outCable.to_port;
    NodeGraphNode xform = makeClipTransformNode(graph.nextNodeId(), x, y, posX, posY, scaleX,
                                                scaleY, rotation, anchorX, anchorY);
    const uint32_t xformId = xform.id;
    graph.cables.erase(graph.cables.begin() + static_cast<long>(cableIndex));
    graph.nodes.push_back(std::move(xform));
    graph.cables.push_back(NodeGraphCable{outCable.from, outCable.from_port, xformId, "in"});
    graph.cables.push_back(NodeGraphCable{xformId, "out", outputId, visualPort});
    return true;
}

namespace {
bool normalizeCanonicalClipTransform(NodeGraph& graph) {
    bool changed = false;
    for (NodeGraphNode& node : graph.nodes) {
        if (!clipGraphNodeIsClipTransform(node)) continue;
        if (normalizeClipTransformNodeSchema(node)) changed = true;
        break;
    }
    return changed;
}

/// Moves legacy clip-panel Transform modulation (`transform/*`) onto the canonical Transform
/// node's pinned parameter channels (`param/<nodeId>:<key>`) and exposes those parameters so
/// the Clip > Parameters panel keeps showing them after the Transform card is removed.
bool migrateLegacyTransformModulation(Clip& clip, NodeGraph& graph, uint32_t xformId) {
    bool changed = false;
    auto moveKey = [&](const char* oldKey, const char* newKey) {
        const auto it = clip.modulation.find(oldKey);
        if (it == clip.modulation.end()) return;
        const std::string modKey =
            "param/" + std::to_string(xformId) + ":" + newKey;
        if (clip.modulation.find(modKey) == clip.modulation.end())
            clip.modulation[modKey] = it->second;
        clip.modulation.erase(it);
        if (!graph.isExposed(xformId, newKey)) graph.setExposed(xformId, newKey, true);
        changed = true;
    };
    moveKey("transform/pos_x", "pos_x");
    moveKey("transform/pos_y", "pos_y");
    moveKey("transform/scale_x", "scale_x");
    moveKey("transform/scale_y", "scale_y");
    moveKey("transform/rotation", "rotation");
    if (const auto master = clip.modulation.find("transform/scale");
        master != clip.modulation.end()) {
        const std::string modKey = "param/" + std::to_string(xformId) + ":scale";
        if (clip.modulation.find(modKey) == clip.modulation.end()) {
            core::ModConfig config = master->second;
            config.base = 100.0f; // master multiplier percent
            clip.modulation[modKey] = config;
        }
        clip.modulation.erase(master);
        if (!graph.isExposed(xformId, "scale")) graph.setExposed(xformId, "scale", true);
        changed = true;
    }
    return changed;
}

/// Every source with a Transform node pins its sliders by default so they show up in the
/// Clip > Parameters panel immediately. Tracked with a node flag so a user can still unpin a
/// slider in the Node Editor without it coming back on the next inspector rebuild.
bool ensureDefaultTransformPins(NodeGraph& graph, NodeGraphNode& node) {
    if (!node.data.is_object()) node.data = json::object();
    if (node.data.value("clip_pin_defaults", false)) return false;
    const NodeTypeSpec* spec = findNodeType("transform");
    if (spec) {
        for (const NodeParamSpec& param : spec->params) {
            if (param.type != NodeParamSpec::Type::Float) continue;
            graph.setExposed(node.id, param.key, true);
        }
    }
    node.data["clip_pin_defaults"] = true;
    return true;
}
} // namespace

bool ensureClipTransformNode(Clip& clip) {
    if (clip.clip_graph) {
        if (!clipHasSplitMediaGraph(clip) || clip.clip_graph->kind != kClipGraphKind)
            return false;
        NodeGraph& graph = clip.clip_graph->graph;
        bool changed = ensureClipTransformNodeInGraph(
            graph, clip.pos_x, clip.pos_y, clip.scale_x, clip.scale_y, clip.rotation_z,
            clip.anchor_x, clip.anchor_y);
        if (normalizeCanonicalClipTransform(graph)) changed = true;
        if (const NodeGraphNode* node = clipGraphClipTransformNode(graph)) {
            if (migrateLegacyTransformModulation(clip, graph, node->id)) changed = true;
            bool synced = false;
            applyClipTransformNodeToClip(*node, clip, synced);
            changed = changed || synced;
        }
        for (NodeGraphNode& node : graph.nodes) {
            if (!clipGraphNodeIsClipTransform(node)) continue;
            if (ensureDefaultTransformPins(graph, node)) changed = true;
            break;
        }
        return changed;
    }
    NodeGraph graph;
    bool asString = false;
    if (!readSourceGraph(clip, graph, &asString)) return false;
    bool changed = ensureClipTransformNodeInGraph(graph, clip.pos_x, clip.pos_y, clip.scale_x,
                                                  clip.scale_y, clip.rotation_z, clip.anchor_x,
                                                  clip.anchor_y);
    if (normalizeCanonicalClipTransform(graph)) changed = true;
    if (const NodeGraphNode* node = clipGraphClipTransformNode(graph)) {
        if (migrateLegacyTransformModulation(clip, graph, node->id)) changed = true;
        bool synced = false;
        applyClipTransformNodeToClip(*node, clip, synced);
        changed = changed || synced;
    }
    for (NodeGraphNode& node : graph.nodes) {
        if (!clipGraphNodeIsClipTransform(node)) continue;
        if (ensureDefaultTransformPins(graph, node)) changed = true;
        break;
    }
    if (changed) writeSourceGraph(clip, graph, asString);
    return changed;
}

bool clipTransformNodeParams(const Clip& clip, uint32_t& nodeId, json& params) {
    if (clip.clip_graph) {
        if (!clipHasSplitMediaGraph(clip) || clip.clip_graph->kind != kClipGraphKind)
            return false;
        const NodeGraphNode* node = clipGraphClipTransformNode(clip.clip_graph->graph);
        if (!node) return false;
        nodeId = node->id;
        params = node->params.is_object() ? node->params : json::object();
        return true;
    }
    NodeGraph graph;
    if (!readSourceGraph(clip, graph)) return false;
    const NodeGraphNode* node = clipGraphClipTransformNode(graph);
    if (!node) return false;
    nodeId = node->id;
    params = node->params.is_object() ? node->params : json::object();
    return true;
}

bool syncClipTransformFromNode(Clip& clip) {
    if (clip.clip_graph) {
        if (!clipHasSplitMediaGraph(clip) || clip.clip_graph->kind != kClipGraphKind)
            return false;
        const NodeGraphNode* node = clipGraphClipTransformNode(clip.clip_graph->graph);
        if (!node) return false;
        bool changed = false;
        applyClipTransformNodeToClip(*node, clip, changed);
        return changed;
    }
    NodeGraph graph;
    if (!readSourceGraph(clip, graph)) return false;
    const NodeGraphNode* node = clipGraphClipTransformNode(graph);
    if (!node) return false;
    bool changed = false;
    applyClipTransformNodeToClip(*node, clip, changed);
    return changed;
}

bool syncClipTransformNodeFromClip(Clip& clip) {
    if (clip.clip_graph) {
        if (!clipHasSplitMediaGraph(clip) || clip.clip_graph->kind != kClipGraphKind)
            return false;
        NodeGraph& graph = clip.clip_graph->graph;
        NodeGraphNode* node = nullptr;
        for (NodeGraphNode& candidate : graph.nodes)
            if (clipGraphNodeIsClipTransform(candidate)) {
                node = &candidate;
                break;
            }
        if (!node) {
            if (!ensureClipTransformNodeInGraph(graph, clip.pos_x, clip.pos_y, clip.scale_x,
                                                clip.scale_y, clip.rotation_z, clip.anchor_x,
                                                clip.anchor_y))
                return false;
            for (NodeGraphNode& candidate : graph.nodes)
                if (clipGraphNodeIsClipTransform(candidate)) {
                    node = &candidate;
                    break;
                }
        }
        return node && writeClipTransformToNode(*node, clip);
    }
    NodeGraph graph;
    bool asString = false;
    if (!readSourceGraph(clip, graph, &asString)) return false;
    NodeGraphNode* node = nullptr;
    for (NodeGraphNode& candidate : graph.nodes)
        if (clipGraphNodeIsClipTransform(candidate)) {
            node = &candidate;
            break;
        }
    bool changed = false;
    if (!node) {
        changed = ensureClipTransformNodeInGraph(graph, clip.pos_x, clip.pos_y, clip.scale_x,
                                                 clip.scale_y, clip.rotation_z, clip.anchor_x,
                                                 clip.anchor_y);
    } else {
        changed = writeClipTransformToNode(*node, clip);
    }
    if (changed) writeSourceGraph(clip, graph, asString);
    return changed;
}

bool clipGraphSetMediaAsset(Clip& clip, bool audio, const std::string& assetPath) {
    if (assetPath.empty()) return false;
    if (!clip.clip_graph) {
        if (!clipCanConvertToNode(clip)) return false;
        ensureClipGraph(clip);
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
        json nodeSource = sourceWithAsset(clip.source, assetPath);
        if (!clip.source.is_object() || isPureMidiClipSource(clip.source) ||
            clipSourceMediaFile(clip).empty()) {
            // Adding media to a pure MIDI clip: give the generated media lane a real
            // OBS media source so the Clip mirror no longer looks like a pure MIDI clip.
            nodeSource = json{
                {"type", "obs"},
                {"id", "ffmpeg_source"},
                {"settings", json{{"is_local_file", true},
                                  {"local_file", assetPath},
                                  {"looping", true},
                                  {"restart_on_activate", false},
                                  {"close_when_inactive", false},
                                  {"clear_on_media_end", false},
                                  {"hw_decode", true}}}};
        }
        fillNodeData(created, clip, nodeSource);
        const uint32_t id = created.id;
        const uint32_t outputId = output->id;
        graph.nodes.push_back(std::move(created));
        node = &graph.nodes.back();
        bool cableExists = false;
        for (const NodeGraphCable& cable : graph.cables)
            if (cable.from == id && cable.to == outputId && cable.to_port == portName)
                cableExists = true;
        if (!cableExists) {
            if (audio) {
                connectAudioToOutput(graph, id, "out", outputId);
            } else if (const NodeGraphNode* canonical = clipGraphClipTransformNode(graph)) {
                // A canonical transform node already sits before Clip Output: feed it.
                const uint32_t transformId = canonical->id;
                graph.cables.erase(
                    std::remove_if(graph.cables.begin(), graph.cables.end(),
                                   [&](const NodeGraphCable& cable) {
                                       return (cable.to == transformId &&
                                               cable.to_port == "in") ||
                                              (cable.to == outputId &&
                                               cable.to_port == portName);
                                   }),
                    graph.cables.end());
                graph.cables.push_back(NodeGraphCable{id, "out", transformId, "in"});
                graph.cables.push_back(
                    NodeGraphCable{transformId, "out", outputId, portName});
            } else {
                graph.cables.push_back(NodeGraphCable{id, "out", outputId, portName});
                ensureClipTransformNodeInGraph(graph, clip.pos_x, clip.pos_y, clip.scale_x,
                                               clip.scale_y, clip.rotation_z, clip.anchor_x,
                                               clip.anchor_y);
            }
        }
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
    ensureClipGraphTimelineCable(graph);
    return true;
}

bool clipGraphReplaceMediaAsset(Clip& clip, const std::string& assetPath, bool hasAudio,
                               double durationSeconds) {
    if (assetPath.empty()) return false;
    if (!clip.clip_graph) {
        if (!clipCanConvertToNode(clip)) return false;
        ensureClipGraph(clip);
    }
    if (!clip.clip_graph) return false;
    ensureClipGraph(clip);
    if (!clipHasSplitMediaGraph(clip)) return false;
    NodeGraph& graph = clip.clip_graph->graph;

    const std::string oldVideoAsset = clipGraphVideoFile(clip);
    std::vector<uint32_t> audioIds;
    std::string oldFirstAudioAsset;
    for (const NodeGraphNode& node : graph.nodes) {
        if (node.type != kAudioNodeType) continue;
        if (audioIds.empty()) oldFirstAudioAsset = nodeText(node, "asset", {});
        audioIds.push_back(node.id);
    }

    auto setMediaNode = [&](NodeGraphNode& node, bool audio) {
        if (!node.params.is_object()) node.params = json::object();
        node.params["asset"] = assetPath;
        if (audio) node.params["muted"] = false;
        json base = clip.source;
        if (node.data.is_object()) {
            const auto src = node.data.find("source");
            if (src != node.data.end() && src->is_object()) base = *src;
        }
        if (!base.is_object()) base = json::object();
        if (base.value("id", std::string()).empty()) {
            base["type"] = "obs";
            base["id"] = "ffmpeg_source";
        }
        if (!base.contains("type") || !base["type"].is_string()) base["type"] = "obs";
        if (!base.contains("settings") || !base["settings"].is_object())
            base["settings"] = json::object();
        base["settings"]["is_local_file"] = true;
        base["settings"]["local_file"] = assetPath;
        if (!base["settings"].contains("looping")) base["settings"]["looping"] = true;
        if (!base["settings"].contains("clear_on_media_end"))
            base["settings"]["clear_on_media_end"] = false;
        if (!node.data.is_object()) node.data = json::object();
        node.data["source"] = std::move(base);
        node.data["audio_edit"] = ClipAudioEdit{};
        node.data["cue_points"] = json::array();
        node.data["media_secs"] = durationSeconds > 0.0 ? json(durationSeconds) : json(nullptr);
    };

    bool hadVideo = false;
    for (NodeGraphNode& node : graph.nodes) {
        if (node.type != kVideoNodeType) continue;
        setMediaNode(node, false);
        hadVideo = true;
    }
    if (!hadVideo) {
        // Audio-only clip upgraded to an AV clip: add the media.video lane wired to output.
        if (!clipGraphSetMediaAsset(clip, false, assetPath)) return false;
        if (const NodeGraphNode* created = clipGraphVideoNode(*clip.clip_graph)) {
            NodeGraphNode* mutableNode =
                const_cast<NodeGraphNode*>(clip.clip_graph->graph.findNode(created->id));
            if (mutableNode) setMediaNode(*mutableNode, false);
        }
    }
    // Mirror the new video identity (source, media_secs, cue_points) into the Clip first so
    // a newly created audio lane inherits the fresh OBS source settings.
    {
        bool changed = false;
        if (const NodeGraphNode* video = clipGraphVideoNode(*clip.clip_graph))
            applyNodeToClip(*video, clip, changed, false, true);
    }

    if (hasAudio) {
        bool updated = false;
        bool firstAudio = true;
        for (NodeGraphNode& node : graph.nodes) {
            if (node.type != kAudioNodeType) continue;
            const std::string asset = nodeText(node, "asset", {});
            if (firstAudio || asset.empty() || asset == oldVideoAsset ||
                asset == oldFirstAudioAsset) {
                setMediaNode(node, true);
                updated = true;
            }
            firstAudio = false;
        }
        if (!updated) {
            if (clipGraphSetMediaAsset(clip, true, assetPath)) {
                for (NodeGraphNode& node : clip.clip_graph->graph.nodes) {
                    if (node.type != kAudioNodeType) continue;
                    if (nodeText(node, "asset", {}) != assetPath) continue;
                    if (!node.data.is_object()) node.data = json::object();
                    node.data["audio_edit"] = ClipAudioEdit{};
                    node.data["cue_points"] = json::array();
                    node.data["media_secs"] =
                        durationSeconds > 0.0 ? json(durationSeconds) : json(nullptr);
                }
            }
        }
    } else {
        // Video-only replacement: remove audio lanes tied to the previous video (extra
        // independent audio lanes with other assets are preserved).
        std::unordered_set<uint32_t> removeIds;
        for (const NodeGraphNode& node : graph.nodes) {
            if (node.type != kAudioNodeType) continue;
            const std::string asset = nodeText(node, "asset", {});
            if (asset.empty() || asset == oldVideoAsset || asset == oldFirstAudioAsset)
                removeIds.insert(node.id);
        }
        if (removeIds.empty() && audioIds.size() == 1) removeIds.insert(audioIds.front());
        if (!removeIds.empty()) {
            graph.nodes.erase(
                std::remove_if(graph.nodes.begin(), graph.nodes.end(),
                               [&](const NodeGraphNode& n) {
                                   return n.type == kAudioNodeType && removeIds.count(n.id) > 0;
                               }),
                graph.nodes.end());
            graph.cables.erase(
                std::remove_if(graph.cables.begin(), graph.cables.end(),
                               [&](const NodeGraphCable& c) {
                                   return removeIds.count(c.from) > 0 ||
                                          removeIds.count(c.to) > 0;
                               }),
                graph.cables.end());
        }
    }
    syncClipFromClipGraph(clip);
    ensureClipGraphTimelineCable(graph);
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
    uint32_t transformRemoveId = 0;
    if (!audio) {
        if (const NodeGraphNode* xform = clipGraphClipTransformNode(graph))
            transformRemoveId = xform->id;
    }
    graph.nodes.erase(std::remove_if(graph.nodes.begin(), graph.nodes.end(),
                                     [removeId, transformRemoveId](const NodeGraphNode& node) {
                                         return node.id == removeId ||
                                                (transformRemoveId != 0 &&
                                                 node.id == transformRemoveId);
                                     }),
                      graph.nodes.end());
    graph.cables.erase(std::remove_if(graph.cables.begin(), graph.cables.end(),
                                      [removeId, transformRemoveId](const NodeGraphCable& cable) {
                                          return cable.from == removeId || cable.to == removeId ||
                                                 (transformRemoveId != 0 &&
                                                  (cable.from == transformRemoveId ||
                                                   cable.to == transformRemoveId));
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

bool clipSupportsNodeGraph(const Clip& clip) {
    if (clipCanConvertToNode(clip)) return true;
    if (isPureMidiClipSource(clip.source)) return true;
    return false;
}

const NodeGraphNode* clipGraphMidiNode(const ClipGraph& graph) {
    for (const NodeGraphNode& node : graph.graph.nodes)
        if (node.type == kMidiNodeType) return &node;
    return nullptr;
}

bool clipGraphMidiData(const Clip& clip, MidiClipData& out) {
    if (!clip.clip_graph) return false;
    const NodeGraphNode* node = clipGraphMidiNode(*clip.clip_graph);
    if (!node) return false;
    out = midiDataFromNode(*node);
    return true;
}

namespace {

/// Adds the default control cable media.audio.timeline -> media.video.timeline when both
/// media lanes exist and the video timeline input is not already wired. Used by the
/// default graph builder and by the v3 -> v4 migration. Returns true when a cable was added.
bool ensureClipGraphTimelineCable(NodeGraph& graph) {
    NodeGraphNode* video = nullptr;
    NodeGraphNode* audio = nullptr;
    for (NodeGraphNode& node : graph.nodes) {
        if (node.type == kVideoNodeType && !video) video = &node;
        else if (node.type == kAudioNodeType && !audio) audio = &node;
    }
    if (!video || !audio) return false;
    uint32_t timelineVideoId = 0;
    // A timeline cable is valid only from a media.audio timeline output into the
    // media.video timeline input. Drop cables pointing at removed nodes so a stale cable
    // never blocks repair.
    graph.cables.erase(
        std::remove_if(graph.cables.begin(), graph.cables.end(),
                       [&](const NodeGraphCable& cable) {
                           const NodeGraphNode* from = graph.findNode(cable.from);
                           const NodeGraphNode* to = graph.findNode(cable.to);
                           if (!from || !to) return true;
                           return cable.to_port == "timeline" && cable.from_port == "timeline" &&
                                  (from->type != kAudioNodeType || to->type != kVideoNodeType);
                       }),
        graph.cables.end());
    for (const NodeGraphCable& cable : graph.cables) {
        if (cable.to_port != "timeline") continue;
        const NodeGraphNode* from = graph.findNode(cable.from);
        if (cable.to == video->id && from && from->type == kAudioNodeType &&
            cable.from_port == "timeline") {
            timelineVideoId = cable.to;
            break;
        }
    }
    if (timelineVideoId == video->id) return false;
    // Only one timeline input per video; remove an existing timeline cable to this video
    // (e.g. from a different audio node) before wiring the canonical audio node.
    graph.cables.erase(
        std::remove_if(graph.cables.begin(), graph.cables.end(),
                       [&](const NodeGraphCable& cable) {
                           return cable.to == video->id && cable.to_port == "timeline";
                       }),
        graph.cables.end());
    graph.cables.push_back(
        NodeGraphCable{audio->id, "timeline", video->id, "timeline"});
    return true;
}

} // namespace

ClipGraph makeClipGraphFromClip(const Clip& clip) {
    ClipGraph out;
    out.version = kClipGraphVersion;
    out.kind = kClipGraphKind;

    const std::string asset = clipSourceMediaFile(clip);
    const bool hasMedia = clipCanConvertToNode(clip);
    const bool audioOnly = hasMedia && isAudioOnlyMediaFile(asset);
    const bool pureMidi = isPureMidiClipSource(clip.source);
    const bool hasMidi = pureMidi || !clip.midi_clip.notes.empty() || !hasMedia;

    const uint32_t outputId = 2;
    uint32_t nextId = 1;
    auto allocId = [&]() -> uint32_t {
        while (nextId == outputId || nextId == 0) ++nextId;
        return nextId++;
    };

    uint32_t videoLaneId = 0;
    uint32_t audioLaneId = 0;
    if (hasMedia && !audioOnly) {
        NodeGraphNode video = makeNode(allocId(), kVideoNodeType, 20.0f, 0.0f);
        fillMediaParams(video, clip, asset, false);
        fillNodeData(video, clip, clip.source);
        videoLaneId = video.id;
        out.graph.nodes.push_back(std::move(video));
        // Default visual pipeline: source (media.video) -> transform -> clip_output.
        // The transform node mirrors the Clip panel transform (Node Editor is the source of
        // truth); the graph renderer bypasses this node and the clip-level transform applies.
        NodeGraphNode xform = makeClipTransformNode(
            allocId(), 230.0f, 0.0f, clip.pos_x, clip.pos_y, clip.scale_x, clip.scale_y,
            clip.rotation_z, clip.anchor_x, clip.anchor_y);
        const uint32_t xformId = xform.id;
        out.graph.nodes.push_back(std::move(xform));
        out.graph.cables.push_back(NodeGraphCable{videoLaneId, "out", xformId, "in"});
        out.graph.cables.push_back(NodeGraphCable{xformId, "out", outputId, "video"});
    }
    if (hasMedia) {
        NodeGraphNode audio = makeNode(allocId(), kAudioNodeType, 20.0f,
                                       audioOnly ? 0.0f : 160.0f);
        fillMediaParams(audio, clip, asset, true);
        fillNodeData(audio, clip, clip.source);
        audioLaneId = audio.id;
        out.graph.nodes.push_back(std::move(audio));
        if (audioLaneId != outputId)
            out.graph.cables.push_back(NodeGraphCable{audioLaneId, "out", outputId, "audio"});
    }
    if (videoLaneId != 0 && audioLaneId != 0)
        out.graph.cables.push_back(NodeGraphCable{audioLaneId, "timeline", videoLaneId, "timeline"});
    if (hasMidi) {
        uint32_t midiId = allocId();
        NodeGraphNode midi = makeNode(midiId, kMidiNodeType, 20.0f, 300.0f);
        fillMidiNodeFromData(midi, clip.midi_clip);
        out.graph.nodes.push_back(std::move(midi));
        out.graph.cables.push_back(NodeGraphCable{midiId, "midi", outputId, "midi"});
    }
    NodeGraphNode sink = makeNode(outputId, kClipOutputType, 420.0f, 60.0f);
    out.graph.nodes.push_back(std::move(sink));
    // New default clip graphs pin the Transform sliders so they appear in Clip > Parameters.
    for (NodeGraphNode& node : out.graph.nodes) {
        if (!clipGraphNodeIsClipTransform(node)) continue;
        ensureDefaultTransformPins(out.graph, node);
        break;
    }
    return out;
}

bool ensureClipGraph(Clip& clip) {
    if (!clipSupportsNodeGraph(clip)) return false;
    bool changed = false;
    const bool wantsMidi =
        isPureMidiClipSource(clip.source) || !clip.midi_clip.notes.empty();
    if (clip.clip_graph) {
        ClipGraph& cg = *clip.clip_graph;
        if (cg.kind == "media_clip") {
            const ClipGraph upgraded = makeClipGraphFromClip(clip);
            clip.clip_graph = upgraded;
            return true;
        }
        const bool upgradingToV4 =
            (cg.kind == "media_graph") ||
            (cg.kind == kClipGraphKind && cg.version < 4);
        if (cg.kind == "media_graph") {
            cg.kind = kClipGraphKind;
            cg.version = kClipGraphVersion;
            changed = true;
        } else if (cg.kind == kClipGraphKind && cg.version < kClipGraphVersion) {
            cg.version = kClipGraphVersion;
            changed = true;
        }
        if (cg.kind != kClipGraphKind) return changed;
        if (upgradingToV4 && ensureClipGraphTimelineCable(cg.graph)) changed = true;
        // v5: every visual clip graph carries the canonical Transform node between its
        // source chain and clip_output (source -> transform -> output).
        if (ensureClipTransformNodeInGraph(cg.graph, clip.pos_x, clip.pos_y, clip.scale_x,
                                           clip.scale_y, clip.rotation_z, clip.anchor_x,
                                           clip.anchor_y))
            changed = true;
        if (normalizeCanonicalClipTransform(cg.graph)) changed = true;
        for (NodeGraphNode& node : cg.graph.nodes) {
            if (!clipGraphNodeIsClipTransform(node)) continue;
            if (ensureDefaultTransformPins(cg.graph, node)) changed = true;
            break;
        }
        if (const NodeGraphNode* xform = clipGraphClipTransformNode(cg.graph)) {
            bool synced = false;
            applyClipTransformNodeToClip(*xform, clip, synced);
            changed = changed || synced;
        }
        if (wantsMidi && !clipGraphMidiNode(cg)) {
            ensureMidiNodeInGraph(cg.graph, &clip.midi_clip);
            changed = true;
        }
        return changed;
    }
    clip.clip_graph = makeClipGraphFromClip(clip);
    return true;
}

bool clipGraphSetMidiData(Clip& clip, const MidiClipData& data) {
    if (!clip.clip_graph || clip.clip_graph->kind != kClipGraphKind) {
        if (!ensureClipGraph(clip)) {
            clip.midi_clip = data;
            return false;
        }
    }
    if (!clip.clip_graph || clip.clip_graph->kind != kClipGraphKind) {
        clip.midi_clip = data;
        return false;
    }
    NodeGraph& graph = clip.clip_graph->graph;
    NodeGraphNode& midi = ensureMidiNodeInGraph(graph, &data);
    fillMidiNodeFromData(midi, data);
    clip.midi_clip = data;
    return true;
}

bool clipGraphSetAudioEdit(Clip& clip, const ClipAudioEdit& edit) {
    clip.audio_edit = edit;
    if (!clip.clip_graph || !clipHasSplitMediaGraph(clip)) return false;
    NodeGraphNode* audio = nullptr;
    NodeGraphNode* video = nullptr;
    for (NodeGraphNode& node : clip.clip_graph->graph.nodes) {
        if (node.type == kAudioNodeType) audio = &node;
        else if (node.type == kVideoNodeType) video = &node;
    }
    if (video) {
        if (!video->data.is_object()) video->data = json::object();
        video->data["audio_edit"] = edit;
    }
    if (!audio) return false;
    if (!audio->data.is_object()) audio->data = json::object();
    audio->data["audio_edit"] = edit;
    return true;
}

bool clipGraphSetAudioLaneState(Clip& clip, const ClipAudioEdit& edit, float inPoint,
                                float outPoint, float cuePoint,
                                const std::vector<float>& cuePoints, float sampleGainDb,
                                float pitch, int direction, uint32_t audioNodeId) {
    clip.audio_edit = edit;
    if (!clip.clip_graph || !clipHasSplitMediaGraph(clip)) return false;
    NodeGraphNode* audio = nullptr;
    NodeGraphNode* video = nullptr;
    for (NodeGraphNode& node : clip.clip_graph->graph.nodes) {
        if (node.type == kAudioNodeType) {
            if (audioNodeId != 0 && node.id == audioNodeId) {
                audio = &node;
            } else if (!audio && audioNodeId == 0) {
                audio = &node;
            }
        } else if (node.type == kVideoNodeType) {
            if (!video) video = &node;
        }
    }
    if (video) {
        if (!video->data.is_object()) video->data = json::object();
        video->data["audio_edit"] = edit;
        video->data["cue_points"] = cuePoints;
    }
    if (!audio) return false;
    if (!audio->params.is_object()) audio->params = json::object();
    if (!audio->data.is_object()) audio->data = json::object();
    audio->params["in_point"] = inPoint;
    audio->params["out_point"] = outPoint;
    audio->params["cue_point"] = cuePoint;
    audio->params["sample_gain_db"] = std::clamp(sampleGainDb, -60.0f, 24.0f);
    audio->params["pitch"] = std::clamp(pitch, 0.25f, 4.0f);
    audio->params["direction"] =
        kDirectionNames[std::clamp(direction, 0, 3)];
    audio->data["audio_edit"] = edit;
    audio->data["cue_points"] = cuePoints;
    return true;
}

bool clipGraphMidiRoutesToLayer(const Clip& clip) {
    if (!clip.clip_graph) return true; // legacy clip: layer instrument is the default
    const NodeGraph& graph = clip.clip_graph->graph;
    const NodeGraphNode* midi = clipGraphMidiNode(*clip.clip_graph);
    if (!midi) return true;
    const NodeGraphNode* output = clipGraphOutputNode(*clip.clip_graph);
    if (output && graphPathExistsToPort(graph, midi->id, output->id, "midi")) return true;
    // A clip-level instrument owns the MIDI unless the user explicitly re-adds the
    // midi cable to clip_output (split routing).
    if (findConnectedClipInstrument(graph).has_value()) return false;
    // v3 graphs are explicit: a disconnected midi_clip must stay silent. Legacy/v2
    // graphs without explicit routing keep their layer-instrument default.
    if (clip.clip_graph->kind == kClipGraphKind && output) return false;
    return true;
}

bool clipGraphHasClipInstrument(const Clip& clip) {
    if (!clip.clip_graph) return false;
    return findConnectedClipInstrument(clip.clip_graph->graph).has_value();
}

bool clipGraphClipInstrument(const Clip& clip, LayerInstrumentSpec& out) {
    out = LayerInstrumentSpec{};
    if (!clip.clip_graph) return false;
    const auto instrument = findConnectedClipInstrument(clip.clip_graph->graph);
    if (!instrument) return false;
    out = instrument->spec;
    return true;
}

bool addClipInstrumentToGraph(NodeGraph& graph, const std::string& instrumentType,
                              const MidiClipData* initialMidi) {
    if (findConnectedClipInstrument(graph)) return false;
    NodeGraphNode& midi = ensureMidiNodeInGraph(graph, initialMidi);
    const uint32_t midiId = midi.id;
    NodeGraphNode& output = ensureOutputNode(graph);
    const uint32_t outputId = output.id;

    std::string type = instrumentType.empty() ? "synth" : instrumentType;
    if (!findNodeType(type)) type = "synth";
    const NodeTypeSpec* spec = findNodeType(type);
    if (!spec) return false;
    NodeGraphNode instrument = makeNode(graph.nextNodeId(), type.c_str(), 300.0f, 0.0f);
    if (!instrument.data.is_object()) instrument.data = json::object();
    instrument.data["view"] = true;
    instrument.data["clip_instrument"] = true;
    const uint32_t instrumentId = instrument.id;
    graph.nodes.push_back(std::move(instrument));

    graph.cables.erase(std::remove_if(graph.cables.begin(), graph.cables.end(),
                                      [&](const NodeGraphCable& c) {
                                          return c.to == instrumentId && c.to_port == "in";
                                      }),
                       graph.cables.end());
    graph.cables.push_back(NodeGraphCable{midiId, "midi", instrumentId, "in"});
    connectAudioToOutput(graph, instrumentId, "out", outputId);
    // Auto-move MIDI off the layer instrument route; the user can manually add the
    // midi_clip -> clip_output.midi cable back later for split routing.
    graph.cables.erase(std::remove_if(graph.cables.begin(), graph.cables.end(),
                                      [&](const NodeGraphCable& c) {
                                          return c.from == midiId && c.to == outputId &&
                                                 c.to_port == "midi";
                                      }),
                       graph.cables.end());
    (void)spec;
    return true;
}

bool clipGraphAddClipInstrument(Clip& clip, const std::string& nodeType) {
    if (!clip.clip_graph || clip.clip_graph->kind != kClipGraphKind) {
        if (!ensureClipGraph(clip)) return false;
    }
    if (!clip.clip_graph || clip.clip_graph->kind != kClipGraphKind) return false;
    if (!addClipInstrumentToGraph(clip.clip_graph->graph, nodeType, &clip.midi_clip))
        return false;
    syncClipFromClipGraph(clip);
    return true;
}

bool clipGraphReconcileAfterEdit(Clip& clip, const NodeGraph& previousGraph) {
    if (!clip.clip_graph || clip.clip_graph->kind != kClipGraphKind) return false;
    NodeGraph& graph = clip.clip_graph->graph;
    const auto before = findConnectedClipInstrument(previousGraph);
    const auto after = findConnectedClipInstrument(graph);
    if (!after || before) return false;
    // First time a clip instrument is connected: detach the automatic layer route so
    // the MIDI clip is not double-triggered. Manual re-adding later enables split routing.
    const size_t oldCableCount = graph.cables.size();
    graph.cables.erase(std::remove_if(graph.cables.begin(), graph.cables.end(),
                                      [&](const NodeGraphCable& c) {
                                          return c.from == after->midiId &&
                                                 c.to == after->outputId &&
                                                 c.to_port == "midi";
                                      }),
                       graph.cables.end());
    return graph.cables.size() != oldCableCount;
}

void syncClipGraphFromClip(Clip& clip) {
    if (!clip.clip_graph) return;
    ClipGraph& cg = *clip.clip_graph;
    if (cg.kind == "media_graph" || cg.kind == kClipGraphKind) {
        NodeGraphNode* video = nullptr;
        NodeGraphNode* audio = nullptr;
        NodeGraphNode* midi = nullptr;
        for (NodeGraphNode& node : cg.graph.nodes) {
            if (node.type == kVideoNodeType && !video) video = &node;
            else if (node.type == kAudioNodeType && !audio) audio = &node;
            else if (node.type == kMidiNodeType && !midi) midi = &node;
        }
        if (cg.kind == kClipGraphKind && midi) {
            // Only rewrite the node when the Clip mirror actually changed. Unconditional
            // rewrites can normalise legacy `data.notes` JSON on unrelated property syncs,
            // which changes the ClipGraph data signature and forces a needless source
            // recreate (and reloads glTF assets in 3D clips).
            const MidiClipData nodeMidi = midiDataFromNode(*midi);
            if (!(nodeMidi == clip.midi_clip))
                fillMidiNodeFromData(*midi, clip.midi_clip);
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
                if (cg.kind == kClipGraphKind) {
                    audio->data["audio_edit"] = clip.audio_edit;
                    audio->data["cue_points"] = clip.cue_points;
                }
            }
        }
        if (cg.kind == kClipGraphKind) {
            for (NodeGraphNode& node : cg.graph.nodes) {
                if (clipGraphNodeIsClipTransform(node)) {
                    writeClipTransformToNode(node, clip);
                    break;
                }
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
    ClipGraph& cg = *clip.clip_graph;
    if (cg.kind == "media_graph") {
        const NodeGraphNode* primary = clipGraphVideoNode(cg);
        if (!primary) primary = clipGraphAudioNode(cg);
        if (!primary) return false;
        bool changed = false;
        applyNodeToClip(*primary, clip, changed);
        return changed;
    }
    if (cg.kind == kClipGraphKind) {
        bool changed = false;
        const NodeGraphNode* video = clipGraphVideoNode(cg);
        const NodeGraphNode* audio = clipGraphAudioNode(cg);
        if (video && audio) {
            // AV ClipGraph: video node owns visual identity (asset/source, opacity,
            // cue_points, media_secs); the audio node owns transport/trim/warp/audio
            // params + audio_edit so Node Editor edits to media.audio mirror into the
            // Clip Panel / legacy fields instead of being shadowed by the video node.
            applyNodeToClip(*video, clip, changed, false, true);
            applyNodeToClip(*audio, clip, changed, true, false);
        } else {
            const NodeGraphNode* primary = video ? video : audio;
            if (primary) applyNodeToClip(*primary, clip, changed, true, true);
        }
        bool foundMidiNode = false;
        for (NodeGraphNode& midi : cg.graph.nodes) {
            if (midi.type != kMidiNodeType) continue;
            foundMidiNode = true;
            MidiClipData next = midiDataFromNode(midi);
            bool midiChanged = false;
            assignChanged(clip.midi_clip, next, midiChanged);
            if (midiChanged) {
                fillMidiNodeFromData(midi, clip.midi_clip);
                changed = true;
            }
            break;
        }
        if (!foundMidiNode && (!clip.midi_clip.notes.empty() || clip.midi_clip != MidiClipData{})) {
            clip.midi_clip = MidiClipData{};
            changed = true;
        }
        if (const NodeGraphNode* xform = clipGraphClipTransformNode(cg.graph)) {
            bool xformChanged = false;
            applyClipTransformNodeToClip(*xform, clip, xformChanged);
            changed = changed || xformChanged;
        }
        return changed;
    }
    const NodeGraphNode* node = clipGraphMediaNode(cg);
    if (!node) return false;
    bool changed = false;
    applyNodeToClip(*node, clip, changed);
    return changed;
}

void applyClipFitMode(Clip& clip, int resizeMode) {
    clip.resize_mode = std::clamp(resizeMode, 0, 3);
    clip.width = 0;
    clip.height = 0;
    clip.scale_x = 100.0f;
    clip.scale_y = 100.0f;
    clip.pos_x = 0.0f;
    clip.pos_y = 0.0f;
    clip.anchor_x = 0.0f;
    clip.anchor_y = 0.0f;
    // Reset modulation bases (keep the modulation assignment itself, e.g. an LFO or BPM
    // sync, but centre it on the fit values). Pinned Transform node sliders live under
    // `param/<nodeId>:*` and are what the renderer evaluates for graph-backed clips.
    for (const char* key : {"transform/scale", "transform/scale_x", "transform/scale_y"}) {
        const auto it = clip.modulation.find(key);
        if (it != clip.modulation.end()) it->second.base = 100.0f;
    }
    for (const char* key : {"transform/pos_x", "transform/pos_y"}) {
        const auto it = clip.modulation.find(key);
        if (it != clip.modulation.end()) it->second.base = 0.0f;
    }
    uint32_t xformId = 0;
    json xformParams = json::object();
    if (clipTransformNodeParams(clip, xformId, xformParams)) {
        const std::string prefix = "param/" + std::to_string(xformId) + ":";
        for (const char* key : {"scale", "scale_x", "scale_y"}) {
            const auto it = clip.modulation.find(prefix + key);
            if (it != clip.modulation.end()) it->second.base = 100.0f;
        }
        for (const char* key : {"pos_x", "pos_y", "anchor_x", "anchor_y"}) {
            const auto it = clip.modulation.find(prefix + key);
            if (it != clip.modulation.end()) it->second.base = 0.0f;
        }
    }
    if (clip.clip_graph) {
        syncClipGraphFromClip(clip);
        syncClipFromClipGraph(clip);
    } else {
        syncClipTransformNodeFromClip(clip);
        syncClipTransformFromNode(clip);
    }
}

} // namespace rona::core
